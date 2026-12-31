#include "lists.h"

#include <stdlib.h>

#include "../.deps/protocol/c/base/snap.h"
#include "map.h"

enum { NOTHING, INT, REAL, TEXT, BLOB, HEADER = 24 };
typedef enum { RESET, REMOVE, MOVE, INSERT, UPDATE } Step;

// ---- cells

static void add_cell(Cells *c, uint8_t kind, uint64_t cell) {
  aza_add_byte(&c->kinds, kind);
  aza_put_le64(aza_add_space(&c->cells, 8), cell);
}
static void add_span(Cells *c, uint8_t kind, AzaBuf *heap, AzaStr s) {
  add_cell(c, kind, heap->length | (uint64_t)s.length << 32);
  aza_add(heap, s);
}

void cells_text(Cells *c, AzaStr s) { if (s.at) add_span(c, TEXT, &c->text, s); else add_cell(c, NOTHING, 0); }
void cells_blob(Cells *c, AzaStr s) { add_span(c, BLOB, &c->blobs, s); }
void cells_int(Cells *c, int64_t n) { add_cell(c, INT, (uint64_t)n); }
void cells_real(Cells *c, double n) { uint64_t bits; memcpy(&bits, &n, 8); add_cell(c, REAL, bits); }
void cells_null(Cells *c) { add_cell(c, NOTHING, 0); }
uint32_t cells_rows(const Cells *c) { return c->columns ? (uint32_t)(c->kinds.length / c->columns) : 0; }

void cells_free(Cells *c) {
  aza_free(&c->kinds), aza_free(&c->cells), aza_free(&c->text), aza_free(&c->blobs);
}

void cells_list(Cells *c, Cells *list) {
  if (!list->kinds.length) cells_null(c);
  else {
    AzaBuf b = {0};
    cells_out(&b, list);
    cells_blob(c, aza_all(&b));
    aza_free(&b);
  }
  cells_free(list);
}

void cells_out(AzaBuf *out, const Cells *c) {
  size_t cells = HEADER + (c->kinds.length + 7) / 8 * 8, text = cells + c->cells.length, blobs = text + c->text.length;
  uint32_t head[] = {cells_rows(c), c->columns, (uint32_t)text, (uint32_t)blobs, (uint32_t)(blobs + c->blobs.length), 0};
  aza_room(out, head[4]);
  aza_add(out, aza_bytes(head, sizeof head));
  aza_add(out, aza_all(&c->kinds));
  aza_add_space(out, cells - HEADER - c->kinds.length);
  aza_add(out, aza_all(&c->cells)), aza_add(out, aza_all(&c->text)), aza_add(out, aza_all(&c->blobs));
}

void cells_more(Cells *c, AzaStr r) {
  if (r.length < HEADER) return;
  size_t n = (size_t)aza_le32(r.at) * aza_le32(r.at + 4), cells = HEADER + (n + 7) / 8 * 8, text = aza_le32(r.at + 8), blobs = aza_le32(r.at + 12);
  for (size_t i = 0; i < n; i++) {
    uint8_t kind = (uint8_t)r.at[HEADER + i];
    uint64_t cell = aza_le64(r.at + cells + i * 8);
    if (kind == TEXT) cell += c->text.length;
    else if (kind == BLOB) cell += c->blobs.length;
    add_cell(c, kind, cell);
  }
  aza_add(&c->text, (AzaStr){r.at + text, blobs - text}), aza_add(&c->blobs, (AzaStr){r.at + blobs, r.length - blobs});
}

uint32_t rows_count(AzaStr r) { return r.length < HEADER ? 0 : aza_le32(r.at); }

Cell cell_at(AzaStr r, uint32_t row, uint32_t column) {
  uint32_t rows = rows_count(r), columns = rows ? aza_le32(r.at + 4) : 0;
  if (row >= rows || column >= columns) return (Cell){0};
  size_t count = (size_t)rows * columns, i = (size_t)row * columns + column, at = HEADER + (count + 7) / 8 * 8 + i * 8;
  if (at + 8 > r.length) return (Cell){0};
  Cell c = {.kind = (uint8_t)r.at[HEADER + i], .n = (int64_t)aza_le64(r.at + at)};
  if (c.kind != CELL_TEXT && c.kind != CELL_BLOB) return c;
  size_t from = (size_t)aza_le32(r.at + (c.kind == CELL_TEXT ? 8 : 12)) + (uint32_t)c.n, length = (uint64_t)c.n >> 32;
  if (from > r.length || length > r.length - from) return (Cell){0};
  c.s = (AzaStr){r.at + from, length};
  return c;
}

void cells_put(Cells *c, Cell cell) {
  if (cell.kind == CELL_TEXT) cells_text(c, cell.s);
  else if (cell.kind == CELL_BLOB) cells_blob(c, cell.s);
  else add_cell(c, cell.kind, cell.kind == CELL_NONE ? 0 : (uint64_t)cell.n);
}

const Row *row_new(AzaStr id, Cells *c) {
  AzaBuf b = {0};
  cells_out(&b, c);
  cells_free(c);
  Row *r = aza_snap_new(sizeof *r + b.length + id.length + 1, NULL);
  char *at = (char *)(r + 1);
  memcpy(at, b.at, b.length);
  if (id.length) memcpy(at + b.length, id.at, id.length);
  r->cells = (AzaStr){at, b.length}, r->id = (AzaStr){at + b.length, id.length};
  aza_free(&b);
  return r;
}

void row_list_free(RowList *l) {
  for (size_t i = 0; i < l->count; i++) aza_snap_drop(l->items[i]);
  free(l->items);
  *l = (RowList){0};
}

// ---- changes
// The version, how many changes; then each: view, flags (none of them ours), a total and a start (neither ours), how many steps, how long its
// rows are; the steps as four numbers each; the rows, up to a multiple of 8.

void changes_begin(Changes *u, bool first) {
  aza_put_le64(aza_add_space(&u->bytes, 16), first);
}

typedef AZA_LIST(uint32_t) Numbers;

static void step(Numbers *steps, Step kind, size_t a, size_t b, size_t c) {
  size_t all[] = {kind, a, b, c};
  for (int i = 0; i < 4; i++) AZA_PUSH(steps, (uint32_t)all[i]);
}

static void end_change(Changes *u, uint32_t view, const Numbers *steps, Cells *c) {
  uint64_t count = aza_le64(u->bytes.at + 8) + 1;
  aza_put_le64(u->bytes.at + 8, count);
  AzaBuf rows = {0};
  cells_out(&rows, c);
  cells_free(c);
  char *head = aza_add_space(&u->bytes, 32);
  aza_put_le32(head, view);
  aza_put_le32(head + 24, (uint32_t)(steps->count / 4)), aza_put_le32(head + 28, (uint32_t)rows.length);
  aza_add(&u->bytes, aza_bytes(steps->items, steps->count * 4));
  aza_add(&u->bytes, aza_all(&rows));
  aza_add_space(&u->bytes, -u->bytes.length & 7);
  aza_free(&rows);
}

void changes_whole(Changes *u, uint32_t view, Cells *c) {
  Numbers steps = {0};
  step(&steps, RESET, 0, 0, cells_rows(c));
  end_change(u, view, &steps, c);
  free(steps.items);
}

static bool same_row(const Row *a, const Row *b) { return a == b || aza_same(a->id, b->id); }
static bool same_cells(const Row *a, const Row *b) { return a == b || aza_same(a->cells, b->cells); }

// A list mostly grows at an end, has a row change, or has one row move to the top: those take one step each.
bool changes_add(Changes *u, uint32_t view, uint32_t columns, const RowList *old, const RowList *new) {
  size_t before = 0, after = 0, least = old->count < new->count ? old->count : new->count;
  while (before < least && same_row(old->items[before], new->items[before])) before++;
  while (after < least - before && same_row(old->items[old->count - 1 - after], new->items[new->count - 1 - after])) after++;
  const Row **a = old->items + before, **b = new->items + before;
  size_t an = old->count - before - after, bn = new->count - before - after;
  Numbers steps = {0}, changed = {0};
  Cells rows = {.columns = columns};
  uint32_t taken = 0;
#define TAKE(row) (cells_more(&rows, (row)->cells), taken++)
  if (an || bn) {
    Map was = {0}, is = {0};  // places + 1
    for (size_t i = 0; i < an; i++) map_put(&was, a[i]->id, (void *)(i + 1));
    for (size_t i = 0; i < bn; i++) map_put(&is, b[i]->id, (void *)(i + 1));
    bool none = before + after == 0;
    for (size_t i = 0; i < bn && none; i++) none = !map_has(&was, b[i]->id);
    if (none) {
      step(&steps, RESET, 0, 0, bn);
      for (size_t i = 0; i < bn; i++) TAKE(b[i]);
    } else {
      // What's shown as we go. First what goes, from the end.
      const Row **now = AZA_ARRAY(const Row *, an + bn + 1);
      size_t n = an;
      if (an) memcpy(now, a, an * sizeof *now);
      for (size_t end = n; end > 0;) {
        if (map_has(&is, now[end - 1]->id)) { end--; continue; }
        size_t start = end - 1;
        while (start && !map_has(&is, now[start - 1]->id)) start--;
        step(&steps, REMOVE, before + start, 0, end - start);
        memmove(now + start, now + end, (n - end) * sizeof *now);
        n -= end - start, end = start;
      }
      for (size_t i = 0; i < bn;) {
        if (i < n && same_row(now[i], b[i])) { i++; continue; }
        if (!map_has(&was, b[i]->id)) {
          size_t count = 1;
          while (i + count < bn && !map_has(&was, b[i + count]->id)) count++;
          step(&steps, INSERT, before + i, taken, count);
          memmove(now + i + count, now + i, (n - i) * sizeof *now);
          for (size_t k = 0; k < count; k++) now[i + k] = b[i + k], TAKE(b[i + k]);
          n += count, i += count;
          continue;
        }
        // The row here belongs further on, or the one that belongs here comes from there.
        size_t from = i, to = i;
        if (i + 1 < n && same_row(now[i + 1], b[i])) {
          to = (size_t)map_get(&is, now[i]->id) - 1;
          if (to > n - 1) to = n - 1;
        } else while (from < n && !same_row(now[from], b[i])) from++;
        if (from == n) break;  // two rows of one name: can't be
        const Row *one = now[from];
        if (from < to) memmove(now + from, now + from + 1, (to - from) * sizeof *now);
        else memmove(now + to + 1, now + to, (from - to) * sizeof *now);
        now[to] = one;
        step(&steps, MOVE, before + from, before + to, 1);
      }
      free(now);
      for (size_t i = 0; i < bn; i++) {
        size_t w = (size_t)map_get(&was, b[i]->id);
        if (w && !same_cells(a[w - 1], b[i])) AZA_PUSH(&changed, (uint32_t)(before + i));
      }
    }
    map_free(&was, NULL), map_free(&is, NULL);
  }
  for (size_t i = 0; i < before; i++) if (!same_cells(old->items[i], new->items[i])) AZA_PUSH(&changed, (uint32_t)i);
  for (size_t i = after; i-- > 0;) if (!same_cells(old->items[old->count - 1 - i], new->items[new->count - 1 - i])) AZA_PUSH(&changed, (uint32_t)(new->count - 1 - i));
  for (size_t i = 0; i < changed.count; i++) {
    step(&steps, UPDATE, changed.items[i], taken, 1);
    TAKE(new->items[changed.items[i]]);
  }
#undef TAKE
  bool any = steps.count;
  if (any) end_change(u, view, &steps, &rows);
  else cells_free(&rows);
  free(steps.items), free(changed.items);
  return any;
}
