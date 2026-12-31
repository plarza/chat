#include "olm.h"

#include "../.deps/protocol/c/crypto/aes.h"
#include "../.deps/protocol/c/crypto/curve25519.h"
#include "../.deps/protocol/c/crypto/sha2.h"
#include "base64.h"

void pair_curve(Pair *p) { aza_random(p->secret, 32), aza_x25519_public(p->secret, p->public); }
void pair_ed(Pair *p) { aza_random(p->secret, 32), aza_ed25519_public(p->secret, p->public); }

// ---- what both seal with: a key each, for AES, for the MAC, and an IV, from one secret

typedef struct { uint8_t aes[32], mac[32], iv[16]; } Keys;

static Keys keys_of(const void *secret, size_t length, const char *info) {
  uint8_t key[32];
  Keys k;
  AzaStr from = aza_bytes(secret, length), about = aza_str(info);
  aza_hkdf_extract(AZA_NONE, &from, 1, key), aza_hkdf_expand(key, &about, 1, &k, sizeof k);
  aza_wipe(key, sizeof key);
  return k;
}
static void mac_of(const Keys *k, AzaStr bytes, uint8_t out[static 32]) { aza_hmac_sha256(aza_bytes(k->mac, 32), &bytes, 1, out); }
static bool mac_good(const Keys *k, AzaStr bytes, AzaStr mac) {
  uint8_t ours[32];
  mac_of(k, bytes, ours);
  return mac.length == 8 && aza_same_secret(ours, mac.at, 8);
}

// ---- protobuf, as much as there is

static void put_number(AzaBuf *b, uint64_t n) {
  for (; n > 127; n >>= 7) aza_add_byte(b, (uint8_t)(n | 128));
  aza_add_byte(b, (uint8_t)n);
}
static void put_bytes(AzaBuf *b, uint8_t tag, AzaStr s) { aza_add_byte(b, tag), put_number(b, s.length), aza_add(b, s); }

static bool take_number(AzaStr *s, uint64_t *out) {
  uint64_t n = 0;
  for (int i = 0; i < 10 && s->length; i++) {
    uint8_t byte = (uint8_t)*s->at;
    s->at++, s->length--;
    if (i == 9 && byte > 1) return false;
    n |= (uint64_t)(byte & 127) << (7 * i);
    if (byte < 128) { *out = n; return true; }
  }
  return false;
}
// The next field; for one of bytes they're in `bytes`. False at the end, and `bad` when it isn't one.
typedef struct { AzaStr rest, bytes; uint32_t field; int kind; uint64_t number; bool bad; } Fields;
static bool next_field(Fields *f) {
  uint64_t tag, length;
  if (!f->rest.length || f->bad) return false;
  f->bad = true;
  if (!take_number(&f->rest, &tag) || tag > UINT32_MAX || !(tag >> 3)) return false;
  f->field = (uint32_t)(tag >> 3), f->kind = (int)(tag & 7);
  switch (f->kind) {
    case 0: if (!take_number(&f->rest, &f->number)) return false; break;
    case 1: case 5: length = f->kind == 1 ? 8 : 4; if (f->rest.length < length) return false; f->rest = aza_from(f->rest, length); break;
    case 2:
      if (!take_number(&f->rest, &length) || length > f->rest.length) return false;
      f->bytes = aza_upto(f->rest, length), f->rest = aza_from(f->rest, length);
      break;
    default: return false;
  }
  f->bad = false;
  return true;
}
static bool key_from(AzaStr s, uint8_t out[static 32]) { return s.length == 32 && memcpy(out, s.at, 32); }

// ---- Olm's messages

static void write_message(AzaBuf *b, const uint8_t ratchet[static 32], uint64_t index, AzaStr sealed) {
  aza_add_byte(b, 3);
  put_bytes(b, 0x0a, aza_bytes(ratchet, 32)), aza_add_byte(b, 0x10), put_number(b, index);
  if (sealed.length) put_bytes(b, 0x22, sealed);
}

bool olm_read(AzaStr bytes, OlmMessage *out) {
  *out = (OlmMessage){0};
  if (bytes.length < 10 || bytes.at[0] != 3) return false;
  AzaStr key = AZA_NONE;
  Fields f = {.rest = {bytes.at + 1, bytes.length - 9}};
  while (next_field(&f)) {
    if ((f.field == 1 || f.field == 4) && f.kind != 2) return false;
    if (f.field == 2 && f.kind != 0) return false;
    if (f.field == 1) key = f.bytes;
    else if (f.field == 2) out->index = f.number;
    else if (f.field == 4) out->sealed = f.bytes;
  }
  out->mac = aza_from(bytes, bytes.length - 8);
  return !f.bad && key_from(key, out->ratchet);
}

bool olm_read_pre_key(AzaStr bytes, OlmPreKey *out) {
  *out = (OlmPreKey){0};
  if (!bytes.length || bytes.at[0] != 3) return false;
  AzaStr found[5] = {0};
  Fields f = {.rest = aza_from(bytes, 1)};
  while (next_field(&f)) if (f.field <= 4) {
    if (f.kind != 2) return false;
    found[f.field] = f.bytes;
  }
  return !f.bad && key_from(found[1], out->one_time) && key_from(found[2], out->base) && key_from(found[3], out->identity) && olm_read(found[4], &out->message);
}

AzaStr olm_id(AzaArena *arena, const uint8_t identity[static 32], const uint8_t base[static 32], const uint8_t one_time[static 32]) {
  uint8_t hash[32];
  aza_sha256_parts((AzaStr[]){aza_bytes(identity, 32), aza_bytes(base, 32), aza_bytes(one_time, 32)}, 3, hash);
  return base64_of(arena, hash, 32);
}

// ---- Olm's ratchet

static void chain_step(const uint8_t key[static 32], uint8_t seed, uint8_t out[static 32]) { AzaStr s = aza_bytes(&seed, 1); aza_hmac_sha256(aza_bytes(key, 32), &s, 1, out); }
static void chain_next(OlmKey *c) {
  uint8_t next[32];
  chain_step(c->key, 2, next);
  memcpy(c->key, next, 32), c->index++;
  aza_wipe(next, 32);
}
static OlmKey chain_message(OlmKey *c) {
  OlmKey k = {.index = c->index};
  chain_step(c->key, 1, k.key), chain_next(c);
  return k;
}

static bool root_next(const uint8_t root[static 32], const uint8_t secret[static 32], const uint8_t theirs[static 32], uint8_t next[static 32], uint8_t chain[static 32]) {
  uint8_t shared[32], key[32], both[64];
  if (!aza_x25519(secret, theirs, shared)) return false;
  AzaStr from = aza_bytes(shared, 32), info = S("OLM_RATCHET");
  aza_hkdf_extract(aza_bytes(root, 32), &from, 1, key), aza_hkdf_expand(key, &info, 1, both, 64);
  memcpy(next, both, 32), memcpy(chain, both + 32, 32);
  aza_wipe(shared, 32), aza_wipe(key, 32), aza_wipe(both, 64);
  return true;
}

static bool first_secrets(const uint8_t *const secrets[static 3], const uint8_t *const theirs[static 3], uint8_t root[static 32], uint8_t chain[static 32]) {
  uint8_t shared[96], both[64], key[32];
  bool good = true;
  for (int i = 0; i < 3; i++) good &= aza_x25519(secrets[i], theirs[i], shared + 32 * i);
  AzaStr from = aza_bytes(shared, 96), info = S("OLM_ROOT");
  aza_hkdf_extract(AZA_NONE, &from, 1, key), aza_hkdf_expand(key, &info, 1, both, 64);
  memcpy(root, both, 32), memcpy(chain, both + 32, 32);
  aza_wipe(shared, sizeof shared), aza_wipe(both, sizeof both), aza_wipe(key, sizeof key);
  return good;
}

bool olm_begin(Olm *s, const Pair *ours, const uint8_t theirs[static 32], const uint8_t one_time[static 32]) {
  Pair base, ratchet;
  pair_curve(&base), pair_curve(&ratchet);
  *s = (Olm){.active = true};
  bool good = first_secrets((const uint8_t *const[]){ours->secret, base.secret, base.secret}, (const uint8_t *const[]){one_time, theirs, one_time}, s->root, s->sending.key);
  memcpy(s->identity, ours->public, 32), memcpy(s->base, base.public, 32), memcpy(s->one_time, one_time, 32), memcpy(s->ratchet, ratchet.secret, 32);
  aza_wipe(&base, sizeof base), aza_wipe(&ratchet, sizeof ratchet);
  return good;
}

static bool open_with(const OlmKey *key, const OlmMessage *m, AzaBuf *plain) {
  AzaBuf all = {0};
  write_message(&all, m->ratchet, m->index, m->sealed);
  Keys k = keys_of(key->key, 32, "OLM_KEYS");
  bool good = mac_good(&k, aza_all(&all), m->mac) && aza_cbc_open(k.aes, k.iv, m->sealed, plain);
  aza_free(&all), aza_wipe(&k, sizeof k);
  return good;
}

static void keep_skipped(OlmReceiving *r, const OlmKey *k) {
  if (r->count == OLM_SKIPPED) memmove(r->skipped, r->skipped + 1, --r->count * sizeof *r->skipped);
  r->skipped[r->count++] = *k;
}

static bool receive(OlmReceiving *r, const OlmMessage *m, AzaBuf *plain) {
  if (m->index < r->chain.index) {
    for (uint32_t i = 0; i < r->count; i++) if (r->skipped[i].index == m->index) {
      if (!open_with(&r->skipped[i], m, plain)) return false;
      memmove(r->skipped + i, r->skipped + i + 1, (--r->count - i) * sizeof *r->skipped);
      return true;
    }
    return false;
  }
  if (m->index - r->chain.index > OLM_GAP) return false;
  OlmReceiving next = *r;
  while (next.chain.index < m->index) {
    if (m->index - next.chain.index > OLM_SKIPPED) { chain_next(&next.chain); continue; }
    OlmKey k = chain_message(&next.chain);
    keep_skipped(&next, &k);
  }
  OlmKey k = chain_message(&next.chain);
  bool good = open_with(&k, m, plain);
  if (good) *r = next;
  aza_wipe(&next, sizeof next), aza_wipe(&k, sizeof k);
  return good;
}

static bool activate(Olm *s) {
  Pair ours;
  uint8_t root[32], chain[32];
  pair_curve(&ours);
  bool good = root_next(s->root, ours.secret, s->ratchet, root, chain);
  if (good) memcpy(s->root, root, 32), memcpy(s->ratchet, ours.secret, 32), memcpy(s->sending.key, chain, 32), s->sending.index = 0, s->active = true;
  aza_wipe(&ours, sizeof ours), aza_wipe(root, 32), aza_wipe(chain, 32);
  return good;
}

bool olm_open(Olm *s, const OlmMessage *m, AzaBuf *plain) {
  for (uint32_t i = 0; i < s->count; i++) if (!memcmp(s->receiving[i].theirs, m->ratchet, 32)) return receive(&s->receiving[i], m, plain);
  // A new ratchet key of theirs: a step of the root for it, and with our next message one of ours.
  if (!s->active && !activate(s)) return false;
  OlmReceiving r = {0};
  uint8_t root[32];
  memcpy(r.theirs, m->ratchet, 32);
  bool good = root_next(s->root, s->ratchet, m->ratchet, root, r.chain.key) && receive(&r, m, plain);
  if (good) {
    if (s->count == OLM_RECEIVING) memmove(s->receiving, s->receiving + 1, --s->count * sizeof *s->receiving);
    s->receiving[s->count++] = r;
    memcpy(s->root, root, 32), memcpy(s->ratchet, m->ratchet, 32), s->active = false, s->sending = (OlmKey){0};
  }
  aza_wipe(&r, sizeof r), aza_wipe(root, 32);
  return good;
}

bool olm_accept(Olm *s, const Pair *ours, const Pair *one_time, const OlmPreKey *m, AzaBuf *plain) {
  *s = (Olm){.count = 1};
  OlmReceiving *r = &s->receiving[0];
  if (!first_secrets((const uint8_t *const[]){one_time->secret, ours->secret, one_time->secret}, (const uint8_t *const[]){m->identity, m->base, m->base}, s->root, r->chain.key)) return false;
  memcpy(s->identity, m->identity, 32), memcpy(s->base, m->base, 32), memcpy(s->one_time, m->one_time, 32), memcpy(s->ratchet, m->message.ratchet, 32), memcpy(r->theirs, m->message.ratchet, 32);
  return receive(r, &m->message, plain);
}

bool olm_seal(Olm *s, AzaStr plain, AzaBuf *out, bool *pre_key) {
  if (!s->active && !activate(s)) return false;
  uint8_t public[32], mac[32];
  aza_x25519_public(s->ratchet, public);
  OlmKey key = chain_message(&s->sending);
  Keys k = keys_of(key.key, 32, "OLM_KEYS");
  AzaBuf sealed = {0}, message = {0};
  aza_cbc_seal(k.aes, k.iv, plain, &sealed);
  write_message(&message, public, key.index, aza_all(&sealed));
  mac_of(&k, aza_all(&message), mac), aza_add(&message, aza_bytes(mac, 8));
  *pre_key = !s->count;  // until they answer, each message says how to begin
  if (*pre_key) {
    aza_add_byte(out, 3);
    put_bytes(out, 0x0a, aza_bytes(s->one_time, 32)), put_bytes(out, 0x12, aza_bytes(s->base, 32)), put_bytes(out, 0x1a, aza_bytes(s->identity, 32)), put_bytes(out, 0x22, aza_all(&message));
  } else aza_add(out, aza_all(&message));
  aza_free(&sealed), aza_free(&message), aza_wipe(&k, sizeof k), aza_wipe(&key, sizeof key);
  return true;
}

// Kept as its numbers and keys one after the other.
void olm_pack(AzaBuf *b, const Olm *s) {
#define KEY(k) aza_add(b, aza_bytes(k, 32))
#define NUMBER(n) aza_put_le64(aza_add_space(b, 8), n)
  aza_add_byte(b, 1), aza_add_byte(b, s->active), aza_add_byte(b, (uint8_t)s->count);
  KEY(s->identity), KEY(s->base), KEY(s->one_time), KEY(s->root), KEY(s->ratchet), KEY(s->sending.key), NUMBER(s->sending.index);
  for (uint32_t i = 0; i < s->count; i++) {
    const OlmReceiving *r = &s->receiving[i];
    KEY(r->theirs), KEY(r->chain.key), NUMBER(r->chain.index), aza_add_byte(b, (uint8_t)r->count);
    for (uint32_t k = 0; k < r->count; k++) KEY(r->skipped[k].key), NUMBER(r->skipped[k].index);
  }
#undef KEY
#undef NUMBER
}
bool olm_unpack(AzaStr bytes, Olm *s) {
  bool bad = false;
#define TAKE(n) ({ const char *at_ = bytes.at; static const char none_[32]; if (bytes.length < (n)) bad = true, at_ = none_; else bytes = aza_from(bytes, n); at_; })
#define KEY(k) memcpy(k, TAKE(32), 32)
  *s = (Olm){0};
  bad = *TAKE(1) != 1;
  s->active = *TAKE(1), s->count = (uint8_t)*TAKE(1);
  if (s->count > OLM_RECEIVING) return false;
  KEY(s->identity), KEY(s->base), KEY(s->one_time), KEY(s->root), KEY(s->ratchet), KEY(s->sending.key), s->sending.index = aza_le64(TAKE(8));
  for (uint32_t i = 0; i < s->count; i++) {
    OlmReceiving *r = &s->receiving[i];
    KEY(r->theirs), KEY(r->chain.key), r->chain.index = aza_le64(TAKE(8)), r->count = (uint8_t)*TAKE(1);
    if (r->count > OLM_SKIPPED) return false;
    for (uint32_t k = 0; k < r->count; k++) KEY(r->skipped[k].key), r->skipped[k].index = aza_le64(TAKE(8));
  }
  return !bad;
#undef KEY
#undef TAKE
}

// ---- Megolm. Its ratchet is four parts: the last moves with every message, the one before with every 256th, and so on, each anew from the one that
// moved, so that any place ahead is a thousand steps away at most.

static void rehash(Ratchet *r, int from, int to) {
  uint8_t seed = (uint8_t)to, out[32];
  AzaStr s = aza_bytes(&seed, 1);
  aza_hmac_sha256(aza_bytes(r->bytes + 32 * from, 32), &s, 1, out);
  memcpy(r->bytes + 32 * to, out, 32);
}
static void ratchet_next(Ratchet *r) {
  r->index++;
  int moved = r->index & 0xffffff ? r->index & 0xffff ? r->index & 0xff ? 3 : 2 : 1 : 0;
  for (int i = 3; i >= moved; i--) rehash(r, moved, i);
}
void ratchet_to(Ratchet *r, uint32_t index) {
  for (int part = 0; part < 4; part++) {
    int shift = (3 - part) * 8;
    uint32_t mask = ~0u << shift, steps = ((index >> shift) - (r->index >> shift)) & 0xff;
    if (!steps) {
      if (index >= r->index) continue;
      steps = 256;
    }
    for (; steps > 1; steps--) rehash(r, part, part);
    for (int i = 3; i >= part; i--) rehash(r, part, i);
    r->index = index & mask;
  }
}

void group_new(GroupOut *g) { aza_random(g->ratchet.bytes, 128), g->ratchet.index = 0, pair_ed(&g->signer); }

static void write_key(uint8_t version, const Ratchet *r, const uint8_t signer[static 32], uint8_t out[static GROUP_EXPORT]) {
  out[0] = version, aza_put_be32(out + 1, r->index), memcpy(out + 5, r->bytes, 128), memcpy(out + 133, signer, 32);
}
void group_export(const Ratchet *r, const uint8_t signer[static 32], uint8_t out[static GROUP_EXPORT]) { write_key(1, r, signer, out); }
void group_key(const GroupOut *g, uint8_t out[static GROUP_KEY]) {
  write_key(2, &g->ratchet, g->signer.public, out);
  aza_ed25519_sign(g->signer.secret, aza_bytes(out, GROUP_EXPORT), out + GROUP_EXPORT);
}

bool group_in(GroupIn *g, AzaStr key) {
  if (key.length < GROUP_EXPORT || (key.at[0] != 1 && key.at[0] != 2)) return false;
  memcpy(g->first.bytes, key.at + 5, 128), g->first.index = aza_be32(key.at + 1), g->latest = g->first, memcpy(g->signer, key.at + 133, 32);
  return key.at[0] == 1 || (key.length == GROUP_KEY && aza_ed25519_verify(g->signer, aza_upto(key, GROUP_EXPORT), (const uint8_t *)key.at + GROUP_EXPORT));
}

static void write_group(AzaBuf *b, uint32_t index, AzaStr sealed) {
  aza_add_byte(b, 3), aza_add_byte(b, 0x08), put_number(b, index);
  if (sealed.length) put_bytes(b, 0x12, sealed);
}

void group_seal(GroupOut *g, AzaStr plain, AzaBuf *out) {
  Keys k = keys_of(g->ratchet.bytes, 128, "MEGOLM_KEYS");
  AzaBuf sealed = {0}, message = {0};
  uint8_t mac[32], signature[64];
  aza_cbc_seal(k.aes, k.iv, plain, &sealed);
  write_group(&message, g->ratchet.index, aza_all(&sealed));
  mac_of(&k, aza_all(&message), mac), aza_add(&message, aza_bytes(mac, 8));
  aza_ed25519_sign(g->signer.secret, aza_all(&message), signature), aza_add(&message, aza_bytes(signature, 64));
  aza_add(out, aza_all(&message));
  aza_free(&sealed), aza_free(&message), aza_wipe(&k, sizeof k);
  ratchet_next(&g->ratchet);
}

static const Ratchet *ratchet_at(GroupIn *g, uint32_t index) {
  if (g->first.index == index) return &g->first;
  if (index < g->first.index) return NULL;
  if (g->latest.index > index) g->latest = g->first;
  if (g->latest.index != index) ratchet_to(&g->latest, index);
  return &g->latest;
}

GroupOpened group_open(GroupIn *g, AzaStr message, AzaBuf *plain, uint32_t *index) {
  if (message.length < 74 || message.at[0] != 3) return GROUP_MALFORMED;
  uint32_t at = 0;
  AzaStr sealed = AZA_NONE, mac = {message.at + message.length - 72, 8};
  Fields f = {.rest = {message.at + 1, message.length - 73}};
  while (next_field(&f)) {
    if ((f.field == 1 && f.kind != 0) || (f.field == 2 && f.kind != 2)) return GROUP_MALFORMED;
    if (f.field == 1) at = (uint32_t)f.number;
    else if (f.field == 2) sealed = f.bytes;
  }
  if (f.bad) return GROUP_MALFORMED;
  AzaBuf all = {0};
  write_group(&all, at, sealed);
  AzaStr said = {all.at, all.length};
  aza_add(&all, mac);
  GroupOpened is = GROUP_WRONG;
  if (aza_ed25519_verify(g->signer, aza_all(&all), (const uint8_t *)message.at + message.length - 64)) {
    const Ratchet *r = ratchet_at(g, at);
    if (!r) is = GROUP_TOO_EARLY;
    else {
      Keys k = keys_of(r->bytes, 128, "MEGOLM_KEYS");
      said.at = all.at;
      if (mac_good(&k, said, mac) && aza_cbc_open(k.aes, k.iv, sealed, plain)) is = GROUP_OPENED;
      aza_wipe(&k, sizeof k);
    }
  }
  if (index) *index = at;
  aza_free(&all);
  return is;
}

GroupOrder group_compare(GroupIn *a, GroupIn *b) {
  if (memcmp(a->signer, b->signer, 32)) return GROUP_APART;
  GroupIn *early = a->first.index <= b->first.index ? a : b, *late = early == a ? b : a;
  const Ratchet *r = ratchet_at(early, late->first.index);
  if (!aza_same_secret(r->bytes, late->first.bytes, 128)) return GROUP_APART;
  return a->first.index == b->first.index ? GROUP_SAME : early == a ? GROUP_BETTER : GROUP_WORSE;
}

// ---- the box. What it says of itself is nothing: the first library that made these left the text out of the MAC, and so it has to stay.

bool box_seal(const uint8_t public[static 32], AzaStr plain, uint8_t ephemeral[static 32], uint8_t mac[static 8], AzaBuf *sealed) {
  Pair p;
  uint8_t shared[32], whole[32];
  pair_curve(&p);
  if (!aza_x25519(p.secret, public, shared)) return false;
  Keys k = keys_of(shared, 32, "");
  aza_cbc_seal(k.aes, k.iv, plain, sealed), mac_of(&k, AZA_NONE, whole);
  memcpy(ephemeral, p.public, 32), memcpy(mac, whole, 8);
  aza_wipe(&p, sizeof p), aza_wipe(shared, 32), aza_wipe(&k, sizeof k);
  return true;
}
bool box_open(const Pair *ours, const uint8_t ephemeral[static 32], AzaStr mac, AzaStr sealed, AzaBuf *plain) {
  uint8_t shared[32], whole[32];
  if (!aza_x25519(ours->secret, ephemeral, shared)) return false;
  Keys k = keys_of(shared, 32, "");
  mac_of(&k, AZA_NONE, whole);
  bool good = mac.length && mac.length <= 32 && aza_same_secret(whole, mac.at, mac.length) && aza_cbc_open(k.aes, k.iv, sealed, plain);
  aza_wipe(shared, 32), aza_wipe(&k, sizeof k);
  return good;
}
