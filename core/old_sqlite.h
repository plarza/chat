// Reads SQLite's files, and SQLCipher's: what the app kept before it had a store of its own. Every row of a table in the order it's stored, and
// nothing else. Goes when nobody has such a file any more.
#pragma once

#include "../.deps/protocol/c/base/base.h"

typedef struct { enum { OLD_NULL, OLD_INT, OLD_REAL, OLD_BYTES } kind; int64_t n; double real; AzaStr s; } OldValue;
typedef struct OldFile OldFile;
OldFile *old_open(const char *path, const uint8_t *key, AzaError *error);  // `key`: 32 bytes, or NULL: it isn't encrypted. With what is still in its log
void old_close(OldFile *f);
// `row` false: enough. A table without row numbers has its primary key's columns first. False: the table isn't there, or it's damaged.
bool old_each(OldFile *f, const char *table, bool (*row)(void *of, int64_t id, const OldValue *v, int count), void *of);
int old_column(OldFile *f, const char *table, const char *name);  // which of `v` it is; below 0: there's none
