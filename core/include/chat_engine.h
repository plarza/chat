// Chat's engine as C sees it: core/ behind plain functions (core/capi.c), and in the tests a made-up account (ios/tests/fake.c).
//
// Every function may be called from any thread and none waits, but for those that say so. An answer comes once, on the engine's own thread, never from inside the call
// it answers: who keeps a ticket for it holds a lock of their own round both. Take what is needed, and leave. Text is UTF-8 and ended by a 0, also an answer's, whose
// length doesn't count it.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Bytes the engine made, read where they are, counted. Lists are in aza-store's format: ios/core/rows.h reads them.
typedef struct ChatBytes ChatBytes;
const void *chat_bytes_at(const ChatBytes *b);                // aligned to 8
size_t chat_bytes_length(const ChatBytes *b);
ChatBytes *chat_bytes_hold(ChatBytes *b);
void chat_bytes_drop(ChatBytes *b);                           // NULL is fine

// Valid until the function it was given to returns.
typedef struct {
  const char *message;                                        // for people
  const char *code;                                           // the server's, "M_FORBIDDEN", or NULL
  const char *body;                                           // the server's answer, JSON, or NULL
  int status;                                                 // HTTP's, or 0
  bool network;                                               // no answer came: offline, or it took too long
  bool cancelled;
} ChatProblem;

// `problem` NULL: it went well. `answer`: yours to drop; NULL where there is none.
typedef void (*ChatDone)(void *of, const ChatProblem *problem, ChatBytes *answer);
typedef uint64_t ChatTicket;                                  // for chat_cancel; `done` is called all the same, soon. What a chat_call or chat_send_file began is still done
void chat_cancel(ChatTicket t);

void chat_start(void);                                        // first of all, once
const char *chat_version(void);

// ---- signing in
ChatTicket chat_discover(const char *server, ChatDone done, void *of);          // JSON: LoginDetails
ChatTicket chat_oauth_start(const char *redirect, const char *client, const char *name, ChatDone done, void *of);   // the address to open
ChatTicket chat_oauth_finish(const char *callback, ChatDone done, void *of);   // JSON, as a password: {"userId","deviceId","homeserver"}, for chat_open to take
void chat_oauth_abort(void);
ChatTicket chat_password(const char *user, const char *password, const char *device, ChatDone done, void *of);
// The same, going on as `on`, the device id an account had when its server ended its session but not the account (event `signedOut`, {"soft":true}): chat_open in the
// same folder with the same key then takes the new session, and keys, messages and what is still to go out are all as they were. `on` NULL: a new device.
// chat_open says so when it is somebody else, or the server gave another device: nothing of that store is touched then, and the sign-in waits for another folder.
ChatTicket chat_password_on(const char *user, const char *password, const char *device, const char *on, ChatDone done, void *of);
ChatTicket chat_oauth_start_on(const char *redirect, const char *client, const char *name, const char *on, ChatDone done, void *of);
ChatTicket chat_delete_stores(const char *folder, ChatDone done, void *of);

// ---- an account. Its store lies in `folder` and opens with the 32 bytes of `key`: the one in it, or the sign-in that just finished.
typedef struct ChatEngine ChatEngine;
typedef void (*ChatOpened)(void *of, const ChatProblem *problem, ChatEngine *engine);   // yours, to be closed
void chat_open(const char *folder, const uint8_t key[32], bool sync, ChatOpened done, void *of);
const char *chat_user(const ChatEngine *e);                   // these three for as long as the engine is
const char *chat_device(const ChatEngine *e);
const char *chat_homeserver(const ChatEngine *e);
void chat_wake(ChatEngine *e);                                // the network is back, or the app
// Everything it had going ends, its files are closed, and then `done`: its watches hear their end first. The engine is gone with this call.
void chat_close(ChatEngine *e, ChatDone done, void *of);
void chat_logout(ChatEngine *e, const char *folder, ChatDone done, void *of);   // tells the server, deletes the stores; the engine is gone too

// Any request by its name in core/ops.c, argument and answer as JSON. "" is no argument.
ChatTicket chat_call(ChatEngine *e, const char *method, const char *json, ChatDone done, void *of);
ChatTicket chat_list(ChatEngine *e, const char *method, const char *json, ChatDone done, void *of);   // answers rows

// Watches a topic (core/feeds.c). Each update is asked for: `chat_next` answers once there is something new since the last, so whoever is slow gets one for many.
typedef struct ChatWatch ChatWatch;
ChatWatch *chat_watch(ChatEngine *e, const char *topic);      // NULL never; one that can't be opened says so at its first `next`
void chat_next(ChatWatch *w, ChatDone done, void *of);        // an update's rows; none and no problem: it has ended
void chat_watch_end(ChatWatch *w);                            // and it is gone; a `next` that is under way answers that it ended

// ---- read at once, on this thread, from the store: for the frame that is being drawn. None is an account that is closing.
ChatBytes *chat_page_table(ChatEngine *e, const char *room, int64_t below, const int64_t *only, size_t count);   // `only` NULL: all
ChatBytes *chat_pages(ChatEngine *e, const char *room, const int64_t *at, size_t count);
bool chat_find_page(ChatEngine *e, const char *room, const char *event, uint64_t ms, int64_t *page);   // `event` NULL: that moment
ChatBytes *chat_preview(ChatEngine *e, const char *source);   // a picture small, if it is on the device
void chat_measured(ChatEngine *e, const char *room, const char *look, const int64_t *at, const double *heights, size_t count);

// ---- media. `source`: mxc://…, or the JSON a message has. `side` 0: the file as it is; else a thumbnail of that many pixels.
typedef void (*ChatMedia)(void *of, const ChatProblem *problem, ChatBytes *bytes, const char *kind);   // kind: its MIME type, or NULL
ChatTicket chat_media(ChatEngine *e, const char *source, uint32_t side, bool animated, bool again, ChatMedia done, void *of);
// The same into a file as it arrives, decrypted, for what plays before all of it is here: never all of it in memory. `got`, on the engine's thread: how much of the
// file can be read by now, and of how much (0: not known). `done` after the last of them; a problem, also a file that isn't what was sent, leaves no file.
ChatTicket chat_media_to(ChatEngine *e, const char *source, const char *path, void (*got)(void *of, uint64_t so_far, uint64_t length), ChatDone done, void *of);
// The engine takes the bytes as they are and calls `free` when it is through with them.
// `grows`: or what is still being made (protocol's film/flow.h), that goes out meanwhile: the engine lets go of it. For chat_send_file.
typedef struct { const void *at; size_t length; void (*free)(void *of); void *of; struct FilmFlow *grows; } ChatGiven;
ChatTicket chat_upload(ChatEngine *e, ChatGiven bytes, const char *kind, ChatDone done, void *of);   // answers the mxc:// address
ChatTicket chat_send_file(ChatEngine *e, const char *json, ChatGiven bytes, ChatGiven thumbnail, ChatDone done, void *of);   // json: OutgoingAttachment

// ---- small pictures. `shrink` makes one small, in at most 256 a side; from malloc, length in `out_length`, or NULL. Set before an account opens.
void chat_shrink_with(uint8_t *(*shrink)(const uint8_t *picture, size_t length, size_t *out_length));
void chat_fetch_pictures(int allowed);                        // ahead: 0 none, 1 those the server makes small, 2 all
bool chat_blurhash(const uint8_t *rgba, uint32_t w, uint32_t h, char out[static 128]);
