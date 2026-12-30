// The conversation (core/talk.c, pages.c, lines.c, items.c, send.c, draft.c, links.c) on a small engine of its own behind chat_engine.h. tests/talk_core_test.sh runs it.
//
//   talk_core_test            all checks
//   talk_core_test N check S  one of them, with N updates and another chance
//   talk_core_test bench      what the brief asks to be measured, on a million messages of five years
#ifdef TEST_TALK
#define Rect MacRect                                          // the system has one of its own
#include <CoreFoundation/CoreFoundation.h>
#undef Rect
#include "talk.h"
#include "attach.h"
#include "feel.h"
#include "media.h"
#include <assert.h>
#include <fcntl.h>
#include <malloc/malloc.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

#define CHECK(x) ((x) ? (void)0 : (fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x), abort()))
static double now_us(void) { return (double)clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1000; }
static uint64_t seed = 88172645463325252ull;
static uint32_t rnd(uint32_t n) { seed ^= seed << 13, seed ^= seed >> 7, seed ^= seed << 17; return (uint32_t)(seed >> 20) % n; }

// ==== rows, written ================================================================================

typedef struct { uint32_t columns; AzaBuf kinds, cells, text, blobs; } Out;
static void cell(Out *o, uint8_t kind, uint64_t v) { aza_add_byte(&o->kinds, kind), aza_add(&o->cells, aza_bytes(&v, 8)); }
static void put_i(Out *o, int64_t n) { cell(o, 1, (uint64_t)n); }
static void put_r(Out *o, double n) { uint64_t v; memcpy(&v, &n, 8); cell(o, 2, v); }
static void put_n(Out *o, int n) { while (n--) cell(o, 0, 0); }
static void put_s(Out *o, const char *s) {
  if (!s) return put_n(o, 1);
  cell(o, 3, o->text.length | (uint64_t)strlen(s) << 32), aza_add_text(&o->text, s);
}
static void put_b(Out *o, AzaStr b) { cell(o, 4, o->blobs.length | (uint64_t)b.length << 32), aza_add(&o->blobs, b); }
static AzaBuf out_done(Out *o) {
  AzaBuf b = {};
  size_t cells = o->kinds.length, at = 24 + ((cells + 7) & ~7ull);
  uint32_t head[6] = {(uint32_t)(cells / o->columns), o->columns, (uint32_t)(at + cells * 8), (uint32_t)(at + cells * 8 + o->text.length), (uint32_t)(at + cells * 8 + o->text.length + o->blobs.length), 0};
  aza_add(&b, aza_bytes(head, sizeof head)), aza_add(&b, aza_all(&o->kinds));
  while (b.length < at) aza_add_byte(&b, 0);
  aza_add(&b, aza_all(&o->cells)), aza_add(&b, aza_all(&o->text)), aza_add(&b, aza_all(&o->blobs));
  aza_free(&o->kinds), aza_free(&o->cells), aza_free(&o->text), aza_free(&o->blobs);
  return b;
}
static void put_list(Out *o, Out *in) {
  AzaBuf b = out_done(in);
  put_b(o, aza_all(&b));
  aza_free(&b);
}

struct ChatBytes { _Atomic int holds; AzaBuf b; };
const void *chat_bytes_at(const ChatBytes *b) { return b->b.at; }
size_t chat_bytes_length(const ChatBytes *b) { return b->b.length; }
ChatBytes *chat_bytes_hold(ChatBytes *b) { b->holds++; return b; }
void chat_bytes_drop(ChatBytes *b) { if (b && !--b->holds) aza_free(&b->b), free(b); }

typedef struct { ChatBytes *b; uint64_t count; } Update;
typedef struct { uint32_t kind, a, b, c; } Step;
static Update update_new(bool first) {
  Update u = {AZA_NEW(ChatBytes), 0};
  u.b->holds = 1;
  uint64_t head[2] = {first, 0};
  aza_add(&u.b->b, aza_bytes(head, 16));
  return u;
}
static void update_put(Update *u, uint32_t view, const Step *steps, uint32_t n, Out *rows) {
  AzaBuf r = out_done(rows), *b = &u->b->b;
  uint32_t head[2] = {view, 0}, sizes[2] = {n, (uint32_t)r.length};
  uint64_t none[2] = {};
  aza_add(b, aza_bytes(head, 8)), aza_add(b, aza_bytes(none, 16)), aza_add(b, aza_bytes(sizes, 8)), aza_add(b, aza_bytes(steps, n * sizeof *steps)), aza_add(b, aza_all(&r));
  while (b->length & 7) aza_add_byte(b, 0);
  aza_free(&r);
  u->count++;
  memcpy(b->at + 8, &u->count, 8);
}

// ==== the world ====================================================================================

#define ROOM "!talk:example.org"
#define ME "@jules:example.org"
static const char *const people[4] = {ME, "@mira:example.org", "@ada:example.org", "@bo:example.org"};
static const char *const names[4] = {"Jules", "Mira", "Ada", "Bo"};
typedef struct {
  int64_t at;
  uint8_t kind, who, reacted;                                 // kind: a Said
  bool deleted, update, thread;
  uint32_t version;
  char *text, *txn, *local;                                   // text NULL: made of its number
  int state;                                                  // -1: the server's; 0: going, 1: failed, 3: sent
  int64_t bytes;
} Msg;
static struct {
  pthread_mutex_t lock;
  pthread_cond_t moved;
  Msg *all;
  uint32_t count, room;
  Msg echoes[256];
  uint32_t echo_count;
  int64_t read, readers[4];                                   // whose receipt is where; -1
  bool typing;
  bool held;                                                  // nothing that is asked is answered
  bool no_txn;                                                // the server's copies come without the transaction
  char *fail;
  double *tall;
  AzaBuf did;
} W = {.lock = PTHREAD_MUTEX_INITIALIZER, .moved = PTHREAD_COND_INITIALIZER};

static Msg *msg_new(uint8_t who, uint8_t kind, int64_t at) {
  if (W.count == W.room) W.all = aza_grow(W.all, (size_t)(W.room = W.room ? W.room * 2 : 1024) * sizeof *W.all);
  W.all[W.count] = (Msg){.at = at, .kind = kind, .who = who, .state = -1};
  return W.all + W.count++;
}
static void world_until(uint32_t n, int64_t until) {           // five years, whatever n
  for (uint32_t i = 0; i < W.count; i++) free(W.all[i].text), free(W.all[i].txn), free(W.all[i].local);
  for (uint32_t i = 0; i < W.echo_count; i++) free(W.echoes[i].text), free(W.echoes[i].txn), free(W.echoes[i].local);
  W.count = W.echo_count = 0;
  int64_t span = 5ll * 365 * 86400 * 1000, from = until - span;
  for (uint32_t i = 0; i < n; i++) {
    uint32_t h = (uint32_t)mixed(i + 1, 77);
    // Talked in bursts: eight in a few minutes, then nothing for long.
    int64_t at = from + span / n * (i & ~7u) + (i & 7) * (h % 3 ? 20000 : 100000 < span / n ? 100000 : span / n);
    Msg *m = msg_new((h >> 8) % 7 < 4 ? (h >> 8) % 7 % 4 : (i >> 2) & 3, h % 11 == 0 ? SAID_IMAGE : h % 23 == 0 ? SAID_EVENT : SAID_TEXT, at);
    m->update = m->kind == SAID_EVENT && h & 4096;
  }
  W.read = -1, W.typing = W.no_txn = W.held = false;          // whatever another check left
  for (int i = 0; i < 4; i++) W.readers[i] = -1;
  aza_clear(&W.did);
}
static void world(uint32_t n) { world_until(n, aza_now_ms()); }
static void words_of(const Msg *m, uint32_t i, char out[256]) {
  if (m->text) snprintf(out, 256, "%s", m->text);
  else snprintf(out, 256, m->kind == SAID_EVENT ? "change %u" : "message %u says something of a usual length, and then a little more", i);
}
static void row_put(Out *o, const Msg *m, uint32_t i, bool echo) {
  char id[128], event[32], text[256];
  snprintf(event, sizeof event, "$e%u", i);
  if (m->txn) snprintf(id, sizeof id, "txn:%s", m->txn); else snprintf(id, sizeof id, "%s", event);
  words_of(m, i, text);
  uint8_t kind = m->deleted ? SAID_DELETED : m->kind;
  put_s(o, id), put_i(o, 0), put_i(o, m->at);
  put_i(o, (!m->who) | (m->version && !m->deleted ? 2 : 0) | (!m->who ? 4 : 0) | (echo ? 0 : 8) | (m->state >= 0 ? 32 : 0) | (m->update ? 128 : 0));
  put_s(o, echo && m->state != 3 ? NULL : event), put_s(o, m->txn), put_s(o, people[m->who]), put_s(o, names[m->who]), put_s(o, NULL);
  put_i(o, kind), put_s(o, kind == SAID_IMAGE ? NULL : kind == SAID_DELETED ? NULL : text), put_s(o, NULL);
  if (kind == SAID_IMAGE) {
    char source[128];
    if (m->local) snprintf(source, sizeof source, "{\"local\":\"%s\"}", m->local);
    else snprintf(source, sizeof source, "{\"url\":\"mxc://example.org/%u\"}", i);
    put_s(o, "photo.avif"), put_s(o, source), put_n(o, 1), put_s(o, "image/avif"), put_i(o, m->bytes ? m->bytes : 1000), put_i(o, 640), put_i(o, 480), put_n(o, 2);
  } else put_n(o, 9);
  put_n(o, 2);
  if (m->reacted) {
    Out in = {.columns = 3};
    put_s(&in, "👍"), put_i(&in, m->reacted & 1), put_s(&in, m->reacted & 1 ? ME "\n@mira:example.org" : "@mira:example.org");
    put_list(o, &in);
  } else put_n(o, 1);
  Out read = {.columns = 2};
  for (int r = 1; r < 4 && !echo; r++) if (W.readers[r] == i && m->who != r) put_s(&read, people[r]), put_i(&read, m->at + r);
  if (read.kinds.length) put_list(o, &read); else put_n(o, 1);
  put_n(o, 2);
  if (m->thread) put_i(o, 3); else put_n(o, 1);
  put_n(o, 1);
  if (m->state >= 0) put_i(o, m->state); else put_n(o, 1);
  put_n(o, 4);
}

// ==== the engine ===================================================================================

typedef struct Asked { struct Asked *next; char *method, *json; ChatOpened opened; ChatDone done; void *of; bool list; ChatGiven bytes; } Asked;
struct ChatWatch {
  struct ChatWatch *next;
  char *topic;
  ChatDone done;
  void *of;
  bool ended, first;
  // of a timeline, what it said last
  char **ids;
  uint64_t *marks;
  uint32_t count;
  int64_t from, about_from;
  uint64_t about;
  bool typing;
  AZA_LIST(int64_t) pages;
};
struct ChatEngine { bool open; };
static struct ChatEngine it;
static Asked *asked, **asked_end = &asked;
static ChatWatch *watches;
static bool stopping;
static _Atomic uint64_t moves;                               // whatever it says or answers
static pthread_t runs;

static void page_moved(uint32_t i) {
  for (ChatWatch *w = watches; w; w = w->next) if (!strncmp(w->topic, "pages:", 6)) AZA_PUSH(&w->pages, (int64_t)(i >> 8));
}
typedef struct { char *id; uint64_t mark; const Msg *m; uint32_t i; int kind; } Shown;
static void rows_of(Out *o, const Shown *s) {
  if (!s->kind) return row_put(o, s->m, s->i, s->m >= W.echoes && s->m < W.echoes + 256);
  put_s(o, s->id), put_i(o, s->kind), put_i(o, s->kind == 1 ? day_starts(s->m->at) : 0), put_n(o, 31);
}
static ChatBytes *timeline_next(ChatWatch *w) {
  AZA_LIST(Shown) now = {};
  int64_t day = -1;
  uint32_t from = (uint32_t)w->from << 8;
  bool theirs = false;
  for (uint32_t i = W.read >= from ? (uint32_t)W.read + 1 : W.count; i < W.count && !theirs; i++) theirs = W.all[i].who != 0;
  for (uint32_t k = from; k < W.count + W.echo_count; k++) {
    const Msg *m = k < W.count ? W.all + k : W.echoes + (k - W.count);
    char id[128];
    if (day_starts(m->at) != day) {
      day = day_starts(m->at);
      snprintf(id, sizeof id, "day:%lld:%zu", (long long)day, now.count);
      AZA_PUSH(&now, ((Shown){strdup(id), 0, m, k, 1}));
    }
    if (m->txn) snprintf(id, sizeof id, "txn:%s", m->txn); else snprintf(id, sizeof id, "$e%u", k);
    uint64_t mark = mixed(mixed(m->version, m->reacted), (uint64_t)m->deleted | (uint64_t)(m->state + 2) << 1 | (uint64_t)m->thread << 8 | (uint64_t)(k < W.count) << 9);
    for (int r = 1; r < 4; r++) if (W.readers[r] == k) mark = mixed(mark, (uint64_t)r);
    AZA_PUSH(&now, ((Shown){strdup(id), mark, m, k, 0}));
    if (theirs && W.read == k) AZA_PUSH(&now, ((Shown){strdup("readMarker"), 0, m, k, 2}));
  }
  uint32_t n = (uint32_t)now.count, before = 0, after = 0;
  while (!w->first && before < n && before < w->count && !strcmp(now.items[before].id, w->ids[before])) before++;
  while (!w->first && after < n - before && after < w->count - before && !strcmp(now.items[n - 1 - after].id, w->ids[w->count - 1 - after])) after++;
  Out rows = {.columns = 34};
  AZA_LIST(Step) steps = {};
  uint32_t row = 0;
  if (w->first) {
    AZA_PUSH(&steps, ((Step){0, 0, 0, n}));
    for (uint32_t i = 0; i < n; i++) rows_of(&rows, now.items + i);
  } else {
    if (w->count > before + after) AZA_PUSH(&steps, ((Step){1, before, 0, w->count - before - after}));
    if (n > before + after) AZA_PUSH(&steps, ((Step){3, before, 0, n - before - after}));
    for (uint32_t i = before; i < n - after; i++) rows_of(&rows, now.items + i), row++;
    for (uint32_t i = 0; i < n; i++) {
      if (i >= before && i < n - after) continue;
      uint32_t old = i < before ? i : w->count - (n - i);
      if (now.items[i].mark == w->marks[old]) continue;
      AZA_PUSH(&steps, ((Step){4, i, row++, 1}));
      rows_of(&rows, now.items + i);
    }
  }
  uint64_t about = mixed((uint64_t)W.read + 5, (uint64_t)w->from + 1);
  ChatBytes *out = NULL;
  if (steps.count || about != w->about) {
    Update u = update_new(w->first);
    if (steps.count) update_put(&u, 0, steps.items, (uint32_t)steps.count, &rows);
    if (about != w->about) {
      Out a = {.columns = 4};
      char read[32];
      snprintf(read, sizeof read, "$e%lld", (long long)W.read);
      put_i(&a, 0), put_s(&a, W.read < 0 ? NULL : read), put_i(&a, w->from), put_i(&a, 1);
      update_put(&u, 1, &(Step){0, 0, 0, 1}, 1, &a);
    }
    w->about = about, w->first = false;
    out = u.b;
  }
  if (!steps.count) { AzaBuf b = out_done(&rows); aza_free(&b); }
  for (uint32_t i = 0; i < w->count; i++) free(w->ids[i]);
  w->ids = aza_grow(w->ids, (n + 1) * sizeof *w->ids), w->marks = aza_grow(w->marks, (n + 1) * sizeof *w->marks), w->count = n;
  for (uint32_t i = 0; i < n; i++) w->ids[i] = now.items[i].id, w->marks[i] = now.items[i].mark;
  free(now.items), free(steps.items);
  return out;
}
static ChatBytes *watch_next(ChatWatch *w) {
  if (!strncmp(w->topic, "timeline:", 9)) return timeline_next(w);
  if (!strncmp(w->topic, "pages:", 6) && w->pages.count) {
    Update u = update_new(w->first);
    Out o = {.columns = 1};
    for (size_t i = 0; i < w->pages.count; i++) put_i(&o, w->pages.items[i]);
    update_put(&u, 0, &(Step){0, 0, 0, (uint32_t)w->pages.count}, 1, &o);
    w->pages.count = 0, w->first = false;
    return u.b;
  }
  if (!strncmp(w->topic, "typing:", 7) && (w->first || w->typing != W.typing)) {
    Update u = update_new(w->first);
    Out o = {.columns = 1};
    put_s(&o, W.typing ? "[\"@mira:example.org\",\"" ME "\"]" : "[]");
    update_put(&u, 0, &(Step){0, 0, 0, 1}, 1, &o);
    w->typing = W.typing, w->first = false;
    return u.b;
  }
  return NULL;
}

static uint32_t number_of(const char *event) { uint32_t i = UINT32_MAX; if (event) sscanf(event, "$e%u", &i); return i < W.count ? i : UINT32_MAX; }
static uint32_t item_of(AzaStr id) {                          // of the server's; else UINT32_MAX
  for (uint32_t i = W.count; aza_starts(id, AZA_STR("txn:")) && i--;) if (W.all[i].txn && aza_same(aza_from(id, 4), aza_str(W.all[i].txn))) return i;
  return number_of(id.at);
}
static char *does(Asked *a, const char **problem) {           // with W.lock
  AzaArena arena = {};
  if (!strcmp(a->method, "")) return NULL;                    // opened, closed
  const AzaJson *j = *a->json ? aza_json_read(&arena, aza_str(a->json), NULL) : NULL;
  AzaStr id = aza_json_str(aza_json_get(j, "itemId"));
  char *out = NULL;
  aza_add_format(&W.did, "%s %s\n", a->method, a->json);
  CHECK(!*a->json || j);
  if (W.fail && (!strcmp(a->method, "send") || !strcmp(a->method, "file"))) *problem = W.fail, W.fail = NULL;
  else if (!strcmp(a->method, "send") || !strcmp(a->method, "sendSticker") || !strcmp(a->method, "file")) {
    bool file = !strcmp(a->method, "file"), sticker = !strcmp(a->method, "sendSticker");
    char txn[64];
    static int next;
    snprintf(txn, sizeof txn, "c%d-of-the-engine", next++);
    AzaStr body = aza_json_str(aza_json_get(j, file ? "caption" : "body")), given = aza_json_str(aza_json_get(j, "transactionId"));
    CHECK(W.echo_count < 256 && (file || given.length >= 16));
    W.echoes[W.echo_count++] = (Msg){.at = aza_now_ms(), .kind = file ? SAID_IMAGE : sticker ? SAID_TEXT : SAID_TEXT, .text = aza_text(body.at ? body : AZA_STR("")), .txn = file ? strdup(txn) : aza_text(given),
                                     .local = file ? aza_text(aza_json_str(aza_json_get(j, "localId"))) : NULL};
  } else if (!strcmp(a->method, "redact")) {
    bool echo = false;
    for (uint32_t i = 0; i < W.echo_count && !echo; i++) if (aza_starts(id, AZA_STR("txn:")) && aza_same(aza_from(id, 4), aza_str(W.echoes[i].txn))) {
      free(W.echoes[i].text), free(W.echoes[i].txn), free(W.echoes[i].local);
      memmove(W.echoes + i, W.echoes + i + 1, (--W.echo_count - i) * sizeof *W.echoes);
      echo = true;
    }
    uint32_t i = echo ? UINT32_MAX : item_of(id);
    if (i != UINT32_MAX) W.all[i].deleted = true, W.all[i].version++, page_moved(i);
  } else if (!strcmp(a->method, "react")) {
    uint32_t i = item_of(id);
    if (i != UINT32_MAX) W.all[i].reacted ^= 1, W.all[i].version += 0, page_moved(i);
  } else if (!strcmp(a->method, "markRead")) W.read = W.count - 1;
  else if (!strcmp(a->method, "isBridged")) out = strdup("false");
  else if (!strcmp(a->method, "api")) {
    AzaStr path = aza_json_str(aza_json_get(j, "path"));
    out = strdup(aza_find(path, AZA_STR("preview_url")) >= 0 ? "{\"og:title\":\"A page\",\"og:image:width\":\"640\",\"og:image:height\":480,\"og:image\":\"mxc://a/b\"}" : "{\"m.upload.size\":1048576}");
  }
  aza_arena_free(&arena);
  return out;
}
static ChatBytes *members_now(void) {
  Update u = update_new(true);
  Out o = {.columns = 5};
  for (int i = 0; i < 4; i++) put_s(&o, people[i]), put_s(&o, names[i]), put_s(&o, i ? "mxc://example.org/face" : NULL), put_s(&o, "join"), put_i(&o, 0);
  update_put(&u, 0, &(Step){0, 0, 0, 4}, 1, &o);
  return u.b;
}
static void *engine_runs(void *none) {
  pthread_mutex_lock(&W.lock);
  while (!stopping) {
    if (asked && !W.held) {
      Asked *a = asked;
      if (!(asked = a->next)) asked_end = &asked;
      const char *problem = NULL;
      char *out = a->list ? NULL : does(a, &problem);
      ChatBytes *b = a->list ? members_now() : NULL;
      if (out) b = AZA_NEW(ChatBytes), b->holds = 1, aza_add_text(&b->b, out);
      pthread_mutex_unlock(&W.lock);
      moves++;
      if (a->bytes.free) a->bytes.free(a->bytes.of);
      if (a->opened) a->opened(a->of, NULL, &it);
      if (a->done) a->done(a->of, problem ? &(ChatProblem){.message = problem} : NULL, b); else chat_bytes_drop(b);
      free(out), free(a->method), free(a->json), free(a);
      pthread_mutex_lock(&W.lock);
      continue;
    }
    bool any = false;
    for (ChatWatch **at = &watches; *at && !any;) {
      ChatWatch *w = *at;
      ChatDone done = w->done;
      void *of = w->of;
      if (w->ended) {
        *at = w->next;
        pthread_mutex_unlock(&W.lock);
        if (done) done(of, NULL, NULL);
        pthread_mutex_lock(&W.lock);
        for (uint32_t i = 0; i < w->count; i++) free(w->ids[i]);
        free(w->ids), free(w->marks), free(w->topic), free(w->pages.items), free(w);
        any = true;
        break;
      }
      ChatBytes *b = done ? watch_next(w) : NULL;
      if (b) {
        w->done = NULL, any = true, moves++;
        pthread_mutex_unlock(&W.lock);
        done(of, NULL, b);
        pthread_mutex_lock(&W.lock);
        break;
      }
      at = &w->next;
    }
    if (!any) pthread_cond_wait(&W.moved, &W.lock);
  }
  pthread_mutex_unlock(&W.lock);
  return NULL;
}
static void moved(void) { pthread_cond_signal(&W.moved); }

static void put_ask(const char *method, const char *json, bool list, ChatGiven bytes, ChatOpened opened, ChatDone done, void *of) {
  Asked *a = AZA_NEW(Asked);
  *a = (Asked){.method = strdup(method), .json = strdup(json ? json : ""), .opened = opened, .done = done, .of = of, .list = list, .bytes = bytes};
  pthread_mutex_lock(&W.lock);
  *asked_end = a, asked_end = &a->next;
  moved();
  pthread_mutex_unlock(&W.lock);
}
void chat_cancel(ChatTicket t) {}
void chat_start(void) {}
void az_say_wrong(const char *text) {}
ChatTicket chat_media_to(ChatEngine *e, const char *source, const char *path, void (*got)(void *of, uint64_t so_far, uint64_t length), ChatDone done, void *of) { return 0; }
ChatTicket chat_delete_stores(const char *folder, ChatDone done, void *of) { return 0; }
ChatTicket chat_media(ChatEngine *e, const char *source, uint32_t side, bool animated, bool again, ChatMedia done, void *of) { return 0; }
ChatTicket chat_upload(ChatEngine *e, ChatGiven bytes, const char *kind, ChatDone done, void *of) { return 0; }
void chat_open(const char *folder, const uint8_t key[32], bool sync, ChatOpened done, void *of) { put_ask("", NULL, false, (ChatGiven){}, done, NULL, of); }
const char *chat_user(const ChatEngine *e) { return ME; }
void chat_wake(ChatEngine *e) {}
void chat_close(ChatEngine *e, ChatDone done, void *of) {
  pthread_mutex_lock(&W.lock);
  for (ChatWatch *w = watches; w; w = w->next) w->ended = true;
  moved();
  pthread_mutex_unlock(&W.lock);
  put_ask("", NULL, false, (ChatGiven){}, NULL, done, of);
}
void chat_logout(ChatEngine *e, const char *folder, ChatDone done, void *of) { chat_close(e, done, of); }
ChatTicket chat_call(ChatEngine *e, const char *method, const char *json, ChatDone done, void *of) { return put_ask(method, json, false, (ChatGiven){}, NULL, done, of), 1; }
ChatTicket chat_list(ChatEngine *e, const char *method, const char *json, ChatDone done, void *of) { return put_ask(method, json, true, (ChatGiven){}, NULL, done, of), 1; }
ChatTicket chat_send_file(ChatEngine *e, const char *json, ChatGiven bytes, ChatGiven small, ChatDone done, void *of) { return put_ask("file", json, false, bytes, NULL, done, of), 1; }
ChatWatch *chat_watch(ChatEngine *e, const char *topic) {
  ChatWatch *w = AZA_NEW(ChatWatch);
  w->topic = strdup(topic), w->first = true;
  pthread_mutex_lock(&W.lock);
  w->from = W.count > 128 ? (W.count - 128) >> 8 : 0;         // where what is live begins stays while it is open
  w->next = watches, watches = w;
  pthread_mutex_unlock(&W.lock);
  return w;
}
void chat_next(ChatWatch *w, ChatDone done, void *of) {
  pthread_mutex_lock(&W.lock);
  w->done = done, w->of = of;
  moved();
  pthread_mutex_unlock(&W.lock);
}
void chat_watch_end(ChatWatch *w) {
  pthread_mutex_lock(&W.lock);
  w->ended = true;
  moved();
  pthread_mutex_unlock(&W.lock);
}
ChatBytes *chat_page_table(ChatEngine *e, const char *room, int64_t below, const int64_t *only, size_t count) {
  pthread_mutex_lock(&W.lock);
  Update u = update_new(true);
  Out o = {.columns = 7};
  int64_t all = ((int64_t)W.count + 255) >> 8;
  uint32_t n = 0;
  for (int64_t k = 0; k < (only ? (int64_t)count : all); k++) {
    int64_t at = only ? only[k] : k;
    if (at >= below || at >= all || at < 0) continue;
    uint16_t shape[18] = {256};
    put_i(&o, at), put_i(&o, 1), put_i(&o, 256), put_i(&o, W.all[at << 8].at), put_b(&o, aza_bytes(shape, 36));
    if (W.tall && W.tall[at] > 0) put_r(&o, W.tall[at]), put_s(&o, "a look"); else put_n(&o, 2);
    n++;
  }
  update_put(&u, 0, &(Step){0, 0, 0, n}, 1, &o);
  pthread_mutex_unlock(&W.lock);
  return u.b;
}
static _Atomic int pages_read;
ChatBytes *chat_pages(ChatEngine *e, const char *room, const int64_t *at, size_t count) {
  pthread_mutex_lock(&W.lock);
  Update u = update_new(true);
  Out about = {.columns = 3};
  for (size_t k = 0; k < count; k++) {
    uint32_t from = (uint32_t)at[k] << 8, to = from + 256 < W.count ? from + 256 : W.count;
    Out o = {.columns = 34};
    if (from) row_put(&o, W.all + from - 1, from - 1, false);
    for (uint32_t i = from; i < to; i++) row_put(&o, W.all + i, i, false);
    if (to < W.count) row_put(&o, W.all + to, to, false);
    put_i(&about, at[k]), put_i(&about, from > 0), put_i(&about, to < W.count);
    update_put(&u, (uint32_t)k, &(Step){0, 0, 0, to - from + (from > 0) + (to < W.count)}, 1, &o);
    pages_read++;
  }
  update_put(&u, 100, &(Step){0, 0, 0, (uint32_t)count}, 1, &about);
  pthread_mutex_unlock(&W.lock);
  return u.b;
}
bool chat_find_page(ChatEngine *e, const char *room, const char *event, uint64_t ms, int64_t *page) {
  pthread_mutex_lock(&W.lock);
  uint32_t i = number_of(event);
  for (uint32_t k = 0; !event && k < W.count && W.all[k].at <= (int64_t)ms; k += 256) i = k;
  pthread_mutex_unlock(&W.lock);
  if (i == UINT32_MAX) return false;
  return *page = i >> 8, true;
}
void chat_measured(ChatEngine *e, const char *room, const char *look, const int64_t *at, const double *heights, size_t count) {
  pthread_mutex_lock(&W.lock);
  if (!W.tall) W.tall = AZA_ARRAY(double, 1 << 16);
  for (size_t i = 0; i < count; i++) W.tall[at[i]] = heights[i];
  pthread_mutex_unlock(&W.lock);
}

// ==== the rest of the app ==========================================================================

static pthread_mutex_t big;
static _Atomic int wakes;
void az_lock(void) { pthread_mutex_lock(&big); }
void az_unlock(void) { pthread_mutex_unlock(&big); }
void az_wake(void) { wakes++; }
void az_say(const char *text, const char *undo, void (*did)(void)) {}
void az_felt(AzFelt what) {}
void az_copy_text(char *out, size_t size, const char *s) { strlcpy(out, s, size); }
static You me = {.are = YOU_READY, .id = ME, .name = "Jules", .receipts = true, .typing = true};
const You *you(void) { return &me; }
static bool keeps;
bool you_keeps(void) { return keeps; }
static AZA_LIST(void *) at_end;
void when_open(void (*f)(void)) {}
void when_ended(void (*f)(void)) { AZA_PUSH(&at_end, (void *)f); }
static int busy_now;
void busy(int by) { busy_now += by; }
static int wrote;
void room_wrote(const char *id) { (void)id, wrote++; }
Prefs prefs = {.deleted = true, .updates = true};
static char *kept_json[2];
static int which(const char *name) { return !strcmp(name, "drafts") ? 0 : 1; }
const AzaJson *keep_json(AzaArena *arena, const char *name) { char *s = kept_json[which(name)]; return s ? aza_json_read(arena, aza_put_str(arena, aza_str(s)), NULL) : NULL; }
void keep_set_json(const char *name, const char *json) { free(kept_json[which(name)]); kept_json[which(name)] = json ? strdup(json) : NULL; }
static AzaPool *aside;
void run_aside(void (*work)(void *), void *of) { aza_run(aside, work, of); }
static void drops(void *of) { az_lock(); az_unlock(); aza_snap_drop(of); }
void let_go(const void *snap) { if (snap) aza_run(aside, drops, (void *)snap); }
char *json_text(const char *text) { AzaBuf b = {}; AzaJsonOut o = {.buf = &b}; aza_json_put_text(&o, text); return b.at; }
static Chat chat = {.id = ROOM, .name = "Talk"};
static uint64_t chats_turn = 1;
const Chat *room(const char *id) { return &chat; }
uint64_t rooms_turn(void) { return chats_turn; }
bool rooms_loaded(void) { return true; }
int rooms_sections(const char *space, Section out[4]) {
  static const Chat *one = &chat;
  out[0] = (Section){GROUP_RECENT, &one, 1};
  return 1;
}
const char *short_name(const char *user) { return "someone"; }
const char *emote_named(const char *room, const char *code, int length) { return length == 5 && !strncmp(code, "party", 5) ? "mxc://example.org/party" : NULL; }
const char *host_folder(void) { return getenv("TALK_TMP"); }

static int64_t photo_bytes = 9;
enum { AWAY = 1, LET_GO = 2 };                                // Attachment.small_w, here: attach_send is at it; and nobody else has it any more
static Attachment *photo(const char *id) {
  Attachment *a = AZA_NEW(Attachment);
  a->bytes = photo_bytes;
  a->kind = ATTACH_IMAGE, a->name = "photo.jpg", a->mime = "image/jpeg", a->w = 640, a->h = 480;
  snprintf(a->id, sizeof a->id, "%s", id);
  static char paths[64][32];
  static int n;
  snprintf(paths[n &= 63], 32, "attach:%s", id);
  a->preview = paths[n++];
  char *path = NULL;
  asprintf(&path, "%s/%s.jpg", host_folder(), id);
  aza_write_file(path, AZA_STR("a picture"), NULL);
  a->path = path;
  return a;
}
static _Atomic int freed;
void attach_free(Attachment *a) {
  if (a->small_w == AWAY) { a->small_w = LET_GO; return; }
  freed++, free((char *)a->path), free(a);
}
Attachment *attach_voice(const char *path, int64_t lasts, const uint8_t *wave, int count) { return NULL; }
double attach_made(const char *id) { return -1; }
void attach_file(const char *path, const char *name, bool movable, void (*done)(void *, Attachment *), void *of) {
  static int n;
  char id[40];
  snprintf(id, sizeof id, "back-%d", n++);
  done(of, aza_exists(path) ? photo(id) : NULL);
}
typedef struct { Attachment *a; char id[40]; char *caption; void (*gone)(void *, const char *); void *of; } Sent;
static _Atomic int slow_ms;
static void file_done(void *of, const char *problem, const AzaJson *a) { Sent *s = of; s->gone(s->of, problem); free(s->caption), free(s); }
static void file_made(void *of) {
  Sent *s = of;
  AzaBuf b = {};
  AzaJsonOut o = {.buf = &b};
  aza_json_open(&o), aza_json_key(&o, "localId"), aza_json_put_text(&o, s->id);
  if (s->caption) aza_json_key(&o, "caption"), aza_json_put_text(&o, s->caption);
  aza_json_close(&o);
  az_lock();                                                  // as attach.m does it
  bool gone = s->a->unwanted, alone = s->a->small_w == LET_GO;
  s->a->small_w = 0;
  if (alone) attach_free(s->a);
  if (gone) file_done(s, "", NULL); else ask("file", b.at, file_done, s);
  az_unlock();
  aza_free(&b);
}
void attach_send(Attachment *a, const char *room, const char *root, const char *reply, const char *caption, const char *const (*emotes)[2], int n, bool bridged, int64_t limit, void (*gone)(void *, const char *), void *of) {
  Sent *s = AZA_NEW(Sent);
  CHECK(limit == 1048576);
  s->a = a, a->small_w = AWAY;
  strcpy(s->id, a->id), s->caption = aza_text(aza_str(caption)), s->gone = gone, s->of = of;
  aza_run_later(talk_pool(), (uint32_t)slow_ms, file_made, s);
}
struct MediaBytes { int n; };
void media_gif(const char *address, void (*done)(void *, const char *, const MediaBytes *), void *of) { static const MediaBytes one; done(of, NULL, &one); }
const void *media_bytes_at(const MediaBytes *b) { return b; }
size_t media_bytes_length(const MediaBytes *b) { return 4; }
const MediaBytes *media_bytes_hold(const MediaBytes *b) { return b; }
void media_bytes_drop(const MediaBytes *b) {}

// ==== the plain model ==============================================================================
// The rules of the app before, over the whole chat at once, as strings: slow, and with nothing kept from the last time.

static bool view_deleted = true, view_updates = true;
typedef struct { AzaBuf said; AZA_LIST(size_t) rows; } Plain;
static bool hidden(const Msg *m) { return !m->thread && ((m->deleted && !view_deleted) || (m->kind == SAID_EVENT && !m->deleted && m->update && !view_updates)); }
static void plain_add(Plain *p, const char *format, ...) {
  va_list a;
  va_start(a, format);
  AZA_PUSH(&p->rows, p->said.length);
  aza_add_vformat(&p->said, format, a);
  aza_add_byte(&p->said, 0);
  va_end(a);
}
static void plain_world(Plain *p, uint32_t live) {
  AZA_LIST(uint32_t) seen = {};
  const Msg *last = NULL;
  char text[256];
  int64_t day = -1;
  uint32_t total = W.count + W.echo_count;
#define AT(i) ((i) < W.count ? W.all + (i) : W.echoes + ((i) - W.count))
#define EVENT(m) ((m)->kind == SAID_EVENT && !(m)->deleted)
  for (uint32_t i = 0; i < total; i++) if (!hidden(AT(i))) AZA_PUSH(&seen, i);
  for (size_t s = 0; s < seen.count; s++) {
    uint32_t i = seen.items[s];
    const Msg *m = AT(i);
    if (day_starts(m->at) != day) day = day_starts(m->at), last = NULL, plain_add(p, "day %lld", (long long)day);
#define BORDER(a, b) ((a) < live && ((a) >> 8) != ((b) >> 8))
    if (EVENT(m)) {
      last = NULL;
      size_t n = 1;
      while (s + n < seen.count && EVENT(AT(seen.items[s + n])) && !BORDER(i, seen.items[s + n]) && same_day(m->at, AT(seen.items[s + n])->at)) n++;
      if (n >= 3) plain_add(p, "run %u %zu", i, n), s += n - 1;
      else words_of(m, i, text), plain_add(p, "notice %s", text);
      continue;
    }
    bool grouped = last && last->who == m->who && m->at - last->at < 300000;
    size_t n = 1;
    const Msg *end = m;
#define ALONE(m) ((m)->deleted || (m)->kind != SAID_IMAGE || (m)->thread || (m)->version)
#define CAPTION(m) ((m)->text && *(m)->text)
    if (!ALONE(m)) while (s + n < seen.count) {
      const Msg *o = AT(seen.items[s + n]);
      if (ALONE(o) || CAPTION(o) || o->who != m->who || o->at - end->at >= 64000 || !same_day(o->at, end->at) || BORDER(i, seen.items[s + n])) break;
      end = o, n++;
    }
    const Msg *next = s + n < seen.count ? AT(seen.items[s + n]) : NULL;
    bool tail = !next || EVENT(next) || next->who != m->who || next->at - end->at >= 300000 || !same_day(next->at, end->at);
    words_of(m, i, text);
    plain_add(p, "message %s%s%s x%zu%s%s", m->deleted ? "deleted" : m->kind == SAID_IMAGE ? "photo" : text, grouped ? " grouped" : "", tail ? " tail" : "", n, m->reacted ? " reacted" : "", end->state == 0 ? " sending" : "");
    last = end, s += n - 1;
  }
  free(seen.items);
}
static void plain_lines(Plain *p, const Line *const *all, int n) {
  for (int i = 0; i < n; i++) {
    const Line *l = all[i];
    if (l->kind == LINE_DAY) plain_add(p, "day %s", l->text);
    else if (l->kind == LINE_NOTICE) plain_add(p, "notice %s", l->text);
    else if (l->kind == LINE_RUN) plain_add(p, "run");
    else if (l->kind == LINE_MESSAGE) {
      const Message *m = &l->item->m;
      bool any = m->reaction_count;
      for (int k = 0; k < l->photo_count; k++) any |= l->photos[k]->m.reaction_count > 0;
      const Message *end = l->photo_count ? &l->photos[l->photo_count - 1]->m : m;
      plain_add(p, "message %s%s%s x%d%s%s", m->said == SAID_DELETED ? "deleted" : m->said == SAID_IMAGE ? "photo" : m->text, l->grouped ? " grouped" : "", l->tail ? " tail" : "", l->photo_count ? l->photo_count : 1,
                any ? " reacted" : "", end->sending ? " sending" : "");
    }
  }
}
// Reactions of any photo of several count in one, only the first's in the other: compared for single ones alone.
static bool same_row(const char *a, const char *b) {
  if (!strncmp(a, "day ", 4)) return !strncmp(b, "day ", 4);
  if (!strncmp(a, "run ", 4)) return !strncmp(b, "run", 3);
  const char *x = strstr(a, " x"), *y = strstr(b, " x");
  if (!strncmp(a, "message photo", 13) && x && y && strncmp(x, " x1 ", 4) && strcmp(x, " x1")) return (x - a) == (y - b) && !strncmp(a, b, (size_t)(x - a) + strcspn(x + 2, " ") + 2);
  return !strcmp(a, b);
}
static bool same_world(Talk *t, bool tells) {                 // with the lock
  Plain a = {}, b = {};
  pthread_mutex_lock(&W.lock);
  int64_t live = t->live;
  plain_world(&a, (uint32_t)live << 8);
  pthread_mutex_unlock(&W.lock);
  for (int i = 0; i < talk_pages(t); i++) {
    int n;
    const Line *const *all = talk_lines(t, talk_page(t, i), &n);
    plain_lines(&b, all, n);
    for (int k = 0; k < n; k++) for (int q = 0; q < k; q++) CHECK(all[k]->key != all[q]->key);
  }
  bool same = a.rows.count == b.rows.count;
  for (size_t i = 0; i < a.rows.count && i < b.rows.count; i++) {
    const char *x = a.said.at + a.rows.items[i], *y = b.said.at + b.rows.items[i];
    if (same_row(x, y)) continue;
    if (tells) fprintf(stderr, "row %zu: model \"%s\", lines \"%s\"\n", i, x, y);
    same = false;
    break;
  }
  if (tells && !same) fprintf(stderr, "%zu rows in the model, %zu lines\n", a.rows.count, b.rows.count);
  aza_free(&a.said), free(a.rows.items), aza_free(&b.said), free(b.rows.items);
  return same;
}

// ==== checks =======================================================================================

// Until it is so. It gives up once nothing was said, answered or drawn anew for half a minute: how long all of it takes is the Mac's business, which has others to serve. In
// between it leaves the lock alone for twice as long as it had it. The last time `last_` is set: then it may say what is wrong.
#define SOON(x) do { bool ok_ = false, last_ = false; uint64_t seen_ = moves + (uint64_t)wakes; for (double since_ = now_us(); !ok_ && !last_;) { \
    uint64_t now_ = moves + (uint64_t)wakes; if (now_ != seen_) seen_ = now_, since_ = now_us(); \
    last_ = now_us() - since_ > 3e7; (void)last_; az_lock(); double had_ = now_us(); ok_ = (x); had_ = now_us() - had_; az_unlock(); if (!ok_) usleep((useconds_t)(200 + 2 * had_)); } \
  if (!ok_) { fprintf(stderr, "%s:%d: never: %s\n", __FILE__, __LINE__, #x); abort(); } } while (0)
static void world_say(uint8_t who, const char *text) {
  pthread_mutex_lock(&W.lock);
  msg_new(who, SAID_TEXT, aza_now_ms())->text = strdup(text);
  moved();
  pthread_mutex_unlock(&W.lock);
}
static void confirm(void) {                                   // the server's copy of the oldest echo; with W.lock
  if (!W.echo_count) return;
  Msg e = *W.echoes;
  memmove(W.echoes, W.echoes + 1, --W.echo_count * sizeof *W.echoes);
  Msg *m = msg_new(0, e.kind, e.at);
  free(e.local);
  m->text = e.text, m->txn = W.no_txn ? NULL : e.txn;
  if (W.no_txn) free(e.txn);
}
static bool did(const char *what) {
  pthread_mutex_lock(&W.lock);
  bool yes = W.did.at && strstr(W.did.at, what);
  pthread_mutex_unlock(&W.lock);
  return yes;
}
static const Line *line_saying(Talk *t, const char *text) {
  int n;
  const Line *const *all = talk_lines(t, LIVE, &n);
  for (int i = n; i--;) if (all[i]->item && same_text(all[i]->item->m.text, text)) return all[i];
  return NULL;
}
static Talk *opened(void) {
  az_lock();
  Talk *t = talk_open(ROOM, TALK_ROOM, NULL);
  talk_view(t, &(View){view_deleted, view_updates, true, NULL, NULL});
  az_unlock();
  SOON(talk_ready(t));
  return t;
}
static void closed(Talk *t) { az_lock(), talk_close(t), az_unlock(); }
static void account_ends(void) {
  az_lock();
  for (size_t i = 0; i < at_end.count; i++) ((void (*)(void))at_end.items[i])();
  az_unlock();
}

static _Atomic bool drawing;
static void *draws(void *of) {                                // as an interface does: what changed, then the end and a few pages, somewhere
  Talk *t = of;
  uint64_t r = 1;
  while (drawing) {
    az_lock();
    int64_t changed[32];
    bool quiet;
    int n = talk_changes(t, changed, 32, &quiet), rows;
    (void)n;
    const Line *const *all = talk_lines(t, LIVE, &rows);
    for (int i = 0; i < rows; i++) CHECK(all[i]->key && (all[i]->kind != LINE_MESSAGE || all[i]->item->m.who));
    r = r * 6364136223846793005u + 1;
    int at = (int)((r >> 33) % (uint64_t)talk_pages(t));
    int64_t page = talk_page(t, at);
    all = talk_lines(t, page, &rows);
    talk_near(t, page > 3 ? page - 3 : 0, page == LIVE ? LIVE : page + 3);
    for (int i = 0; i < rows; i++) CHECK(line_same(all[i], all[i]));
    az_unlock();
    usleep(300);
  }
  return NULL;
}

// Two messages that aren't shown, each on another day than what is round it (the storm's seeds 75 and 168 with ORDER=sim). One of just after midnight, deleted, among those of
// just before: that day isn't said again. And one that is the first of its day and the last of its page: the day is said, though that page shows nothing of it.
static void days_go(uint32_t i, int64_t at, uint8_t who, bool deleted) {
  Msg *m = W.all + i;
  free(m->text);
  *m = (Msg){.at = at, .kind = SAID_TEXT, .who = who, .deleted = deleted, .version = deleted, .state = -1};
}
static int days_said(Talk *t, int64_t page) {
  int n, days = 0;
  const Line *const *all = talk_lines(t, page, &n);
  for (int i = 0; i < n; i++) days += all[i]->kind == LINE_DAY;
  return days;
}
static void check_days(void) {
  world(1500);
  const int64_t minute = 60000, day = 86400000, begins = day_starts(aza_now_ms() - 2000 * day);
  for (uint32_t i = 0; i < 1500; i++) days_go(i, begins + 12 * 60 * minute + i * 1000, (uint8_t)(i % 3 + 1), false);   // all of it in one day
  int64_t next = day_starts(begins + 36 * 60 * minute);
  for (uint32_t i = 97; i < 1500; i++) W.all[i].at = next - 2 * minute + i * 10;
  days_go(97, next - 3 * minute, 1, false), days_go(98, next + minute, 1, true), days_go(99, next - 2 * minute, 1, false);
  for (uint32_t i = 255; i < 1500; i++) W.all[i].at = next + 60 * minute + i * 10;
  days_go(255, next + 50 * minute, 2, true);
  view_deleted = false;
  Talk *t = opened();
  SOON(same_world(t, last_));
  az_lock();
  int n;
  const Line *const *all = talk_lines(t, 0, &n);
  CHECK(days_said(t, 0) == 2 && all[0]->kind == LINE_DAY && all[n - 1]->kind == LINE_DAY && days_said(t, 1) == 0);
  bool found = false;
  for (int i = 1; i < n; i++) if (all[i]->kind == LINE_MESSAGE && !strcmp(all[i]->item->id, "$e99")) found = all[i]->grouped && !all[i - 1]->tail;
  CHECK(found);                                               // it goes on from the one before, as if nothing were between them
  talk_view(t, &(View){view_deleted = true, true, true, NULL, NULL});
  az_unlock();
  SOON(same_world(t, last_));                                 // seen, it says its day, and so does the one after it
  az_lock();
  CHECK(days_said(t, 0) == 4 && days_said(t, 1) == 0);
  talk_view(t, &(View){view_deleted = false, true, true, NULL, NULL});
  az_unlock();
  SOON(same_world(t, last_));
  pthread_mutex_lock(&W.lock);                                // it is back: the day is said where it stands
  W.all[255].deleted = false, W.all[255].version++, page_moved(255), moved();
  pthread_mutex_unlock(&W.lock);
  SOON(same_world(t, last_) && days_said(t, 0) == 2 && days_said(t, 1) == 0);
  view_deleted = true;
  closed(t);
  account_ends();
}

static void check_model(int updates) {
  // Its hour is the seed's, not the clock's: what crosses midnight in it is the same whenever it is run.
  world_until(1500, day_starts(aza_now_ms()) - (int64_t)(seed % 1440) * 60000);
  Talk *t = opened();
  SOON(same_world(t, last_));
  pthread_t drawer;
  drawing = true;
  CHECK(!pthread_create(&drawer, NULL, draws, t));
  int left = updates, sent = 0;
  while (left > 0) {
    for (int k = 0; k < 25 && left > 0; k++, left--) {
      uint32_t what = rnd(16), i;
      if (what == 15) {                                       // one of ours goes out
        char text[32];
        snprintf(text, sizeof text, "sent %d", sent++);
        az_lock();
        Draft *d = draft(ROOM, NULL);
        draft_set(d, text, 0, 0);
        draft_send(d, t);
        CHECK(line_saying(t, text));                          // in the same frame
        az_unlock();
        continue;
      }
      pthread_mutex_lock(&W.lock);
      i = rnd(3) ? W.count - 1 - rnd(64) : rnd(W.count);
      Msg *m = W.all + i;
      if (what < 5) msg_new((uint8_t)rnd(4), rnd(4) ? SAID_TEXT : rnd(2) ? SAID_IMAGE : SAID_EVENT, W.all[W.count - 1].at + rnd(rnd(8) ? 40000 : 400000));
      else if (what < 7) m->reacted ^= 2, page_moved(i);
      else if (what < 9 && m->kind == SAID_TEXT && !m->deleted) free(m->text), asprintf(&m->text, "edited %u", rnd(1000)), m->version++, page_moved(i);
      else if (what == 9) m->deleted = true, m->version++, page_moved(i);
      else if (what == 10) W.readers[1 + rnd(3)] = i, page_moved(i);
      else if (what == 11) W.typing = !W.typing;
      else if (what == 12) m->thread = true, m->version++, page_moved(i);
      else confirm();
      moved();
      pthread_mutex_unlock(&W.lock);
    }
    if (rnd(16) == 0) {
      view_deleted = rnd(2), view_updates = rnd(2);
      az_lock(), talk_view(t, &(View){view_deleted, view_updates, true, NULL, NULL}), az_unlock();
    }
    SOON(same_world(t, last_));
    // What was kept from before is what would be made anew.
    az_lock();
    bool thin;
    int n;
    talk_lines(t, LIVE, &n);
    const Lines *fresh = lines_live(t, NULL, &thin);
    CHECK(fresh->count == t->lines->count);
    for (int k = 0; k < n; k++) CHECK(line_same(fresh->of[k], t->lines->of[k]));
    aza_snap_drop(fresh);
    az_unlock();
  }
  drawing = false;
  pthread_join(drawer, NULL);
  view_deleted = view_updates = true;
  closed(t);
  account_ends();
}

static void check_sending(void) {
  world(600);
  Talk *t = opened();
  az_lock();
  Draft *d = draft(ROOM, NULL);
  draft_mention(d, "Mira", "@mira:example.org");
  draft_emote(d, "wave", "mxc://example.org/wave");
  draft_set(d, "  hello @Mira :wave: :party: ", 0, 0);
  CHECK(draft_can_send(d));
  int was_written = wrote;
  draft_send(d, t);
  CHECK(wrote == was_written + 1);                             // the share sheet hears of it
  const Line *l = line_saying(t, "hello @Mira :wave: :party:");
  CHECK(l && l->item->m.sending && l->item->m.mine && l->latest_mine);
  uint64_t key = l->key;
  CHECK(!*draft_text(d) && !d->mention_count);
  az_unlock();
  SOON(did("send {"));
  CHECK(did("\"body\":\"hello [Mira](https://matrix.to/#/@mira:example.org) :wave: :party:\"") && did("\"mentions\":{\"userIds\":[\"@mira:example.org\"],\"room\":false}"));
  CHECK(did("\"emotes\":{\"wave\":\"mxc://example.org/wave\",\"party\":\"mxc://example.org/party\"}"));
  SOON(!locals_of(ROOM, NULL) && busy_now == 0);
  az_lock();
  int n;
  const Line *const *all = talk_lines(t, LIVE, &n);
  CHECK(all[n - 1]->key == key);
  az_unlock();
  // The server's copy comes: the same row.
  pthread_mutex_lock(&W.lock), confirm(), moved(), pthread_mutex_unlock(&W.lock);
  SOON((all = talk_lines(t, LIVE, &n), all[n - 1]->key == key && !all[n - 1]->item->m.sending && all[n - 1]->item->m.event));

  // Another is sent, has its event's id, and its copy comes without the transaction it was sent with: the same row all along.
  az_lock(), draft_set(d, "one more", 8, 8), draft_send(d, t), key = line_saying(t, "one more")->key, az_unlock();
  SOON(!locals_of(ROOM, NULL) && busy_now == 0);
  pthread_mutex_lock(&W.lock), W.echoes->state = 3, W.no_txn = true, moved(), pthread_mutex_unlock(&W.lock);
  SOON((l = line_saying(t, "one more")) && l->item->m.event && l->item->m.txn);
  az_lock(), CHECK(line_saying(t, "one more")->key == key), az_unlock();
  pthread_mutex_lock(&W.lock), confirm(), W.no_txn = false, moved(), pthread_mutex_unlock(&W.lock);
  SOON((l = line_saying(t, "one more")) && !l->item->m.txn);
  az_lock(), CHECK(line_saying(t, "one more")->key == key), az_unlock();

  // A photo that takes long, and words behind it: both stand there at once, in order; and photos keep their line when the engine names them.
  slow_ms = 64;
  az_lock();
  draft_attach(d, photo("P1")), draft_attach(d, photo("P2"));
  draft_set(d, "look", 4, 4);
  draft_send(d, t);
  CHECK(!d->file_count);
  draft_set(d, "and then", 8, 8);
  draft_send(d, t);
  all = talk_lines(t, LIVE, &n);
  CHECK(all[n - 1]->item && !strcmp(all[n - 1]->item->m.text, "and then") && all[n - 2]->photo_count == 2 && !strcmp(all[n - 2]->item->m.text, "look") && all[n - 2]->item->m.gone == 0);
  CHECK(!strcmp(all[n - 2]->photos[0]->m.media.source, "attach:P1"));
  uint64_t photos = all[n - 2]->key, words = all[n - 1]->key;
  CHECK(photos == key_local("P1"));
  az_unlock();
  SOON((all = talk_lines(t, LIVE, &n), all[n - 1]->key == words && all[n - 2]->key == photos && all[n - 2]->photo_count == 2));   // at every moment, not only at the end
  SOON(!locals_of(ROOM, NULL) && busy_now == 0);
  SOON((all = talk_lines(t, LIVE, &n), all[n - 1]->key == words && all[n - 2]->key == photos && all[n - 2]->photos[1]->m.txn && all[n - 2]->photo_count == 2));
  pthread_mutex_lock(&W.lock);
  char *order = strstr(W.did.at, "file {");
  CHECK(order && strstr(order, "P2") && strstr(strstr(order, "P2"), "and then") && strstr(order, "\"caption\":\"look\"") && !strstr(strstr(order, "P2"), "caption"));
  pthread_mutex_unlock(&W.lock);

  // What can't go comes back, before what was written since, with its reply.
  slow_ms = 0;
  az_lock();
  const Item *to = NULL;
  int count;
  const Item *const *items = talk_items(t, &count);
  for (int i = 0; i < count; i++) if (items[i]->kind == ITEM_MESSAGE && items[i]->m.event && !items[i]->m.mine) to = items[i];
  draft_reply(d, to);
  draft_attach(d, photo("P3"));
  draft_set(d, "not this", 8, 8);
  pthread_mutex_lock(&W.lock), W.fail = "Too large", pthread_mutex_unlock(&W.lock);
  draft_send(d, t);
  CHECK((l = line_saying(t, "not this")) && l->item->m.reply && same_text(l->item->m.reply->event, to->m.event));
  draft_set(d, "since", 5, 5);
  az_unlock();
  SOON(d->file_count == 1);
  az_lock();
  CHECK(!strcmp(draft_text(d), "not this\nsince") && d->reply && d->from == 14 && !line_saying(t, "not this"));
  draft_detach(d, 0);
  draft_reply(d, NULL);

  // Editing: names are names again, the words underneath wait.
  Message m = {.event = "$e5", .who = ME, .name = "Jules", .mine = true, .said = SAID_TEXT, .text = "hi [Mira](https://matrix.to/#/@mira:example.org)!",
               .html = "hi <img data-mx-emoticon src=\"mxc://a/b\" alt=\":wave:\" />"};
  const Item *mine = item_new("$e5", ITEM_MESSAGE, &m, NULL, 0);
  draft_edit(d, mine);
  CHECK(!strcmp(draft_text(d), "hi @Mira!") && d->mention_count == 1 && d->emote_count == 1);
  draft_set(d, "hi @Mira, again", 0, 0);
  draft_send(d, t);
  CHECK(!d->edit && !strcmp(draft_text(d), "not this\nsince"));
  aza_snap_drop(mine);
  az_unlock();
  SOON(did("edit {\"roomId\":\"" ROOM "\",\"itemId\":\"$e5\",\"body\":\"hi [Mira](https://matrix.to/#/@mira:example.org), again\""));

  // A sticker and a GIF.
  az_lock();
  draft_send_sticker(d, t, "mxc://a/s", "wave", 128, 128, "image/png", 99);
  draft_send_gif(d, t, "https://example.org/x.webp", "a: cat", 100, 50);
  all = talk_lines(t, LIVE, &n);
  CHECK(all[n - 2]->item->m.said == SAID_STICKER && all[n - 1]->item->m.media.moves && !strcmp(all[n - 1]->item->m.file, "a cat.webp"));
  az_unlock();
  SOON(did("sendSticker {") && did("\"filename\":\"a cat.webp\"") && busy_now == 0);

  closed(t);
  account_ends();
}

#define ALL_WENT (busy_now == 0 && !locals_of(ROOM, NULL))
static bool nothing_left(const char *id) { return !did("file {") && !did("redact {") && !did(id); }
static void hold(bool on) { pthread_mutex_lock(&W.lock), W.held = on, moved(), pthread_mutex_unlock(&W.lock); }
static void check_deleting(void) {
  world(600);
  Talk *t = opened();
  int n;
  // While it is asked how much the server takes: he is offline, say.
  hold(true);
  az_lock();
  Draft *d = draft(ROOM, NULL);
  draft_attach(d, photo("X1")), draft_attach(d, photo("X2"));
  draft_set(d, "the words were its", 0, 0);
  draft_send(d, t);
  draft_set(d, "never", 5, 5), draft_send(d, t);              // and words that wait behind it
  const Line *const *all = talk_lines(t, LIVE, &n);
  CHECK(all[n - 2]->photo_count == 2);
  talk_delete(t, all[n - 2]->photos[0]);
  talk_delete(t, line_saying(t, "never")->item);
  all = talk_lines(t, LIVE, &n);
  CHECK(all[n - 1]->item->m.sending && !all[n - 1]->photo_count && !strcmp(all[n - 1]->item->m.media.source, "attach:X2") && !line_saying(t, "never"));
  talk_delete(t, all[n - 1]->item);
  az_unlock();
  hold(false);
  SOON(ALL_WENT);
  CHECK(nothing_left("X") && !did("never") && !did("the words were its"));
  // While it is made ready; the one after it goes.
  slow_ms = 64;
  az_lock();
  draft_attach(d, photo("Y1")), draft_attach(d, photo("Z2"));
  draft_send(d, t);
  az_unlock();
  usleep(16000);
  az_lock();
  all = talk_lines(t, LIVE, &n);
  talk_delete(t, all[n - 1]->photo_count ? all[n - 1]->photos[0] : all[n - 1]->item);
  az_unlock();
  SOON(ALL_WENT && did("Z2"));
  CHECK(!did("Y1") && !did("redact {"));
  slow_ms = 0;
  closed(t);
  account_ends();                                             // so that the limit is asked for again
  SOON(busy_now == 0);
  // A GIF.
  world(600);
  t = opened();
  hold(true);
  az_lock();
  d = draft(ROOM, NULL);
  draft_send_gif(d, t, "https://example.org/x.webp", "a cat", 100, 50);
  all = talk_lines(t, LIVE, &n);
  talk_delete(t, all[n - 1]->item);
  az_unlock();
  hold(false);
  SOON(ALL_WENT);
  CHECK(nothing_left("cat"));
  // It was just handed to the engine, and the chat is closed: then it is taken back, without anybody opening the chat.
  slow_ms = 256;
  az_lock();
  draft_attach(d, photo("V1")), draft_send(d, t);
  all = talk_lines(t, LIVE, &n);
  const Item *v = aza_snap_hold(all[n - 1]->item);
  az_unlock();
  usleep(64000);                                              // what is asked first is answered by now
  hold(true);
  usleep(400000);
  az_lock(), talk_delete(t, v), talk_close(t), az_unlock();
  hold(false);
  SOON(busy_now == 0 && did("file {") && did("redact {"));
  aza_snap_drop(v);
  slow_ms = 0;
  account_ends();
  SOON(busy_now == 0);
}

// ---- drafts

static bool kept_file(const char *name) {
  char path[1024];
  snprintf(path, sizeof path, "%s/drafts/%s", host_folder(), name);
  return aza_exists(path);
}
static bool words_have(const char *what) {
  char path[1024];
  snprintf(path, sizeof path, "%s/drafts/words", host_folder());
  AzaBuf b = {};
  bool yes = aza_exists(path) && aza_read_file(&b, path, NULL) && aza_find(aza_all(&b), aza_str(what)) >= 0;
  aza_free(&b);
  return yes;
}
static int class_of(const char *path) {                       // how it is protected; -1: this Mac doesn't say
  int f = open(path, O_RDONLY), is = f < 0 ? -1 : fcntl(f, F_GETPROTECTIONCLASS);
  if (f >= 0) close(f);
  return is;
}
static void ends(bool soft) { keeps = soft, account_ends(), keeps = false; }
static bool says(const char *text) { return !strcmp(draft_text(draft(ROOM, NULL)), text); }

static void check_drafts(void) {
  world(300);
  free(kept_json[0]), free(kept_json[1]), kept_json[1] = NULL;
  kept_json[0] = strdup("{\"" ROOM "\":\"from the app before\",\"" ROOM "|$root\":\"in a thread\"}");
  me.id = NULL;                                               // the account is still opening
  az_lock();
  Draft *d = draft(ROOM, NULL);
  CHECK(!*draft_text(d));
  draft_set(d, "written early", 13, 13);
  drafts_flush();
  CHECK(!words_have("drafts") && busy_now == 0);              // nothing is written over what wasn't read
  me.id = ME;
  CHECK(draft(ROOM, NULL) == d && !strcmp(draft_text(d), "from the app before\nwritten early") && d->from == 33);
  CHECK(!strcmp(draft_text(draft(ROOM, "$root")), "in a thread"));
  az_unlock();
  SOON(!kept_json[0] && words_have("in a thread"));           // moved, and gone from where they were
  az_lock();
  Message m = {.event = "$e7", .who = "@mira:example.org", .name = "Mira", .said = SAID_TEXT, .text = "a question"};
  const Item *i = item_new("$e7", ITEM_MESSAGE, &m, NULL, 0);
  draft_reply(d, i);
  aza_snap_drop(i);
  draft_mention(d, "@Mira", "@mira:example.org");
  draft_set(d, "for @Mira é", 4, 6);
  draft_attach(d, photo("D1"));
  drafts_flush();
  az_unlock();
  ends(true);                                                 // as when the app ends: what is on the disk is all there is
  SOON(words_have("for @Mira é") && busy_now == 0 && kept_file("D1.jpg"));
  // Out of backups, and shut until the phone is first unlocked.
  char path[1024];
  snprintf(path, sizeof path, "%s/drafts", host_folder());
  CFURLRef url = CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8 *)path, (CFIndex)strlen(path), true);
  CFBooleanRef out = NULL;
  CHECK(CFURLCopyResourcePropertyForKey(url, kCFURLIsExcludedFromBackupKey, &out, NULL) && out == kCFBooleanTrue);
  CFRelease(url);
  int is = class_of(path);
  printf("protection as this Mac says it: folder %d", is);
  strlcat(path, "/words", sizeof path);
  printf(", words %d", class_of(path));
  strcpy(strrchr(path, '/'), "/D1.jpg");
  printf(", a file %d (3 is until the first unlock)\n", class_of(path));
  CHECK(is != 3 || class_of(path) == 3);
  SOON((d = draft(ROOM, NULL), !d->reading && d->file_count == 1));
  az_lock();
  CHECK(says("for @Mira é") && d->from == 4 && d->to == 6 && d->reply && !strcmp(d->reply->m.text, "a question") && d->mention_count == 1);
  az_unlock();
  ends(false);
  SOON(busy_now == 0);
  CHECK(!kept_file("words") && !kept_file(""));
}

static void check_people(void) {
  static const char *const other = "@bo:example.org";
  world(300);
  SOON(busy_now == 0);
  az_lock(), draft_set(draft(ROOM, NULL), "of the first", 0, 0), draft_attach(draft(ROOM, NULL), photo("A1")), drafts_flush(), az_unlock();
  ends(true);
  SOON(busy_now == 0);
  me.id = other;
  az_lock(), CHECK(says("") && !draft(ROOM, NULL)->file_count), az_unlock();
  az_lock(), draft_set(draft(ROOM, NULL), "of the second", 0, 0), draft_attach(draft(ROOM, NULL), photo("B1")), drafts_flush(), az_unlock();
  ends(true);
  SOON(busy_now == 0 && words_have("of the first") && words_have("of the second") && kept_file("A1.jpg") && kept_file("B1.jpg"));
  me.id = ME;
  SOON(says("of the first") && draft(ROOM, NULL)->file_count == 1);
  SOON(busy_now == 0 && kept_file("B1.jpg"));
  ends(true);
  SOON(busy_now == 0);
  me.id = other;
  SOON(says("of the second") && draft(ROOM, NULL)->file_count == 1);
  ends(false);                                                // they sign out themselves: theirs goes, the other's stays
  SOON(busy_now == 0);
  CHECK(!words_have("of the second") && words_have("of the first"));
  me.id = ME;
  SOON(says("of the first") && draft(ROOM, NULL)->file_count == 1);
  ends(true);
  SOON(busy_now == 0 && words_have("of the first"));
  me.id = NULL;                                               // the app was started again, and is told to forget an account it never opened
  ends(false);
  SOON(busy_now == 0);
  CHECK(!kept_file("words") && !kept_file(""));
  me.id = ME;
}

// The copy of a file stays until its event has an id: also over the app's end, and what the engine couldn't keep is there again.
static int locals_in(Talk *t) {
  int k = 0;
  for (int i = 0; t->rows && i < t->rows->count; i++) k += made(t->rows->of[i])->local != 0;
  return k;
}
static void check_files_stay(void) {
  world(300);
  Talk *t = opened();
  az_lock();
  Draft *d = draft(ROOM, NULL);
  draft_attach(d, photo("W1")), draft_send(d, t);
  az_unlock();
  SOON(ALL_WENT && locals_in(t) == 1 && words_have("\"txn\":") && kept_file("W1.jpg"));
  pthread_mutex_lock(&W.lock), W.echoes->state = 3, moved(), pthread_mutex_unlock(&W.lock);
  SOON(!kept_file("W1.jpg"));
  pthread_mutex_lock(&W.lock), confirm(), moved(), pthread_mutex_unlock(&W.lock);

  // The app only went away for a moment: the engine has nothing of a large one any more then either. While it still tries by itself, the file is left to it.
  az_lock();
  photo_bytes = 200 << 20;
  char *asked = NULL;                                         // what it answers comes back with it
  for (int i = t->rows->count; i-- && !asked;)
    if (t->rows->of[i]->kind == ITEM_MESSAGE && t->rows->of[i]->m.event && t->rows->of[i]->m.can_reply) asked = strdup(t->rows->of[i]->m.event), draft_reply(d, t->rows->of[i]);
  draft_attach(d, photo("W0")), draft_send(d, t);
  photo_bytes = 9;
  az_unlock();
  SOON(ALL_WENT && locals_in(t) == 1);
  pthread_mutex_lock(&W.lock), W.echoes->bytes = 200 << 20, W.echoes->state = 2, moved(), pthread_mutex_unlock(&W.lock);
  SOON(({ const Item *i = t->rows->of[t->rows->count - 1]; i->m.failed && i->m.bytes == 200 << 20; }));
  az_lock(), CHECK(asked && !d->file_count && !d->reading && !d->reply), az_unlock();
  CHECK(kept_file("W0.jpg"));
  pthread_mutex_lock(&W.lock), W.echoes->state = 1, moved(), pthread_mutex_unlock(&W.lock);
  SOON(d->file_count == 1 && !d->reading && did("redact {") && !W.echo_count && busy_now == 0 && !kept_file("W0.jpg"));
  az_lock(), CHECK(d->reply && same_text(d->reply->m.event, asked));
  draft_detach(d, 0);                                         // and is still answered by what goes next
  az_unlock();
  pthread_mutex_lock(&W.lock), aza_clear(&W.did), pthread_mutex_unlock(&W.lock);

  // One that was sent as the app ended, and one so large that the engine has nothing of it any more; a small one that failed it still has.
  az_lock();
  const Item *again = aza_snap_hold(d->reply);
  draft_reply(d, NULL);
  draft_attach(d, photo("W2")), draft_send(d, t);
  draft_reply(d, again), aza_snap_drop(again);
  photo_bytes = 200 << 20;
  draft_attach(d, photo("W3")), draft_send(d, t);
  photo_bytes = 9;
  draft_attach(d, photo("W4")), draft_send(d, t);
  az_unlock();
  SOON(ALL_WENT && locals_in(t) == 3);
  closed(t);
  az_lock(), drafts_flush(), az_unlock();
  ends(true);
  SOON(busy_now == 0);
  CHECK(kept_file("W2.jpg") && kept_file("W3.jpg") && kept_file("W4.jpg"));
  pthread_mutex_lock(&W.lock);
  confirm();
  W.echoes[0].state = W.echoes[1].state = 1, W.echoes[0].bytes = 200 << 20;
  pthread_mutex_unlock(&W.lock);
  t = opened();
  SOON((d = draft(ROOM, NULL), d->file_count == 1 && !d->reading));
  az_lock(), CHECK(d->reply && same_text(d->reply->m.event, asked)), az_unlock();
  free(asked);
  SOON(did("redact {") && W.echo_count == 1);
  SOON(busy_now == 0 && !kept_file("W2.jpg") && !kept_file("W3.jpg"));
  CHECK(kept_file("W4.jpg") && !strcmp(W.echoes->local, "W4"));
  closed(t);
  ends(false);
  SOON(busy_now == 0);
}

static void check_links(void) {
  static const char *const worst[] = {"http:///", "https://?", "http://matrix.to/", "http://", "https://.", "http://)", "https://matrix.to", "http", "http://(", "https://matrix.to."};
  enum { ROOM_FOR = 1 << 16 };
  char *text = malloc(ROOM_FOR + 1);
  int length;
  for (size_t i = 0; i < sizeof worst / sizeof *worst; i++) {
    size_t n = strlen(worst[i]);
    for (size_t k = 0; k < ROOM_FOR; k++) text[k] = worst[i][k % n];
    text[ROOM_FOR] = 0;
    double best = 1e9;
    for (int k = 0; k < 4; k++) {
      double x = now_us();
      first_link(text, &length);
      x = now_us() - x;
      best = x < best ? x : best;
    }
    printf("64 KB of %s: %.0f us\n", worst[i], best);
    CHECK(best < 32000);
  }
  free(text);
#define FINDS(text, link) do { const char *t_ = text, *l_ = link, *at_ = first_link(t_, &length); CHECK(l_ ? at_ && (size_t)length == strlen(l_) && !strncmp(at_, l_, strlen(l_)) : !at_); } while (0)
  FINDS("http:///https://a.b/c, so", "https://a.b/c");
  FINDS("https://matrix.to/#/@m:s and https://a.b/(c)", "https://a.b/(c)");
  FINDS("[M](https://matrix.to/#/@m:s),[x](https://a.b)", "https://a.b");
  FINDS("https://matrix.to. (http://a.b).", "http://a.b");
  FINDS("https://matrix.tools/x", "https://matrix.tools/x");
  FINDS("xhttp://a.b http://...", NULL);
}

static void check_places(void) {
  world(1500);
  W.read = 1000;                                              // further up than what is live
  W.all[1400].who = 1;
  Talk *t = opened();
  int64_t page;
  uint64_t key;
  int n;
  az_lock();
  CHECK(talk_new(t, &page, &key) && page == 1000 >> 8);
  const Line *const *all = talk_lines(t, page, &n);
  int at = 0;
  while (all[at]->kind != LINE_NEW) at++;
  CHECK(at && all[at - 1]->key && !strcmp(talk_read_to(t), "$e1000"));
  CHECK(talk_find(t, "$e300", 0, &page, &key) && page == 1);
  all = talk_lines(t, page, &n);
  bool there = false;
  for (int i = 0; i < n; i++) there |= all[i]->key == key;
  CHECK(there || W.all[300].kind == SAID_EVENT);
  CHECK(!talk_find(t, "$nothing", 0, &page, &key));
  CHECK(talk_find(t, NULL, W.all[700].at, &page, &key) && (page == 700 >> 8 || page == (700 >> 8) + 1));
  CHECK(talk_find(t, NULL, 0, &page, &key) && page == 0);
  CHECK(talk_find(t, NULL, INT64_MAX / 2, &page, &key) && page == LIVE);
  const Item **photos;
  int here, count = talk_photos(t, "$e600", &photos, &here);
  CHECK(count > 8);
  for (int i = 1; i < count; i++) CHECK(atoi(photos[i]->m.event + 2) > atoi(photos[i - 1]->m.event + 2) && photos[i]->m.said == SAID_IMAGE);
  CHECK(photos[here]->m.said == SAID_IMAGE);
  free(photos);
  talk_measured(t, 1, 1234, "a look");
  PageTall tall = talk_page_tall(t, 1, "a look");
  CHECK(tall.known && tall.tall == 1234 && tall.shape[0] == 256 && !talk_page_tall(t, 1, "another").known);
  int64_t left[4];
  CHECK(talk_unmeasured(t, "a look", LIVE, left, 4) == 4 && left[0] == t->live - 1);
  talk_mark_read(t);
  az_unlock();
  SOON(did("markRead {\"roomId\":\"" ROOM "\",\"fully\":true}"));
  // Looked at, what comes is read as it comes; not looked at, a line stands before it. The one that is there stays where it is.
  az_lock();
  CHECK(talk_new(t, &page, &key) && page == 1000 >> 8);
  az_unlock();
  closed(t);
  t = opened();
  az_lock();
  CHECK(!talk_new(t, &page, &key));
  talk_look(t, true);
  az_unlock();
  world_say(1, "while you look");
  SOON(line_saying(t, "while you look"));
  az_lock(), CHECK(!talk_new(t, &page, &key)), az_unlock();
  usleep(400000);
  az_lock(), talk_look(t, false), az_unlock();
  world_say(1, "while you don't");
  SOON(line_saying(t, "while you don't") && talk_new(t, &page, &key) && page == LIVE);

  // A quick look at one page from another thread; and a link.
  int lines;
  const Line **quiet = talk_lines_quietly(t, 2, &lines);
  CHECK(lines > 50);
  lines_free(quiet, lines);
  world_say(1, "see https://example.org/a_(b), then");
  SOON((all = talk_lines(t, LIVE, &n), all[n - 1]->link && all[n - 1]->link->w == 640));
  int length;
  CHECK(!strncmp(first_link("(https://a.b/c)", &length), "https", 5) && length == 13 && !first_link("https://matrix.to/#/x http://", &length));

  // Typing: said once, taken back by itself only later, and at once when it is over.
  pthread_mutex_lock(&W.lock), W.typing = true, moved(), pthread_mutex_unlock(&W.lock);
  SOON((all = talk_lines(t, LIVE, &n), all[n - 1]->kind == LINE_TYPING && all[n - 1]->typing_count == 1 && !strcmp(all[n - 1]->typing[0].name, "Mira")));
  az_lock(), talk_typing(t, true), talk_typing(t, true), talk_typing(t, false), az_unlock();
  SOON(did("\"typing\":true") && did("\"typing\":false"));

  // The account is closed and opened: nothing is another.
  az_lock();
  const Line *kept = aza_snap_hold(talk_lines(t, LIVE, &n)[0]);
  az_unlock();
  engine_pause(NULL, NULL), engine_resume(NULL, NULL);
  world_say(1, "after");
  SOON(line_saying(t, "after"));
  az_lock(), CHECK(talk_lines(t, LIVE, &n)[0] == kept), az_unlock();
  aza_snap_drop(kept);
  SOON(talk_days(t, W.all[700].at));                          // a page of ten months: read aside, and then it is known
  closed(t);
  account_ends();
}

static void check_more(void) {
  world(1500);
  // Before anybody opens it: read once, let go of, and there in the frame it is opened in.
  az_lock(), talk_warm(), az_unlock();
  SOON(talk_of(ROOM, NULL) && talk_of(ROOM, NULL)->rows && !talk_of(ROOM, NULL)->feed);
  az_lock();
  Talk *t = talk_open(ROOM, TALK_ROOM, NULL);
  int n;
  const Line *const *all = talk_lines(t, LIVE, &n);
  CHECK(!talk_ready(t) && n > 50);
  az_unlock();
  SOON(talk_ready(t));

  // Pins, and several sent on in their order.
  az_lock();
  const Item *two[2] = {};
  all = talk_lines(t, LIVE, &n);
  for (int i = 0; i < n; i++) if (all[i]->kind == LINE_MESSAGE && !all[i]->photo_count && all[i]->item->m.said == SAID_TEXT) two[0] = two[1], two[1] = all[i]->item;
  const char *pin[1] = {strdup(two[1]->m.event)};
  chat.pinned = pin, chat.pinned_count = 1, chats_turn++;
  all = talk_lines(t, LIVE, &n);
  int pinned = 0;
  for (int i = 0; i < n; i++) if (all[i]->pinned) pinned++, CHECK(!strcmp(all[i]->item->m.event, pin[0]));
  CHECK(pinned == 1);
  talk_forward_many(ROOM, two, 2, "!other:example.org");
  talk_pin(t, two[0], true);
  char *root = strdup(two[1]->m.event), *first = NULL, *second = NULL;
  asprintf(&first, "\"eventId\":\"%s\",\"to\":\"!other:example.org\"", two[0]->m.event), asprintf(&second, "\"eventId\":\"%s\",\"to\"", two[1]->m.event);
  az_unlock();
  SOON(did(first) && did(second) && did("\"pinned\":true") && busy_now == 0);
  pthread_mutex_lock(&W.lock);
  CHECK(strstr(W.did.at, first) < strstr(W.did.at, second));
  pthread_mutex_unlock(&W.lock);

  // A thread: what it is about stands first, from the chat itself until its own rows are here, and only there; how many answers; and then those.
  az_lock();
  Talk *in = talk_open(ROOM, TALK_THREAD, root);
  all = talk_lines(in, LIVE, &n);
  CHECK(n == 2 && all[0]->item && !strcmp(all[0]->item->m.event, root) && all[1]->kind == LINE_REPLIES);
  az_unlock();
  SOON(talk_ready(in));
  az_lock();
  all = talk_lines(in, LIVE, &n);
  CHECK(n > 3 && !strcmp(all[0]->item->m.event, root) && all[0]->in_thread && all[1]->kind == LINE_REPLIES && all[1]->more > 1 && talk_pages(in) == 1 && !strcmp(talk_root(in), root));
  for (int i = 2; i < n; i++) CHECK(!all[i]->item || !all[i]->item->m.event || strcmp(all[i]->item->m.event, root));
  Draft *d = draft(ROOM, root);
  draft_set(d, "an answer", 9, 9);
  draft_send(d, in);
  CHECK(line_saying(in, "an answer") && !line_saying(t, "an answer"));
  az_unlock();
  SOON(did("\"threadRoot\":") && did("an answer"));
  Talk *pins;
  az_lock(), pins = talk_open(ROOM, TALK_PINNED, NULL), az_unlock();
  SOON(talk_ready(pins) && talk_items(pins, &n) && n > 10);
  closed(pins), closed(in), closed(t);
  free((char *)pin[0]), free(root), free(first), free(second);
  chat.pinned = NULL, chat.pinned_count = 0;
  account_ends();
}

static int by_size(const void *a, const void *b) { double x = *(const double *)a, y = *(const double *)b; return x < y ? -1 : x > y; }
static double middle(double *all, int n) { qsort(all, (size_t)n, sizeof *all, by_size); return all[n / 2]; }   // the Mac is shared: the mean says more of the others
static void bench(void) {
  world(1 << 20);
  for (int warm = 0; warm < 2; warm++) {
    double a = now_us();
    az_lock();
    Talk *t = talk_open(ROOM, TALK_ROOM, NULL);
    talk_view(t, &(View){true, true, false, NULL, NULL});
    az_unlock();
    while (true) { az_lock(); bool r = talk_ready(t); az_unlock(); if (r) break; usleep(20); }
    double b = now_us();
    az_lock();
    int n;
    talk_lines(t, LIVE, &n);
    double c = now_us();
    az_unlock();
    printf("%s: %.0f us until the rows are there (table of %d pages), %.0f us from them to %d lines\n", warm ? "opened again" : "opened", b - a, t->page_count, c - b, n);
    if (warm) {
      malloc_statistics_t was, now;
      malloc_zone_statistics(NULL, &was);
      static double took[512], until[256], frame[256];
      int count = 0;
      for (int i = t->page_count - 1; i >= 0 && count < 512; i--, count++) {
        double x = now_us();
        az_lock();
        talk_lines(t, talk_page(t, i), &n);
        az_unlock();
        took[count] = now_us() - x;
      }
      usleep(100000);
      malloc_zone_statistics(NULL, &now);
      printf("a page not read ahead: %.0f us, 99 of 100 below %.0f; %d kept: %.1f MB\n", middle(took, count), took[count * 99 / 100], t->kept, (double)(now.size_in_use - was.size_in_use) / 1048576);
      for (int i = 0; i < 256; i++) {
        char text[32];
        snprintf(text, sizeof text, "arrives %d", i);
        double x = now_us();
        world_say(1, text);
        for (bool there = false; !there; usleep(5)) {
          az_lock();
          double y = now_us();
          int64_t changed[8];
          bool quiet;
          talk_changes(t, changed, 8, &quiet);
          there = line_saying(t, text);
          if (there) frame[i] = now_us() - y, until[i] = now_us() - x;
          az_unlock();
        }
      }
      printf("a message that arrives: %.0f us until its line is there, %.0f us of that in the frame\n", middle(until, 256), middle(frame, 256));
    }
    closed(t);
    if (!warm) usleep(700000);
  }
}

int main(int argc, char **argv) {
  pthread_mutexattr_t a;
  pthread_mutexattr_init(&a), pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE), pthread_mutex_init(&big, &a);
  aside = aza_pool_new("aside", 1);
  pthread_create(&runs, NULL, engine_runs, NULL);
  engine_open("here", (const uint8_t[32]){}, true, NULL, NULL);
  for (int i = 0; i < 10000 && !({ az_lock(); bool o = engine_now(); az_unlock(); o; }); i++) usleep(100);
  bool only = argc > 2;
  if (argc > 3) seed = mixed((uint64_t)atoi(argv[3]), 9);
#define RUN(name, call) do { if (!only || !strcmp(argv[2], name)) { double x = now_us(); call; printf("%s: good, %.1f s\n", name, (now_us() - x) / 1e6); fflush(stdout); } } while (0)
  if (argc > 1 && !strcmp(argv[1], "bench")) return bench(), 0;
  RUN("places", check_places());
  RUN("sending", check_sending());
  RUN("deleting", check_deleting());
  RUN("drafts", check_drafts());
  RUN("people", check_people());
  RUN("files", check_files_stay());
  RUN("links", check_links());
  RUN("more", check_more());
  RUN("days", check_days());
  RUN("model", check_model(argc > 1 && atoi(argv[1]) ? atoi(argv[1]) : 10000));
  return 0;
}
#endif
