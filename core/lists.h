// What the screens are given: lists of typed rows in one buffer that's read where it lies (ios/core/rows.h), and what changed from one list to the
// next. A row is its cells, and two rows are the same when their bytes are.
#pragma once

#include "../.deps/protocol/c/base/base.h"

// Cells of one row after the other. A list within a row (its reactions) is a buffer of the same kind in a cell.
typedef struct { uint32_t columns; AzaBuf kinds, cells, text, blobs; } Cells;
void cells_text(Cells *c, AzaStr s);  // none is nothing
void cells_int(Cells *c, int64_t n);
void cells_real(Cells *c, double n);
void cells_blob(Cells *c, AzaStr bytes);
void cells_null(Cells *c);
void cells_list(Cells *c, Cells *list);  // nothing for an empty one; the list is let go of
uint32_t cells_rows(const Cells *c);
void cells_out(AzaBuf *out, const Cells *c);  // the finished buffer
void cells_free(Cells *c);
void cells_more(Cells *c, AzaStr rows);  // and those of a finished buffer

// A cell of a finished buffer; `s` is none unless it's text or bytes. Nothing for a place that isn't there.
typedef struct { enum { CELL_NONE, CELL_INT, CELL_REAL, CELL_TEXT, CELL_BLOB } kind; int64_t n; AzaStr s; } Cell;
uint32_t rows_count(AzaStr rows);
Cell cell_at(AzaStr rows, uint32_t row, uint32_t column);
void cells_put(Cells *c, Cell cell);  // as it was

// One row of a live list: which one it is for as long as it's shown, and its cells, finished. Counted (snap.h).
typedef struct { AzaStr id, cells; } Row;
const Row *row_new(AzaStr id, Cells *c);  // the cells are let go of
typedef struct { const Row **items; size_t count, room; } RowList;
void row_list_free(RowList *l);  // lets go of each

// An update: changes, each to one view. Begin one, add changes, and it's done.
typedef struct { AzaBuf bytes; } Changes;
void changes_begin(Changes *u, bool first);  // `first`: whatever was shown before goes
// From one list to the next in few steps; false when nothing changed, and then nothing is added.
bool changes_add(Changes *u, uint32_t view, uint32_t columns, const RowList *old, const RowList *new);
void changes_whole(Changes *u, uint32_t view, Cells *c);  // a list handed over whole; the cells are let go of
