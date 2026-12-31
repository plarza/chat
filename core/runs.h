// Where an event goes in its room's history: runs of events and the gaps between them (room.h, Chunk).
#pragma once

#include "room.h"

int runs_gap(const Room *r);        // the run whose gap is to be filled next, the newest; below 0: none
int64_t runs_shown_from(const Room *r);
bool runs_complete(const Room *r);  // all of its history is here

// Events by id. Each gets its number in `seq`, or is left out: `placed` says which. `known`: id → the number it has already, as int64_t *.
typedef struct { AzaStr id; int64_t seq; enum { NOWHERE, EARLIER, NEWER } placed; } Placed;
// A sync's, oldest first. What's EARLIER is history, and says nothing of how the room is now.
void runs_sync(Room *r, Placed *events, size_t count, bool limited, AzaStr back, const Map *known);
// A page back from run `i`, newest first, and where the one before it is.
void runs_back(Room *r, size_t i, Placed *events, size_t count, AzaStr back, const Map *known);
