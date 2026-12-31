// What a timeline shows: a room's events as rows (says.h), with what is folded onto them, day dividers, the mark where the new ones begin and the
// room's start between them. A row keeps its id for good: a message sent here is "txn:…" from its local echo on, so the row a screen drew for it is
// the row it keeps.

#include <stdlib.h>
#include <time.h>

#include "../.deps/protocol/c/base/snap.h"
#include "engine.h"

// ---- the rows of one

typedef struct { const Event *event; const Row *row; uint64_t stamp[2]; } Drawn;  // a row that says nothing but its event

static void free_made(void *of) {
  Drawn *m = of;
  aza_snap_drop(m->event), aza_snap_drop(m->row), free(m);
}

void view_free(View *v) {
  free(v->key), problem_free(&v->failed), events_free(&v->pinned), row_list_free(&v->rows), map_free(&v->made, free_made);
  free(v);
}

typedef struct { View *v; Engine *e; Chat *c; Events base; Map ids; Map folds; } Telling;

static Named who_there(const Teller *t, AzaArena *arena, AzaStr user) { return room_who(&((Telling *)t->of)->c->rec, arena, user); }
static bool call_there(const Teller *t, AzaArena *arena) {
  Texts callers = {0};
  room_callers(&((Telling *)t->of)->c->rec, arena, &callers);
  free(callers.items);
  return callers.count;
}
static void quote_there(const Teller *t, AzaArena *arena, AzaStr id, Quote *out) {
  const Telling *w = t->of;
  const Event *e = map_get(&w->ids, id);
  if (!e) e = chat_find(w->c, id);
  const MapEntry *fetched = e ? NULL : map_find(&w->e->fetched, id);
  if (fetched) e = fetched->value;
  if (e) quote_of(t, arena, e, map_get(&w->folds, id), out);
  else if (fetched) out->state = QUOTE_MISSING;
}

static void fetch_later(Engine *e, AzaStr room, AzaStr id);

static AzaStr day_of(AzaArena *arena, uint64_t ts, uint64_t *midnight) {
  time_t at = (time_t)(ts / 1000);
  struct tm day;
  localtime_r(&at, &day);
  AzaStr name = aza_put_format(arena, "day:%d-%d-%d", day.tm_year + 1900, day.tm_mon + 1, day.tm_mday);
  day.tm_hour = day.tm_min = day.tm_sec = 0, day.tm_isdst = -1;
  *midnight = (uint64_t)mktime(&day) * 1000;
  return name;
}

typedef struct { AzaStr last; Map seen; RowList *out; AzaArena arena; } Days;
static void add_day(Days *d, uint64_t ts) {
  uint64_t midnight;
  AzaStr day = day_of(&d->arena, ts, &midnight);
  if (aza_same(day, d->last)) return;
  d->last = day;
  uintptr_t n = (uintptr_t)map_get(&d->seen, day) + 1;  // the clocks of two servers may make one come twice
  map_put(&d->seen, day, (void *)n);
  AZA_PUSH(d->out, mark_row(n == 1 ? day : aza_put_format(&d->arena, "%s#%lu", day.at, (unsigned long)n), 1, midnight));
}

static int latest_reader(const void *a, const void *b) {
  uint64_t x = ((const Reader *)a)->ts, y = ((const Reader *)b)->ts;
  return (x < y) - (x > y);
}

// The thread's replies as they were fetched, where they overlap what sync brought. The server's order counts, and what's here of them: that knows of
// redactions and of what this device sent.
static void merge_thread(const Thread *t, AzaStr root, Events *events) {
  Map at = {0};
  for (size_t i = 0; i < t->events.count; i++) map_put(&at, t->events.items[i]->id, (void *)(i + 1));
  size_t start = events->count, kept = 0;
  for (size_t i = 0; i < events->count && start == events->count; i++) if (map_has(&at, events->items[i]->id)) start = i;
  for (size_t i = 0; i < events->count && start == events->count; i++) if (aza_same(event_thread(events->items[i]), root) && event_thread(events->items[i]).at) start = i;
  Events all = {0}, replies = {0};
  for (size_t i = 0; i < t->events.count; i++) AZA_PUSH(&replies, t->events.items[i]);
  for (size_t i = 0; i < events->count; i++) {
    size_t n = (size_t)map_get(&at, events->items[i]->id);
    if (n) replies.items[n - 1] = events->items[i];
    else if (i < start) kept++;
  }
  for (size_t i = 0, before = 0; i <= events->count; i++) {
    if (before == kept && replies.count) {
      for (size_t k = 0; k < replies.count; k++) AZA_PUSH(&all, replies.items[k]);
      replies.count = 0;
    }
    if (i == events->count) break;
    if (map_has(&at, events->items[i]->id)) continue;
    AZA_PUSH(&all, events->items[i]);
    before++;
  }
  free(events->items), free(replies.items), map_free(&at, NULL);
  *events = all;
}

static bool in_view(const View *v, const Event *e) {
  AzaStr thread = event_thread(e);
  if (v->kind == VIEW_ROOM) return !thread.at;
  return v->kind == VIEW_PINNED || aza_same(e->id, v->detail) || (thread.at && aza_same(thread, v->detail));
}

static RowList rows_of(Engine *e, View *v) {
  RowList out = {0};
  Chat *c = chat_of(e, v->room);
  if (!c || v->kind == VIEW_OPENING) return out;
  Telling w = {.v = v, .e = e, .c = c};
  bool room = v->kind == VIEW_ROOM;
  const Events *from = v->kind == VIEW_PINNED ? &v->pinned : &c->events;
  for (size_t i = 0; i < from->count; i++) if (!room || from->items[i]->rec.seq >= v->from) AZA_PUSH(&w.base, from->items[i]);
  if (v->kind == VIEW_THREAD) {
    const Thread *t = map_get(&e->threads, v->detail);
    if (t) merge_thread(t, v->detail, &w.base);
    bool there = false;
    for (size_t i = 0; i < w.base.count && !there; i++) there = aza_same(w.base.items[i]->id, v->detail);
    const Event *root = there ? NULL : map_get(&e->fetched, v->detail);
    if (root) {
      AZA_PUSH(&w.base, root);
      memmove(w.base.items + 1, w.base.items, (w.base.count - 1) * sizeof *w.base.items);
      w.base.items[0] = root;
    }
  }
  const Derived *d = derived_of(e);
  Teller t = {.me = e->me, .ignored = &d->ignored, .who = who_there, .quote = quote_there, .call = call_there, .of = &w};
  Events pending = {0}, shown = {0};
  send_folds(e, v->room, &pending);
  folds_add(&w.folds, &w.base, &pending);
  Map place = {0};  // event → how many rows there are up to it
  for (size_t i = 0; i < w.base.count; i++) {
    const Event *one = w.base.items[i];
    map_put(&w.ids, one->id, (void *)one);
    if (event_shown(one) && !map_has(&d->ignored, one->sender) && in_view(v, one)) AZA_PUSH(&shown, one);
    map_put(&place, one->id, (void *)(shown.count));
  }
  // Whose receipt is on which row: at its event, or the nearest shown before it; not on what they said themselves.
  typedef struct { Reader *items; size_t count, room; } Readers;
  Readers *readers = AZA_ARRAY(Readers, shown.count + 1);
  MAP_EACH(k, &c->rec.receipts) {
    const Receipt *r = k->value;
    size_t n = (size_t)map_get(&place, r->event);
    if (n && !aza_same(k->key, e->me) && !map_has(&d->ignored, k->key) && !aza_same(shown.items[n - 1]->sender, k->key)) AZA_PUSH(&readers[n - 1], ((Reader){k->key, r->ts}));
  }
  AzaArena arena = {0};
  const char *read = map_get(&c->rec.account, S("m.fully_read"));
  AzaStr read_to = read && room ? str_at(aza_json_read(&arena, aza_str(read), NULL), "event_id") : AZA_NONE;
  size_t marker = read_to.at ? (size_t)map_get(&place, read_to) : 0;
  bool others = false;
  for (size_t i = marker; i < shown.count && !others; i++) others = !aza_same(shown.items[i]->sender, e->me);
  if (!others) marker = 0;

  if (room && v->from == INT64_MIN && c->floor == INT64_MIN && runs_complete(&c->rec)) AZA_PUSH(&out, mark_row(S("start"), 3, 0));
  Days days = {.out = &out};
  Map made = {0}, ids = {0};
  uint64_t stamp[2] = {c->rec.state_version, d->generation};
  for (size_t i = 0; i < shown.count; i++) {
    const Event *one = shown.items[i];
    add_day(&days, one->ts);
    Readers *mine = &readers[i];
    const Folds *folds = map_get(&w.folds, one->id);
    bool plain = !mine->count && !folds;
    Drawn *was = plain ? map_get(&v->made, one->id) : NULL;
    if (was && was->event == one && was->stamp[0] == stamp[0] && was->stamp[1] == stamp[1]) {
      AZA_PUSH(&out, aza_snap_hold(was->row));
      map_take(&v->made, one->id), map_put(&made, one->id, was);
    } else {
      AzaArena once = {0};
      Message m;
      if (mine->count) qsort(mine->items, mine->count, sizeof *mine->items, latest_reader);
      message_event(&t, &once, one, folds, &m);
      m.readers = mine->items, m.reader_count = mine->count;
      const Row *row = message_row(&t, &once, &m);
      AZA_PUSH(&out, row);
      if (m.reply.id.at && m.reply.state == QUOTE_PENDING) fetch_later(e, v->room, m.reply.id);
      // What a row quotes can still be on its way.
      if (plain && !m.reply.id.at) {
        Drawn *new = AZA_NEW(Drawn);
        *new = (Drawn){aza_snap_hold(one), aza_snap_hold(row), {stamp[0], stamp[1]}};
        map_put(&made, one->id, new);
      }
      aza_arena_free(&once);
    }
    map_put(&ids, out.items[out.count - 1]->id, NULL);
    if (marker == i + 1) AZA_PUSH(&out, mark_row(S("readMarker"), 2, 0));
    free(mine->items);
  }
  free(readers), map_free(&v->made, free_made);
  v->made = made;
  for (size_t i = 0; v->kind != VIEW_PINNED && i < e->sends.count; i++) {
    const Echo *echo = e->sends.items[i];
    AzaStr thread = room ? AZA_NONE : v->detail;
    if (!aza_same(echo->room, v->room) || !text_same(echo->thread, thread) || !echo_is_message(echo) || map_has(&ids, echo->id)) continue;
    add_day(&days, echo->ts);
    AzaArena once = {0};
    Message m;
    echo_message(e, &t, &once, echo, &m);
    AZA_PUSH(&out, message_row(&t, &once, &m));
    if (m.reply.id.at && m.reply.state == QUOTE_PENDING) fetch_later(e, v->room, m.reply.id);
    aza_arena_free(&once);
  }
  map_free(&w.ids, NULL), map_free(&w.folds, folds_free), map_free(&place, NULL), map_free(&ids, NULL), map_free(&days.seen, NULL);
  free(w.base.items), free(shown.items), events_free(&pending), aza_arena_free(&arena), aza_arena_free(&days.arena);
  return out;
}

void view_now(Engine *e, View *v) {
  if (!v->dirty || v->kind == VIEW_OPENING) return;
  v->dirty = false;
  RowList now = rows_of(e, v);
  row_list_free(&v->rows);
  v->rows = now;
  if (v->kind == VIEW_ROOM) pages_meet(e, v->room);
}

// An upload got further: its row changes, and nothing else is worked out again.
void view_progress(Engine *e, const Echo *echo) {
  MAP_EACH(k, &e->views) {
    View *v = k->value;
    if (!aza_same(v->room, echo->room)) continue;
    for (size_t i = v->rows.count; i-- > 0;) {
      const Row *was = v->rows.items[i];
      if (!aza_same(was->id, echo->id)) continue;
      Cells row = {.columns = ROW_COLUMNS};
      for (uint32_t n = 0; n < ROW_COLUMNS; n++) {
        if (n == 31) cells_int(&row, (int64_t)echo->done);
        else if (n == 32) cells_int(&row, (int64_t)echo->all);
        else cells_put(&row, cell_at(was->cells, 0, n));
      }
      v->rows.items[i] = row_new(was->id, &row);
      aza_snap_drop(was);
      feeds_wake(e, "timeline:", k->key);
      break;
    }
  }
}

void view_paging(Engine *e, const char *key, Paging p) {
  View *v = map_get(&e->views, aza_str(key));
  if (!v || v->paging == p) return;
  v->paging = p;
  feeds_wake(e, "timeline:", aza_str(key));
}

AzaStr newest_event(Engine *e, AzaStr room, AzaStr thread) {
  const Chat *c = chat_of(e, room);
  for (size_t i = c ? c->events.count : 0; i-- > 0;) {
    const Event *one = c->events.items[i];
    AzaStr in = event_thread(one);
    if (one->id.length && (!thread.at || aza_same(one->id, thread) || (in.at && aza_same(in, thread)))) return one->id;
  }
  return AZA_NONE;
}

// ---- events that aren't in a room's own timeline: what a reply quotes, a thread's root, pins. Fetched once and kept for as long as the account is open.

static void keep_fetched(Engine *e, AzaStr id, const Event *event) {  // taken over; NULL: it isn't there
  const Event *was = map_get(&e->fetched, id);
  map_put(&e->fetched, id, (void *)event);
  if (was) aza_snap_drop(was);
}

bool fetch_event(Engine *e, AzaStr room, AzaStr id, const Event **out, Problem *p) {
  const Event *here = chat_find(chat_of(e, room), id);
  const MapEntry *known = here ? NULL : map_find(&e->fetched, id);
  if (known) here = known->value;
  if (here) { *out = aza_snap_hold(here); return true; }
  if (known) return problem(p, INVALID, "That message isn't available");
  // Most of a chat isn't in memory, but it's on the device.
  AzaArena arena = {0};
  Keeps kept = {0};
  AzaError error = {0};
  bool good;
  AWAY(e) good = archive_by_id(e->store, &arena, &(Texts){.items = &id, .count = 1}, &kept, &error);
  if (!good) problem_of(p, &error);
  good = good && !engine_over(e, p);
  *out = NULL;
  if (good && kept.count && aza_same(kept.items[0].room, room) && !event_unread(kept.items[0].event)) {
    *out = aza_snap_hold(kept.items[0].event);
    keep_fetched(e, id, aza_snap_hold(*out));
  }
  keeps_free(&kept);
  if (good && !*out) {
    const AzaJson *v;
    Problem said = {0};
    good = ask(e, &arena, "GET", net_path(&arena, "/_matrix/client/v3/rooms/%s/event/%s", room, id), AZA_NONE, &v, &said);
    if (good) {
      Record rec = {.raw = json_text(&arena, v)};
      crypto_decrypt(e, room, &rec, &arena);
      *out = event_new(&rec);
      if (!*out) good = problem(p, INVALID, "A malformed event");
      // One that can't be read yet isn't kept: the next look asks again.
      else if (!event_unread(*out)) keep_fetched(e, id, aza_snap_hold(*out));
    } else {
      if (said.status == 404 || said.status == 403) keep_fetched(e, id, NULL);
      if (p && !p->is) *p = said, said = (Problem){0};
    }
    problem_free(&said);
  }
  aza_arena_free(&arena);
  return good;
}

typedef struct { char *room, *id; } Later;
static void free_later(void *of) { free(((Later *)of)->room), free(((Later *)of)->id), free(of); }
static void fetch_one(Engine *e, void *of) {
  const Later *l = of;
  const Event *got = NULL;
  AzaStr id = aza_str(l->id);
  if (fetch_event(e, aza_str(l->room), id, &got, NULL)) aza_snap_drop(got);
  map_take(&e->fetching, id);
  if (!e->closed && map_has(&e->fetched, id)) chat_changed(e, aza_str(l->room));
}
static void fetch_later(Engine *e, AzaStr room, AzaStr id) {
  if (map_has(&e->fetching, id)) return;
  map_put(&e->fetching, id, NULL);
  Later *l = AZA_NEW(Later);
  *l = (Later){aza_text(room), aza_text(id)};
  engine_go(e, fetch_one, l, free_later);
}

bool fetch_records(Engine *e, AzaStr room, const AzaJson *list, Events *out) {
  if (aza_json_is(list, AZA_LISTED)) AZA_EACH(one, list) {
    AzaArena arena = {0};
    Record rec = {.raw = json_text(&arena, one)};
    crypto_decrypt(e, room, &rec, &arena);
    const Event *event = event_new(&rec);
    if (event) AZA_PUSH(out, event);
    aza_arena_free(&arena);
  }
  return !e->closed;
}

// ---- threads

static void thread_free(void *of) {
  Thread *t = of;
  if (!t) return;
  events_free(&t->events), free(t->next), free(t);
}

static Thread *thread_of(Engine *e, AzaStr root) {
  Thread *t = map_get(&e->threads, root);
  if (!t) map_put(&e->threads, root, t = AZA_NEW(Thread));
  return t;
}

// A page back in it; `done`: there is no other.
static bool thread_back(Engine *e, AzaStr room, AzaStr root, bool *done, Problem *p) {
  Thread *t = map_get(&e->threads, root);
  *done = t && t->asked && !t->next;
  if (*done) return true;
  AzaArena arena = {0};
  AzaStr from = aza_put_str(&arena, aza_str(t ? t->next : NULL)), path = net_path(&arena, "/_matrix/client/v1/rooms/%s/relations/%s/m.thread?dir=b&limit=128", room, root);
  if (from.at) path = CAT(&arena, path, S("&from="), net_path(&arena, "%s", from));
  const AzaJson *v;
  bool good = ask(e, &arena, "GET", path, AZA_NONE, &v, p);
  Events page = {0};
  good = good && fetch_records(e, room, aza_json_get(v, "chunk"), &page);
  if (good) {
    AzaStr next = str_at(v, "next_batch");
    if (next.at && from.at && aza_same(next, from)) next = AZA_NONE;
    t = thread_of(e, root);
    if (!t->asked || text_same(aza_str(t->next), from)) {
      // There may be gaps between those that are stored: the server's are in order and whole.
      if (!t->asked) events_free(&t->events);
      Map seen = {0};
      Events all = {0};
      for (size_t i = 0; i < t->events.count; i++) map_put(&seen, t->events.items[i]->id, NULL);
      for (size_t i = page.count; i-- > 0;) {  // newest first
        if (map_has(&seen, page.items[i]->id)) { aza_snap_drop(page.items[i]); continue; }
        map_put(&seen, page.items[i]->id, NULL);
        AZA_PUSH(&all, page.items[i]);
      }
      for (size_t i = 0; i < t->events.count; i++) AZA_PUSH(&all, t->events.items[i]);
      free(t->events.items), free(page.items), page = (Events){0}, map_free(&seen, NULL);
      t->events = all, t->asked = true;
      free(t->next), t->next = aza_text(next);
    }
    *done = !t->next;
    chat_changed(e, room);
  }
  events_free(&page), aza_arena_free(&arena);
  return good;
}

// ---- opening and closing
// A timeline is opened by its first watcher and closed by its last. While it loads it's VIEW_OPENING.

typedef struct { char *key; uint64_t opening; } Opening;
static void free_opening(void *of) { free(((Opening *)of)->key), free(of); }

bool view_is(Engine *e, const char *key, uint64_t opening) {
  const View *v = map_get(&e->views, aza_str(key));
  return v && v->opening == opening && !e->closed;
}

static bool load_view(Engine *e, View *v, uint64_t opening, const char *key, Problem *p) {
  AzaArena arena = {0};
  AzaStr room = aza_put_str(&arena, v->room), detail = aza_put_str(&arena, v->detail);
  bool good = chat_load(e, room, p);
  ViewKind kind = !detail.at ? VIEW_ROOM : text_is(detail, "pinned") ? VIEW_PINNED : VIEW_THREAD;
  Events pinned = {0};
  int64_t from = INT64_MIN;
  if (good && kind == VIEW_ROOM) good = pages_live(e, room, &from, p);
  else if (good && kind == VIEW_PINNED) {
    const AzaJson *all = aza_json_get(room_state(&chat_of(e, room)->rec, &arena, "m.room.pinned_events", S("")), "pinned");
    size_t n = 0;
    if (aza_json_is(all, AZA_LISTED)) AZA_EACH(id, all) {
      const Event *one = NULL;
      if (n++ == 128 || !view_is(e, key, opening)) break;
      if (aza_json_str(id).at && fetch_event(e, room, id->text, &one, NULL)) AZA_PUSH(&pinned, one);
    }
  }
  if (good || !e->closed) chat_let_go(e, room);
  if (view_is(e, key, opening)) {
    v = map_get(&e->views, aza_str(key));
    if (good) v->kind = kind, v->from = from, v->pinned = pinned, pinned = (Events){0}, v->dirty = true;
  } else good = problem(p, CANCELLED, "Cancelled");
  events_free(&pinned), aza_arena_free(&arena);
  return good;
}

static bool nothing_here(Engine *e, AzaStr room) {
  const Chat *c = chat_of(e, room);
  return c && !c->events.count && !runs_complete(&c->rec);
}

static void after_room(Engine *e, const Opening *o, AzaStr room) {
  AzaArena arena = {0};
  room = aza_put_str(&arena, room);
  bool empty = nothing_here(e, room), added = !texts_have(&e->subscribed, room);
  if (added) AZA_PUSH(&e->subscribed, ((AzaStr){aza_text(room), room.length}));
  // Several rooms can be passed in a moment: each shows what's here, and the server is asked only for the one that stays.
  if ((empty || added) && (empty || engine_rest(e, 32)) && view_is(e, o->key, o->opening)) {
    sync_wake(e);
    if (empty) {
      view_paging(e, o->key, PAGING_ON);
      if (nothing_here(e, room)) page_back(e, room, 32, NULL);
      const Chat *c = chat_of(e, room);
      if (view_is(e, o->key, o->opening)) view_paging(e, o->key, c && runs_complete(&c->rec) ? PAGING_START : PAGING_NO);
    }
  }
  aza_arena_free(&arena);
}

static void after_thread(Engine *e, const Opening *o, AzaStr room, AzaStr root) {
  AzaArena arena = {0};
  room = aza_put_str(&arena, room), root = aza_put_str(&arena, root);
  const Event *got = NULL;
  if (fetch_event(e, room, root, &got, NULL)) aza_snap_drop(got);
  Events stored = {0};
  if (view_is(e, o->key, o->opening)) {
    chat_changed(e, room);
    AWAY(e) archive_about(e->store, room, root, &stored, NULL);
  }
  if (view_is(e, o->key, o->opening)) {
    Thread *t = thread_of(e, root);
    size_t kept = 0;
    for (size_t i = 0; i < stored.count; i++) {
      if (event_thread(stored.items[i]).at && aza_same(event_thread(stored.items[i]), root)) stored.items[kept++] = stored.items[i];
      else aza_snap_drop(stored.items[i]);
    }
    stored.count = kept;
    if (!t->asked && t->events.count < kept) events_free(&t->events), t->events = stored, stored = (Events){0};
    chat_changed(e, room);
  }
  events_free(&stored);
  // All of it is here, unless the chat's history is still on its way.
  for (bool done = false; !done && view_is(e, o->key, o->opening);) {
    const Chat *c = chat_of(e, room);
    if (!c || runs_complete(&c->rec) || !thread_back(e, room, root, &done, NULL)) break;
  }
  aza_arena_free(&arena);
}

static void open_it(Engine *e, void *of) {
  const Opening *o = of;
  View *v = map_get(&e->views, aza_str(o->key));
  if (!v || v->opening != o->opening) return;
  Problem p = {0};
  bool good = load_view(e, v, o->opening, o->key, &p);
  if (view_is(e, o->key, o->opening)) {
    v = map_get(&e->views, aza_str(o->key));
    if (!good) v->failed = p, p = (Problem){0};
    feeds_wake(e, "timeline:", aza_str(o->key));
    if (good && !e->stopped && v->kind == VIEW_ROOM) after_room(e, o, v->room);
    else if (good && !e->stopped && v->kind == VIEW_THREAD) after_thread(e, o, v->room, v->detail);
  }
  problem_free(&p);
}

bool view_open(Engine *e, const char *key, uint64_t *opening, Problem *p) {
  View *v = map_get(&e->views, aza_str(key));
  if (v && !v->failed.is) { v->watchers++, *opening = v->opening; return true; }
  AzaStr rest = aza_str(key), room = aza_split(&rest, S("|"));
  if (!chat_of(e, room)) return problem(p, INVALID, "Unknown room %.*s", AZA_ARG(room));
  if (v) map_take(&e->views, aza_str(key)), view_free(v);
  v = AZA_NEW(View);
  v->key = aza_text(aza_str(key)), v->room = (AzaStr){v->key, room.length}, v->detail = rest.at ? aza_str(v->key + room.length + 1) : AZA_NONE;
  v->opening = *opening = ++e->openings, v->watchers = 1, v->from = INT64_MIN, v->dirty = true;
  map_put(&e->views, aza_str(key), v);
  Opening *o = AZA_NEW(Opening);
  *o = (Opening){aza_text(aza_str(key)), v->opening};
  engine_go(e, open_it, o, free_opening);
  return true;
}

void view_close(Engine *e, const char *key, uint64_t opening) {
  View *v = map_get(&e->views, aza_str(key));
  if (!v || v->opening != opening || --v->watchers > 0) return;
  map_take(&e->views, aza_str(key));
  if (!v->detail.at) {
    for (size_t i = 0; i < e->subscribed.count; i++) if (aza_same(e->subscribed.items[i], v->room)) {
      free((char *)e->subscribed.items[i].at);
      e->subscribed.items[i] = e->subscribed.items[--e->subscribed.count];
      break;
    }
    pages_forget(e, v->room);
  } else if (v->kind == VIEW_THREAD) thread_free(map_take(&e->threads, v->detail));
  Chat *c = chat_of(e, v->room);
  if (c) c->leases++, chat_let_go(e, v->room);
  view_free(v);
}

void typing_tell(Engine *e, AzaStr room) {
  const Chat *c = chat_of(e, room);
  AzaBuf b = {0};
  AzaJsonOut o = {.buf = &b};
  aza_json_open_list(&o);
  for (size_t i = 0; c && i < c->typing.count; i++) aza_json_put_str(&o, c->typing.items[i]);
  aza_json_close_list(&o);
  feeds_set(e, "typing:", room, aza_all(&b));
  aza_free(&b);
}

// A look at a room's end that opens nothing: it asks the server for nothing and says nothing of having read it.
RowList preview_rows(Engine *e, AzaStr room, Problem *p) {
  RowList out = {0};
  if (e->stopped || map_has(&e->views, room) || !chat_load(e, room, p)) return out;
  View v = {.kind = VIEW_ROOM, .room = room, .from = INT64_MIN, .dirty = true};
  RowList all = rows_of(e, &v);
  // The last dozen messages, and what's between them.
  size_t from = all.count;
  for (int left = 12; from && left; from--) left -= cell_at(all.items[from - 1]->cells, 0, 1).n == 0;
  if (from && cell_at(all.items[from - 1]->cells, 0, 1).n == 1) from--;
  for (size_t i = 0; i < all.count; i++) {
    if (i >= from) AZA_PUSH(&out, all.items[i]);
    else aza_snap_drop(all.items[i]);
  }
  free(all.items), map_free(&v.made, free_made);
  chat_let_go(e, room);
  return out;
}
