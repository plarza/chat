// A file sealed piece by piece, as it's made.
#pragma once
#include "../.deps/protocol/c/crypto/aes.h"
#include "../.deps/protocol/c/crypto/sha2.h"
#include "engine.h"

typedef struct { uint8_t key[32], counter[16]; AzaCtr ctr; AzaSha256 hash; bool on; } Sealer;
void sealer_new(Sealer *s);
void sealer_begin(Sealer *s);                                 // from the start; again too: the same bytes come out the same
void sealer_seal(Sealer *s, void *bytes, size_t length);      // the next, in place
const AzaJson *sealer_end(Sealer *s, AzaArena *arena, uint8_t hash[static 32]);   // what the event says of it; nothing without an arena. The sealer is gone
