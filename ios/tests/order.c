// See order.h.
#define ORDER_ITSELF
#include "order.h"
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

enum { FREE, SIM, PAUSE };
static int mode;
static uint64_t seed, first_seed;
static uint64_t next(uint64_t *s) {                           // splitmix
  uint64_t z = *s += 0x9e3779b97f4a7c15u;
  z = (z ^ z >> 30) * 0xbf58476d1ce4e5b9u, z = (z ^ z >> 27) * 0x94d049bb133111ebu;
  return z ^ z >> 31;
}

// ==== one at a time ================================================================================

typedef enum { GOES, WAITS, ENDED } Is;
typedef struct Thread {
  Is is;
  const void *on;                                             // a lock, a signal, a thread's end; NULL: only the time
  uint64_t until;                                             // UINT64_MAX: for ever
  bool woken;                                                 // by whom it waited for, not by the time
  uint64_t rank;
  pthread_t self;
  pthread_cond_t turn;
  void *(*run)(void *);
  void *of, *gave;
  int number;
  bool detached;
} Thread;
typedef struct { const void *at; Thread *owner; int deep; bool again; uint8_t once; } Lock;   // again: may be taken twice by the same
enum { THREADS = 4096, LOCKS = 1 << 16 };
static pthread_mutex_t all = PTHREAD_MUTEX_INITIALIZER;       // round what follows: whoever runs has it only for a moment
static Thread *threads[THREADS], *now;
static int thread_n;
static Lock locks[LOCKS];
static uint64_t ns = 1, steps, changes[4];                    // changes: at these steps whoever runs becomes the last
static uint64_t print = 0xcbf29ce484222325u;                  // of who went on when: two runs that are the same have the same
static uint32_t one_in;                                       // how often another is chosen; 0: by rank
static _Thread_local Thread *me;

static Lock *lock_of(const void *at) {
  for (uint32_t i = (uint32_t)(((uintptr_t)at >> 3) * 2654435761u) & (LOCKS - 1);; i = (i + 1) & (LOCKS - 1))
    if (!locks[i].at || locks[i].at == at) return locks[i].at = at, locks + i;
}
static void say_all(const char *what) {
  fprintf(stderr, "order %llu: %s, after %llu steps and %.3f s\n", (unsigned long long)first_seed, what, (unsigned long long)steps, (double)ns / 1e9);
  for (int i = 0; i < thread_n; i++)
    if (threads[i]->is != ENDED) {
      Lock *l = threads[i]->on ? lock_of(threads[i]->on) : NULL;
      fprintf(stderr, "  thread %d %s %p%s%d\n", i, threads[i]->is == GOES ? "goes" : "waits for", threads[i]->on, l && l->owner ? ", which has thread " : ", ", l && l->owner ? l->owner->number : 0);
    }
}
// Who goes on. With `all`.
static Thread *choose(void) {
  for (;;) {
    int n = 0;
    uint64_t soonest = UINT64_MAX;
    Thread *best = NULL;
    for (int i = 0; i < thread_n; i++) {
      Thread *t = threads[i];
      if (t->is == WAITS && t->until <= ns) t->is = GOES, t->on = NULL;
      if (t->is == WAITS && t->until < soonest) soonest = t->until;
      if (t->is != GOES) continue;
      n++;
      if (one_in ? next(&seed) % (uint64_t)n == 0 : !best || t->rank > best->rank) best = t;
    }
    if (best) return best;
    if (soonest == UINT64_MAX) say_all("nobody can go on"), abort();
    ns = soonest;
  }
}
static void go(Thread *t) {                                   // with `all`; comes back when it is this thread's turn
  Thread *was = me;
  if (t != now) print = (print ^ (steps << 12 | (uint64_t)t->number)) * 0x100000001b3u;
  if (t != now) now = t, pthread_cond_signal(&t->turn);
  if (was->is == ENDED) return;
  while (now != was) pthread_cond_wait(&was->turn, &all);
}
static void step(bool may) {                                  // with `all`: maybe somebody else first
  steps++, ns += 1000;
  if (!one_in) {
    for (int i = 0; i < 4; i++) if (changes[i] == steps) me->rank = (uint64_t)(4 - i);   // below all that are drawn
    changes[steps & 3] = changes[steps & 3] > steps ? changes[steps & 3] : steps + 1 + next(&seed) % 20000;
    if (may) go(choose());
  } else if (may && next(&seed) % one_in == 0) go(choose());
}
static bool block(const void *on, uint64_t until) {           // with `all`. Whether it was woken before the time was up
  me->is = WAITS, me->on = on, me->until = until, me->woken = false;
  go(choose());
  return me->woken;
}
static void wake(const void *on, bool everybody) {
  Thread *one = NULL;
  int n = 0;
  for (int i = 0; i < thread_n; i++) {
    Thread *t = threads[i];
    if (t->is != WAITS || t->on != on) continue;
    if (everybody) t->is = GOES, t->on = NULL, t->woken = true;
    else if (next(&seed) % (uint64_t)++n == 0) one = t;
  }
  if (one) one->is = GOES, one->on = NULL, one->woken = true;
}
static void take(Lock *l) {
  if (l->owner == me) {
    if (!l->again) say_all("a lock is taken twice by the same thread"), abort();
    l->deep++;
    return;
  }
  while (l->owner) block(l->at, UINT64_MAX);
  l->owner = me, l->deep = 1;
}
static void give(Lock *l) {
  if (l->owner != me) say_all("a lock is given back by somebody else"), abort();
  if (--l->deep) return;
  l->owner = NULL;
  wake(l->at, true);                                          // whoever comes first has it, as on the Mac
}
static Thread *thread_new(void) {
  if (thread_n == THREADS) {                                  // those that are over make room
    int n = 0;
    for (int i = 0; i < thread_n; i++) if (threads[i]->is != ENDED || !threads[i]->detached) threads[n++] = threads[i];
    if (n == THREADS) abort();
    thread_n = n;
  }
  Thread *t = calloc(1, sizeof *t);
  pthread_cond_init(&t->turn, NULL);
  t->rank = (next(&seed) >> 1) + 5, t->number = thread_n;
  return threads[thread_n++] = t;
}
static void order_ends(void) { fprintf(stderr, "order %llu: print %016llx, %llu steps, %.6f s, %d threads\n", (unsigned long long)first_seed, (unsigned long long)print, (unsigned long long)steps, (double)ns / 1e9, thread_n); }
__attribute__((constructor)) static void order_begins(void) {
  const char *how = getenv("ORDER");
  if (!how) return;
  mode = !strncmp(how, "sim:", 4) ? SIM : !strncmp(how, "pause:", 6) ? PAUSE : FREE;
  if (!mode) return;
  seed = first_seed = strtoull(strchr(how, ':') + 1, NULL, 10);
  static const uint32_t often[] = {0, 0, 1, 2, 8, 64, 512, 4096};
  one_in = often[next(&seed) & 7];
  for (int i = 0; i < 4; i++) changes[i] = 1 + next(&seed) % 20000;
  if (mode == SIM) me = now = thread_new(), me->self = pthread_self();
  if (mode == SIM && getenv("ORDER_PRINT")) atexit(order_ends);
}

// ==== pauses =======================================================================================

static void pauses(void) {
  static _Atomic uint64_t many;
  static _Thread_local uint64_t mine;
  if (!mine) mine = first_seed * 1000003 + atomic_fetch_add(&many, 1) + 1;
  uint64_t r = next(&mine);
  if (r % 64 == 0) sched_yield();                             // rare enough: a single look at a chat takes thousands of locks, and on a busy Mac each of these is long
  if (r % 512 == 1) usleep((useconds_t)(r >> 32) % 300);
  if (r % 16384 == 2) usleep((useconds_t)(r >> 32) % 20000);
}
void order_hand_over(void) {
  if (mode == PAUSE) pauses();
  if (mode != SIM) return;
  pthread_mutex_lock(&all), step(true), pthread_mutex_unlock(&all);
}

// ==== what is called instead =======================================================================

#define SIMPLY(real, ...) if (mode != SIM) { if (mode == PAUSE) pauses(); return real; } pthread_mutex_lock(&all); __VA_ARGS__; pthread_mutex_unlock(&all); return 0
int order_lock(pthread_mutex_t *m) { SIMPLY(pthread_mutex_lock(m), step(true); take(lock_of(m))); }
int order_unlock(pthread_mutex_t *m) {
  if (mode != SIM) { int bad = pthread_mutex_unlock(m); if (mode == PAUSE) pauses(); return bad; }
  pthread_mutex_lock(&all), give(lock_of(m)), step(true), pthread_mutex_unlock(&all);
  return 0;
}
int order_mutex_init(pthread_mutex_t *m, const pthread_mutexattr_t *a) {
  int kind = 0;
  if (a) pthread_mutexattr_gettype(a, &kind);
  if (mode == SIM) { pthread_mutex_lock(&all); Lock *l = lock_of(m); *l = (Lock){.at = m, .again = kind == PTHREAD_MUTEX_RECURSIVE}; pthread_mutex_unlock(&all); }
  return pthread_mutex_init(m, a);
}
int order_mutex_destroy(pthread_mutex_t *m) {
  if (mode == SIM) {
    pthread_mutex_lock(&all);
    if (lock_of(m)->owner) say_all("a lock is thrown away that somebody has"), abort();
    pthread_mutex_unlock(&all);
  }
  return pthread_mutex_destroy(m);
}
int order_cond_init(pthread_cond_t *c, const pthread_condattr_t *a) { return pthread_cond_init(c, a); }
int order_cond_destroy(pthread_cond_t *c) { return pthread_cond_destroy(c); }
int order_signal(pthread_cond_t *c) { SIMPLY(pthread_cond_signal(c), wake(c, false); step(true)); }
int order_broadcast(pthread_cond_t *c) { SIMPLY(pthread_cond_broadcast(c), wake(c, true); step(true)); }
static int waits(pthread_cond_t *c, pthread_mutex_t *m, uint64_t for_ns) {
  pthread_mutex_lock(&all);
  Lock *l = lock_of(m);
  int deep = l->deep;
  if (l->owner != me) say_all("waits without the lock"), abort();
  l->owner = NULL, l->deep = 0;
  wake(m, true);
  bool woken = block(c, for_ns == UINT64_MAX ? UINT64_MAX : ns + for_ns);
  take(l);
  l->deep = deep;
  pthread_mutex_unlock(&all);
  return woken ? 0 : 60;                                      // ETIMEDOUT
}
int order_wait(pthread_cond_t *c, pthread_mutex_t *m) { return mode == SIM ? waits(c, m, UINT64_MAX) : pthread_cond_wait(c, m); }
int order_wait_for(pthread_cond_t *c, pthread_mutex_t *m, const struct timespec *t) {
  return mode == SIM ? waits(c, m, (uint64_t)t->tv_sec * 1000000000 + (uint64_t)t->tv_nsec) : pthread_cond_timedwait_relative_np(c, m, t);
}
static void *runs(void *of) {
  Thread *t = me = of;
  pthread_mutex_lock(&all);
  while (now != t) pthread_cond_wait(&t->turn, &all);
  pthread_mutex_unlock(&all);
  void *gave = t->run(t->of);
  pthread_mutex_lock(&all);
  t->is = ENDED, t->gave = gave;
  wake(t, true);
  go(choose());
  pthread_mutex_unlock(&all);
  return gave;
}
int order_create(pthread_t *out, const pthread_attr_t *a, void *(*run)(void *), void *of) {
  if (mode != SIM) { if (mode == PAUSE) pauses(); return pthread_create(out, a, run, of); }
  pthread_mutex_lock(&all);
  Thread *t = thread_new();
  t->run = run, t->of = of;
  int state = PTHREAD_CREATE_JOINABLE;
  if (a) pthread_attr_getdetachstate(a, &state);
  t->detached = state == PTHREAD_CREATE_DETACHED;
  int bad = pthread_create(&t->self, a, runs, t);
  if (bad) t->is = ENDED; else *out = t->self;
  step(true);
  pthread_mutex_unlock(&all);
  return bad;
}
int order_join(pthread_t t, void **out) {
  if (mode == SIM) {
    pthread_mutex_lock(&all);
    Thread *its = NULL;
    for (int i = 0; i < thread_n; i++) if (pthread_equal(threads[i]->self, t) && !threads[i]->detached) its = threads[i];
    while (its && its->is != ENDED) block(its, UINT64_MAX);
    if (its) its->detached = true;
    pthread_mutex_unlock(&all);
  }
  return pthread_join(t, out);
}
int order_once(pthread_once_t *once, void (*f)(void)) {
  if (mode != SIM) return pthread_once(once, f);
  pthread_mutex_lock(&all);
  Lock *l = lock_of(once);
  while (l->once == 1) block(once, UINT64_MAX);
  if (!l->once) {
    l->once = 1;
    pthread_mutex_unlock(&all);
    f();
    pthread_mutex_lock(&all);
    lock_of(once)->once = 2;
    wake(once, true);
  }
  pthread_mutex_unlock(&all);
  return 0;
}
int order_usleep(useconds_t us) { SIMPLY(usleep(us), block(NULL, ns + (uint64_t)us * 1000)); }
int order_nanosleep(const struct timespec *t, struct timespec *left) { SIMPLY(nanosleep(t, left), block(NULL, ns + (uint64_t)t->tv_sec * 1000000000 + (uint64_t)t->tv_nsec)); }

// Some hour of the 30th of December 2026: another seed, another hour, and midnight in some.
uint64_t order_clock_ns(clockid_t which) {
  if (mode != SIM || which == CLOCK_THREAD_CPUTIME_ID || which == CLOCK_PROCESS_CPUTIME_ID) return clock_gettime_nsec_np(which);
  pthread_mutex_lock(&all);
  uint64_t at = ns;
  pthread_mutex_unlock(&all);
  return which == CLOCK_REALTIME ? 1798588799000000000u + first_seed % 97 * 900 * 1000000000u + at : at;
}
int order_clock(clockid_t which, struct timespec *out) {
  if (mode != SIM || which == CLOCK_THREAD_CPUTIME_ID || which == CLOCK_PROCESS_CPUTIME_ID) return clock_gettime(which, out);
  uint64_t at = order_clock_ns(which);
  *out = (struct timespec){(time_t)(at / 1000000000), (long)(at % 1000000000)};
  return 0;
}
void order_random(void *out, size_t n) {
  if (mode != SIM) return arc4random_buf(out, n);
  pthread_mutex_lock(&all);
  for (uint8_t *b = out; n--;) *b++ = (uint8_t)next(&seed);
  pthread_mutex_unlock(&all);
}
