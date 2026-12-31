#include "archive_inside.h"

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include "../.deps/protocol/c/base/snap.h"
#include "../.deps/protocol/c/crypto/sha2.h"
#include "../.deps/protocol/c/press/press.h"
#include "pack.h"

enum { MOST_PACK = 1 << 28 };  // nothing of ours is anywhere near this

// ---- small things

int64_t id_hash(AzaStr id) {
  uint8_t d[32];
  aza_sha256(id, d);
  return (int64_t)aza_le64(d);
}

void key_page(AzaKey *k, int64_t room, int64_t at) { k->length = 0, aza_key_u32(k, (uint32_t)room), aza_key_i64(k, at); }

int64_t room_number(AzaTxn *t, AzaStr room) {
  AzaStr v = aza_get(t, T_ROOMS, room);
  return v.length >= 4 ? aza_le32(v.at) : 0;
}
AzaStr room_id(AzaTxn *t, AzaArena *arena, int64_t room) {
  AzaKey k = {0};
  aza_key_u32(&k, (uint32_t)room);
  return aza_put_str(arena, aza_get(t, T_ROOM_IDS, aza_key(&k)));
}

void keeps_free(Keeps *k) {
  for (size_t i = 0; i < k->count; i++) aza_snap_drop(k->items[i].event);
  free(k->items);
  *k = (Keeps){0};
}

void meta_put(AzaTxn *t, AzaStr key, AzaStr value) { aza_set(t, T_META, key, value); }
void count_events(AzaTxn *t, int64_t more) {
  AzaStr v = aza_get(t, T_META, S("events"));
  char now[8];
  aza_put_le64(now, (v.length == 8 ? aza_le64(v.at) : 0) + (uint64_t)more), aza_set(t, T_META, S("events"), aza_bytes(now, 8));
}

bool unpress(AzaBuf *out, AzaStr bytes, size_t most) { return aza_unpress(out, bytes, most, AZA_NONE); }

// ---- events from where they're stored

void reads_done(Reads *r) {
  for (int i = 0; i < 8; i++) aza_free(&r->open[i].all);
  aza_free(&r->plain);
}

void pack_write(AzaBuf *out, const int64_t *seqs, const AzaStr *bytes, size_t count) {
  AzaBuf b = {0};
  size_t all = 0;
  for (size_t i = 0; i < count; i++) all += bytes[i].length;
  aza_room(&b, 4 + count * 5 + all);
  char n[4];
  aza_put_le32(n, (uint32_t)count), aza_add(&b, aza_bytes(n, 4));
  for (size_t i = 0; i < count; i++) aza_add_byte(&b, (uint8_t)seqs[i]);
  for (size_t i = 0, end = 0; i < count; i++) end += bytes[i].length, aza_put_le32(n, (uint32_t)end), aza_add(&b, aza_bytes(n, 4));
  for (size_t i = 0; i < count; i++) aza_add(&b, bytes[i]);
  aza_press(out, aza_all(&b)), aza_free(&b);
}
static AzaStr from_pack(Reads *r, int64_t room, int64_t seq) {
  Opened *o = NULL;
  for (int i = 0; i < 8 && !o; i++) if (r->open[i].is && r->open[i].room == room && r->open[i].at == page_of(seq)) o = &r->open[i];
  if (!o) {
    o = &r->open[r->next++ % 8];
    o->room = room, o->at = page_of(seq), o->is = true;
    aza_clear(&o->all);
    AzaKey k;
    key_page(&k, room, o->at);
    AzaStr v = aza_get(r->t, T_PACKS, aza_key(&k));
    if (v.at) unpress(&o->all, v, MOST_PACK);
  }
  if (o->all.length < 4) return AZA_NONE;
  size_t count = aza_le32(o->all.at), head = 4 + count * 5;
  if (count > 1 << PAGE_BITS || head > o->all.length) return AZA_NONE;
  const char *at = memchr(o->all.at + 4, (uint8_t)seq, count), *ends = o->all.at + 4 + count;
  if (!at) return AZA_NONE;
  size_t i = (size_t)(at - o->all.at) - 4, from = i ? aza_le32(ends + (i - 1) * 4) : 0, to = aza_le32(ends + i * 4);
  return from <= to && to <= o->all.length - head ? aza_bytes(o->all.at + head + from, to - from) : AZA_NONE;
}

bool stored_from(AzaStr v, Stored *out) {
  if (v.length < 9) return false;
  *out = (Stored){(uint8_t)v.at[0], (int64_t)aza_le64(v.at + 1), AZA_NONE, aza_from(v, 9)};
  if (!(out->flags & STORED_WAITS)) return true;
  if (out->bytes.length < 2 || out->bytes.length - 2 < aza_le16(out->bytes.at)) return false;
  out->session = aza_upto(aza_from(out->bytes, 2), aza_le16(out->bytes.at)), out->bytes = aza_from(out->bytes, 2 + out->session.length);
  return true;
}
static bool record_from(Reads *r, int64_t room, int64_t seq, AzaStr v, Record *out) {
  Stored s;
  if (!stored_from(v, &s)) return false;
  if (s.flags & STORED_PACKED) s.bytes = from_pack(r, room, seq);
  return s.bytes.at && record_unpack(s.bytes, out);
}
bool record_at(Reads *r, int64_t room, int64_t seq, Record *out) {
  AzaKey k;
  key_page(&k, room, seq);
  AzaStr v = aza_get(r->t, T_EVENTS, aza_key(&k));
  if (!v.at) return false;
  if (!(v.at[0] & STORED_PACKED)) aza_clear(&r->plain), aza_add(&r->plain, v), v = aza_all(&r->plain);  // it outlives the next look
  return record_from(r, room, seq, v, out);
}
const Event *event_at(Reads *r, int64_t room, int64_t seq) {
  Record rec;
  return record_at(r, room, seq, &rec) ? event_new(&rec) : NULL;
}
static void walk_events(Reads *r, int64_t room, int64_t lo, int64_t hi, bool forward, uint32_t count, Events *out) {
  AzaWalk w = {0};
  AzaKey from;
  key_page(&from, room, forward ? lo : hi);
  char prefix[4];
  aza_put_be32(prefix, (uint32_t)room);
  for (bool on = forward ? aza_walk_from(&w, r->t, T_EVENTS, aza_key(&from)) : aza_walk_before(&w, r->t, T_EVENTS, aza_key(&from)); on && count; on = forward ? aza_walk_on(&w) : aza_walk_back(&w)) {
    AzaStr k = aza_walk_key(&w);
    if (k.length != 12 || memcmp(k.at, prefix, 4)) break;
    int64_t seq = aza_key_i64_at(k, 4);
    if (seq < lo || seq >= hi) break;
    Record rec;
    const Event *e = record_from(r, room, seq, aza_walk_value(&w), &rec) ? event_new(&rec) : NULL;
    if (e) AZA_PUSH(out, e);
    count--;
  }
  aza_walk_done(&w);
}
void events_between(Reads *r, int64_t room, int64_t lo, int64_t hi, Events *out) { walk_events(r, room, lo, hi, true, UINT32_MAX, out); }

typedef struct { int64_t room, seq; } Place;
typedef AZA_LIST(Place) PlacesIn;
static void places_of(AzaTxn *t, int64_t hash, int64_t room, PlacesIn *out) {
  AzaKey from = {0};
  aza_key_u32(&from, (uint32_t)room), aza_key_u64(&from, (uint64_t)hash);
  AzaWalk w = {0};
  for (bool on = aza_walk_from(&w, t, T_IDS, aza_key(&from)); on && aza_starts(aza_walk_key(&w), aza_key(&from)); on = aza_walk_on(&w)) AZA_PUSH(out, ((Place){room, aza_key_i64_at(aza_walk_key(&w), 12)}));
  aza_walk_done(&w);
}
bool place_of(AzaTxn *t, int64_t room, int64_t hash, int64_t *seq) {
  AzaKey from = {0};
  aza_key_u32(&from, (uint32_t)room), aza_key_u64(&from, (uint64_t)hash);
  AzaWalk w = {0};
  bool is = aza_walk_from(&w, t, T_IDS, aza_key(&from)) && aza_starts(aza_walk_key(&w), aza_key(&from));
  if (is) *seq = aza_key_i64_at(aza_walk_key(&w), 12);
  aza_walk_done(&w);
  return is;
}

static int rising(const void *a, const void *b) { int64_t x = *(const int64_t *)a, y = *(const int64_t *)b; return (x > y) - (x < y); }
void linked(AzaTxn *t, int64_t room, int64_t hash, Link least, Places *out) {
  size_t first = out->count;
  AzaKey from = {0};
  aza_key_u32(&from, (uint32_t)room), aza_key_u64(&from, (uint64_t)hash);
  AzaStr under = {(const char *)from.at, from.length};
  from.at[from.length] = (uint8_t)least;
  AzaWalk w = {0};
  for (bool on = aza_walk_from(&w, t, T_LINKS, (AzaStr){under.at, under.length + 1}); on && aza_starts(aza_walk_key(&w), under); on = aza_walk_on(&w)) AZA_PUSH(out, aza_key_i64_at(aza_walk_key(&w), 13));
  aza_walk_done(&w);
  if (out->count - first < 2) return;
  qsort(out->items + first, out->count - first, sizeof *out->items, rising);
  size_t kept = first + 1;
  for (size_t i = kept; i < out->count; i++) if (out->items[i] != out->items[kept - 1]) out->items[kept++] = out->items[i];
  out->count = kept;
}

// ---- opening

static AzaKeep *open_media(const char *path, const uint8_t *key) {
  AzaKeepOptions o = {.path = path, .key = key, .cache = 1024};
  AzaError error = {0};
  AzaKeep *k = aza_keep_open(&o, &error);
  if (k || error.problem != AZA_MALFORMED) return k;
  unlink(path);                                               // whatever is wrong with it, they can all be fetched again
  return aza_keep_open(&o, &error);
}

Archive *archive_open(const char *folder, const uint8_t key[static 32], AzaError *error) {
  if (!aza_make_folders(folder, error)) return NULL;
  Archive *a = AZA_NEW(Archive);
  pthread_mutex_init(&a->lock, NULL);
  char path[4096];
  snprintf(path, sizeof path, "%s/chat.keep", folder);
  a->db = aza_keep_open(&(AzaKeepOptions){.path = path, .key = key, .cache = 1 << 13}, error);
  bool good = a->db && import_before(a, folder, key, error) && pages_form(a, error);
  snprintf(path, sizeof path, "%s/media.keep", folder);
  if (good) a->media = open_media(path, key), good = a->media || aza_fail(error, AZA_FAILED, "the pictures don't open");
  if (good) return import_media(a, folder, key), a;
  archive_close(a);
  return NULL;
}

void archive_close(Archive *a) {
  if (!a) return;
  aza_keep_close(a->db), aza_keep_close(a->media);
  people_free(a);
  pthread_mutex_destroy(&a->lock);
  free(a);
}

// ---- reading

// What's asked of the store and where the answer goes: one for all of what's below.
typedef struct {
  AzaArena *arena;
  AzaStr room, key;
  const Texts *ids;
  int64_t lo, hi, n;
  uint32_t count;
  int table;
  bool forward, more;
  Events *events;
  Keeps *keeps;
  Map *map;
  Missings *missing;
  AzaStr *text, *type;
} Ask;

static bool ask_text(AzaTxn *t, void *of) {
  Ask *k = of;
  AzaStr v = aza_get(t, k->table, k->key);
  if (v.at) *k->text = aza_put_str(k->arena, v);
  return aza_txn_good(t);
}
bool archive_meta(Archive *a, AzaArena *arena, const char *key, AzaStr *out, AzaError *error) {
  *out = AZA_NONE;
  return aza_keep_read(a->db, ask_text, &(Ask){.arena = arena, .key = aza_str(key), .text = out, .table = T_META}, error);
}
bool archive_file(Archive *a, AzaArena *arena, AzaStr key, AzaStr *out, AzaError *error) {
  *out = AZA_NONE;
  return aza_keep_read(a->db, ask_text, &(Ask){.arena = arena, .key = key, .text = out, .table = T_FILES}, error);
}

typedef struct { void (*each)(void *of, Room *room); void *of; AzaStr only; } EachRoom;
static void each_room(const EachRoom *k, AzaStr v) {
  if (v.length <= 4) return;                                  // it has a number, and no record yet
  Room r = {0};
  if (room_unpack(aza_from(v, 4), &r)) k->each(k->of, &r);
  else aza_log("a room record doesn't read"), room_free(&r);
}
static bool ask_rooms(AzaTxn *t, void *of) {
  EachRoom *k = of;
  if (k->only.at) return each_room(k, aza_get(t, T_ROOMS, k->only)), aza_txn_good(t);
  AzaWalk w = {0};
  for (bool on = aza_walk_from(&w, t, T_ROOMS, AZA_NONE); on; on = aza_walk_on(&w)) each_room(k, aza_walk_value(&w));
  aza_walk_done(&w);
  return aza_txn_good(t);
}
bool archive_rooms(Archive *a, void (*each)(void *of, Room *room), void *of, AzaError *error) {
  return aza_keep_read(a->db, ask_rooms, &(EachRoom){each, of, AZA_NONE}, error);
}
bool archive_room(Archive *a, AzaStr room, void (*each)(void *of, Room *room), void *of, AzaError *error) {
  return aza_keep_read(a->db, ask_rooms, &(EachRoom){each, of, room}, error);
}

static bool ask_range(AzaTxn *t, void *of) {
  Ask *k = of;
  int64_t n = room_number(t, k->room);
  Reads r = {.t = t};
  if (n) walk_events(&r, n, k->lo, k->hi, k->forward, k->count, k->events);
  if (!k->forward) for (size_t i = 0; i < k->events->count / 2; i++) {
    const Event **all = k->events->items, *one = all[i];
    all[i] = all[k->events->count - 1 - i], all[k->events->count - 1 - i] = one;
  }
  reads_done(&r);
  return aza_txn_good(t);
}
bool archive_range(Archive *a, AzaStr room, int64_t lo, int64_t hi, bool forward, uint32_t count, Events *out, AzaError *error) {
  return aza_keep_read(a->db, ask_range, &(Ask){.room = room, .lo = lo, .hi = hi, .forward = forward, .count = count, .events = out}, error);
}
bool archive_events_before(Archive *a, AzaStr room, int64_t before, uint32_t count, Events *out, AzaError *error) {
  return archive_range(a, room, INT64_MIN, before, false, count, out, error);
}

static bool named(const Record *rec, AzaStr id) {  // its hash found it; its id says it's the one
  AzaArena arena = {0};
  bool is = text_same(str_at(aza_json_read(&arena, rec->raw, NULL), "event_id"), id);
  aza_arena_free(&arena);
  return is;
}
static bool ask_positions(AzaTxn *t, void *of) {
  Ask *k = of;
  int64_t n = room_number(t, k->room);
  Reads r = {.t = t};
  for (size_t i = 0; n && i < k->ids->count; i++) {
    AzaStr id = k->ids->items[i];
    PlacesIn all = {0};
    if (!map_has(k->map, id)) places_of(t, id_hash(id), n, &all);
    int64_t *at = all.count ? AZA_NEW(int64_t) : NULL;
    if (at) *at = all.items[0].seq;
    for (size_t x = 0; all.count > 1 && x < all.count; x++) { Record rec; if (record_at(&r, n, all.items[x].seq, &rec) && named(&rec, id)) { *at = all.items[x].seq; break; } }
    if (at) map_put(k->map, id, at);
    free(all.items);
  }
  reads_done(&r);
  return aza_txn_good(t);
}
bool archive_positions(Archive *a, AzaStr room, const Texts *ids, Map *out, AzaError *error) {
  return aza_keep_read(a->db, ask_positions, &(Ask){.room = room, .ids = ids, .map = out}, error);
}

static bool ask_edits(AzaTxn *t, void *of) {
  Ask *k = of;
  int64_t n = room_number(t, k->room);
  Reads r = {.t = t};
  Places at = {0};
  for (size_t i = 0; n && i < k->ids->count; i++) linked(t, n, id_hash(k->ids->items[i]), LINK_CHANGES, &at);
  for (size_t i = 0; i < at.count; i++) {
    const Event *e = event_at(&r, n, at.items[i]);
    if (e && !e->redacted && event_is_edit(e)) AZA_PUSH(k->events, e);
    else if (e) aza_snap_drop(e);
  }
  free(at.items), reads_done(&r);
  return aza_txn_good(t);
}
bool archive_edits(Archive *a, AzaStr room, const Texts *targets, Events *out, AzaError *error) {
  return aza_keep_read(a->db, ask_edits, &(Ask){.room = room, .ids = targets, .events = out}, error);
}

static bool ask_kept(AzaTxn *t, void *of) {
  Ask *k = of;
  Reads r = {.t = t};
  for (size_t i = 0; i < k->ids->count; i++) {
    AzaStr id = k->ids->items[i];
    PlacesIn all = {0};
    if (!k->n) {
      AzaWalk w = {0};
      for (bool on = aza_walk_from(&w, t, T_ROOM_IDS, AZA_NONE); on && !all.count; on = aza_walk_on(&w)) places_of(t, id_hash(id), aza_be32(aza_walk_key(&w).at), &all);
      aza_walk_done(&w);
    }
    else {                                                    // a session's
      AzaKey from = {0};
      aza_key_str_end(&from, id);
      AzaWalk w = {0};
      for (bool on = aza_walk_from(&w, t, T_WAITING, aza_key(&from)); on && aza_starts(aza_walk_key(&w), aza_key(&from)); on = aza_walk_on(&w)) {
        AzaStr rest = aza_from(aza_walk_key(&w), from.length);
        if (rest.length == 12) AZA_PUSH(&all, ((Place){aza_be32(rest.at), aza_key_i64_at(rest, 4)}));
      }
      aza_walk_done(&w);
    }
    for (size_t x = 0; x < all.count; x++) {
      const Event *e = event_at(&r, all.items[x].room, all.items[x].seq);
      if (!e) continue;
      if (!k->n && !aza_same(e->id, id)) { aza_snap_drop(e); continue; }
      AZA_PUSH(k->keeps, ((Kept){room_id(t, k->arena, all.items[x].room), e}));
      if (!k->n) break;
    }
    free(all.items);
  }
  reads_done(&r);
  return aza_txn_good(t);
}
bool archive_by_id(Archive *a, AzaArena *arena, const Texts *ids, Keeps *out, AzaError *error) {
  return aza_keep_read(a->db, ask_kept, &(Ask){.arena = arena, .ids = ids, .keeps = out}, error);
}
bool archive_waiting(Archive *a, AzaArena *arena, const Texts *sessions, Keeps *out, AzaError *error) {
  // A page of history may be on its way in, and its messages wait for these as well: after every write asked for so far.
  return aza_keep_write(a->db, ask_kept, &(Ask){.arena = arena, .ids = sessions, .keeps = out, .n = 1}, error);
}

static bool ask_missing(AzaTxn *t, void *of) {
  Ask *k = of;
  AzaWalk w = {0};
  AzaKey last = {0};
  for (bool on = aza_walk_from(&w, t, T_WAITING, AZA_NONE); on;) {
    AzaStr key = aza_walk_key(&w);
    if (key.length < 13) break;
    // On to the next chat or session: there may be thousands of messages that wait for this one.
    AzaStr session = aza_upto(key, key.length - 13), room = aza_upto(aza_from(key, key.length - 12), 4);
    AZA_PUSH(k->missing, ((Missing){room_id(t, k->arena, aza_be32(room.at)), aza_put_str(k->arena, session)}));
    last.length = 0, aza_key_str(&last, aza_upto(key, key.length - 8)), aza_key_u64(&last, UINT64_MAX), aza_key_u32(&last, 0);
    on = aza_walk_from(&w, t, T_WAITING, aza_key(&last));
  }
  aza_walk_done(&w);
  return aza_txn_good(t);
}
bool archive_missing(Archive *a, AzaArena *arena, Missings *out, AzaError *error) {
  return aza_keep_read(a->db, ask_missing, &(Ask){.arena = arena, .missing = out}, error);
}

bool archive_held(Archive *a, int64_t *events, int64_t *bytes, AzaError *error) {
  AzaArena arena = {0};
  AzaStr n;
  bool good = archive_meta(a, &arena, "events", &n, error);
  *events = n.length == 8 ? (int64_t)aza_le64(n.at) : 0, *bytes = aza_keep_size(a->db);
  aza_arena_free(&arena);
  return good;
}

bool archive_tidy(Archive *a, bool *more, AzaError *error) { return aza_keep_tidy(a->db, more, error); }

// ---- pictures

typedef struct { uint64_t seen; uint32_t size; } Picture;     // and its type after it
static bool picture_of(AzaTxn *t, AzaStr key, Picture *out, AzaStr *type) {
  AzaStr v = aza_get(t, M_PICTURES, key);
  if (v.length < 12) return false;
  *out = (Picture){aza_le64(v.at), aza_le32(v.at + 8)};
  if (type) *type = aza_from(v, 12);
  return true;
}
static uint64_t last_seen(AzaTxn *t) {
  AzaWalk w = {0};
  AzaKey end = {0};
  aza_key_u64(&end, UINT64_MAX);
  uint64_t n = aza_walk_before(&w, t, M_SEEN, aza_key(&end)) ? aza_be64(aza_walk_key(&w).at) : 0;
  aza_walk_done(&w);
  return n;
}
static void see(AzaTxn *t, AzaStr key, uint64_t seen, bool on) {
  AzaKey k = {0};
  aza_key_u64(&k, seen);
  if (on) aza_set(t, M_SEEN, aza_key(&k), key); else aza_unset(t, M_SEEN, aza_key(&k));
}
static uint64_t all_of(AzaTxn *t) { AzaStr v = aza_get(t, M_PICTURES, S("")); return v.length == 8 ? aza_le64(v.at) : 0; }  // bytes
static void add_up(AzaTxn *t, uint64_t all) { char b[8]; aza_put_le64(b, all), aza_set(t, M_PICTURES, S(""), aza_bytes(b, 8)); }
static void picture_put(AzaTxn *t, AzaStr key, Picture p, AzaStr type) {
  AzaBuf b = {0};
  char head[12];
  aza_put_le64(head, p.seen), aza_put_le32(head + 8, p.size), aza_add(&b, aza_bytes(head, 12)), aza_add(&b, type);
  aza_set(t, M_PICTURES, key, aza_all(&b)), aza_free(&b);
  see(t, key, p.seen, true);
}

typedef struct { AzaArena *arena; AzaStr key, bytes, type; bool more; } OnePicture;
static AzaStr short_key(AzaStr key, char hashed[static 32]) { return aza_sha256(key, (uint8_t *)hashed), aza_bytes(hashed, 16); }
static bool ask_media(AzaTxn *t, void *of) {
  OnePicture *k = of;
  Picture p;
  AzaStr type;
  if (!picture_of(t, k->key, &p, &type)) return aza_txn_good(t);
  k->type = type.length ? aza_put_str(k->arena, type) : AZA_NONE, k->more = p.seen + 64 < last_seen(t);
  AzaStr v = aza_get(t, M_BYTES, k->key);
  if (v.at) k->bytes = aza_put_str(k->arena, v);
  return aza_txn_good(t);
}
static bool seen_again(AzaTxn *t, void *of) {  // among the last to go
  Picture p;
  AzaStr key = aza_bytes(of, 16), v;
  if (!picture_of(t, key, &p, &v)) return true;
  AzaArena arena = {0};
  AzaStr type = aza_put_str(&arena, v);
  see(t, key, p.seen, false), p.seen = last_seen(t) + 1, picture_put(t, key, p, type);
  aza_arena_free(&arena);
  return aza_txn_good(t);
}
bool archive_media(Archive *a, AzaArena *arena, AzaStr key, AzaStr *bytes, AzaStr *type, AzaError *error) {
  char hashed[32];
  OnePicture k = {.arena = arena, .key = short_key(key, hashed)};
  *bytes = *type = AZA_NONE;
  if (!aza_keep_read(a->media, ask_media, &k, error)) return false;
  if (k.bytes.at) *bytes = k.bytes, *type = k.type;
  if (k.more) { char *n = aza_alloc(16); memcpy(n, hashed, 16), aza_keep_write_lazy(a->media, seen_again, n, free); }
  return true;
}

static void media_drop(AzaTxn *t, AzaStr key) {
  Picture p;
  if (!picture_of(t, key, &p, NULL)) return;
  see(t, key, p.seen, false), aza_unset(t, M_PICTURES, key), aza_unset(t, M_BYTES, key), add_up(t, all_of(t) - p.size);
}
static bool keep_media(AzaTxn *t, void *of) {
  OnePicture *k = of;
  media_drop(t, k->key);
  if (k->bytes.length > MEDIA_ITEM) return aza_txn_good(t);
  uint64_t all = all_of(t);
  for (AzaWalk w = {0}; all + k->bytes.length > MEDIA_ALL; all = all_of(t)) {
    bool any = aza_walk_from(&w, t, M_SEEN, AZA_NONE);
    char key[16];
    if (any) memcpy(key, aza_walk_value(&w).at, 16);
    aza_walk_done(&w), w = (AzaWalk){0};
    if (!any) break;
    media_drop(t, aza_bytes(key, 16));
  }
  picture_put(t, k->key, (Picture){last_seen(t) + 1, (uint32_t)k->bytes.length}, k->type);
  aza_set(t, M_BYTES, k->key, k->bytes), add_up(t, all + k->bytes.length);
  return aza_txn_good(t);
}
bool archive_keep_media(Archive *a, AzaStr key, AzaStr bytes, AzaStr type, AzaError *error) {
  char hashed[32];
  return aza_keep_write(a->media, keep_media, &(OnePicture){.key = short_key(key, hashed), .bytes = bytes, .type = type}, error);
}
