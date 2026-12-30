// In front of every file of the app that is built for Chrome: what macOS's C library has and WASI's doesn't, and nothing else.
#pragma once
#ifndef __ASSEMBLER__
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
int web_thread(pthread_t *t, const pthread_attr_t *how, void *(*run)(void *), void *of);
#define pthread_create web_thread
#define pthread_detach(t) ((void)(t))
#define pthread_join(t, r) ((void)(t))
#define pthread_setname_np(...) ((void)0)
void tzset(void);
#include <stdarg.h>
#include <time.h>
#define vsnprintf_l(to, n, l, f, a) vsnprintf(to, n, f, a)
#define memset_s(to, m, c, n) memset(to, c, n)
int mkpath_np(const char *path, int mode);
static inline uint64_t clock_gettime_nsec_np(clockid_t c) { struct timespec t; clock_gettime(c, &t); return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec; }
#define CLOCK_THREAD_CPUTIME_ID CLOCK_MONOTONIC
#define CLOCK_UPTIME_RAW CLOCK_MONOTONIC
#define CLOCK_MONOTONIC_RAW CLOCK_MONOTONIC
#define F_SETPROTECTIONCLASS 0
#define F_FULLFSYNC 0
struct AzaSignal;
void web_on_raise(struct AzaSignal *s, void (*run)(void *), void *of);   // instead of a thread that waits for it
#define JS_CALL(name) __attribute__((import_module("host"), import_name(#name)))
#endif
