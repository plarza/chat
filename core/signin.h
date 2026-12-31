// Signing in: finding the server, then OAuth 2.0 (authorization code with PKCE, the client registered on the way) or a password. A sign-in is a
// sequence of intents: only the newest one's result may advance it, even when finding a server, a browser's answer and a cancel race.
//
// All of these wait: never with an engine's turn, nor on a thread that draws.
#pragma once

#include "net.h"

// {"homeserver", "supportsOAuth", "supportsPassword", "slidingSync"}
bool signin_discover(AzaArena *arena, AzaStr server, AzaStr *out, Problem *p);
// The address to send whoever signs in to. `on`: the device to go on with, after a sign-out that was soft; none: a new one.
bool signin_browser(AzaArena *arena, AzaStr redirect, AzaStr client, AzaStr name, AzaStr on, AzaStr *out, Problem *p);
bool signin_browser_back(AzaStr address, Problem *p);
void signin_abort(void);
bool signin_password(AzaStr user, AzaStr password, AzaStr device, AzaStr on, Problem *p);
AzaStr signin_whose(AzaArena *arena);  // {"userId", "deviceId", "homeserver"} of who waits for a store; none: nobody

// Whoever opens an account takes the sign-in that waits. If that fails it waits on, for another try, unless a newer one has come since.
typedef struct { uint64_t serial; const Session *session; } Taken;
Taken signin_take(void);
bool signin_done(Taken *t, Problem *p);  // false: another came meanwhile
void signin_put_back(Taken *t);          // unless it's done

void session_end(const Session *s);      // tells the server: its tokens are for nothing any more
