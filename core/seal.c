// Encrypted files: AES-256 in counter mode, and a SHA-256 of what was uploaded, both of which only the message says (Matrix's EncryptedFile, v2).

#include <stdlib.h>

#include "base64.h"
#include "seal.h"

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

// What a sealed file is opened with, as its event says it.
static const AzaJson *keys_of(AzaArena *arena, const uint8_t key[static 32], const uint8_t counter[static 16], const uint8_t hash[static 32]) {
  AzaBuf k = {0};
  aza_add_base64(&k, aza_bytes(key, 32), AZA_BASE64_URL);
  const AzaJson *keys = aza_json_read(arena, json_of(arena, "{\"hashes\":{\"sha256\":%s},\"iv\":%s,\"key\":{\"alg\":\"A256CTR\",\"ext\":true,\"k\":%s,\"key_ops\":[\"encrypt\",\"decrypt\"],\"kty\":\"oct\"},\"v\":\"v2\"}",
                                                     base64_of(arena, hash, 32), base64_of(arena, counter, 16), aza_all(&k)), NULL);
  aza_wipe(k.at, k.length), aza_free(&k);
  return keys;
}
void file_seal(AzaStr plain, AzaBuf *sealed, AzaArena *arena, const AzaJson **keys) {
  Sealer s;
  uint8_t hash[32];
  sealer_new(&s), sealer_begin(&s);
  aza_add(sealed, plain);
  sealer_seal(&s, sealed->at, sealed->length);
  *keys = sealer_end(&s, arena, hash);
}
void sealer_new(Sealer *s) { *s = (Sealer){0}, aza_random(s->key, sizeof s->key), aza_random(s->counter, 8); }   // the rest counts
void sealer_begin(Sealer *s) {
  if (s->on) aza_ctr_end(&s->ctr);
  aza_ctr_begin(&s->ctr, s->key, s->counter), aza_sha256_begin(&s->hash), s->on = true;
}
void sealer_seal(Sealer *s, void *bytes, size_t length) { aza_ctr(&s->ctr, bytes, length), aza_sha256_add(&s->hash, aza_bytes(bytes, length)); }
const AzaJson *sealer_end(Sealer *s, AzaArena *arena, uint8_t hash[static 32]) {
  if (s->on) aza_ctr_end(&s->ctr), aza_sha256_end(&s->hash, hash);
  const AzaJson *keys = arena ? keys_of(arena, s->key, s->counter, hash) : NULL;
  aza_wipe(s, sizeof *s);
  return keys;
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
