// A room as it's kept: who and what is in it. Its events live apart.
#pragma once

#include "event.h"
#include "map.h"

typedef enum { JOINED, INVITED, LEFT, KNOCKED, BANNED } Membership;
extern const char *const MEMBERSHIPS[];  // as the screens call them; NULL ends them
Membership membership_from(AzaStr s);    // as Matrix does

typedef struct { AzaStr user, name, picture; } Hero;  // who names a room that has no name
typedef struct { AzaStr event, thread; uint64_t ts; } Receipt;

// What a member is called there, as it's shown: the only place that decides. Where two who are in it go by one name, given or not, each has
// their id behind it.
typedef struct { AzaStr name, picture, membership; bool twice; } Named;
typedef struct { Map by_user; AzaArena arena; } Names;

// Its history is runs of events, oldest first, and gaps between them. Each run has numbers of its own to give, from the middle of its range down
// for older events and up for new ones, so that an event keeps the one it got. `back` is where the server goes on before it: a gap, until a page
// from there meets the run before.
typedef struct { int64_t id, lo, hi; AzaStr back; } Chunk;  // lo up to hi are taken; the same: none

typedef struct {
  AzaStr id;
  Membership membership;
  AzaStr server_name, server_picture;
  AZA_LIST(Hero) heroes;
  bool dm, members_known;
  uint64_t joined, invited, bump, notifications, highlights, activity;
  Map state;             // type → Map *: state key → the event's JSON, a C string
  Texts stripped;        // an invite's state
  Map account;           // type → JSON, a C string: tags, fully read, marked unread
  Map receipts;          // user → Receipt *
  AZA_LIST(Chunk) chunks;
  char *summary;         // its row in the list as last shown, as JSON: so a start shows the list before anything is read
  uint64_t state_version, members_version;
  // Worked out when asked for.
  Names names;
  uint64_t names_version, space_version;  // + 1; 0: not yet
  bool space;
} Room;

void room_free(Room *r);  // what's in it
bool room_set_state(Room *r, AzaStr kind, AzaStr key, AzaStr json);  // false: it was that already
// Each reads into the arena; NULL, or none, for what isn't there.
const AzaJson *room_state_event(const Room *r, AzaArena *arena, const char *kind, AzaStr key);
const AzaJson *room_state(const Room *r, AzaArena *arena, const char *kind, AzaStr key);     // its content
const AzaJson *room_stripped(const Room *r, AzaArena *arena, const char *kind, AzaStr key);  // from an invite
const AzaJson *room_any(const Room *r, AzaArena *arena, const char *kind, AzaStr key);       // either
AzaStr room_text(const Room *r, AzaArena *arena, const char *kind, const char *field);       // of either, with an empty key

const Names *room_names(Room *r);
Named room_who(Room *r, AzaArena *arena, AzaStr user);  // `picture` none, and what their id says for somebody it doesn't know
bool room_encrypted(const Room *r);
bool room_space(Room *r);

typedef struct { Hero *items; size_t count, room; } Heroes;
void room_heroes(Room *r, AzaArena *arena, AzaStr me, Heroes *out);  // the other members who name it; `items` from malloc
AzaStr room_name(Room *r, AzaArena *arena, AzaStr me);               // its own, its address, or who's in it
bool room_inviter(const Room *r, AzaArena *arena, AzaStr me, AzaStr *who, AzaStr *name);
void room_callers(const Room *r, AzaArena *arena, Texts *out);       // who's in a call there now; `items` from malloc
