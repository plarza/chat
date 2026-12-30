// What an event says, and the row the screens show of it.
#pragma once

#include "lists.h"
#include "room.h"

typedef enum {  // as the screens count them
  SAYS_TEXT, SAYS_NOTICE, SAYS_EMOTE, SAYS_IMAGE, SAYS_VIDEO, SAYS_AUDIO, SAYS_VOICE, SAYS_FILE, SAYS_STICKER, SAYS_LOCATION, SAYS_POLL,
  SAYS_DELETED, SAYS_UNREAD, SAYS_EVENT, SAYS_CALL, SAYS_UNKNOWN,
} Says;

typedef struct { AzaStr id, text; uint64_t votes; bool mine; } Answer;

typedef struct {
  Says kind;
  AzaStr text;     // what was written, a caption, a question, why it was deleted or can't be read, what happened, a type nobody knows
  AzaStr html;     // the same as HTML; a place; who something happened to
  // A file. Its source is JSON: {"url": "mxc://…"}, or an encrypted file with its keys.
  AzaStr name, source, thumbnail, type, blurhash, waveform;
  Count size, width, height, length_ms;
  bool animated;
  AzaStr mentions;  // a line each
  struct { Answer *items; size_t count; } answers;
  uint64_t most;    // answers one may give
  bool ended;       // the poll
  bool active;      // the call
  bool update;      // to the chat itself (who's in it, its name, its settings), not something said
} Content;

// What's folded onto one event. Texts are the events'.
typedef struct { AzaStr key; Texts who; } Reaction;
typedef struct {
  const AzaJson *edit;  // the latest valid edit's new content
  AZA_LIST(Reaction) reactions;
  Map votes;            // user → what they chose, a list of ids (AzaJson)
  bool ended;
  Events thread;        // replies in it, the newest last
} Folds;
// Edits, reactions, votes and thread replies, by what they're on: adds to `out`, id → Folds *.
void folds_add(Map *out, const Events *events, const Events *more);
void folds_free(void *folds);

// Another message in small: what a reply quotes, a thread's latest.
typedef enum { QUOTE_READY, QUOTE_PENDING, QUOTE_MISSING } QuoteState;
typedef struct { AzaStr id, sender, name, text, thumbnail; uint32_t width, height; QuoteState state; } Quote;

// Whoever knows the chat's people and its other messages.
typedef struct Teller {
  AzaStr me;
  const Map *ignored;  // users; may be NULL
  Named (*who)(const struct Teller *t, AzaArena *arena, AzaStr user);
  void (*quote)(const struct Teller *t, AzaArena *arena, AzaStr id, Quote *out);  // `id` is there already, and it's pending
  bool (*call)(const struct Teller *t, AzaArena *arena);  // goes on now
  void *of;
} Teller;

void says(const Teller *t, AzaArena *arena, const Event *e, const Folds *folds, Content *out);
AzaStr says_line(AzaArena *arena, const Content *c);  // in one line, for the chat list and quotes
AzaStr says_picture(const Content *c);                // shown beside that line
bool says_only_emoji(AzaStr s);
void quote_of(const Teller *t, AzaArena *arena, const Event *e, const Folds *folds, Quote *out);

enum { ROW_COLUMNS = 34, QUOTE_COLUMNS = 8 };
typedef struct { AzaStr user; uint64_t ts; } Reader;
// A message on its way; SEND_AGAIN: it failed, and may work another time.
typedef struct { enum { SEND_NOT, SEND_GOING, SEND_FAILED, SEND_AGAIN, SEND_SENT } state; AzaStr error; bool counted; uint64_t done, all; } Sending;

typedef struct {
  AzaStr row;  // its id: stays the same from the local echo to the server's copy
  AzaStr event, txn, sender;
  Named who;
  uint64_t ts;
  Content says;
  bool own, edited, editable, can_reply, jumbo, red;
  const Folds *folds;
  const Reader *readers;  // whose receipt is here, the latest first
  size_t reader_count;
  Sending sending;
  Quote reply, latest;  // no `id`: isn't one, or has no thread
  AzaStr thread;        // it's in
  uint64_t replies;     // in the thread it began
  AzaStr shield;
} Message;

void message_event(const Teller *t, AzaArena *arena, const Event *e, const Folds *folds, Message *out);  // all but its readers
const Row *message_row(const Teller *t, AzaArena *arena, const Message *m);
const Row *mark_row(AzaStr id, int kind, uint64_t ts);  // 1: a day begins; 2: what's after it is new; 3: the chat's first message is next
