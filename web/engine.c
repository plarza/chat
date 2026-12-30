// The engine behind include/chat_engine.h, where it is a worker of the page's (engine.ts): each question goes over with a number, and its answer comes back under it.
// What the phone reads at once from the store waits here for the worker, and others have their turn meanwhile (system.c).
#include "chat_engine.h"
#include "task.h"
#include "json.h"
#include <stdarg.h>

enum { ASK_DISCOVER, ASK_OAUTH, ASK_OAUTH_DONE, ASK_OAUTH_STOP, ASK_PASSWORD, ASK_WIPE, ASK_OPEN, ASK_CLOSE, ASK_LOGOUT, ASK_CALL, ASK_LIST, ASK_MEDIA, ASK_MEDIA_TO, ASK_UPLOAD, ASK_FILE, ASK_NEXT, ASK_WAKE, ASK_ALLOW };
JS_CALL(ask) void js_ask(uint32_t ticket, int what, const char *one, const char *two, const char *three, double number, const void *bytes, uint32_t length, const void *more, uint32_t more_length);
JS_CALL(ask_no_more) void js_ask_no_more(uint32_t ticket);
JS_CALL(watch) uint32_t js_watch(const char *topic);
JS_CALL(watch_end) void js_watch_end(uint32_t watch);
uint8_t *web_read(int what, const char *json, uint32_t *length);

struct ChatBytes { int holds; size_t length; const uint8_t *at; void (*free)(void *); void *of; };
static ChatBytes *bytes_of(uint8_t *at, size_t length) {      // from malloc, and its own from now on
  ChatBytes *b = malloc(sizeof *b);
  *b = (ChatBytes){1, length, at, free, at};
  return b;
}
const void *chat_bytes_at(const ChatBytes *b) { return b->at; }
size_t chat_bytes_length(const ChatBytes *b) { return b->length; }
ChatBytes *chat_bytes_hold(ChatBytes *b) { return b->holds++, b; }
void chat_bytes_drop(ChatBytes *b) {
  if (!b || --b->holds) return;
  b->free(b->of), free(b);
}

struct ChatEngine { char *user, *device, *homeserver; };
struct ChatWatch { uint32_t is; };

typedef struct Asked {
  struct Asked *next;
  uint32_t ticket;
  int what;
  ChatDone done;
  ChatOpened opened;
  ChatMedia media;
  void (*got)(void *, uint64_t, uint64_t);
  void *of;
  ChatGiven given, more;
  // its answer
  uint8_t *bytes;
  size_t length;
  bool any, wrong;
  char *kind, *message, *code, *body;
  int status;
  bool network, cancelled;
} Asked;
static Asked *asked;
static uint32_t tickets;
static AzaPool *thread;                                       // "the engine's own"

static Asked *asks(int what, void *of) {
  Asked *a = calloc(1, sizeof *a);
  a->ticket = ++tickets, a->what = what, a->of = of;
  a->next = asked, asked = a;
  return a;
}
static ChatTicket goes(Asked *a, const char *one, const char *two, const char *three, double n) {
  js_ask(a->ticket, a->what, one, two, three, n, a->given.at, (uint32_t)a->given.length, a->more.at, (uint32_t)a->more.length);
  return a->ticket;
}
static char *text(const char *s) { return s ? strdup(s) : NULL; }
static char *of_json(const AzaJson *j, const char *key) { AzaStr s = aza_json_str(aza_json_get(j, key)); return s.length ? aza_text(s) : NULL; }

static void tells(void *of) {
  Asked *a = of;
  ChatProblem p = {a->message ? a->message : "", a->code, a->body, a->status, a->network, a->cancelled};
  const ChatProblem *wrong = a->wrong ? &p : NULL;
  ChatBytes *b = NULL;
  if (!wrong && a->any && a->what != ASK_OPEN) b = bytes_of(a->bytes, a->length), a->bytes = NULL;
  if (a->what == ASK_OPEN) {
    ChatEngine *e = NULL;
    if (!wrong) {
      AzaArena arena = {};
      const AzaJson *j = aza_json_read(&arena, aza_bytes((const char *)a->bytes, a->length), NULL);
      e = malloc(sizeof *e);
      *e = (ChatEngine){of_json(j, "userId"), of_json(j, "deviceId"), of_json(j, "homeserver")};
      aza_arena_free(&arena);
    }
    a->opened(a->of, wrong, e);
  } else if (a->what == ASK_MEDIA) {
    if (a->media) a->media(a->of, wrong, b, a->kind); else chat_bytes_drop(b);
  } else if (a->done) a->done(a->of, wrong, b);
  else chat_bytes_drop(b);
  if (a->given.free) a->given.free(a->given.of);
  if (a->more.free) a->more.free(a->more.of);
  free(a->bytes), free(a->kind), free(a->message), free(a->code), free(a->body), free(a);
}
static Asked *found(uint32_t ticket) {
  for (Asked **at = &asked, *a; (a = *at); at = &a->next)
    if (a->ticket == ticket) return *at = a->next, a;
  return NULL;
}
// From the page. `bytes` are from malloc, and C's from now on; NULL with `length` below 0: there is no answer but that it is done.
__attribute__((export_name("web_answer"))) void web_answer(uint32_t ticket, uint8_t *bytes, int length, const char *kind) {
  Asked *a = found(ticket);
  if (!a) return free(bytes);
  a->bytes = bytes, a->length = length < 0 ? 0 : (size_t)length, a->any = length >= 0, a->kind = text(kind);
  aza_run(thread, tells, a);
}
__attribute__((export_name("web_problem"))) void web_problem(uint32_t ticket, const char *message, const char *code, const char *body, int status, bool network, bool cancelled) {
  Asked *a = found(ticket);
  if (!a) return;
  a->wrong = true, a->message = text(message), a->code = text(code), a->body = text(body), a->status = status, a->network = network, a->cancelled = cancelled;
  aza_run(thread, tells, a);
}
void chat_cancel(ChatTicket t) {
  Asked *a = asked;
  while (a && a->ticket != t) a = a->next;
  if (!a || a->what == ASK_CALL || a->what == ASK_FILE) return;   // what those began is still done
  js_ask_no_more((uint32_t)t);
  web_problem((uint32_t)t, "", NULL, NULL, 0, false, true);
}

void chat_start(void) { if (!thread) thread = aza_pool_new("engine", 1); }
const char *chat_version(void) { return "3"; }

// ---- signing in
static ChatTicket says(int what, const char *one, const char *two, const char *three, ChatDone done, void *of) {
  Asked *a = asks(what, of);
  a->done = done;
  return goes(a, one, two, three, 0);
}
ChatTicket chat_discover(const char *server, ChatDone done, void *of) { return says(ASK_DISCOVER, server, NULL, NULL, done, of); }
ChatTicket chat_oauth_start(const char *redirect, const char *client, const char *name, ChatDone done, void *of) { return says(ASK_OAUTH, redirect, client, name, done, of); }
ChatTicket chat_oauth_start_on(const char *redirect, const char *client, const char *name, const char *on, ChatDone done, void *of) { return says(ASK_OAUTH, redirect, client, name, done, of); }
ChatTicket chat_oauth_finish(const char *callback, ChatDone done, void *of) { return says(ASK_OAUTH_DONE, callback, NULL, NULL, done, of); }
void chat_oauth_abort(void) { js_ask(0, ASK_OAUTH_STOP, NULL, NULL, NULL, 0, NULL, 0, NULL, 0); }
ChatTicket chat_password(const char *user, const char *password, const char *device, ChatDone done, void *of) { return says(ASK_PASSWORD, user, password, device, done, of); }
ChatTicket chat_password_on(const char *user, const char *password, const char *device, const char *on, ChatDone done, void *of) { return says(ASK_PASSWORD, user, password, device, done, of); }
ChatTicket chat_delete_stores(const char *folder, ChatDone done, void *of) { return says(ASK_WIPE, folder, NULL, NULL, done, of); }

// ---- an account
void chat_open(const char *folder, const uint8_t key[32], bool sync, ChatOpened done, void *of) {
  Asked *a = asks(ASK_OPEN, of);
  a->opened = done;
  goes(a, folder, NULL, NULL, 0);
}
const char *chat_user(const ChatEngine *e) { return e ? e->user : NULL; }
const char *chat_device(const ChatEngine *e) { return e ? e->device : NULL; }
const char *chat_homeserver(const ChatEngine *e) { return e ? e->homeserver : NULL; }
void chat_wake(ChatEngine *e) { js_ask(0, ASK_WAKE, NULL, NULL, NULL, 0, NULL, 0, NULL, 0); }
static void gone(ChatEngine *e) { if (e) free(e->user), free(e->device), free(e->homeserver), free(e); }
void chat_close(ChatEngine *e, ChatDone done, void *of) { gone(e), says(ASK_CLOSE, NULL, NULL, NULL, done, of); }
void chat_logout(ChatEngine *e, const char *folder, ChatDone done, void *of) { gone(e), says(ASK_LOGOUT, folder, NULL, NULL, done, of); }

ChatTicket chat_call(ChatEngine *e, const char *method, const char *json, ChatDone done, void *of) { return says(ASK_CALL, method, json, NULL, done, of); }
ChatTicket chat_list(ChatEngine *e, const char *method, const char *json, ChatDone done, void *of) { return says(ASK_LIST, method, json, NULL, done, of); }

ChatWatch *chat_watch(ChatEngine *e, const char *topic) {
  ChatWatch *w = malloc(sizeof *w);
  w->is = js_watch(topic);
  return w;
}
void chat_next(ChatWatch *w, ChatDone done, void *of) {
  Asked *a = asks(ASK_NEXT, of);
  a->done = done;
  goes(a, NULL, NULL, NULL, w->is);
}
void chat_watch_end(ChatWatch *w) { if (w) js_watch_end(w->is), free(w); }

// ---- read at once
enum { READ_TABLE, READ_PAGES, READ_FIND, READ_PREVIEW };
static void add_ids(AzaBuf *b, const char *name, const int64_t *at, size_t n) {
  aza_add_format(b, ",\"%s\":[", name);
  for (size_t i = 0; i < n; i++) aza_add_format(b, i ? ",%lld" : "%lld", (long long)at[i]);
  aza_add_text(b, "]");
}
static void add_room(AzaBuf *b, const char *room) {
  aza_add_text(b, "{\"roomId\":");
  aza_json_put_text(&(AzaJsonOut){.buf = b}, room);
}
static ChatBytes *reads(int what, AzaBuf *b) {
  uint32_t length;
  uint8_t *at = web_read(what, b->at, &length);
  aza_free(b);
  return at ? bytes_of(at, length) : NULL;
}
ChatBytes *chat_page_table(ChatEngine *e, const char *room, int64_t below, const int64_t *only, size_t count) {
  AzaBuf b = {};
  add_room(&b, room), aza_add_format(&b, ",\"below\":%lld", (long long)below);
  if (only) add_ids(&b, "only", only, count);
  return aza_add_text(&b, "}"), reads(READ_TABLE, &b);
}
ChatBytes *chat_pages(ChatEngine *e, const char *room, const int64_t *at, size_t count) {
  AzaBuf b = {};
  add_room(&b, room), add_ids(&b, "at", at, count);
  return aza_add_text(&b, "}"), reads(READ_PAGES, &b);
}
bool chat_find_page(ChatEngine *e, const char *room, const char *event, uint64_t ms, int64_t *page) {
  AzaBuf b = {};
  add_room(&b, room);
  if (event) aza_add_text(&b, ",\"eventId\":"), aza_json_put_text(&(AzaJsonOut){.buf = &b}, event);
  aza_add_format(&b, ",\"ts\":%llu}", (unsigned long long)ms);
  ChatBytes *is = reads(READ_FIND, &b);
  bool there = is && is->length;
  if (there) *page = strtoll((const char *)is->at, NULL, 10);
  return chat_bytes_drop(is), there;
}
ChatBytes *chat_preview(ChatEngine *e, const char *source) {
  AzaBuf b = {};
  aza_add_text(&b, source);
  return reads(READ_PREVIEW, &b);
}
void chat_measured(ChatEngine *e, const char *room, const char *look, const int64_t *at, const double *heights, size_t count) {
  AzaBuf b = {};
  add_room(&b, room), aza_add_text(&b, ",\"look\":"), aza_json_put_text(&(AzaJsonOut){.buf = &b}, look), aza_add_text(&b, ",\"pages\":[");
  for (size_t i = 0; i < count; i++) aza_add_format(&b, i ? ",[%lld,%g]" : "[%lld,%g]", (long long)at[i], heights[i]);
  aza_add_text(&b, "]}");
  says(ASK_CALL, "measured", b.at, NULL, NULL, NULL);
  aza_free(&b);
}

// ---- media
ChatTicket chat_media(ChatEngine *e, const char *source, uint32_t side, bool animated, bool again, ChatMedia done, void *of) {
  Asked *a = asks(ASK_MEDIA, of);
  a->media = done;
  return goes(a, source, animated ? "animated" : NULL, again ? "again" : NULL, side);
}
ChatTicket chat_media_to(ChatEngine *e, const char *source, const char *path, void (*got)(void *, uint64_t, uint64_t), ChatDone done, void *of) {
  Asked *a = asks(ASK_MEDIA_TO, of);
  a->done = done, a->got = got;
  return goes(a, source, path, NULL, 0);
}
ChatTicket chat_upload(ChatEngine *e, ChatGiven bytes, const char *kind, ChatDone done, void *of) {
  Asked *a = asks(ASK_UPLOAD, of);
  a->done = done, a->given = bytes;
  return goes(a, kind, NULL, NULL, 0);
}
ChatTicket chat_send_file(ChatEngine *e, const char *json, ChatGiven bytes, ChatGiven thumbnail, ChatDone done, void *of) {
  Asked *a = asks(ASK_FILE, of);
  a->done = done, a->given = bytes, a->more = thumbnail;
  return goes(a, json, NULL, NULL, 0);
}
void chat_shrink_with(uint8_t *(*shrink)(const uint8_t *, size_t, size_t *)) {}
void chat_fetch_pictures(int allowed) {}
JS_CALL(blurhash) int js_blurhash(const uint8_t *rgba, uint32_t w, uint32_t h, char *out);
bool chat_blurhash(const uint8_t *rgba, uint32_t w, uint32_t h, char out[static 128]) { return false; }
