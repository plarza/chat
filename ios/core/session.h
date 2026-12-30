// What session.c, rooms.c and people.c share and nobody else needs. All of it with the lock.
#pragma once
#include "chat.h"
#include "engine.h"

uint32_t account_now(void);                                   // another number: another account, or none. What was asked for one isn't taken for the next
static inline void *account_of(uint32_t n) { return (void *)(uintptr_t)n; }
static inline bool account_is(const void *of) { return (uint32_t)(uintptr_t)of == account_now(); }
bool in_front(void);
void when_front(void (*f)(bool on));

// One after the other for each `key`: the next is asked once the one before it was answered. `done` once, as with ask; those that wait when the account ends too.
void ask_in_turn(const char *key, const char *method, const char *json, Answered done, void *of);
char *json_text(const char *text);                            // a text alone, as JSON; to be freed

// Whoever draws may still look at it, until the lock is let go of: only then is it dropped, on another thread.
void let_go(const void *snap);
const char *text_new(AzaStr s);                               // counted, as whatever let_go takes; NULL for none
void unfollow_soon(Follow *f);                                // from anywhere, its own callback too: what comes until then has to be known by its `of`
void run_aside(void (*work)(void *of), void *of);             // off this thread and without the lock: files. In order

void rooms_start(void);
void people_start(void);
