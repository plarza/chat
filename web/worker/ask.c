// The engine as its worker asks it (../core.ts): every question is a number, and what it answers comes back under that. Whatever is asked is done on a
// thread of its own, as none of it may wait where Chrome calls from.
#include "../../core/include/chat_engine.h"
#include "../../.deps/protocol/c/base/task.h"

enum { DISCOVER, OAUTH, OAUTH_DONE, OAUTH_STOP, PASSWORD, OPEN, CLOSE, LOGOUT, CALL, LIST, PREVIEW, WATCH, NEXT, WATCH_END, MEDIA, UPLOAD, FILE_, WAKE };
// `length` below 0: no bytes. `status` below 0: it went well.
JS_CALL(told) void js_told(uint32_t ticket, const void *bytes, int length, const char *kind, const char *message, const char *code, const char *body, int status, int network, int cancelled);

typedef struct { uint32_t ticket; int what; char *text[4]; double number; void *of, *bytes, *more; uint32_t length, more_length; } Asked;

static void told_all(uint32_t ticket, const ChatProblem *p, const void *bytes, int length, const char *kind) {
  if (p) js_told(ticket, NULL, -1, NULL, p->message, p->code, p->body, p->status, p->network, p->cancelled);
  else js_told(ticket, bytes, length, kind, NULL, NULL, NULL, -1, 0, 0);
}
static void told(void *of, const ChatProblem *p, ChatBytes *b) { told_all((uint32_t)(uintptr_t)of, p, b ? chat_bytes_at(b) : NULL, b ? (int)chat_bytes_length(b) : -1, NULL), chat_bytes_drop(b); }
static void told_media(void *of, const ChatProblem *p, ChatBytes *b, const char *kind) { told_all((uint32_t)(uintptr_t)of, p, b ? chat_bytes_at(b) : NULL, b ? (int)chat_bytes_length(b) : -1, kind), chat_bytes_drop(b); }
static void told_open(void *of, const ChatProblem *p, ChatEngine *e) {
  AzaBuf b = {0};
  if (e) aza_add_format(&b, "%u\n%s\n%s\n%s", (uint32_t)(uintptr_t)e, chat_user(e), chat_device(e), chat_homeserver(e));
  told_all((uint32_t)(uintptr_t)of, p, b.at, (int)b.length, NULL), aza_free(&b);
}

static void asks(void *of) {
  Asked *a = of;
  void *t = (void *)(uintptr_t)a->ticket;
  char **s = a->text;
  ChatEngine *e = a->of;
  ChatGiven bytes = {a->bytes, a->length, free, a->bytes}, more = {a->more, a->more_length, free, a->more};
  switch (a->what) {
  case DISCOVER: chat_discover(s[0], told, t); break;
  case OAUTH: chat_oauth_start(s[0], s[1], s[2], told, t); break;
  case OAUTH_DONE: chat_oauth_finish(s[0], told, t); break;
  case OAUTH_STOP: chat_oauth_abort(); break;
  case PASSWORD: chat_password(s[0], s[1], s[2], told, t); break;
  case OPEN: {
    uint8_t key[32] = {0};
    for (int i = 0; s[1] && i < 32 && strlen(s[1]) == 64; i++) { char two[3] = {s[1][2 * i], s[1][2 * i + 1]}; key[i] = (uint8_t)strtoul(two, NULL, 16); }
    chat_open(s[0], key, true, told_open, t), aza_wipe(key, sizeof key);
    break;
  }
  case CLOSE: chat_close(e, told, t); break;
  case LOGOUT: chat_logout(e, s[0], told, t); break;
  case CALL: chat_call(e, s[0], s[1], told, t); break;
  case LIST: chat_list(e, s[0], s[1], told, t); break;
  case PREVIEW: { ChatBytes *b = chat_preview(e, s[0]); told(t, NULL, b); break; }
  case WATCH: { AzaBuf b = {0}; aza_add_format(&b, "%u", (uint32_t)(uintptr_t)chat_watch(e, s[0])), told_all(a->ticket, NULL, b.at, (int)b.length, NULL), aza_free(&b); break; }
  case NEXT: chat_next(a->of, told, t); break;
  case WATCH_END: chat_watch_end(a->of); break;
  case MEDIA: chat_media(e, s[0], (uint32_t)a->number, s[1] && *s[1], s[2] && *s[2], told_media, t); break;
  case UPLOAD: chat_upload(e, bytes, s[0], told, t), a->bytes = NULL; break;
  case FILE_: chat_send_file(e, s[0], bytes, a->more ? more : (ChatGiven){0}, told, t), a->bytes = a->more = NULL; break;
  case WAKE: chat_wake(e); break;
  }
  for (int i = 0; i < 4; i++) if (s[i]) aza_wipe(s[i], strlen(s[i])), free(s[i]);
  free(a->bytes), free(a->more), free(a);
}
// What is given is from web_alloc, and C's from now on.
__attribute__((export_name("web_ask"))) void web_ask(uint32_t ticket, int what, void *of, char *one, char *two, char *three, char *four, double number, void *bytes, uint32_t length, void *more, uint32_t more_length) {
  static AzaPool *own;
  if (!own) own = aza_pool_new("asked", 1);                   // one after another, as they came
  Asked *a = AZA_NEW(Asked);
  *a = (Asked){ticket, what, {one, two, three, four}, number, of, bytes, more, length, more_length};
  aza_run(own, asks, a);
}
__attribute__((export_name("web_alloc"))) void *web_alloc(uint32_t n) { return aza_alloc(n ? n : 1); }
__attribute__((export_name("web_free"))) void web_free(void *at) { free(at); }
__attribute__((export_name("web_blurhash"))) int web_blurhash(const uint8_t *rgba, uint32_t w, uint32_t h, char *out) { return chat_blurhash(rgba, w, h, out); }
