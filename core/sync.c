// Sliding sync, with one place in it for the account. What a response says is made part of what's here, shown, and stored with the place it moved to as
// one: whatever stops it, it goes on from what is stored.

#include <stdlib.h>

#include "../.deps/protocol/c/base/snap.h"
#include "engine.h"
#include "pack.h"

#define PATH "/_matrix/client/unstable/org.matrix.simplified_msc3575/sync"

// What the list sorts by: what someone said, not who reacted.
static const char *const BUMPS[] = {"m.room.message", "m.room.encrypted", "m.sticker", "m.call.invite", "m.poll.start", "m.room.create", "m.rtc.notification", "org.matrix.msc4075.rtc.notification", NULL};
bool bumps(const Event *e) { return text_any(e->kind, BUMPS) || e->encrypted; }

// ---- asking

static const char STATE[] =
  "[[\"m.room.create\",\"\"],[\"m.room.name\",\"\"],[\"m.room.avatar\",\"\"],[\"m.room.topic\",\"\"],[\"m.room.canonical_alias\",\"\"],[\"m.room.encryption\",\"\"],[\"m.room.join_rules\",\"\"],"
  "[\"m.room.history_visibility\",\"\"],[\"m.room.power_levels\",\"\"],[\"m.room.pinned_events\",\"\"],[\"m.room.tombstone\",\"\"],[\"m.space.child\",\"*\"],[\"m.space.parent\",\"*\"],"
  "[\"org.matrix.msc3401.call.member\",\"*\"],[\"m.call.member\",\"*\"],[\"im.ponies.room_emotes\",\"*\"],[\"m.bridge\",\"*\"],[\"uk.half-shot.bridge\",\"*\"],[\"m.room.member\",\"$ME\"],[\"m.room.member\",\"$LAZY\"]]";

static AzaStr request(Engine *e, AzaArena *arena) {
  AzaBuf b = {0};
  AzaJsonOut o = {.buf = &b};
  aza_json_open(&o);
  aza_json_key(&o, "conn_id"), aza_json_put_text(&o, "chat");
  aza_json_key(&o, "lists"), aza_json_open(&o), aza_json_key(&o, "all"), aza_json_open(&o);
  aza_json_key(&o, "ranges"), aza_json_open_list(&o), aza_json_open_list(&o), aza_json_put_int(&o, 0), aza_json_put_uint(&o, (e->sync.count > 128 ? e->sync.count : 128) - 1), aza_json_close_list(&o), aza_json_close_list(&o);
  aza_json_key(&o, "timeline_limit"), aza_json_put_int(&o, 5), aza_json_key(&o, "required_state"), aza_json_put_raw(&o, aza_str(STATE)), aza_json_key(&o, "include_heroes"), aza_json_put_bool(&o, true);
  aza_json_key(&o, "bump_event_types"), aza_json_open_list(&o);
  for (int i = 0; BUMPS[i]; i++) aza_json_put_text(&o, BUMPS[i]);
  aza_json_close_list(&o), aza_json_close(&o), aza_json_close(&o);
  aza_json_key(&o, "room_subscriptions"), aza_json_open(&o);
  for (size_t i = 0; i < e->subscribed.count; i++) {
    aza_json_key_str(&o, e->subscribed.items[i]), aza_json_open(&o);
    aza_json_key(&o, "timeline_limit"), aza_json_put_int(&o, 32), aza_json_key(&o, "required_state"), aza_json_put_raw(&o, aza_str(STATE)), aza_json_key(&o, "include_heroes"), aza_json_put_bool(&o, true);
    aza_json_close(&o);
  }
  aza_json_close(&o);
  aza_json_key(&o, "extensions");
  aza_json_put_raw(&o, json_of(arena, "{\"to_device\":{\"enabled\":true,\"since\":%s,\"limit\":300},\"e2ee\":{\"enabled\":true},\"account_data\":{\"enabled\":true,\"lists\":[\"*\"],\"rooms\":[\"*\"]},"
                                      "\"receipts\":{\"enabled\":true,\"lists\":[\"*\"],\"rooms\":[\"*\"]},\"typing\":{\"enabled\":true,\"lists\":[\"*\"],\"rooms\":[\"*\"]}}", aza_str(e->sync.to_device)));
  aza_json_close(&o);
  AzaStr s = aza_put_str(arena, aza_all(&b));
  aza_free(&b);
  return s;
}

// What it waits on can be cut short, to ask at once: a room was opened, the network is back.
void sync_wake(Engine *e) {
  e->poke = true;
  if (e->polling) aza_cancel(e->polling);
  engine_news(e);
}

static bool step(Engine *e, bool probe, Problem *p) {
  AzaArena arena = {0};
  AzaStr path = e->sync.pos ? CAT(&arena, S(PATH "?pos="), net_path(&arena, "%s", aza_str(e->sync.pos)), probe ? S("&timeout=0") : S("&timeout=30000")) : S(PATH "?timeout=0"), body = request(e, &arena);
  AzaAnswer answer;
  AzaCancel *cancel = aza_cancel_new(e->life);
  e->polling = cancel, e->poke = false;
  bool good;
  AWAY(e) good = net_send(e->net, &(Call){.method = "POST", .path = path, .body = body, .timeout_ms = probe ? 10000 : 45000, .cancel = cancel}, &answer, p);
  e->polling = NULL;
  aza_cancel_drop(cancel);
  good = good && !engine_over(e, p) && !e->stopped && sync_apply(e, aza_all(&answer.body), p);
  aza_answer_free(&answer), aza_arena_free(&arena);
  return good;
}

void session_over(Engine *e, bool soft) {
  if (!strcmp(e->status.sync, "terminated")) return;
  e->stopped = true;
  engine_status(e, "terminated", false, soft ? "Your server signed you out. Sign in again." : "Signed out");
  feeds_event(e, "signedOut", AZA_NONE, soft ? S("{\"soft\":true}") : S("{\"soft\":false}"));
}

void sync_run(Engine *e, void *of) {
  (void)of;
  uint32_t failures = 0;
  while (!e->stopped && !e->closed) {
    Problem p = {0};
    bool soft;
    if (net_over(e->net, &soft)) { session_over(e, soft); break; }
    bool good = step(e, failures > 0, &p);
    if (e->closed || e->stopped) { problem_free(&p); break; }
    if (good) failures = 0, engine_status(e, "running", false, NULL);
    else if (p.is == SIGNED_OUT) session_over(e, p.soft);
    else if (p.is == CANCELLED) {}
    else if (!strcmp(p.code, "M_UNKNOWN_POS") && e->sync.pos) free(e->sync.pos), e->sync.pos = NULL, engine_status(e, "running", true, NULL);
    else {
      if (problem_passes(&p)) engine_status(e, "offline", false, NULL);
      else aza_log("sync stopped: %d %s", p.status, p.code), engine_status(e, "error", false, p.message);
      failures++;
      // One that only took too long is looked at again right away.
      uint64_t wait = failures == 1 && p.timed_out ? 0 : 250ull << (failures < 7 ? failures : 7);
      if (p.retry_ms.is && p.retry_ms.n > wait) wait = p.retry_ms.n;
      e->poke = false;
      UNTIL(e, wait < 30000 ? wait : 30000, e->poke || e->stopped);
    }
    problem_free(&p);
  }
}

// ---- what it says

typedef struct { Map changed, track; Texts leases; bool account; } Frame;

static bool room_header(Room *r, const AzaJson *v) {  // answers whether who's in it changed
  uint64_t members = r->members_version;
  AzaStr is = str_at(v, "membership");
  const AzaJson *invite = aza_json_get(v, "invite_state"), *field;
  if (!aza_json_is(invite, AZA_LISTED)) invite = aza_json_get(v, "stripped_state");
  if (is.at) r->membership = membership_from(is);
  else if (aza_json_is(invite, AZA_LISTED)) r->membership = INVITED;
#define TAKE(field_name, into) if ((field = aza_json_get(v, field_name)) && !aza_json_is_null(field)) { AzaStr was = into; into = (AzaStr){aza_text(aza_json_str(field)), aza_json_str(field).length}; free((char *)was.at); }
  TAKE("name", r->server_name)
  TAKE("avatar", r->server_picture)
#undef TAKE
  const AzaJson *heroes = aza_json_get(v, "heroes");
  if (aza_json_is(heroes, AZA_LISTED)) {
    for (size_t i = 0; i < r->heroes.count; i++) free((char *)r->heroes.items[i].user.at), free((char *)r->heroes.items[i].name.at), free((char *)r->heroes.items[i].picture.at);
    r->heroes.count = 0;
#define KEEP(s) ((AzaStr){aza_text(s), (s).length})
    AZA_EACH(h, heroes) if (str_at(h, "user_id").at) AZA_PUSH(&r->heroes, ((Hero){KEEP(str_at(h, "user_id")), KEEP(str_at(h, "displayname")), KEEP(str_at(h, "avatar_url"))}));
  }
  field = aza_json_get(v, "is_dm");
  if (field && !aza_json_is_null(field)) r->dm = aza_json_true(field);
  json_uint(aza_json_get(v, "joined_count"), &r->joined), json_uint(aza_json_get(v, "invited_count"), &r->invited);
  json_uint(aza_json_get(v, "notification_count"), &r->notifications), json_uint(aza_json_get(v, "highlight_count"), &r->highlights);
  uint64_t bump;
  if (json_uint(aza_json_get(v, "bump_stamp"), &bump) && bump > r->bump) r->bump = bump;
  AzaArena arena = {0};
  if (aza_json_is(invite, AZA_LISTED)) {
    for (size_t i = 0; i < r->stripped.count; i++) free((char *)r->stripped.items[i].at);
    r->stripped.count = 0, r->state_version++;
    AZA_EACH(s, invite) { AzaStr json = json_text(&arena, s); AZA_PUSH(&r->stripped, KEEP(json)); }
  }
#undef KEEP
  const AzaJson *state = aza_json_get(v, "required_state");
  if (aza_json_is(state, AZA_LISTED)) AZA_EACH(s, state) if (str_at(s, "type").at && str_at(s, "state_key").at) room_set_state(r, str_at(s, "type"), str_at(s, "state_key"), json_text(&arena, s));
  aza_arena_free(&arena);
  return members != r->members_version;
}

static AzaStr redaction_of(AzaArena *arena, const Event *one) {
  if (!text_is(one->kind, "m.room.redaction")) return AZA_NONE;
  AzaStr id = text_or(str_at(one->content, "redacts"), str_at(one->more, "redacts"));
  return id.at ? id : str_at(aza_json_read(arena, one->rec.raw, NULL), "redacts");
}

typedef struct { AzaStr target, by; } Gone;

static bool sync_room(Engine *e, Frame *f, AzaStr id, const AzaJson *v, Problem *p) {
  AzaArena arena = {0};
  if (!chat_of(e, id)) chat_make(e, id, JOINED);
  const AzaJson *timeline = aza_json_get(v, "timeline");
  size_t count = 0, most = aza_json_is(timeline, AZA_LISTED) ? timeline->count : 0;
  Record *recs = AZA_PUTS(&arena, Record, most + 1);
  Placed *places = AZA_PUTS(&arena, Placed, most + 1);
  bool good = true;
  if (most) {
    if (!chat_load(e, id, p)) { aza_arena_free(&arena); return false; }
    AZA_PUSH(&f->leases, ((AzaStr){aza_text(id), id.length}));
    AZA_EACH(one, timeline) {
      AzaStr event = str_at(one, "event_id");
      if (!event.at) continue;
      bool hidden = map_has(&e->taken_back, event);
      recs[count] = (Record){.raw = json_text(&arena, one), .redacted_by = hidden ? S("local") : AZA_NONE};
      if (!hidden) crypto_decrypt(e, id, &recs[count], &arena);
      places[count++].id = event;
    }
  }
  Map known = {0};
  Chat *c = chat_of(e, id);
  if (count && c && c->rec.chunks.count) {
    Texts ids = {0};
    for (size_t i = 0; i < count; i++) AZA_PUSH(&ids, places[i].id);
    good = known_places(e, id, &ids, &known, p);
    free(ids.items);
  }
  good = good && !engine_over(e, p);
  AZA_LIST(Gone) gone = {0};
  bool skipped = false;
  if (good && (c = chat_change(e, id))) {
    bool members = room_header(&c->rec, v), watched = texts_have(&e->watched, id);
    if (count) {
      size_t runs = c->rec.chunks.count;
      uint64_t was = c->rec.members_version;
      runs_sync(&c->rec, places, count, aza_json_true(aza_json_get(v, "limited")), str_at(v, "prev_batch"), &known);
      skipped = runs && c->rec.chunks.count > runs;
      for (size_t i = 0; i < count; i++) {
        recs[i].seq = places[i].seq;
        const AzaJson *raw = places[i].placed == NOWHERE ? NULL : aza_json_read(&arena, recs[i].raw, NULL);
        if (raw && text_same(str_at(raw, "sender"), e->me)) recs[i].txn = str_at(aza_json_get(raw, "unsigned"), "transaction_id");
      }
      send_claim(e, id, recs, count, &arena);
      const Event **placed = AZA_PUTS(&arena, const Event *, count);
      size_t n = 0;
      for (size_t i = 0; i < count; i++) {
        const Event *one = places[i].placed == NOWHERE ? NULL : event_new(&recs[i]);
        if (!one) continue;
        placed[n++] = one;
        if (bumps(one) && one->ts > c->rec.activity) c->rec.activity = one->ts;
        if (places[i].placed != NEWER) continue;  // only what's new says how the room is now
        if (one->state_key.at && !one->redacted) room_set_state(&c->rec, one->kind, one->state_key, one->rec.raw);
        AzaStr target = redaction_of(&arena, one);
        if (target.at) {
          map_take(&e->taken_back, target);
          AZA_PUSH(&gone, ((Gone){aza_put_str(&arena, target), aza_put_str(&arena, one->id)}));
        }
        if (watched)
          feeds_event(e, "roomEvent:", id, json_of(&arena, "{\"content\":%r,\"event_id\":%s,\"origin_server_ts\":%u,\"room_id\":%s,\"sender\":%s%r,\"type\":%s,\"unsigned\":%r}", json_text(&arena, one->content), one->id, one->ts, id, one->sender,
                                                  one->state_key.at ? CAT(&arena, S(",\"state_key\":"), json_text(&arena, json_str(&arena, one->state_key))) : S(""), one->kind, one->more ? json_text(&arena, one->more) : S("{}")));
      }
      chat_place(c, placed, n);
      members |= was != c->rec.members_version;
    }
    if (members && room_encrypted(&c->rec)) map_put(&f->track, id, NULL);
  }
  if (good) {
    if (skipped) pages_skipped(e, id);
    for (size_t i = 0; i < gone.count; i++) redacted_there(e, id, gone.items[i].target, gone.items[i].by);
    map_put(&f->changed, id, NULL);
  }
  free(gone.items), map_free(&known, free), aza_arena_free(&arena);
  return good;
}

static void put_data(Map *to, AzaStr kind, AzaStr json) {
  void *was = map_get(to, kind);
  map_put(to, kind, aza_text(json));
  free(was);
}

static void sync_account(Engine *e, Frame *f, const AzaJson *v) {
  AzaArena arena = {0};
  const AzaJson *global = aza_json_get(v, "global"), *rooms = aza_json_get(v, "rooms");
  bool all = false;
  if (aza_json_is(global, AZA_LISTED)) AZA_EACH(one, global) {
    AzaStr kind = str_at(one, "type"), json = json_text(&arena, aza_json_get(one, "content"));
    if (!kind.at) continue;
    f->account = true;
    const char *was = map_get(&e->account, kind);
    if (was && aza_same(aza_str(was), json)) continue;
    all |= text_is(kind, "m.direct") || text_is(kind, "m.ignored_user_list") || text_is(kind, "m.push_rules");
    account_set(e, kind, json);
  }
  if (all) MAP_EACH(k, &e->chats) map_put(&f->changed, k->key, NULL);
  if (aza_json_is(rooms, AZA_OBJECT)) AZA_EACH(room, rooms) {
    Chat *c = chat_of(e, room->key);
    if (c && aza_json_is(room, AZA_LISTED)) AZA_EACH(one, room) {
      AzaStr kind = str_at(one, "type"), json = json_text(&arena, aza_json_get(one, "content"));
      const char *was = kind.at ? map_get(&c->rec.account, kind) : NULL;
      if (!kind.at || (was && aza_same(aza_str(was), json))) continue;
      put_data(&c->rec.account, kind, json);
      chat_change(e, room->key), map_put(&f->changed, room->key, NULL);
    }
  }
  aza_arena_free(&arena);
}

static const char *const READS[] = {"m.read", "m.read.private"};

static bool take_receipts(Engine *e, AzaStr room, const AzaJson *content) {
  Chat *c = chat_of(e, room);
  bool changed = false;
  if (!c || !aza_json_is(content, AZA_OBJECT)) return false;
  Map at = {0};  // event → its place + 1
  for (size_t i = 0; i < c->events.count; i++) map_put(&at, c->events.items[i]->id, (void *)(i + 1));
  AZA_EACH(event, content) for (int k = 0; k < 2; k++) {
    const AzaJson *users = aza_json_get(event, READS[k]);
    if (!aza_json_is(users, AZA_OBJECT) || (k && !aza_json_get(users, e->me.at))) continue;
    AZA_EACH(user, users) {
      AzaStr thread = str_at(user, "thread_id");
      // Only the main timeline's, or one for all of it, places someone in a chat.
      if (thread.at && !text_is(thread, "main")) continue;
      uint64_t ts = 0;
      json_uint(aza_json_get(user, "ts"), &ts);
      Receipt *old = map_get(&c->rec.receipts, user->key);
      size_t a = (size_t)map_get(&at, event->key), b = old ? (size_t)map_get(&at, old->event) : 0;
      bool newer = !old || (a && b ? a > b : a ? true : b ? false : ts >= old->ts);
      if (!newer || (old && aza_same(old->event, event->key))) continue;
      if (!old) map_put(&c->rec.receipts, user->key, old = AZA_NEW(Receipt));
      free((char *)old->event.at), free((char *)old->thread.at);
      *old = (Receipt){.event = {aza_text(event->key), event->key.length}, .thread = {aza_text(thread), thread.length}, .ts = ts};
      changed = true;
    }
  }
  map_free(&at, NULL);
  if (changed) chat_change(e, room);
  return changed;
}

static bool sync_receipts(Engine *e, Frame *f, const AzaJson *rooms, Problem *p) {
  if (aza_json_is(rooms, AZA_OBJECT)) AZA_EACH(room, rooms) {
    const AzaJson *content = aza_json_get(room, "content");
    bool mine = false;
    if (aza_json_is(content, AZA_OBJECT)) AZA_EACH(event, content) for (int k = 0; k < 2; k++) mine |= aza_json_get(aza_json_get(event, READS[k]), e->me.at) != NULL;
    // Where you read up to says how much is unread, for which its events have to be here.
    if (mine && chat_of(e, room->key)) {
      if (!chat_load(e, room->key, p)) return false;
      AZA_PUSH(&f->leases, ((AzaStr){aza_text(room->key), room->key.length}));
    }
    if (take_receipts(e, room->key, content) || mine) map_put(&f->changed, room->key, NULL);
  }
  return true;
}

static void sync_typing(Engine *e, Frame *f, const AzaJson *rooms) {
  if (aza_json_is(rooms, AZA_OBJECT)) AZA_EACH(room, rooms) {
    Chat *c = chat_of(e, room->key);
    const AzaJson *users = aza_json_get(aza_json_get(room, "content"), "user_ids");
    if (!c) continue;
    Texts now = {0};
    if (aza_json_is(users, AZA_LISTED)) AZA_EACH(u, users) if (aza_json_str(u).at && !aza_same(u->text, e->me)) AZA_PUSH(&now, u->text);
    bool same = now.count == c->typing.count;
    for (size_t i = 0; same && i < now.count; i++) same = aza_same(now.items[i], c->typing.items[i]);
    if (!same) {
      for (size_t i = 0; i < c->typing.count; i++) free((char *)c->typing.items[i].at);
      c->typing.count = 0;
      for (size_t i = 0; i < now.count; i++) AZA_PUSH(&c->typing, ((AzaStr){aza_text(now.items[i]), now.items[i].length}));
      typing_tell(e, room->key);
      map_put(&f->changed, room->key, NULL);  // the list says it too
    }
    free(now.items);
  }
}

static Texts keys_of(const Map *m) {
  Texts t = {0};
  MAP_EACH(k, m) AZA_PUSH(&t, k->key);
  return t;
}

static bool publish(Engine *e, Frame *f, char *pos, char *to_device, uint64_t count, bool empty, Problem *p) {
  bool loaded = (empty || e->chats.count >= count) && !e->list_loaded, first = !e->sync.pos;
  if (loaded) e->list_loaded = true;
  if (loaded || first) MAP_EACH(k, &e->chats) map_put(&f->changed, k->key, NULL);
  // Shown first, so that the list's row and count are stored with the place they are from. Said twice after a failure, it's the same.
  Texts changed = keys_of(&f->changed);
  if (loaded && !changed.count) list_refresh(e, &changed);
  else chats_changed(e, &changed);
  char *was[2] = {e->sync.pos, e->sync.to_device};
  uint64_t was_count = e->sync.count, claimed = e->claimed;
  e->sync.pos = pos, e->sync.to_device = to_device, e->sync.count = count;
  Batch *b = batch_new();
  sync_put(b, e);
  if (f->account) account_put(b, e);
  if (claimed) send_put(b, e);
  bool good = engine_save(e, b, false, p);
  // Only what's stored moves the place on.
  if (!good) e->sync.pos = was[0], e->sync.to_device = was[1], e->sync.count = was_count, was[0] = pos, was[1] = to_device;
  else if (e->claimed == claimed) e->claimed = 0;
  free(was[0]), free(was[1]);
  if (good && (first || f->account)) engine_settings(e), presence_follow(e);
  if (good) history_notify(e, &changed);
  free(changed.items);
  return good;
}

bool sync_apply(Engine *e, AzaStr body, Problem *p) {
  AzaArena arena = {0};
  const AzaJson *v = aza_json_read(&arena, body, NULL), *rooms = aza_json_get(v, "rooms"), *x = aza_json_get(v, "extensions"), *to = aza_json_get(x, "to_device");
  AzaStr pos = str_at(v, "pos"), since = str_at(to, "next_batch");
  if (!pos.at) { aza_arena_free(&arena); return problem(p, INVALID, "Malformed data: no place in sync"); }
  uint64_t count = e->sync.count;
  const AzaJson *all = aza_json_get(aza_json_get(v, "lists"), "all");
  if (all) count = 0, json_uint(aza_json_get(all, "count"), &count);
  Frame f = {0};
  bool good = crypto_sync(e, to, aza_json_get(x, "e2ee"), p), empty = !aza_json_is(rooms, AZA_OBJECT) || !rooms->count;
  if (good && !empty) AZA_EACH(room, rooms) if (!(good = sync_room(e, &f, room->key, room, p))) break;
  if (good) sync_account(e, &f, aza_json_get(x, "account_data"));
  good = good && sync_receipts(e, &f, aza_json_get(aza_json_get(x, "receipts"), "rooms"), p);
  if (good) sync_typing(e, &f, aza_json_get(aza_json_get(x, "typing"), "rooms"));
  good = good && !engine_over(e, p) && publish(e, &f, aza_text(pos), aza_text(since.at ? since : aza_str(e->sync.to_device)), count, empty, p);
  for (size_t i = 0; i < f.leases.count; i++) chat_let_go(e, f.leases.items[i]), free((char *)f.leases.items[i].at);
  free(f.leases.items);
  if (good) MAP_EACH(k, &f.track) crypto_track(e, k->key);
  if (good) crypto_synced(e), crypto_pump(e);
  map_free(&f.changed, NULL), map_free(&f.track, NULL), aza_arena_free(&arena);
  return good;
}

// ---- your own presence
// Online while you use the app, away after five minutes without, offline if you don't share it. The screens say when you're here; this tells the server
// when it differs from what it was told last, and never more often than a server takes it: once every ten seconds, your other devices' among them.

enum { AWAY_MS = 300000, APART_MS = 1 << 14 };

static const char *presence_wanted(Engine *e) {
  const char *privacy = account_data(e, "network.aza.chat.privacy");
  AzaArena arena = {0};
  bool hidden = privacy && aza_json_is(aza_json_get(aza_json_read(&arena, aza_str(privacy), NULL), "presence"), AZA_FALSE);
  aza_arena_free(&arena);
  return hidden ? "offline" : aza_ticks_ms() < e->presence.used + AWAY_MS && e->presence.used ? "online" : "unavailable";
}

static void tell_presence(Engine *e, void *of) {
  (void)of;
  while (!e->stopped && !e->closed) {
    const char *want = presence_wanted(e);
    uint64_t now = aza_ticks_ms(), until;
    if (e->presence.told != want) {
      until = e->presence.told_at ? e->presence.told_at + APART_MS : 0;
      if (now >= until) {
        AzaArena arena = {0};
        e->presence.told_at = now;
        bool good = ask(e, &arena, "PUT", net_path(&arena, "/_matrix/client/v3/presence/%s/status", e->me), json_of(&arena, "{\"presence\":%s}", aza_str(want)), NULL, NULL);
        e->presence.told = good ? want : NULL;
        aza_arena_free(&arena);
        continue;
      }
    } else if (!strcmp(want, "online")) until = e->presence.used + AWAY_MS;
    else break;
    UNTIL(e, until - now, presence_wanted(e) != want || e->stopped);
  }
  e->presence.running = false;
}

void presence_active(Engine *e, bool here) {
  e->presence.used = here ? aza_ticks_ms() : 0, e->presence.began |= here;
  presence_follow(e);
}

void presence_follow(Engine *e) {
  // The settings come with the first sync: until then it isn't known whether you share it.
  if (!e->presence.began || !e->sync.pos || e->stopped) return;
  engine_news(e);
  if (e->presence.running) return;
  e->presence.running = true;
  engine_go(e, tell_presence, NULL, NULL);
}
