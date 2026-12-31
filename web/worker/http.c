// http.h by Chrome's fetch: the thread that asks waits for each piece, and takes it itself.
#include "../../.deps/protocol/c/base/http.h"

typedef struct { int32_t status; double length; char *headers; } Began;   // headers: name, 0, value, 0, …, 0; from malloc
enum { NONE = -1, ENDED = 0 };
// Until its answer begins. 1, or 0: it never does. `sent`: whether web_sent is to hear how much has gone.
JS_CALL(http_ask) int js_ask(uint32_t call, const char *method, const char *url, const char *headers, const void *body, uint32_t length, uint32_t quiet, uint32_t answer, int keeps, int sent, Began *out);
JS_CALL(http_next) int js_next(uint32_t call, uint8_t **piece);   // how long the next piece is, from malloc; ENDED, or NONE: it was broken off
JS_CALL(http_stop) void js_stop(uint32_t call);
JS_CALL(http_over) void js_over(uint32_t call);

struct AzaHttp { int unused; };
AzaHttp *aza_http_new(const char *agent) { return AZA_NEW(AzaHttp); }
void aza_http_free(AzaHttp *http) { free(http); }

typedef struct Call { struct Call *next; uint32_t is; const AzaAsk *ask; } Call;
static Call *calls;
static void stops(void *of) { js_stop(((Call *)of)->is); }
typedef struct { uint32_t is; int64_t so_far; } Gone;
static void sent(void *of) {
  Gone *g = of;
  for (Call *c = calls; c; c = c->next) if (c->is == g->is) { c->ask->sent(c->ask->context, g->so_far); break; }
  free(g);
}
__attribute__((export_name("web_sent"))) void web_sent(uint32_t call, double so_far) {
  static AzaPool *own;
  if (!own) own = aza_pool_new("sent", 1);
  Gone *g = AZA_NEW(Gone);
  *g = (Gone){call, (int64_t)so_far}, aza_run(own, sent, g);
}

__attribute__((noinline)) static int asks(const Call *c, const char *method, const char *headers, Began *b) {
  const AzaAsk *a = c->ask;
  int did;
  WEB_WAITS(did = js_ask(c->is, method, a->url, headers, a->body.at, (uint32_t)a->body.length, a->quiet_ms ? a->quiet_ms : 65536, a->answer_ms, a->keep_redirects, a->sent != NULL, b));
  return did;
}
__attribute__((noinline)) static int next(const Call *c, uint8_t **piece) { int n; WEB_WAITS(n = js_next(c->is, piece)); return n; }

bool aza_http(AzaHttp *http, const AzaAsk *ask, AzaAnswer *answer, AzaError *error) {
  static uint32_t numbers;
  *answer = (AzaAnswer){.length = -1};
  if (aza_cancelled(ask->cancel)) return aza_fail(error, AZA_CANCELLED, "Cancelled");
  AzaBuf headers = {0};
  for (size_t i = 0; i < ask->header_count; i++) aza_add_format(&headers, "%s\n%s\n", ask->headers[i].name, ask->headers[i].value);
  Call call = {.next = calls, .is = ++numbers, .ask = ask};
  calls = &call;
  AzaStop stop = {.stop = stops, .context = &call};
  if (ask->cancel) aza_on_cancel(ask->cancel, &stop);
  Began b = {.length = -1};
  bool good = asks(&call, ask->method ? ask->method : ask->body.at ? "POST" : "GET", headers.at ? headers.at : "", &b);
  if (good) {
    answer->status = b.status, answer->length = (int64_t)b.length;
    AZA_LIST(AzaHeader) all = {0};
    for (const char *at = b.headers; at && *at;) {
      const char *name = aza_put_text(&answer->arena, aza_str(at)), *value = aza_put_text(&answer->arena, aza_str(at += strlen(at) + 1));
      at += strlen(at) + 1;
      AZA_PUSH(&all, ((AzaHeader){name, value}));
    }
    answer->headers = AZA_PUTS(&answer->arena, AzaHeader, all.count ? all.count : 1), answer->header_count = all.count;
    if (all.count) memcpy(answer->headers, all.items, all.count * sizeof *all.items);
    free(all.items), free(b.headers);
    bool pieces = ask->piece && answer->status >= 200 && answer->status < 300, goes = !pieces || !ask->begin || ask->begin(ask->context, answer->status, answer->length);
    int n = ENDED;
    for (uint8_t *piece; goes && (n = next(&call, &piece)) > 0;) {
      if (pieces) goes = ask->piece(ask->context, aza_bytes(piece, (size_t)n));
      else aza_add(&answer->body, aza_bytes(piece, (size_t)n));
      free(piece);
    }
    good = n != NONE;
  }
  if (ask->cancel) aza_uncancel(ask->cancel, &stop);
  js_over(call.is);
  for (Call **at = &calls; *at; at = &(*at)->next) if (*at == &call) { *at = call.next; break; }
  aza_free(&headers);
  if (good) return true;
  return aza_cancelled(ask->cancel) ? aza_fail(error, AZA_CANCELLED, "Cancelled") : aza_fail(error, AZA_NO_NETWORK, "No connection");
}
bool aza_http_good(AzaHttp *http, const AzaAsk *ask, AzaAnswer *answer, AzaError *error) {
  if (!aza_http(http, ask, answer, error)) return false;
  if (answer->status >= 200 && answer->status < 300) return true;
  if (error && error->problem == AZA_OK) error->status = answer->status;
  return aza_fail(error, AZA_REFUSED, "the server answered %d", answer->status);
}
const char *aza_header(const AzaAnswer *answer, const char *name) {
  for (size_t i = 0; i < answer->header_count; i++) if (!strcmp(answer->headers[i].name, name)) return answer->headers[i].value;
  return NULL;
}
void aza_answer_free(AzaAnswer *answer) { aza_free(&answer->body), aza_arena_free(&answer->arena), *answer = (AzaAnswer){.length = -1}; }

void aza_add_pair(AzaBuf *buf, const char *name, AzaStr value) {
  if (buf->length) aza_add_byte(buf, '&');
  aza_add_url(buf, aza_str(name)), aza_add_byte(buf, '='), aza_add_url(buf, value);
}
