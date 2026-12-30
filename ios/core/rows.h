// Lists from the engine, read where they lie (sdk/src/rows.rs; protocol's store/crates/store/src/rows.rs and live.rs say how they are laid out).
// Whatever is asked for that isn't there answers as nothing: a wrong column can't be read past the end.
#pragma once
#include "base.h"
#include "chat_engine.h"

typedef struct { const uint8_t *base; size_t bytes; uint32_t count, columns; size_t cells, text, blobs; } Rows;
Rows rows_in(const void *at, size_t length);
bool rows_null(const Rows *r, uint32_t row, uint32_t column);
int64_t rows_int(const Rows *r, uint32_t row, uint32_t column);
double rows_real(const Rows *r, uint32_t row, uint32_t column);
AzaStr rows_str(const Rows *r, uint32_t row, uint32_t column);     // text or bytes; none for null
Rows rows_list(const Rows *r, uint32_t row, uint32_t column);      // a list within a row
static inline bool rows_bit(const Rows *r, uint32_t row, uint32_t column, int bit) { return rows_int(r, row, column) >> bit & 1; }

typedef enum { ROWS_RESET, ROWS_REMOVE, ROWS_MOVE, ROWS_INSERT, ROWS_UPDATE } RowsKind;
typedef struct { RowsKind kind; uint32_t at, to, row, count; } RowsEdit;   // RESET, INSERT: rows row … row + count; MOVE: taken out at `at`, put in at `to`
typedef struct { uint32_t view, edits; const uint8_t *steps; Rows rows; } RowsChange;
typedef struct { uint64_t version; uint32_t changes; const uint8_t *at, *end; } RowsUpdate;   // version 1: what was shown before goes
RowsUpdate rows_update(const ChatBytes *b);
bool rows_next(RowsUpdate *u, RowsChange *out);               // one after the other
RowsEdit rows_edit(const RowsChange *c, uint32_t i);

// Applies one change to an array of counted things: `make` makes one from a row, `drop` lets go of one.
typedef struct { const void **items; size_t count, room; } RowsShown;
void rows_apply(RowsShown *s, const RowsChange *c, const void *(*make)(const Rows *r, uint32_t row, void *of), void (*drop)(const void *item), void *of);
void rows_clear(RowsShown *s, void (*drop)(const void *item));
