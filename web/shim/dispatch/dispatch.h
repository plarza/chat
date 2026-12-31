#pragma once
// Queues without threads: what is given to one is run by the page once the C that is running has returned, in the order it was given.
#include <stdint.h>
typedef void (^dispatch_block_t)(void);
typedef struct DispatchQueue *dispatch_queue_t;
typedef struct DispatchGroup *dispatch_group_t;
typedef long dispatch_once_t;
typedef int64_t dispatch_time_t;                              // nanoseconds from now
#define DISPATCH_TIME_NOW 0
#define DISPATCH_TIME_FOREVER INT64_MAX
#define NSEC_PER_SEC 1000000000ll
#define dispatch_time(from, ns) ((from) + (ns))
dispatch_queue_t dispatch_queue_create(const char *name, void *how);
typedef void (*dispatch_function_t)(void *);
void dispatch_async(dispatch_queue_t q, dispatch_block_t f);
void dispatch_after(dispatch_time_t when, dispatch_queue_t q, dispatch_block_t f);
#define dispatch_sync(q, ...) (__VA_ARGS__)()
#define dispatch_once(once, ...) do { if (!*(once)) { *(once) = 1; (__VA_ARGS__)(); } } while (0)
#define dispatch_group_create() ((dispatch_group_t)1)
#define dispatch_group_enter(g) ((void)(g))
#define dispatch_group_leave(g) ((void)(g))
#define dispatch_group_wait(g, t) 0
#define dispatch_once_f(once, of, f) do { if (!*(once)) *(once) = 1, (f)(of); } while (0)
