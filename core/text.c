#include "text.h"

#include <math.h>
#include <stdlib.h>

AzaStr text_join(AzaArena *arena, const AzaStr *parts, size_t count) {
  size_t length = 0;
  for (size_t i = 0; i < count; i++) length += parts[i].length;
  char *at = aza_put(arena, length + 1);
  AzaStr all = {at, length};
  for (size_t i = 0; i < count; i++) if (parts[i].length) memcpy(at, parts[i].at, parts[i].length), at += parts[i].length;
  return all;
}

bool text_any(AzaStr s, const char *const *of) {
  for (; *of; of++) if (text_is(s, *of)) return true;
  return false;
}

AzaStr text_number(AzaArena *arena, uint64_t n) { return aza_put_format(arena, "%llu", (unsigned long long)n); }

bool text_line(AzaStr *rest, AzaStr *line) {
  if (!rest->length) return false;
  const char *end = memchr(rest->at, '\n', rest->length);
  *line = (AzaStr){rest->at, end ? (size_t)(end - rest->at) : rest->length};
  *rest = aza_from(*rest, line->length + (end != NULL));
  if (end && line->length && line->at[line->length - 1] == '\r') line->length--;
  return true;
}

bool texts_have(const Texts *t, AzaStr s) {
  for (size_t i = 0; i < t->count; i++) if (aza_same(t->items[i], s)) return true;
  return false;
}

AzaStr texts_joined(AzaArena *arena, const Texts *t) {
  if (!t->count) return AZA_NONE;
  AzaBuf b = {0};
  for (size_t i = 0; i < t->count; i++) {
    if (i) aza_add_byte(&b, '\n');
    aza_add(&b, t->items[i]);
  }
  AzaStr s = aza_put_str(arena, aza_all(&b));
  aza_free(&b);
  return s;
}

static int by_bytes(const void *a, const void *b) { return aza_compare(*(const AzaStr *)a, *(const AzaStr *)b); }
void texts_sort(Texts *t) { if (t->count) qsort(t->items, t->count, sizeof *t->items, by_bytes); }

// ---- JSON

bool json_uint(const AzaJson *v, uint64_t *out) { return aza_json_is(v, AZA_NUMBER) && aza_uint(v->text, out); }

Count json_count(const AzaJson *v) {
  Count c = {aza_json_is(v, AZA_NUMBER), 0};
  if (c.is && !json_uint(v, &c.n)) {
    double d = aza_json_number(v, 0);
    c.n = d >= 18446744073709551616.0 ? UINT64_MAX : d > 0 ? (uint64_t)d : 0;
  }
  return c;
}

AzaStr json_text(AzaArena *arena, const AzaJson *v) {
  AzaBuf b = {0};
  aza_json_put_sorted(&(AzaJsonOut){.buf = &b}, v);
  AzaStr s = aza_put_str(arena, aza_all(&b));
  aza_free(&b);
  return s;
}

static AzaJson *object_of(AzaArena *arena, AzaJson *first, uint32_t count) {
  AzaJson *o = AZA_PUT(arena, AzaJson);
  *o = (AzaJson){.kind = AZA_OBJECT, .count = count, .first = first};
  return o;
}

const AzaJson *json_with(AzaArena *arena, const AzaJson *object, const char *key, const AzaJson *value) {
  AzaJson *one = AZA_PUT(arena, AzaJson);
  if (value) *one = *value;
  one->key = aza_put_str(arena, aza_str(key));
  one->next = aza_json_is(object, AZA_OBJECT) ? object->first : NULL;  // the last with a key counts
  AzaJson *rest = NULL, **end = &rest;
  uint32_t count = 1;
  AZA_EACH(item, object) {
    if (aza_same(item->key, one->key)) continue;
    AzaJson *copy = AZA_PUT(arena, AzaJson);
    *copy = *item, copy->next = NULL;
    *end = copy, end = (AzaJson **)&copy->next, count++;
  }
  one->next = rest;
  return object_of(arena, one, count);
}

const AzaJson *json_only(AzaArena *arena, const AzaJson *object, const char *const *keys) {
  AzaJson *first = NULL, **end = &first;
  uint32_t count = 0;
  for (; *keys; keys++) {
    const AzaJson *v = aza_json_is(object, AZA_OBJECT) ? aza_json_get(object, *keys) : NULL;
    if (!v) continue;
    AzaJson *copy = AZA_PUT(arena, AzaJson);
    *copy = *v, copy->next = NULL;
    *end = copy, end = (AzaJson **)&copy->next, count++;
  }
  return object_of(arena, first, count);
}

const AzaJson *json_str(AzaArena *arena, AzaStr s) {
  AzaJson *v = AZA_PUT(arena, AzaJson);
  *v = (AzaJson){.kind = AZA_STRING, .text = aza_put_str(arena, s)};
  return v;
}
