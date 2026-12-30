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

// ---- a page of its own over the conversation, that comes out of what was touched and goes back into it (detail.c)
void detail_open(AzPage first, bool head, const char *room, void (*picture)(void *of, Rect r, float alpha));   // `head`: out of that chat's; else out of what was touched last. `picture`: draws the one that travels
bool detail_turns(const char *room);                          // it was on its way back into that chat's head, and turns round
void detail_push(AzPage p);                                   // another page on it, from the side
void detail_back(void);                                       // one page back; from the first, all of it goes
void detail_close(void);
void detail_shut(void);                                       // at once
bool detail_beside(void);                                     // it stands beside the conversation, as it does in a window
float detail_takes(float room);                               // so much of the window's width it has just now, where the conversation can spare that much; else it lies over it
void detail_quiet(void);                                      // it is there at once, as if it had been
bool detail_is_open(void);                                    // and not on its way out
const void *detail_top(void);                                 // `of` of the page that is seen, or NULL
// The parts of its pages. A page draws what is on it, then the bar; the ways out are drawn over all of them.
typedef struct { const char *name, *under, *label; void (*picture)(void *of, Rect r, float alpha); void *of; int what; bool first; } DetailFace;   // what: it can be touched. first: this is the first page
float detail_face(const DetailFace *f, const AzScroll *s, float w, Rect safe);   // gives back where it ends
float detail_words(float mid, float y, float w, const char *text, float size, float weight, Color c, bool draw);
void detail_bar(const char *title, const AzScroll *s, float shown, float side, float w, Rect safe);   // side: how wide what stands on its left is, if that is more than a button
float detail_gone(const AzScroll *s, float under);            // 0 to 1: what ends there, unscrolled and from the bar's middle, has gone under the bar
void detail_name_gone(float shown);                           // of the first page: so much of its small title is there
Color detail_ground(void);
enum { DETAIL_BAR = 60 };                                     // below the clock: what the bar takes

// Rows on one ground, `title` over them; gives back where they end. a row with 0 as `what` can't be touched.
float info_rows(float x, float y, float w, const char *title, KitRow *rows, int n);
void info_away(const char *room);                             // that chat is left: its sheets go, and it does

enum { IN_MEMBER = IN_INFO + 512 };
void member_act(int what, int n);
