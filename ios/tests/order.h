// The order of threads as part of a test's seed. Put before every file of a test program (clang -include tests/order.h), with order.c beside them: locks, signals, sleeps, new
// threads and the clock go through here then.
//
//   ORDER=sim:7      one thread runs at a time, and the seed says which, wherever one hands over to another. The clock is made up too: it goes on as nobody can. The same seed is
//                    the same run, letter by letter, on a Mac that does nothing and on one that does everything.
//   ORDER=pause:7    threads as they are, with pauses where they hand over, as the seed says: for the thread sanitizer, which has to see who really waits for whom
//   none             as if this weren't here
// ORDER_PRINT=1 says at the end how a run of `sim` went, as one number: two that have the same went the same way, from the first hand-over to the last.
#pragma once
#include <pthread.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

int order_lock(pthread_mutex_t *m), order_unlock(pthread_mutex_t *m), order_mutex_init(pthread_mutex_t *m, const pthread_mutexattr_t *a), order_mutex_destroy(pthread_mutex_t *m);
int order_cond_init(pthread_cond_t *c, const pthread_condattr_t *a), order_cond_destroy(pthread_cond_t *c), order_signal(pthread_cond_t *c), order_broadcast(pthread_cond_t *c);
int order_wait(pthread_cond_t *c, pthread_mutex_t *m), order_wait_for(pthread_cond_t *c, pthread_mutex_t *m, const struct timespec *t);
int order_create(pthread_t *out, const pthread_attr_t *a, void *(*run)(void *), void *of), order_join(pthread_t t, void **out), order_once(pthread_once_t *once, void (*f)(void));
int order_usleep(useconds_t us), order_nanosleep(const struct timespec *t, struct timespec *left), order_clock(clockid_t which, struct timespec *out);
uint64_t order_clock_ns(clockid_t which);
void order_random(void *out, size_t n);
void order_hand_over(void);                                   // here somebody else may go on: for what hands over without any of these

#ifndef ORDER_ITSELF
#define pthread_mutex_lock order_lock
#define pthread_mutex_unlock order_unlock
#define pthread_mutex_init order_mutex_init
#define pthread_mutex_destroy order_mutex_destroy
#define pthread_cond_init order_cond_init
#define pthread_cond_destroy order_cond_destroy
#define pthread_cond_signal order_signal
#define pthread_cond_broadcast order_broadcast
#define pthread_cond_wait order_wait
#define pthread_cond_timedwait_relative_np order_wait_for
#define pthread_create order_create
#define pthread_join order_join
#define pthread_once order_once
#define usleep order_usleep
#define nanosleep order_nanosleep
#define clock_gettime order_clock
#define clock_gettime_nsec_np order_clock_ns
#define arc4random_buf order_random
#endif
