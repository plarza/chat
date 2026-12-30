// A made-up account behind chat_engine.h, for everything above it to run as it is: the people and chats of world.json, and one chat of five years.
// All of these may be called from any thread. Texts are copied.
#pragma once
#include "chat_engine.h"

extern double fake_delay;                                     // seconds until something is answered; 0 is right after the call
extern bool fake_signed_in;                                   // before chat_open: there is an account
extern uint32_t fake_history;                                 // messages in "!fiveyear:example.org"; 0: there is no such chat. 65536 at first
extern uint32_t fake_more_chats;                              // so many more, for a long list
#define FAKE_ME "@jules:example.org"
#define FAKE_LONG "!fiveyear:example.org"                     // the others are "!paradoxes:example.org", "!dm-mira:example.org"

extern char fake_did[8192];                                   // what was asked: "send {…}\n" one after the other; the oldest go first
void fake_did_clear(void);
void fake_say(const char *room, const char *who, const char *text);         // "mira"; somebody writes
void fake_say_as(const char *room, const char *json);                       // any row: {"who","text","html","kind","file","source","w","h","blur","lasts","mentions":[…],"answers":[…],"thread","reply","wave","bytes","failed","sending","readers":[…]}
void fake_edit(const char *room, int back, const char *text);               // back: 0 is the last
void fake_react(const char *room, int back, const char *who, const char *key);
void fake_delete(const char *room, int back);
void fake_read(const char *room, const char *who, int back);                // that far
void fake_typing(const char *room, const char *who, bool on);
void fake_here(const char *who, const char *presence);                      // "online", "unavailable", "offline"
void fake_state(const char *topic, const char *json);                       // "verification", "crypto", "session", "settings", …
void fake_fail(const char *method, const char *problem);                    // the next time it is asked; NULL as method: all, until called with NULL, NULL
void fake_offline(bool on);
void fake_event(const char *name, const char *json);                        // "signedOut"
void fake_settle(void);                                                     // waits until nothing is on its way. Not with the lock
void fake_reset(void);                                                      // the world as it was at first. Nothing may be open
// ---- for signing in and out (settings_test.c). fake_fail takes the server's own answer too: "401 {\"flows\":…}"
extern const char *fake_ways;                                               // what chat_discover answers, JSON; NULL: $FAKE_WAYS, or the web and a password
