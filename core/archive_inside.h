// Between the archive's own files.
#pragma once

#include <pthread.h>

#include "archive.h"

// Its tables. A room is a number (u32), a place in it an i64, a hash the first 64 bits of an id's SHA-256.
enum {
  T_META,       // name → small values
  T_ROOMS,      // id → its number, and its record if it has one
  T_ROOM_IDS,   // number → id
  T_EVENTS,     // room, place → a Stored and its bytes, unless they're in the page's pack
  T_IDS,        // room, hash, place: where an event is
  T_WAITING,    // session, room, place: events that can't be read before that is here
  T_LINKS,      // room, hash of what it's about, a Link, place
  T_PACKS,      // room, page → its events in one piece
  T_PAGES,      // room, page → a Page, and the look its height was measured in
  T_EDGES,      // room, page → its first and last row, pressed
  T_ROWS,       // room, page → its rows, pressed
  T_SAID,       // room, page → what a search looks in: what was said there, in threads too (archive_find.c)
  T_SAID_BY,    // room, page → what else it has to know of what it finds
  T_SIGNS,      // room, page → which words it can't have (archive_find.c)
  T_STALE,      // page, room: those to be made again
  T_FILES,      // key → bytes
  T_SMALL,      // hash of a picture's source → the picture, small
  T_SMALL_FOR,  // room, page → the shape it had when all of its pictures were made small
};
// Of the pictures' own file.
enum { M_PICTURES, M_BYTES, M_SEEN };  // key → a Picture and its type; key → bytes; when it was seen last → key

typedef enum { LINK_QUOTES, LINK_FOLDS, LINK_CHANGES } Link;  // changes: an edit or a redaction

enum { STORED_PACKED = 1, STORED_WAITS = 2 };  // of a Stored's first byte. Then the id's hash, for one that waits its session after its length, and its bytes

enum { SHAPE = 18 };
enum { PAGE_FRESH = 1, PAGE_SIGNED = 2 };  // fresh: its rows are as its events are; signed: T_SIGNS has all that is in it
typedef struct {
  uint32_t flags, rows;
  int64_t first, lo, hi;  // when it begins, and the earliest and the latest in it; as long as it's fresh or signed
  double height;          // below 0: not measured
  uint16_t shape[SHAPE];
  uint8_t shaped, _[3];
} Page;

void key_page(AzaKey *k, int64_t room, int64_t at);  // or a place
bool page_get(AzaTxn *t, int64_t room, int64_t at, Page *out);
void page_put(AzaTxn *t, int64_t room, int64_t at, const Page *p, AzaStr look);

int64_t id_hash(AzaStr id);
int64_t room_number(AzaTxn *t, AzaStr room);  // 0: none
AzaStr room_id(AzaTxn *t, AzaArena *arena, int64_t room);
bool place_of(AzaTxn *t, int64_t room, int64_t hash, int64_t *seq);

// Reads events, wherever their bytes are, in one look at the store.
typedef struct { int64_t room, at; AzaBuf all; bool is; } Opened;
typedef struct { AzaTxn *t; Opened open[8]; size_t next; AzaBuf plain; } Reads;
void reads_done(Reads *r);
typedef struct { uint8_t flags; int64_t hash; AzaStr session, bytes; } Stored;
bool stored_from(AzaStr v, Stored *out);
bool record_at(Reads *r, int64_t room, int64_t seq, Record *out);   // good until the next
const Event *event_at(Reads *r, int64_t room, int64_t seq);         // held for you; NULL: it isn't there, or doesn't read
void events_between(Reads *r, int64_t room, int64_t lo, int64_t hi, Events *out);  // oldest first
typedef AZA_LIST(int64_t) Places;
void linked(AzaTxn *t, int64_t room, int64_t hash, Link least, Places *out);  // what's folded onto it, or only what changes it, in order

// A pack: how many, then of each its place in the page and where it ends, then their bytes.
void pack_write(AzaBuf *out, const int64_t *seqs, const AzaStr *bytes, size_t count);
bool unpress(AzaBuf *out, AzaStr bytes, size_t most);

void meta_put(AzaTxn *t, AzaStr key, AzaStr value);
void count_events(AzaTxn *t, int64_t more);

void pages_link(AzaTxn *t, int64_t room, int64_t seq, const Event *e, const Abouts *about);
void pages_stored(AzaTxn *t, int64_t room, const int64_t *seqs, const int64_t *ids, const Event *const *events, const Abouts *about, size_t count);
void pages_changed(AzaTxn *t, int64_t room, const Event *e);
void page_stale(AzaTxn *t, int64_t room, int64_t at, bool says);  // says: what can be found in it is another too
bool pages_form(Archive *a, AzaError *error);
void people_free(Archive *a);
// A page, made from its events: finished buffers.
// What was said on a page as it's looked in: not pressed, since reading it is all a search does. `said_done` makes the two that are stored.
typedef struct { AzaBuf ts, places, by, ends, text, names, others, more; uint32_t count; Map senders; } Said;
void said_add(Said *s, AzaArena *arena, AzaStr rows, const int64_t *seqs);
void said_done(Said *s, AzaBuf *said, AzaBuf *names);

typedef struct { AzaBuf rows, said, names; Count first; int64_t lo, hi; } PageMade;
void page_make(Reads *r, int64_t room, int64_t at, PageMade *out);
void page_made_free(PageMade *m);
void page_rows(Reads *r, int64_t room, int64_t at, AzaBuf *out);   // stored, or made

// ---- words

void words_add(AzaBuf *needles, AzaStr typed);  // each as it's compared, ended by a 0
bool words_in(AzaStr needles, AzaStr text, AzaBuf *room);
typedef struct { uint8_t bits[1024]; size_t length; } Sign;
void sign_add(Sign *s, AzaStr text, AzaBuf *room);
AzaStr sign_done(Sign *s);                       // in it
void sign_said(Sign *s, AzaStr said, AzaBuf *room);
AzaStr words_of(AzaStr kind, const AzaJson *content);  // what an event says, to search in; none
void looked_free(Archive *a);
void looked_forget(Archive *a, int64_t room, int64_t at);

bool import_before(Archive *a, const char *folder, const uint8_t key[static 32], AzaError *error);  // the store of the app before this one (archive_import.c)
void import_media(Archive *a, const char *folder, const uint8_t key[static 32]);
void batch_room_as(Batch *b, AzaStr room, AzaStr record);
void batch_drop(Batch *b);
void archive_pack(AzaTxn *t, int64_t room, int64_t at);

struct Archive {
  AzaKeep *db, *media;
  pthread_mutex_t lock;  // of what's below
  Map people, expected, looked;  // looked: what a search found out about pages that have to be made again, by room and page
};
typedef struct { int64_t lo, hi; } Expected;
