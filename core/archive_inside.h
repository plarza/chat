// Between the archive's own files.
#pragma once

#include <pthread.h>

#include "archive.h"

typedef struct Codec Codec;  // the account's dictionary, to compress and decompress events with
Codec *codec_new(AzaStr dictionary);
void codec_drop(Codec *c);
Codec *codec_hold(Archive *a);  // the one in use, or NULL
void codec_use(Archive *a, Codec *c);  // taken over

int64_t id_hash(AzaStr id);             // as the store finds one: the first 64 bits of its SHA-256
int64_t order_key(uint64_t ts);         // an event's row number, or the nearest one nobody has
int64_t room_number(AzaDb *db, AzaStr room);  // 0: none
bool event_put(const Codec *c, AzaBuf *out, AzaStr plain);  // its bytes as a row has them

// Reads events from their rows, wherever their bytes are, in one look at the store: it doesn't notice what's written meanwhile.
typedef struct { int64_t room, at; AzaBuf all; bool is; } Opened;
typedef struct { AzaDb *db; Codec *codec; Opened open[8]; size_t next; AzaBuf plain; } Reads;
Reads reads_from(Archive *a, AzaDb *db);
void reads_done(Reads *r);
bool read_record(Reads *r, AzaQuery *q, int column, Record *out);  // of a row's room, seq and bytes, from `column` on; good until the next
const Event *read_event(Reads *r, AzaQuery *q, int column);        // held for you; NULL: it doesn't read

void add_events(Reads *r, AzaQuery *q, int column, Events *out);   // every row that's left
void events_free(Events *e);                                       // lets go of each
void linked(Reads *r, int64_t room, AzaStr id, Events *out);       // the edits and redactions of a message

bool squeeze(AzaBuf *out, AzaStr plain);
bool unsqueeze(AzaBuf *out, AzaStr bytes, size_t most);

extern const AzaIndex WORDS;
void archive_steps(AzaBuf out[static 4]);  // the tables, step by step, and the pictures'
// What an event says, to search in; false: nothing. `emotes` is JSON.
bool words_of(AzaArena *arena, AzaStr kind, const AzaJson *content, AzaStr *body, AzaStr *emotes);

void pages_link(AzaDb *db, int64_t room, int64_t seq, const Abouts *about);
void pages_stored(AzaDb *db, int64_t room, const int64_t *seqs, const int64_t *ids, const Abouts *about, size_t count);
void pages_changed(AzaDb *db, int64_t room, const Event *e);
void pages_cleared(AzaDb *db, AzaStr room);
bool pages_form(Archive *a, AzaError *error);
void people_free(Archive *a);
// A page's rows as they are stored, made if they aren't: a finished buffer.
void page_rows(Archive *a, AzaDb *db, Reads *r, int64_t room, int64_t at, AzaBuf *out);

struct Archive {
  AzaStore *db, *media;
  pthread_mutex_t lock;  // of what's below
  Codec *codec;
  Map people, expected;
};
typedef struct { int64_t lo, hi; } Expected;
