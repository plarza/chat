// What a notification says, from what the engine knows of the message (sdk/src/notification.rs).
#pragma once
#include "json.h"
typedef struct {
  AzaStr title, body;                                         // a chat of two: their name, then the message. A group: its name, then who said it
  AzaStr who, id, face, group, text;                          // the same apart, for the system to set: who said it and their picture (mxc://, or none), the group (none in a chat of two), the message
  bool known;                                                 // there is such a chat on this phone: it can be answered
} Words;
Words words_of(AzaArena *arena, const AzaJson *n);            // as long as the arena and `n`; each ended by a 0
