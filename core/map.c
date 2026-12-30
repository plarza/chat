#include "map.h"

#include <stdlib.h>

static size_t slot_of(const Map *m, AzaStr key, uint64_t hash) {  // where it is, or where it would go
  for (size_t i = hash & m->mask;; i = (i + 1) & m->mask) {
    if (!m->slots[i]) return i;
    const MapEntry *e = &m->entries[m->slots[i] - 1];
    if (e->key.at && e->hash == hash && aza_same(e->key, key)) return i;
  }
}

static void again(Map *m, size_t room) {  // without those taken out
  size_t kept = 0, slots = 16;
  for (size_t i = 0; i < m->used; i++) if (m->entries[i].key.at) m->entries[kept++] = m->entries[i];
  m->used = kept;
  if (room != m->room) m->entries = aza_grow(m->entries, aza_times(room, sizeof *m->entries)), m->room = room;
  while (slots < room * 2) slots *= 2;
  free(m->slots);
  m->slots = AZA_ARRAY(uint32_t, slots);
  m->mask = slots - 1;
  for (size_t i = 0; i < kept; i++) {
    size_t at = m->entries[i].hash & m->mask;
    while (m->slots[at]) at = (at + 1) & m->mask;
    m->slots[at] = (uint32_t)i + 1;
  }
}

MapEntry *map_find(const Map *m, AzaStr key) {
  if (!m->count) return NULL;
  uint32_t at = m->slots[slot_of(m, key, aza_hash(key))];
  return at ? &m->entries[at - 1] : NULL;
}

void *map_get(const Map *m, AzaStr key) {
  const MapEntry *e = map_find(m, key);
  return e ? e->value : NULL;
}

MapEntry *map_put(Map *m, AzaStr key, void *value) {
  if (m->used == m->room) again(m, m->count >= m->room / 2 ? (m->room ? m->room * 2 : 8) : m->room);
  uint64_t hash = aza_hash(key);
  size_t at = slot_of(m, key, hash);
  if (m->slots[at]) {
    MapEntry *e = &m->entries[m->slots[at] - 1];
    e->value = value;
    return e;
  }
  m->entries[m->used++] = (MapEntry){{aza_text(key.at ? key : AZA_STR("")), key.length}, hash, value};
  m->slots[at] = (uint32_t)m->used;
  m->count++;
  return &m->entries[m->used - 1];
}

void *map_take(Map *m, AzaStr key) {
  MapEntry *e = map_find(m, key);
  if (!e) return NULL;
  free((char *)e->key.at);
  e->key = AZA_NONE;  // its slot stays, so that what came after it is still found
  m->count--;
  return e->value;
}

void map_free(Map *m, void (*drop)(void *value)) {
  MAP_EACH(e, m) {
    free((char *)e->key.at);
    if (drop && e->value) drop(e->value);
  }
  free(m->entries), free(m->slots);
  *m = (Map){0};
}
