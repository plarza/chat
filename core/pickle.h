// Sessions as the Rust library kept them, read once into ours: a pickle is its fields by name, each key a list of numbers (or bytes).
#pragma once

#include "olm.h"

bool pickle_bytes(const AzaJson *v, void *out, size_t length);
bool pickle_olm(const AzaJson *v, Olm *out);
bool pickle_group(const AzaJson *v, GroupIn *out);
