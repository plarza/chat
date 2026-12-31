// A chat from its first message to its last, as one thing: its pages (archive_pages.c), and after them its newest messages, live (timeline.c). Where one
// ends and the other begins is settled when a chat is opened, and stays while it's open.
//
// Pages are read from the store by whoever draws them, on their own thread. What a page doesn't say itself is kept here for them (`People`): who
// everyone is now, whose receipt is where, and what you just did that the server hasn't confirmed.

#include <stdlib.h>

#include "../.deps/protocol/c/base/snap.h"
#include "engine.h"

enum { LIVE = 128 };  // of the newest events are live: more than a screenful, so opening reads no page

// ---- where the live end begins

// At the earliest after the newest gap that sync left. Across it, the message before would stand right above one from much later, as if nothing were
// missing; pages say what's still to come.
static int64_t after_gap(const Room *r) {
  int i = runs_gap(r);
  return i < 0 ? INT64_MIN : page_start(page_of(r->chunks.items[i].lo));
}

static void keep_from(Chat *c, int64_t from) {
  size_t gone = 0;
  while (gone < c->events.count && c->events.items[gone]->rec.seq < from) aza_snap_drop(c->events.items[gone++]);
  if (gone) memmove(c->events.items, c->events.items + gone, (c->events.count - gone) * sizeof *c->events.items), c->events.count -= gone;
  c->floor = from, c->revision++;
}

// Sync skipped ahead in a chat that may be open: its live end begins there now, and what was live before is in pages.
void pages_skipped(Engine *e, AzaStr room) {
  Chat *c = chat_of(e, room);
  int64_t from = c ? after_gap(&c->rec) : 0;
  bool open = false;
  if (c) MAP_EACH(k, &e->views) {
    View *v = k->value;
    if (v->kind == VIEW_ROOM && aza_same(v->room, room) && v->from < from) v->from = from, v->dirty = open = true;
  }
  if (open && c->floor < from) keep_from(c, from);
}

// Has every event from `from` on in memory, and none before.
static bool load_from(Engine *e, AzaStr room, int64_t from, Problem *p) {
  Chat *c = chat_of(e, room);
  int64_t floor = c ? c->floor : INT64_MAX;
  Events older = {0};
  AzaError error = {0};
  bool good = true;
  if (floor > from) AWAY(e) good = archive_range(e->store, room, from, floor, true, UINT32_MAX, &older, &error);
  if (!good) problem_of(p, &error);
  c = chat_of(e, room);
  if (good && c && c->floor == floor && !engine_over(e, p)) {
    // What was placed here and isn't stored yet goes over what the store answered.
    Events all = {0};
    size_t i = 0;
    for (size_t k = 0; k < c->unsaved.count; k++) {
      const Event *one = c->unsaved.items[k];
      if (one->rec.seq < from || one->rec.seq >= floor) continue;
      for (i = 0; i < older.count && older.items[i]->rec.seq < one->rec.seq;) i++;
      if (i < older.count && older.items[i]->rec.seq == one->rec.seq) aza_snap_drop(older.items[i]), older.items[i] = aza_snap_hold(one);
      else {
        AZA_PUSH(&older, aza_snap_hold(one));
        memmove(older.items + i + 1, older.items + i, (older.count - 1 - i) * sizeof *older.items), older.items[i] = one;
      }
    }
    for (i = 0; i < older.count; i++) AZA_PUSH(&all, older.items[i]);
    for (i = 0; i < c->events.count; i++) AZA_PUSH(&all, c->events.items[i]);
    free(older.items), free(c->events.items), older = (Events){0};
    c->events = all, c->loaded = true;
    keep_from(c, from);
  }
  events_free(&older);
  return good && !engine_over(e, p);
}

// Has a chat's live end in memory, from the start of a page. `from` is where that is, or INT64_MIN when that's all there is.
bool pages_live(Engine *e, AzaStr room, int64_t *from, Problem *p) {
  const Chat *c = chat_of(e, room);
  if (!c) return problem(p, CANCELLED, "Cancelled");
  bool whole = runs_complete(&c->rec), good;
  int64_t gap = after_gap(&c->rec), first = c->rec.chunks.count ? c->rec.chunks.items[c->rec.chunks.count - 1].lo : (int64_t)1 << 32 | (int64_t)1 << 31;
  Events newest = {0};
  AzaError error = {0};
  AWAY(e) good = archive_events_before(e->store, room, INT64_MAX, LIVE, &newest, &error);
  if (!good) return problem_of(p, &error);
  *from = INT64_MIN;
  if (newest.count == LIVE || !whole) {
    // What comes before goes to pages, so an open chat whose history is on its way doesn't gather it all here.
    *from = page_start(page_of(newest.count ? newest.items[0]->rec.seq : first));
    if (*from < gap) *from = gap;
  }
  events_free(&newest);
  return load_from(e, room, *from, p);
}

// ---- what pages are shown with

typedef struct {
  uint64_t members, generation;
  bool met, whole, looking;
  Seen *receipts;            // with users from malloc
  size_t receipt_count;
  Map at;                    // events receipts are at that are no longer in memory → their place, int64_t *, or NULL: nowhere
  char *mine;                // what you did that isn't confirmed, as text to compare
  // Shown over the pages it changes.
  Events pending;
  Map gone;
  AZA_LIST(int64_t) pages;
} Met;

void met_free(void *of) {
  Met *m = of;
  if (!m) return;
  for (size_t i = 0; i < m->receipt_count; i++) free((char *)m->receipts[i].user.at);
  free(m->receipts), map_free(&m->at, free), free(m->mine), events_free(&m->pending), map_free(&m->gone, NULL), free(m->pages.items);
  free(m);
}

static int latest_first(const void *a, const void *b) {
  uint64_t x = ((const Seen *)a)->ts, y = ((const Seen *)b)->ts;
  return (x < y) - (x > y);
}

static void give(Engine *e, AzaStr room, Chat *c, const Met *m) {
  People *p = people_new();
  AzaArena *arena = &p->arena;
  MAP_EACH(k, &room_names(&c->rec)->by_user) {
    const Named *n = k->value;
    Named *copy = AZA_PUT(arena, Named);
    *copy = (Named){aza_put_str(arena, n->name), aza_put_str(arena, n->picture), AZA_NONE, n->twice};
    map_put(&p->names, k->key, copy);
  }
  MAP_EACH(k, &derived_of(e)->ignored) map_put(&p->ignored, k->key, NULL);
  MAP_EACH(k, &m->gone) map_put(&p->gone, k->key, NULL);
  p->receipts.items = AZA_PUTS(arena, Seen, m->receipt_count), p->receipts.count = m->receipt_count;
  for (size_t i = 0; i < m->receipt_count; i++) p->receipts.items[i] = (Seen){m->receipts[i].seq, aza_put_str(arena, m->receipts[i].user), m->receipts[i].ts};
  if (m->receipt_count) qsort(p->receipts.items, m->receipt_count, sizeof *p->receipts.items, latest_first);
  p->whole = m->whole;
  for (size_t i = 0; i < m->pending.count; i++) AZA_PUSH(&p->pending, aza_snap_hold(m->pending.items[i]));
  p->pages.items = AZA_PUTS(arena, int64_t, m->pages.count), p->pages.count = m->pages.count;
  if (m->pages.count) memcpy(p->pages.items, m->pages.items, m->pages.count * sizeof *m->pages.items);
  archive_meet(e->store, room, p);
}

static void look_up(Engine *e, void *of) {  // where the events are that receipts are at
  AzaStr room = aza_str(of);
  Met *m = map_get(&e->pages, room);
  const Chat *c = chat_of(e, room);
  if (!m || !c) return;
  AzaArena arena = {0};
  Texts wanted = {0};
  MAP_EACH(k, &c->rec.receipts) {
    AzaStr id = ((const Receipt *)k->value)->event;
    if (!aza_same(k->key, e->me) && !map_has(&m->at, id) && !chat_find(c, id)) AZA_PUSH(&wanted, aza_put_str(&arena, id));
  }
  Map found = {0};
  AWAY(e) archive_positions(e->store, room, &wanted, &found, NULL);
  if ((m = map_get(&e->pages, room))) {
    m->looking = false;
    for (size_t i = 0; i < wanted.count; i++) if (!map_has(&m->at, wanted.items[i])) map_put(&m->at, wanted.items[i], map_get(&found, wanted.items[i])), map_has(&found, wanted.items[i]) ? map_put(&found, wanted.items[i], NULL) : NULL;
    pages_meet(e, room);
  }
  map_free(&found, free), free(wanted.items), aza_arena_free(&arena);
}

static void show_mine(Engine *e, void *of) {  // what you did to messages in pages (a reaction, an edit, a deletion) shows at once
  AzaStr room = aza_str(of);
  AzaArena arena = {0};
  Events pending = {0};
  Texts gone = {0}, about = {0};
  send_folds(e, room, &pending);
  MAP_EACH(k, &e->taken_back) AZA_PUSH(&gone, aza_put_str(&arena, k->key));
  Keeps kept = {0};
  AWAY(e) archive_by_id(e->store, &arena, &gone, &kept, NULL);
  Map left = {0};
  Abouts of_one = {0};
  for (size_t i = 0; i < pending.count; i++) event_about(pending.items[i], &arena, &of_one);
  for (size_t i = 0; i < kept.count; i++) {
    const Event *one = kept.items[i].event;
    if (!aza_same(kept.items[i].room, room) || one->redacted) continue;  // what's gone and known to be needs nothing more
    map_put(&left, one->id, NULL);
    AZA_PUSH(&about, one->id);
    event_about(one, &arena, &of_one);
  }
  for (size_t i = 0; i < of_one.count; i++) AZA_PUSH(&about, of_one.items[i].id);
  Map at = {0};
  AWAY(e) archive_positions(e->store, room, &about, &at, NULL);
  Met *m = map_get(&e->pages, room);
  Chat *c = chat_of(e, room);
  if (m && c && !e->closed) {
    AZA_LIST(int64_t) changed = {0}, pages = {0};
    for (size_t i = 0; i < m->pages.count; i++) AZA_PUSH(&changed, m->pages.items[i]);
    MAP_EACH(k, &at) {
      int64_t page = page_of(*(int64_t *)k->value);
      bool there = false;
      for (size_t i = 0; i < pages.count && !there; i++) there = pages.items[i] == page;
      if (!there) { AZA_PUSH(&pages, page); AZA_PUSH(&changed, page); }
    }
    if (changed.count) {
      events_free(&m->pending), map_free(&m->gone, NULL), free(m->pages.items);
      m->pending = pending, pending = (Events){0}, m->gone = left, left = (Map){0};
      m->pages.items = pages.items, m->pages.count = pages.count, m->pages.room = pages.room, pages.items = NULL;
      give(e, room, c, m);
      pages_announce(e, room, changed.items, changed.count);
    }
    free(changed.items), free(pages.items);
  }
  events_free(&pending), keeps_free(&kept), map_free(&at, free), map_free(&left, NULL), free(gone.items), free(about.items), free(of_one.items), aza_arena_free(&arena);
}

// Keeps what pages are shown with as the chat has it now. Called when a chat that's open is worked out again.
void pages_meet(Engine *e, AzaStr room) {
  Chat *c = chat_of(e, room);
  if (!c || (c->floor == INT64_MIN && runs_complete(&c->rec))) return;  // it has no pages
  Met *m = map_get(&e->pages, room);
  if (!m) map_put(&e->pages, room, m = AZA_NEW(Met));
  Seen *now = AZA_ARRAY(Seen, c->rec.receipts.count + 1);
  size_t count = 0;
  bool missing = false;
  MAP_EACH(k, &c->rec.receipts) {
    const Receipt *r = k->value;
    if (aza_same(k->key, e->me) || chat_find(c, r->event)) continue;
    const MapEntry *at = map_find(&m->at, r->event);
    missing |= !at;
    if (at && at->value) now[count++] = (Seen){*(int64_t *)at->value, k->key, r->ts};
  }
  if (missing && !m->looking) m->looking = true, engine_go(e, look_up, aza_text(room), free);
  AzaBuf mine = {0};
  for (size_t i = 0; i < e->sends.count; i++) {
    const Echo *one = e->sends.items[i];
    if (aza_same(one->room, room) && !echo_is_message(one)) aza_add(&mine, one->txn), aza_add_format(&mine, " %d ", one->state);
  }
  MAP_EACH(k, &e->taken_back) aza_add(&mine, k->key), aza_add_byte(&mine, ' ');
  if (!aza_same(aza_str(m->mine), aza_all(&mine))) free(m->mine), m->mine = aza_text(aza_all(&mine)), engine_go(e, show_mine, aza_text(room), free);
  aza_free(&mine);
  uint64_t generation = derived_of(e)->generation;
  bool whole = runs_complete(&c->rec), everyone = !m->met || m->members != c->rec.members_version || m->generation != generation || m->whole != whole, first = !m->met;
  AZA_LIST(int64_t) changed = {0};
  for (int side = 0; side < 2; side++) {  // receipts that came or went, each on its page
    const Seen *a = side ? m->receipts : now, *b = side ? now : m->receipts;
    size_t an = side ? m->receipt_count : count, bn = side ? count : m->receipt_count;
    for (size_t i = 0; i < an; i++) {
      bool same = false;
      for (size_t k = 0; k < bn && !same; k++) same = a[i].seq == b[k].seq && a[i].ts == b[k].ts && aza_same(a[i].user, b[k].user);
      if (!same) AZA_PUSH(&changed, page_of(a[i].seq));
    }
  }
  if (!everyone && !changed.count) { free(now); return; }
  for (size_t i = 0; i < count; i++) now[i].user = (AzaStr){aza_text(now[i].user), now[i].user.length};
  for (size_t i = 0; i < m->receipt_count; i++) free((char *)m->receipts[i].user.at);
  free(m->receipts);
  m->receipts = now, m->receipt_count = count, m->met = true, m->members = c->rec.members_version, m->generation = generation, m->whole = whole;
  give(e, room, c, m);
  int64_t all = -1;
  if (everyone && !first) pages_announce(e, room, &all, 1);
  else pages_announce(e, room, changed.items, changed.count);
  free(changed.items);
}

void pages_forget(Engine *e, AzaStr room) {
  Met *m = map_take(&e->pages, room);
  met_free(m);
  archive_meet(e->store, room, NULL);
}

// A chat has so many more events than are here: its pages for them are there at once, without rows.
void pages_expect(Engine *e, AzaStr room, uint64_t count) {
  const Chat *c = chat_of(e, room);
  if (!c) return;
  int i = runs_gap(&c->rec);
  int64_t lo = i < 0 ? (int64_t)1 << 32 | (int64_t)1 << 31 : c->rec.chunks.items[i].lo, from = lo - (int64_t)count;
  archive_expect(e->store, room, from, lo);
  if (!map_has(&e->pages, room)) return;
  AZA_LIST(int64_t) pages = {0};
  for (int64_t at = page_of(from); at <= page_of(lo); at++) AZA_PUSH(&pages, at);
  pages_announce(e, room, pages.items, pages.count);
  free(pages.items);
}

// ---- older history

bool known_places(Engine *e, AzaStr room, const Texts *ids, Map *out, Problem *p) {
  AzaError error = {0};
  bool good;
  AWAY(e) good = archive_positions(e->store, room, ids, out, &error);
  if (!good) return problem_of(p, &error);
  // And those placed here that aren't stored yet.
  const Chat *c = chat_of(e, room);
  Map wanted = {0};
  for (size_t i = 0; i < ids->count; i++) map_put(&wanted, ids->items[i], NULL);
  const Events *all[] = {c ? &c->unsaved : NULL, c ? &c->events : NULL};
  for (int k = 0; k < 2 && c; k++) for (size_t i = 0; i < all[k]->count; i++) {
    const Event *one = all[k]->items[i];
    if (!map_has(&wanted, one->id)) continue;
    int64_t *at = map_get(out, one->id);
    if (!at) map_put(out, one->id, at = AZA_NEW(int64_t));
    *at = one->rec.seq;
  }
  map_free(&wanted, NULL);
  return !engine_over(e, p);
}

void absorb_members(Engine *e, AzaStr room, const AzaJson *state) {  // of who wrote back then, where nobody knows them yet
  Chat *c = chat_of(e, room);
  AzaArena arena = {0};
  if (c && aza_json_is(state, AZA_LISTED)) AZA_EACH(one, state) {
    AzaStr key = str_at(one, "state_key");
    const Map *members = map_get(&c->rec.state, S("m.room.member"));
    if (!text_is(str_at(one, "type"), "m.room.member") || !key.at || (members && map_has(members, key))) continue;
    room_set_state(&c->rec, S("m.room.member"), key, json_text(&arena, one));
    chat_change(e, room);
  }
  aza_arena_free(&arena);
}

// Events read back from `token`, the newest first, placed below what's here; `next`: where the ones before them are. False when the chat has moved on
// meanwhile: a sync, or another page, got here first.
bool place_back(Engine *e, AzaStr room, AzaStr token, AzaStr next, Record *recs, size_t count, const Map *known, AzaArena *arena) {
  Chat *c = chat_change(e, room);
  if (!c) return false;
  int gap = runs_gap(&c->rec);
  if (token.at ? gap < 0 || !aza_same(c->rec.chunks.items[gap].back, token) : c->rec.chunks.count > 0) return false;
  size_t run = gap < 0 ? 0 : (size_t)gap;
  if (!token.at && !c->loaded) c->loaded = true, c->floor = INT64_MIN;
  Placed *places = AZA_PUTS(arena, Placed, count + 1);
  for (size_t i = 0; i < count; i++) places[i].id = str_at(aza_json_read(arena, recs[i].raw, NULL), "event_id");
  runs_back(&c->rec, run, places, count, next, known);
  size_t n = 0;
  for (size_t i = 0; i < count; i++) if (places[i].placed != NOWHERE) recs[n] = recs[i], recs[n++].seq = places[i].seq;
  send_claim(e, room, recs, n, arena);
  const Event **placed = AZA_PUTS(arena, const Event *, n + 1);
  size_t good = 0;
  for (size_t i = 0; i < n; i++) if ((placed[good] = event_new(&recs[i]))) {
    if (bumps(placed[good]) && placed[good]->ts > c->rec.activity) c->rec.activity = placed[good]->ts;
    good++;
  }
  chat_place(c, placed, good);
  // Joined to what was stored before, the rest of a stream is known.
  return run >= c->rec.chunks.count || text_same(c->rec.chunks.items[run].back, next);
}

bool page_back(Engine *e, AzaStr room, uint32_t limit, Problem *p) {
  Chat *c = chat_of(e, room);
  if (!c) return problem(p, CANCELLED, "Cancelled");
  int gap = runs_gap(&c->rec);
  if (c->rec.chunks.count && gap < 0) return true;
  AzaArena arena = {0};
  AzaStr token = c->rec.chunks.count ? aza_put_str(&arena, c->rec.chunks.items[gap].back) : AZA_NONE;
  AzaStr path = net_path(&arena, "/_matrix/client/v3/rooms/%s/messages?dir=b&limit=%d&filter=%s", room, (int)limit, S("{\"lazy_load_members\":true}"));
  if (token.at) path = CAT(&arena, path, S("&from="), net_path(&arena, "%s", token));
  const AzaJson *v;
  bool good = ask(e, &arena, "GET", path, AZA_NONE, &v, p);
  if (good) {
    const AzaJson *all = aza_json_get(v, "chunk");
    Record *recs = AZA_PUTS(&arena, Record, aza_json_is(all, AZA_LISTED) ? all->count + 1 : 1);
    size_t count = 0;
    Texts ids = {0};
    if (aza_json_is(all, AZA_LISTED)) AZA_EACH(one, all) {
      recs[count].raw = json_text(&arena, one);
      crypto_decrypt(e, room, &recs[count++], &arena);
      if (str_at(one, "event_id").at) AZA_PUSH(&ids, str_at(one, "event_id"));
    }
    AzaStr end = str_at(v, "end");
    if (end.at && token.at && aza_same(end, token)) end = AZA_NONE;
    Map known = {0};
    good = !token.at || known_places(e, room, &ids, &known, p);
    if (good && !e->closed) {
      absorb_members(e, room, aza_json_get(v, "state"));
      uint64_t claimed = e->claimed;
      place_back(e, room, token, end, recs, count, &known, &arena);
      c = chat_of(e, room);
      if (c) c->leases++, chat_let_go(e, room);
      Batch *b = batch_new();
      if (e->claimed != claimed) send_put(b, e);
      good = engine_save(e, b, false, p);
      if (good) chat_changed(e, room);
    }
    map_free(&known, free), free(ids.items);
  }
  aza_arena_free(&arena);
  return good;
}

// ---- made again
// Stale pages, those of an open chat first, for as long as there are any.

enum { ENDS_MS = 1 << 16 };  // the last pages of a chat change with each message, so they're made now and then

void pages_run(Engine *e, void *of) {
  (void)of;
  int ends = 0;
  uint64_t ended = aza_ticks_ms(), again = 0;
  while (!e->closed) {
    AzaArena arena = {0};
    AzaStr open = AZA_NONE;
    MAP_EACH(k, &e->views) if (((View *)k->value)->kind <= VIEW_ROOM) open = aza_put_str(&arena, ((View *)k->value)->room);
    Mades made = {0};
    AzaError error = {0};
    bool good;
    e->pages_stale = false;
    AWAY(e) good = archive_index(e->store, &arena, e->me, open, 8, ends == 1, &made, &error);  // few at a time: a message being stored waits for these
    if (!good) aza_log("making pages failed: %s", error.message);
    for (size_t i = 0; i < made.count && !e->closed; i++) pages_announce(e, made.items[i].room, &made.items[i].at, 1);
    bool any = made.count;
    free(made.items);
    if (e->closed) { aza_arena_free(&arena); break; }
    uint64_t wait = UINT64_MAX;
    if (!any && !history_pending(e, NULL)) {
      if (!ends) { ends = 1; aza_arena_free(&arena); continue; }
      ends = 2;
      if (aza_ticks_ms() >= again) {
        int more = pictures_some(e, open);
        if (more > 0) any = true;
        else if (more < 0) again = aza_ticks_ms() + (1 << 16);
      }
      if (again > aza_ticks_ms()) wait = again - aza_ticks_ms();
    }
    aza_arena_free(&arena);
    if (any) continue;
    UNTIL(e, wait < 1ull << 40 ? wait : 1ull << 40, e->pages_stale);
    if (e->pages_stale) engine_rest(e, 256);  // what woke this may be the first of many
    if (ends == 2 && aza_ticks_ms() - ended > ENDS_MS) ends = 0, ended = aza_ticks_ms();
  }
}
