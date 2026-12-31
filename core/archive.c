#include "archive_inside.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <zdict.h>
#include <zstd.h>

#include "../.deps/protocol/c/base/snap.h"
#include "../.deps/protocol/c/crypto/sha2.h"
#include "archive_schema.inc"
#include "pack.h"
#ifndef STORE_KEY                                              // in a browser it would lie beside the store: there it has none (web/shim)
#define STORE_KEY(key) (key)
#endif

// ---- compression

enum { PLAIN, PRESSED, PACKED };  // a row's first byte: how its bytes are kept; PACKED: in its page's pack
enum {
  TRAIN_AT = 2000,            // events by themselves before the dictionary is made
  SAMPLES = 4000,             // how many of them make it, and how much of them
  SAMPLE_BYTES = 1 << 20,
  DICTIONARY = 1 << 16,
  LEVEL = 3,                  // fast to write, and the dictionary does most of the work
  MEND_PAGES = 64,            // of the search index put together in a step
  MOST_PACK = 1 << 28,        // nothing of ours is anywhere near this
};

struct Codec {
  pthread_mutex_t lock;
  ZSTD_CCtx *in;
  ZSTD_DCtx *out;
  ZSTD_CDict *press;
  ZSTD_DDict *undo;
};

static void codec_end(void *of) {
  Codec *c = of;
  ZSTD_freeCCtx(c->in), ZSTD_freeDCtx(c->out), ZSTD_freeCDict(c->press), ZSTD_freeDDict(c->undo);
  pthread_mutex_destroy(&c->lock);
}

Codec *codec_new(AzaStr d) {
  Codec *c = aza_snap_new(sizeof *c, codec_end);
  pthread_mutex_init(&c->lock, NULL);
  c->in = ZSTD_createCCtx(), c->out = ZSTD_createDCtx();
  c->press = ZSTD_createCDict(d.at, d.length, LEVEL), c->undo = ZSTD_createDDict(d.at, d.length);
  if (c->in && c->out && c->press && c->undo) return c;
  aza_snap_drop(c);
  return NULL;
}

void codec_drop(Codec *c) { if (c) aza_snap_drop(c); }

Codec *codec_hold(Archive *a) {
  pthread_mutex_lock(&a->lock);
  Codec *c = a->codec ? (Codec *)aza_snap_hold(a->codec) : NULL;
  pthread_mutex_unlock(&a->lock);
  return c;
}

void codec_use(Archive *a, Codec *c) {
  pthread_mutex_lock(&a->lock);
  Codec *was = a->codec;
  a->codec = c;
  pthread_mutex_unlock(&a->lock);
  codec_drop(was);
}

bool event_put(const Codec *of, AzaBuf *out, AzaStr plain) {
  Codec *c = (Codec *)of;
  if (c) {
    size_t most = ZSTD_compressBound(plain.length) + 1, before = out->length;
    char *at = aza_add_space(out, most);
    pthread_mutex_lock(&c->lock);
    size_t n = ZSTD_compress_usingCDict(c->in, at + 1, most - 1, plain.at, plain.length, c->press);
    pthread_mutex_unlock(&c->lock);
    out->length = before;
    if (!ZSTD_isError(n)) { at[0] = PRESSED, out->length += n + 1; return true; }
  }
  aza_add_byte(out, PLAIN), aza_add(out, plain);
  return true;
}

static bool event_get(Codec *c, AzaBuf *out, AzaStr row) {
  aza_clear(out);
  if (!row.length) return false;
  AzaStr rest = aza_from(row, 1);
  if (row.at[0] == PLAIN) { aza_add(out, rest); return true; }
  if (row.at[0] != PRESSED || !c) return false;
  // What we press says how much it was. The same thing said over and over can shrink by any factor.
  unsigned long long size = ZSTD_getFrameContentSize(rest.at, rest.length);
  if (size == ZSTD_CONTENTSIZE_ERROR || size == ZSTD_CONTENTSIZE_UNKNOWN || size > MOST_PACK) return false;
  char *at = aza_add_space(out, (size_t)size);
  pthread_mutex_lock(&c->lock);
  size_t n = ZSTD_decompress_usingDDict(c->out, at, (size_t)size, rest.at, rest.length, c->undo);
  pthread_mutex_unlock(&c->lock);
  return !ZSTD_isError(n) && n == size;
}

bool squeeze(AzaBuf *out, AzaStr plain) {
  size_t most = ZSTD_compressBound(plain.length), before = out->length;
  size_t n = ZSTD_compress(aza_add_space(out, most), most, plain.at, plain.length, LEVEL);
  out->length = before + (ZSTD_isError(n) ? 0 : n);
  return !ZSTD_isError(n);
}

bool unsqueeze(AzaBuf *out, AzaStr s, size_t most) {
  unsigned long long size = s.length ? ZSTD_getFrameContentSize(s.at, s.length) : ZSTD_CONTENTSIZE_ERROR;
  if (size == ZSTD_CONTENTSIZE_ERROR || size == ZSTD_CONTENTSIZE_UNKNOWN || size > most) return false;
  size_t before = out->length, n = ZSTD_decompress(aza_add_space(out, (size_t)size), (size_t)size, s.at, s.length);
  if (!ZSTD_isError(n) && n == size) return true;
  out->length = before;
  return false;
}

// ---- small things

int64_t id_hash(AzaStr id) {
  uint8_t d[32];
  aza_sha256(id, d);
  return (int64_t)aza_le64(d);
}

int64_t order_key(uint64_t ts) { return (int64_t)((ts < (1ull << 52) ? ts : 1ull << 52) / 125); }
int64_t room_number(AzaDb *db, AzaStr room) { return aza_one_int(db, 0, "SELECT n FROM rooms WHERE id = ?1", "s", room); }

void keeps_free(Keeps *k) {
  for (size_t i = 0; i < k->count; i++) aza_snap_drop(k->items[i].event);
  free(k->items);
  *k = (Keeps){0};
}

// ---- events from their rows

Reads reads_from(Archive *a, AzaDb *db) { return (Reads){.db = db, .codec = codec_hold(a)}; }

void reads_done(Reads *r) {
  for (int i = 0; i < 8; i++) aza_free(&r->open[i].all);
  aza_free(&r->plain);
  codec_drop(r->codec);
}

// A pack is a list of (seq, the event's bytes).
static AzaStr from_pack(Reads *r, int64_t room, int64_t seq) {
  Opened *o = NULL;
  for (int i = 0; i < 8 && !o; i++) if (r->open[i].is && r->open[i].room == room && r->open[i].at == page_of(seq)) o = &r->open[i];
  if (!o) {
    o = &r->open[r->next++ % 8];
    o->room = room, o->at = page_of(seq), o->is = true;
    aza_clear(&o->all);
    AzaQuery *q = aza_query(r->db, "SELECT v FROM packs WHERE room = ?1 AND at = ?2", "ii", room, o->at);
    if (aza_next(q)) unsqueeze(&o->all, aza_col_str(q, 0), MOST_PACK), aza_done(q);
  }
  Unpack u = {.rest = aza_all(&o->all)};
  AzaStr found = AZA_NONE;
  if (o->all.length) for (size_t n = unpack_list(&u); n && !u.bad; n--) {
    if (unpack_list(&u) != 2) break;
    int64_t at = unpack_int(&u);
    AzaStr v = unpack_str(&u);
    if (at == seq) found = v;
  }
  return found;
}

bool read_record(Reads *r, AzaQuery *q, int column, Record *out) {
  AzaStr v = aza_col_str(q, column + 2);
  if (v.length == 1 && v.at[0] == PACKED) v = from_pack(r, aza_col_int(q, column), aza_col_int(q, column + 1));
  else v = event_get(r->codec, &r->plain, v) ? aza_all(&r->plain) : AZA_NONE;
  return v.at && record_unpack(v, out);
}

const Event *read_event(Reads *r, AzaQuery *q, int column) {
  Record rec;
  return read_record(r, q, column, &rec) ? event_new(&rec) : NULL;
}

void add_events(Reads *r, AzaQuery *q, int column, Events *out) {
  while (aza_next(q)) {
    const Event *e = read_event(r, q, column);
    if (e) AZA_PUSH(out, e);
  }
}

void linked(Reads *r, int64_t room, AzaStr id, Events *out) {
  // Redacted edits too: without its only edit a message says again what it said at first.
  add_events(r, aza_query(r->db, "SELECT e.room, e.seq, e.v FROM message_links l JOIN events e ON e.room = l.room AND e.seq = l.seq WHERE l.room = ?1 AND l.target = ?2 ORDER BY l.seq", "is", room, id), 0, out);
}

// ---- opening

static const char *const WORD_COLUMNS[] = {"body"}, *const WORD_SCOPES[] = {"room"};
const AzaIndex WORDS = {.name = "words", .table = "events", .id = "n", .columns = WORD_COLUMNS, .column_count = 1, .scopes = WORD_SCOPES, .scope_count = 1, .inside = true};

void archive_steps(AzaBuf out[static 4]) {
  aza_add_text(&out[0], FIRST_STEP);
  aza_add_index_sql(&out[1], &WORDS);
  aza_add_text(&out[2], PAGES_STEP), aza_add_index_fill_sql(&out[2], &WORDS);
  aza_add_text(&out[3], MEDIA_STEP);
}

static AzaStore *open_media(const char *path, const char *step, const uint8_t *key) {
  AzaStoreOptions o = {.path = path, .migrations = &step, .migration_count = 1, .key = STORE_KEY(key), .writer_cache = 1024, .reader_cache = 1024};
  AzaStore *s = aza_store_open(&o);
  AzaError error = {0};
  if (aza_store_ready(s, &error)) return s;
  aza_store_close(s);
  if (error.problem != AZA_MALFORMED && error.problem != AZA_FAILED) return NULL;
  // Whatever is wrong with it, they can all be fetched again.
  static const char *const ends[] = {"", "-wal", "-shm"};
  for (int i = 0; i < 3; i++) {
    char file[4096];
    snprintf(file, sizeof file, "%s%s", path, ends[i]);
    unlink(file);
  }
  return aza_store_open(&o);
}

static bool read_dictionary(AzaDb *db, void *of) {
  Archive *a = of;
  AzaArena arena = {0};
  AzaStr d = aza_one_str(db, &arena, "SELECT v FROM meta WHERE k = 'zdict'", "");
  if (d.length) a->codec = codec_new(d);
  aza_arena_free(&arena);
  return aza_db_good(db);
}

Archive *archive_open(const char *folder, const uint8_t key[static 32], AzaError *error) {
  if (!aza_make_folders(folder, error)) return NULL;
  Archive *a = AZA_NEW(Archive);
  pthread_mutex_init(&a->lock, NULL);
  char path[4096];
  AzaBuf steps[4] = {0};
  archive_steps(steps);
  const char *all[] = {steps[0].at, steps[1].at, steps[2].at};
  snprintf(path, sizeof path, "%s/chat.db", folder);
  a->db = aza_store_open(&(AzaStoreOptions){.path = path, .migrations = all, .migration_count = 3, .key = STORE_KEY(key), .writer_cache = 1 << 14, .reader_cache = 1 << 12});
  bool good = aza_store_ready(a->db, error) && aza_read(a->db, NULL, read_dictionary, a, error) && pages_form(a, error);
  snprintf(path, sizeof path, "%s/media.db", folder);
  if (good) a->media = open_media(path, steps[3].at, key), good = a->media || aza_fail(error, AZA_FAILED, "the pictures don't open");
  for (int i = 0; i < 4; i++) aza_free(&steps[i]);
  if (good) return a;
  archive_close(a);
  return NULL;
}

void archive_close(Archive *a) {
  if (!a) return;
  aza_store_close(a->db);
  if (a->media) aza_store_close(a->media);
  codec_drop(a->codec);
  people_free(a);
  pthread_mutex_destroy(&a->lock);
  free(a);
}

AzaStore *archive_store(Archive *a) { return a->db; }

// ---- reading

// What's asked of the store and where the answer goes: one for all of what's below.
typedef struct {
  Archive *a;
  AzaArena *arena;
  AzaStr room, key;
  const Texts *ids;
  int64_t lo, hi, n;
  uint32_t count;
  bool forward, more;
  Events *events;
  Keeps *keeps;
  Map *map;
  Missings *missing;
  AzaStr *text, *type;
  Codec *codec;
} Ask;

static bool ask_text(AzaDb *db, void *of) {
  Ask *k = of;
  AzaQuery *q = aza_query(db, k->n ? "SELECT v FROM files WHERE k = ?1" : "SELECT v FROM meta WHERE k = ?1", "s", k->key);
  if (aza_next(q)) *k->text = aza_put_str(k->arena, aza_col_str(q, 0)), aza_done(q);
  return aza_db_good(db);
}

bool archive_meta(Archive *a, AzaArena *arena, const char *key, AzaStr *out, AzaError *error) {
  *out = AZA_NONE;
  return aza_read(a->db, NULL, ask_text, &(Ask){.arena = arena, .key = aza_str(key), .text = out}, error);
}
bool archive_file(Archive *a, AzaArena *arena, AzaStr key, AzaStr *out, AzaError *error) {
  *out = AZA_NONE;
  return aza_read(a->db, NULL, ask_text, &(Ask){.arena = arena, .key = key, .text = out, .n = 1}, error);
}

typedef struct { void (*each)(void *of, Room *room); void *of; AzaStr only; } EachRoom;
static bool ask_rooms(AzaDb *db, void *of) {
  EachRoom *k = of;
  AzaQuery *q = k->only.at ? aza_query(db, "SELECT v FROM rooms WHERE v IS NOT NULL AND id = ?1", "s", k->only) : aza_query(db, "SELECT v FROM rooms WHERE v IS NOT NULL", "");
  while (aza_next(q)) {
    Room r = {0};
    if (room_unpack(aza_col_str(q, 0), &r)) k->each(k->of, &r);
    else aza_log("a room record doesn't read"), room_free(&r);
  }
  return aza_db_good(db);
}
bool archive_rooms(Archive *a, void (*each)(void *of, Room *room), void *of, AzaError *error) {
  return aza_read(a->db, NULL, ask_rooms, &(EachRoom){each, of, AZA_NONE}, error);
}
bool archive_room(Archive *a, AzaStr room, void (*each)(void *of, Room *room), void *of, AzaError *error) {
  return aza_read(a->db, NULL, ask_rooms, &(EachRoom){each, of, room}, error);
}

static void turn_around(Events *e) {
  for (size_t i = 0; i < e->count / 2; i++) {
    const Event *one = e->items[i];
    e->items[i] = e->items[e->count - 1 - i], e->items[e->count - 1 - i] = one;
  }
}

static bool ask_range(AzaDb *db, void *of) {
  Ask *k = of;
  int64_t n = room_number(db, k->room);
  Reads r = reads_from(k->a, db);
  static const char *const sql[] = {"SELECT room, seq, v FROM events WHERE room = ?1 AND seq >= ?2 AND seq < ?3 ORDER BY seq DESC LIMIT ?4",
                                    "SELECT room, seq, v FROM events WHERE room = ?1 AND seq >= ?2 AND seq < ?3 ORDER BY seq LIMIT ?4"};
  if (n) add_events(&r, aza_query(db, sql[k->forward], "iiii", n, k->lo, k->hi, (int64_t)k->count), 0, k->events);
  if (!k->forward) turn_around(k->events);
  reads_done(&r);
  return aza_db_good(db);
}
bool archive_range(Archive *a, AzaStr room, int64_t lo, int64_t hi, bool forward, uint32_t count, Events *out, AzaError *error) {
  return aza_read(a->db, NULL, ask_range, &(Ask){.a = a, .room = room, .lo = lo, .hi = hi, .forward = forward, .count = count, .events = out}, error);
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

static bool ask_positions(AzaDb *db, void *of) {
  Ask *k = of;
  int64_t n = room_number(db, k->room);
  Reads r = reads_from(k->a, db);
  for (size_t i = 0; n && i < k->ids->count; i++) {
    AzaStr id = k->ids->items[i];
    int64_t seq = 0, count = 0;
    for (int look = 0; look < 2 && (!look || count > 1); look++) {
      AzaQuery *q = aza_query(db, "SELECT room, seq, v FROM events WHERE h = ?1 AND room = ?2", "ii", id_hash(id), n);
      bool found = false;
      while (aza_next(q)) {
        Record rec;
        if (!look) seq = aza_col_int(q, 1), count++;
        else if (!found && read_record(&r, q, 0, &rec) && named(&rec, id)) seq = aza_col_int(q, 1), found = true;
      }
      if (look && !found) count = 0;
    }
    if (!count || map_has(k->map, id)) continue;
    int64_t *at = AZA_NEW(int64_t);
    *at = seq;
    map_put(k->map, id, at);
  }
  reads_done(&r);
  return aza_db_good(db);
}
bool archive_positions(Archive *a, AzaStr room, const Texts *ids, Map *out, AzaError *error) {
  return aza_read(a->db, NULL, ask_positions, &(Ask){.a = a, .room = room, .ids = ids, .map = out}, error);
}

static bool ask_edits(AzaDb *db, void *of) {
  Ask *k = of;
  int64_t n = room_number(db, k->room);
  if (!n || !aza_one_int(db, 0, "SELECT 1 FROM message_links WHERE room = ?1 LIMIT 1", "i", n)) return aza_db_good(db);
  Reads r = reads_from(k->a, db);
  Events all = {0};
  for (size_t i = 0; i < k->ids->count; i++) linked(&r, n, k->ids->items[i], &all);
  for (size_t i = 0; i < all.count; i++) {
    if (!all.items[i]->redacted && event_is_edit(all.items[i])) AZA_PUSH(k->events, all.items[i]);
    else aza_snap_drop(all.items[i]);
  }
  free(all.items), reads_done(&r);
  return aza_db_good(db);
}
bool archive_edits(Archive *a, AzaStr room, const Texts *targets, Events *out, AzaError *error) {
  return aza_read(a->db, NULL, ask_edits, &(Ask){.a = a, .room = room, .ids = targets, .events = out}, error);
}

static bool ask_kept(AzaDb *db, void *of) {
  Ask *k = of;
  Reads r = reads_from(k->a, db);
  for (size_t i = 0; i < k->ids->count; i++) {
    AzaStr id = k->ids->items[i];
    AzaQuery *q = k->n ? aza_query(db, "SELECT r.id, e.room, e.seq, e.v FROM events e JOIN rooms r ON r.n = e.room WHERE e.utd = ?1", "s", id)
      : aza_query(db, "SELECT r.id, e.room, e.seq, e.v FROM events e JOIN rooms r ON r.n = e.room WHERE e.h = ?1", "i", id_hash(id));
    bool found = false;
    while (aza_next(q)) {
      const Event *e = found && !k->n ? NULL : read_event(&r, q, 1);
      if (!e) continue;
      if (!k->n && !aza_same(e->id, id)) { aza_snap_drop(e); continue; }
      AZA_PUSH(k->keeps, ((Kept){aza_put_str(k->arena, aza_col_str(q, 0)), e}));
      found = true;
    }
  }
  reads_done(&r);
  return aza_db_good(db);
}
bool archive_by_id(Archive *a, AzaArena *arena, const Texts *ids, Keeps *out, AzaError *error) {
  return aza_read(a->db, NULL, ask_kept, &(Ask){.a = a, .arena = arena, .ids = ids, .keeps = out}, error);
}
bool archive_waiting(Archive *a, AzaArena *arena, const Texts *sessions, Keeps *out, AzaError *error) {
  // A page of history may be on its way in, and its messages wait for these as well: after every write asked for so far.
  return aza_write(a->db, ask_kept, &(Ask){.a = a, .arena = arena, .ids = sessions, .keeps = out, .n = 1}, error);
}

static bool ask_missing(AzaDb *db, void *of) {
  Ask *k = of;
  AzaQuery *q = aza_query(db, "SELECT DISTINCT r.id, e.utd FROM events e JOIN rooms r ON r.n = e.room WHERE e.utd IS NOT NULL", "");
  while (aza_next(q)) AZA_PUSH(k->missing, ((Missing){aza_put_str(k->arena, aza_col_str(q, 0)), aza_put_str(k->arena, aza_col_str(q, 1))}));
  return aza_db_good(db);
}
bool archive_missing(Archive *a, AzaArena *arena, Missings *out, AzaError *error) {
  return aza_read(a->db, NULL, ask_missing, &(Ask){.arena = arena, .missing = out}, error);
}

static bool ask_held(AzaDb *db, void *of) {
  int64_t *out = of;
  out[0] = aza_one_int(db, 0, "SELECT count(*) FROM events", "");
  out[1] = aza_one_int(db, 0, "SELECT page_count * page_size FROM pragma_page_count(), pragma_page_size()", "");
  return aza_db_good(db);
}
bool archive_held(Archive *a, int64_t *events, int64_t *bytes, AzaError *error) {
  int64_t out[2] = {0};
  bool good = aza_read(a->db, NULL, ask_held, out, error);
  *events = out[0], *bytes = out[1];
  return good;
}

// ---- in the background

static void put_meta(AzaDb *db, const char *key, AzaStr v) { aza_sql(db, "INSERT OR REPLACE INTO meta (k, v) VALUES (?1, ?2)", "tb", key, v); }

// What the dictionary is made from: the newest by themselves, since history comes in packs, which need none.
static bool ask_samples(AzaDb *db, void *of) {
  Ask *k = of;
  if (!aza_one_int(db, 0, "SELECT 1 FROM (SELECT v FROM events ORDER BY n DESC LIMIT ?1 * 2) WHERE v <> x'02' LIMIT 1 OFFSET ?1 - 1", "i", (int64_t)TRAIN_AT)) return aza_db_good(db);
  AzaBuf all = {0};
  AZA_LIST(size_t) sizes = {0};
  AzaQuery *q = aza_query(db, "SELECT substr(v, 2, 1024) FROM events WHERE v <> x'02' ORDER BY n DESC LIMIT ?1", "i", (int64_t)SAMPLES);
  while (aza_next(q)) {
    AzaStr one = aza_col_str(q, 0);
    aza_add(&all, one);
    AZA_PUSH(&sizes, one.length);
    if (all.length >= SAMPLE_BYTES) { aza_done(q); break; }
  }
  char *d = aza_put(k->arena, DICTIONARY);
  size_t n = ZDICT_trainFromBuffer(d, DICTIONARY, all.at, sizes.items, (unsigned)sizes.count);
  if (!ZDICT_isError(n)) *k->text = (AzaStr){d, n};
  aza_free(&all), free(sizes.items);
  return aza_db_good(db);
}
static bool write_dictionary(AzaDb *db, void *of) { put_meta(db, "zdict", *(AzaStr *)of); return aza_db_good(db); }

static bool compress_some(AzaDb *db, void *of) {
  Ask *k = of;
  if (aza_one_int(db, 0, "SELECT 1 FROM meta WHERE k = 'zdone'", "")) return aza_db_good(db);
  AzaArena arena = {0};
  AzaBuf out = {0};
  AzaStr at = aza_one_str(db, &arena, "SELECT v FROM meta WHERE k = 'zat'", "");
  int64_t after = at.at ? unpack_int(&(Unpack){.rest = at}) : 0, last = after;
  AzaQuery *q = aza_query(db, "SELECT n, v FROM events WHERE n > ?1 ORDER BY n LIMIT ?2", "ii", after, (int64_t)256);
  while (aza_next(q)) {
    AzaStr v = aza_col_str(q, 1);
    last = aza_col_int(q, 0), k->more = true;
    if (!v.length || v.at[0] != PLAIN) continue;
    aza_clear(&out);
    event_put(k->codec, &out, aza_from(v, 1));
    aza_sql(db, "UPDATE events SET v = ?2 WHERE n = ?1", "ib", last, aza_all(&out));
  }
  aza_clear(&out);
  if (k->more) pack_int(&out, last), put_meta(db, "zat", aza_all(&out));
  else put_meta(db, "zdone", S(""));
  aza_free(&out), aza_arena_free(&arena);
  return aza_db_good(db);
}

bool archive_compact(Archive *a, bool *more, AzaError *error) {
  Ask k = {.a = a, .codec = codec_hold(a)};
  bool good;
  if (k.codec) good = aza_write(a->db, compress_some, &k, error);
  else {
    AzaArena arena = {0};
    AzaStr d = AZA_NONE;
    k.arena = &arena, k.text = &d;
    good = aza_read(a->db, NULL, ask_samples, &k, error);
    if (good && d.at && (good = aza_write(a->db, write_dictionary, &d, error))) codec_use(a, codec_new(d)), k.more = true;
    aza_arena_free(&arena);
  }
  codec_drop(k.codec);
  *more = good && k.more;
  return good;
}

static bool mend_some(AzaDb *db, void *of) {
  Ask *k = of;
  AzaArena arena = {0};
  AzaStr at = aza_one_str(db, &arena, "SELECT v FROM meta WHERE k = 'mended'", "");
  if (!text_is(at, "done")) {
    // SQLite counts the merge's own rows, and that's the only way to know it did something. The first step, with a negative number, gathers
    // every piece.
    int64_t before = aza_one_int(db, 0, "SELECT total_changes()", "");
    aza_sql(db, "INSERT INTO words (words, rank) VALUES ('merge', ?1)", "i", (int64_t)(at.at ? MEND_PAGES : -MEND_PAGES));
    k->more = aza_one_int(db, 0, "SELECT total_changes()", "") - before >= 2;
    put_meta(db, "mended", k->more ? S("going") : S("done"));
  }
  aza_arena_free(&arena);
  return aza_db_good(db);
}
bool archive_mend(Archive *a, bool *more, AzaError *error) {
  Ask k = {0};
  bool good = aza_write(a->db, mend_some, &k, error);
  *more = good && k.more;
  return good;
}

// ---- pictures

static bool ask_media(AzaDb *db, void *of) {
  Ask *k = of;
  AzaQuery *q = aza_query(db, "SELECT b.v, m.mime, m.n, m.seen < (SELECT max(seen) FROM media) - 64 FROM media m JOIN bytes b USING (n) WHERE m.k = ?1", "s", k->key);
  if (!aza_next(q)) return aza_db_good(db);
  *k->text = aza_put_str(k->arena, aza_col_str(q, 0)), *k->type = aza_put_str(k->arena, aza_col_str(q, 1));
  k->n = aza_col_int(q, 2), k->more = aza_col_int(q, 3);
  aza_done(q);
  return aza_db_good(db);
}
static bool seen_again(AzaDb *db, void *of) {  // among the last to go
  aza_sql(db, "UPDATE media SET seen = (SELECT max(seen) FROM media) + 1 WHERE n = ?1", "i", *(int64_t *)of);
  return aza_db_good(db);
}
bool archive_media(Archive *a, AzaArena *arena, AzaStr key, AzaStr *bytes, AzaStr *type, AzaError *error) {
  *bytes = *type = AZA_NONE;
  Ask k = {.arena = arena, .key = key, .text = bytes, .type = type};
  if (!aza_read(a->media, NULL, ask_media, &k, error)) return false;
  if (k.more) {
    int64_t *n = AZA_NEW(int64_t);
    *n = k.n;
    aza_write_lazy(a->media, seen_again, n, free);
  }
  return true;
}

static bool keep_media(AzaDb *db, void *of) {
  Ask *k = of;
  aza_sql(db, "DELETE FROM media WHERE k = ?1", "s", k->key);
  if (k->text->length > MEDIA_ITEM) return aza_db_good(db);
  aza_sql(db, "INSERT INTO media (k, seen, size, mime) VALUES (?1, (SELECT coalesce(max(seen), 0) + 1 FROM media), ?2, ?3)", "sis", k->key, (int64_t)k->text->length, *k->type);
  aza_sql(db, "INSERT INTO bytes (n, v) VALUES (?1, ?2)", "ib", aza_inserted(db), *k->text);
  aza_sql(db, "DELETE FROM media WHERE seen <= (SELECT seen FROM (SELECT seen, sum(size) OVER (ORDER BY seen DESC) AS held FROM media) WHERE held > ?1 ORDER BY seen DESC LIMIT 1)", "i", (int64_t)MEDIA_ALL);
  return aza_db_good(db);
}
bool archive_keep_media(Archive *a, AzaStr key, AzaStr bytes, AzaStr type, AzaError *error) {
  return aza_write(a->media, keep_media, &(Ask){.key = key, .text = &bytes, .type = &type}, error);
}
