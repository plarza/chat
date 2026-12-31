// The engine in a process of its own, for the tests: JSON commands on stdin, one a line; answers and what's watched on stdout. Rows as JavaScript
// reads them, in hex.
//
//   {"id": 1, "fn": "discover", "args": ["http://127.0.0.1:8008"]}   → {"res": 1, "ok": true, "value": "{…}"}
//   {"id": 2, "fn": "watch", "args": ["rooms"]}                       → {"ev": "rooms", "rows": "00…"}

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>

#include <unistd.h>

#include "../../../.deps/protocol/c/base/task.h"
#include "../../../.deps/protocol/c/crypto/sha2.h"
#include "../../include/chat_engine.h"
#include "../../engine.h"

static void line_out(AzaBuf *b) {
  static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
  aza_add_byte(b, '\n');
  pthread_mutex_lock(&lock);
  fwrite(b->at, 1, b->length, stdout), fflush(stdout);
  pthread_mutex_unlock(&lock);
  aza_free(b);
}

// ---- rows for JavaScript: a text's place and length in UTF-16 units

static uint32_t units(const char *at, size_t length) {
  uint32_t n = 0;
  for (size_t i = 0; i < length; i++) { uint8_t c = (uint8_t)at[i]; n += (c & 0xc0) != 0x80, n += c >= 0xf0; }
  return n;
}
static void rows_js(char *r, size_t length) {
  if (length < 24) return;
  size_t n = (size_t)aza_le32(r) * aza_le32(r + 4), cells = 24 + (n + 7) / 8 * 8, text = aza_le32(r + 8), blobs = aza_le32(r + 12);
  if (aza_le32(r + 16) != length || cells + n * 8 != text || blobs > length) return;  // other bytes, a page's shape
  uint32_t so_far = 0;
  for (size_t i = 0; i < n; i++) {
    char *at = r + cells + i * 8;
    uint32_t from = aza_le32(at), many = aza_le32(at + 4);
    if (r[24 + i] == 3) {
      uint32_t u = units(r + text + from, many);
      aza_put_le32(at, so_far), aza_put_le32(at + 4, u), so_far += u;
    } else if (r[24 + i] == 4) rows_js(r + blobs + from, many);
  }
}
static void update_js(char *u, size_t length) {
  if (length < 16) return;
  char *at = u + 16;
  for (uint64_t n = aza_le64(u + 8); n; n--) {
    uint32_t steps = aza_le32(at + 24), size = aza_le32(at + 28);
    at += 32 + steps * 16;
    rows_js(at, size);
    at += (size + 7) / 8 * 8;
  }
}

// ---- answers

typedef struct { int64_t id; bool rows, text; char *topic; ChatWatch *w; } Asked1;
static ChatEngine *engine;

static void put_problem(AzaJsonOut *o, const ChatProblem *p) {
  aza_json_open(o), aza_json_key(o, "message"), aza_json_put_text(o, p->message), aza_json_key(o, "errcode"), aza_json_put_text(o, p->code), aza_json_key(o, "status");
  if (p->status) aza_json_put_int(o, p->status);
  else aza_json_put_null(o);
  aza_json_close(o);
}
static AzaJsonOut begin(AzaBuf *b, int64_t id, const ChatProblem *p) {
  AzaJsonOut o = {.buf = b};
  aza_json_open(&o), aza_json_key(&o, "res"), aza_json_put_int(&o, id), aza_json_key(&o, "ok"), aza_json_put_bool(&o, !p), aza_json_key(&o, p ? "error" : "value");
  if (p) put_problem(&o, p);
  return o;
}
static void end(AzaBuf *b, AzaJsonOut *o) { aza_json_close(o), line_out(b); }

static void put_rows(AzaJsonOut *o, ChatBytes *bytes) {
  AzaBuf copy = {0}, hex = {0};
  aza_add(&copy, aza_bytes(chat_bytes_at(bytes), chat_bytes_length(bytes)));
  update_js(copy.at, copy.length), aza_add_hex(&hex, aza_all(&copy));
  aza_json_put_str(o, aza_all(&hex));
  aza_free(&copy), aza_free(&hex);
}

static void done(void *of, const ChatProblem *p, ChatBytes *answer) {
  Asked1 *a = of;
  AzaBuf b = {0};
  AzaJsonOut o = begin(&b, a->id, p);
  AzaStr s = aza_bytes(chat_bytes_at(answer), chat_bytes_length(answer));
  if (!p && a->rows) put_rows(&o, answer);
  else if (!p && a->text) aza_json_put_str(&o, s);
  else if (!p) aza_json_put_raw(&o, answer ? s : S("null"));
  end(&b, &o), chat_bytes_drop(answer), free(a);
}
static const char *hash_of(ChatBytes *bytes) {
  static char hex[65];
  uint8_t hash[32];
  aza_sha256(aza_bytes(chat_bytes_at(bytes), chat_bytes_length(bytes)), hash);
  for (int i = 0; i < 32; i++) snprintf(hex + 2 * i, 3, "%02x", hash[i]);
  return hex;
}
static void fetched(void *of, const ChatProblem *p, ChatBytes *bytes, const char *kind) {
  Asked1 *a = of;
  AzaBuf b = {0};
  AzaJsonOut o = begin(&b, a->id, p);
  if (!p) aza_json_open(&o), aza_json_key(&o, "bytes"), aza_json_put_uint(&o, chat_bytes_length(bytes)), aza_json_key(&o, "mimetype"), aza_json_put_text(&o, kind), aza_json_key(&o, "sha256"), aza_json_put_text(&o, hash_of(bytes)), aza_json_close(&o);
  end(&b, &o), chat_bytes_drop(bytes), free(a);
}
static void opened(void *of, const ChatProblem *p, ChatEngine *e) {
  Asked1 *a = of;
  AzaBuf b = {0};
  AzaJsonOut o = begin(&b, a->id, p);
  if (!p) engine = e, aza_json_open(&o), aza_json_key(&o, "userId"), aza_json_put_text(&o, chat_user(e)), aza_json_key(&o, "deviceId"), aza_json_put_text(&o, chat_device(e)), aza_json_close(&o);
  end(&b, &o), free(a);
}

// ---- what's watched

static pthread_mutex_t watching = PTHREAD_MUTEX_INITIALIZER;
static Map watched;  // topic → ChatWatch *

static void next(void *of, const ChatProblem *p, ChatBytes *update) {
  Asked1 *a = of;
  AzaBuf b = {0};
  AzaJsonOut o = {.buf = &b};
  if (p || update) {
    aza_json_open(&o), aza_json_key(&o, "ev"), aza_json_put_text(&o, a->topic), aza_json_key(&o, p ? "error" : "rows");
    if (p) put_problem(&o, p);
    else put_rows(&o, update);
    end(&b, &o);
  }
  chat_bytes_drop(update);
  pthread_mutex_lock(&watching);
  bool goes_on = !p && update && map_get(&watched, aza_str(a->topic)) == a->w;
  if (goes_on) chat_next(a->w, next, a);
  pthread_mutex_unlock(&watching);
  if (!goes_on) free(a->topic), free(a);
}
static void watch(AzaStr topic, bool on) {
  pthread_mutex_lock(&watching);
  ChatWatch *was = map_take(&watched, topic);
  if (was) chat_watch_end(was);
  if (on) {
    Asked1 *a = AZA_NEW(Asked1);
    a->topic = aza_text(topic), a->w = chat_watch(engine, a->topic);
    map_put(&watched, topic, a->w);
    chat_next(a->w, next, a);
  }
  pthread_mutex_unlock(&watching);
}

// ---- commands

static ChatGiven given(const AzaJson *hex) {
  AzaStr s = aza_json_str(hex);
  if (!s.at) return (ChatGiven){0};
  void *bytes = aza_alloc(s.length / 2 + 1);
  aza_from_hex(s, bytes, s.length / 2);
  return (ChatGiven){bytes, s.length / 2, free, bytes};
}

// A file that is made while it goes: a sixteenth of it at a time, and so many milliseconds between.
typedef struct { FilmFlow *flow; ChatGiven all; int ms; } Grown;
static void *grow(void *of) {
  Grown *g = of;
  for (size_t at = 0, n = g->all.length / 16 + 1; at < g->all.length; at += n) usleep((useconds_t)g->ms * 1000), film_flow_add(g->flow, aza_bytes((const char *)g->all.at + at, at + n < g->all.length ? n : g->all.length - at));
  film_flow_end(g->flow, true), film_flow_drop(g->flow), g->all.free(g->all.of), free(g);
  return NULL;
}
static ChatGiven growing(ChatGiven all, int ms) {
  Grown *g = AZA_NEW(Grown);
  *g = (Grown){film_flow_new(), all, ms};
  ChatGiven given_ = {.grows = film_flow_hold(g->flow)};
  pthread_t t;
  pthread_create(&t, NULL, grow, g), pthread_detach(t);
  return given_;
}

static void run(AzaArena *arena, const AzaJson *cmd) {
  const AzaJson *args = aza_json_get(cmd, "args");
  AzaStr fn = str_at(cmd, "fn");
#define TEXT(i) (aza_json_str(aza_json_at(args, i)).at ? aza_json_str(aza_json_at(args, i)).at : "")
#define JSON(i) (aza_json_at(args, i) ? json_text(arena, aza_json_at(args, i)).at : "")
  Asked1 *a = AZA_NEW(Asked1);
  a->id = aza_json_int(aza_json_get(cmd, "id"), 0);
  ChatProblem none = {.message = "Not open"};
  if (text_is(fn, "discover")) a->text = true, chat_discover(TEXT(0), done, a);
  else if (text_is(fn, "loginPassword")) chat_password_on(TEXT(0), TEXT(1), TEXT(2), TEXT(3), done, a);
  else if (text_is(fn, "startOAuth")) a->text = true, chat_oauth_start_on(TEXT(0), TEXT(1), TEXT(2), TEXT(3), done, a);
  else if (text_is(fn, "finishOAuth")) chat_oauth_finish(TEXT(0), done, a);
  else if (text_is(fn, "open")) {
    uint8_t key[32];
    if (!aza_from_hex(aza_str(TEXT(1)), key, 32)) { done(a, &(ChatProblem){.message = "The store key must be 32 bytes"}, NULL); return; }
    chat_open(TEXT(0), key, !aza_json_is(aza_json_at(args, 2), AZA_FALSE), opened, a);
  } else if (!engine && (text_is(fn, "close") || text_is(fn, "logout") || text_is(fn, "unwatch"))) done(a, NULL, NULL);
  else if (!engine) done(a, &none, NULL);
  else if (text_is(fn, "call")) chat_call(engine, TEXT(0), JSON(1), done, a);
  else if (text_is(fn, "list")) a->rows = true, chat_list(engine, TEXT(0), JSON(1), done, a);
  else if (text_is(fn, "watch") || text_is(fn, "unwatch")) watch(aza_str(TEXT(0)), text_is(fn, "watch")), done(a, NULL, NULL);
  else if (text_is(fn, "media")) chat_media(engine, TEXT(0), (uint32_t)aza_json_int(aza_json_at(args, 1), 0), false, aza_json_true(aza_json_at(args, 3)), fetched, a);
  else if (text_is(fn, "sendAttachment")) {
    ChatGiven bytes = given(aza_json_at(args, 1));
    int ms = (int)aza_json_int(aza_json_at(args, 3), 0);
    chat_send_file(engine, JSON(0), !bytes.at ? (ChatGiven){.at = ""} : ms ? growing(bytes, ms) : bytes, given(aza_json_at(args, 2)), done, a);
  } else if (text_is(fn, "close") || text_is(fn, "logout")) {
    ChatEngine *e = engine;
    engine = NULL;
    if (text_is(fn, "close")) chat_close(e, done, a);
    else chat_logout(e, TEXT(0), done, a);
  } else done(a, &(ChatProblem){.message = "No such fn"}, NULL);
}

int main(void) {
  chat_start();
  char *line = NULL;
  size_t room = 0;
  for (ssize_t n; (n = getline(&line, &room, stdin)) > 0;) {
    AzaArena arena = {0};
    const AzaJson *cmd = aza_json_read(&arena, (AzaStr){line, (size_t)n}, NULL);
    if (cmd) run(&arena, cmd);
    aza_arena_free(&arena);
  }
  return 0;
}
