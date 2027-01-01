// Chat's push gateway: the Matrix Push Gateway API, in front of Apple's push service.
//
// The homeserver posts each notification here, and this hands it on to Apple for the phone. The app's pushers ask for event IDs only, so nothing
// anyone wrote passes through: the phone's notification extension fetches the message and decrypts it itself. Nothing is kept.
//
// One thread that waits for whatever comes next. `APNS_KEY_FILE` (the team's .p8 key), `APNS_KEY_ID`, `APNS_TEAM_ID`; `APNS_TOPIC` (the app's bundle
// ID); `PUSH_LISTEN` (an address and a port); `SSL_CERT_FILE` (whom to trust). `APNS_PRODUCTION` and `APNS_SANDBOX` take the place of Apple's
// addresses, for tests: http://HOST:PORT is HTTP/2 without TLS.
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "../.deps/std/c/base/json.h"
#include "../.deps/std/c/crypto/big.h"
#include "../.deps/std/c/crypto/sha2.h"
#include "../.deps/std/c/tls/h2.h"
#include "../.deps/std/c/tls/tls.h"

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

enum {
  CLIENTS = 256,
  HEAD = 1 << 15, BODY = 1 << 16,                             // bytes a request's headers may take, and its body
  IDLE = 256000,                                              // how long a client may say nothing, in ms: longer than Caddy keeps one
  PATIENCE = 16000,                                           // how long Apple is asked again before the homeserver hears that it has to
  ANSWER = 16000,                                             // how long Apple may take
  SIGNED = 1 << 11,                                           // s: Apple takes a signature for an hour and wants it used for at least 20 minutes
};

typedef struct Client Client;
typedef enum { TO_ASK, ASKED, TOLD } State;
typedef struct { const AzaJson *device; State state; int apple; bool gone; uint32_t stream; int64_t at, until; } Attempt;  // at: when it's tried, or was asked
typedef struct Request {
  struct Request *next;
  Client *client;                                             // NULL: nobody waits for it any more
  AzaArena arena;
  const AzaJson *n;
  Attempt *all;
  size_t count;
  bool later;
} Request;
struct Client {
  int fd;
  bool ends;                                                  // after the answer that's being sent
  int64_t since;
  AzaBuf in, out;
  Request *asks;
};
typedef struct {
  char host[256], port[8];
  bool plain;
  int fd, tries;                                              // below 0: there's no connection
  bool up, open;                                              // up: somebody picked up; open: they are who we meant
  int64_t since, not_before;
  AzaTls *tls;
  AzaH2 *h2;
  AzaBuf out;
} Apple;

static Apple apples[2] = {{.host = "api.push.apple.com", .port = "443", .fd = -1}, {.host = "api.sandbox.push.apple.com", .port = "443", .fd = -1}};
static Client clients[CLIENTS];
static int top;                                               // none is in use from here on
static Request *requests;
static AzaRoots roots;                                        // whom Apple has to be vouched for by
static uint8_t key[32];
static const char *key_id, *team, *topic = "network.aza.chat";
static volatile sig_atomic_t stops;

static int64_t now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000; }
#define SAY(...) (fprintf(stderr, __VA_ARGS__), fputc('\n', stderr))
static AzaStr str_at(const AzaJson *v, const char *name) { return aza_json_str(aza_json_get(v, name)); }
static bool count_at(const AzaJson *v, const char *name, uint64_t *out) { const AzaJson *n = aza_json_get(v, name); return aza_json_is(n, AZA_NUMBER) && aza_uint(n->text, out); }

// ---- who we are to Apple

static bool take_key(const char *path) {
  AzaBuf file = {0}, text = {0}, der = {0};
  bool good = aza_read_file(&file, path, NULL);
  for (AzaStr rest = aza_all(&file); good && rest.length;) { AzaStr line = aza_trim(aza_split(&rest, AZA_STR("\n"))); if (!aza_starts(line, AZA_STR("-----"))) aza_add(&text, line); }
  // The private key is 32 bytes behind its version, in PKCS #8.
  good = good && aza_from_base64(&der, aza_all(&text), AZA_BASE64);
  ptrdiff_t at = good ? aza_find(aza_all(&der), AZA_STR("\x02\x01\x01\x04\x20")) : -1;
  if ((good = at >= 0 && der.length >= (size_t)at + 37)) memcpy(key, der.at + at + 5, 32);
  uint8_t public[64];
  good = good && aza_p256_public(key, public);
  if (file.at) aza_wipe(file.at, file.length), aza_wipe(text.at, text.length);
  if (der.at) aza_wipe(der.at, der.length);
  aza_free(&file), aza_free(&text), aza_free(&der);
  return good;
}
static AzaBuf bearer_;
static int64_t signed_at;
static AzaStr bearer(void) {
  int64_t s = aza_now_ms() / 1000;
  if (bearer_.length && s - signed_at < SIGNED && s >= signed_at) return aza_all(&bearer_);
  AzaBuf b = {0}, json = {0};
  uint8_t hash[32], signature[64];
  aza_add_format(&json, "{\"alg\":\"ES256\",\"kid\":\"%s\"}", key_id), aza_add_base64(&b, aza_all(&json), AZA_BASE64_URL), aza_add_byte(&b, '.');
  aza_clear(&json), aza_add_format(&json, "{\"iss\":\"%s\",\"iat\":%lld}", team, (long long)s), aza_add_base64(&b, aza_all(&json), AZA_BASE64_URL);
  aza_sha256(aza_all(&b), hash), aza_p256_sign(key, hash, signature), aza_add_byte(&b, '.'), aza_add_base64(&b, aza_bytes(signature, 64), AZA_BASE64_URL);
  aza_clear(&bearer_), aza_add_text(&bearer_, "bearer "), aza_add(&bearer_, aza_all(&b)), signed_at = s;
  aza_free(&b), aza_free(&json);
  return aza_all(&bearer_);
}

// What Apple shows until the extension has the message: a placeholder it replaces. A notification without an event (the count changed, say read on
// another device) only sets the badge.
static void payload(AzaBuf *b, const AzaJson *n, const AzaJson *device) {
  AzaJsonOut o = {.buf = b};
  AzaStr event = str_at(n, "event_id"), name = str_at(n, "room_name"), room = str_at(n, "room_id");
  const AzaJson *sound = aza_json_get(aza_json_get(device, "tweaks"), "sound");
  uint64_t unread = 0;
  bool counted = count_at(aza_json_get(n, "counts"), "unread", &unread);
  aza_json_open(&o), aza_json_key(&o, "aps"), aza_json_open(&o);
  if (event.at) {
    aza_json_key(&o, "alert"), aza_json_open(&o), aza_json_key(&o, "title"), aza_json_put_str(&o, name.at ? name : AZA_STR("Chat")), aza_json_key(&o, "body"), aza_json_put_str(&o, AZA_STR("New message")), aza_json_close(&o);
    aza_json_key(&o, "mutable-content"), aza_json_put_int(&o, 1);
    if (sound && !aza_json_is_null(sound)) aza_json_key(&o, "sound"), aza_json_put_str(&o, AZA_STR("default"));
    if (room.at) aza_json_key(&o, "thread-id"), aza_json_put_str(&o, room);
  }
  if (counted || !event.at) aza_json_key(&o, "badge"), aza_json_put_uint(&o, unread);
  aza_json_close(&o);
  if (event.at) aza_json_key(&o, "room_id"), aza_json_put_str(&o, room), aza_json_key(&o, "event_id"), aza_json_put_str(&o, event);
  aza_json_close(&o);
}

// ---- answers to the homeserver

static void answers(Client *c, int status, const char *reason, AzaStr body) {
  if (!c) return;
  aza_add_format(&c->out, "HTTP/1.1 %d %s\r\nContent-Type: application/json\r\nContent-Length: %zu\r\n%s\r\n%.*s", status, reason, body.length, c->ends ? "Connection: close\r\n" : "", AZA_ARG(body));
  c->since = now();
}
static void problem(Client *c, int status, const char *reason, const char *code, const char *what) {
  char b[256];
  snprintf(b, sizeof b, "{\"errcode\":\"%s\",\"error\":\"%s\"}", code, what);
  answers(c, status, reason, aza_str(b));
}
static void request_over(Request *r) {
  for (size_t i = 0; i < r->count; i++) if (r->all[i].state != TOLD) return;
  AzaBuf b = {0};
  AzaJsonOut o = {.buf = &b};
  bool any = false;
  aza_json_open(&o), aza_json_key(&o, "rejected"), aza_json_open_list(&o);
  for (size_t i = 0; i < r->count; i++) if (r->all[i].gone) aza_json_put_str(&o, str_at(r->all[i].device, "pushkey")), any = true;
  aza_json_close_list(&o), aza_json_close(&o);
  if (r->later && !any) problem(r->client, 502, "Bad Gateway", "M_UNKNOWN", "Apple can't be reached");
  else answers(r->client, 200, "OK", aza_all(&b));
  if (r->client) r->client->asks = NULL;
  for (Request **at = &requests; *at; at = &(*at)->next) if (*at == r) { *at = r->next; break; }
  aza_free(&b), aza_arena_free(&r->arena), free(r);
}

// ---- Apple's

static void later(Request *r, Attempt *a, int64_t ms) {
  int64_t t = now();
  if (t + ms < a->until) a->state = TO_ASK, a->at = t + ms;
  else a->state = TOLD, r->later = true;
}
static void apple_ends(Apple *a, const char *why) {
  if (a->fd < 0) return;
  close(a->fd), a->fd = -1;
  if (why) SAY("Apple's connection ended: %s", why);
  a->tries = a->open ? 0 : a->tries + 1, a->not_before = a->open ? 0 : now() + (1000 << (a->tries < 5 ? a->tries : 5));
  a->up = a->open = false;
  aza_tls_free(a->tls), aza_h2_free(a->h2), a->tls = NULL, a->h2 = NULL, aza_clear(&a->out);
  int which = (int)(a - apples);
  for (Request *r = requests, *next; r; r = next) {
    next = r->next;
    for (size_t i = 0; i < r->count; i++) if (r->all[i].apple == which && r->all[i].state == ASKED) later(r, &r->all[i], 1000);
    request_over(r);
  }
}
static void apple_says(void *of, uint32_t stream, int status, int64_t wait, AzaStr body) {
  int which = (int)((Apple *)of - apples);
  Request *r = requests;
  Attempt *a = NULL;
  for (; r; r = r->next) {
    for (size_t i = 0; i < r->count && !a; i++) if (r->all[i].apple == which && r->all[i].state == ASKED && r->all[i].stream == stream) a = &r->all[i];
    if (a) break;
  }
  if (!a) return;
  AzaArena arena = {0};
  const AzaJson *v = aza_json_read(&arena, body, NULL);
  AzaStr reason = str_at(v, "reason");
  if (status == 200) a->state = TOLD;
  else if (status == 410) {
    // Registered again after Apple saw the app go: it's back.
    uint64_t since, registered;
    a->state = TOLD, a->gone = !(count_at(v, "timestamp", &since) && count_at(a->device, "pushkey_ts", &registered) && registered < UINT64_MAX / 1000 && registered * 1000 > since);
  } else if (!status) later(r, a, 1000);
  else if (status == 403 && aza_same(reason, AZA_STR("ExpiredProviderToken"))) aza_clear(&bearer_), later(r, a, 1000);
  else if (status == 429 || status >= 500) later(r, a, wait >= 0 ? wait * 1000 : 64000);
  else a->state = TOLD, SAY("Apple refused a push: %d %.*s", status, AZA_ARG(aza_upto(reason, 64)));   // ours to put right: nothing is wrong with the device
  aza_arena_free(&arena);
  request_over(r);
}
static bool blocks(void) { return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR || errno == EINPROGRESS; }
// What the TLS wants said goes behind what is still to be sent.
static void says(Apple *a) {
  AzaBuf *out = aza_tls_out(a->tls);
  aza_add(&a->out, aza_all(out)), aza_clear(out);
}
// What came from Apple, opened. False: the connection is over; `why` says it, or is empty if Apple ended it as it should.
static bool opens(Apple *a, AzaStr in, AzaBuf *plain, AzaError *why) {
  for (bool first = true; first || in.length; first = false) {
    size_t room;
    void *to = aza_tls_room(a->tls, &room);
    AzaStr piece = aza_upto(in, room), text;
    if (piece.length) memcpy(to, piece.at, piece.length);
    aza_tls_came(a->tls, piece.length), in = aza_from(in, piece.length);
    do {
      if (!aza_tls_next(a->tls, &text, why)) return false;
      aza_add(plain, text);
    } while (text.length);
    if (aza_tls_over(a->tls)) return false;
  }
  return true;
}
static void apple_begins(Apple *a) {
  struct addrinfo how = {.ai_socktype = SOCK_STREAM, .ai_family = AF_UNSPEC}, *all = NULL;
  int bad = getaddrinfo(a->host, a->port, &how, &all);
  int64_t t = now();
  a->since = t;
  int which = a->tries, count = 0;
  for (struct addrinfo *one = all; one; one = one->ai_next) count++;
  struct addrinfo *one = all;
  for (int i = count ? which % count : 0; i--;) one = one->ai_next;   // another of its addresses each time one doesn't answer
  int fd = one ? socket(one->ai_family, SOCK_STREAM, 0) : -1;
  if (fd >= 0) {
    fcntl(fd, F_SETFL, O_NONBLOCK), fcntl(fd, F_SETFD, FD_CLOEXEC), setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &(int){1}, sizeof(int)), setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &(int){1}, sizeof(int));
    if (connect(fd, one->ai_addr, one->ai_addrlen) && !blocks()) close(fd), fd = -1;
  }
  if (all) freeaddrinfo(all);
  if (fd < 0) { a->tries++, a->not_before = t + (1000 << (a->tries < 5 ? a->tries : 5)); SAY("Apple can't be reached: %s", bad ? gai_strerror(bad) : strerror(errno)); return; }
  a->fd = fd;
  if (!a->plain) a->tls = aza_tls_new(&roots, aza_str(a->host), AZA_STR("h2"), (int64_t)time(NULL)), says(a);
  else a->open = true, a->h2 = aza_h2_new(apple_says, a, &a->out);
}
static void apple_take(Apple *a, AzaStr in) {
  AzaBuf plain = {0}, out = {0};
  bool good = true;
  AzaError why = {0};
  if (a->tls) {
    good = opens(a, in, &plain, &why), says(a);
    if (aza_tls_ready(a->tls) && !a->h2) a->open = true, a->tries = 0, a->h2 = aza_h2_new(apple_says, a, &out);
    in = aza_all(&plain);
  }
  if (a->h2 && in.length && !aza_h2_take(a->h2, in, &out) && good) good = false;
  if (a->tls && out.length) aza_tls_say(a->tls, aza_all(&out)), says(a); else if (!a->tls) aza_add(&a->out, aza_all(&out));
  if (!good) apple_ends(a, *why.message ? why.message : NULL);
  aza_free(&plain), aza_free(&out);
}

static void ask(Apple *apple, Request *r, Attempt *a) {
  AzaBuf path = {0}, body = {0}, out = {0};
  AzaStr event = str_at(r->n, "event_id"), prio = str_at(r->n, "prio");
  aza_add_text(&path, "/3/device/"), aza_add(&path, str_at(a->device, "pushkey")), payload(&body, r->n, a->device);
  AzaHeader headers[8] = {{"authorization", bearer()}, {"apns-topic", aza_str(topic)}, {"apns-push-type", AZA_STR("alert")}, {"apns-priority", !event.at || aza_same(prio, AZA_STR("low")) ? AZA_STR("5") : AZA_STR("10")},
                          {"content-type", AZA_STR("application/json")}};
  size_t count = 5;
  // One that's sent again, because an answer got lost, takes the first one's place. Apple allows 64 bytes, and an event's ID is 44 but in the oldest
  // rooms.
  if (!event.at || event.length <= 64) headers[count++] = (AzaHeader){"apns-collapse-id", event.at ? event : AZA_STR("badge")};
  uint32_t stream = aza_h2_post(apple->h2, apple->host, !apple->plain, aza_all(&path), headers, count, aza_all(&body), &out);
  if (stream) {
    a->state = ASKED, a->stream = stream, a->at = now();
    if (apple->tls) aza_tls_say(apple->tls, aza_all(&out)), says(apple); else aza_add(&apple->out, aza_all(&out));
  }
  aza_free(&path), aza_free(&body), aza_free(&out);
}

// ---- the homeserver's

static bool good_token(AzaStr s) {                            // it becomes part of an address: nothing but what Apple hands out
  if (s.length < 64 || s.length > 200) return false;
  for (size_t i = 0; i < s.length; i++) if (!((s.at[i] >= '0' && s.at[i] <= '9') || ((s.at[i] | 32) >= 'a' && (s.at[i] | 32) <= 'f'))) return false;
  return true;
}
static void notify(Client *c, AzaStr body) {
  Request *r = AZA_NEW(Request);
  const AzaJson *all = aza_json_read(&r->arena, body, NULL), *n = aza_json_get(all, "notification"), *devices = aza_json_get(n, "devices");
  if (!all || !aza_json_is(n, AZA_OBJECT)) {
    aza_arena_free(&r->arena), free(r);
    problem(c, 400, "Bad Request", all ? "M_BAD_JSON" : "M_NOT_JSON", all ? "No notification" : "Not JSON");
    return;
  }
  size_t count = 0;
  if (aza_json_is(devices, AZA_LISTED)) AZA_EACH(d, devices) count++;
  r->client = c, r->n = n, r->all = AZA_PUTS(&r->arena, Attempt, count + 1), r->next = requests, requests = r, c->asks = r;
  int64_t t = now();
  if (count) AZA_EACH(d, devices) {
    // The App Store's builds have tokens for Apple's production service, those run from Xcode for its sandbox.
    AzaStr app = str_at(d, "app_id");
    int which = aza_same(app, AZA_STR("network.aza.chat.ios")) ? 0 : aza_same(app, AZA_STR("network.aza.chat.ios.dev")) ? 1 : -1;
    bool good = which >= 0 && good_token(str_at(d, "pushkey"));
    r->all[r->count++] = (Attempt){.device = d, .apple = which, .state = good ? TO_ASK : TOLD, .gone = !good, .at = t, .until = t + PATIENCE};
  }
  request_over(r);
}

static bool same_word(AzaStr a, const char *b) {
  if (a.length != strlen(b)) return false;
  for (size_t i = 0; i < a.length; i++) if ((a.at[i] | 32) != b[i]) return false;
  return true;
}
static void client_ends(Client *c) {
  if (c->asks) c->asks->client = NULL;
  close(c->fd), aza_free(&c->in), aza_free(&c->out);
  *c = (Client){.fd = -1};
  while (top && clients[top - 1].fd < 0) top--;
}
static void client_takes(Client *c) {                         // one request after the other
  while (!c->asks && !c->ends) {
    AzaStr all = aza_all(&c->in);
    ptrdiff_t end = aza_find(all, AZA_STR("\r\n\r\n"));
    if (end < 0 ? all.length > HEAD : end > HEAD) { c->ends = true, problem(c, 431, "Request Header Fields Too Large", "M_TOO_LARGE", "Too many headers"); return; }
    if (end < 0) return;
    AzaStr head = aza_upto(all, (size_t)end), line = aza_split(&head, AZA_STR("\r\n")), rest = aza_from(all, (size_t)end + 4);
    AzaStr method = aza_split(&line, AZA_STR(" ")), path = aza_split(&line, AZA_STR(" "));
    uint64_t length = 0;
    bool parts = false, bad = !aza_starts(line, AZA_STR("HTTP/1.")), ends = aza_same(line, AZA_STR("HTTP/1.0"));
    while (head.at) {
      AzaStr value = aza_split(&head, AZA_STR("\r\n")), name = aza_split(&value, AZA_STR(":"));
      value = aza_trim(value);
      if (same_word(name, "content-length")) bad |= !aza_uint(value, &length);
      else if (same_word(name, "transfer-encoding")) parts = true, bad |= !same_word(value, "chunked");
      else if (same_word(name, "connection")) ends |= same_word(value, "close");
    }
    AzaBuf whole = {0};
    size_t used = (size_t)end + 4;
    if (!bad && parts) {
      for (;;) {
        ptrdiff_t at = aza_find(rest, AZA_STR("\r\n"));
        if (at < 0) { if (rest.length > 32) bad = true; else { aza_free(&whole); return; } }
        if (bad) break;
        size_t n = 0;
        for (ptrdiff_t i = 0; i < at && rest.at[i] != ';'; i++) { char h = rest.at[i] | 32; int d = h >= '0' && h <= '9' ? h - '0' : h >= 'a' && h <= 'f' ? h - 'a' + 10 : -1; if (d < 0 || n > BODY) { bad = true; break; } n = n * 16 + (size_t)d; }
        if (bad || whole.length + n > BODY) { length = BODY + 1; break; }
        if (rest.length < (size_t)at + 2 + n + 2) { aza_free(&whole); return; }
        aza_add(&whole, aza_upto(aza_from(rest, (size_t)at + 2), n)), used += (size_t)at + 4 + n, rest = aza_from(rest, (size_t)at + 4 + n);
        if (!n) break;
      }
    } else if (!bad && length <= BODY) {
      if (rest.length < length) return;
      aza_add(&whole, aza_upto(rest, length)), used += length;
    }
    c->ends = ends || bad || length > BODY;
    AzaStr query = path, at = aza_split(&query, AZA_STR("?"));
    if (bad) problem(c, 400, "Bad Request", "M_UNRECOGNIZED", "That isn't HTTP");
    else if (!aza_same(at, AZA_STR("/_matrix/push/v1/notify"))) problem(c, 404, "Not Found", "M_UNRECOGNIZED", "Unrecognized request");
    else if (!aza_same(method, AZA_STR("POST"))) problem(c, 405, "Method Not Allowed", "M_UNRECOGNIZED", "POST only");
    else if (length > BODY) problem(c, 413, "Payload Too Large", "M_TOO_LARGE", "Too much");
    else notify(c, aza_all(&whole));
    aza_free(&whole);
    if (used > c->in.length) used = c->in.length;
    memmove(c->in.at, c->in.at + used, c->in.length - used), c->in.length -= used, c->since = now();
  }
}

// ---- all of it

static bool sends(int fd, AzaBuf *out) {                      // false: nobody is there any more
  while (out->length) {
    ssize_t n = send(fd, out->at, out->length, MSG_NOSIGNAL);
    if (n < 0) return blocks();
    memmove(out->at, out->at + n, out->length - (size_t)n), out->length -= (size_t)n;
  }
  return true;
}
static int listens(const char *where) {
  char host[128];
  const char *colon = strrchr(where, ':');
  if (!colon) return -1;
  snprintf(host, sizeof host, "%.*s", (int)(colon - where), where);
  struct addrinfo how = {.ai_socktype = SOCK_STREAM, .ai_flags = AI_PASSIVE | AI_NUMERICHOST}, *a;
  if (getaddrinfo(host, colon + 1, &how, &a)) return -1;
  int fd = socket(a->ai_family, SOCK_STREAM, 0);
  setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &(int){1}, sizeof(int)), fcntl(fd, F_SETFL, O_NONBLOCK), fcntl(fd, F_SETFD, FD_CLOEXEC);
  bool good = !bind(fd, a->ai_addr, a->ai_addrlen) && !listen(fd, 128);
  freeaddrinfo(a);
  return good ? fd : (close(fd), -1);
}
static void stop(int signal) { (void)signal, stops = 1; }
static bool take_address(Apple *a, const char *url) {
  a->plain = !strncmp(url, "http://", 7);
  const char *at = a->plain ? url + 7 : !strncmp(url, "https://", 8) ? url + 8 : NULL, *colon = at ? strrchr(at, ':') : NULL;
  if (!at) return false;
  snprintf(a->host, sizeof a->host, "%.*s", (int)(colon ? colon - at : (ptrdiff_t)strlen(at)), at), snprintf(a->port, sizeof a->port, "%s", colon ? colon + 1 : a->plain ? "80" : "443");
  return true;
}
int main(void) {
  const char *file = getenv("APNS_KEY_FILE"), *trust = getenv("SSL_CERT_FILE"), *where = getenv("PUSH_LISTEN"), *production = getenv("APNS_PRODUCTION"), *sandbox = getenv("APNS_SANDBOX");
  key_id = getenv("APNS_KEY_ID"), team = getenv("APNS_TEAM_ID");
  if (getenv("APNS_TOPIC")) topic = getenv("APNS_TOPIC");
  if (!file || !key_id || !team) return SAY("APNS_KEY_FILE, APNS_KEY_ID and APNS_TEAM_ID have to be set"), 1;
  if (!take_key(file)) return SAY("the push key isn't a .p8 file"), 1;
  if (production && sandbox && (!take_address(&apples[0], production) || !take_address(&apples[1], sandbox))) return SAY("APNS_PRODUCTION and APNS_SANDBOX aren't addresses"), 1;
  static AzaArena kept;                                       // for good
  AzaBuf pem = {0};
  if (!apples[0].plain && !(aza_read_file(&pem, trust && *trust ? trust : "/etc/ssl/certs/ca-certificates.crt", NULL) && (roots = aza_roots_read(&kept, aza_all(&pem))).count)) return SAY("there are no certificates to trust: SSL_CERT_FILE"), 1;
  aza_free(&pem);
  int ear = listens(where ? where : "127.0.0.1:8080");
  if (ear < 0) return SAY("it can't listen at %s", where), 1;
  signal(SIGPIPE, SIG_IGN), signal(SIGTERM, stop), signal(SIGINT, stop);
  for (int i = 0; i < CLIENTS; i++) clients[i].fd = -1;
  SAY("Chat's push gateway listens at %s", where ? where : "127.0.0.1:8080");
  int64_t ended = 0;
  static char in[1 << 16];
  for (;;) {
    int64_t t = now(), next = t + 60000;
    if (stops && !ended) ended = t + 8000, close(ear), ear = -1;
    if (ended && (!requests || t > ended)) { bool any = false; for (int i = 0; i < top; i++) any |= clients[i].fd >= 0 && clients[i].out.length; if (!any || t > ended) return 0; }
#define SOON(at) (next = (at) < next ? (at) : next)
    // What is due.
    for (int i = 0; i < 2; i++) {
      Apple *a = &apples[i];
      if (a->fd >= 0 && !a->open && t - a->since > ANSWER) apple_ends(a, "it doesn't answer");
      if (a->fd >= 0 && a->open && aza_h2_leaving(a->h2)) { bool any = false; for (Request *r = requests; r; r = r->next) for (size_t k = 0; k < r->count; k++) any |= r->all[k].apple == i && r->all[k].state == ASKED; if (!any) apple_ends(a, NULL); }
    }
    for (Request *r = requests, *after; r; r = after) {
      after = r->next;
      for (size_t i = 0; i < r->count; i++) {
        Attempt *a = &r->all[i];
        Apple *apple = &apples[a->apple < 0 ? 0 : a->apple];
        if (a->state == ASKED && t - a->at > ANSWER) { apple_ends(apple, "an answer didn't come"); after = requests; break; }
        if (a->state == ASKED) SOON(a->at + ANSWER + 1);
        if (a->state != TO_ASK) continue;
        if (a->at > t) { SOON(a->at); continue; }
        if (t > a->until) { a->state = TOLD, r->later = true; continue; }
        SOON(a->until + 1);
        if (apple->fd < 0) { if (apple->not_before <= t) apple_begins(apple); if (apple->fd < 0) SOON(apple->not_before); }
        if (apple->fd >= 0 && apple->open && aza_h2_can(apple->h2)) ask(apple, r, a);
      }
      if (after == requests && after != r->next) break;       // the list is another
      request_over(r);
    }
    // Under a flood it looks a little less often, and takes more at once: each time costs as much whatever has come.
    int busy = 0;
    for (Request *r = requests; r && busy < 16; r = r->next) busy++;
    if (busy == 16) usleep(128);
    struct pollfd all[CLIENTS + 3];
    int who[CLIENTS + 3], count = 0, open = 0;
    for (int i = 0; i < 2; i++) {
      Apple *a = &apples[i];
      if (a->fd < 0) continue;
      if (a->up && a->out.length && !sends(a->fd, &a->out)) { apple_ends(a, strerror(errno)), SOON(t); continue; }
      if (!a->open) SOON(a->since + ANSWER + 1);
      who[count] = -1 - i, all[count++] = (struct pollfd){a->fd, (short)(!a->up ? POLLOUT : POLLIN | (a->out.length ? POLLOUT : 0)), 0};
    }
    for (int i = 0; i < top; i++) {
      Client *c = &clients[i];
      if (c->fd < 0) continue;
      if (!sends(c->fd, &c->out) || (c->ends && !c->out.length && !c->asks) || (!c->asks && t - c->since > IDLE)) { client_ends(c); continue; }
      open++, who[count] = i, all[count++] = (struct pollfd){c->fd, (short)((c->in.length < HEAD + BODY * 2 ? POLLIN : 0) | (c->out.length ? POLLOUT : 0)), 0};
      if (!c->asks) SOON(c->since + IDLE + 1);
    }
    if (ear >= 0 && open < CLIENTS) who[count] = CLIENTS, all[count++] = (struct pollfd){ear, POLLIN, 0};
    if (ended) SOON(t + 64);
    if (poll(all, (nfds_t)count, (int)(next > t ? next - t : 0)) < 0) continue;
    for (int i = 0; i < count; i++) {
      if (who[i] < 0 && all[i].revents && !apples[-1 - who[i]].up) {
        int why = 0;
        getsockopt(all[i].fd, SOL_SOCKET, SO_ERROR, &why, &(socklen_t){sizeof why});
        if (why) apple_ends(&apples[-1 - who[i]], strerror(why)); else apples[-1 - who[i]].up = true;
        continue;
      }
      if (!(all[i].revents & (POLLIN | POLLHUP | POLLERR))) continue;
      if (who[i] == CLIENTS) {
        for (int fd; (fd = accept(ear, NULL, NULL)) >= 0;) {
          int k = 0;
          while (k < CLIENTS && clients[k].fd >= 0) k++;
          if (k == CLIENTS) { close(fd); break; }
          fcntl(fd, F_SETFL, O_NONBLOCK), fcntl(fd, F_SETFD, FD_CLOEXEC), setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &(int){1}, sizeof(int));
          clients[k] = (Client){.fd = fd, .since = now()}, top = k >= top ? k + 1 : top;
        }
        continue;
      }
      ssize_t n = read(all[i].fd, in, sizeof in);
      if (n < 0 && blocks()) continue;
      if (who[i] < 0) {
        Apple *a = &apples[-1 - who[i]];
        if (n > 0) apple_take(a, (AzaStr){in, (size_t)n}); else apple_ends(a, n ? strerror(errno) : a->open ? NULL : "it hung up");
      } else {
        Client *c = &clients[who[i]];
        if (n > 0) aza_add(&c->in, (AzaStr){in, (size_t)n}), client_takes(c);
        else if (!c->asks || n < 0) client_ends(c);
        else c->ends = true;                                  // it has said all, and may still listen
      }
    }
    for (int i = 0; i < top; i++) if (clients[i].fd >= 0 && clients[i].in.length && !clients[i].asks) client_takes(&clients[i]);
  }
}
