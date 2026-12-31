// An event: what the server sent, and what was made of it.
#pragma once

#include "text.h"

// As it's stored.
typedef struct {
  int64_t seq;
  AzaStr raw;          // as received; for an encrypted one, the encrypted form
  AzaStr clear;        // decrypted: its `type` and `content`
  AzaStr shield;       // decrypted, but with a warning about its sender
  bool red;            // a grave one
  AzaStr cause;        // not decrypted (yet): why, and the session it needs
  AzaStr session;
  AzaStr txn;          // our transaction, for one this device sent
  AzaStr redacted_by;  // redacted after it arrived: by this event
} Record;

// Read once, with what it is after decryption and redaction. Counted (snap.h), never changed.
typedef struct {
  Record rec;
  AzaStr id, sender;
  uint64_t ts;
  AzaStr kind;       // the cleartext type of one we decrypted
  AzaStr state_key;  // none unless it's a state event
  const AzaJson *content, *more;  // `more`: its `unsigned`
  const AzaJson *before;          // of a state event: the content it replaced
  bool encrypted, redacted;
} Event;

typedef struct { const Event **items; size_t count, room; } Events;
void events_free(Events *e);  // lets go of each

const Event *event_new(const Record *rec);  // NULL: isn't one
static inline bool event_unread(const Event *e) { return e->encrypted && !e->rec.clear.at; }  // can't be read (yet)

bool event_relates(const Event *e, AzaStr *how, AzaStr *to);
AzaStr event_thread(const Event *e);    // the thread it's a reply in
AzaStr event_replies(const Event *e);   // what it replies to
AzaStr content_replies(const AzaJson *content);
AzaStr event_txn(const Event *e);
bool event_is_edit(const Event *e);
bool event_shown(const Event *e);       // as a row of its own

// What it's about, of the messages before it, whether or not it has been redacted: whose row it changes, and what it only quotes.
typedef struct { AzaStr id; bool changes; } About;
typedef AZA_LIST(About) Abouts;
void event_about(const Event *e, AzaArena *arena, Abouts *out);  // in order, each once; `items` from malloc

AzaStr user_short(AzaStr user);             // "@mira:aza.network" is mira
AzaStr member_name(const AzaJson *content);  // the name given there, if it says something
