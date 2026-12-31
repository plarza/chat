// A test against the Rust engine: the same made-up input to both, many times, on every core of the machine.
#pragma once

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/sysctl.h>

#include "../../.deps/protocol/c/base/json.h"
#include "../../.deps/protocol/c/base/unicode.h"

bool oracle(const char *name, size_t name_length, const char *arg, size_t arg_length, char **out, size_t *out_length);
void oracle_free(char *at, size_t length);

typedef struct { uint64_t state; } Dice;
static inline uint64_t roll(Dice *d) {  // splitmix64
  uint64_t z = d->state += 0x9e3779b97f4a7c15;
  z = (z ^ z >> 30) * 0xbf58476d1ce4e5b9;
  z = (z ^ z >> 27) * 0x94d049bb133111eb;
  return z ^ z >> 31;
}
static inline size_t below(Dice *d, size_t n) { return n ? (size_t)(roll(d) % n) : 0; }
static inline bool chance(Dice *d, size_t in) { return below(d, in) == 0; }

// `make` writes the argument, as JSON; `ours` answers it.
typedef struct {
  const char *name;  // the oracle's
  size_t cases;
  void (*make)(Dice *d, AzaBuf *arg);
  void (*ours)(AzaBuf *out, const AzaJson *arg);
  void (*show)(AzaStr theirs, AzaStr ours);  // where they differ; may be NULL
  _Atomic size_t next, broke, wrong;
} Match;

static void say_bytes(AzaStr s, size_t at) {  // what's around there
  for (size_t i = at > 96 ? at - 96 : 0; i < s.length && i < at + 160; i++) {
    unsigned char c = (unsigned char)s.at[i];
    if (c < 32 || c == 127) printf("\\x%02x", c); else putchar(c);
  }
}

static bool one_match(Match *m, AzaBuf *arg, bool say) {
  char *theirs;
  size_t length;
  if (!oracle(m->name, strlen(m->name), arg->at, arg->length, &theirs, &length)) { m->broke++; return true; }
  AzaArena arena = {0};
  AzaBuf out = {0};
  m->ours(&out, aza_json_read(&arena, aza_all(arg), NULL));
  bool same = aza_same(aza_all(&out), aza_bytes(theirs, length));
  if (!same && say) {
    size_t at = 0;
    while (at < length && at < out.length && theirs[at] == out.at[at]) at++;
    printf("%s, from byte %zu\n   in: %.*s\n rust: ", m->name, at, (int)(arg->length < 4096 ? arg->length : 4096), arg->at);
    say_bytes(aza_bytes(theirs, length), at), printf("\n    c: "), say_bytes(aza_all(&out), at), printf("\n");
  }
  if (!same && say && m->show) m->show(aza_bytes(theirs, length), aza_all(&out));
  oracle_free(theirs, length);
  aza_free(&out), aza_arena_free(&arena);
  return same;
}

static void *match_thread(void *of) {
  Match *m = of;
  AzaBuf arg = {0};
  for (size_t i; (i = atomic_fetch_add(&m->next, 1)) < m->cases && m->wrong < 4;) {
    Dice d = {i * 0x2545f4914f6cdd1d + 7};
    aza_clear(&arg);
    m->make(&d, &arg);
    if (!one_match(m, &arg, false)) m->wrong++, flockfile(stdout), one_match(m, &arg, true), funlockfile(stdout);
  }
  aza_free(&arg);
  return NULL;
}

[[maybe_unused]] static bool match(Match *m) {
  int cores = 8;
  size_t size = sizeof cores;
  sysctlbyname("hw.activecpu", &cores, &size, NULL, 0);
  pthread_t t[64];
  pthread_attr_t big;
  pthread_attr_init(&big), pthread_attr_setstacksize(&big, 1 << 23);
  if (cores > 64) cores = 64;
  for (int i = 0; i < cores; i++) pthread_create(&t[i], &big, match_thread, m);
  for (int i = 0; i < cores; i++) pthread_join(t[i], NULL);
  printf("%s: %zu cases, %zu where Rust broke, %zu wrong\n", m->name, m->cases, (size_t)m->broke, (size_t)m->wrong);
  return !m->wrong;
}
