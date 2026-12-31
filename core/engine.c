#include "engine.h"

#include <stdio.h>
#include <stdlib.h>

#include "../.deps/protocol/c/base/snap.h"
#include "message.h"
#include "pack.h"

// ---- the turn

void turn_take(Engine *e) { pthread_mutex_lock(&e->turn); }
void turn_give(Engine *e) { pthread_mutex_unlock(&e->turn); }
void engine_news(Engine *e) { pthread_cond_broadcast(&e->news); }

bool engine_wait(Engine *e, uint64_t until) {
  uint64_t now = aza_ticks_ms();
  if (e->closed || now >= until) return false;
  uint64_t left = until - now;
  if (left > 1 << 20) left = 1 << 20;
  struct timespec time = {.tv_sec = (time_t)(left / 1000), .tv_nsec = (long)(left % 1000) * 1000000};
  pthread_cond_timedwait_relative_np(&e->news, &e->turn, &time);
  return !e->closed;
}

bool engine_rest(Engine *e, uint32_t ms) {
  AWAY(e) aza_sleep(e->life, ms);
  return !e->closed;
}

typedef struct { Engine *e; Work work; void *of; void (*done)(void *of); } Job;

static void run_job(void *context) {
  Job j = *(Job *)context;
  free(context);
  turn_take(j.e);
  if (!j.e->closed) j.work(j.e, j.of);
  engine_news(j.e);
  turn_give(j.e);
  if (j.done) j.done(j.of);
}

void engine_go(Engine *e, Work work, void *of, void (*done)(void *of)) {
  Job *j = AZA_NEW(Job);
  *j = (Job){e, work, of, done};
  if (!e->closed && aza_run(e->pool, run_job, j)) return;
  free(j);
  if (done) done(of);
}

// ---- requests

bool ask(Engine *e, AzaArena *arena, const char *method, AzaStr path, AzaStr body, const AzaJson **out, Problem *p) {
  bool good = false;
  if (engine_over(e, p)) return false;
  AWAY(e) good = net_json(e->net, arena, method, path, body, out, p);
  return good && !engine_over(e, p);
}

AzaStr json_of(AzaArena *arena, const char *format, ...) {
  AzaBuf b = {0};
  va_list args;
  va_start(args, format);
  for (const char *at = format; *at; at++) {
    if (*at != '%') { aza_add_byte(&b, (uint8_t)*at); continue; }
    AzaStr s;
    switch (*++at) {
      case 's': aza_json_put_str(&(AzaJsonOut){.buf = &b}, va_arg(args, AzaStr)); break;
      case 'r': s = va_arg(args, AzaStr); if (s.at) aza_add(&b, s); else aza_add_text(&b, "null"); break;
      case 'b': aza_add_text(&b, va_arg(args, int) ? "true" : "false"); break;
      case 'u': aza_add_format(&b, "%llu", (unsigned long long)va_arg(args, uint64_t)); break;
      case 'd': aza_add_format(&b, "%lld", (long long)va_arg(args, int64_t)); break;
      default: aza_add_byte(&b, (uint8_t)*at);
    }
  }
  va_end(args);
  AzaStr s = aza_put_str(arena, aza_all(&b));
  aza_free(&b);
  return s;
}

// ---- rooms

Chat *chat_of(Engine *e, AzaStr room) { return map_get(&e->chats, room); }

Chat *chat_change(Engine *e, AzaStr room) {
  Chat *c = chat_of(e, room);
  if (c) c->dirty = true, c->written++;
  return c;
}

Chat *chat_make(Engine *e, AzaStr room, Membership m) {
  Chat *c = chat_of(e, room);
  if (!c) {
    c = AZA_NEW(Chat);
    c->rec.id = (AzaStr){aza_text(room), room.length}, c->floor = INT64_MAX;
    map_put(&e->chats, room, c);
  }
  c->rec.membership = m, c->dirty = true, c->written++;
  return c;
}

void chat_free(Chat *c) {
  room_free(&c->rec), events_free(&c->events), events_free(&c->unsaved);
  for (size_t i = 0; i < c->typing.count; i++) free((char *)c->typing.items[i].at);
  free(c->typing.items), free((char *)c->successor.at);
  if (c->summary) aza_snap_drop(c->summary);
  free(c);
}

const Event *chat_find(const Chat *c, AzaStr event) {
  if (c) for (size_t i = c->events.count; i-- > 0;) if (aza_same(c->events.items[i]->id, event)) return c->events.items[i];
  return NULL;
}

static size_t place_of(const Events *e, int64_t seq) {  // the first from there on
  size_t low = 0, high = e->count;
  while (low < high) {
    size_t mid = (low + high) / 2;
    if (e->items[mid]->rec.seq < seq) low = mid + 1;
    else high = mid;
  }
  return low;
}

static void put_at(Events *to, size_t at, const Event *e) {
  AZA_PUSH(to, e);
  memmove(to->items + at + 1, to->items + at, (to->count - 1 - at) * sizeof *to->items);
  to->items[at] = e;
}

// In its place; one that has it already goes.
static void put_event(Events *to, const Event *e) {
  size_t at = place_of(to, e->rec.seq);
  if (at < to->count && to->items[at]->rec.seq == e->rec.seq) aza_snap_drop(to->items[at]), to->items[at] = e;
  else put_at(to, at, e);
}

static int by_seq(const void *a, const void *b) {
  int64_t x = (*(const Event *const *)a)->rec.seq, y = (*(const Event *const *)b)->rec.seq;
  return (x > y) - (x < y);
}

void chat_place(Chat *c, const Event **events, size_t count) {
  if (!count) return;
  if (c->loaded) {
    Events page = {0};
    for (size_t i = 0; i < count; i++) if (events[i]->rec.seq >= c->floor) AZA_PUSH(&page, aza_snap_hold(events[i]));
    if (page.count) {
      mergesort(page.items, page.count, sizeof *page.items, by_seq);
      size_t at = place_of(&c->events, page.items[0]->rec.seq);
      if (at < c->events.count) c->revision++;
      bool apart = at == c->events.count || page.items[page.count - 1]->rec.seq < c->events.items[at]->rec.seq;
      for (size_t i = 1; i < page.count && apart; i++) apart = page.items[i]->rec.seq != page.items[i - 1]->rec.seq;
      if (apart) {  // a page in one piece, also thousands of rows into a room
        for (size_t i = 0; i < page.count; i++) AZA_PUSH(&c->events, page.items[i]);
        memmove(c->events.items + at + page.count, c->events.items + at, (c->events.count - page.count - at) * sizeof *page.items);
        memcpy(c->events.items + at, page.items, page.count * sizeof *page.items);
      } else for (size_t i = 0; i < page.count; i++) put_event(&c->events, page.items[i]);
      free(page.items);
    }
  }
  for (size_t i = 0; i < count; i++) AZA_PUSH(&c->unsaved, events[i]);
  c->dirty = true, c->written++;
}

bool chat_replace(Chat *c, const Record *rec, bool save) {
  size_t at = place_of(&c->events, rec->seq);
  if (!c->loaded || at == c->events.count || c->events.items[at]->rec.seq != rec->seq) return false;
  const Event *now = event_new(rec);
  if (!now) return false;
  aza_snap_drop(c->events.items[at]);
  c->events.items[at] = now, c->revision++, c->written++;
  if (save) AZA_PUSH(&c->unsaved, aza_snap_hold(now));
  return true;
}

// Whatever was placed here that the store may not have yet goes over what it answered.
static void with_unsaved(Chat *c, Events *to, int64_t from, int64_t before) {
  for (size_t i = 0; i < c->unsaved.count; i++) {
    const Event *e = c->unsaved.items[i];
    if (e->rec.seq >= from && e->rec.seq < before) put_event(to, aza_snap_hold(e));
  }
}

bool chat_load(Engine *e, AzaStr room, Problem *p) {
  Chat *c = chat_of(e, room);
  if (!c) return problem(p, INVALID, "Unknown room %.*s", AZA_ARG(room));
  c->leases++;
  if (c->loaded) return true;
  Events read = {0};
  AzaError error = {0};
  bool good = true;
  if (c->rec.chunks.count) AWAY(e) good = archive_events_before(e->store, room, INT64_MAX, TAIL, &read, &error);
  c = chat_of(e, room);
  if (!good) problem_of(p, &error);
  else if (!c || engine_over(e, p)) good = problem(p, CANCELLED, "Cancelled");
  if (!good || c->loaded) {
    events_free(&read);
    if (!good) chat_let_go(e, room);
    return good;
  }
  int64_t floor = read.count < TAIL ? INT64_MIN : read.items[0]->rec.seq;
  with_unsaved(c, &read, floor, INT64_MAX);
  c->events = read, c->loaded = true, c->floor = floor, c->revision++;
  AZA_LIST(int64_t) missing = {0};
  for (size_t i = 0; i < read.count; i++) if (read.items[i]->rec.cause.at) AZA_PUSH(&missing, read.items[i]->rec.seq);
  if (missing.count) crypto_retry(e, room, missing.items, missing.count);
  free(missing.items);
  return !engine_over(e, p);
}

static bool on_screen(const Engine *e, AzaStr room) {
  MAP_EACH(v, &e->views) if (aza_same(((View *)v->value)->room, room)) return true;
  return false;
}

static void forget_warm(Engine *e, size_t i) {
  free((char *)e->warm.items[i].at);
  memmove(e->warm.items + i, e->warm.items + i + 1, (--e->warm.count - i) * sizeof *e->warm.items);
}

// Lets go of the events of a room nobody needs, but for those of the last few.
static void park(Engine *e, AzaStr room) {
  Chat *c = chat_of(e, room);
  if (!c || !c->loaded || c->leases || on_screen(e, room)) return;
  for (size_t i = e->warm.count; i-- > 0;) if (aza_same(e->warm.items[i], room)) forget_warm(e, i);
  if (c->events.count > TAIL) {
    size_t gone = c->events.count - TAIL;
    for (size_t i = 0; i < gone; i++) aza_snap_drop(c->events.items[i]);
    memmove(c->events.items, c->events.items + gone, TAIL * sizeof *c->events.items);
    c->events.count = TAIL, c->floor = c->events.items[0]->rec.seq, c->revision++;
  }
  if (c->unsaved.count) { c->park_after = true; return; }
  AZA_PUSH(&e->warm, ((AzaStr){aza_text(room), room.length}));
  while (e->warm.count > 8) {
    Chat *old = chat_of(e, e->warm.items[0]);
    if (old && !old->leases && old->loaded && !on_screen(e, e->warm.items[0])) {
      if (old->unsaved.count) old->park_after = true;
      else events_free(&old->events), old->loaded = false, old->floor = INT64_MAX, old->revision++;
    }
    forget_warm(e, 0);
  }
}

void chat_let_go(Engine *e, AzaStr room) {
  Chat *c = chat_of(e, room);
  if (c && c->leases && !--c->leases) park(e, room);
}

void chats_changed(Engine *e, const Texts *rooms) {
  if (!rooms->count) return;
  list_refresh(e, rooms);
  MAP_EACH(k, &e->views) {
    View *v = k->value;
    if (!texts_have(rooms, v->room)) continue;
    v->dirty = true;
    feeds_wake(e, "timeline:", k->key);
  }
  engine_news(e);
}
void chat_changed(Engine *e, AzaStr room) { chats_changed(e, &(Texts){.items = &room, .count = 1}); }

// ---- to the store

typedef struct { char *room; size_t length; uint64_t written; const Event *last; } Through;

bool engine_save(Engine *e, Batch *more, bool durable, Problem *p) {
  // One at a time: what it has is written in the order it happened.
  while (e->saving && !e->closed) engine_wait(e, UINT64_MAX);
  if (engine_over(e, p)) { if (more) archive_commit(e->store, more, false, NULL); return false; }
  Batch *b = more ? more : batch_new();
  AZA_LIST(Through) through = {0};
  MAP_EACH(k, &e->chats) {
    Chat *c = k->value;
    if (!c->dirty && !c->unsaved.count) continue;
    if (c->dirty) batch_room(b, &c->rec);
    for (size_t i = 0; i < c->unsaved.count; i++) batch_event(b, k->key, c->unsaved.items[i]);
    AZA_PUSH(&through, ((Through){aza_text(k->key), k->key.length, c->written, c->unsaved.count ? c->unsaved.items[c->unsaved.count - 1] : NULL}));
  }
  AzaError error = {0};
  bool good, any = !batch_empty(b);
  e->saving = true;
  AWAY(e) good = archive_commit(e->store, b, durable, &error);
  e->saving = false;
  if (!good) problem_of(p, &error);
  for (size_t i = 0; i < through.count; i++) {
    Through *t = &through.items[i];
    Chat *c = good ? chat_of(e, (AzaStr){t->room, t->length}) : NULL;
    if (c && t->last) {
      size_t n = c->unsaved.count;
      while (n && c->unsaved.items[n - 1] != t->last) n--;
      for (size_t k = 0; k < n; k++) aza_snap_drop(c->unsaved.items[k]);
      if (n) memmove(c->unsaved.items, c->unsaved.items + n, (c->unsaved.count - n) * sizeof *c->unsaved.items), c->unsaved.count -= n;
    }
    if (c && c->written == t->written) c->dirty = false;
    if (c && !c->unsaved.count && c->park_after) c->park_after = false, park(e, c->rec.id);
    free(t->room);
  }
  free(through.items);
  if (good && any) e->pages_stale = true;
  engine_news(e);
  return good;
}

// ---- the account's own data

const char *account_data(Engine *e, const char *kind) { return map_get(&e->account, aza_str(kind)); }

static void forget_derived(Engine *e) {
  if (e->derived) aza_snap_drop(e->derived);
  e->derived = NULL;
}

void account_set(Engine *e, AzaStr kind, AzaStr json) {
  void *was = map_get(&e->account, kind);
  if (json.at) map_put(&e->account, kind, aza_text(json));
  else map_take(&e->account, kind);
  free(was);
  forget_derived(e);
}

static void derived_end(void *of) {
  Derived *d = of;
  map_free(&d->ignored, NULL), map_free(&d->direct, NULL), aza_arena_free(&d->arena);
}

const Derived *derived_of(Engine *e) {
  if (e->derived) return e->derived;
  static _Atomic uint64_t generation;
  Derived *d = aza_snap_new(sizeof *d, derived_end);
  const char *rules = account_data(e, "m.push_rules"), *ignored = account_data(e, "m.ignored_user_list"), *direct = account_data(e, "m.direct");
  d->generation = ++generation;
  d->rules = rules_of(&d->arena, rules ? aza_json_read(&d->arena, aza_str(rules), NULL) : NULL, e->me);
  const AzaJson *users = ignored ? aza_json_get(aza_json_read(&d->arena, aza_str(ignored), NULL), "ignored_users") : NULL, *rooms = direct ? aza_json_read(&d->arena, aza_str(direct), NULL) : NULL;
  if (aza_json_is(users, AZA_OBJECT)) AZA_EACH(u, users) map_put(&d->ignored, u->key, NULL);
  if (aza_json_is(rooms, AZA_OBJECT)) AZA_EACH(u, rooms) if (aza_json_is(u, AZA_LISTED)) AZA_EACH(r, u) if (aza_json_str(r).at) map_put(&d->direct, r->text, (void *)u->key.at);
  return e->derived = d;
}

bool account_edit(Engine *e, const char *kind, const AzaJson *(*edit)(AzaArena *arena, const AzaJson *now, void *of), void *of, Problem *p) {
  // Two changes of the same list each see what the one before made of it, also when that was put back.
  AzaStr k = aza_str(kind);
  UNTIL(e, 1 << 20, !map_has(&e->account_turns, k));
  if (engine_over(e, p)) return false;
  map_put(&e->account_turns, k, NULL);
  AzaArena arena = {0};
  AzaStr was = aza_put_str(&arena, aza_str(account_data(e, kind)));
  AzaStr now = json_text(&arena, edit(&arena, was.at ? aza_json_read(&arena, was, NULL) : NULL, of));
  account_set(e, k, now), engine_settings(e);
  bool good = ask(e, &arena, "PUT", net_path(&arena, "/_matrix/client/v3/user/%s/account_data/%s", e->me, k), now, NULL, p);
  if (!good && !e->closed && text_same(aza_str(account_data(e, kind)), now)) account_set(e, k, was), engine_settings(e);
  map_take(&e->account_turns, k), engine_news(e);
  aza_arena_free(&arena);
  return good;
}

void account_put(Batch *b, Engine *e) {
  AzaBuf v = {0};
  AzaArena arena = {0};
  pack_map(&v, e->account.count);
  MAP_EACH(k, &e->account) pack_str(&v, k->key), pack_json(&v, aza_json_read(&arena, aza_str(k->value), NULL));
  batch_meta(b, "account", &v);
  aza_arena_free(&arena);
}

void sync_put(Batch *b, Engine *e) {
  AzaBuf v = {0};
  pack_map(&v, 3);
  pack_str(&v, S("pos")), pack_str(&v, aza_str(e->sync.pos)), pack_str(&v, S("to_device_since")), pack_str(&v, aza_str(e->sync.to_device));
  pack_str(&v, S("list_count")), pack_uint(&v, e->sync.count);
  batch_meta(b, "sync", &v);
}

// ---- how it goes

void engine_session(Engine *e) {
  AzaArena arena = {0};
  bool broke = e->status.error && !strcmp(e->status.sync, "terminated");
  feeds_set(e, "session", AZA_NONE, json_of(&arena, "{\"avatarUrl\":%s,\"deviceId\":%s,\"displayName\":%s,\"error\":%s,\"homeserver\":%s,\"status\":%s,\"sync\":%s,\"syncing\":%b,\"userId\":%s}", e->picture, e->device, e->name,
                                            aza_str(e->status.error), e->server, broke ? S("error") : S("ready"), aza_str(e->status.sync), e->status.syncing, e->me));
  aza_arena_free(&arena);
}

void engine_status(Engine *e, const char *sync, bool syncing, const char *error) {
  if (!strcmp(e->status.sync, sync) && e->status.syncing == syncing && text_same(aza_str(e->status.error), aza_str(error))) return;
  free(e->status.error);
  e->status.sync = sync, e->status.syncing = syncing, e->status.error = aza_text(aza_str(error));
  engine_session(e);
}

static void put_texts(AzaJsonOut *o, const AzaJson *list) {
  aza_json_open_list(o);
  if (aza_json_is(list, AZA_LISTED)) AZA_EACH(s, list) if (aza_json_str(s).length) aza_json_put_str(o, s->text);
  aza_json_close_list(o);
}

// Only what the screens use of it: other records, the secret storage among them, stay in here.
void engine_settings(Engine *e) {
  if (!e->sync.pos) return;
  AzaArena arena = {0};
  AzaBuf b = {0};
  AzaJsonOut o = {.buf = &b};
  const char *kinds[] = {"network.aza.chat.reactions", "network.aza.chat.space_order", "network.aza.chat.privacy"};
  const AzaJson *v[3];
  for (int i = 0; i < 3; i++) v[i] = account_data(e, kinds[i]) ? aza_json_read(&arena, aza_str(account_data(e, kinds[i])), NULL) : NULL;
  Texts ignored = {0};
  MAP_EACH(u, &derived_of(e)->ignored) AZA_PUSH(&ignored, u->key);
  texts_sort(&ignored);
  aza_json_open(&o);
  aza_json_key(&o, "ignored"), aza_json_open_list(&o);
  for (size_t i = 0; i < ignored.count; i++) aza_json_put_str(&o, ignored.items[i]);
  aza_json_close_list(&o);
  aza_json_key(&o, "privacy"), aza_json_open(&o);
  static const char *const shares[] = {"presence", "readReceipts", "typing"};
  for (int i = 0; i < 3; i++) aza_json_key(&o, shares[i]), aza_json_put_bool(&o, !aza_json_is(aza_json_get(v[2], shares[i]), AZA_FALSE));
  aza_json_close(&o);
  aza_json_key(&o, "reactions"), put_texts(&o, aza_json_get(v[0], "reactions"));
  aza_json_key(&o, "spaceOrder"), put_texts(&o, aza_json_get(v[1], "order"));
  aza_json_close(&o);
  feeds_set(e, "settings", AZA_NONE, aza_all(&b));
  free(ignored.items), aza_free(&b), aza_arena_free(&arena);
}
