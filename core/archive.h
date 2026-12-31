// The account's own store: one encrypted SQLite file (chat.db) in its folder, the same one the Rust engine left. One connection writes and others
// read, so opening a chat never waits for history being stored. Everything here blocks: never with the engine's lock held (engine.h).
//
// - `rooms`: each room's record, and a number its events go by.
// - `events`: every event of every room by its place there (`seq`); a 64-bit hash of its id, to find it by; while it can't be read, the session it
//   waits for; for a message what it says, who said it and when, for search: an edit's text in place of what it edits, whichever came first. Its
//   row number is when it was sent, in eighths of a second, so that a search answers the newest first and stops early.
// - Their bytes are MessagePack (pack.h), compressed with a dictionary made from the account's own; a page of history that came whole is
//   compressed in one piece (`packs`).
// - `message_links`: the edits and redactions of a message. `words`: the search index.
// - `pages`, `page_rows`, `links`: the chat as it's shown, ready made (archive_pages.c).
// - `meta`: small values. `files`: attachments waiting to be sent.
// Pictures seen before are in a file of their own (media.db): they can be fetched again, and storing them never holds up a message.
#pragma once

#include "../.deps/protocol/c/store/store.h"
#include "lists.h"
#include "room.h"
#include "says.h"

typedef struct Archive Archive;
Archive *archive_open(const char *folder, const uint8_t key[static 32], AzaError *error);  // NULL: it doesn't open
void archive_close(Archive *a);
AzaStore *archive_store(Archive *a);

// ---- writing

// Collected, then committed as one: all of it or nothing. Holds what it's given.
typedef struct Batch Batch;
Batch *batch_new(void);
bool batch_empty(const Batch *b);
void batch_meta(Batch *b, const char *key, AzaBuf *value);  // MessagePack; the buffer is taken over
void batch_drop_meta(Batch *b, const char *key);
void batch_room(Batch *b, const Room *r);
void batch_drop_room(Batch *b, AzaStr room);
void batch_event(Batch *b, AzaStr room, const Event *e);
void batch_drop_event(Batch *b, AzaStr room, int64_t seq);
void batch_clear_events(Batch *b, AzaStr room);
void batch_file(Batch *b, AzaStr key, AzaStr bytes);
void batch_drop_file(Batch *b, AzaStr key);
bool archive_commit(Archive *a, Batch *b, bool durable, AzaError *error);  // lets go of the batch either way

// ---- reading

typedef struct { AzaStr room; const Event *event; } Kept;  // its `room` in the arena
typedef struct { Kept *items; size_t count, room; } Keeps;
void keeps_free(Keeps *k);

bool archive_meta(Archive *a, AzaArena *arena, const char *key, AzaStr *out, AzaError *error);  // none: it isn't there
bool archive_rooms(Archive *a, void (*each)(void *of, Room *room), void *of, AzaError *error);  // which is whoever is told's
bool archive_room(Archive *a, AzaStr room, void (*each)(void *of, Room *room), void *of, AzaError *error);  // one of them, if it's there
bool archive_events_before(Archive *a, AzaStr room, int64_t before, uint32_t count, Events *out, AzaError *error);     // oldest first
bool archive_range(Archive *a, AzaStr room, int64_t lo, int64_t hi, bool forward, uint32_t count, Events *out, AzaError *error);
bool archive_positions(Archive *a, AzaStr room, const Texts *ids, Map *out, AzaError *error);  // id → its seq, int64_t * from malloc
bool archive_edits(Archive *a, AzaStr room, const Texts *targets, Events *out, AzaError *error);
bool archive_by_id(Archive *a, AzaArena *arena, const Texts *ids, Keeps *out, AzaError *error);
bool archive_waiting(Archive *a, AzaArena *arena, const Texts *sessions, Keeps *out, AzaError *error);
typedef struct { AzaStr room, session; } Missing;
typedef AZA_LIST(Missing) Missings;
bool archive_missing(Archive *a, AzaArena *arena, Missings *out, AzaError *error);  // every session some event waits for
bool archive_file(Archive *a, AzaArena *arena, AzaStr key, AzaStr *out, AzaError *error);
bool archive_held(Archive *a, int64_t *events, int64_t *bytes, AzaError *error);

// What nobody waits for, a step at a time; `more`: there is more to do.
bool archive_compact(Archive *a, bool *more, AzaError *error);  // trains the dictionary, then compresses with it what came before
bool archive_mend(Archive *a, bool *more, AzaError *error);     // puts together the pieces a search index was left in

// Pictures.
enum { MEDIA_ITEM = 1 << 24, MEDIA_ALL = 1 << 28 };
bool archive_media(Archive *a, AzaArena *arena, AzaStr key, AzaStr *bytes, AzaStr *type, AzaError *error);
bool archive_keep_media(Archive *a, AzaStr key, AzaStr bytes, AzaStr type, AzaError *error);  // those longest unseen go when there's no room

// ---- search

typedef enum { IS_PHOTO = 1, IS_LINK = 2, IS_FILE = 4, IS_VOICE = 8 } Is;  // or a video
typedef struct {
  AzaStr term, sender;
  const Texts *rooms;  // NULL: all of them
  const Map *ignored;  // may be NULL
  Count before, from, to;
  uint32_t limit;
  int is;  // any of these; 0: all
} Search;
typedef struct { int64_t cursor; AzaStr id, room, sender, body, emotes, still; uint64_t ts; } Hit;
typedef AZA_LIST(Hit) Hits;
// `settled`: what's on its way to the store counts too.
bool archive_search(Archive *a, AzaArena *arena, const Search *s, bool settled, Hits *out, AzaError *error);
bool search_narrow(const Search *s);  // anything but words is asked for
// Custom emoji in a message's HTML, ":box:" to mxc, in order.
typedef struct { AzaStr code, picture; } Emote;
typedef AZA_LIST(Emote) Emotes;
void emotes_in(AzaArena *arena, AzaStr html, Emotes *out);

// ---- pages

enum { PAGE_BITS = 8 };
static inline int64_t page_of(int64_t seq) { return seq >> PAGE_BITS; }
static inline int64_t page_start(int64_t at) { return at * (1 << PAGE_BITS); }

// Everyone in a chat as they are now, and what else isn't in its pages. Counted (snap.h): it's read on any thread, and never changes once met.
typedef struct { int64_t seq; AzaStr user; uint64_t ts; } Seen;
typedef struct People {
  Map names;             // user → Named *
  Map ignored;
  struct { Seen *items; size_t count; } receipts;  // the latest first
  bool whole;            // all of the chat's history is here: what a reply quotes and isn't, is nowhere
  // What was done here that the server hasn't confirmed, and the pages it shows in, which are made anew as long as that's so.
  Events pending;        // reactions and edits
  Map gone;              // events deleted or taken back
  struct { int64_t *items; size_t count; } pages;
  AzaArena arena;        // what the above is made of
} People;
People *people_new(void);
void archive_meet(Archive *a, AzaStr room, const People *people);  // taken over; NULL: nobody's there any more
void archive_expect(Archive *a, AzaStr room, int64_t lo, int64_t hi);  // positions of history that's on its way

// Each answers an update (lists.h) for the screens. A chat's pages before `below`: which, whether made, rows, when, shape, height and the look that
// was measured in; `only`: just these.
bool archive_table(Archive *a, AzaStr room, int64_t below, const int64_t *only, size_t count, AzaBuf *out, AzaError *error);
// Pages with what's beside them, a view for each; the last, view 100, says how many of its rows are from before it and after.
bool archive_pages(Archive *a, AzaStr me, AzaStr room, const int64_t *at, size_t count, AzaBuf *out, AzaError *error);
bool archive_find_page(Archive *a, AzaStr room, AzaStr event, uint64_t ts, Count *out, AzaError *error);  // of an event, or a moment; as it's an int64_t in `n`
void archive_measured(Archive *a, AzaStr room, AzaStr look, const int64_t *at, const double *heights, size_t count);
bool archive_about(Archive *a, AzaStr room, AzaStr id, Events *out, AzaError *error);  // what's folded onto it
// Makes some pages that aren't; `ends`: the newest two as well. Answers which.
typedef struct { AzaStr room; int64_t at; } Made;
typedef AZA_LIST(Made) Mades;
bool archive_index(Archive *a, AzaArena *arena, AzaStr me, AzaStr first, uint32_t count, bool ends, Mades *out, AzaError *error);

// Small pictures, kept for as long as their messages are.
typedef struct { int64_t room, at; AzaStr shape; Texts missing; } Unpictured;
typedef AZA_LIST(Unpictured) Unpictureds;
bool archive_unpictured(Archive *a, AzaArena *arena, AzaStr open, const Unpictureds *but, size_t most, Unpictureds *out, AzaError *error);
typedef struct { AzaStr source, bytes; } Small;
bool archive_pictured(Archive *a, const Unpictured *page, const Small *pictures, size_t count, bool all, AzaError *error);
bool archive_small(Archive *a, AzaArena *arena, AzaStr source, AzaStr *out, AzaError *error);
