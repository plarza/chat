// The engine's lists, read where they lie. Nothing in them is believed: every number that says where something is, is looked at before it is used.
#include "rows.h"

#include <math.h>
#include <stdlib.h>

enum { HEADER = 24, CHANGE = 32, STEP = 16 };                 // bytes
enum { CELL_NULL, CELL_INT, CELL_REAL, CELL_TEXT, CELL_BLOB };

Rows rows_in(const void *at, size_t length) {
  const uint8_t *b = at;
  if (!b || length < HEADER) return (Rows){};
  Rows r = {.base = b, .count = aza_le32(b), .columns = aza_le32(b + 4), .text = aza_le32(b + 8), .blobs = aza_le32(b + 12), .bytes = aza_le32(b + 16)};
  uint64_t cells = (uint64_t)r.count * r.columns;
  if (cells > length / 9) return (Rows){};                    // a byte for its kind and eight for itself
  if (r.count && !r.columns) return (Rows){};                 // rows of nothing could be four billion
  r.cells = HEADER + ((size_t)cells + 7 & ~(size_t)7);
  bool fits = r.cells + cells * 8 <= r.text && r.text <= r.blobs && r.blobs <= r.bytes && r.bytes <= length;
  return fits && !aza_le32(b + 20) ? r : (Rows){};            // 1 there: its texts are placed as JavaScript counts them
}

// A cell's kind, and the cell.
static int cell(const Rows *r, uint32_t row, uint32_t column, uint64_t *out) {
  if (row >= r->count || column >= r->columns) return CELL_NULL;
  size_t i = (size_t)row * r->columns + column;
  *out = aza_le64(r->base + r->cells + i * 8);
  return r->base[HEADER + i];
}

bool rows_null(const Rows *r, uint32_t row, uint32_t column) {
  uint64_t c;
  int kind = cell(r, row, column, &c);
  return kind == CELL_NULL || kind > CELL_BLOB;
}

int64_t rows_int(const Rows *r, uint32_t row, uint32_t column) {
  uint64_t c;
  switch (cell(r, row, column, &c)) {
    case CELL_INT: return (int64_t)c;
    case CELL_REAL: {
      double d;
      memcpy(&d, &c, 8);
      return isnan(d) ? 0 : d >= 0x1p63 ? INT64_MAX : d <= -0x1p63 ? INT64_MIN : (int64_t)d;
    }
    default: return 0;
  }
}

double rows_real(const Rows *r, uint32_t row, uint32_t column) {
  uint64_t c;
  switch (cell(r, row, column, &c)) {
    case CELL_INT: return (double)(int64_t)c;
    case CELL_REAL: {
      double d;
      memcpy(&d, &c, 8);
      return d;
    }
    default: return 0;
  }
}

AzaStr rows_str(const Rows *r, uint32_t row, uint32_t column) {
  uint64_t c;
  int kind = cell(r, row, column, &c);
  if (kind != CELL_TEXT && kind != CELL_BLOB) return AZA_NONE;
  size_t from = kind == CELL_TEXT ? r->text : r->blobs, end = kind == CELL_TEXT ? r->blobs : r->bytes;
  size_t at = (uint32_t)c, length = c >> 32;
  if (at > end - from || length > end - from - at) return AZA_NONE;
  return aza_bytes(r->base + from + at, length);
}

Rows rows_list(const Rows *r, uint32_t row, uint32_t column) {
  AzaStr s = rows_str(r, row, column);
  return rows_in(s.at, s.length);
}

// ---- updates

RowsUpdate rows_update(const ChatBytes *b) {
  const uint8_t *at = b ? chat_bytes_at(b) : NULL;
  size_t length = b ? chat_bytes_length(b) : 0;
  if (!at || length < 16) return (RowsUpdate){};
  uint64_t changes = aza_le64(at + 8);
  return (RowsUpdate){aza_le64(at), changes > (length - 16) / CHANGE ? 0 : (uint32_t)changes, at + 16, at + length};
}

bool rows_next(RowsUpdate *u, RowsChange *out) {
  if (!u->changes) return false;
  size_t left = (size_t)(u->end - u->at);
  if (left < CHANGE) return u->changes = 0;
  const uint8_t *at = u->at;
  uint32_t edits = aza_le32(at + 24), bytes = aza_le32(at + 28);
  left -= CHANGE;
  if (edits > left / STEP || bytes > left - (size_t)edits * STEP) return u->changes = 0;
  const uint8_t *steps = at + CHANGE, *rows = steps + (size_t)edits * STEP;
  *out = (RowsChange){aza_le32(at), edits, steps, rows_in(rows, bytes)};
  size_t padded = ((size_t)bytes + 7) & ~(size_t)7, after = (size_t)(u->end - rows);
  u->at = rows + (padded < after ? padded : after);
  u->changes--;
  return true;
}

RowsEdit rows_edit(const RowsChange *c, uint32_t i) {
  const RowsEdit nothing = {.kind = ROWS_REMOVE};
  if (i >= c->edits) return nothing;
  const uint8_t *at = c->steps + (size_t)i * STEP;
  uint32_t kind = aza_le32(at), a = aza_le32(at + 4), b = aza_le32(at + 8), n = aza_le32(at + 12), rows = c->rows.count;
  uint32_t there = b > rows ? 0 : n < rows - b ? n : rows - b;
  switch (kind) {
    case ROWS_RESET: return (RowsEdit){.kind = ROWS_RESET, .row = b, .count = there};
    case ROWS_REMOVE: return (RowsEdit){.kind = ROWS_REMOVE, .at = a, .count = n};
    case ROWS_MOVE: return (RowsEdit){.kind = ROWS_MOVE, .at = a, .to = b, .count = 1};
    case ROWS_INSERT: return (RowsEdit){.kind = ROWS_INSERT, .at = a, .row = b, .count = there};
    case ROWS_UPDATE: return b < rows ? (RowsEdit){.kind = ROWS_UPDATE, .at = a, .row = b, .count = 1} : nothing;
    default: return nothing;
  }
}

// ---- what is shown

static void let_go(void (*drop)(const void *), const void *item) {
  if (drop && item) drop(item);
}

void rows_apply(RowsShown *s, const RowsChange *c, const void *(*make)(const Rows *, uint32_t, void *), void (*drop)(const void *), void *of) {
  for (uint32_t i = 0; i < c->edits; i++) {
    RowsEdit e = rows_edit(c, i);
    size_t at = e.at < s->count ? e.at : s->count;
    switch (e.kind) {
      case ROWS_RESET: {
        // The new ones are made before the old ones go: what both have needn't be made again.
        RowsShown made = {.items = e.count ? AZA_ARRAY(const void *, e.count) : NULL, .room = e.count};
        for (; made.count < e.count; made.count++) made.items[made.count] = make(&c->rows, e.row + (uint32_t)made.count, of);
        rows_clear(s, drop);
        *s = made;
        break;
      }
      case ROWS_REMOVE: {
        size_t n = e.count < s->count - at ? e.count : s->count - at;
        for (size_t k = 0; k < n; k++) let_go(drop, s->items[at + k]);
        if (n) memmove(s->items + at, s->items + at + n, (s->count - at - n) * sizeof *s->items);
        s->count -= n;
        break;
      }
      case ROWS_MOVE: {
        if (e.at >= s->count) break;
        size_t to = e.to < s->count ? e.to : s->count - 1;
        const void *it = s->items[at];
        if (to > at) memmove(s->items + at, s->items + at + 1, (to - at) * sizeof *s->items);
        else memmove(s->items + to + 1, s->items + to, (at - to) * sizeof *s->items);
        s->items[to] = it;
        break;
      }
      case ROWS_INSERT: {
        if (!e.count) break;
        const void **made = aza_alloc_many(e.count, sizeof *made);   // while the list is whole: what is made may look at it
        for (uint32_t k = 0; k < e.count; k++) made[k] = make(&c->rows, e.row + k, of);
        if (s->room - s->count < e.count) {
          size_t room = s->room * 2 > s->count + e.count ? s->room * 2 : s->count + e.count;
          s->items = aza_grow(s->items, aza_times(room, sizeof *s->items));
          s->room = room;
        }
        memmove(s->items + at + e.count, s->items + at, (s->count - at) * sizeof *s->items);
        memcpy(s->items + at, made, e.count * sizeof *made);
        free(made);
        s->count += e.count;
        break;
      }
      case ROWS_UPDATE: {
        if (e.at >= s->count) break;
        const void *was = s->items[at];
        s->items[at] = make(&c->rows, e.row, of);
        let_go(drop, was);
        break;
      }
    }
  }
}

void rows_clear(RowsShown *s, void (*drop)(const void *)) {
  for (size_t i = 0; i < s->count; i++) let_go(drop, s->items[i]);
  free(s->items);
  *s = (RowsShown){};
}
