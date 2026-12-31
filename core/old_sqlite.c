#include "old_sqlite.h"

#include <stdio.h>
#include <stdlib.h>

#include "../.deps/protocol/c/crypto/aes.h"
#include "../.deps/protocol/c/crypto/sha2.h"
#include "../.deps/protocol/c/keep/disk.h"

enum { MOST_COLUMNS = 32, DEEP = 32, SEALED = 80 };           // of an encrypted page: 16 bytes it was begun with, 64 that vouch for it

typedef struct { uint32_t page; uint64_t at; } InLog;
struct OldFile {
  int file, log;
  uint32_t size, usable;
  bool sealed;
  uint8_t key[32], vouch[32];
  InLog *logged;                                              // by page, the last of each
  size_t logged_count;
  struct { uint32_t page; uint8_t *at; } kept[DEEP];
  uint32_t next;
};

static uint32_t sum_word(const uint8_t *p, bool big) { return big ? aza_be32(p) : aza_le32(p); }
static void sum(uint32_t s[2], const uint8_t *p, size_t n, bool big) { for (; n >= 8; p += 8, n -= 8) s[0] += sum_word(p, big) + s[1], s[1] += sum_word(p + 4, big) + s[0]; }
static int by_page(const void *a, const void *b) { const InLog *x = a, *y = b; return x->page != y->page ? (x->page > y->page) - (x->page < y->page) : (x->at > y->at) - (x->at < y->at); }

static void read_log(OldFile *f) {
  uint8_t head[32], frame[24];
  if (f->log < 0 || !aza_disk_read(f->log, head, 32, 0) || (aza_be32(head) & ~1u) != 0x377f0682 || aza_be32(head + 8) != f->size) return;
  bool big = aza_be32(head) & 1;
  uint32_t s[2] = {0};
  sum(s, head, 24, big);
  if (s[0] != aza_be32(head + 24) || s[1] != aza_be32(head + 28)) return;
  AZA_LIST(InLog) all = {0};
  size_t whole = 0;
  uint8_t *page = malloc(f->size);
  for (uint64_t at = 32; aza_disk_read(f->log, frame, 24, at) && aza_disk_read(f->log, page, f->size, at + 24); at += 24 + f->size) {
    if (memcmp(frame + 8, head + 16, 8)) break;
    sum(s, frame, 8, big), sum(s, page, f->size, big);
    if (s[0] != aza_be32(frame + 16) || s[1] != aza_be32(frame + 20)) break;
    AZA_PUSH(&all, ((InLog){aza_be32(frame), at + 24}));
    if (aza_be32(frame + 4)) whole = all.count;               // a commit ends here
  }
  free(page);
  if (whole) qsort(all.items, whole, sizeof *all.items, by_page);
  for (size_t i = 0; i < whole; i++) if (i + 1 == whole || all.items[i + 1].page != all.items[i].page) all.items[f->logged_count++] = all.items[i];
  f->logged = all.items;
}

static bool page_into(OldFile *f, uint32_t n, uint8_t *out) {
  size_t lo = 0, hi = f->logged_count;
  while (lo < hi) { size_t mid = (lo + hi) / 2; if (f->logged[mid].page < n) lo = mid + 1; else hi = mid; }
  bool logged = lo < f->logged_count && f->logged[lo].page == n;
  if (!n || !aza_disk_read(logged ? f->log : f->file, out, f->size, logged ? f->logged[lo].at : (uint64_t)(n - 1) * f->size)) return false;
  if (!f->sealed) return true;
  size_t from = n == 1 ? 16 : 0, length = f->size - SEALED - from;
  uint8_t number[4], is[64], iv[16];
  aza_put_le32(number, n);
  AzaStr all[] = {aza_bytes(out + from, length + 16), aza_bytes(number, 4)};
  aza_hmac_sha512(aza_bytes(f->vouch, 32), all, 2, is);
  if (!aza_same_secret(is, out + f->size - 64, 64)) return false;
  memcpy(iv, out + f->size - SEALED, 16);
  aza_cbc_blocks(f->key, iv, out + from, length, out + from, true);
  if (n == 1) memcpy(out, "SQLite format 3", 16);
  return true;
}
static const uint8_t *page_at(OldFile *f, uint32_t n, int deep) {  // each level has a place of its own
  if (f->kept[deep].page == n) return f->kept[deep].at;
  if (!f->kept[deep].at) f->kept[deep].at = malloc(f->size);
  f->kept[deep].page = 0;
  if (!page_into(f, n, f->kept[deep].at)) return NULL;
  return f->kept[deep].page = n, f->kept[deep].at;
}

OldFile *old_open(const char *path, const uint8_t *key, AzaError *error) {
  if (!aza_disk_exists(path)) return aza_fail(error, AZA_MISSING, "there is none"), NULL;
  OldFile *f = AZA_NEW(OldFile);
  char log[4096];
  snprintf(log, sizeof log, "%s-wal", path);
  f->file = aza_disk_open(path, error), f->log = aza_disk_exists(log) ? aza_disk_open(log, NULL) : -1;
  uint8_t head[100];
  bool good = f->file >= 0 && (aza_disk_read(f->file, head, 100, 0) || aza_fail(error, AZA_MALFORMED, "it's empty"));
  if (good && key) {
    f->sealed = true, f->size = 4096, f->usable = 4096 - SEALED, memcpy(f->key, key, 32);
    uint8_t salt[16];
    for (int i = 0; i < 16; i++) salt[i] = head[i] ^ 0x3a;
    aza_pbkdf2_sha512(aza_bytes(key, 32), aza_bytes(salt, 16), 2, f->vouch, 32);
  } else if (good) f->size = aza_be16(head + 16) == 1 ? 65536 : aza_be16(head + 16), f->usable = f->size - head[20], good = f->size >= 512;
  if (good) read_log(f), good = page_at(f, 1, 0) && !memcmp(f->kept[0].at, "SQLite format 3", 16);
  if (good) return f;
  aza_fail(error, AZA_MALFORMED, "it doesn't read"), old_close(f);
  return NULL;
}
void old_close(OldFile *f) {
  if (!f) return;
  if (f->file >= 0) aza_disk_close(f->file);
  if (f->log >= 0) aza_disk_close(f->log);
  for (int i = 0; i < DEEP; i++) free(f->kept[i].at);
  aza_wipe(f->key, 32), aza_wipe(f->vouch, 32), free(f->logged), free(f);
}

static size_t number_at(const uint8_t *p, const uint8_t *end, uint64_t *out) {  // how many bytes it takes; 0: it isn't one
  uint64_t n = 0;
  for (size_t i = 0; i < 9 && p + i < end; i++) {
    if (i == 8) return *out = n << 8 | p[i], 9;
    n = n << 7 | (p[i] & 127);
    if (!(p[i] & 128)) return *out = n, i + 1;
  }
  return 0;
}

typedef struct { OldFile *f; bool (*row)(void *of, int64_t id, const OldValue *v, int count); void *of; AzaBuf whole; bool enough; } Each;

static bool cell_row(Each *e, const uint8_t *p, const uint8_t *end, uint64_t length, int64_t id, bool table) {
  OldFile *f = e->f;
  uint64_t u = f->usable, most = table ? u - 35 : (u - 12) * 64 / 255 - 23, least = (u - 12) * 32 / 255 - 23, here = length;
  if (length > 1ull << 31) return false;
  if (length > most) here = least + (length - least) % (u - 4), here = here > most ? least : here;
  if ((uint64_t)(end - p) < here + (length > here ? 4 : 0)) return false;
  const uint8_t *all = p;
  if (length > here) {                                        // the rest is in pages of its own
    aza_clear(&e->whole), aza_add(&e->whole, aza_bytes(p, here));
    for (uint32_t next = aza_be32(p + here); e->whole.length < length;) {
      const uint8_t *more = page_at(f, next, DEEP - 1);
      if (!more) return false;
      uint64_t n = length - e->whole.length < u - 4 ? length - e->whole.length : u - 4;
      aza_add(&e->whole, aza_bytes(more + 4, n)), next = aza_be32(more);
    }
    all = (const uint8_t *)e->whole.at;
  }
  const uint8_t *stop = all + length;
  uint64_t head;
  size_t at = number_at(all, stop, &head);
  if (!at || head > length) return false;
  OldValue v[MOST_COLUMNS] = {0};
  int count = 0;
  const uint8_t *body = all + head;
  while (at < head && count < MOST_COLUMNS) {
    uint64_t type;
    size_t n = number_at(all + at, all + head, &type), size;
    if (!n) return false;
    at += n;
    OldValue *one = &v[count++];
    if (type >= 12) size = (size_t)((type - 12) / 2), *one = (OldValue){.kind = OLD_BYTES, .s = aza_bytes(body, size)};
    else {
      static const uint8_t sizes[12] = {0, 1, 2, 3, 4, 6, 8, 8, 0, 0, 0, 0};
      size = sizes[type];
      if ((size_t)(stop - body) < size) return false;
      uint64_t bits = 0;
      for (size_t i = 0; i < size; i++) bits = bits << 8 | body[i];
      if (type == 7) one->kind = OLD_REAL, memcpy(&one->real, &bits, 8);
      else if (type) one->kind = OLD_INT, one->n = type == 8 ? 0 : type == 9 ? 1 : (int64_t)(bits << (64 - size * 8)) >> (64 - size * 8);
    }
    if ((size_t)(stop - body) < size) return false;
    body += size;
  }
  e->enough = !e->row(e->of, id, v, count);
  return true;
}

static bool walk(Each *e, uint32_t n, int deep) {
  if (deep >= DEEP - 1) return false;
  const uint8_t *page = page_at(e->f, n, deep), *end = page + e->f->usable, *h = page + (n == 1 ? 100 : 0);
  if (!page) return false;
  int kind = h[0], count = aza_be16(h + 3);
  bool inner = kind == 5 || kind == 2, table = kind == 5 || kind == 13;
  if (!inner && kind != 13 && kind != 10) return false;
  const uint8_t *cells = h + (inner ? 12 : 8);
  if (cells + count * 2 > end) return false;
  for (int i = 0; i < count && !e->enough; i++) {
    const uint8_t *c = page + aza_be16(cells + i * 2);
    if (c < cells || c + 4 > end) return false;
    if (inner) {
      if (!walk(e, aza_be32(c), deep + 1)) return false;
      if (e->enough) break;
      if (table) continue;
      c += 4;
    }
    uint64_t length, id = 0;
    size_t took = number_at(c, end, &length);
    if (!took) return false;
    c += took;
    if (table) { if (!(took = number_at(c, end, &id))) return false; c += took; }
    if (!cell_row(e, c, end, length, (int64_t)id, table)) return false;
  }
  return e->enough || !inner || walk(e, aza_be32(h + 8), deep + 1);
}

typedef struct { const char *name; uint32_t page; AzaBuf sql; } Named1;
static bool is_it(void *of, int64_t id, const OldValue *v, int count) {
  Named1 *n = of;
  (void)id;
  if (count < 4 || !aza_same(v[0].s, AZA_STR("table")) || !aza_same(v[1].s, aza_str(n->name))) return true;
  if (count > 4) aza_add(&n->sql, v[4].s);
  return n->page = (uint32_t)v[3].n, false;
}
bool old_each(OldFile *f, const char *table, bool (*row)(void *of, int64_t id, const OldValue *v, int count), void *of) {
  Named1 n = {.name = table};
  Each look = {.f = f, .row = is_it, .of = &n}, e = {.f = f, .row = row, .of = of};
  bool good = walk(&look, 1, 0) && n.page && walk(&e, n.page, 0);
  aza_free(&look.whole), aza_free(&e.whole), aza_free(&n.sql);
  return good;
}
int old_column(OldFile *f, const char *table, const char *name) {
  Named1 n = {.name = table};
  Each look = {.f = f, .row = is_it, .of = &n};
  int at = -1, i = 0, deep = 0;
  if (walk(&look, 1, 0) && n.page) {                          // the first word of each part of what made the table
    AzaStr sql = aza_all(&n.sql);
    bool first = false;
    for (size_t c = 0; c < sql.length && at < 0; c++) {
      char x = sql.at[c];
      if (x == '(' && !deep++) { first = true; continue; }
      if (x == ')' && !--deep) break;
      if (x == ',' && deep == 1) { i++, first = true; continue; }
      if (!first || deep != 1 || strchr(" \t\r\n\"`[", x)) continue;
      first = false;
      AzaStr rest = aza_from(sql, c);
      size_t l = strlen(name);
      if (aza_starts(rest, aza_str(name)) && rest.length > l && strchr(" \t\r\n\"`],)", rest.at[l])) at = i;
    }
  }
  aza_free(&look.whole), aza_free(&n.sql);
  return at;
}
