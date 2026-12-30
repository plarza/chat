// What the sheets about a chat (info.c) and about somebody in it (member.c) share: who is in it, and what you may do there.
#pragma once
#include "app.h"

typedef struct { const char *id, *name, *face, *folded; int power; bool away; } Somebody;   // away: taken out of it here, unless the server says no
typedef enum { JOIN_UNKNOWN, JOIN_INVITE, JOIN_KNOCK, JOIN_OPEN } Joins;
typedef enum { READ_UNKNOWN, READ_JOINED, READ_INVITED, READ_SHARED, READ_WORLD } Reads;
enum { NEEDS_NAME, NEEDS_TOPIC, NEEDS_FACE, NEEDS_JOIN, NEEDS_READ, NEEDS_LOCK, NEEDS_ROLES, NEEDS };
typedef struct Crowd {
  struct Crowd *next;
  char room[256];
  int refs;
  bool here;                                                  // its members came; what is asked for first is what this phone knows
  AzaArena arena;
  Somebody *all;                                              // by their power, then their names
  int count, in;                                              // in: without those that are away
  uint64_t turn;                                              // another number: other people, or other names
  bool invite, kick, ban, can[NEEDS];
  int mine, need[NEEDS];                                      // your power
  Joins join;
  Reads read;
  bool locks;                                                 // encryption was turned on, and the chat doesn't say so yet
} Crowd;
Crowd *crowd_hold(const char *room);                          // shared: one of each chat
void crowd_drop(Crowd *c);
void crowd_again(Crowd *c);                                   // asks anew
Somebody *crowd_find(const Crowd *c, const char *user);
void crowd_count(Crowd *c);
const char *role_of(int power);                               // "Admin", "Moderator" or NULL
char *json_one(const char *text);                             // a text alone, as JSON; to be freed
char *state_path(const char *room, const char *type);         // to be freed

// Rows on one ground, `title` over them; gives back where they end. a row with 0 as `what` can't be touched.
float info_rows(float x, float y, float w, const char *title, KitRow *rows, int n);
void info_away(const char *room);                             // that chat is left: its sheets go, and it does

enum { IN_MEMBER = IN_INFO + 512 };
void member_act(int what, int n);
