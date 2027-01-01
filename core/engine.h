// One signed-in account: its rooms, what the screens are shown of it, and all that goes on for it.
//
// Everything in `Engine` belongs to whoever has the turn (`turn_take`): one at a time, for as long as it doesn't wait. What waits (the network, the
// store, a moment) gives the turn away first and takes it back after, with everything it knew looked up anew: `AWAY(e) { … }`. So each piece between
// two waits happens as one, which is all the order there is, and none of it needs a lock of its own.
//
// Work runs on a pool's threads (`engine_go`), each begins with the turn and ends with it. Once the account closes, every wait ends at once with
// CANCELLED, and the closing waits for all of them.
#pragma once

#include <pthread.h>

#include "../.deps/std/c/film/flow.h"
#include "archive.h"
#include "net.h"
#include "rules.h"
#include "runs.h"

typedef struct Engine Engine;

void turn_take(Engine *e);
void turn_give(Engine *e);
#define AWAY(e) for (bool away_ = (turn_give(e), true); away_; turn_take(e), away_ = false)

// ---- a room in memory

enum { TAIL = 128 };  // of the newest events that stay while it isn't open: enough for its preview and unread count

typedef struct {
  bool is, own, sending, failed, event, update;
  AzaStr sender, name, text, thumbnail;
  uint64_t ts;
  Emotes emotes;
} Preview;

// Its row in the list. Counted (snap.h), never changed.
typedef struct {
  const Row *row;
  char *json;            // as it's stored with the room
  Preview latest, last;  // `last`: when the latest is an update, the message before it
  uint64_t messages, notifications, mentions;
} Summary;

typedef struct {
  Room rec;
  uint64_t revision;     // one more when a place may no longer be the same event's
  Events events;         // every stored one from `floor` on, once they're `loaded`
  bool loaded;
  int64_t floor;         // INT64_MIN: all of them are here
  Texts typing;          // each from malloc
  bool dirty;            // its record changed since it was stored
  Events unsaved;        // to go with the next commit, the newer version of one last
  uint64_t written;      // one more with each change, to know what a commit had
  int leases;            // whoever needs its events in memory
  bool park_after;       // lets go of them once they're stored
  const Summary *summary;
  bool listed;
  uint64_t rank[2];      // what the list sorts by
  AzaStr successor;      // from malloc: the room that replaces it
} Chat;

// ---- what's shown of one

typedef enum { VIEW_OPENING, VIEW_ROOM, VIEW_THREAD, VIEW_PINNED } ViewKind;
typedef enum { PAGING_NO, PAGING_ON, PAGING_START } Paging;
typedef struct {
  uint64_t opening;      // each has its own number: a load that ends late can't take the place of a later one
  char *key;             // "!room" or "!room|$root" or "!room|pinned"
  AzaStr room, detail;   // within it
  ViewKind kind;
  bool dirty;            // something under it changed since its rows were made
  int watchers;
  Problem failed;
  Paging paging;
  int64_t from;          // where the chat's live end begins: what's before is in pages
  Events pinned;
  RowList rows;
  Map made;              // event → its row as made last (timeline.c)
  uint64_t stamp[2];
} View;

typedef struct { Events events; bool asked; char *next; } Thread;  // a thread's replies as fetched; `next` NULL once asked: that's all

// ---- sends

typedef enum { ECHO_SENDING, ECHO_FAILED, ECHO_AGAIN, ECHO_SENT } EchoState;  // ECHO_AGAIN: it failed, and may work another time
typedef struct Upload {   // counted (snap.h)
  AzaStr local, type, name, small_type;
  AzaStr bytes, small;    // `small` none: no thumbnail
  struct FilmFlow *flow;  // its bytes while they are still being made: then `bytes` has none. Counted too; let go of with the rest
  void (*free)(void *of);
  void *of;
  void (*free_small)(void *of);
  void *of_small;
  AzaCancel *cancel;
} Upload;
typedef struct {
  AzaArena arena;
  AzaStr id, txn, room, thread, kind, event, error, preview;
  const AzaJson *content;
  uint64_t ts, done, all;
  bool counted;           // it's uploading: `done` of `all`
  EchoState state;
  uint32_t attempts;
  Upload *upload;
  bool file;              // its file is stored, or was: these are its details
  AzaStr local, type, name, small_type;
  bool submitting, taken;
} Echo;

// ---- the account

typedef struct Feed Feed;
typedef struct Crypto Crypto;
typedef struct History History;

typedef struct {
  uint64_t generation;   // what was worked out from older ones is stale
  AzaArena arena;
  Rules rules;
  Map ignored;
  Map direct;            // room → user, a C string
} Derived;               // counted

struct Engine {
  pthread_mutex_t turn;
  pthread_cond_t news;   // something changed that somebody may wait for
  AzaPool *pool;
  AzaCancel *life;
  bool stopped;          // it doesn't sync (any more)
  _Atomic bool closed;   // it's closing, and nothing begins
  int doing;             // requests that are still done after nobody waits for them: a closing account gives them a moment
  char *folder;
  uint8_t key[32];       // of its store
  int keys_lock;         // held while this process may change the encryption keys; below 0: another has them

  Archive *store;
  Net *net;
  Crypto *crypto;
  AzaStr me, device, server;  // C strings

  Map chats;             // id → Chat *
  Map account;           // type → JSON, a C string
  Map account_turns;     // types being changed
  const Derived *derived;  // NULL: to be worked out
  struct { char *pos, *to_device; uint64_t count; } sync;
  AzaCancel *polling;    // the request sync waits on, or its pause
  bool poke;             // go on at once
  Texts subscribed;      // rooms the screens have open, each from malloc
  Texts watched;         // rooms a call watches
  bool list_loaded;
  RowList list;
  Texts warm;            // rooms nobody has open whose events are still here, the latest last; from malloc
  struct { const char *sync; bool syncing; char *error; } status;
  AzaStr name, picture;  // mine

  Map views;             // key → View *
  uint64_t openings;
  Map fetched;           // events that aren't in a room's own: id → const Event *, or NULL: it isn't there
  Map looking;           // media being fetched: how many others wait for it
  Map went;              // files sent from here: what each is since, by the name it had
  Map fetching;
  Map threads;           // root → Thread *

  struct { Echo **items; size_t count, room; } sends;  // oldest first
  uint64_t claimed;      // not 0 until a commit has retired echoes that sync claimed
  Map sending;           // rooms that send now
  Map taken_back;        // events deleted here whose deletion hasn't come back: one that arrives meanwhile arrives gone
  Map stored_files;

  Map states;            // topic → JSON, a C string
  struct { char **items; size_t count, room; } happened;  // name, JSON, name, JSON, …
  struct { Feed **items; size_t count, room; } feeds;
  AzaSignal *screens;    // some feed may have something to say
  AzaThread *teller;     // which says it
  void (*orders)(Engine *e, void *of);  // what the screens asked of their feeds meanwhile, done by that thread with the turn
  void *orders_of;
  Map pages;             // room → what its pages were last given (chat_pages.c)
  bool pages_stale;
  bool saving;
  History *history;
  struct { uint64_t used, told_at; bool began, running; const char *told; } presence;

};

// ---- work

typedef void (*Work)(Engine *e, void *of);
void engine_go(Engine *e, Work work, void *of, void (*done)(void *of));  // `done` lets go of `of`, run or not
bool engine_rest(Engine *e, uint32_t ms);  // gives the turn away meanwhile; false: the account closes
void engine_news(Engine *e);
// Waits until it's so, or the time is up, or the account closes; the turn is given away meanwhile. `ready` is asked with the turn.
#define UNTIL(e, ms, ready) for (uint64_t until_ = aza_ticks_ms() + (ms); !(ready) && engine_wait(e, until_);) {}
bool engine_wait(Engine *e, uint64_t until);  // for any news; false: it's over
static inline bool engine_over(const Engine *e, Problem *p) { return e->closed ? (problem(p, CANCELLED, "Cancelled"), true) : false; }

// A request, with the turn given away meanwhile. False with CANCELLED too when the account closed.
bool ask(Engine *e, AzaArena *arena, const char *method, AzaStr path, AzaStr body, const AzaJson **out, Problem *p);
// The same with a body written by the format: {"a":%s,"b":%d} with %s an AzaStr as JSON text, %r JSON as it is, %b a bool, %u a uint64_t.
AzaStr json_of(AzaArena *arena, const char *format, ...);

// ---- rooms

Chat *chat_of(Engine *e, AzaStr room);  // NULL: unknown. Good until the turn is given away
Chat *chat_change(Engine *e, AzaStr room);  // the same, to be changed: it's stored again
Chat *chat_make(Engine *e, AzaStr room, Membership m);
const Event *chat_find(const Chat *c, AzaStr event);
// Has its newest events in memory, and keeps them there until `chat_let_go`.
bool chat_load(Engine *e, AzaStr room, Problem *p);
void chat_let_go(Engine *e, AzaStr room);
void chat_place(Chat *c, const Event **events, size_t count);  // taken over: into its history, and to be stored
bool chat_replace(Chat *c, const Record *rec, bool keep);      // another version of one, in its place
void chat_free(Chat *c);
void chats_changed(Engine *e, const Texts *rooms);             // the list, and whoever watches one, hear of it
void chat_changed(Engine *e, AzaStr room);
bool engine_save(Engine *e, Batch *more, bool durable, Problem *p);  // what changed, with `more` (or NULL) as one

const Derived *derived_of(Engine *e);  // good until the account's data change
const char *account_data(Engine *e, const char *kind);  // JSON, or NULL
void account_set(Engine *e, AzaStr kind, AzaStr json);
// Changes one kind of it here and then on the server, one after the other; put back if it refuses. `edit` makes the new from the old, or NULL.
bool account_edit(Engine *e, const char *kind, const AzaJson *(*edit)(AzaArena *arena, const AzaJson *now, void *of), void *of, Problem *p);
void account_put(Batch *b, Engine *e);
void sync_put(Batch *b, Engine *e);
void engine_status(Engine *e, const char *sync, bool syncing, const char *error);
void engine_session(Engine *e);   // tells the screens who we are and how it goes
void engine_settings(Engine *e);

// The list (list.c).
void list_refresh(Engine *e, const Texts *changed);
RowList spaces_of(Engine *e);
void list_read(Chat *c);          // its row as it was stored
Teller chat_teller(Engine *e, Chat *c);  // who knows its people; its quotes are of what's in memory

// ---- the screens

void feeds_wake(Engine *e, const char *topic, AzaStr of);  // "timeline:", a key
void feeds_set(Engine *e, const char *topic, AzaStr of, AzaStr json);
void feeds_event(Engine *e, const char *name, AzaStr of, AzaStr json);
Feed *feed_open(Engine *e, const char *topic);
void feed_next(Feed *f, void (*done)(void *of, const Problem *p, AzaBuf *update), void *of);  // an update with no bytes: it has ended
void feed_end(Feed *f);
void feeds_begin(Engine *e);
void feeds_end(Engine *e);        // the account is closed: whoever waits hears that it has ended. Without the turn

// ---- an account (account.c). Each waits; none is called with the turn.

Engine *account_open(const char *folder, const uint8_t key[static 32], bool live, void (*orders)(Engine *e, void *of), void *of, Problem *p);
void account_close(Engine *e);    // and it's gone
bool account_logout(Engine *e, const char *folder, Problem *p);  // tells the server, and deletes its folder
void account_wake(Engine *e);     // the network is back, or the app
bool account_take_keys(Engine *e, Problem *p);  // with the turn: whether they're this process's now
bool account_delete(const char *folder, Problem *p);

// ---- requests by name (ops.c), with the turn

bool ops_call(Engine *e, AzaArena *arena, AzaStr method, AzaStr argument, AzaStr *out, Problem *p);  // JSON; none: nothing
bool ops_list(Engine *e, AzaStr method, AzaStr argument, AzaBuf *out, Problem *p);                    // rows
bool ops_file(Engine *e, AzaStr argument, Upload *upload, Problem *p);  // the upload is taken over; its details are filled in here
bool notification_say(Engine *e, AzaArena *arena, AzaStr room, AzaStr id, AzaStr *out, Problem *p);

// Timelines (timeline.c).
bool view_open(Engine *e, const char *key, uint64_t *opening, Problem *p);
void view_close(Engine *e, const char *key, uint64_t opening);
void view_free(View *v);
void thread_free(void *thread);
void view_now(Engine *e, View *v);  // makes its rows anew if something changed
void view_paging(Engine *e, const char *key, Paging p);
bool view_is(Engine *e, const char *key, uint64_t opening);
AzaStr newest_event(Engine *e, AzaStr room, AzaStr thread);
void typing_tell(Engine *e, AzaStr room);
bool fetch_event(Engine *e, AzaStr room, AzaStr id, const Event **out, Problem *p);  // held for you
bool fetch_records(Engine *e, AzaStr room, const AzaJson *list, Events *out);        // of an answer, decrypted
bool thread_back(Engine *e, AzaStr room, AzaStr root, bool *done, Problem *p);  // a page back in a thread; `done`: there is no other
RowList preview_rows(Engine *e, AzaStr room, Problem *p);
void view_progress(Engine *e, const Echo *echo);

// Pages of older history (pages.c).
bool page_back(Engine *e, AzaStr room, uint32_t limit, Problem *p);
bool pages_live(Engine *e, AzaStr room, int64_t *from, Problem *p);
void pages_skipped(Engine *e, AzaStr room);
void pages_meet(Engine *e, AzaStr room);
void pages_forget(Engine *e, AzaStr room);
void met_free(void *met);
void pages_expect(Engine *e, AzaStr room, uint64_t count);
void pages_announce(Engine *e, AzaStr room, const int64_t *at, size_t count);
void pages_run(Engine *e, void *of);
bool known_places(Engine *e, AzaStr room, const Texts *ids, Map *out, Problem *p);

// Sends (send.c).
bool send_message(Engine *e, AzaStr room, AzaStr kind, const AzaJson *content, AzaStr thread, Upload *upload, AzaStr txn, AzaArena *arena, AzaStr *out, Problem *p);
bool send_cancel(Engine *e, AzaStr room, AzaStr id, bool *was, Problem *p);
bool send_retry(Engine *e, AzaStr room, AzaStr id, Problem *p);
bool send_event_id(Engine *e, AzaStr room, AzaStr id, AzaArena *arena, AzaStr *out, Problem *p);
void send_drive(Engine *e, AzaStr room);
void send_resume(Engine *e);
bool send_restore(Engine *e, Problem *p);
void send_put(Batch *b, Engine *e);
void send_save(Engine *e);
void send_claim(Engine *e, AzaStr room, Record *recs, size_t count, AzaArena *arena);  // events about to be placed take over their echoes
Echo *send_find(Engine *e, AzaStr room, AzaStr id);
bool echo_is_message(const Echo *echo);
uint64_t send_newest(Engine *e, AzaStr room);
void send_folds(Engine *e, AzaStr room, Events *out);
void echo_message(Engine *e, const Teller *t, AzaArena *arena, const Echo *echo, Message *out);
void echo_free(Echo *e);
void send_drop(Engine *e, size_t i);

// Changes shown before the server has them (edit.c).
bool set_state(Engine *e, AzaStr room, const char *kind, AzaStr key, AzaStr content, Problem *p);
bool set_room_data(Engine *e, AzaStr room, const char *const *kinds, AzaStr content, Problem *p);
bool set_tags(Engine *e, AzaStr room, const char *add, const char *const *drop, Problem *p);
bool redact(Engine *e, AzaStr room, AzaStr id, AzaStr reason, Problem *p);
void redacted_there(Engine *e, AzaStr room, AzaStr target, AzaStr by);  // from a redaction that came later

// Sync (sync.c).
void sync_run(Engine *e, void *of);
bool sync_apply(Engine *e, AzaStr body, Problem *p);
void sync_wake(Engine *e);
void session_over(Engine *e, bool soft);
bool bumps(const Event *e);  // it moves its room up the list: something said, not who reacted

// Every chat's whole history, read in while nobody waits (history.c).
void history_run(Engine *e, void *of);
void history_notify(Engine *e, const Texts *changed);
void history_prefer(Engine *e, AzaStr room);  // the one on screen comes first
bool history_pending(Engine *e, const Texts *of);  // some of theirs is still to come; NULL: of any
bool history_more(Engine *e, AzaStr room, Problem *p);  // waits for more of one
void history_free(Engine *e);
typedef uint8_t *(*Shrink)(const uint8_t *picture, size_t length, size_t *out_length);  // from malloc, or NULL: it isn't a picture
enum { PICTURES_NONE, PICTURES_SMALL, PICTURES_ALL };  // fetched ahead: none, those the server makes small, all
void pictures_shrink(Shrink with);
void pictures_allow(int what);
void pictures_load(Engine *e);
int pictures_some(Engine *e, AzaStr open);  // 1: there are more to be had now; below 0: not now
void backup_fetch(Engine *e, const Missing *sessions, size_t count);  // from the key backup: these, or with none given all there are

void presence_active(Engine *e, bool here);
void presence_follow(Engine *e);

bool members_known(Engine *e, AzaStr room, Problem *p);  // all of them, fetched once: encrypting needs everyone (ops_rooms.c)

// Encryption (crypto.c).
bool crypto_open(Engine *e, bool again, Problem *p);
void crypto_close(Engine *e);
void crypto_decrypt(Engine *e, AzaStr room, Record *rec, AzaArena *arena);  // what it says, or why it can't be read, goes into the arena
bool crypto_encrypt(Engine *e, AzaArena *arena, AzaStr room, AzaStr kind, AzaStr content, AzaStr *out, Problem *p);
bool crypto_to_device(Engine *e, AzaStr kind, const AzaJson *messages, Problem *p);  // {user: {device or "*": content}}
bool crypto_sync(Engine *e, const AzaJson *to_device, const AzaJson *e2ee, Problem *p);  // before the rooms of the same answer
void crypto_synced(Engine *e);
void crypto_track(Engine *e, AzaStr room);  // who's in it changed
void crypto_retry(Engine *e, AzaStr room, const int64_t *seqs, size_t count);
void crypto_pump(Engine *e);
void crypto_run(Engine *e, void *of);  // the identity, the backup and what's shown of them, for as long as it's open
bool crypto_catch_up(Engine *e, Problem *p);  // what was sent to this device since, without the rest of sync
bool crypto_ask(Engine *e, AzaArena *arena, AzaStr method, const AzaJson *a, AzaStr *out, bool *mine, Problem *p);  // `mine`: it's a request of this kind

// Files (seal.c): `keys` is the JSON to open it with, but for its address.
void file_seal(AzaStr plain, AzaBuf *sealed, AzaArena *arena, const AzaJson **keys);
// Opened as it comes: the last says whether it's what was sent.
typedef struct Opener Opener;
Opener *opener_new(const AzaJson *file, Problem *p);  // NULL: those aren't keys
void opener_open(Opener *o, uint8_t *bytes, size_t length);  // in place
bool opener_end(Opener *o, Problem *p);  // and it's gone; `p` NULL: whatever it was
