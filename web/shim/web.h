// In front of every file of the app that is built for Chrome: what macOS's C library has and WASI's doesn't, and nothing else.
#pragma once
#ifndef __ASSEMBLER__
#include <time.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <pthread.h>
#include <math.h>
#include <unistd.h>
char *strcasestr(const char *s, const char *what);
char *strnstr(const char *s, const char *what, size_t n);
void arc4random_buf(void *to, size_t n);
uint32_t arc4random(void);
uint32_t arc4random_uniform(uint32_t below);
#define QOS_CLASS_USER_INTERACTIVE 0
#define QOS_CLASS_USER_INITIATED 0
#define QOS_CLASS_UTILITY 0
#define pthread_attr_set_qos_class_np(...) 0
// Threads that take turns (system.c). Only what waits gives way to another, or what has held the frame up for some milliseconds as it takes the lock.
typedef struct { int by, waits; } WebMutex;
typedef struct { int waits; } WebCond;
int web_thread(pthread_t *t, const pthread_attr_t *how, void *(*run)(void *), void *of);
int web_self(void);
// Round a call to JavaScript that waits (it is `Suspending` there), in a function of its own that isn't inlined: others have their turn meanwhile, on their own stacks.
int web_leaves(void);
void web_is_back(int who);
static inline uint32_t web_stack_now(void) { uint32_t at; __asm__ volatile("global.get __stack_pointer\n\tlocal.set %0" : "=r"(at)); return at; }
static inline void web_stack_is(uint32_t at) { __asm__ volatile("local.get %0\n\tglobal.set __stack_pointer" : : "r"(at)); }
#define WEB_WAITS(call) do { int me_ = web_leaves(); uint32_t at_ = web_stack_now(); call; web_stack_is(at_), web_is_back(me_); } while (0)
int web_mutex_lock(WebMutex *m), web_mutex_unlock(WebMutex *m), web_cond_wait(WebCond *c, WebMutex *m), web_cond_broadcast(WebCond *c), web_cond_wait_for(WebCond *c, WebMutex *m, const struct timespec *most);
#undef PTHREAD_MUTEX_INITIALIZER
#undef PTHREAD_COND_INITIALIZER
#define PTHREAD_MUTEX_INITIALIZER {0}
#define PTHREAD_COND_INITIALIZER {0}
#define pthread_mutex_t WebMutex
#define pthread_cond_t WebCond
#define pthread_mutex_init(m, how) (*(m) = (WebMutex){}, 0)
#define pthread_mutex_destroy(m) ((void)(m))
#define pthread_mutex_lock web_mutex_lock
#define pthread_mutex_unlock web_mutex_unlock
#define pthread_cond_wait web_cond_wait
#define pthread_cond_timedwait_relative_np web_cond_wait_for
#define pthread_cond_destroy(c) ((void)(c))
#define pthread_mutexattr_setprotocol(...) ((void)0)
#define PTHREAD_PRIO_INHERIT 1
#define pthread_cond_broadcast web_cond_broadcast
#define pthread_cond_signal web_cond_broadcast
#define pthread_self() ((pthread_t)(uintptr_t)web_self())
#define pthread_create web_thread
#define pthread_detach(t) ((void)(t))
#define pthread_join(t, r) ((void)(t))
#define pthread_setname_np(...) ((void)0)
void tzset(void);
#include <stdarg.h>
#include <time.h>
#define vsnprintf_l(to, n, l, f, a) vsnprintf(to, n, f, a)
#define memset_s(to, m, c, n) memset(to, c, n)
int mergesort(void *of, size_t n, size_t size, int (*order)(const void *, const void *));
int mkpath_np(const char *path, int mode);
static inline uint64_t clock_gettime_nsec_np(clockid_t c) { struct timespec t; clock_gettime(c, &t); return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec; }
#define CLOCK_THREAD_CPUTIME_ID CLOCK_MONOTONIC
#define CLOCK_UPTIME_RAW CLOCK_MONOTONIC
#define CLOCK_MONOTONIC_RAW CLOCK_MONOTONIC
#define F_SETPROTECTIONCLASS 0
#define F_FULLFSYNC 0
#ifdef WEB_ENGINE
int web_unlink(const char *path);
#define unlink web_unlink
#define STORE_KEY(key) ((void)(key), NULL)
#include <sys/file.h>
#define flock(file, how) 0                              // only one worker has the store: the browser's own locks see to it (session.ts)
#endif
#define JS_CALL(name) __attribute__((import_module("host"), import_name(#name)))
#endif
