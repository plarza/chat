// CommonCrypto/CommonCrypto.h for SQLCipher: only what its pages are sealed with, AES-256-CBC and HMAC-SHA-512.
#include <CommonCrypto/CommonCrypto.h>
#include "../../.deps/protocol/c/crypto/aes.h"
#include "../../.deps/protocol/c/crypto/sha2.h"

void CCHmacInit(CCHmacContext *c, int kind, const void *key, size_t length) { *c = (CCHmacContext){.kind = kind, .key = key, .key_length = length}; }
void CCHmacUpdate(CCHmacContext *c, const void *data, size_t length) { if (c->count == 4) abort(); c->parts[c->count].at = data, c->parts[c->count++].length = length; }
void CCHmacFinal(CCHmacContext *c, void *out) {
  AzaStr parts[4], key = aza_bytes(c->key, c->key_length);
  for (int i = 0; i < c->count; i++) parts[i] = aza_bytes(c->parts[i].at, c->parts[i].length);
  if (c->kind == kCCHmacAlgSHA512) aza_hmac_sha512(key, parts, (size_t)c->count, out);
  else if (c->kind == kCCHmacAlgSHA256) aza_hmac_sha256(key, parts, (size_t)c->count, out);
  else abort();
}
int CCKeyDerivationPBKDF(int how, const char *password, size_t length, const uint8_t *salt, size_t salt_length, int kind, unsigned rounds, uint8_t *out, size_t out_length) {
  if (kind != kCCPRFHmacAlgSHA512) return -1;
  return aza_pbkdf2_sha512(aza_bytes(password, length), aza_bytes(salt, salt_length), rounds, out, out_length), kCCSuccess;
}
int CCCryptorCreate(CCOperation op, int kind, int options, const void *key, size_t key_length, const void *iv, CCCryptorRef *out) {
  *out = AZA_NEW(struct WebCryptor);
  return **out = (struct WebCryptor){op == kCCDecrypt, key, iv}, kCCSuccess;
}
int CCCryptorUpdate(CCCryptorRef c, const void *in, size_t length, void *out, size_t room, size_t *did) {
  if (length % 16 || room < length) return -1;
  return aza_cbc_blocks(c->key, c->iv, in, length, out, c->open), *did = length, kCCSuccess;
}
int CCCryptorFinal(CCCryptorRef c, void *out, size_t room, size_t *did) { return *did = 0, kCCSuccess; }
int CCCryptorRelease(CCCryptorRef c) { return free(c), kCCSuccess; }
