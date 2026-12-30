// What macOS's C library has and WASI's doesn't; blocks; and work that is done once whoever asked for it has returned (base/task.h, dispatch) without a thread.
#include "task.h"
#include "ui.h"
#include <copyfile.h>
#include <dispatch/dispatch.h>
#include <removefile.h>
#include <sys/stat.h>

JS_CALL(soon) void js_soon(double ms);                        // calls web_work after so long
JS_CALL(now) double js_now(void);                             // milliseconds since the page began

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

void tzset(void) {}
int mkpath_np(const char *path, int mode) {
  char at[1024];
  snprintf(at, sizeof at, "%s", path);
  for (char *s = at + 1; *s; s++) if (*s == '/') *s = 0, mkdir(at, 0700), *s = '/';
  return mkdir(at, 0700);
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

// ---- work
typedef struct Work { struct Work *next; double at; uint64_t turn; AzaWork run; void *context; } Work;
static Work *first;
static uint64_t turns;
static bool runs;
static void put(double ms, AzaWork run, void *context) {      // by when it is due, and else as it came
  Work *w = malloc(sizeof *w), **to = &first;
  *w = (Work){.at = js_now() + ms, .turn = ++turns, .run = run, .context = context};
  while (*to && (*to)->at <= w->at) to = &(*to)->next;
  w->next = *to, *to = w;
  if (first == w && !runs) js_soon(ms);
}
__attribute__((export_name("web_work"))) void web_work(void) {
  double until = js_now() + 6;                                // what is left of a frame is the frame's
  runs = true;
  while (first && first->at <= js_now() && js_now() < until) {
    Work *w = first;
    first = w->next;
    w->run(w->context);
    free(w);
  }
  runs = false;
  if (first) js_soon(first->at > js_now() ? first->at - js_now() : 0);
}
static void runs_block(void *of) { dispatch_block_t f = of; f(); _Block_release(f); }
dispatch_queue_t dispatch_queue_create(const char *name, void *how) { return (dispatch_queue_t)1; }
void dispatch_async(dispatch_queue_t q, dispatch_block_t f) { put(0, runs_block, _Block_copy(f)); }
void dispatch_after(dispatch_time_t when, dispatch_queue_t q, dispatch_block_t f) { put((double)when / 1e6, runs_block, _Block_copy(f)); }

struct AzaPool { bool closed; };
struct AzaThread { int none; };
struct AzaSignal { bool raised, due; AzaWork run; void *of; };
AzaPool *aza_pool_new(const char *name, uint32_t most) { return calloc(1, sizeof(AzaPool)); }
bool aza_run(AzaPool *p, AzaWork work, void *context) { return aza_run_later(p, 0, work, context); }
bool aza_run_later(AzaPool *p, uint32_t ms, AzaWork work, void *context) { return p->closed ? false : (put(ms, work, context), true); }
void aza_pool_stop(AzaPool *p) { p->closed = true; }
void aza_pool_close(AzaPool *p) { p->closed = true; }
void aza_together(AzaPool *p, const AzaWork *work, void *const *contexts, size_t count) { for (size_t i = 0; i < count; i++) work[i](contexts[i]); }
AzaSignal *aza_signal_new(void) { return calloc(1, sizeof(AzaSignal)); }
void aza_signal_free(AzaSignal *s) { free(s); }
static void raised(void *of) { AzaSignal *s = of; s->due = false, s->run(s->of); }
void aza_raise(AzaSignal *s) {
  s->raised = true;
  if (s->run && !s->due) s->due = true, put(0, raised, s);
}
void web_on_raise(AzaSignal *s, AzaWork run, void *of) { s->run = run, s->of = of; if (s->raised) aza_raise(s); }
bool aza_wait(AzaSignal *s, AzaCancel *c, uint32_t ms) { bool was = s->raised; return s->raised = false, was; }   // nothing can come while this waits
AzaThread *aza_thread_new(const char *name, AzaHaste haste, AzaWork work, void *context) { return put(0, work, context), calloc(1, sizeof(AzaThread)); }
void aza_thread_join(AzaThread *t) { free(t); }

struct AzaCancel { int holds; bool on; AzaCancel *parent; AzaStop *stops; };
AzaCancel *aza_cancel_new(AzaCancel *parent) { AzaCancel *c = calloc(1, sizeof *c); return *c = (AzaCancel){1, false, aza_cancel_hold(parent), NULL}, c; }
AzaCancel *aza_cancel_hold(AzaCancel *c) { if (c) c->holds++; return c; }
void aza_cancel_drop(AzaCancel *c) { if (c && !--c->holds) aza_cancel_drop(c->parent), free(c); }
void aza_cancel(AzaCancel *c) { c->on = true; for (AzaStop *s; (s = c->stops);) c->stops = s->next, s->on = false, s->stop(s->context); }
bool aza_cancelled(const AzaCancel *c) { return c && (c->on || aza_cancelled(c->parent)); }
void aza_on_cancel(AzaCancel *c, AzaStop *s) { if (aza_cancelled(c)) return s->stop(s->context); s->on = true, s->next = c->stops, c->stops = s; }
void aza_uncancel(AzaCancel *c, AzaStop *s) { for (AzaStop **at = &c->stops; *at; at = &(*at)->next) if (*at == s) { *at = s->next; break; } s->on = false; }
bool aza_sleep(AzaCancel *c, uint32_t ms) { return !aza_cancelled(c); }

// pthread_create: WASI has none to give. What an app starts one for is done as work.
typedef struct { void *(*run)(void *); void *of; } Started;
static void starts(void *of) { Started s = *(Started *)of; free(of); s.run(s.of); }
int web_thread(pthread_t *t, const pthread_attr_t *how, void *(*run)(void *), void *of) {
  Started *s = malloc(sizeof *s);
  *s = (Started){run, of};
  return put(0, starts, s), 0;
}
