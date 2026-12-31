#include "secrets.h"

#include "../.deps/protocol/c/crypto/aes.h"
#include "../.deps/protocol/c/crypto/sha2.h"
#include "base64.h"

enum { ROUNDS = 500000 };
AzaStr json_of(AzaArena *arena, const char *format, ...);  // engine.c

typedef struct { uint8_t aes[32], mac[32]; } Keys;
static Keys keys_of(const uint8_t key[static 32], AzaStr name) {
  uint8_t extracted[32];
  Keys k;
  AzaStr from = aza_bytes(key, 32);
  aza_hkdf_extract(AZA_NONE, &from, 1, extracted), aza_hkdf_expand(extracted, &name, 1, &k, sizeof k);
  aza_wipe(extracted, 32);
  return k;
}
static void turn(const Keys *k, const uint8_t iv[static 16], AzaBuf *text) {
  AzaCtr ctr;
  aza_ctr_begin(&ctr, k->aes, iv), aza_ctr(&ctr, text->at, text->length), aza_ctr_end(&ctr);
}
static void mac_of(const Keys *k, AzaStr sealed, uint8_t out[static 32]) { aza_hmac_sha256(aza_bytes(k->mac, 32), &sealed, 1, out); }

static AzaStr random_name(AzaArena *arena) {
  static const char letters[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";
  char s[32];
  for (int i = 0; i < 32; i++) s[i] = letters[aza_random_below(62)];
  return aza_put_str(arena, (AzaStr){s, 32});
}

static const uint8_t ZEROS[32];
static void random_iv(uint8_t iv[static 16]) { aza_random(iv, 16), iv[8] &= 0x7f; }  // some count in 64 bits: the top one of those stays out of it

Locker locker_new(AzaArena *arena, AzaStr passphrase) {
  Locker l = {.id = random_name(arena)};
  AzaStr with = S("");
  if (passphrase.length) {
    AzaStr salt = random_name(arena);
    aza_pbkdf2_sha512(passphrase, salt, ROUNDS, l.key, 32);
    with = json_of(arena, "\"passphrase\":{\"algorithm\":\"m.pbkdf2\",\"iterations\":%d,\"salt\":%s},", (int64_t)ROUNDS, salt);
  } else aza_random(l.key, 32);
  uint8_t iv[16], mac[32];
  Keys k = keys_of(l.key, S(""));
  AzaBuf zeros = {0};
  random_iv(iv), aza_add(&zeros, aza_bytes(ZEROS, 32)), turn(&k, iv, &zeros), mac_of(&k, aza_all(&zeros), mac);
  l.about = aza_json_read(arena, json_of(arena, "{\"algorithm\":\"m.secret_storage.v1.aes-hmac-sha2\",\"iv\":%s,\"mac\":%s,%r\"name\":\"\"}", base64_of(arena, iv, 16), base64_of(arena, mac, 32), with), NULL);
  aza_free(&zeros), aza_wipe(&k, sizeof k);
  return l;
}

static bool right(const Locker *l) {
  AzaStr iv = str_at(l->about, "iv"), mac = str_at(l->about, "mac");
  uint8_t from[16], want[32], ours[32];
  if (!text_is(str_at(l->about, "algorithm"), "m.secret_storage.v1.aes-hmac-sha2")) return false;
  if (!iv.at || !mac.at) return true;  // nothing to tell by
  if (!base64_exactly(iv, from, 16) || !base64_exactly(mac, want, 32)) return false;
  Keys k = keys_of(l->key, S(""));
  AzaBuf zeros = {0};
  aza_add(&zeros, aza_bytes(ZEROS, 32)), turn(&k, from, &zeros), mac_of(&k, aza_all(&zeros), ours);
  aza_free(&zeros), aza_wipe(&k, sizeof k);
  return aza_same_secret(ours, want, 32);
}

// ---- words: base 58, in fours

static const char DIGITS[] = "123456789ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz";
static uint8_t parity(const uint8_t *bytes, size_t n) { uint8_t p = 0; for (size_t i = 0; i < n; i++) p ^= bytes[i]; return p; }

AzaStr locker_words(AzaArena *arena, const Locker *l) {
  uint8_t bytes[35] = {0x8b, 0x01};
  memcpy(bytes + 2, l->key, 32), bytes[34] = parity(bytes, 34);
  char digits[64];
  int count = 0;
  for (size_t left = 35; left;) {  // the number divided by 58, until nothing's left
    uint32_t rest = 0;
    for (size_t i = 0; i < 35; i++) rest = rest << 8 | bytes[i], bytes[i] = (uint8_t)(rest / 58), rest %= 58;
    digits[count++] = DIGITS[rest];
    for (left = 0; left < 35 && !bytes[left]; left++) {}
    left = 35 - left;
  }
  AzaBuf b = {0};
  for (int i = 0; i < count; i++) {
    if (i && i % 4 == 0) aza_add_byte(&b, ' ');
    aza_add_byte(&b, (uint8_t)digits[count - 1 - i]);
  }
  AzaStr s = aza_put_str(arena, aza_all(&b));
  aza_wipe(b.at, b.length), aza_free(&b), aza_wipe(digits, sizeof digits);
  return s;
}

static bool from_words(AzaStr s, uint8_t key[static 32]) {
  uint8_t bytes[35] = {0};
  size_t digits = 0;
  for (size_t i = 0; i < s.length; i++) {
    if (strchr(" \t\r\n", s.at[i])) continue;
    const char *at = strchr(DIGITS, s.at[i]);
    if (!at || !s.at[i]) return false;
    uint32_t carry = (uint32_t)(at - DIGITS);
    for (size_t k = 35; k-- > 0;) carry += bytes[k] * 58u, bytes[k] = (uint8_t)carry, carry >>= 8;
    if (carry) return false;
    digits++;
  }
  bool good = digits && bytes[0] == 0x8b && bytes[1] == 0x01 && !parity(bytes, 35);
  if (good) memcpy(key, bytes + 2, 32);
  aza_wipe(bytes, sizeof bytes);
  return good;
}

bool locker_open(AzaArena *arena, AzaStr input, AzaStr id, const AzaJson *about, Locker *out) {
  *out = (Locker){.id = aza_put_str(arena, id), .about = about};
  const AzaJson *phrase = aza_json_get(about, "passphrase");
  uint64_t rounds;
  if (text_is(str_at(phrase, "algorithm"), "m.pbkdf2") && str_at(phrase, "salt").at && json_uint(aza_json_get(phrase, "iterations"), &rounds) && rounds && rounds <= UINT32_MAX) {
    aza_pbkdf2_sha512(input, str_at(phrase, "salt"), (uint32_t)rounds, out->key, 32);
    if (right(out)) return true;
  }
  return from_words(input, out->key) && right(out);
}

// ---- what's in it

AzaStr locker_seal(AzaArena *arena, const Locker *l, AzaStr name, AzaStr secret) {
  uint8_t iv[16], mac[32];
  Keys k = keys_of(l->key, name);
  AzaBuf b = {0};
  random_iv(iv), aza_add(&b, secret), turn(&k, iv, &b), mac_of(&k, aza_all(&b), mac);
  AzaStr s = json_of(arena, "{\"ciphertext\":%s,\"iv\":%s,\"mac\":%s}", base64_of(arena, b.at, b.length), base64_of(arena, iv, 16), base64_of(arena, mac, 32));
  aza_free(&b), aza_wipe(&k, sizeof k);
  return s;
}
AzaStr locker_read(AzaArena *arena, const Locker *l, AzaStr name, const AzaJson *sealed) {
  uint8_t iv[16], want[32], mac[32];
  AzaBuf b = {0};
  AzaStr out = AZA_NONE;
  if (base64_exactly(str_at(sealed, "iv"), iv, 16) && base64_exactly(str_at(sealed, "mac"), want, 32) && str_at(sealed, "ciphertext").at && base64_read(&b, str_at(sealed, "ciphertext"))) {
    Keys k = keys_of(l->key, name);
    mac_of(&k, aza_all(&b), mac);
    if (aza_same_secret(mac, want, 32)) turn(&k, iv, &b), out = aza_put_str(arena, aza_all(&b));
    aza_wipe(&k, sizeof k);
  }
  if (b.at) aza_wipe(b.at, b.length);
  aza_free(&b);
  return out;
}
