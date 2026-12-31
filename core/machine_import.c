// The keys as the Rust engine kept them (matrix-sdk-crypto.sqlite3 beside our store), read once into ours, at the first start after it. That file stays as
// it is, but nothing goes back into it: what's been sent since is only here.
//
// It's a plain SQLite file whose values are sealed one by one (XChaCha20-Poly1305), under a key that is sealed with ours; inside, MessagePack by field
// name. In a browser it was IndexedDB, with JSON inside: web/core.ts writes what's in there into a file of lines. Goes when nobody has that engine any more.

#include <stdlib.h>

#include "../.deps/protocol/c/crypto/curve25519.h"
#include "../.deps/protocol/c/crypto/sha2.h"
#include "base64.h"
#include "machine.h"
#include "old_sqlite.h"
#include "pack.h"
#include "pickle.h"

bool import_old(Machine *m, const char *folder, const uint8_t key[static 32], bool *found, Problem *p);
Device *device_read(AzaStr user, AzaStr id, const AzaJson *keys);
Identity *identity_read(AzaStr user, const AzaJson *master, const AzaJson *self, const AzaJson *users);

// ---- opening a value

static uint32_t left(uint32_t x, int n) { return x << n | x >> (32 - n); }
static void rounds(uint32_t s[static 16]) {
#define Q(a, b, c, d) (s[a] += s[b], s[d] = left(s[d] ^ s[a], 16), s[c] += s[d], s[b] = left(s[b] ^ s[c], 12), s[a] += s[b], s[d] = left(s[d] ^ s[a], 8), s[c] += s[d], s[b] = left(s[b] ^ s[c], 7))
  for (int i = 0; i < 10; i++) Q(0, 4, 8, 12), Q(1, 5, 9, 13), Q(2, 6, 10, 14), Q(3, 7, 11, 15), Q(0, 5, 10, 15), Q(1, 6, 11, 12), Q(2, 7, 8, 13), Q(3, 4, 9, 14);
#undef Q
}
static void begin(uint32_t s[static 16], const uint8_t key[static 32]) { memcpy(s, "expand 32-byte k", 16), memcpy(s + 4, key, 32); }
static void stream(const uint8_t key[static 32], const uint8_t nonce[static 8], uint32_t count, uint8_t out[static 64]) {
  uint32_t s[16] = {0}, start[16];
  begin(s, key), s[12] = count, memcpy(s + 14, nonce, 8), memcpy(start, s, 64), rounds(s);
  for (int i = 0; i < 16; i++) s[i] += start[i];
  memcpy(out, s, 64);
}

static void poly1305(const uint8_t key[static 32], AzaStr text, uint8_t tag[static 16]) {  // of a text and its length, as the box has it: no other data
  const uint64_t M = 0xfffffffffff;  // 44 bits, 44 and 42
  uint64_t t0 = aza_le64(key), t1 = aza_le64(key + 8), r0 = t0 & 0xffc0fffffff, r1 = (t0 >> 44 | t1 << 20) & 0xfffffc0ffff, r2 = t1 >> 24 & 0x00ffffffc0f, h0 = 0, h1 = 0, h2 = 0;
  size_t whole = (text.length + 15) / 16 * 16;
  for (size_t at = 0; at < whole + 16; at += 16) {
    uint8_t block[16] = {0};
    if (at == whole) aza_put_le64(block + 8, text.length);
    else memcpy(block, text.at + at, text.length - at < 16 ? text.length - at : 16);
    uint64_t a = aza_le64(block), b = aza_le64(block + 8);
    h0 += a & M, h1 += (a >> 44 | b << 20) & M, h2 += (b >> 24 & 0x3ffffffffff) | 1ull << 40;
    unsigned __int128 d0 = (unsigned __int128)h0 * r0 + (unsigned __int128)h1 * (r2 * 20) + (unsigned __int128)h2 * (r1 * 20), d1 = (unsigned __int128)h0 * r1 + (unsigned __int128)h1 * r0 + (unsigned __int128)h2 * (r2 * 20),
                      d2 = (unsigned __int128)h0 * r2 + (unsigned __int128)h1 * r1 + (unsigned __int128)h2 * r0;
    uint64_t c = (uint64_t)(d0 >> 44);
    h0 = (uint64_t)d0 & M, d1 += c, c = (uint64_t)(d1 >> 44), h1 = (uint64_t)d1 & M, d2 += c, c = (uint64_t)(d2 >> 42), h2 = (uint64_t)d2 & 0x3ffffffffff, h0 += c * 5, c = h0 >> 44, h0 &= M, h1 += c;
  }
  uint64_t c = h1 >> 44;
  h1 &= M, h2 += c, c = h2 >> 42, h2 &= 0x3ffffffffff, h0 += c * 5, c = h0 >> 44, h0 &= M, h1 += c, c = h1 >> 44, h1 &= M, h2 += c;
  uint64_t g0 = h0 + 5, g1, g2;
  c = g0 >> 44, g0 &= M, g1 = h1 + c, c = g1 >> 44, g1 &= M, g2 = h2 + c - (1ull << 42);
  uint64_t keep = (g2 >> 63) - 1;
  h0 = (h0 & ~keep) | (g0 & keep), h1 = (h1 & ~keep) | (g1 & keep), h2 = (h2 & ~keep) | (g2 & keep);
  unsigned __int128 low = (unsigned __int128)(h0 | h1 << 44) + aza_le64(key + 16);
  aza_put_le64(tag, (uint64_t)low), aza_put_le64(tag + 8, (h1 >> 20 | h2 << 24) + aza_le64(key + 24) + (uint64_t)(low >> 64));
}

static bool open_box(const uint8_t key[static 32], const uint8_t nonce[static 24], AzaStr sealed, AzaBuf *out) {
  if (sealed.length < 16) return false;
  uint32_t s[16];
  uint8_t sub[32], block[64], tag[16];
  begin(s, key), memcpy(s + 12, nonce, 16), rounds(s), memcpy(sub, s, 16), memcpy(sub + 16, s + 12, 16);
  AzaStr text = aza_upto(sealed, sealed.length - 16);
  stream(sub, nonce + 16, 0, block), poly1305(block, text, tag);
  if (!aza_same_secret(tag, text.at + text.length, 16)) return false;
  size_t from = out->length;
  aza_add(out, text);
  for (size_t at = 0; at < text.length; at++) {
    if (at % 64 == 0) stream(sub, nonce + 16, (uint32_t)(at / 64) + 1, block);
    out->at[from + at] ^= (char)block[at % 64];
  }
  aza_wipe(sub, 32), aza_wipe(block, 64);
  return true;
}

static bool open_value(const uint8_t key[static 32], const AzaJson *box, AzaBuf *out) {  // {ciphertext, nonce}
  uint8_t nonce[24];
  const AzaJson *sealed = aza_json_get(box, "ciphertext");
  AzaBuf bytes = {0};
  if (aza_json_is(sealed, AZA_LISTED)) AZA_EACH(n, sealed) aza_add_byte(&bytes, (uint8_t)aza_json_int(n, 0));
  bool good = pickle_bytes(aza_json_get(box, "nonce"), nonce, 24) && open_box(key, nonce, aza_json_is(sealed, AZA_STRING) ? sealed->text : aza_all(&bytes), out);
  aza_free(&bytes);
  return good;
}

typedef void With(Machine *m, const AzaJson *v, bool flag);
#ifdef __wasm__
typedef struct { AzaStr lines; uint8_t key[32]; } Old;           // KIND, 0 or 1, what is sealed, its nonce, with tabs between them; without a nonce it isn't sealed
static bool line_next(AzaStr *rest, AzaStr of[static 4]) {
  if (!rest->length) return false;
  AzaStr line = aza_split(rest, S("\n"));
  for (int i = 0; i < 4; i++) of[i] = aza_split(&line, S("\t"));
  return true;
}
static const AzaJson *value(Old *o, AzaArena *arena, const AzaStr of[static 4]) {
  AzaBuf sealed = {0}, nonce = {0}, plain = {0};
  const AzaJson *v = NULL;
  if (base64_read(&sealed, of[2]) && base64_read(&nonce, of[3]) && (!nonce.length ? (aza_add(&plain, aza_all(&sealed)), true) : nonce.length == 24 && open_box(o->key, (const uint8_t *)nonce.at, aza_all(&sealed), &plain)))
    v = aza_json_read(arena, aza_put_str(arena, aza_all(&plain)), NULL);
  if (plain.at) aza_wipe(plain.at, plain.length);
  aza_free(&plain), aza_free(&nonce), aza_free(&sealed);
  return v;
}
// A notification extension has 24 MB for everything, and an old account many thousands of keys: so many are held at a time.
enum { BATCH = 1024 };
static void put_away(Machine *m) {
  machine_save(m);
  if (!m->dirty.groups.count && !m->dirty.sessions.count && !m->dirty.devices.count && !m->dirty.identities.count) machine_forget(m);
}

static void each(Old *o, const char *kind, With *with, Machine *m) {
  size_t unread = 0, read = 0;
  AzaStr rest = o->lines, of[4];
  while (line_next(&rest, of)) {
    if (!text_is(of[0], kind)) continue;
    AzaArena arena = {0};
    const AzaJson *v = value(o, &arena, of);
    if (v) with(m, v, text_is(of[1], "1"));
    else unread++;
    aza_arena_wipe(&arena);
    if (++read % BATCH == 0) put_away(m);
  }
  put_away(m);
  if (unread) aza_log("%zu of the old keys didn't read: %s", unread, kind);
}
static const AzaJson *named(Old *o, AzaArena *arena, const char *name) {
  AzaStr rest = o->lines, of[4];
  while (line_next(&rest, of)) if (text_is(of[0], name)) return value(o, arena, of);
  return NULL;
}
#else
typedef struct { OldFile *f; uint8_t key[32]; bool bad; } Old;

static const AzaJson *value(Old *o, AzaArena *arena, AzaStr bytes) {
  AzaBuf plain = {0};
  const AzaJson *v = NULL;
  if (bytes.at && open_value(o->key, unpack_json(&(Unpack){.rest = bytes}, arena), &plain)) {
    AzaStr text = aza_put_str(arena, aza_all(&plain));
    v = text.length && strchr("{[\"", text.at[0]) ? aza_json_read(arena, text, NULL) : NULL;  // a few are JSON, and no MessagePack we look for begins so
    if (!v) v = unpack_json(&(Unpack){.rest = text}, arena);
  }
  if (plain.at) aza_wipe(plain.at, plain.length);
  aza_free(&plain);
  return v;
}

// A notification extension has 24 MB for everything, and an old account many thousands of keys: so many are held at a time.
enum { BATCH = 1024 };
static void put_away(Machine *m) {
  machine_save(m);
  if (!m->dirty.groups.count && !m->dirty.sessions.count && !m->dirty.devices.count && !m->dirty.identities.count) machine_forget(m);
}

typedef struct { Old *o; With *with; Machine *m; int data, flag; size_t unread, read; } EachOld;
static bool one_old(void *of, int64_t id, const OldValue *row, int count) {
  EachOld *e = of;
  AzaArena arena = {0};
  const AzaJson *v = e->data < count ? value(e->o, &arena, row[e->data].s) : NULL;
  (void)id;
  if (v) e->with(e->m, v, e->flag >= 0 && e->flag < count && row[e->flag].n);
  else e->unread++;
  aza_arena_wipe(&arena);
  if (++e->read % BATCH == 0) put_away(e->m);
  return true;
}
static void each(Old *o, const char *table, With *with, Machine *m) {
  EachOld e = {.o = o, .with = with, .m = m, .data = old_column(o->f, table, "data"), .flag = old_column(o->f, table, "backed_up")};
  if (e.data < 0) return;                                     // a table it hadn't yet
  old_each(o->f, table, one_old, &e), put_away(m);
  if (e.unread) aza_log("%zu of the old keys didn't read: %s", e.unread, table);
}
typedef struct { AzaStr name; AzaBuf *out; } OneKv;
static bool one_kv(void *of, int64_t id, const OldValue *v, int count) {
  OneKv *k = of;
  (void)id;
  if (count < 2 || !aza_same(v[0].s, k->name)) return true;
  return aza_add(k->out, v[1].s), false;
}
static const AzaJson *named(Old *o, AzaArena *arena, const char *name) {
  AzaBuf b = {0};
  old_each(o->f, "kv", one_kv, &(OneKv){aza_str(name), &b});
  const AzaJson *v = b.length ? value(o, arena, aza_put_str(arena, aza_all(&b))) : NULL;
  aza_free(&b);
  return v;
}
#endif

// ---- what's in them

static AzaStr kept(AzaStr s) { return (AzaStr){aza_text(s), s.length}; }
static uint64_t uint_at(const AzaJson *v, const char *name) { uint64_t n = 0; json_uint(aza_json_get(v, name), &n); return n; }

static bool ed_pair(const AzaJson *v, Pair *out) {  // {"Normal": its seed}
  if (aza_json_get(v, "Normal")) v = aza_json_get(v, "Normal");
  if (!pickle_bytes(v, out->secret, 32) && !base64_exactly(aza_json_str(v), out->secret, 32)) return false;
  aza_ed25519_public(out->secret, out->public);
  return true;
}
static bool curve_pair(const AzaJson *v, Pair *out) {
  if (!pickle_bytes(v, out->secret, 32)) return false;
  aza_x25519_public(out->secret, out->public);
  return true;
}

static bool take_own(Machine *m, const AzaJson *v) {
  const AzaJson *a = aza_json_get(v, "pickle"), *once = aza_json_get(a, "one_time_keys"), *fresh = aza_json_get(once, "public_keys"), *all = aza_json_get(once, "private_keys"), *fallback = aza_json_get(a, "fallback_keys");
  OwnKeys *k = &m->own;
  if (!text_same(str_at(v, "user_id"), m->me) || !text_same(str_at(v, "device_id"), m->device) || !ed_pair(aza_json_get(a, "signing_key"), &k->ed) || !curve_pair(aza_json_get(a, "diffie_hellman_key"), &k->curve)) return false;
  k->next_once = uint_at(once, "next_key_id"), k->uploaded = uint_at(v, "uploaded_signed_key_count"), k->fallback_made = uint_at(v, "fallback_key_creation_timestamp"), k->shared = aza_json_true(aza_json_get(v, "shared"));
  if (aza_json_is(all, AZA_OBJECT)) AZA_EACH(one, all) {
    OnceKey n = {.published = true};
    if (!aza_uint(one->key, &n.id) || !curve_pair(one, &n.pair)) continue;
    if (aza_json_is(fresh, AZA_OBJECT)) AZA_EACH(f, fresh) if (aza_same(f->key, one->key)) n.published = false;
    AZA_PUSH(&k->once, n);
  }
  k->next_fallback = uint_at(fallback, "key_id");
  static const char *const names[] = {"fallback_key", "previous_fallback_key"};
  for (int i = 0; i < 2; i++) {
    const AzaJson *f = aza_json_get(fallback, names[i]);
    OnceKey n = {.id = uint_at(f, "key_id"), .published = aza_json_true(aza_json_get(f, "published"))};
    if (curve_pair(aza_json_get(f, "key"), &n.pair)) k->fallback[k->fallbacks++] = n;
  }
  return m->dirty.own = true;
}

static void take_session(Machine *m, const AzaJson *v, bool flag) {
  (void)flag;
  Session2 *s = AZA_NEW(Session2);
  AzaArena arena = {0};
  if (!base64_exactly(str_at(v, "sender_key"), s->peer, 32) || !pickle_olm(aza_json_get(v, "pickle"), &s->s)) { free(s); return; }
  s->id = kept(olm_id(&arena, s->s.identity, s->s.base, s->s.one_time)), s->created = uint_at(v, "creation_time"), s->used = uint_at(v, "last_use_time");
  AzaStr peer = aza_bytes(s->peer, 32);
  Sessions *all = map_get(&m->peers, peer);
  if (!all) map_put(&m->peers, peer, all = AZA_NEW(Sessions));
  AZA_PUSH(all, s);
  map_put(&m->dirty.sessions, s->id, s);
  aza_arena_free(&arena);
}

static void take_group(Machine *m, const AzaJson *v, bool flag) {
  Group *g = AZA_NEW(Group);
  AzaArena arena = {0};
  AzaStr room = str_at(v, "room_id");
  if (!room.at || !text_is(text_or(str_at(v, "algorithm"), S("m.megolm.v1.aes-sha2")), "m.megolm.v1.aes-sha2") || !base64_exactly(str_at(v, "sender_key"), g->sender, 32) || !pickle_group(aza_json_get(v, "pickle"), &g->in)) { free(g); return; }
  g->room = kept(room), g->id = kept(base64_of(&arena, g->in.signer, 32)), g->backed = flag, g->imported = aza_json_true(aza_json_get(v, "imported")), g->shared_history = aza_json_true(aza_json_get(v, "shared_history"));
  g->has_claimed = base64_exactly(str_at(aza_json_get(v, "signing_key"), "ed25519"), g->claimed, 32);
  const AzaJson *from = aza_json_get(v, "sender_data"), *of;
  if ((of = aza_json_get(from, "DeviceInfo"))) g->from = FROM_DEVICE, of = aza_json_get(of, "device_keys");
  else if ((of = aza_json_get(from, "VerificationViolation"))) g->from = FROM_VIOLATED;
  else if ((of = aza_json_get(from, "SenderUnverified"))) g->from = FROM_UNVERIFIED;
  else if ((of = aza_json_get(from, "SenderVerified"))) g->from = FROM_VERIFIED;
  else if ((of = aza_json_get(from, "SenderKnown"))) g->from = aza_json_true(aza_json_get(of, "master_key_verified")) ? FROM_VERIFIED : FROM_UNVERIFIED;
  else g->not_theirs = aza_json_true(aza_json_get(aza_json_get(from, "UnknownDevice"), "owner_check_failed"));
  if (g->from) g->user = kept(str_at(of, "user_id")), g->device = kept(str_at(of, "device_id"));
  if (g->from && !g->user.at) g->from = FROM_UNKNOWN;
  AzaStr key = CAT(&arena, g->room, S("|"), g->id);
  map_put(&m->groups, key, g), map_put(&m->dirty.groups, key, NULL);
  aza_arena_free(&arena);
}

static Person *person(Machine *m, AzaStr user) {
  Person *p = map_get(&m->people, user);
  if (!p) map_put(&m->people, user, p = AZA_NEW(Person));
  return p;
}
static void take_device(Machine *m, const AzaJson *v, bool flag) {
  (void)flag;
  const AzaJson *keys = aza_json_get(v, "device_keys");
  if (!keys) keys = aza_json_get(v, "inner");
  AzaStr user = str_at(keys, "user_id"), id = str_at(keys, "device_id"), trust = str_at(v, "trust_state");
  Device *d = user.at && id.at ? device_read(user, id, keys) : NULL;
  if (!d) return;
  d->trust = text_is(trust, "Verified") ? TRUST_VERIFIED : text_is(trust, "BlackListed") ? TRUST_BLOCKED : TRUST_UNSET;
  d->told_none = aza_json_true(aza_json_get(v, "withheld_code_sent")), d->wedging = (uint32_t)uint_at(v, "olm_wedging_index");
  map_put(&person(m, user)->devices, d->id, d), device_changed(m, d);
}
static void take_identity(Machine *m, const AzaJson *v, bool flag) {
  (void)flag;
  const AzaJson *own = aza_json_get(v, "Own"), *other = aza_json_get(v, "Other"), *of = own ? own : other, *is = aza_json_get(own, "verified");
  AzaStr user = str_at(of, "user_id");
  Identity *i = user.at ? identity_read(user, aza_json_get(of, "master_key"), aza_json_get(of, "self_signing_key"), own ? aza_json_get(of, "user_signing_key") : NULL) : NULL;
  if (!i) return;
  if (own) i->own = aza_json_true(is) || text_is(aza_json_str(is), "Verified") ? OWN_VERIFIED : text_is(aza_json_str(is), "VerificationViolation") ? OWN_VIOLATED : OWN_NEW;
  i->was_verified = aza_json_true(aza_json_get(other, "previously_verified"));
  const AzaJson *pinned = aza_json_get(aza_json_get(other, "pinned_master_key"), "keys");
  if (aza_json_is(pinned, AZA_OBJECT) && pinned->first) base64_exactly(aza_json_str(pinned->first), i->pinned, 32);
  person(m, user)->identity = i, identity_changed(m, i);
}
static void take_tracked(Machine *m, const AzaJson *v, bool flag) {
  (void)flag;
  AzaStr user = str_at(v, "user_id");
  if (!user.at) return;
  Tracked *t = AZA_NEW(Tracked);
  t->dirty = aza_json_true(aza_json_get(v, "dirty")), t->at = t->dirty ? ++m->looks : 0;
  map_put(&m->tracked, user, t), map_put(&m->dirty.tracked, user, NULL);
}
static void take_withheld(Machine *m, const AzaJson *v, bool flag) {
  (void)flag;
  const AzaJson *c = aza_json_get(v, "content");
  AzaStr room = str_at(c, "room_id"), id = str_at(c, "session_id"), code = str_at(c, "code");
  AzaArena arena = {0};
  if (room.at && id.at && code.at) map_put(&m->dirty.withheld, CAT(&arena, room, S("|"), id), aza_text(code));
  aza_arena_free(&arena);
}

static bool take_private(Machine *m, const AzaJson *v) {
  static const char *const names[] = {"master_key", "self_signing_key", "user_signing_key"};
  for (int i = 0; i < 3; i++) m->private.has[i] = ed_pair(aza_json_get(aza_json_get(aza_json_get(v, "keys"), names[i]), "pickle"), &m->private.pair[i]);
  return m->dirty.private = true;
}

static void derived(const uint8_t from[static 32], AzaStr info, uint8_t out[static 32]) { aza_hkdf(aza_bytes(from, 32), &info, 1, out); }

bool import_old(Machine *m, const char *folder, const uint8_t key[static 32], bool *found, Problem *p) {
  AzaArena arena = {0};
  *found = false;
  if (!folder) return true;
  Old o = {0};
#ifdef __wasm__
  AzaBuf file = {0}, keys = {0};
  AzaStr path = CAT(&arena, S("/old/"), aza_str(folder)), of[4];
  if (!aza_exists(path.at)) { aza_arena_free(&arena); return true; }
  bool good = aza_read_file(&file, path.at, NULL);
  o.lines = aza_all(&file);
  AzaStr rest = o.lines;
  good = good && line_next(&rest, of) && base64_read(&keys, of[2]);   // the first is what seals the others, sealed itself
  if (good) {
    AzaBuf own = {0};
    const AzaJson *box = unpack_json(&(Unpack){.rest = aza_all(&keys)}, &arena);
    uint8_t first[32], outer[32];                             // here it was derived once more than on a phone
    derived(key, S("CRYPTOSTORE_CIPHER"), first), derived(first, S("matrix-sdk-store-encryption"), outer);
    good = open_value(text_is(aza_json_str(aza_json_get(box, "kdf_info")), "None") ? first : outer, aza_json_get(aza_json_get(box, "ciphertext_info"), "ChaCha20Poly1305"), &own) && own.length == 64;
    if (good) memcpy(o.key, own.at, 32), aza_wipe(own.at, own.length);
    aza_free(&own), aza_wipe(first, 32), aza_wipe(outer, 32);
  }
#else
  AzaStr path = CAT(&arena, aza_str(folder), S("/matrix-sdk-crypto.sqlite3"));
  if (!aza_exists(path.at)) { aza_arena_free(&arena); return true; }
  AzaBuf keys = {0}, sealed = {0};
  bool good = (o.f = old_open(path.at, NULL, NULL)) && old_each(o.f, "kv", one_kv, &(OneKv){S("cipher"), &sealed}) && sealed.length;
  if (good) {
    const AzaJson *box = unpack_json(&(Unpack){.rest = aza_all(&sealed)}, &arena);
    uint8_t outer[32];
    derived(key, S("matrix-sdk-store-encryption"), outer);
    good = open_value(text_is(aza_json_str(aza_json_get(box, "kdf_info")), "None") ? key : outer, aza_json_get(aza_json_get(box, "ciphertext_info"), "ChaCha20Poly1305"), &keys) && keys.length == 64;
    if (good) memcpy(o.key, keys.at, 32);
    aza_wipe(outer, 32);
  }
  aza_free(&sealed);
#endif
  const AzaJson *own = good ? named(&o, &arena, "account") : NULL;
  if (own && (good = take_own(m, own))) {
    *found = true;
    // The device's own keys are stored last: a takeover that was cut off is one that never was, and begins anew.
    m->dirty.own = false;
    const AzaJson *private = named(&o, &arena, "identity"), *backup = named(&o, &arena, "recovery_key_v1"), *version = named(&o, &arena, "backup_version_v1");
    if (private) take_private(m, private);
    AzaStr v = aza_json_str(version);
    if (v.at && ((aza_json_get(backup, "inner") && pickle_bytes(aza_json_get(backup, "inner"), m->backup.key, 32)) || pickle_bytes(backup, m->backup.key, 32) || base64_exactly(aza_json_str(backup), m->backup.key, 32))) m->backup.has = m->dirty.backup = true, m->backup.version = kept(v);
#ifdef __wasm__
#define FROM(kind, table) kind
#else
#define FROM(kind, table) table
#endif
    each(&o, FROM("device", "device"), take_device, m), each(&o, FROM("identities", "identity"), take_identity, m), each(&o, FROM("session", "session"), take_session, m);
    each(&o, FROM("inbound_group_session", "inbound_group_session"), take_group, m), each(&o, FROM("tracked_user", "tracked_user"), take_tracked, m), each(&o, FROM("direct_withheld_info", "direct_withheld_info"), take_withheld, m);
    m->dirty.own = true, aza_log("the old engine's keys were taken over");
  }
  if (!good) problem(p, STORE, "The keys of the app before this one don't read");
  if (keys.at) aza_wipe(keys.at, keys.length);
  aza_free(&keys), aza_wipe(o.key, sizeof o.key), aza_arena_wipe(&arena);
#ifdef __wasm__
  aza_wipe(file.at, file.length), aza_free(&file);
#else
  old_close(o.f);
#endif
  return good;
}
