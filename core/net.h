// The account's server: every request goes through here, with the session's token. Everything blocks and may be called from any thread; never with the
// engine's lock held.
#pragma once

#include "../.deps/protocol/c/base/http.h"
#include "problem.h"

// Who we are to the server. Counted (snap.h), never changed: a new token is another one.
typedef struct {
  AzaStr homeserver, user, device, access, refresh;  // `refresh` none: the token is for good
  Count expires;                                     // the token, ms since 1970, if the server said
  AzaStr issuer, client, token_at, revoke_at, manage_at;  // of a sign-in through the browser; `client` none otherwise
} Session;
Session *session_new(const Session *of);
void session_pack(AzaBuf *b, const Session *s);
const Session *session_unpack(AzaStr bytes);  // NULL: isn't one

// Where the session is kept, which another process may share (the app and its notification extension). A refresh token is good once: the server
// ends the whole session when a spent one comes back. So a refresh starts from the session as last stored, holding `lock`, a file every process
// locks for it, and keeps the new tokens before anything uses them.
typedef struct {
  const char *lock;
  const Session *(*stored)(void *of, Problem *p);  // held for whoever asks; NULL: there is none, or a problem
  bool (*save)(void *of, const Session *s, Problem *p);
  void *of;
} Keeping;

typedef struct Net Net;
AzaHttp *net_http(void);  // one for all
Net *net_new(const Session *s, const Keeping *keeping, AzaCancel *life);  // `keeping` may be NULL
void net_free(Net *n);    // no request may be under way
const Session *net_session(Net *n);  // as it is now, held for you
void net_via(Net *n, AzaStr origin);  // another way to the same server, the page's own address; none: straight there
// Whether it's over, and then whether softly.
bool net_over(Net *n, bool *soft);
void net_revoke(Net *n);  // stops every request from here on

typedef struct {
  const char *method;     // NULL: GET
  AzaStr path;            // or a whole address
  AzaStr body;            // none: without one
  int (*more)(void *context, AzaBuf *out, bool begins);  // or as it is made, as in http.h
  const char *type;       // NULL: JSON
  uint32_t timeout_ms;    // 0: 30 s
  AzaCancel *cancel;      // for this one alone; NULL: the account's life
  bool (*piece)(void *context, AzaStr bytes);  // the answer as it comes, as in http.h
  bool (*begin)(void *context, int status, int64_t length);
  void (*sent)(void *context, int64_t so_far);
  void *context;
  uint64_t from;          // skips so many bytes of the answer, if the server can (status 206 then)
  bool media;             // as it is, not compressed on the way
  bool once;              // tried once, whatever comes: no waiting out a limit
} Call;
// Sends it until a 2xx comes: refreshing the token as it runs out, and once when the server says it's stale; waiting out rate limits.
bool net_send(Net *n, const Call *c, AzaAnswer *answer, Problem *p);  // free the answer either way
// JSON in, JSON out, read into the arena; an empty answer is an empty object. `out` may be NULL.
bool net_json(Net *n, AzaArena *arena, const char *method, AzaStr path, AzaStr body, const AzaJson **out, Problem *p);
// Whether this account's own server answers at that address too: below 0, no answer.
int net_is_at(Net *n, AzaStr origin);

// "/rooms/%s/event/%s" with each part encoded.
AzaStr net_path(AzaArena *arena, const char *format, ...);  // every %s an AzaStr, %d an int

// A lock on a file that other processes heed too; below 0: somebody has it.
int file_lock(const char *path, bool wait, AzaCancel *cancel, Problem *p);  // `wait`: until it's free
void file_unlock(int lock);
