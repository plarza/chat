// What's written, one transaction for each batch. A run of one room's events goes in together: what they delete of each other is settled first.

#include <stdlib.h>

#include "../.deps/protocol/c/base/snap.h"
#include "archive_inside.h"
#include "pack.h"

enum { TOGETHER = 32 };  // of a page's 256 events, as few as are worth storing in one piece

typedef struct {
  enum { PUT_META, DROP_META, PUT_ROOM, DROP_ROOM, PUT_EVENT, DROP_EVENT, CLEAR_EVENTS, PUT_FILE, DROP_FILE } kind;
  AzaStr key;           // a room's id where it's about one
  AzaBuf value;
  int64_t seq;
  const Event *event;
} Write;
struct Batch { AZA_LIST(Write) writes; AzaArena arena; };

Batch *batch_new(void) { return AZA_NEW(Batch); }
bool batch_empty(const Batch *b) { return !b->writes.count; }
static Write *add(Batch *b, int kind, AzaStr key) {
  AZA_PUSH(&b->writes, ((Write){.kind = kind, .key = aza_put_str(&b->arena, key)}));
  return &b->writes.items[b->writes.count - 1];
}
void batch_meta(Batch *b, const char *key, AzaBuf *value) { add(b, PUT_META, aza_str(key))->value = *value, *value = (AzaBuf){0}; }
void batch_drop_meta(Batch *b, const char *key) { add(b, DROP_META, aza_str(key)); }
void batch_room(Batch *b, const Room *r) { room_pack(&add(b, PUT_ROOM, r->id)->value, r); }
void batch_drop_room(Batch *b, AzaStr room) { add(b, DROP_ROOM, room); }
void batch_event(Batch *b, AzaStr room, const Event *e) { add(b, PUT_EVENT, room)->event = aza_snap_hold(e); }
void batch_drop_event(Batch *b, AzaStr room, int64_t seq) { add(b, DROP_EVENT, room)->seq = seq; }
void batch_clear_events(Batch *b, AzaStr room) { add(b, CLEAR_EVENTS, room); }
void batch_file(Batch *b, AzaStr key, AzaStr bytes) { aza_add(&add(b, PUT_FILE, key)->value, bytes); }
void batch_drop_file(Batch *b, AzaStr key) { add(b, DROP_FILE, key); }

void batch_room_as(Batch *b, AzaStr room, AzaStr record) { aza_add(&add(b, PUT_ROOM, room)->value, record); }

void batch_drop(Batch *b) {
  for (size_t i = 0; i < b->writes.count; i++) {
    aza_free(&b->writes.items[i].value);
    if (b->writes.items[i].event) aza_snap_drop(b->writes.items[i].event);
  }
  free(b->writes.items), aza_arena_free(&b->arena);
  free(b);
}

// ---- one event of a run

typedef struct {
  const Event *event;                                         // held, with what's known about it by now
  int64_t seq, id;
} Line;
typedef AZA_LIST(Line) Lines;
typedef struct { Archive *a; AzaTxn *t; AzaArena arena; int64_t room; Lines lines; Reads reads; } Run;

static const Event *redacted_by(const Event *e, const Event *by) {
  Record rec = e->rec;
  rec.redacted_by = by->id, rec.clear = rec.cause = rec.session = AZA_NONE;
  return event_new(&rec);
}

static bool redacts(const Event *e) { return text_is(e->kind, "m.room.redaction") && !e->redacted; }
static AzaStr redacted_id(Run *r, const Event *e) {
  AzaStr id = text_or(str_at(e->content, "redacts"), str_at(e->more, "redacts"));
  return id.at ? id : str_at(aza_json_read(&r->arena, e->rec.raw, NULL), "redacts");
}

static AzaStr session_of(const Event *e) { return e->rec.cause.at ? e->rec.session : AZA_NONE; }
static void key_waiting(AzaKey *k, AzaStr session, int64_t room, int64_t seq) { k->length = 0, aza_key_str_end(k, session), aza_key_u32(k, (uint32_t)room), aza_key_i64(k, seq); }
static void key_id(AzaKey *k, int64_t id, int64_t room, int64_t seq) { k->length = 0, aza_key_u32(k, (uint32_t)room), aza_key_u64(k, (uint64_t)id), aza_key_i64(k, seq); }

static void forget_place(AzaTxn *t, int64_t room, int64_t seq, const Stored *was, int64_t id, AzaStr session) {  // of what was there, but for what stays
  AzaKey k;
  if (was->hash != id) key_id(&k, was->hash, room, seq), aza_unset(t, T_IDS, aza_key(&k));
  if (was->session.at && !text_same(was->session, session)) key_waiting(&k, was->session, room, seq), aza_unset(t, T_WAITING, aza_key(&k));
}
// Puts it at its place; whether nothing was there.
static bool put_event(Run *r, const Line *l, bool packed) {
  AzaTxn *t = r->t;
  AzaStr session = session_of(l->event);
  AzaKey at, k;
  key_page(&at, r->room, l->seq);
  AzaBuf b = {0}, old = {0};
  AzaStr had = aza_get(t, T_EVENTS, aza_key(&at));
  Stored was;
  bool new = !had.at;
  if (had.at) {
    aza_add(&old, had);
    if (stored_from(aza_all(&old), &was)) forget_place(t, r->room, l->seq, &was, l->id, session);
  }
  if (session.length > 512) session = AZA_NONE;               // none is
  aza_add_byte(&b, (uint8_t)((packed ? STORED_PACKED : 0) | (session.at ? STORED_WAITS : 0)));
  char n[8];
  aza_put_le64(n, (uint64_t)l->id), aza_add(&b, aza_bytes(n, 8));
  if (session.at) aza_add_byte(&b, (uint8_t)session.length), aza_add_byte(&b, (uint8_t)(session.length >> 8)), aza_add(&b, session);
  if (!packed) record_pack(&b, &l->event->rec);
  aza_set(t, T_EVENTS, aza_key(&at), aza_all(&b));
  key_id(&k, l->id, r->room, l->seq);
  if (new || was.hash != l->id) aza_set(t, T_IDS, aza_key(&k), S(""));
  if (session.at) key_waiting(&k, session, r->room, l->seq), aza_set(t, T_WAITING, aza_key(&k), S(""));
  aza_free(&b), aza_free(&old);
  return new;
}

// A page of what is there by itself, once it's whole, or as good as: in one piece. Its events are read already.
static void pack_page(AzaTxn *t, int64_t room, int64_t at, const Line *lines, size_t count) {
  int64_t *seqs = AZA_ARRAY(int64_t, count);
  AzaStr *bytes = AZA_ARRAY(AzaStr, count);
  AzaBuf all = {0}, pressed = {0};
  size_t *ends = AZA_ARRAY(size_t, count);
  for (size_t i = 0; i < count; i++) record_pack(&all, &lines[i].event->rec), seqs[i] = lines[i].seq, ends[i] = all.length;
  for (size_t i = 0; i < count; i++) bytes[i] = aza_bytes(all.at + (i ? ends[i - 1] : 0), ends[i] - (i ? ends[i - 1] : 0));
  pack_write(&pressed, seqs, bytes, count);
  AzaKey k;
  key_page(&k, room, at), aza_set(t, T_PACKS, aza_key(&k), aza_all(&pressed));
  aza_free(&all), aza_free(&pressed), free(seqs), free(bytes), free(ends);
}
void archive_pack(AzaTxn *t, int64_t room, int64_t at) {      // what came one by one
  Reads reads = {.t = t};
  Events all = {0};
  events_between(&reads, room, page_start(at), page_start(at + 1), &all);
  size_t alone = 0;
  AzaKey k;
  for (size_t i = 0; i < all.count; i++) { key_page(&k, room, all.items[i]->rec.seq); AzaStr v = aza_get(t, T_EVENTS, aza_key(&k)); alone += v.length && !(v.at[0] & STORED_PACKED); }
  if (alone >= TOGETHER) {
    Run r = {.t = t, .room = room};
    for (size_t i = 0; i < all.count; i++) AZA_PUSH(&r.lines, ((Line){all.items[i], all.items[i]->rec.seq, id_hash(all.items[i]->id)}));
    pack_page(t, room, at, r.lines.items, r.lines.count);
    for (size_t i = 0; i < all.count; i++) put_event(&r, &r.lines.items[i], true);
    free(r.lines.items);
  }
  events_free(&all), reads_done(&reads);
}

// What a redaction deletes, stored before it: from here on it's stored as deleted.
static void delete_stored(Run *r, AzaStr id, const Event *by) {
  int64_t seq, hash = id_hash(id);
  if (!place_of(r->t, r->room, hash, &seq)) return;
  const Event *e = event_at(&r->reads, r->room, seq);
  if (e && aza_same(e->id, id) && !e->redacted) {
    const Event *now = redacted_by(e, by);
    if (now) put_event(r, &(Line){now, seq, hash}, false), aza_snap_drop(now), pages_changed(r->t, r->room, e);
  }
  if (e) aza_snap_drop(e);
}

static int by_place(const void *x, const void *y) { const Line *a = x, *b = y; return (a->seq > b->seq) - (a->seq < b->seq); }

static void write_events(Archive *a, AzaTxn *t, const Write *w, size_t count) {
  Run r = {.a = a, .t = t, .room = room_number(t, w->key), .reads = {.t = t}};
  for (size_t i = 0; i < count; i++) AZA_PUSH(&r.lines, ((Line){aza_snap_hold(w[i].event), w[i].event->rec.seq, id_hash(w[i].event->id)}));
  mergesort(r.lines.items, count, sizeof *r.lines.items, by_place);
  size_t kept = 0;                                            // stored twice in one run, the later version of it counts
  for (size_t i = 0; i < count; i++) {
    if (i + 1 < count && r.lines.items[i + 1].seq == r.lines.items[i].seq) aza_snap_drop(r.lines.items[i].event);
    else r.lines.items[kept++] = r.lines.items[i];
  }
  r.lines.count = kept;
  // What is deleted: by one that comes with it, or that was here before.
  Map at = {0};
  bool any = false;
  for (size_t i = 0; i < kept; i++) any |= redacts(r.lines.items[i].event);
  if (any) for (size_t i = 0; i < kept; i++) map_put(&at, r.lines.items[i].event->id, (void *)(i + 1));
  for (size_t i = 0; any && i < kept; i++) {
    const Event *by = r.lines.items[i].event;
    if (!redacts(by)) continue;
    AzaStr id = redacted_id(&r, by);
    size_t n = id.at ? (size_t)map_get(&at, id) : 0;
    if (!n) { if (id.at) delete_stored(&r, id, by); continue; }
    Line *l = &r.lines.items[n - 1];
    const Event *now = l->event->redacted ? NULL : redacted_by(l->event, by);
    if (now) aza_snap_drop(l->event), l->event = now;
  }
  Places by = {0};
  for (size_t i = 0; i < kept; i++) {
    Line *l = &r.lines.items[i];
    if (l->event->redacted) continue;
    by.count = 0, linked(t, r.room, l->id, LINK_CHANGES, &by);
    for (size_t k = 0; k < by.count && !l->event->redacted; k++) {
      const Event *e = event_at(&r.reads, r.room, by.items[k]);
      const Event *now = e && redacts(e) && text_same(redacted_id(&r, e), l->event->id) ? redacted_by(l->event, e) : NULL;
      if (now) aza_snap_drop(l->event), l->event = now;
      if (e) aza_snap_drop(e);
    }
  }
  free(by.items), map_free(&at, NULL);
  // Into the tables: a page that comes whole, or nearly, in one piece.
  int64_t new = 0;
  for (size_t i = 0, end; i < kept; i = end) {
    int64_t page = page_of(r.lines.items[i].seq);
    for (end = i; end < kept && page_of(r.lines.items[end].seq) == page; end++);
    AzaKey k;
    key_page(&k, r.room, page);
    bool packed = end - i >= TOGETHER && !aza_has(t, T_PACKS, aza_key(&k));
    if (packed) pack_page(t, r.room, page, r.lines.items + i, end - i);
    for (size_t x = i; x < end; x++) new += put_event(&r, &r.lines.items[x], packed);
  }
  if (new) count_events(t, new);
  int64_t *seqs = AZA_ARRAY(int64_t, kept), *ids = AZA_ARRAY(int64_t, kept);
  const Event **events = AZA_ARRAY(const Event *, kept);
  Abouts *about = AZA_ARRAY(Abouts, kept);
  for (size_t i = 0; i < kept; i++) seqs[i] = r.lines.items[i].seq, ids[i] = r.lines.items[i].id, events[i] = r.lines.items[i].event, event_about(events[i], &r.arena, &about[i]);
  pages_stored(t, r.room, seqs, ids, events, about, kept);
  for (size_t i = 0; i < kept; i++) {
    free(about[i].items), aza_snap_drop(events[i]);
    if (!i || page_of(seqs[i]) != page_of(seqs[i - 1])) looked_forget(a, r.room, page_of(seqs[i]));
  }
  free(seqs), free(ids), free(events), free(about), free(r.lines.items), reads_done(&r.reads), aza_arena_free(&r.arena);
}

static void clear_events(AzaTxn *t, int64_t room) {
  if (!room) return;
  AzaKey k = {0};
  aza_key_u32(&k, (uint32_t)room);
  // Where they are by other names, first.
  AzaWalk w = {0};
  int64_t gone = 0;
  for (bool on = aza_walk_from(&w, t, T_EVENTS, aza_key(&k)); on && aza_starts(aza_walk_key(&w), aza_key(&k)); on = aza_walk_on(&w)) {
    Stored s;
    AzaBuf v = {0};
    aza_add(&v, aza_walk_value(&w)), gone++;
    if (stored_from(aza_all(&v), &s)) forget_place(t, room, aza_key_i64_at(aza_walk_key(&w), 4), &s, ~s.hash, AZA_NONE);
    aza_free(&v);
  }
  aza_walk_done(&w), w = (AzaWalk){0};
  AZA_LIST(int64_t) pages = {0};
  for (bool on = aza_walk_from(&w, t, T_PAGES, aza_key(&k)); on && aza_starts(aza_walk_key(&w), aza_key(&k)); on = aza_walk_on(&w)) AZA_PUSH(&pages, aza_key_i64_at(aza_walk_key(&w), 4));
  aza_walk_done(&w);
  for (size_t i = 0; i < pages.count; i++) { AzaKey s = {0}; aza_key_i64(&s, pages.items[i]), aza_key_u32(&s, (uint32_t)room), aza_unset(t, T_STALE, aza_key(&s)); }
  free(pages.items);
  static const int all[] = {T_EVENTS, T_IDS, T_LINKS, T_PACKS, T_PAGES, T_EDGES, T_ROWS, T_SAID, T_SAID_BY, T_SIGNS, T_SMALL_FOR};
  for (size_t i = 0; i < sizeof all / sizeof *all; i++) aza_unset_under(t, all[i], aza_key(&k));
  if (gone) count_events(t, -gone);
}

typedef struct { Archive *a; Batch *b; } Commit;

static int64_t name_room(AzaTxn *t, AzaStr room, AzaStr record) {  // its number is made the first time it's needed
  int64_t n = room_number(t, room);
  bool new = !n;
  if (new) {
    AzaWalk w = {0};
    n = aza_walk_before(&w, t, T_ROOM_IDS, S("\xff\xff\xff\xff")) ? aza_be32(aza_walk_key(&w).at) + 1 : 1;
    aza_walk_done(&w);
    AzaKey k = {0};
    aza_key_u32(&k, (uint32_t)n), aza_set(t, T_ROOM_IDS, aza_key(&k), room);
  }
  if (!new && !record.at) return n;
  AzaBuf b = {0};
  char number[4];
  aza_put_le32(number, (uint32_t)n), aza_add(&b, aza_bytes(number, 4)), aza_add(&b, record);
  aza_set(t, T_ROOMS, room, aza_all(&b)), aza_free(&b);
  return n;
}

static bool commit(AzaTxn *t, void *of) {
  Commit *c = of;
  const Write *all = c->b->writes.items;
  for (size_t i = 0; i < c->b->writes.count && aza_txn_good(t); i++) {
    const Write *w = &all[i];
    AzaStr value = aza_all(&w->value);
    switch (w->kind) {
      case PUT_META: aza_set(t, T_META, w->key, value); break;
      case DROP_META: aza_unset(t, T_META, w->key); break;
      case PUT_ROOM: name_room(t, w->key, value); break;
      case DROP_ROOM: {
        int64_t n = room_number(t, w->key);
        AzaKey k = {0};
        aza_key_u32(&k, (uint32_t)n);
        clear_events(t, n), aza_unset(t, T_ROOMS, w->key), aza_unset(t, T_ROOM_IDS, aza_key(&k));
        break;
      }
      case PUT_EVENT: {
        size_t count = 1;
        while (i + count < c->b->writes.count && all[i + count].kind == PUT_EVENT && aza_same(all[i + count].key, w->key)) count++;
        name_room(t, w->key, AZA_NONE);
        write_events(c->a, t, w, count);
        i += count - 1;
        break;
      }
      case DROP_EVENT: {
        int64_t n = room_number(t, w->key);
        AzaKey k;
        AzaBuf had = {0};
        Stored s;
        key_page(&k, n, w->seq), aza_add(&had, aza_get(t, T_EVENTS, aza_key(&k)));
        if (n && stored_from(aza_all(&had), &s)) forget_place(t, n, w->seq, &s, ~s.hash, AZA_NONE), aza_unset(t, T_EVENTS, aza_key(&k)), count_events(t, -1), page_stale(t, n, page_of(w->seq), true), looked_forget(c->a, n, page_of(w->seq));
        aza_free(&had);
        break;
      }
      case CLEAR_EVENTS: clear_events(t, room_number(t, w->key)); break;
      case PUT_FILE: aza_set(t, T_FILES, w->key, value); break;
      case DROP_FILE: aza_unset(t, T_FILES, w->key); break;
    }
  }
  return aza_txn_good(t);
}

bool archive_commit(Archive *a, Batch *b, bool durable, AzaError *error) {
  Commit c = {a, b};
  bool good = batch_empty(b) || (durable ? aza_keep_write_durable(a->db, commit, &c, error) : aza_keep_write(a->db, commit, &c, error));
  batch_drop(b);
  return good;
}
