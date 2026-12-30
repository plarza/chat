// Small things about texts and JSON that every part of the core asks for.
#pragma once

#include "../.deps/protocol/c/base/json.h"

// Several texts in one, in the arena.
AzaStr text_join(AzaArena *arena, const AzaStr *parts, size_t count);
#define CAT(arena, ...) text_join(arena, (const AzaStr[]){__VA_ARGS__}, sizeof((const AzaStr[]){__VA_ARGS__}) / sizeof(AzaStr))
#define S(literal) AZA_STR(literal)

static inline bool text_is(AzaStr s, const char *what) { return s.at && aza_same(s, aza_str(what)); }  // nothing isn't ""
static inline bool text_same(AzaStr a, AzaStr b) { return !a.at == !b.at && aza_same(a, b); }          // nor here
static inline AzaStr text_or(AzaStr s, AzaStr otherwise) { return s.at ? s : otherwise; }
static inline bool text_blank(AzaStr s) { return !aza_trim(s).length; }
bool text_any(AzaStr s, const char *const *of);  // one of these; NULL ends them
AzaStr text_number(AzaArena *arena, uint64_t n);
bool text_line(AzaStr *rest, AzaStr *line);      // str::lines

typedef AZA_LIST(AzaStr) Texts;
bool texts_have(const Texts *t, AzaStr s);
AzaStr texts_joined(AzaArena *arena, const Texts *t);  // a line each; nothing for none at all
void texts_sort(Texts *t);  // by bytes

// ---- JSON

static inline AzaStr str_at(const AzaJson *v, const char *key) { return aza_json_str(aza_json_get(v, key)); }
bool json_uint(const AzaJson *v, uint64_t *out);   // a whole number from 0 on, as it's written
typedef struct { bool is; uint64_t n; } Count;
Count json_count(const AzaJson *v);                // any number, cut to one
AzaStr json_text(AzaArena *arena, const AzaJson *v);  // written with its keys in order, as the Rust engine wrote and stored it
// Objects made from others, in the arena. NULL is an empty one.
const AzaJson *json_with(AzaArena *arena, const AzaJson *object, const char *key, const AzaJson *value);
const AzaJson *json_only(AzaArena *arena, const AzaJson *object, const char *const *keys);  // NULL ends them
const AzaJson *json_str(AzaArena *arena, AzaStr s);
