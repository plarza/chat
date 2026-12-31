// What every file of requests shares.
#pragma once

#include "engine.h"

// One request. `out` stays none for nothing.
typedef struct {
  Engine *e;
  AzaArena *arena;
  AzaStr name;
  const AzaJson *a;  // its argument
  AzaStr one;        // the same where it's only a text; "" when it isn't
  AzaStr *out;
  Problem *p;
} Op;
typedef struct { const char *name; bool (*run)(Op *o); } OpNamed;
extern const OpNamed OPS_ACCOUNT[], OPS_ROOMS[], OPS_MESSAGES[], OPS_NOTIFICATIONS[], OPS_WIDGET[];  // each ends with a NULL

#define NEED(var, key) AzaStr var = str_at(o->a, key); if (!var.at) return problem(o->p, INVALID, "Missing %s", key)
static inline AzaStr maybe(const Op *o, const char *key) { AzaStr s = str_at(o->a, key); return s.length ? s : AZA_NONE; }
static inline bool on(const Op *o, const char *key) { return aza_json_true(aza_json_get(o->a, key)); }
static inline bool say(Op *o, AzaStr text) { *o->out = json_of(o->arena, "%s", text); return true; }  // a text, or null
static inline bool send_json(Op *o, const char *method, AzaStr path, AzaStr body) { return ask(o->e, o->arena, method, path, body, NULL, o->p); }
bool everything_changed(Engine *e);  // every room's row is made again
bool privately(Engine *e, const char *what);  // you don't share it

// ops_rooms.c
bool room_mode(Op *o, AzaStr room, AzaStr mode);
bool members_rows(Op *o, Cells *rows);
bool hierarchy_rows(Op *o, Cells *rows);
bool users_rows(Op *o, Cells *rows);
bool left_rows(Op *o, Cells *rows);
bool search_rows(Op *o, Changes *u);
