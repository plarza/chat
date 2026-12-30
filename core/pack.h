// MessagePack, which everything in the account's store is written in: by field name, as the Rust engine wrote it.
#pragma once

#include "room.h"

void pack_map(AzaBuf *b, size_t count);
void pack_list(AzaBuf *b, size_t count);
void pack_str(AzaBuf *b, AzaStr s);  // nothing for none
void pack_bytes(AzaBuf *b, AzaStr s);
void pack_uint(AzaBuf *b, uint64_t n);
void pack_int(AzaBuf *b, int64_t n);
void pack_double(AzaBuf *b, double n);
void pack_bool(AzaBuf *b, bool is);
void pack_nothing(AzaBuf *b);
void pack_json(AzaBuf *b, const AzaJson *v);

// Read in order. What isn't what's asked for, or ends too soon, makes it `bad`, and all after that is nothing. Texts lie in the bytes.
typedef struct { AzaStr rest; bool bad; int deep; } Unpack;
size_t unpack_map(Unpack *u);        // how many pairs; none for nothing
size_t unpack_list(Unpack *u);
AzaStr unpack_str(Unpack *u);        // text or bytes; none for nothing
int64_t unpack_int(Unpack *u);
uint64_t unpack_uint(Unpack *u);
bool unpack_bool(Unpack *u);
void unpack_skip(Unpack *u);
bool unpack_nothing(Unpack *u);      // true, and past it, when nothing is there
const AzaJson *unpack_json(Unpack *u, AzaArena *arena);

void record_pack(AzaBuf *b, const Record *r);
bool record_unpack(AzaStr bytes, Record *r);  // its texts lie in the bytes
void room_pack(AzaBuf *b, const Room *r);
bool room_unpack(AzaStr bytes, Room *r);      // into an empty one, to be let go of either way
