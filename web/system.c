// What macOS's C library has and WASI's doesn't; blocks; and work that is done once whoever asked for it has returned (base/task.h, dispatch) without a thread.
#include "task.h"
#ifndef WEB_ENGINE                                            // the engine's worker has these threads too, and nothing to draw
#include "ui.h"
#endif
#include <copyfile.h>
#include <errno.h>
#include <dispatch/dispatch.h>
#include <removefile.h>
#include <sys/stat.h>

JS_CALL(soon) void js_soon(double ms);                        // asks web_next for work after so long
JS_CALL(now) double js_now(void);                             // milliseconds since the page began
JS_CALL(park) void js_park(const void *at, double ms);        // waits: until js_unpark of the same, or so long; below 0: for ever
JS_CALL(unpark) void js_unpark(const void *at);
JS_CALL(rest) void js_rest(void);                             // waits: whatever else the page has to do comes first

char *strcasestr(const char *s, const char *what) {
  size_t n = strlen(what);
  for (; *s; s++) if (!strncasecmp(s, what, n)) return (char *)s;
  return n ? NULL : (char *)s;
}
char *strnstr(const char *s, const char *what, size_t n) {
  size_t m = strlen(what);
  for (size_t i = 0; m <= n && i <= n - m && (s[i] || !m); i++) if (!strncmp(s + i, what, m)) return (char *)s + i;
  return NULL;
}
int copyfile(const char *from, const char *to, void *state, uint32_t how) {
  FILE *a = fopen(from, "rb"), *b = a ? fopen(to, "wb") : NULL;
  char some[4096];
  for (size_t n; b && (n = fread(some, 1, sizeof some, a));) fwrite(some, 1, n, b);
  if (a) fclose(a);
  if (b) fclose(b);
  return b ? 0 : -1;
}
int removefile(const char *path, void *state, uint32_t how) { return remove(path); }

int mergesort(void *of, size_t n, size_t size, int (*order)(const void *, const void *)) {   // what is alike stays in the order it was in
  if (n < 2) return 0;
  char *at = of, *all = malloc(n * size), *out = all;
  size_t half = n / 2;
  mergesort(at, half, size, order), mergesort(at + half * size, n - half, size, order);
  char *a = at, *a_end = at + half * size, *b = a_end, *b_end = at + n * size;
  while (a < a_end || b < b_end) {
    bool first = b == b_end || (a < a_end && order(a, b) <= 0);
    memcpy(out, first ? a : b, size), out += size;
    if (first) a += size; else b += size;
  }
  memcpy(at, all, n * size), free(all);
  return 0;
}

void tzset(void) {}
int mkpath_np(const char *path, int mode) {
  char at[1024];
  snprintf(at, sizeof at, "%s", path);
  for (char *s = at + 1; *s; s++) if (*s == '/') *s = 0, mkdir(at, 0700), *s = '/';
  struct stat is;
  return mkdir(at, 0700) && stat(at, &is) ? ENOENT : 0;         // as macOS' own: 0, or what went wrong
}

// ---- blocks: made on the stack, copied to the heap by whoever keeps one
typedef struct { unsigned long reserved, size; void (*copy)(void *, const void *); void (*drop)(const void *); } Described;
typedef struct { void *isa; int flags, reserved; void (*run)(void *, ...); Described *is; } Blocked;
enum { HAS_COPY = 1 << 25, ON_HEAP = 1 << 24, IS_GLOBAL = 1 << 28 };
void *_NSConcreteStackBlock[32], *_NSConcreteGlobalBlock[32], *_NSConcreteMallocBlock[32];
void *_Block_copy(const void *of) {
  const Blocked *b = of;
  if (!b || b->flags & IS_GLOBAL) return (void *)b;
  if (b->flags & ON_HEAP) return ((Blocked *)b)->reserved++, (void *)b;
  Blocked *c = malloc(b->is->size);
  memcpy(c, b, b->is->size);
  c->flags |= ON_HEAP, c->reserved = 1, c->isa = _NSConcreteMallocBlock;
  if (c->flags & HAS_COPY) c->is->copy(c, b);
  return c;
}
void _Block_release(const void *of) {
  Blocked *b = (void *)of;
  if (!b || !(b->flags & ON_HEAP) || --b->reserved > 0) return;
  if (b->flags & HAS_COPY) b->is->drop(b);
  free(b);
}
void _Block_object_assign(void *to, const void *from, const int how) { *(void **)to = how & 7 ? _Block_copy(from) : (void *)from; }
void _Block_object_dispose(const void *of, const int how) { if (how & 7) _Block_release(of); }

// ---- threads. Each has a stack of its own in here, and Chrome lets C stop in the middle of a call to the page and go on once that has answered (WebAssembly.Suspending).
// So a "thread" goes on until it waits for something, and only one is at it at any time.

static int self_;                                             // whose turn it is; 0: the page's own, an event, which can't wait
static double turn_from;
int web_self(void) { return self_ ? self_ : 1; }
__attribute__((export_name("web_be"))) void web_be(int who) { self_ = who; }
int web_leaves(void) { return self_; }
void web_is_back(int who) { self_ = who, turn_from = js_now(); }
#define WAITS WEB_WAITS
__attribute__((noinline)) static void parks(const void *at, double ms) { WAITS(js_park(at, ms)); }
__attribute__((noinline)) static void rests(void) { WAITS(js_rest()); }

int web_mutex_lock(WebMutex *m) {
#ifdef WEB_ENGINE
  if (self_ > 1 && js_now() - turn_from > 8) rests();         // messages from the tabs, and the network, come in between
#endif
  while (m->by) {
    if (!self_) return fprintf(stderr, "an event had to wait for a lock\n"), 1;
    m->waits++, parks(m, -1), m->waits--;
  }
  return m->by = web_self(), 0;
}
int web_mutex_unlock(WebMutex *m) {
  m->by = 0;
  if (m->waits) js_unpark(m);
  return 0;
}
int web_cond_wait(WebCond *c, WebMutex *m) {
  if (!self_) return 1;
  web_mutex_unlock(m);
  c->waits++, parks(c, -1), c->waits--;
  return web_mutex_lock(m);
}
int web_cond_wait_for(WebCond *c, WebMutex *m, const struct timespec *most) {
  if (!self_) return 1;
  web_mutex_unlock(m);
  c->waits++, parks(c, (double)most->tv_sec * 1e3 + (double)most->tv_nsec / 1e6), c->waits--;
  return web_mutex_lock(m);
}
int web_cond_broadcast(WebCond *c) {
  if (c->waits) js_unpark(c);
  return 0;
}

#ifndef WEB_ENGINE
// The engine's lock. Events come between threads that have it: the page asks web_busy first.
static struct { int by, deep, waits; } big;
void az_lock(void) {
  int me = web_self();
  if (big.by == me && big.deep) return (void)big.deep++;
  if (self_ > 1 && js_now() - turn_from > 4) rests();         // a frame is due
  while (big.deep) {
    if (!self_) return (void)fprintf(stderr, "an event had to wait for the lock\n");
    big.waits++, parks(&big, -1), big.waits--;
  }
  big.by = me, big.deep = 1;
}
void az_unlock(void) {
  if (!big.deep || --big.deep) return;
  big.by = 0;
  if (big.waits) js_unpark(&big);
}
bool az_locked(void) { return big.deep && big.by == web_self(); }
__attribute__((export_name("web_busy"))) int web_busy(void) { return big.deep; }
#endif

struct AzaPool { bool closed; uint32_t most, runs, left; int waits; };   // `left`: to be done, or at it
typedef struct Work { struct Work *next; double at; uint64_t turn; AzaWork run; void *context; AzaPool *pool; } Work;
static Work *first;
static void put(AzaPool *pool, double ms, AzaWork run, void *context) {   // by when it is due, and else as it came
  Work *w = malloc(sizeof *w), **to = &first;
  *w = (Work){.at = js_now() + ms, .run = run, .context = context, .pool = pool};
  if (pool) pool->left++;
  while (*to && (*to)->at <= w->at) to = &(*to)->next;
  w->next = *to, *to = w;
  js_soon(ms);
}
__attribute__((export_name("web_next"))) Work *web_next(void) {   // what is to be run now. NULL: nothing yet
  double now = js_now();
  for (Work **at = &first; *at && (*at)->at <= now; at = &(*at)->next) {
    Work *w = *at;
    if (w->pool && w->pool->most && w->pool->runs >= w->pool->most) continue;
    if (w->pool) w->pool->runs++;
    return *at = w->next, w;
  }
  if (first && first->at > now) js_soon(first->at - now);
  return NULL;
}
__attribute__((export_name("web_run"))) void web_run(Work *w) {   // on a stack of its own
  static int last = 1;
  self_ = last = last >= INT32_MAX - 1 ? 2 : last + 1;        // 1 is whoever draws
  turn_from = js_now();
  w->run(w->context);
  if (w->pool && (w->pool->runs--, !--w->pool->left) && w->pool->waits) js_unpark(w->pool);
  free(w);
  self_ = 0;
  if (first) js_soon(0);                                      // it may have waited for this one
}
enum { STACK = 1 << 19 };
__attribute__((export_name("web_stack"))) char *web_stack(void) { return (char *)aligned_alloc(16, STACK) + STACK; }

static void runs_block(void *of) { dispatch_block_t f = of; f(); _Block_release(f); }
static AzaPool queues[16] = {[0 ... 15] = {.most = 1}};
dispatch_queue_t dispatch_queue_create(const char *name, void *how) { static int n; return (dispatch_queue_t)(queues + (n++ & 15)); }
void dispatch_async(dispatch_queue_t q, dispatch_block_t f) { put((AzaPool *)q, 0, runs_block, _Block_copy(f)); }
void dispatch_after(dispatch_time_t when, dispatch_queue_t q, dispatch_block_t f) { put((AzaPool *)q, (double)when / 1e6, runs_block, _Block_copy(f)); }

struct AzaThread { AzaWork run; void *of; bool over; };
struct AzaSignal { bool raised; int waits; };
AzaPool *aza_pool_new(const char *name, uint32_t most) { AzaPool *p = calloc(1, sizeof *p); return p->most = most, p; }
bool aza_run(AzaPool *p, AzaWork work, void *context) { return aza_run_later(p, 0, work, context); }
bool aza_run_later(AzaPool *p, uint32_t ms, AzaWork work, void *context) { return p->closed ? false : (put(p, ms, work, context), true); }
void aza_pool_stop(AzaPool *p) {                              // what was for later is done now
  p->closed = true;
  Work *now = NULL, **last = &now;
  for (Work **at = &first; *at;) {
    Work *w = *at;
    if (w->pool != p || w->at <= js_now()) { at = &w->next; continue; }
    *at = w->next, w->next = NULL, w->at = 0, *last = w, last = &w->next;
  }
  if (now) *last = first, first = now;
  if (p->left) js_soon(0);
  while (p->left && self_) p->waits++, parks(p, -1), p->waits--;
}
void aza_pool_close(AzaPool *p) { if (p) aza_pool_stop(p), self_ ? free(p) : (void)0; }
void aza_together(AzaPool *p, const AzaWork *work, void *const *contexts, size_t count) { for (size_t i = 0; i < count; i++) work[i](contexts[i]); }
AzaSignal *aza_signal_new(void) { return calloc(1, sizeof(AzaSignal)); }
void aza_signal_free(AzaSignal *s) { free(s); }
void aza_raise(AzaSignal *s) {
  s->raised = true;
  if (s->waits) js_unpark(s);
}
static void raises(void *s) { aza_raise(s); }
bool aza_wait(AzaSignal *s, AzaCancel *c, uint32_t ms) {
  if (!s->raised && self_ && !aza_cancelled(c)) {
    AzaStop stop = {.stop = raises, .context = s};
    if (c) aza_on_cancel(c, &stop);
    s->waits++, parks(s, ms == AZA_FOREVER ? -1 : ms), s->waits--;
    if (c) aza_uncancel(c, &stop);
  }
  bool was = s->raised && !aza_cancelled(c);
  return s->raised = false, was;
}
static void threads(void *of) { AzaThread *t = of; t->run(t->of); t->over = true, js_unpark(t); }
AzaThread *aza_thread_new(const char *name, AzaHaste haste, AzaWork work, void *context) {
  AzaThread *t = malloc(sizeof *t);
  *t = (AzaThread){work, context};
  return put(NULL, 0, threads, t), t;
}
void aza_thread_join(AzaThread *t) {
  while (!t->over && self_) parks(t, -1);
  if (t->over) free(t);
}

struct AzaCancel { int holds; bool on; AzaCancel *parent; AzaStop *stops; };
AzaCancel *aza_cancel_new(AzaCancel *parent) { AzaCancel *c = calloc(1, sizeof *c); return *c = (AzaCancel){1, false, aza_cancel_hold(parent), NULL}, c; }
AzaCancel *aza_cancel_hold(AzaCancel *c) { if (c) c->holds++; return c; }
void aza_cancel_drop(AzaCancel *c) { if (c && !--c->holds) aza_cancel_drop(c->parent), free(c); }
void aza_cancel(AzaCancel *c) { c->on = true; for (AzaStop *s; (s = c->stops);) c->stops = s->next, s->on = false, s->stop(s->context); }
bool aza_cancelled(const AzaCancel *c) { return c && (c->on || aza_cancelled(c->parent)); }
void aza_on_cancel(AzaCancel *c, AzaStop *s) { if (aza_cancelled(c)) return s->stop(s->context); s->on = true, s->next = c->stops, c->stops = s; }
void aza_uncancel(AzaCancel *c, AzaStop *s) { for (AzaStop **at = &c->stops; *at; at = &(*at)->next) if (*at == s) { *at = s->next; break; } s->on = false; }
bool aza_sleep(AzaCancel *c, uint32_t ms) {
  AzaSignal s = {};
  aza_wait(&s, c, ms);
  return !aza_cancelled(c);
}

typedef struct { void *(*run)(void *); void *of; } Started;
static void starts(void *of) { Started s = *(Started *)of; free(of); s.run(s.of); }
int web_thread(pthread_t *t, const pthread_attr_t *how, void *(*run)(void *), void *of) {
  Started *s = malloc(sizeof *s);
  *s = (Started){run, of};
  return put(NULL, 0, starts, s), 0;
}

#ifndef WEB_ENGINE
// Everything the page asks that takes a while to answer: the engine's store (engine.c).
JS_CALL(read) uint8_t *js_read(int what, const char *json, uint32_t *length);
__attribute__((noinline)) uint8_t *web_read(int what, const char *json, uint32_t *length) {   // from malloc. NULL: there is none, or an event asked, which can't wait
  uint8_t *out = NULL;
  *length = 0;
  if (self_) WAITS(out = js_read(what, json, length));
  return out;
}
JS_CALL(http) uint8_t *js_http(const char *url, uint32_t *length, int *status);
__attribute__((noinline)) uint8_t *web_http(const char *url, uint32_t *length, int *status) {
  uint8_t *out = NULL;
  *length = 0, *status = 0;
  if (self_) WAITS(out = js_http(url, length, status));
  return out;
}
#endif
