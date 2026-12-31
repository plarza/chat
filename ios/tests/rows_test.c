// The engine's lists, true ones and hostile ones: `TEST_ROWS`, under the sanitizers. Seconds to go on for as its argument.
//   clang -std=gnu23 -g -O1 -fsanitize=address,undefined -DTEST_ROWS -Icore -I../core/include -I$BASE tests/rows_test.c core/rows.c $BASE/base.c -o rows_test
#ifdef TEST_ROWS
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#include "rows.h"

static int wrong;
#define SO(what) ((what) ? (void)0 : (void)(wrong++, printf("%d: %s\n", __LINE__, #what)))

struct ChatBytes { const uint8_t *at; size_t length; };
const void *chat_bytes_at(const ChatBytes *b) { return b->at; }
size_t chat_bytes_length(const ChatBytes *b) { return b->length; }

static uint64_t seed = 7;
static uint32_t next(uint32_t n) {
  seed = seed * 6364136223846793005 + 1442695040888963407;
  return n ? (uint32_t)(seed >> 33) % n : 0;
}

// ---- as the engine writes them
typedef struct { int kind; int64_t i; double d; const char *s; size_t n; } Cell;   // kinds as in rows.rs
static void put32(AzaBuf *b, uint32_t n) { aza_add(b, aza_bytes(&n, 4)); }
static void put64(AzaBuf *b, uint64_t n) { aza_add(b, aza_bytes(&n, 8)); }
static void rows_out(AzaBuf *b, const Cell *cells, uint32_t rows, uint32_t columns) {
  size_t n = (size_t)rows * columns;
  AzaBuf text = {}, blobs = {}, body = {};
  for (size_t i = 0; i < n; i++) {
    uint64_t c = (uint64_t)cells[i].i;
    if (cells[i].kind == 2) memcpy(&c, &cells[i].d, 8);
    if (cells[i].kind > 2) {
      AzaBuf *heap = cells[i].kind == 3 ? &text : &blobs;
      c = heap->length | (uint64_t)cells[i].n << 32;
      aza_add(heap, aza_bytes(cells[i].s, cells[i].n));
    }
    put64(&body, c);
  }
  uint32_t at = (uint32_t)(24 + (n + 7 & ~7ul) + n * 8);
  put32(b, rows), put32(b, columns), put32(b, at), put32(b, at + (uint32_t)text.length), put32(b, at + (uint32_t)(text.length + blobs.length)), put32(b, 0);
  for (size_t i = 0; i < (n + 7 & ~7ul); i++) aza_add_byte(b, i < n ? (uint8_t)cells[i].kind : 0);
  aza_add(b, aza_all(&body)), aza_add(b, aza_all(&text)), aza_add(b, aza_all(&blobs));
  aza_free(&text), aza_free(&blobs), aza_free(&body);
}
static void update_out(AzaBuf *b, uint64_t version, uint64_t changes) { put64(b, version), put64(b, changes); }
static void change_out(AzaBuf *b, uint32_t view, const uint32_t (*steps)[4], uint32_t n, AzaStr rows) {
  put32(b, view), put32(b, 0), put64(b, 0), put64(b, 0), put32(b, n), put32(b, (uint32_t)rows.length);
  for (uint32_t i = 0; i < n; i++) for (int k = 0; k < 4; k++) put32(b, steps[i][k]);
  aza_add(b, rows);
  while (b->length & 7) aza_add_byte(b, 0);
}

static int made, dropped;
static const void *make(const Rows *r, uint32_t row, void *of) {
  int64_t *it = malloc(sizeof *it);
  *it = rows_int(r, row, 0);
  made++;
  return it;
}
static void drop(const void *item) { dropped++; free((void *)item); }

static void true_ones(void) {
  AzaBuf inner = {}, b = {};
  rows_out(&inner, (Cell[]){{3, .s = "in", .n = 2}}, 1, 1);
  Cell cells[] = {{1, .i = -5}, {3, .s = "Zoë", .n = 4}, {0}, {2, .d = 1.5}, {4, .s = inner.at, .n = inner.length},
                  {1, .i = INT64_MAX}, {3, .s = "", .n = 0}, {4, .s = "\0x", .n = 2}, {2, .d = NAN}, {0}};
  rows_out(&b, cells, 2, 5);
  Rows r = rows_in(b.at, b.length);
  SO(r.count == 2 && r.columns == 5);
  SO(rows_int(&r, 0, 0) == -5 && rows_int(&r, 1, 0) == INT64_MAX && rows_real(&r, 0, 0) == -5);
  SO(aza_same(rows_str(&r, 0, 1), AZA_STR("Zoë")) && rows_str(&r, 1, 1).at && !rows_str(&r, 1, 1).length);
  SO(rows_null(&r, 0, 2) && !rows_str(&r, 0, 2).at && !rows_null(&r, 0, 0) && rows_null(&r, 2, 0) && rows_null(&r, 0, 5));
  SO(rows_real(&r, 0, 3) == 1.5 && rows_int(&r, 0, 3) == 1 && rows_int(&r, 1, 3) == 0);
  Rows in = rows_list(&r, 0, 4);
  SO(in.count == 1 && aza_same(rows_str(&in, 0, 0), AZA_STR("in")) && !rows_list(&r, 0, 1).count && !rows_list(&r, 0, 2).count);
  SO(rows_bit(&r, 0, 0, 0) && !rows_bit(&r, 0, 0, 2));
  SO(!rows_in(b.at, b.length - 1).count && !rows_in(NULL, 0).count);
  aza_free(&b), aza_free(&inner);

  // Steps as the engine's `diff` writes them, on 0 1 2 3.
  Cell four[] = {{1, .i = 0}, {1, .i = 1}, {1, .i = 2}, {1, .i = 3}}, two[] = {{1, .i = 8}, {1, .i = 9}};
  AzaBuf first = {}, more = {}, u = {};
  rows_out(&first, four, 4, 1), rows_out(&more, two, 2, 1);
  update_out(&u, 1, 2);
  change_out(&u, 0, (uint32_t[][4]){{0, 0, 0, 4}}, 1, aza_all(&first));
  change_out(&u, 1, (uint32_t[][4]){{1, 1, 0, 2}, {3, 1, 0, 1}, {2, 0, 2, 1}, {4, 0, 1, 1}, {9, 0, 0, 1}, {4, 77, 0, 1}, {3, 0, 1, 77}}, 7, aza_all(&more));
  ChatBytes bytes = {(uint8_t *)u.at, u.length};
  RowsUpdate up = rows_update(&bytes);
  RowsShown s = {};
  RowsChange c;
  int seen = 0;
  SO(up.version == 1 && up.changes == 2);
  while (rows_next(&up, &c)) SO(c.view == (uint32_t)seen++), rows_apply(&s, &c, make, drop, NULL);
  // 0 3 → 0 8 3 → 8 3 0 → 9 3 0 → and what one too many to insert leaves: 9 before.
  SO(seen == 2 && s.count == 4 && *(int64_t *)s.items[0] == 9 && *(int64_t *)s.items[1] == 9 && *(int64_t *)s.items[2] == 3 && *(int64_t *)s.items[3] == 0);
  rows_clear(&s, drop);
  SO(made == dropped);
  aza_free(&first), aza_free(&more), aza_free(&u);
}

// All of it is read, wherever it says it is; what it is doesn't matter.
static uint64_t sum;
static void read_all(const Rows *r, int deep) {
  uint32_t rows = r->count < 64 ? r->count : 64, columns = r->columns < 64 ? r->columns : 64;
  for (uint32_t i = 0; i <= rows; i++)
    for (uint32_t k = 0; k <= columns; k++) {
      uint32_t row = i == rows ? r->count - next(2) : i, column = k == columns ? r->columns - next(2) : k;
      sum += (uint64_t)rows_int(r, row, column) + rows_null(r, row, column) + (rows_real(r, row, column) > 0);
      AzaStr s = rows_str(r, row, column);
      for (size_t n = 0; n < s.length; n += s.length > 4096 ? 61 : 1) sum += (uint8_t)s.at[n];
      if (s.length) sum += (uint8_t)s.at[s.length - 1];
      if (deep < 4) {
        Rows in = rows_list(r, row, column);
        if (in.count) read_all(&in, deep + 1);
      }
    }
}

static void fuzz(double seconds) {
  struct timespec began, now;
  clock_gettime(CLOCK_MONOTONIC, &began);
  RowsShown shown = {};
  uint64_t turns = 0, whole = 0;
  for (;; turns++) {
    clock_gettime(CLOCK_MONOTONIC, &now);
    if ((double)(now.tv_sec - began.tv_sec) + (double)(now.tv_nsec - began.tv_nsec) / 1e9 > seconds) break;
    // A true one of any shape…
    AzaBuf u = {};
    uint32_t changes = next(4);
    update_out(&u, next(3), changes);
    for (uint32_t i = 0; i < changes; i++) {
      AzaBuf rows = {}, inner = {};
      rows_out(&inner, (Cell[]){{3, .s = "abc", .n = next(4)}, {1, .i = next(9)}}, 2, 1);
      uint32_t n = next(9), columns = 1 + next(5);
      Cell cells[64];
      for (uint32_t k = 0; k < n * columns; k++) cells[k] = (Cell){(int)next(5), .i = (int64_t)seed, .s = next(2) ? "some text" : inner.at, .n = next(10)};
      for (uint32_t k = 0; k < n * columns; k++) if (cells[k].kind == 4 && next(2)) cells[k].s = inner.at, cells[k].n = inner.length;
      for (uint32_t k = 0; k < n * columns; k++) if (cells[k].kind == 2) cells[k].d = ldexp(next(99), (int)next(200) - 100);
      rows_out(&rows, cells, n, columns);
      uint32_t steps[8][4], many = next(9);
      for (uint32_t k = 0; k < many; k++) steps[k][0] = next(6), steps[k][1] = next(12), steps[k][2] = next(12), steps[k][3] = next(12);
      change_out(&u, next(3), steps, many, aza_all(&rows));
      aza_free(&rows), aza_free(&inner);
    }
    // …with some of its bytes others, and cut off anywhere.
    for (uint32_t k = next(6); k; k--) {
      size_t at = next((uint32_t)u.length);
      switch (next(4)) {
        case 0: u.at[at] = (char)next(256); break;
        case 1: u.at[at] ^= (char)(1 << next(8)); break;
        case 2: if (at + 4 <= u.length) memcpy(u.at + (at & ~3ul), (uint32_t[]){(uint32_t[]){0, 1, UINT32_MAX, INT32_MAX, (uint32_t)u.length, 1u << 31}[next(6)]}, 4); break;
        default: if (at + 8 <= u.length) memset(u.at + (at & ~7ul), next(2) ? 0xff : 0, 8);
      }
    }
    size_t length = next(3) ? u.length : next((uint32_t)u.length + 1);
    // In a place of exactly its size: a byte further is somebody else's.
    uint8_t *exact = malloc(length ? length : 1);
    memcpy(exact, u.at, length);
    ChatBytes bytes = {exact, length};
    RowsUpdate up = rows_update(&bytes);
    RowsChange c;
    while (rows_next(&up, &c)) {
      whole++;
      read_all(&c.rows, 0);
      for (uint32_t i = 0; i < c.edits && i < 64; i++) sum += rows_edit(&c, i).count;
      if (c.edits < 64) rows_apply(&shown, &c, make, drop, NULL);
      if (shown.count > 4096) rows_clear(&shown, drop);
    }
    Rows r = rows_in(exact, length);
    read_all(&r, 0);
    if (length > 16) r = rows_in(exact + 16, length - 16), read_all(&r, 0);
    free(exact);
    aza_free(&u);
  }
  rows_clear(&shown, drop);
  SO(made == dropped);
  printf("%llu updates, %llu changes in them read (%llx)\n", turns, whole, sum & 15);
}

int main(int argc, char **argv) {
  true_ones();
  fuzz(argc > 1 ? atof(argv[1]) : 1);
  puts(wrong ? "WRONG" : "rows: all right");
  return wrong != 0;
}
#endif
