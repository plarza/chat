// The account as the app before this one kept it (SQLite, encrypted by SQLCipher: chat.db and media.db), taken over the first time. Whatever can be
// worked out from the rest is left there: pages are made again as they're looked at. Goes when nobody has such a file any more.
#include <stdio.h>
#include <stdlib.h>
#include <sys/file.h>
#include <unistd.h>

#include "../.deps/protocol/c/base/snap.h"
#include "../.deps/protocol/c/keep/disk.h"
#include "../.deps/protocol/c/press/press.h"
#include "archive_inside.h"
#include "old_sqlite.h"
#include "pack.h"

enum { AT_ONCE = 1 << 13 };                                   // events to a commit

typedef struct { int64_t room, seq; } Where;
typedef struct {
  Archive *a;
  AzaError *error;
  AzaArena arena;
  Map rooms;                                                  // number → id
  AzaStr dictionary;
  AZA_LIST(Where) packed;                                     // events whose bytes are in packs
  Batch *b;
  size_t count;
  AzaBuf plain;
  Map media;
  bool bad;
} Import;

static AzaStr by_number(char out[static 8], int64_t n) { aza_put_le64(out, (uint64_t)n); return aza_bytes(out, 8); }
static bool flush(Import *m) {
  m->bad |= !archive_commit(m->a, m->b, false, m->error);
  m->b = batch_new(), m->count = 0;
  return !m->bad;
}

static bool take_meta(void *of, int64_t id, const OldValue *v, int count) {
  Import *m = of;
  (void)id;
  static const char *const not[] = {"zdict", "zat", "zdone", "mended", "pages", NULL};
  if (count < 2) return true;
  if (text_is(v[0].s, "zdict")) m->dictionary = aza_put_str(&m->arena, v[1].s);
  if (text_any(v[0].s, not)) return true;
  AzaBuf b = {0};
  aza_add(&b, v[1].s), batch_meta(m->b, aza_put_str(&m->arena, v[0].s).at, &b);
  return true;
}
static bool take_room(void *of, int64_t id, const OldValue *v, int count) {
  Import *m = of;
  char n[8];
  (void)id;
  if (count < 3) return true;
  map_put(&m->rooms, by_number(n, v[1].n), (void *)(uintptr_t)aza_put_str(&m->arena, v[0].s).at);
  if (v[2].s.at) batch_room_as(m->b, v[0].s, v[2].s);
  return true;
}
static bool take_file(void *of, int64_t id, const OldValue *v, int count) { (void)id; if (count > 1) batch_file(((Import *)of)->b, v[0].s, v[1].s); return true; }

static bool put(Import *m, int64_t room, int64_t seq, AzaStr bytes) {
  Record rec;
  char n[8];
  const char *name = map_get(&m->rooms, by_number(n, room));
  const Event *e = name && record_unpack(bytes, &rec) ? (rec.seq = seq, event_new(&rec)) : NULL;
  if (!e) return true;
  batch_event(m->b, aza_str(name), e), aza_snap_drop(e);
  return true;
}
static bool take_event(void *of, int64_t id, const OldValue *v, int count) {
  Import *m = of;
  (void)id;
  AzaStr s = count > 9 ? v[9].s : AZA_NONE;
  if (!s.length) return true;
  if (s.at[0] == 2) { AZA_PUSH(&m->packed, ((Where){v[1].n, v[2].n})); return true; }
  AzaStr bytes = aza_from(s, 1);
  if (s.at[0] == 1) { aza_clear(&m->plain); if (!aza_unpress(&m->plain, bytes, 1 << 28, m->dictionary)) return true; bytes = aza_all(&m->plain); }
  return put(m, v[1].n, v[2].n, bytes) && (++m->count < AT_ONCE || flush(m));
}
static int by_where(const void *a, const void *b) {
  const Where *x = a, *y = b;
  return x->room != y->room ? (x->room > y->room) - (x->room < y->room) : (x->seq > y->seq) - (x->seq < y->seq);
}
static bool take_pack(void *of, int64_t id, const OldValue *v, int count) {
  Import *m = of;
  (void)id;
  aza_clear(&m->plain);
  if (count < 3 || !aza_unpress(&m->plain, v[2].s, 1 << 28, AZA_NONE)) return true;
  Unpack u = {.rest = aza_all(&m->plain)};
  for (size_t n = unpack_list(&u); n && !u.bad; n--) {
    if (unpack_list(&u) != 2) break;
    Where at = {v[0].n, unpack_int(&u)};
    AzaStr bytes = unpack_str(&u);
    // One that was deleted, or stored again by itself, is still in here.
    if (bytes.at && m->packed.count && bsearch(&at, m->packed.items, m->packed.count, sizeof at, by_where)) put(m, at.room, at.seq, bytes), m->count++;
  }
  return m->count < AT_ONCE || flush(m);
}

typedef struct { int64_t k; AzaBuf v; } SmallOne;
typedef struct { AZA_LIST(SmallOne) all; size_t bytes; Import *m; } Smalls;
static bool write_small(AzaTxn *t, void *of) {
  Smalls *s = of;
  for (size_t i = 0; i < s->all.count; i++) {
    AzaKey k = {0};
    aza_key_u64(&k, (uint64_t)s->all.items[i].k), aza_set(t, T_SMALL, aza_key(&k), aza_all(&s->all.items[i].v));
  }
  return aza_txn_good(t);
}
static bool flush_small(Smalls *s) {
  if (s->all.count) s->m->bad |= !aza_keep_write(s->m->a->db, write_small, s, s->m->error);
  for (size_t i = 0; i < s->all.count; i++) aza_free(&s->all.items[i].v);
  s->all.count = s->bytes = 0;
  return !s->m->bad;
}
static bool take_small(void *of, int64_t id, const OldValue *v, int count) {
  Smalls *s = of;
  AzaBuf b = {0};
  if (count < 2 || !v[1].s.length) return true;
  aza_add(&b, v[1].s), s->bytes += b.length;
  AZA_PUSH(&s->all, ((SmallOne){id, b}));
  return s->bytes < 1 << 22 || flush_small(s);
}

typedef struct { AzaStr key, type; } OldPicture;
static bool take_media(void *of, int64_t id, const OldValue *v, int count) {
  Import *m = of;
  char n[8];
  if (count < 5) return true;
  OldPicture *p = AZA_PUT(&m->arena, OldPicture);
  p->key = aza_put_str(&m->arena, v[1].s), p->type = v[4].s.at ? aza_put_str(&m->arena, v[4].s) : AZA_NONE;
  map_put(&m->media, by_number(n, id), p);
  return true;
}
static bool take_bytes(void *of, int64_t id, const OldValue *v, int count) {
  Import *m = of;
  char n[8];
  const OldPicture *p = map_get(&m->media, by_number(n, id));
  if (p && count > 1 && v[1].s.length) archive_keep_media(m->a, p->key, v[1].s, p->type, NULL);
  return true;
}

static bool imported(AzaTxn *t, void *of) { *(bool *)of = aza_has(t, T_META, S("imported")); return true; }
static bool say_imported(AzaTxn *t, void *of) { (void)of; meta_put(t, S("imported"), S("1")); return true; }
static void remove_old(const char *folder, const char *name) {
  static const char *const ends[] = {"", "-wal", "-shm"};
  char path[4096];
  for (int i = 0; i < 3; i++) if (snprintf(path, sizeof path, "%s/%s%s", folder, name, ends[i]), aza_exists(path)) unlink(path);
}

bool import_before(Archive *a, const char *folder, const uint8_t key[static 32], AzaError *error) {
  char path[4096];
  bool done = false;
  snprintf(path, sizeof path, "%s/chat.db", folder);
  if (!aza_exists(path)) return true;
#ifndef __wasm__
  char lock[4096];                                            // the app and its extension may both be opened for the first time
  snprintf(lock, sizeof lock, "%s/import.lock", folder);
  int locked = aza_disk_open(lock, NULL);
  aza_disk_lock(locked, true);
#endif
  if (!aza_keep_read(a->db, imported, &done, error)) return false;
  Import m = {.a = a, .error = error, .b = batch_new()};
  AzaError why = {0};
  OldFile *f = done ? NULL : old_open(path, key, &why);
  if (f) {
    int64_t began = (int64_t)aza_ticks_ms();
    bool good = old_each(f, "meta", take_meta, &m) && old_each(f, "rooms", take_room, &m) && old_each(f, "files", take_file, &m) && flush(&m);
    good = good && old_each(f, "events", take_event, &m) && !m.bad;
    size_t alone = m.packed.count;
    if (alone) qsort(m.packed.items, alone, sizeof *m.packed.items, by_where);
    good = good && old_each(f, "packs", take_pack, &m) && !m.bad && flush(&m);
    Smalls s = {.m = &m};
    if (good) old_each(f, "previews", take_small, &s), good = flush_small(&s);
    free(s.all.items);
    done = good && aza_keep_write_durable(a->db, say_imported, NULL, error);
    old_close(f);
    if (!done) aza_fail(error, AZA_MALFORMED, "what was kept before doesn't read");
    else aza_log("the store of the app before this one was taken over in %lld ms", (long long)((int64_t)aza_ticks_ms() - began));
  } else if (!done) aza_fail(error, why.problem ? why.problem : AZA_MALFORMED, "what was kept before doesn't open: %s", why.message);
  batch_drop(m.b), map_free(&m.rooms, NULL), aza_free(&m.plain), free(m.packed.items), aza_arena_free(&m.arena);
  if (done) remove_old(folder, "chat.db");
#ifndef __wasm__
  if (done) unlink(lock);
  aza_disk_lock(locked, false), locked >= 0 ? aza_disk_close(locked) : (void)0;
#endif
  return done;
}

void import_media(Archive *a, const char *folder, const uint8_t key[static 32]) {
  char path[4096];
  snprintf(path, sizeof path, "%s/media.db", folder);
  if (!aza_exists(path)) return;
  OldFile *f = old_open(path, key, NULL);
  Import m = {.a = a};
  if (f && old_each(f, "media", take_media, &m)) old_each(f, "bytes", take_bytes, &m);
  old_close(f), map_free(&m.media, NULL), aza_arena_free(&m.arena);
  remove_old(folder, "media.db");
}
