// Encrypted files: AES-256 in counter mode, and a SHA-256 of what was uploaded, both of which only the message says (Matrix's EncryptedFile, v2).

#include <stdlib.h>

#include "../.deps/protocol/c/crypto/aes.h"
#include "../.deps/protocol/c/crypto/sha2.h"
#include "base64.h"
#include "engine.h"

bool base64_read(AzaBuf *out, AzaStr text) {
  AzaBuf plain = {0};
  while (aza_ends(text, S("="))) text.length--;
  aza_add(&plain, text);
  for (size_t i = 0; i < plain.length; i++) if (plain.at[i] == '-') plain.at[i] = '+'; else if (plain.at[i] == '_') plain.at[i] = '/';
  bool good = aza_from_base64(out, aza_all(&plain), AZA_BASE64_BARE);
  aza_wipe(plain.at, plain.length), aza_free(&plain);
  return good;
}

bool base64_exactly(AzaStr text, void *out, size_t length) {
  AzaBuf b = {0};
  bool good = text.at && base64_read(&b, text) && b.length == length;
  if (good) memcpy(out, b.at, length);
  if (b.at) aza_wipe(b.at, b.length);
  aza_free(&b);
  return good;
}

void file_seal(AzaStr plain, AzaBuf *sealed, AzaArena *arena, const AzaJson **keys) {
  uint8_t key[32], counter[16] = {0}, hash[32];
  aza_random(key, sizeof key), aza_random(counter, 8);  // the rest counts
  aza_add(sealed, plain);
  AzaCtr ctr;
  aza_ctr_begin(&ctr, key, counter), aza_ctr(&ctr, sealed->at, sealed->length), aza_ctr_end(&ctr);
  aza_sha256(aza_all(sealed), hash);
  AzaBuf k = {0};
  aza_add_base64(&k, aza_bytes(key, 32), AZA_BASE64_URL);
  *keys = aza_json_read(arena, json_of(arena, "{\"hashes\":{\"sha256\":%s},\"iv\":%s,\"key\":{\"alg\":\"A256CTR\",\"ext\":true,\"k\":%s,\"key_ops\":[\"encrypt\",\"decrypt\"],\"kty\":\"oct\"},\"v\":\"v2\"}",
                                       base64_of(arena, hash, 32), base64_of(arena, counter, 16), aza_all(&k)), NULL);
  aza_wipe(k.at, k.length), aza_free(&k), aza_wipe(key, sizeof key);
}

struct Opener { AzaCtr ctr; AzaSha256 hash; uint8_t want[32]; };

Opener *opener_new(const AzaJson *file, Problem *p) {
  uint8_t key[32], counter[16];
  Opener *o = AZA_NEW(Opener);
  if (base64_exactly(str_at(aza_json_get(file, "key"), "k"), key, 32) && base64_exactly(str_at(file, "iv"), counter, 16) && base64_exactly(str_at(aza_json_get(file, "hashes"), "sha256"), o->want, 32)) {
    aza_ctr_begin(&o->ctr, key, counter), aza_sha256_begin(&o->hash);
    aza_wipe(key, sizeof key);
    return o;
  }
  free(o);
  problem(p, CRYPTO, "The file's keys don't read");
  return NULL;
}
void opener_open(Opener *o, uint8_t *bytes, size_t length) { aza_sha256_add(&o->hash, aza_bytes(bytes, length)), aza_ctr(&o->ctr, bytes, length); }
bool opener_end(Opener *o, Problem *p) {
  uint8_t hash[32];
  aza_sha256_end(&o->hash, hash), aza_ctr_end(&o->ctr);
  bool good = aza_same_secret(hash, o->want, 32) || problem(p, CRYPTO, "The file isn't what was sent");
  free(o);
  return good;
}
