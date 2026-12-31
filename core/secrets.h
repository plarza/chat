// Matrix's secret storage: an account's own secrets, kept with its server under a key only a person has. As words to write down, or a passphrase.
#pragma once

#include "text.h"

typedef struct { uint8_t key[32]; AzaStr id; const AzaJson *about; } Locker;  // `about`: what's kept beside it, to tell a wrong key by
Locker locker_new(AzaArena *arena, AzaStr passphrase);                       // none: a key of its own
bool locker_open(AzaArena *arena, AzaStr input, AzaStr id, const AzaJson *about, Locker *out);
AzaStr locker_words(AzaArena *arena, const Locker *l);                        // the key as it's written down
AzaStr locker_seal(AzaArena *arena, const Locker *l, AzaStr name, AzaStr secret);  // JSON: {"iv","ciphertext","mac"}
AzaStr locker_read(AzaArena *arena, const Locker *l, AzaStr name, const AzaJson *sealed);  // none: not with this key
