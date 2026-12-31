// Base64 as Matrix has it: written without padding, read with it or without, and either alphabet.
#pragma once

#include "text.h"

static inline AzaStr base64_of(AzaArena *arena, const void *bytes, size_t length) {
  AzaBuf b = {0};
  aza_add_base64(&b, aza_bytes(bytes, length), AZA_BASE64_BARE);
  AzaStr s = aza_put_str(arena, aza_all(&b));
  aza_free(&b);
  return s;
}
bool base64_read(AzaBuf *out, AzaStr text);  // adds nothing when false (seal.c)
bool base64_exactly(AzaStr text, void *out, size_t length);
