// What people may do in a room, and which messages someone wants to hear about: Matrix's power levels and push rules.
#pragma once

#include "room.h"

// Read once from a room, for as long as the arena is.
typedef struct { const AzaJson *levels; Texts creators; bool founded; } Power;  // `levels` NULL: none are set
Power power_of(const Room *r, AzaArena *arena);
void power_free(Power *p);
int64_t power_user(const Power *p, AzaStr user);  // INT64_MAX: whoever made it, where nobody can be above them
bool power_can(const Power *p, AzaStr user, const char *action);  // "invite", "kick", "ban", "redact"
bool power_can_send(const Power *p, AzaStr user, const char *kind, bool state);
bool power_can_call_all(const Power *p, AzaStr user);  // "@room"

// An account's rules, from its `m.push_rules`; the server's own while it has none. Good as long as the arena.
typedef struct { const AzaJson *global; } Rules;
Rules rules_of(AzaArena *arena, const AzaJson *push_rules, AzaStr me);

// Whom it's asked for, and where.
typedef struct { AzaStr me, name, room; uint64_t members; const Power *power; } Asked;
typedef struct { bool tells, loud; } Verdict;  // `loud`: it's meant for them
Verdict rules_ask(const Rules *r, const Asked *a, const Event *e);

// "all", "mentions" or "mute": what they chose for this room, or NULL.
const char *rules_room(const Rules *r, AzaStr room);
