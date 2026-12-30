// The account behind `ask` and `follow`, for session.c alone: it says when its files are open.
//
// Any thread, with the lock or without; none waits. They happen in the order they were asked for, one after the other. `done` (may be NULL) comes once, later, with the
// lock, on the engine's thread or one of its own; `problem` is in words for people, or NULL.
#pragma once
#include "chat.h"

typedef void (*EngineDone)(void *of, const char *problem);

// Opens an account: the one in `folder`, or the sign-in that just finished. When it can't, there is none, and what was asked is answered with why.
// What is asked and followed from now on is this account's, and waits until it is open. One that was open before is ended first, as by engine_end.
void engine_open(const char *folder, const uint8_t key[32], bool sync, EngineDone done, void *of);
// Away from the front: `done` once every file is closed, and only then may the app be put to sleep. Follows and what is asked wait for engine_resume.
void engine_pause(EngineDone done, void *of);
void engine_resume(EngineDone done, void *of);                // open already: it only looks at the network again. A pause that is asked for meanwhile wins
// The account is over: whatever still waits is answered, follows hear nothing more. `logout`: the server is told and the stores are deleted, also from a pause.
void engine_end(bool logout, EngineDone done, void *of);
void engine_wake(void);                                       // the network is back

// Media as `ask` does it, waiting while the account is closed; without the lock, for the bytes are the caller's to hold (chat_bytes_hold).
typedef void (*Fetched)(void *of, const char *problem, ChatBytes *bytes, const char *kind);
void ask_media(const char *source, uint32_t side, bool animated, bool again, Fetched done, void *of);
void ask_upload(ChatGiven bytes, const char *kind, Answered done, void *of);                          // the answer: a text, the mxc:// address
void ask_send_file(const char *json, ChatGiven bytes, ChatGiven thumbnail, Answered done, void *of);  // json: OutgoingAttachment. `at` NULL: no thumbnail
