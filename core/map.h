// Texts to anything, in the order they were put in. A key is copied; a value is whoever's it was.
#pragma once

#include "../.deps/protocol/c/base/base.h"

typedef struct { AzaStr key; uint64_t hash; void *value; } MapEntry;  // `key.at` NULL: taken out
typedef struct {
  MapEntry *entries;
  size_t used, room, count;  // `used` counts those taken out too
  uint32_t *slots;           // places in `entries` + 1
  size_t mask;
} Map;

MapEntry *map_find(const Map *map, AzaStr key);  // NULL: isn't there
void *map_get(const Map *map, AzaStr key);       // its value; NULL
static inline bool map_has(const Map *map, AzaStr key) { return map_find(map, key) != NULL; }
MapEntry *map_put(Map *map, AzaStr key, void *value);  // over what was there; good until the next one is put
void *map_take(Map *map, AzaStr key);            // out of it: the value it had
void map_free(Map *map, void (*drop)(void *value));  // `drop` may be NULL; empty again after
#define MAP_EACH(e, map) for (MapEntry *e = (map)->entries, *e##_end = e + (map)->used; e < e##_end; e++) if (e->key.at)
