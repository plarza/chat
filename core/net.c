#include "net.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/file.h>
#include <unistd.h>

#include "../.deps/protocol/c/base/snap.h"
#include "pack.h"

enum { TIMEOUT_MS = 30000, SOON_MS = 60000, MOST_WAIT_MS = 30000 };

struct Net {
  pthread_mutex_t lock;        // of what's below, never while anything waits
  pthread_mutex_t refreshing;  // one at a time
  const Session *session;
  uint64_t generation;         // one more with each new token: a 401 for an older one just goes again
  char *via;
  bool over, soft;
  Keeping keeping;
  char *file;
  AzaCancel *life;
};

// ---- the session

Session *session_new(const Session *of) {
  AzaArena *arena;
  Session *s = aza_snap_with_arena(sizeof *s, &arena);
  *s = *of;
  AzaStr *all[] = {&s->homeserver, &s->user, &s->device, &s->access, &s->refresh, &s->issuer, &s->client, &s->token_at, &s->revoke_at, &s->manage_at};
  for (size_t i = 0; i < sizeof all / sizeof *all; i++) *all[i] = aza_put_str(arena, *all[i]);
  while (aza_ends(s->homeserver, S("/"))) s->homeserver.length--;
  return s;
}

static void pack_count(AzaBuf *b, Count n) { if (n.is) pack_uint(b, n.n); else pack_nothing(b); }

void session_pack(AzaBuf *b, const Session *s) {
#define FIELD(name, value) (pack_str(b, S(name)), pack_str(b, value))
  pack_map(b, 7);
  FIELD("homeserver", s->homeserver), FIELD("user_id", s->user), FIELD("device_id", s->device), FIELD("access_token", s->access), FIELD("refresh_token", s->refresh);
  pack_str(b, S("expires_at")), pack_count(b, s->expires);
  pack_str(b, S("oauth"));
  if (!s->client.at) { pack_nothing(b); return; }
  pack_map(b, 5);
  FIELD("issuer", s->issuer), FIELD("client_id", s->client), FIELD("token_endpoint", s->token_at), FIELD("revocation_endpoint", s->revoke_at), FIELD("account_management_uri", s->manage_at);
#undef FIELD
}

const Session *session_unpack(AzaStr bytes) {
  Unpack u = {.rest = bytes};
  AzaArena arena = {0};
  const AzaJson *v = unpack_json(&u, &arena), *o = aza_json_get(v, "oauth");
  Session s = {.homeserver = str_at(v, "homeserver"), .user = str_at(v, "user_id"), .device = str_at(v, "device_id"), .access = str_at(v, "access_token"), .refresh = str_at(v, "refresh_token"),
               .expires = json_count(aza_json_get(v, "expires_at")), .issuer = str_at(o, "issuer"), .client = str_at(o, "client_id"), .token_at = str_at(o, "token_endpoint"),
               .revoke_at = str_at(o, "revocation_endpoint"), .manage_at = str_at(o, "account_management_uri")};
  const Session *made = !u.bad && s.homeserver.at && s.user.at && s.device.at && s.access.at ? session_new(&s) : NULL;
  aza_arena_free(&arena);
  return made;
}

// ---- the server

static AzaHttp *the_http;
static void make_http(void) { the_http = aza_http_new("Chat/4"); }
AzaHttp *net_http(void) {
  static pthread_once_t once = PTHREAD_ONCE_INIT;
  pthread_once(&once, make_http);
  return the_http;
}

Net *net_new(const Session *s, const Keeping *keeping, AzaCancel *life) {
  Net *n = AZA_NEW(Net);
  pthread_mutex_init(&n->lock, NULL), pthread_mutex_init(&n->refreshing, NULL);
  n->session = aza_snap_hold(s), n->life = aza_cancel_hold(life);
  if (keeping) n->keeping = *keeping, n->file = keeping->lock ? aza_text(aza_str(keeping->lock)) : NULL;
  return n;
}

void net_free(Net *n) {
  if (!n) return;
  aza_snap_drop(n->session), aza_cancel_drop(n->life);
  pthread_mutex_destroy(&n->lock), pthread_mutex_destroy(&n->refreshing);
  free(n->via), free(n->file), free(n);
}

static const Session *look(Net *n, uint64_t *generation) {
  pthread_mutex_lock(&n->lock);
  const Session *s = aza_snap_hold(n->session);
  if (generation) *generation = n->generation;
  pthread_mutex_unlock(&n->lock);
  return s;
}
const Session *net_session(Net *n) { return look(n, NULL); }

static void take_session(Net *n, const Session *s) {  // taken over
  pthread_mutex_lock(&n->lock);
  const Session *was = n->session;
  n->session = s, n->generation++;
  pthread_mutex_unlock(&n->lock);
  aza_snap_drop(was);
}

void net_via(Net *n, AzaStr origin) {
  pthread_mutex_lock(&n->lock);
  free(n->via);
  n->via = origin.length && !aza_same(origin, n->session->homeserver) ? aza_text(origin) : NULL;
  pthread_mutex_unlock(&n->lock);
}

bool net_over(Net *n, bool *soft) {
  pthread_mutex_lock(&n->lock);
  bool over = n->over;
  if (soft) *soft = n->soft;
  pthread_mutex_unlock(&n->lock);
  return over;
}

static bool end(Net *n, bool soft, Problem *p) {  // whoever meets it first says how; everybody hears the same
  pthread_mutex_lock(&n->lock);
  if (!n->over) n->over = true, n->soft = soft;
  soft = n->soft;
  pthread_mutex_unlock(&n->lock);
  if (p && !p->is) problem(p, SIGNED_OUT, "Your server signed you out"), p->soft = soft;
  return false;
}
void net_revoke(Net *n) { end(n, false, NULL); }

static char *address(Net *n, AzaStr path) {
  AzaBuf b = {0};
  pthread_mutex_lock(&n->lock);
  if (!aza_starts(path, S("http"))) aza_add(&b, n->via ? aza_str(n->via) : n->session->homeserver);
  pthread_mutex_unlock(&n->lock);
  aza_add(&b, path);
  return b.at;
}

static bool no_answer(Problem *p, const AzaError *e) {
  if (e->problem == AZA_CANCELLED) return problem(p, CANCELLED, "Cancelled");
  if (e->problem != AZA_NO_NETWORK) return problem(p, INVALID, "%s", e->message);
  bool late = e->status == -999 || e->status == -1001;  // given up here, or by the system
  if (p && !p->is) problem(p, NO_NETWORK, "%s", late ? "Timed out" : "Can't reach the server"), p->timed_out = late;
  return false;
}

// ---- new tokens

static bool same_tokens(const Session *a, const Session *b) { return text_same(a->access, b->access) && text_same(a->refresh, b->refresh); }

static bool post(Net *n, const char *url, const char *type, AzaStr body, AzaAnswer *answer, Problem *p) {
  AzaHeader headers[] = {{"Content-Type", type}, {"Accept", "application/json"}};
  AzaError error = {0};
  AzaAsk ask = {.url = url, .headers = headers, .header_count = 2, .body = body, .quiet_ms = TIMEOUT_MS, .connect_ms = 15000, .cancel = n->life};
  return aza_http(net_http(), &ask, answer, &error) || no_answer(p, &error);
}

// What the server says to the refresh token: another session, held for you, or NULL.
static const Session *ask_tokens(Net *n, const Session *s, bool soft, Problem *p) {
  AzaBuf b = {0};
  char *url = NULL;
  if (s->client.at) aza_add_pair(&b, "grant_type", S("refresh_token")), aza_add_pair(&b, "refresh_token", s->refresh), aza_add_pair(&b, "client_id", s->client);
  else {
    AzaJsonOut o = {.buf = &b};
    aza_json_open(&o), aza_json_key(&o, "refresh_token"), aza_json_put_str(&o, s->refresh), aza_json_close(&o);
    url = address(n, S("/_matrix/client/v3/refresh"));
  }
  AzaAnswer answer = {0};
  AzaArena arena = {0};
  const Session *made = NULL;
  bool came = post(n, url ? url : s->token_at.at, s->client.at ? "application/x-www-form-urlencoded" : "application/json", aza_all(&b), &answer, p);
  if (came && (answer.status < 200 || answer.status >= 300)) {
    Problem said = {0};
    problem_answer(&said, answer.status, aza_all(&answer.body), NULL);
    // The grant itself was refused: the session is over. Any other 400 (a proxy's, say) isn't the server saying so.
    static const char *const browser[] = {"invalid_grant", "invalid_client", "unauthorized_client", "M_UNKNOWN_TOKEN", NULL}, *const own[] = {"M_UNKNOWN_TOKEN", "M_FORBIDDEN", NULL};
    bool refused = text_any(aza_str(said.code), s->client.at ? browser : own) || (s->client.at && answer.status == 401);
    if (refused) end(n, soft, p), problem_free(&said);
    else if (!p->is) *p = said;
    else problem_free(&said);
  } else if (came) {
    const AzaJson *v = aza_json_read(&arena, aza_all(&answer.body), NULL);
    Session next = *s;
    next.access = str_at(v, "access_token"), next.refresh = text_or(str_at(v, "refresh_token"), s->refresh);
    next.expires = json_count(aza_json_get(v, s->client.at ? "expires_in" : "expires_in_ms"));
    if (next.expires.is) next.expires.n = (uint64_t)aza_now_ms() + next.expires.n * (s->client.at ? 1000 : 1);
    if (next.access.at) made = session_new(&next);
    else problem(p, INVALID, "The server's token refresh had no token");
  }
  aza_answer_free(&answer), aza_arena_free(&arena), aza_free(&b), free(url);
  return made;
}

static bool runs_out(const Session *s) { return s->expires.is && (uint64_t)aza_now_ms() + SOON_MS > s->expires.n; }

// New tokens, once for everyone who met the old one. `soft`: how the session has ended if the server won't.
static bool refresh(Net *n, uint64_t seen, bool soft, Problem *p) {
  pthread_mutex_lock(&n->refreshing);
  uint64_t generation;
  const Session *s = look(n, &generation), *stored = NULL, *next = NULL;
  int turn = -1;
  bool good = generation != seen;
  if (!good && (!n->file || (turn = file_lock(n->file, true, n->life, p)) >= 0)) {
    // Refreshed elsewhere since: those tokens are the live ones, and ours are spent.
    if (n->keeping.stored && !(stored = n->keeping.stored(n->keeping.of, p))) problem(p, NOT_SIGNED_IN, "Not signed in");
    else if (stored && !same_tokens(stored, s)) {
      take_session(n, aza_snap_hold(stored));
      aza_snap_drop(s), s = aza_snap_hold(stored);
      good = !runs_out(s);
    }
    if (!good && !p->is) {
      if (!s->refresh.at) end(n, true, p);
      // Kept before anything uses it: once the new token is used the old refresh token is spent, and a store that still held it would end the
      // session at the next start. Not kept, the new tokens go unused, and the old refresh token stays good for another try.
      else if ((next = ask_tokens(n, s, soft, p)) && (!n->keeping.save || n->keeping.save(n->keeping.of, next, p))) take_session(n, aza_snap_hold(next)), good = true;
    }
  }
  if (turn >= 0) file_unlock(turn);
  aza_snap_drop(s);
  if (stored) aza_snap_drop(stored);
  if (next) aza_snap_drop(next);
  pthread_mutex_unlock(&n->refreshing);
  return good;
}

// ---- requests

static bool ready(Net *n, uint64_t *generation, const Session **s, Problem *p) {
  bool soft;
  if (net_over(n, &soft)) return end(n, soft, p);
  *s = look(n, generation);
  if (!(*s)->refresh.at || !runs_out(*s)) return true;
  aza_snap_drop(*s), *s = NULL;
  if (!refresh(n, *generation, true, p)) return false;
  *s = look(n, generation);
  return true;
}

bool net_send(Net *n, const Call *c, AzaAnswer *answer, Problem *p) {
  Problem own = {0};
  Problem *q = p ? p : &own;
  *answer = (AzaAnswer){0};
  uint32_t limited = 0, timeout = c->timeout_ms ? c->timeout_ms : TIMEOUT_MS;
  bool refreshed = false, good = false;
  AzaCancel *cancel = c->cancel ? c->cancel : n->life;
  for (;;) {
    uint64_t generation;
    const Session *s = NULL;
    if (!ready(n, &generation, &s, q)) break;
    AzaBuf token = {0};
    aza_add_text(&token, "Bearer "), aza_add(&token, s->access);
    bool can_refresh = s->refresh.at;
    aza_snap_drop(s);
    char range[40];
    snprintf(range, sizeof range, "bytes=%llu-", (unsigned long long)c->from);
    AzaHeader headers[4] = {{"Authorization", token.at}};
    size_t count = 1;
    if (c->body.at) headers[count++] = (AzaHeader){"Content-Type", c->type ? c->type : "application/json"};
    if (c->media) headers[count++] = (AzaHeader){"Accept-Encoding", "identity"};
    if (c->from) headers[count++] = (AzaHeader){"Range", range};
    char *url = address(n, c->path);
    AzaAsk ask = {.method = c->method, .url = url, .headers = headers, .header_count = count, .body = c->body, .quiet_ms = timeout, .connect_ms = 15000, .cancel = cancel,
                  .piece = c->piece, .begin = c->begin, .sent = c->sent, .more = c->more, .context = c->context};
    AzaError error = {0};
    bool came = aza_http(net_http(), &ask, answer, &error);
    free(url), aza_wipe(token.at, token.length), aza_free(&token);
    if (!came) { no_answer(q, &error); break; }
    if (answer->status >= 200 && answer->status < 300) { good = true; break; }
    Problem said = {0};
    problem_answer(&said, answer->status, aza_all(&answer->body), aza_header(answer, "retry-after"));
    aza_answer_free(answer), *answer = (AzaAnswer){0};
    if (said.status == 401 && !strcmp(said.code, "M_UNKNOWN_TOKEN")) {
      AzaArena arena = {0};
      const AzaJson *body = said.body ? aza_json_read(&arena, aza_str(said.body), NULL) : NULL, *is = aza_json_get(body, "soft_logout");
      bool soft = aza_json_true(is), hard = aza_json_is(is, AZA_FALSE);
      aza_arena_free(&arena), problem_free(&said);
      uint64_t now;
      aza_snap_drop(look(n, &now));
      if (now != generation) continue;  // another request had it refreshed meanwhile
      if (!refreshed && can_refresh) {
        refreshed = true;
        // Refused too, it's over as the server just said: for good only where it said so.
        if (!refresh(n, generation, !hard, q)) break;
        continue;
      }
      end(n, soft, q);
      break;
    }
    if (said.status == 429 && limited < 3 && !c->once) {
      limited++;
      uint64_t wait = said.retry_ms.is ? said.retry_ms.n : 2000 * limited;
      problem_free(&said);
      if (aza_sleep(cancel, wait < MOST_WAIT_MS ? (uint32_t)wait : MOST_WAIT_MS)) continue;
      problem(q, CANCELLED, "Cancelled");
      break;
    }
    if (!q->is) *q = said;
    else problem_free(&said);
    break;
  }
  if (!p) problem_free(&own);
  return good;
}

bool net_json(Net *n, AzaArena *arena, const char *method, AzaStr path, AzaStr body, const AzaJson **out, Problem *p) {
  AzaAnswer answer;
  bool good = net_send(n, &(Call){.method = method, .path = path, .body = body}, &answer, p);
  if (good && out) {
    AzaStr s = answer.body.length ? aza_put_str(arena, aza_all(&answer.body)) : S("{}");
    AzaError error = {0};
    *out = aza_json_read(arena, s, &error);
    if (!*out) good = problem(p, INVALID, "Malformed data: %s", error.message);
  }
  aza_answer_free(&answer);
  return good;
}

int net_is_at(Net *n, AzaStr origin) {
  uint64_t generation;
  const Session *s = NULL;
  Problem p = {0};
  int is = -1;
  if (ready(n, &generation, &s, &p)) {
    AzaBuf url = {0}, token = {0};
    aza_add(&url, origin), aza_add_text(&url, "/_matrix/client/v3/account/whoami");
    aza_add_text(&token, "Bearer "), aza_add(&token, s->access);
    AzaHeader header = {"Authorization", token.at};
    AzaAnswer answer = {0};
    AzaArena arena = {0};
    if (aza_http(net_http(), &(AzaAsk){.url = url.at, .headers = &header, .header_count = 1, .quiet_ms = TIMEOUT_MS, .cancel = n->life}, &answer, NULL) && answer.status < 500 && answer.status != 429) {
      const AzaJson *who = aza_json_read(&arena, aza_all(&answer.body), NULL);
      is = answer.status == 200 && text_same(str_at(who, "user_id"), s->user) && text_same(str_at(who, "device_id"), s->device);
    }
    aza_answer_free(&answer), aza_arena_free(&arena), aza_free(&url), aza_wipe(token.at, token.length), aza_free(&token);
    aza_snap_drop(s);
  }
  problem_free(&p);
  return is;
}

AzaStr net_path(AzaArena *arena, const char *format, ...) {
  AzaBuf b = {0};
  va_list args;
  va_start(args, format);
  for (const char *at = format; *at; at++) {
    if (*at != '%') aza_add_byte(&b, (uint8_t)*at);
    else if (*++at == 's') aza_add_url(&b, va_arg(args, AzaStr));
    else if (*at == 'd') aza_add_format(&b, "%d", va_arg(args, int));
    else aza_add_byte(&b, (uint8_t)*at);
  }
  va_end(args);
  AzaStr s = aza_put_str(arena, aza_all(&b));
  aza_free(&b);
  return s;
}

// ---- locks

int file_lock(const char *path, bool wait, AzaCancel *cancel, Problem *p) {
  int file = open(path, O_CREAT | O_WRONLY | O_CLOEXEC, 0600);
  if (file < 0) { problem(p, STORE, "%s", strerror(errno)); return -1; }
  // Asked again and again, and not waited for in the system: nothing can take back a thread that waits there, and it would hold the file open after
  // the account has closed.
  for (uint32_t ms = 1; flock(file, LOCK_EX | LOCK_NB); ms = ms < 32 ? ms * 2 : 32) {
    if (wait && errno == EWOULDBLOCK && aza_sleep(cancel, ms)) continue;
    if (wait) problem(p, errno == EWOULDBLOCK ? CANCELLED : STORE, "%s", errno == EWOULDBLOCK ? "Cancelled" : strerror(errno));
    close(file);
    return -1;
  }
  return file;
}
void file_unlock(int lock) { if (lock >= 0) close(lock); }
