#include "machine.h"

#include <stdlib.h>

#include "../.deps/protocol/c/crypto/curve25519.h"
#include "../.deps/protocol/c/crypto/sha2.h"
#include "base64.h"

enum { MOST_ONCE = 50, QUERY_AT_ONCE = 256, SEND_AT_ONCE = 256, BACKUP_AT_ONCE = 128 };
enum { HOUR = 3600, WEEK = 7 * 24 * HOUR };
#define OLM "m.olm.v1.curve25519-aes-sha2"
#define MEGOLM "m.megolm.v1.aes-sha2"

// machine_store.c
bool store_open(Machine *m, const char *folder, const uint8_t key[static 32], bool *found, Problem *p);
void store_person(Machine *m, AzaStr user, Person *p);
void store_sessions(Machine *m, AzaStr peer, Sessions *out);
Group *store_group(Machine *m, AzaStr room, AzaStr id);
Group **store_groups(Machine *m, const uint8_t *sender, size_t limit, size_t *count);
Outbound *store_room(Machine *m, AzaStr room);
AzaStr store_withheld(Machine *m, AzaArena *arena, AzaStr room, AzaStr id);
bool store_seen(Machine *m, AzaStr hash);
void store_none_backed(Machine *m);
// machine_import.c
bool import_old(Machine *m, const char *folder, const uint8_t key[static 32], bool *found, Problem *p);

// ---- small things

static AzaStr kept(AzaStr s) { return (AzaStr){aza_text(s), s.length}; }
static uint64_t seconds(void) { return (uint64_t)aza_now_ms() / 1000; }
static AzaStr two(AzaArena *arena, AzaStr a, AzaStr b) { return CAT(arena, a, S("|"), b); }
AzaStr key64(AzaArena *arena, const uint8_t key[static 32]) { return base64_of(arena, key, 32); }
static bool same32(const void *a, const void *b) { return !memcmp(a, b, 32); }
static AzaStr new_id(AzaArena *arena) {
  uint8_t random[16];
  aza_random(random, sizeof random);
  AzaBuf b = {0};
  aza_add_hex(&b, aza_bytes(random, sizeof random));
  AzaStr s = aza_put_str(arena, aza_all(&b));
  aza_free(&b);
  return s;
}
AzaStr ed_id(AzaArena *arena, AzaStr of) { return CAT(arena, S("ed25519:"), of); }

static AzaStr built(AzaArena *arena, AzaBuf *b) {
  AzaStr s = aza_put_str(arena, aza_all(b));
  aza_free(b);
  return s;
}
AzaStr json_of(AzaArena *arena, const char *format, ...);  // engine.c

static const AzaJson *json_new(AzaArena *arena, AzaStr text) { return aza_json_read(arena, text, NULL); }

// What a signature is over: all of it but the signatures and what the server adds.
static AzaStr signable(AzaArena *arena, const AzaJson *v) {
  AzaBuf b = {0};
  AzaJsonOut o = {.buf = &b};
  aza_json_open(&o);
  if (aza_json_is(v, AZA_OBJECT)) AZA_EACH(one, v) if (!text_is(one->key, "signatures") && !text_is(one->key, "unsigned")) aza_json_key_str(&o, one->key), aza_json_put(&o, one);
  aza_json_close(&o);
  return json_text(arena, json_new(arena, built(arena, &b)));
}

bool json_signed(const AzaJson *v, AzaStr user, AzaStr key_id, const uint8_t key[static 32]) {
  AzaArena arena = {0};
  uint8_t signature[64];
  const AzaJson *mine = NULL, *all = aza_json_get(v, "signatures");
  if (aza_json_is(all, AZA_OBJECT)) AZA_EACH(one, all) if (aza_same(one->key, user)) mine = one;
  AzaStr text = AZA_NONE;
  if (aza_json_is(mine, AZA_OBJECT)) AZA_EACH(one, mine) if (aza_same(one->key, key_id)) text = aza_json_str(one);
  bool good = base64_exactly(text, signature, 64) && aza_ed25519_verify(key, signable(&arena, v), signature);
  aza_arena_free(&arena);
  return good;
}

static const AzaJson *sign_with(AzaArena *arena, const AzaJson *v, AzaStr user, AzaStr key_id, const uint8_t secret[static 32], bool alone) {  // `alone`: whoever signed before goes
  uint8_t signature[64];
  aza_ed25519_sign(secret, signable(arena, v), signature);
  const AzaJson *all = alone ? NULL : aza_json_get(v, "signatures"), *mine = aza_json_is(all, AZA_OBJECT) ? aza_json_get(all, user.at) : NULL;
  mine = json_with(arena, aza_json_is(mine, AZA_OBJECT) ? mine : NULL, key_id.at, json_str(arena, base64_of(arena, signature, 64)));
  return json_with(arena, v, "signatures", json_with(arena, aza_json_is(all, AZA_OBJECT) ? all : NULL, user.at, mine));
}

// ---- servers and devices that failed: left alone for a while, longer each time

static bool failing(Machine *m, AzaStr who) { const Failed *f = map_get(&m->failed, who); return f && aza_ticks_ms() < f->until; }
static void failed(Machine *m, AzaStr who) {
  Failed *f = map_get(&m->failed, who);
  if (!f) map_put(&m->failed, who, f = AZA_NEW(Failed));
  uint64_t wait = 15000ull << (f->times < 6 ? f->times : 6);
  f->until = aza_ticks_ms() + (wait < 900000 ? wait : 900000), f->times++;
}
static void recovered(Machine *m, AzaStr who) { free(map_take(&m->failed, who)); }
static AzaStr server_of(AzaStr user) { aza_split(&user, S(":")); return text_or(user, S("")); }

// ---- who's who

static void device_free(void *of) { Device *d = of; if (d) aza_arena_free(&d->arena), free(d); }
static void identity_free(Identity *i) { if (i) aza_arena_free(&i->arena), free(i); }
static void person_free(void *of) { Person *p = of; map_free(&p->devices, device_free), identity_free(p->identity), free(p); }

static bool lists(const AzaJson *all, const char *what) {
  if (aza_json_is(all, AZA_LISTED)) AZA_EACH(a, all) if (text_is(aza_json_str(a), what)) return true;
  return false;
}
static AzaStr key_named(const AzaJson *keys, const char *kind, AzaStr id) {
  AzaArena arena = {0};
  AzaStr name = CAT(&arena, aza_str(kind), S(":"), id), found = AZA_NONE;
  if (aza_json_is(keys, AZA_OBJECT)) AZA_EACH(k, keys) if (aza_same(k->key, name)) found = aza_json_str(k);
  aza_arena_free(&arena);
  return found;
}

// NULL: those aren't a device's keys. That they're signed is for whoever got them to see.
Device *device_read(AzaStr user, AzaStr id, const AzaJson *keys) {
  const AzaJson *all = aza_json_get(keys, "keys");
  if (!text_same(str_at(keys, "user_id"), user) || !text_same(str_at(keys, "device_id"), id) || !aza_json_is(all, AZA_OBJECT) || !aza_json_is(aza_json_get(keys, "algorithms"), AZA_LISTED)) return NULL;
  Device *d = AZA_NEW(Device);
  d->user = aza_put_str(&d->arena, user), d->id = aza_put_str(&d->arena, id), d->keys = json_new(&d->arena, json_text(&d->arena, keys));
  d->has_curve = base64_exactly(key_named(all, "curve25519", id), d->curve, 32), d->has_ed = base64_exactly(key_named(all, "ed25519", id), d->ed, 32);
  d->olm = lists(aza_json_get(keys, "algorithms"), OLM), d->dehydrated = aza_json_true(aza_json_get(keys, "dehydrated")) || aza_json_true(aza_json_get(keys, "org.matrix.msc3814.dehydrated"));
  return d;
}
static bool device_signed(const Device *d) {
  AzaArena arena = {0};
  bool good = d->has_ed && json_signed(d->keys, d->user, ed_id(&arena, d->id), d->ed);
  aza_arena_free(&arena);
  return good;
}

static bool first_key(const AzaJson *v, const char *usage, AzaStr user, uint8_t out[static 32]) {  // of a cross-signing key's
  const AzaJson *keys = aza_json_get(v, "keys");
  if (!text_same(str_at(v, "user_id"), user) || !lists(aza_json_get(v, "usage"), usage) || !aza_json_is(keys, AZA_OBJECT)) return false;
  const AzaJson *first = NULL;
  AZA_EACH(k, keys) if (aza_starts(k->key, S("ed25519:")) && (!first || aza_compare(k->key, first->key) < 0)) first = k;
  return first && base64_exactly(aza_json_str(first), out, 32);
}
static bool signed_by_key(const AzaJson *v, AzaStr user, const uint8_t key[static 32]) {
  AzaArena arena = {0};
  bool good = json_signed(v, user, ed_id(&arena, key64(&arena, key)), key);
  aza_arena_free(&arena);
  return good;
}

// NULL: they aren't keys that belong together.
Identity *identity_read(AzaStr user, const AzaJson *master, const AzaJson *self, const AzaJson *users) {
  Identity *i = AZA_NEW(Identity);
  if (first_key(master, "master", user, i->master_key) && first_key(self, "self_signing", user, i->self_key) && signed_by_key(self, user, i->master_key) &&
      (!users || (first_key(users, "user_signing", user, i->users_key) && signed_by_key(users, user, i->master_key)))) {
    i->user = aza_put_str(&i->arena, user);
    i->master = json_new(&i->arena, json_text(&i->arena, master)), i->self = json_new(&i->arena, json_text(&i->arena, self));
    if (users) i->users = json_new(&i->arena, json_text(&i->arena, users));
    memcpy(i->pinned, i->master_key, 32);
    return i;
  }
  identity_free(i);
  return NULL;
}

Person *person_of(Machine *m, AzaStr user) {
  Person *p = map_get(&m->people, user);
  if (p) return p;
  map_put(&m->people, user, p = AZA_NEW(Person));
  store_person(m, user, p);
  return p;
}
Device *device_of(Machine *m, AzaStr user, AzaStr id) { return map_get(&person_of(m, user)->devices, id); }
Device *device_by_key(Machine *m, AzaStr user, const uint8_t curve[static 32]) {
  MAP_EACH(k, &person_of(m, user)->devices) { Device *d = k->value; if (d->has_curve && same32(d->curve, curve)) return d; }
  return NULL;
}
Identity *identity_of(Machine *m, AzaStr user) { return person_of(m, user)->identity; }
void device_changed(Machine *m, const Device *d) {
  AzaArena arena = {0};
  map_put(&m->dirty.devices, two(&arena, d->user, d->id), NULL);
  aza_arena_free(&arena);
}
void identity_changed(Machine *m, const Identity *i) { map_put(&m->dirty.identities, i->user, NULL); }

bool device_own(const Machine *m, const Device *d) { return aza_same(d->user, m->me) && aza_same(d->id, m->device); }
bool identity_signs(const Identity *i, const Device *d) { return i && aza_same(i->user, d->user) && signed_by_key(d->keys, i->user, i->self_key); }
static bool ours_signs(Machine *m, const Identity *other) {
  const Identity *own = identity_of(m, m->me);
  return own && own->users && signed_by_key(other->master, own->user, own->users_key);
}
bool identity_verified(Machine *m, const Identity *i) {
  if (!i) return false;
  if (aza_same(i->user, m->me)) return i->own == OWN_VERIFIED;
  const Identity *own = identity_of(m, m->me);
  return own && own->own == OWN_VERIFIED && ours_signs(m, i);
}
static bool before_verified(Machine *m, const Identity *i) { return aza_same(i->user, m->me) ? i->own != OWN_NEW : i->was_verified; }
static bool cross_verified(Machine *m, const Device *d) { const Identity *i = identity_of(m, d->user); return identity_verified(m, i) && identity_signs(i, d); }
bool device_verified(Machine *m, const Device *d) { return d->trust == TRUST_VERIFIED || cross_verified(m, d); }

// ---- our own keys

static OnceKey once_new(uint64_t id) { OnceKey k = {.id = id}; pair_curve(&k.pair); return k; }

static void keys_enough(Machine *m) {
  OwnKeys *k = &m->own;
  for (size_t i = 0; i < k->once.count; i++) if (!k->once.items[i].published) return;  // those go first
  if (k->uploaded >= MOST_ONCE) return;
  for (uint64_t n = MOST_ONCE - k->uploaded; n; n--) {
    if (k->once.count >= 100 * MOST_ONCE) memmove(k->once.items, k->once.items + 1, --k->once.count * sizeof *k->once.items);
    AZA_PUSH(&k->once, once_new(k->next_once++));
  }
  m->dirty.own = true;
}
static void fallback_fresh(Machine *m) {
  OwnKeys *k = &m->own;
  uint64_t now = (uint64_t)aza_now_ms();
  if (k->fallbacks && !k->fallback[0].published) return;
  if (k->fallback_made && now >= k->fallback_made && now - k->fallback_made <= (uint64_t)WEEK * 1000) return;
  k->fallback[1] = k->fallback[0], k->fallback[0] = once_new(k->next_fallback++), k->fallbacks = k->fallbacks ? 2 : 1, k->fallback_made = now;
  m->dirty.own = true;
}

static const AzaJson *own_device_json(Machine *m, AzaArena *arena, bool identity_too) {
  const AzaJson *v = json_new(arena, json_of(arena, "{\"algorithms\":[%s,%s],\"device_id\":%s,\"keys\":{%s:%s,%s:%s},\"user_id\":%s}", S(OLM), S(MEGOLM), m->device, CAT(arena, S("curve25519:"), m->device), key64(arena, m->own.curve.public),
                                             ed_id(arena, m->device), key64(arena, m->own.ed.public), m->me));
  v = sign_with(arena, v, m->me, ed_id(arena, m->device), m->own.ed.secret, false);
  const Private *p = &m->private;
  if (identity_too && p->has[0] && p->has[1] && p->has[2]) v = sign_with(arena, v, m->me, ed_id(arena, key64(arena, p->pair[1].public)), p->pair[1].secret, false);
  return v;
}

static AzaStr once_json(Machine *m, AzaArena *arena, const OnceKey *const *keys, size_t count, bool fallback) {
  AzaBuf b = {0};
  AzaJsonOut o = {.buf = &b};
  aza_json_open(&o);
  for (size_t i = 0; i < count; i++) {
    uint8_t id[8];
    aza_put_be64(id, keys[i]->id);
    const AzaJson *v = json_new(arena, json_of(arena, fallback ? "{\"fallback\":true,\"key\":%s}" : "{\"key\":%s}", key64(arena, keys[i]->pair.public)));
    aza_json_key_str(&o, CAT(arena, S("signed_curve25519:"), base64_of(arena, id, 8))), aza_json_put(&o, sign_with(arena, v, m->me, ed_id(arena, m->device), m->own.ed.secret, false));
  }
  aza_json_close(&o);
  return built(arena, &b);
}

static bool upload_body(Machine *m, AzaArena *arena, AzaStr *out) {
  AZA_LIST(const OnceKey *) fresh = {0};
  for (size_t i = 0; i < m->own.once.count; i++) if (!m->own.once.items[i].published) AZA_PUSH(&fresh, &m->own.once.items[i]);
  bool fallback = m->own.fallbacks && !m->own.fallback[0].published, any = fresh.count || fallback || !m->own.shared;
  if (any) {
    AzaBuf b = {0};
    AzaJsonOut o = {.buf = &b};
    aza_json_open(&o);
    if (!m->own.shared) aza_json_key(&o, "device_keys"), aza_json_put_sorted(&o, own_device_json(m, arena, true));
    aza_json_key(&o, "fallback_keys"), aza_json_put_raw(&o, once_json(m, arena, (const OnceKey *const[]){&m->own.fallback[0]}, fallback, true));
    aza_json_key(&o, "one_time_keys"), aza_json_put_raw(&o, once_json(m, arena, fresh.items, fresh.count, false)), aza_json_close(&o);
    *out = built(arena, &b);
  }
  free(fresh.items);
  return any;
}
void machine_upload_again(Machine *m) { m->own.shared = false, m->dirty.own = true; }

// ---- sessions with devices

static void session_free(Session2 *s) { free((char *)s->id.at), aza_wipe(s, sizeof *s), free(s); }
static Sessions *sessions_of(Machine *m, const uint8_t peer[static 32]) {
  AzaStr key = aza_bytes(peer, 32);
  Sessions *all = map_get(&m->peers, key);
  if (all) return all;
  map_put(&m->peers, key, all = AZA_NEW(Sessions));
  store_sessions(m, key, all);
  return all;
}
static Session2 *newest_session(Machine *m, const uint8_t peer[static 32]) {
  Sessions *all = sessions_of(m, peer);
  Session2 *best = NULL;
  for (size_t i = 0; i < all->count; i++) if (!best || all->items[i]->used >= best->used) best = all->items[i];
  return best;
}
static void session_changed(Machine *m, Session2 *s) { map_put(&m->dirty.sessions, s->id, s); }
static Session2 *session_new2(Machine *m, const uint8_t peer[static 32], const Olm *s) {
  AzaArena arena = {0};
  Session2 *n = AZA_NEW(Session2);
  n->s = *s, n->id = kept(olm_id(&arena, s->identity, s->base, s->one_time)), memcpy(n->peer, peer, 32), n->created = n->used = seconds();
  AZA_PUSH(sessions_of(m, peer), n);
  session_changed(m, n);
  aza_arena_free(&arena);
  return n;
}

// For one device; none: there's no session with it.
static AzaStr seal_for(Machine *m, AzaArena *arena, const Device *d, AzaStr type, AzaStr content) {
  Session2 *s = d->has_curve && d->has_ed ? newest_session(m, d->curve) : NULL;
  if (!s) return AZA_NONE;
  AzaStr plain = json_of(arena, "{\"content\":%r,\"keys\":{\"ed25519\":%s},\"recipient\":%s,\"recipient_keys\":{\"ed25519\":%s},\"sender\":%s,\"sender_device_keys\":%r,\"type\":%s}", content, key64(arena, m->own.ed.public), d->user, key64(arena, d->ed), m->me,
                         json_text(arena, own_device_json(m, arena, true)), type);
  AzaBuf sealed = {0};
  bool first;
  if (!olm_seal(&s->s, plain, &sealed, &first)) { aza_free(&sealed); return AZA_NONE; }
  s->used = seconds(), session_changed(m, s);
  AzaStr out = json_of(arena, "{\"algorithm\":\"" OLM "\",\"ciphertext\":{%s:{\"body\":%s,\"type\":%d}},\"org.matrix.msgid\":%s,\"sender_key\":%s}", key64(arena, d->curve), base64_of(arena, sealed.at, sealed.length), (int64_t)!first, new_id(arena), key64(arena, m->own.curve.public));
  aza_free(&sealed);
  return out;
}

void machine_post(Machine *m, AzaStr type, AzaStr room, AzaStr body, AzaStr id) {
  AzaArena arena = {0};
  AZA_PUSH(&m->posts, ((Post){room.at ? OUT_ROOM : OUT_TO_DEVICE, kept(id.at ? id : new_id(&arena)), kept(type), kept(room), kept(body)}));
  aza_arena_free(&arena);
}
void machine_post_out(Machine *m, const Out *o) { AZA_PUSH(&m->posts, ((Post){o->kind, kept(o->id), AZA_NONE, AZA_NONE, kept(o->body)})); }
static void post_sealed(Machine *m, AzaArena *arena, const Device *d, AzaStr sealed) { machine_post(m, S("m.room.encrypted"), AZA_NONE, json_of(arena, "{\"messages\":{%s:{%s:%r}}}", d->user, d->id, sealed), AZA_NONE); }

// ---- a chat's keys

static void group_free(void *of) {
  Group *g = of;
  free((char *)g->room.at), free((char *)g->id.at), free((char *)g->user.at), free((char *)g->device.at);
  aza_wipe(g, sizeof *g), free(g);
}
static Group *group_of(Machine *m, AzaStr room, AzaStr id) {
  AzaArena arena = {0};
  AzaStr key = two(&arena, room, id);
  Group *g = map_get(&m->groups, key);
  if (!g && (g = store_group(m, room, id))) map_put(&m->groups, key, g);
  aza_arena_free(&arena);
  return g;
}
static void group_changed(Machine *m, const Group *g) {
  AzaArena arena = {0};
  map_put(&m->dirty.groups, two(&arena, g->room, g->id), NULL);
  aza_arena_free(&arena);
}
static void group_put(Machine *m, Group *g) {  // taken over, in place of what was there
  AzaArena arena = {0};
  AzaStr key = two(&arena, g->room, g->id);
  Group *was = map_get(&m->groups, key);
  map_put(&m->groups, key, g);
  if (was && was != g) group_free(was);
  group_changed(m, g);
  aza_arena_free(&arena);
}

static void from_set(Group *g, From from, AzaStr user, AzaStr device) {
  free((char *)g->user.at), free((char *)g->device.at);
  g->from = from, g->not_theirs = false, g->user = kept(user), g->device = kept(device);
}

// What a device says of a key it made. False: the key names another device's keys, and isn't to be believed at all.
static bool from_device(Machine *m, Group *g, const Device *d) {
  bool sure = !g->imported && g->has_claimed && d->has_curve && d->has_ed;
  if (!g->imported && g->has_claimed && ((d->has_curve && !same32(d->curve, g->sender)) || (d->has_ed && !same32(d->ed, g->claimed)))) return false;
  if (!sure) { from_set(g, FROM_UNKNOWN, AZA_NONE, AZA_NONE), g->not_theirs = true; return true; }
  const Identity *i = identity_of(m, d->user);
  From from = !identity_signs(i, d) ? FROM_DEVICE : cross_verified(m, d) ? FROM_VERIFIED : before_verified(m, i) ? FROM_VIOLATED : FROM_UNVERIFIED;
  from_set(g, from, d->user, d->id);
  return true;
}
static bool from_anyone(Machine *m, Group *g, AzaStr user) {
  const Device *d = device_by_key(m, user, g->sender);
  if (d) return from_device(m, g, d);
  from_set(g, FROM_UNKNOWN, AZA_NONE, AZA_NONE);
  return true;
}

// Of a key we have and one that came: the best of both. True: something changed.
static bool group_merge(Machine *m, Group *came) {  // taken over
  Group *old = group_of(m, came->room, came->id);
  if (!old) { group_put(m, came); return true; }
  GroupOrder order = group_compare(&came->in, &old->in);
  int trust = (int)came->from - (int)old->from;
  if (order == GROUP_APART || (order == GROUP_SAME && trust <= 0) || (order == GROUP_WORSE && trust <= 0)) { group_free(came); return false; }
  if (order == GROUP_BETTER && trust < 0) {
    old->in = came->in, old->backed = false;
    group_changed(m, old), group_free(came);
    return true;
  }
  if (order == GROUP_WORSE) came->in = old->in;
  group_put(m, came);
  return true;
}

static void outbound_free(void *of) {
  Outbound *r = of;
  for (size_t i = 0; i < r->sharing.count; i++) {
    Sharing *s = r->sharing.items[i];
    free((char *)s->id.at), free((char *)s->type.at), free((char *)s->messages.at), map_free(&s->to, free), free(s);
  }
  free(r->sharing.items), map_free(&r->shares, free), free((char *)r->room.at), free((char *)r->id.at), free((char *)r->visibility.at);
  aza_wipe(r, sizeof *r), free(r);
}
static Outbound *outbound_of(Machine *m, AzaStr room) {
  Outbound *r = map_get(&m->rooms, room);
  if (!r && (r = store_room(m, room))) map_put(&m->rooms, room, r);
  return r;
}
static void outbound_changed(Machine *m, Outbound *r, bool shares) { r->shares_changed |= shares, map_put(&m->dirty.rooms, r->room, NULL); }

static Outbound *outbound_new(Machine *m, AzaStr room, const Rules2 *rules) {
  AzaArena arena = {0};
  Outbound *r = AZA_NEW(Outbound), *was = map_get(&m->rooms, room);
  group_new(&r->out);
  r->room = kept(room), r->id = kept(key64(&arena, r->out.signer.public)), r->made = seconds(), r->period_ms = rules->period_ms, r->period = rules->period, r->visibility = kept(rules->visibility);
  r->shared_history = text_is(rules->visibility, "shared") || text_is(rules->visibility, "world_readable");
  map_put(&m->rooms, room, r), outbound_changed(m, r, true);
  if (was) outbound_free(was);
  // Ours to read, too.
  uint8_t key[GROUP_KEY];
  group_key(&r->out, key);
  Group *g = AZA_NEW(Group);
  group_in(&g->in, aza_bytes(key, sizeof key));
  g->room = kept(room), g->id = kept(r->id), memcpy(g->sender, m->own.curve.public, 32), memcpy(g->claimed, m->own.ed.public, 32), g->has_claimed = true, g->shared_history = r->shared_history;
  Device *own = device_of(m, m->me, m->device);
  if (own) from_device(m, g, own);
  group_put(m, g);
  aza_wipe(key, sizeof key), aza_arena_free(&arena);
  return r;
}
static bool outbound_expired(const Outbound *r) {
  uint64_t now = seconds(), most = r->period < 1 ? 1 : r->period > 10000 ? 10000 : r->period, lasts = r->period_ms / 1000 > HOUR ? r->period_ms / 1000 : HOUR;
  return r->count >= most || now < r->made || now - r->made >= lasts;
}

// ---- messages to this device

static bool from_mine_verified(Machine *m, AzaStr sender, const uint8_t peer[static 32]) {
  const Device *d = aza_same(sender, m->me) ? device_by_key(m, sender, peer) : NULL;
  return d && device_verified(m, d);
}

static void took_key(News *news, AzaArena *arena, const Group *g) { AZA_PUSH(&news->rooms, aza_put_str(arena, g->room)); AZA_PUSH(&news->sessions, aza_put_str(arena, g->id)); }

static void hear_room_key(Machine *m, AzaArena *arena, const AzaJson *event, const uint8_t peer[static 32], News *news) {
  const AzaJson *c = aza_json_get(event, "content"), *theirs = aza_json_get(event, "sender_device_keys");
  if (!theirs) theirs = aza_json_get(event, "org.matrix.msc4147.device_keys");
  AzaStr room = str_at(c, "room_id"), sender = str_at(event, "sender");
  AzaBuf key = {0};
  Group *g = AZA_NEW(Group);
  bool good = text_is(str_at(c, "algorithm"), MEGOLM) && room.at && base64_read(&key, text_or(str_at(c, "session_key"), S(""))) && key.length == GROUP_KEY && group_in(&g->in, aza_all(&key));
  if (good) {
    memcpy(g->sender, peer, 32), g->has_claimed = base64_exactly(str_at(aza_json_get(event, "keys"), "ed25519"), g->claimed, 32);
    static const char *const history[] = {"shared_history", "m.shared_history", "org.matrix.msc3061.shared_history"};
    for (int i = 0; i < 3; i++) g->shared_history |= aza_json_true(aza_json_get(c, history[i]));
    g->room = kept(room), g->id = kept(key64(arena, g->in.signer));
    Device *d = theirs ? device_read(sender, text_or(str_at(theirs, "device_id"), S("")), theirs) : NULL;
    good = theirs ? d && device_signed(d) && from_device(m, g, d) : from_anyone(m, g, sender);
    device_free(d);
  }
  if (!good) group_free(g);
  else {
    AzaStr id = aza_put_str(arena, g->id);
    if (group_merge(m, g)) took_key(news, arena, group_of(m, room, id));
  }
  if (key.at) aza_wipe(key.at, key.length);
  aza_free(&key);
}

// What was sealed for us, checked: who sent it, and that it was meant for us. NULL: it isn't to be believed.
static const AzaJson *opened_event(Machine *m, AzaArena *arena, AzaStr plain, AzaStr sender, const uint8_t peer[static 32]) {
  const AzaJson *v = json_new(arena, plain), *theirs = aza_json_get(v, "sender_device_keys");
  uint8_t claimed[32], meant[32];
  if (!theirs) theirs = aza_json_get(v, "org.matrix.msc4147.device_keys");
  if (!aza_json_is(v, AZA_OBJECT) || !str_at(v, "type").at || !text_same(str_at(v, "recipient"), m->me) || !text_same(str_at(v, "sender"), sender) || !aza_json_get(v, "content")) return NULL;
  if (!base64_exactly(str_at(aza_json_get(v, "recipient_keys"), "ed25519"), meant, 32) || !same32(meant, m->own.ed.public) || !base64_exactly(str_at(aza_json_get(v, "keys"), "ed25519"), claimed, 32)) return NULL;
  if (aza_json_is(theirs, AZA_OBJECT)) {
    Device *d = device_read(sender, text_or(str_at(theirs, "device_id"), S("")), theirs);
    bool good = d && device_signed(d) && same32(d->ed, claimed) && d->has_curve && same32(d->curve, peer) && !d->dehydrated;
    device_free(d);
    if (!good) return NULL;
  }
  const Device *known = device_by_key(m, sender, peer);
  if (known && known->dehydrated) return NULL;
  if (text_is(str_at(v, "type"), "m.room_key")) return v;
  if (known) return known->has_ed && same32(known->ed, claimed) ? v : NULL;
  return aza_json_is(theirs, AZA_OBJECT) ? v : NULL;
}

static AzaStr message_hash(AzaArena *arena, const uint8_t peer[static 32], int type, AzaStr bytes) {
  uint8_t hash[32], kind = (uint8_t)type;
  aza_sha256_parts((AzaStr[]){aza_bytes(peer, 32), aza_bytes(&kind, 1), bytes}, 3, hash);
  return aza_put_str(arena, aza_bytes(hash, 32));
}

// Nothing here can read what they send: they're given a new session, unless the last is newer than an hour.
static void unreadable(Machine *m, AzaArena *arena, AzaStr sender, const uint8_t peer[static 32]) {
  const Device *d = device_by_key(m, sender, peer);
  const Session2 *s = d ? newest_session(m, peer) : NULL;
  if (!s || (seconds() >= s->created && seconds() - s->created <= HOUR)) return;
  map_put(&m->claims, two(arena, sender, d->id), NULL), map_put(&m->wedged, two(arena, sender, d->id), NULL);
}

static const AzaJson *open_sealed(Machine *m, AzaArena *arena, AzaStr sender, const AzaJson *c, uint8_t peer[static 32]) {
  if (!text_is(str_at(c, "algorithm"), OLM) || !base64_exactly(str_at(c, "sender_key"), peer, 32)) return NULL;
  const AzaJson *mine = NULL, *all = aza_json_get(c, "ciphertext");
  AzaStr us = key64(arena, m->own.curve.public);
  if (aza_json_is(all, AZA_OBJECT)) AZA_EACH(one, all) if (aza_same(one->key, us)) mine = one;
  int64_t type = aza_json_int(aza_json_get(mine, "type"), -1);
  AzaBuf bytes = {0}, plain = {0};
  if (!mine || type < 0 || type > 1 || !base64_read(&bytes, text_or(str_at(mine, "body"), S("")))) return NULL;
  bool good = false, reads = true;
  Sessions *known = sessions_of(m, peer);
  Session2 *with = NULL;
  if (type == 1) {
    OlmMessage one;
    reads = olm_read(aza_all(&bytes), &one);
    for (size_t i = 0; reads && i < known->count && !good; i++) if ((good = olm_open(&known->items[i]->s, &one, &plain))) with = known->items[i];
  } else {
    OlmPreKey first;
    reads = olm_read_pre_key(aza_all(&bytes), &first);
    AzaStr id = reads ? olm_id(arena, first.identity, first.base, first.one_time) : AZA_NONE;
    for (size_t i = 0; reads && i < known->count && !with; i++) if (aza_same(known->items[i]->id, id)) with = known->items[i], good = olm_open(&with->s, &first.message, &plain);
    if (reads && !with && same32(first.identity, peer)) {
      OwnKeys *k = &m->own;
      const Pair *once = NULL;
      size_t which = SIZE_MAX;
      for (size_t i = 0; i < k->once.count && !once; i++) if (same32(k->once.items[i].pair.public, first.one_time)) once = &k->once.items[i].pair, which = i;
      for (int i = 0; i < k->fallbacks && !once; i++) if (same32(k->fallback[i].pair.public, first.one_time)) once = &k->fallback[i].pair;
      Olm s;
      if (once && (good = olm_accept(&s, &k->curve, once, &first, &plain))) {
        with = session_new2(m, peer, &s);
        if (which != SIZE_MAX) aza_wipe(&k->once.items[which], sizeof *k->once.items), memmove(k->once.items + which, k->once.items + which + 1, (--k->once.count - which) * sizeof *k->once.items), m->dirty.own = true;
        // What was shared with it over an older session may never have been read.
        Device *d = device_by_key(m, sender, peer);
        if (d) d->wedging++, device_changed(m, d);
      }
      aza_wipe(&s, sizeof s);
    }
  }
  const AzaJson *v = NULL;
  AzaStr hash = message_hash(arena, peer, (int)type, aza_all(&bytes));
  if (good) {
    with->used = seconds(), session_changed(m, with), map_put(&m->dirty.seen, hash, NULL);
    AzaStr text = aza_put_str(arena, aza_all(&plain));
    v = opened_event(m, arena, text, sender, peer);
  } else if (reads && !store_seen(m, hash)) unreadable(m, arena, sender, peer);
  if (plain.at) aza_wipe(plain.at, plain.length);
  aza_free(&bytes), aza_free(&plain);
  return v;
}

static void secret_asked(Machine *m, AzaStr sender, const AzaJson *c) {
  AzaArena arena = {0};
  AzaStr device = str_at(c, "requesting_device_id"), id = str_at(c, "request_id"), action = str_at(c, "action"), name = str_at(c, "name");
  if (device.at && id.at && aza_same(sender, m->me) && !aza_same(device, m->device)) {
    AzaStr key = CAT(&arena, sender, S("|"), device, S("|"), id);
    if (text_is(action, "request") && name.at) free(map_get(&m->asked_us, key)), map_put(&m->asked_us, key, aza_text(name));
    else free(map_take(&m->asked_us, key));
  }
  aza_arena_free(&arena);
}

static const char *const SECRETS[] = {"m.cross_signing.master", "m.cross_signing.self_signing", "m.cross_signing.user_signing", "m.megolm_backup.v1"};

// Told to a device of ours that we trust, and nobody else.
static void answer_secrets(Machine *m, AzaArena *arena) {
  Texts done = {0};
  MAP_EACH(k, &m->asked_us) {
    AzaStr rest = k->key, user = aza_split(&rest, S("|")), id = aza_split(&rest, S("|"));
    const Device *d = device_of(m, user, id);
    AzaStr secret = AZA_NONE;
    for (int i = 0; i < 3; i++) if (!strcmp(k->value, SECRETS[i]) && m->private.has[i]) secret = base64_of(arena, m->private.pair[i].secret, 32);
    if (!strcmp(k->value, SECRETS[3]) && m->backup.has) secret = base64_of(arena, m->backup.key, 32);
    if (!d) {  // it's new: we look at our devices again, and it'll ask again
      Tracked *t = map_get(&m->tracked, m->me);
      if (t) t->dirty = true, t->at = ++m->looks, map_put(&m->dirty.tracked, m->me, NULL);
    } else if (secret.at && device_verified(m, d)) {
      AzaStr sealed = seal_for(m, arena, d, S("m.secret.send"), json_of(arena, "{\"request_id\":%s,\"secret\":%s}", rest, secret));
      if (!sealed.at) { map_put(&m->claims, two(arena, user, id), NULL); continue; }
      post_sealed(m, arena, d, sealed);
    }
    AZA_PUSH(&done, k->key);
  }
  for (size_t i = 0; i < done.count; i++) { AzaStr key = aza_put_str(arena, done.items[i]); free(map_take(&m->asked_us, key)); }
  free(done.items);
}

static void ask_devices(Machine *m, AzaArena *arena, AzaStr id, AzaStr name) {
  AzaStr content = name.at ? json_of(arena, "{\"action\":\"request\",\"name\":%s,\"request_id\":%s,\"requesting_device_id\":%s}", name, id, m->device)
                           : json_of(arena, "{\"action\":\"request_cancellation\",\"request_id\":%s,\"requesting_device_id\":%s}", id, m->device);
  machine_post(m, S("m.secret.request"), AZA_NONE, json_of(arena, "{\"messages\":{%s:{\"*\":%r}}}", m->me, content), name.at ? id : AZA_NONE);
}
void machine_want_secrets(Machine *m) {
  AzaArena arena = {0};
  for (int i = 0; i < 4; i++) {
    if (i < 3 ? m->private.has[i] : m->backup.has) continue;
    bool there = false;
    for (size_t k = 0; k < m->wanted.count && !there; k++) there = text_is(m->wanted.items[k].name, SECRETS[i]);
    if (there) continue;
    AzaStr id = new_id(&arena);
    AZA_PUSH(&m->wanted, ((Wanted){kept(id), kept(aza_str(SECRETS[i])), false}));
    m->dirty.wanted = true;
    ask_devices(m, &arena, id, aza_str(SECRETS[i]));
  }
  aza_arena_free(&arena);
}
void machine_told_secret(Machine *m, AzaStr name, AzaStr secret) {
  if (text_is(name, SECRETS[3])) { free((char *)m->backup.told.at), m->backup.told = kept(secret), m->dirty.backup = true; return; }
  for (int i = 0; i < 3; i++) if (text_is(name, SECRETS[i])) {
    uint8_t seed[32];
    const uint8_t *seeds[3] = {0};
    seeds[i] = seed;
    Problem p = {0};
    if (base64_exactly(secret, seed, 32) && !machine_take_identity(m, seeds, &p)) aza_log("a secret from another device isn't ours: %s", p.message);
    problem_free(&p), aza_wipe(seed, 32);
  }
}

static void hear_sealed(Machine *m, AzaArena *arena, AzaStr sender, const AzaJson *event, const uint8_t peer[static 32], News *news) {
  const AzaJson *c = aza_json_get(event, "content");
  AzaStr type = str_at(event, "type");
  if (text_is(type, "m.room_key")) hear_room_key(m, arena, event, peer, news);
  else if (text_is(type, "m.secret.send")) {
    for (size_t i = 0; i < m->wanted.count; i++) {
      Wanted *w = &m->wanted.items[i];
      if (!text_same(w->id, str_at(c, "request_id")) || !str_at(c, "secret").at || !from_mine_verified(m, sender, peer)) continue;
      machine_told_secret(m, w->name, str_at(c, "secret"));
      ask_devices(m, arena, w->id, AZA_NONE);  // the others needn't answer any more
      free((char *)w->id.at), free((char *)w->name.at), *w = m->wanted.items[--m->wanted.count], m->dirty.wanted = news->changed = true;
      break;
    }
  } else if (text_is(type, "m.secret.push") && str_at(c, "secret").at && from_mine_verified(m, sender, peer)) machine_told_secret(m, str_at(c, "name"), str_at(c, "secret")), news->changed = true;
  else if (aza_starts(type, S("m.key.verification."))) flows_hear(m, type, sender, c);
  else if (text_is(type, "m.secret.request")) secret_asked(m, sender, c);
}

static void user_dirty(Machine *m, AzaStr user, bool add) {
  Tracked *t = map_get(&m->tracked, user);
  if (!t && !add) return;
  if (!t) map_put(&m->tracked, user, t = AZA_NEW(Tracked));
  t->dirty = true, t->at = ++m->looks, map_put(&m->dirty.tracked, user, NULL);
}
void machine_track(Machine *m, const Texts *users) { for (size_t i = 0; i < users->count; i++) if (!map_has(&m->tracked, users->items[i])) user_dirty(m, users->items[i], true); }

void news_free(News *n) { free(n->rooms.items), free(n->sessions.items), free(n->heard.items), *n = (News){0}; }

void machine_receive(Machine *m, AzaArena *arena, const Came *came, News *news) {
  uint64_t count;
  if (json_uint(aza_json_get(came->counts, "signed_curve25519"), &count)) {
    if (m->own.uploaded != count) m->own.uploaded = count, m->dirty.own = true;
    keys_enough(m);
  }
  if (aza_json_is(came->fallback, AZA_LISTED) || m->own.fallback_made) fallback_fresh(m);
  flows_tidy(m);
  if (aza_json_is(came->changed, AZA_LISTED)) AZA_EACH(u, came->changed) if (aza_json_str(u).at) user_dirty(m, u->text, false);
  if (aza_json_is(came->to_device, AZA_LISTED)) AZA_EACH(one, came->to_device) {
    AzaStr type = str_at(one, "type"), sender = str_at(one, "sender");
    const AzaJson *c = aza_json_get(one, "content");
    if (!type.at || !sender.at || !aza_json_is(c, AZA_OBJECT)) continue;
    if (text_is(type, "m.room.encrypted")) {
      uint8_t peer[32];
      const AzaJson *v = open_sealed(m, arena, sender, c, peer);
      if (!v) continue;
      hear_sealed(m, arena, sender, v, peer, news);
      AZA_PUSH(&news->heard, ((Heard){json_text(arena, v), true}));
      continue;
    }
    if (text_is(type, "m.secret.request")) secret_asked(m, sender, c);
    else if (text_is(type, "m.room_key.withheld")) {
      AzaStr room = str_at(c, "room_id"), id = str_at(c, "session_id"), code = str_at(c, "code");
      if (text_is(str_at(c, "algorithm"), MEGOLM) && room.at && id.at && code.at && !text_is(code, "m.no_olm")) {
        AzaStr key = two(arena, room, id);
        free(map_get(&m->dirty.withheld, key)), map_put(&m->dirty.withheld, key, aza_text(code));
      }
    } else if (aza_starts(type, S("m.key.verification."))) flows_hear(m, type, sender, c);
    AZA_PUSH(&news->heard, ((Heard){json_text(arena, one), false}));
  }
  answer_secrets(m, arena);
  machine_save(m);
}

// ---- what it wants asked

static AzaStr query_body(AzaArena *arena, const Texts *users) {
  AzaBuf b = {0};
  AzaJsonOut o = {.buf = &b};
  aza_json_open(&o), aza_json_key(&o, "device_keys"), aza_json_open(&o);
  for (size_t i = 0; i < users->count; i++) aza_json_key_str(&o, users->items[i]), aza_json_open_list(&o), aza_json_close_list(&o);
  aza_json_close(&o), aza_json_close(&o);
  return built(arena, &b);
}
static Out query(AzaArena *arena, const Texts *users) { return (Out){OUT_QUERY, "POST", new_id(arena), S("/_matrix/client/v3/keys/query"), query_body(arena, users)}; }
bool machine_query(Machine *m, AzaArena *arena, const Texts *users, Out *out) { (void)m; return users->count && (*out = query(arena, users), true); }

static AzaStr post_path(AzaArena *arena, const Post *p) {
  if (p->kind == OUT_SIGNATURES) return S("/_matrix/client/v3/keys/signatures/upload");
  AzaBuf b = {0};
  if (p->room.at) aza_add_text(&b, "/_matrix/client/v3/rooms/"), aza_add_url(&b, p->room), aza_add_text(&b, "/send/");
  else aza_add_text(&b, "/_matrix/client/v3/sendToDevice/");
  aza_add_url(&b, p->type), aza_add_byte(&b, '/'), aza_add_url(&b, p->id);
  return built(arena, &b);
}

static bool claim_of(Machine *m, AzaArena *arena, Map *who, Out *out) {  // "user|device"
  if (!who->count) return false;
  AzaBuf b = {0};
  AzaJsonOut o = {.buf = &b};
  Map users = {0};
  MAP_EACH(k, who) { AzaStr rest = k->key; map_put(&users, aza_split(&rest, S("|")), NULL); }
  aza_json_open(&o), aza_json_key(&o, "one_time_keys"), aza_json_open(&o);
  MAP_EACH(u, &users) {
    aza_json_key_str(&o, u->key), aza_json_open(&o);
    MAP_EACH(k, who) { AzaStr id = k->key, user = aza_split(&id, S("|")); if (aza_same(user, u->key)) aza_json_key_str(&o, id), aza_json_put_text(&o, "signed_curve25519"); }
    aza_json_close(&o);
  }
  aza_json_close(&o), aza_json_key(&o, "timeout"), aza_json_put_int(&o, 10000), aza_json_close(&o);
  *out = (Out){OUT_CLAIM, "POST", new_id(arena), S("/_matrix/client/v3/keys/claim"), built(arena, &b)};
  map_free(&m->asked_claim, NULL);
  MAP_EACH(k, who) map_put(&m->asked_claim, k->key, NULL);
  map_free(&users, NULL);
  return true;
}

void machine_outgoing(Machine *m, AzaArena *arena, Outs *out) {
  if (!m->ours) return;
  AzaStr body;
  if (upload_body(m, arena, &body)) AZA_PUSH(out, ((Out){OUT_UPLOAD, "POST", new_id(arena), S("/_matrix/client/v3/keys/upload"), body}));
  if (!map_has(&m->tracked, m->me)) user_dirty(m, m->me, true);
  Texts users = {0};
  m->query_count = 0;
  uint64_t looks = m->looks;
  for (MapEntry *k = m->tracked.entries, *end = k + m->tracked.used; k <= end && m->query_count < 8; k++) {
    if (k < end && k->key.at && ((Tracked *)k->value)->dirty && !failing(m, server_of(k->key))) AZA_PUSH(&users, k->key);
    if (!users.count || (users.count < QUERY_AT_ONCE && k < end)) continue;
    Out q = query(arena, &users);
    free((char *)m->queries[m->query_count].id.at);
    m->queries[m->query_count].id = kept(q.id), m->queries[m->query_count++].looks = looks;
    AZA_PUSH(out, q);
    users.count = 0;
  }
  free(users.items);
  for (size_t i = 0; i < m->posts.count; i++) {
    const Post *p = &m->posts.items[i];
    AZA_PUSH(out, ((Out){p->kind, p->kind == OUT_SIGNATURES ? "POST" : "PUT", aza_put_str(arena, p->id), post_path(arena, p), aza_put_str(arena, p->body)}));
  }
  for (size_t i = 0; i < m->wanted.count; i++) if (!m->wanted.items[i].sent) {  // from before the app closed
    bool there = false;
    for (size_t k = 0; k < m->posts.count && !there; k++) there = aza_same(m->posts.items[k].id, m->wanted.items[i].id);
    if (!there) ask_devices(m, arena, m->wanted.items[i].id, m->wanted.items[i].name);
  }
  Out claim;
  if (claim_of(m, arena, &m->claims, &claim)) AZA_PUSH(out, claim);
  machine_save(m);
}

// ---- the answers

static void took_devices(Machine *m, AzaStr user, const AzaJson *devices, Map *changed) {
  Person *p = person_of(m, user);
  AZA_EACH(one, devices) {
    Device *d = device_read(user, one->key, one), *old = map_get(&p->devices, one->key);
    bool good = d && device_signed(d);
    if (good && old) good = old->has_ed && same32(old->ed, d->ed);  // a device's name is its keys': with others it's somebody else
    if (good && device_own(m, d)) good = d->has_curve && same32(d->ed, m->own.ed.public) && same32(d->curve, m->own.curve.public);
    if (good && old && aza_json_same(old->keys, d->keys)) good = false;
    if (!good) { device_free(d); continue; }
    if (old) d->trust = old->trust, d->told_none = old->told_none, d->wedging = old->wedging;
    else if (device_own(m, d)) d->trust = TRUST_VERIFIED;
    map_put(&p->devices, d->id, d), device_changed(m, d);
    device_free(old);
    if (d->has_curve) map_put(changed, aza_bytes(d->curve, 32), d);
  }
  Texts gone = {0};
  MAP_EACH(k, &p->devices) {
    bool there = false;
    AZA_EACH(one, devices) there |= aza_same(one->key, k->key);
    if (!there && !device_own(m, k->value)) AZA_PUSH(&gone, k->key);
  }
  for (size_t i = 0; i < gone.count; i++) {
    Device *d = map_get(&p->devices, gone.items[i]);
    device_changed(m, d), map_take(&p->devices, d->id), device_free(d);
  }
  free(gone.items);
}

static bool identity_same(const Identity *a, const Identity *b) { return aza_json_same(a->master, b->master) && aza_json_same(a->self, b->self) && (!a->users == !b->users) && (!a->users || aza_json_same(a->users, b->users)); }

static void took_identity(Machine *m, AzaStr user, const AzaJson *master, const AzaJson *self, const AzaJson *users, bool own_was_verified) {
  bool ours = aza_same(user, m->me);
  if (!self || (ours && !users)) return;
  Person *p = person_of(m, user);
  Identity *now = identity_read(user, master, self, ours ? users : NULL), *old = p->identity;
  if (!now) return;
  if (ours) {
    now->own = old ? old->own : OWN_NEW;
    if (old && !aza_json_same(old->master, now->master) && old->own == OWN_VERIFIED) now->own = OWN_VIOLATED;
    // Secrets of an identity that was replaced are nothing any more.
    const uint8_t *public[] = {now->master_key, now->self_key, now->users_key};
    bool cleared = false;
    for (int i = 0; i < 3; i++) if (m->private.has[i] && !same32(m->private.pair[i].public, public[i])) m->private.has[i] = false, aza_wipe(&m->private.pair[i], sizeof(Pair)), cleared = m->dirty.private = true;
    if (!cleared && m->private.has[0]) now->own = OWN_VERIFIED;
  } else {
    if (old) memcpy(now->pinned, old->pinned, 32), now->was_verified = old->was_verified;
    if (own_was_verified && ours_signs(m, now)) now->was_verified = true;
  }
  if (!old || !identity_same(old, now) || old->own != now->own || old->was_verified != now->was_verified) identity_changed(m, now);
  p->identity = now;
  identity_free(old);
}

static const AzaJson *of_user(const AzaJson *all, AzaStr user) {
  if (aza_json_is(all, AZA_OBJECT)) AZA_EACH(one, all) if (aza_same(one->key, user)) return one;
  return NULL;
}

static void answer_query(Machine *m, AzaStr id, const AzaJson *v) {
  const AzaJson *devices = aza_json_get(v, "device_keys"), *masters = aza_json_get(v, "master_keys"), *selfs = aza_json_get(v, "self_signing_keys"), *users = aza_json_get(v, "user_signing_keys"), *failures = aza_json_get(v, "failures");
  if (aza_json_is(failures, AZA_OBJECT)) AZA_EACH(f, failures) if (!aza_same(f->key, server_of(m->me))) failed(m, f->key);
  Map changed = {0};
  if (aza_json_is(devices, AZA_OBJECT)) AZA_EACH(u, devices) if (aza_json_is(u, AZA_OBJECT)) recovered(m, server_of(u->key)), took_devices(m, u->key, u, &changed);
  const Identity *own = identity_of(m, m->me);
  bool own_was_verified = own && own->own == OWN_VERIFIED;
  if (aza_json_is(masters, AZA_OBJECT)) AZA_EACH(u, masters) took_identity(m, u->key, u, of_user(selfs, u->key), of_user(users, u->key), own_was_verified);
  // Keys that came before their device was known are known to be its now.
  MAP_EACH(k, &changed) {
    const Device *d = k->value;
    size_t count;
    Group **all = store_groups(m, d->curve, 0, &count);
    for (size_t i = 0; i < count; i++) {
      AzaArena arena = {0};
      Group *g = map_get(&m->groups, two(&arena, all[i]->room, all[i]->id));
      if (g) group_free(all[i]);
      else map_put(&m->groups, two(&arena, all[i]->room, all[i]->id), g = all[i]);
      aza_arena_free(&arena);
      if (g->from > FROM_VIOLATED) continue;
      Group try = *g;
      try.user = kept(g->user), try.device = kept(g->device);
      bool good = from_device(m, &try, d);
      if (good && try.from > g->from) from_set(g, try.from, d->user, d->id), group_changed(m, g);
      free((char *)try.user.at), free((char *)try.device.at);
    }
    free(all);
  }
  map_free(&changed, NULL);
  for (int i = 0; i < m->query_count; i++) if (aza_same(m->queries[i].id, id)) {
    if (aza_json_is(devices, AZA_OBJECT)) AZA_EACH(u, devices) {
      Tracked *t = map_get(&m->tracked, u->key);
      if (t && t->dirty && t->at <= m->queries[i].looks) t->dirty = false, map_put(&m->dirty.tracked, u->key, NULL);
    }
  }
}

static void answer_claim(Machine *m, AzaArena *arena, const AzaJson *v) {
  const AzaJson *all = aza_json_get(v, "one_time_keys"), *failures = aza_json_get(v, "failures");
  if (aza_json_is(failures, AZA_OBJECT)) AZA_EACH(f, failures) if (!aza_same(f->key, server_of(m->me))) failed(m, f->key);
  if (aza_json_is(all, AZA_OBJECT)) AZA_EACH(u, all) if (aza_json_is(u, AZA_OBJECT)) AZA_EACH(one, u) {
    AzaStr who = two(arena, u->key, one->key);
    map_take(&m->asked_claim, who);
    recovered(m, server_of(u->key));
    const Device *d = device_of(m, u->key, one->key);
    const AzaJson *key = aza_json_is(one, AZA_OBJECT) ? one->first : NULL;
    uint8_t once[32];
    Olm s;
    if (!d) continue;
    if (!key || !aza_starts(key->key, S("signed_curve25519:")) || !d->has_curve || !d->has_ed || !base64_exactly(str_at(key, "key"), once, 32) || !json_signed(key, u->key, ed_id(arena, one->key), d->ed) || !olm_begin(&s, &m->own.curve, d->curve, once)) {
      failed(m, who);
      continue;
    }
    session_new2(m, d->curve, &s);
    recovered(m, who), map_take(&m->claims, who);
    if (map_has(&m->wedged, who)) {  // so that they have the new one too
      map_take(&m->wedged, who);
      AzaStr sealed = seal_for(m, arena, d, S("m.dummy"), S("{}"));
      if (sealed.at) post_sealed(m, arena, d, sealed);
    }
  }
  // Whoever had none left, though their server answered.
  MAP_EACH(k, &m->asked_claim) {
    AzaStr rest = k->key, user = aza_split(&rest, S("|"));
    if (!failing(m, server_of(user))) failed(m, k->key);
    map_take(&m->claims, k->key);
  }
  map_free(&m->asked_claim, NULL);
  answer_secrets(m, arena);
}

static void shared(Machine *m, AzaStr id) {
  MAP_EACH(k, &m->rooms) {
    Outbound *r = k->value;
    for (size_t i = 0; i < r->sharing.count; i++) {
      Sharing *s = r->sharing.items[i];
      if (!aza_same(s->id, id)) continue;
      MAP_EACH(w, &s->to) {
        const Share *one = w->value;
        if (one->kind == WITHHELD_NONE) {
          AzaStr device = w->key, user = aza_split(&device, S("|"));
          Device *d = device_of(m, user, device);
          if (d) d->told_none = true, device_changed(m, d);
        }
        free(map_get(&r->shares, w->key)), map_put(&r->shares, w->key, w->value);
      }
      map_free(&s->to, NULL), free((char *)s->id.at), free((char *)s->type.at), free((char *)s->messages.at), free(s);
      r->sharing.items[i] = r->sharing.items[--r->sharing.count];
      outbound_changed(m, r, true);
      return;
    }
  }
}

void machine_sent(Machine *m, AzaArena *arena, OutKind kind, AzaStr id, const AzaJson *v) {
  uint64_t count;
  switch (kind) {
    case OUT_UPLOAD:
      m->own.shared = m->dirty.own = true;
      for (size_t i = 0; i < m->own.once.count; i++) m->own.once.items[i].published = true;
      for (int i = 0; i < m->own.fallbacks; i++) m->own.fallback[i].published = true;
      if (json_uint(aza_json_get(aza_json_get(v, "one_time_key_counts"), "signed_curve25519"), &count)) m->own.uploaded = count, keys_enough(m);
      break;
    case OUT_QUERY: answer_query(m, id, v); break;
    case OUT_CLAIM: answer_claim(m, arena, v); break;
    case OUT_SIGNATURES: case OUT_TO_DEVICE: case OUT_ROOM:
      for (size_t i = 0; i < m->posts.count; i++) if (aza_same(m->posts.items[i].id, id)) {
        Post *p = &m->posts.items[i];
        if (kind == OUT_SIGNATURES) AZA_EACH(u, json_new(arena, p->body)) user_dirty(m, u->key, true);  // what was signed counts once it's read back, and no server says it changed
        free((char *)p->id.at), free((char *)p->type.at), free((char *)p->room.at), free((char *)p->body.at);
        memmove(p, p + 1, (--m->posts.count - i) * sizeof *p);
        break;
      }
      for (size_t i = 0; i < m->wanted.count; i++) if (aza_same(m->wanted.items[i].id, id)) m->wanted.items[i].sent = m->dirty.wanted = true;
      shared(m, id), flows_sent(m, id);
      break;
  }
  machine_save(m);
}

// ---- sending to a chat

bool machine_claim(Machine *m, AzaArena *arena, const Texts *users, Out *out) {
  Map who = {0};
  for (size_t i = 0; i < users->count; i++) {
    if (failing(m, server_of(users->items[i]))) continue;
    MAP_EACH(k, &person_of(m, users->items[i])->devices) {
      const Device *d = k->value;
      if (device_own(m, d) || !d->olm || !d->has_curve || sessions_of(m, d->curve)->count) continue;
      AzaStr key = two(arena, d->user, d->id);
      if (!failing(m, key)) map_put(&who, key, NULL);
    }
  }
  MAP_EACH(k, &m->claims) map_put(&who, k->key, NULL);
  bool any = claim_of(m, arena, &who, out);
  map_free(&who, NULL);
  return any;
}

typedef AZA_LIST(Device *) Devices;

static const Share *share_of(const Outbound *r, AzaStr who) {  // the best there is, also of what's on its way
  const Share *best = map_get(&r->shares, who);
  for (size_t i = 0; i < r->sharing.count; i++) {
    const Share *s = map_get(&r->sharing.items[i]->to, who);
    if (s && (!best || (s->kind == SHARED_WITH && (best->kind != SHARED_WITH || s->index > best->index || (s->index == best->index && s->wedging > best->wedging))))) best = s;
  }
  return best;
}

static void send_batch(Machine *m, AzaArena *arena, Outbound *r, const char *type, const Devices *to, const AzaStr *contents, Share *const *shares, Outs *out) {
  (void)out;
  for (size_t from = 0; from < to->count; from += SEND_AT_ONCE) {
    size_t end = from + SEND_AT_ONCE < to->count ? from + SEND_AT_ONCE : to->count;
    AzaBuf b = {0};
    AzaJsonOut o = {.buf = &b};
    Sharing *s = AZA_NEW(Sharing);
    aza_json_open(&o), aza_json_key(&o, "messages"), aza_json_open(&o);
    for (size_t i = from; i < end; i++) {  // each user's devices are beside each other
      const Device *d = to->items[i];
      if (i == from || !aza_same(to->items[i - 1]->user, d->user)) {
        if (i > from) aza_json_close(&o);
        aza_json_key_str(&o, d->user), aza_json_open(&o);
      }
      aza_json_key_str(&o, d->id), aza_json_put_raw(&o, contents[i]);
      map_put(&s->to, two(arena, d->user, d->id), shares[i]);
    }
    aza_json_close(&o), aza_json_close(&o), aza_json_close(&o);
    s->id = kept(new_id(arena)), s->type = kept(aza_str(type)), s->messages = kept(built(arena, &b));
    AZA_PUSH(&r->sharing, s);
    outbound_changed(m, r, true);
  }
}

static bool withheld_already(Machine *m, const Outbound *r, const Device *d, AzaStr who, ShareKind kind) {
  if (kind == WITHHELD_NONE && d->told_none) return true;
  if (kind == WITHHELD_NONE) { MAP_EACH(k, &m->rooms) { const Share *s = share_of(k->value, who); if (s && s->kind == kind) return true; } return false; }
  const Share *s = share_of(r, who);
  return s && s->kind == kind;
}

void machine_share(Machine *m, AzaArena *arena, AzaStr room, const Texts *users, const Rules2 *rules, Outs *out) {
  Outbound *r = outbound_of(m, room);
  if (!r || r->over || outbound_expired(r)) r = outbound_new(m, room, rules);
  // Whoever had the key and isn't here any more, or a device of theirs that's gone, mustn't read what comes: a new key.
  bool turn = !text_same(r->visibility, rules->visibility);
  Map now = {0};
  for (size_t i = 0; i < users->count; i++) map_put(&now, users->items[i], NULL);
  for (size_t at = 0; at <= r->sharing.count && !turn; at++) MAP_EACH(k, at ? &r->sharing.items[at - 1]->to : &r->shares) {
    if (((Share *)k->value)->kind != SHARED_WITH) continue;
    AzaStr id = k->key, user = aza_split(&id, S("|"));
    const Device *d = map_has(&now, user) ? device_of(m, user, id) : NULL;
    if (!d || d->trust == TRUST_BLOCKED) turn = true;
  }
  if (turn) r = outbound_new(m, room, rules);
  Devices to = {0}, none = {0};
  AZA_LIST(AzaStr) contents = {0}, says = {0};
  AZA_LIST(Share *) shares = {0}, not = {0};
  uint8_t key[GROUP_KEY];
  group_key(&r->out, key);
  AzaStr content = json_of(arena, "{\"algorithm\":\"" MEGOLM "\",\"room_id\":%s,\"session_id\":%s,\"session_key\":%s,\"shared_history\":%b}", room, r->id, base64_of(arena, key, sizeof key), r->shared_history);
  aza_wipe(key, sizeof key);
  MAP_EACH(u, &now) MAP_EACH(k, &person_of(m, u->key)->devices) {
    Device *d = k->value;
    if (device_own(m, d)) continue;
    AzaStr who = two(arena, d->user, d->id), sealed = AZA_NONE;
    ShareKind kind = SHARED_WITH;
    if (d->trust == TRUST_BLOCKED) kind = WITHHELD_BLOCKED;
    else if (d->dehydrated) {
      const Identity *i = identity_of(m, d->user);
      if (!i || !identity_signs(i, d) || (before_verified(m, i) && !identity_verified(m, i)) || !same32(i->pinned, i->master_key)) kind = WITHHELD_UNVERIFIED;
    }
    if (kind == SHARED_WITH) {
      const Share *s = share_of(r, who);
      if (s && s->kind == SHARED_WITH && (!d->has_curve || !same32(s->peer, d->curve) || s->wedging >= d->wedging)) continue;
      sealed = seal_for(m, arena, d, S("m.room_key"), content);
      if (!sealed.at) kind = WITHHELD_NONE;
    }
    if (kind != SHARED_WITH && withheld_already(m, r, d, who, kind)) continue;
    Share *s = AZA_NEW(Share);
    *s = (Share){.kind = kind, .index = r->out.ratchet.index, .wedging = d->wedging};
    memcpy(s->peer, d->curve, 32);
    if (kind == SHARED_WITH) { AZA_PUSH(&to, d); AZA_PUSH(&contents, sealed); AZA_PUSH(&shares, s); continue; }
    static const char *const codes[] = {"", "m.no_olm", "m.blacklisted", "m.unverified"}, *const reasons[] = {"", "Unable to establish a secure channel.", "The sender has blocked you.", "The sender has disabled encrypting to unverified devices."};
    AzaStr which = kind == WITHHELD_NONE ? AZA_NONE : json_of(arena, "\"room_id\":%s,\"session_id\":%s,", room, r->id);
    AZA_PUSH(&none, d);
    AZA_PUSH(&says, json_of(arena, "{\"algorithm\":\"" MEGOLM "\",\"code\":%s,\"from_device\":%s,\"reason\":%s,%r\"sender_key\":%s}", aza_str(codes[kind]), m->device, aza_str(reasons[kind]), which.at ? which : S(""), key64(arena, m->own.curve.public)));
    AZA_PUSH(&not, s);
  }
  if (to.count) send_batch(m, arena, r, "m.room.encrypted", &to, contents.items, shares.items, out);
  if (none.count) send_batch(m, arena, r, "m.room_key.withheld", &none, says.items, not.items, out);
  for (size_t i = 0; i < r->sharing.count; i++) {
    const Sharing *s = r->sharing.items[i];
    AZA_PUSH(out, ((Out){OUT_TO_DEVICE, "PUT", aza_put_str(arena, s->id), post_path(arena, &(Post){.kind = OUT_TO_DEVICE, .id = s->id, .type = s->type}), aza_put_str(arena, s->messages)}));
  }
  map_free(&now, NULL), free(to.items), free(none.items), free(contents.items), free(says.items), free(shares.items), free(not.items);
  machine_save(m);
}

AzaStr machine_seal(Machine *m, AzaArena *arena, AzaStr room, AzaStr type, const AzaJson *content) {
  Outbound *r = outbound_of(m, room);
  if (!r || outbound_expired(r)) return AZA_NONE;
  AzaStr plain = json_of(arena, "{\"content\":%r,\"room_id\":%s,\"type\":%s}", json_text(arena, content), room, type);
  AzaBuf sealed = {0};
  r->count++, group_seal(&r->out, plain, &sealed), outbound_changed(m, r, false);
  machine_save(m);  // before anybody has it: a ratchet that went back would seal two messages with one key
  const AzaJson *relates = aza_json_get(content, "m.relates_to");
  AzaStr out = json_of(arena, "{\"algorithm\":\"" MEGOLM "\",\"ciphertext\":%s,\"device_id\":%s,%r\"sender_key\":%s,\"session_id\":%s}", base64_of(arena, sealed.at, sealed.length), m->device,
                       relates ? json_of(arena, "\"m.relates_to\":%r,", json_text(arena, relates)) : S(""), key64(arena, m->own.curve.public), r->id);
  aza_free(&sealed);
  return out;
}

void machine_seal_for(Machine *m, AzaArena *arena, AzaStr type, const AzaJson *messages, Outs *out) {
  AzaBuf b = {0};
  AzaJsonOut o = {.buf = &b};
  bool any = false;
  aza_json_open(&o), aza_json_key(&o, "messages"), aza_json_open(&o);
  if (aza_json_is(messages, AZA_OBJECT)) AZA_EACH(u, messages) {
    Map sealed = {0};
    if (aza_json_is(u, AZA_OBJECT)) AZA_EACH(one, u) MAP_EACH(k, &person_of(m, u->key)->devices) {
      const Device *d = k->value;
      if ((!aza_same(one->key, S("*")) && !aza_same(one->key, d->id)) || device_own(m, d) || map_has(&sealed, d->id)) continue;
      AzaStr s = seal_for(m, arena, d, type, json_text(arena, one));
      if (s.at) map_put(&sealed, d->id, (void *)s.at);
    }
    if (sealed.count) {
      any = true;
      aza_json_key_str(&o, u->key), aza_json_open(&o);
      MAP_EACH(k, &sealed) aza_json_key_str(&o, k->key), aza_json_put_raw(&o, aza_str(k->value));
      aza_json_close(&o);
    }
    map_free(&sealed, NULL);
  }
  aza_json_close(&o), aza_json_close(&o);
  AzaStr body = built(arena, &b), id = new_id(arena);
  if (any) AZA_PUSH(out, ((Out){OUT_TO_DEVICE, "PUT", id, post_path(arena, &(Post){.kind = OUT_TO_DEVICE, .id = id, .type = S("m.room.encrypted")}), body}));
  machine_save(m);
}

// ---- reading a chat

typedef struct { const char *says; bool red; } Shield;
static Shield shield_of(const Group *g, AzaStr sender) {
  if (g->from != FROM_UNKNOWN && !aza_same(g->user, sender)) return (Shield){"Sender mismatch", true};
  switch (g->from) {
    case FROM_UNKNOWN: return g->not_theirs || g->imported ? (Shield){"Authenticity unknown", false} : (Shield){"Unknown device", true};
    case FROM_DEVICE: return (Shield){"Unverified device", true};
    case FROM_VIOLATED: return (Shield){"Identity changed", true};
    default: return (Shield){0};
  }
}

static void not_here(Machine *m, AzaArena *arena, AzaStr room, AzaStr id, Read *out) {
  AzaStr code = id.at ? store_withheld(m, arena, room, id) : AZA_NONE;
  out->cause = !code.at ? S("Unable to decrypt") : text_is(code, "m.unverified") ? S("Withheld from unverified devices") : S("Withheld by sender");
}

static bool open_inside(Machine *m, AzaArena *arena, AzaStr room, const AzaJson *event, bool nested, const AzaJson **clear, Read *out) {
  const AzaJson *c = aza_json_get(event, "content");
  AzaStr id = str_at(c, "session_id"), sender = str_at(event, "sender"), event_id = str_at(event, "event_id");
  int64_t ts = aza_json_int(aza_json_get(event, "origin_server_ts"), -1);
  AzaBuf bytes = {0}, plain = {0};
  out->session = id;
  if (!text_is(str_at(c, "algorithm"), MEGOLM) || !id.at || !sender.at || !event_id.at || ts < 0 || !str_at(c, "ciphertext").at || !base64_read(&bytes, str_at(c, "ciphertext"))) { out->cause = S("Damaged in sending"); return false; }
  Group *g = group_of(m, room, id);
  uint32_t index;
  GroupOpened is = g ? group_open(&g->in, aza_all(&bytes), &plain, &index) : GROUP_TOO_EARLY;
  aza_free(&bytes);
  if (is != GROUP_OPENED) {
    if (is == GROUP_TOO_EARLY) not_here(m, arena, room, id, out);
    else out->cause = is == GROUP_MALFORMED ? S("Damaged in sending") : S("Unable to decrypt");
    aza_free(&plain);
    return false;
  }
  const AzaJson *v = json_new(arena, aza_put_str(arena, aza_all(&plain))), *content = aza_json_get(v, "content"), *relates = aza_json_get(c, "m.relates_to"), *unsigned_ = aza_json_get(event, "unsigned");
  aza_free(&plain);
  if (!aza_json_is(v, AZA_OBJECT) || !text_same(str_at(v, "room_id"), room)) { out->cause = S("Damaged in sending"); return false; }
  if (g->from <= FROM_VIOLATED) {  // more may be known of who made it by now
    Group try = *g;
    try.user = kept(g->user), try.device = kept(g->device);
    if (!from_anyone(m, &try, sender)) { free((char *)try.user.at), free((char *)try.device.at), out->cause = S("Damaged in sending"); return false; }
    if (try.from > g->from) from_set(g, try.from, try.user, try.device), group_changed(m, g);
    free((char *)try.user.at), free((char *)try.device.at);
  }
  Shield shield = shield_of(g, sender);
  out->shield = aza_str(shield.says), out->red = shield.red;
  v = json_with(arena, json_with(arena, json_with(arena, v, "sender", json_str(arena, sender)), "event_id", json_str(arena, event_id)), "origin_server_ts", aza_json_get(event, "origin_server_ts"));
  if (relates && aza_json_is(content, AZA_OBJECT) && !aza_json_get(content, "m.relates_to")) v = json_with(arena, v, "content", json_with(arena, content, "m.relates_to", relates));
  // What the server put beside it may hold sealed ones too: the latest edit, a thread's latest.
  const AzaJson *relations = aza_json_get(unsigned_, "m.relations"), *replace = aza_json_get(relations, "m.replace"), *thread = aza_json_get(relations, "m.thread"), *latest = aza_json_get(thread, "latest_event"), *inside;
  Read ignored = {0};
  if (!nested && text_is(str_at(replace, "type"), "m.room.encrypted") && open_inside(m, arena, room, replace, true, &inside, &ignored)) relations = json_with(arena, relations, "m.replace", inside);
  if (!nested && text_is(str_at(latest, "type"), "m.room.encrypted") && open_inside(m, arena, room, latest, true, &inside, &ignored)) relations = json_with(arena, relations, "m.thread", json_with(arena, thread, "latest_event", inside));
  v = json_with(arena, v, "unsigned", relations ? json_with(arena, unsigned_, "m.relations", relations) : unsigned_ ? unsigned_ : json_new(arena, S("{}")));
  *clear = v;
  return true;
}

void machine_open_event(Machine *m, AzaArena *arena, AzaStr room, const AzaJson *event, Read *out) {
  const AzaJson *clear;
  *out = (Read){0};
  if (open_inside(m, arena, room, event, false, &clear, out)) out->clear = json_text(arena, clear), out->cause = AZA_NONE;
  machine_save(m);
}

// ---- our identity

static const AzaJson *cross_key(AzaArena *arena, AzaStr user, const char *usage, const Pair *p) {
  AzaStr key = key64(arena, p->public);
  return json_new(arena, json_of(arena, "{\"keys\":{%s:%s},\"usage\":[%s],\"user_id\":%s}", ed_id(arena, key), key, aza_str(usage), user));
}
static Out signatures(AzaArena *arena, AzaStr user, AzaStr what, const AzaJson *v) {
  return (Out){OUT_SIGNATURES, "POST", new_id(arena), S("/_matrix/client/v3/keys/signatures/upload"), json_of(arena, "{%s:{%s:%r}}", user, what, json_text(arena, v))};
}

const AzaJson *machine_make_identity(Machine *m, AzaArena *arena, bool anew, Outs *after) {
  Private *p = &m->private;
  if (anew || (!p->has[0] && !p->has[1] && !p->has[2])) {
    for (int i = 0; i < 3; i++) pair_ed(&p->pair[i]), p->has[i] = true;
    m->dirty.private = true;
  }
  static const char *const usages[] = {"master", "self_signing", "user_signing"}, *const names[] = {"master_key", "self_signing_key", "user_signing_key"};
  const AzaJson *keys[3], *body = NULL;
  AzaStr master = ed_id(arena, key64(arena, p->pair[0].public));
  for (int i = 0; i < 3; i++) if (p->has[i]) {
    keys[i] = cross_key(arena, m->me, usages[i], &p->pair[i]);
    if (i && p->has[0]) keys[i] = sign_with(arena, keys[i], m->me, master, p->pair[0].secret, false);
    else if (!i) keys[i] = sign_with(arena, keys[i], m->me, ed_id(arena, m->device), m->own.ed.secret, false);  // by this device: whoever verified it knows the identity
    body = json_with(arena, body, names[i], keys[i]);
  }
  if (p->has[0] && p->has[1] && p->has[2]) {
    Person *me = person_of(m, m->me);
    Identity *now = identity_read(m->me, keys[0], keys[1], keys[2]);
    if (now) now->own = OWN_VERIFIED, identity_free(me->identity), me->identity = now, identity_changed(m, now);
  }
  AzaStr upload;
  if (upload_body(m, arena, &upload)) AZA_PUSH(after, ((Out){OUT_UPLOAD, "POST", new_id(arena), S("/_matrix/client/v3/keys/upload"), upload}));
  if (p->has[1]) AZA_PUSH(after, signatures(arena, m->me, m->device, sign_with(arena, own_device_json(m, arena, false), m->me, ed_id(arena, key64(arena, p->pair[1].public)), p->pair[1].secret, true)));
  machine_save(m);
  return body;
}

bool machine_take_identity(Machine *m, const uint8_t *const seeds[static 3], Problem *p) {
  Identity *i = identity_of(m, m->me);
  if (!i) return problem(p, CRYPTO, "This account has no identity yet");
  const uint8_t *public[] = {i->master_key, i->self_key, i->users_key};
  Pair pair[3];
  for (int k = 0; k < 3; k++) if (seeds[k]) {
    memcpy(pair[k].secret, seeds[k], 32), aza_ed25519_public(pair[k].secret, pair[k].public);
    if (!same32(pair[k].public, public[k])) return problem(p, CRYPTO, "Those keys are of another identity than this account's");
  }
  for (int k = 0; k < 3; k++) if (seeds[k]) m->private.pair[k] = pair[k], m->private.has[k] = m->dirty.private = true;
  if (seeds[0] && i->own != OWN_VERIFIED) i->own = OWN_VERIFIED, identity_changed(m, i);
  aza_wipe(pair, sizeof pair);
  machine_save(m);
  return true;
}

bool machine_sign_device(Machine *m, AzaArena *arena, const Device *d, Out *out) {
  if (!m->private.has[1]) return false;
  *out = signatures(arena, d->user, d->id, sign_with(arena, d->keys, m->me, ed_id(arena, key64(arena, m->private.pair[1].public)), m->private.pair[1].secret, true));
  return true;
}
bool machine_sign_user(Machine *m, AzaArena *arena, const Identity *i, Out *out) {
  if (!m->private.has[2]) return false;
  *out = signatures(arena, i->user, key64(arena, i->master_key), sign_with(arena, i->master, m->me, ed_id(arena, key64(arena, m->private.pair[2].public)), m->private.pair[2].secret, true));
  return true;
}

// ---- the backup

void machine_backup_set(Machine *m, const uint8_t key[static 32], AzaStr version) {
  memcpy(m->backup.key, key, 32), m->backup.has = m->backup.on = m->dirty.backup = true;
  AzaStr was = m->backup.version;
  m->backup.version = kept(version), free((char *)was.at);
  machine_save(m);
}
void machine_backup_off(Machine *m) {
  m->backup.on = false, m->dirty.backup = true;
  MAP_EACH(k, &m->groups) ((Group *)k->value)->backed = false;
  machine_save(m), store_none_backed(m);
}
AzaStr machine_backup_info(Machine *m, AzaArena *arena, const uint8_t key[static 32]) {
  uint8_t public[32];
  aza_x25519_public(key, public);
  const AzaJson *v = json_new(arena, json_of(arena, "{\"public_key\":%s}", key64(arena, public)));
  if (m->private.has[0]) v = sign_with(arena, v, m->me, ed_id(arena, key64(arena, m->private.pair[0].public)), m->private.pair[0].secret, false);
  v = sign_with(arena, v, m->me, ed_id(arena, m->device), m->own.ed.secret, false);
  return json_of(arena, "{\"algorithm\":\"m.megolm_backup.v1.curve25519-aes-sha2\",\"auth_data\":%r}", json_text(arena, v));
}

bool machine_backup_some(Machine *m, AzaArena *arena, AzaStr *body, Texts *rooms, Texts *sessions) {
  if (!m->backup.on || !m->backup.has) return false;
  size_t count;
  uint8_t public[32];
  Group **all = store_groups(m, NULL, BACKUP_AT_ONCE, &count);
  Map by_room = {0};
  aza_x25519_public(m->backup.key, public);
  for (size_t i = 0; i < count; i++) {
    Group *g = all[i];
    uint8_t export[GROUP_EXPORT], ephemeral[32], mac[8];
    group_export(&g->in.first, g->in.signer, export);
    AzaStr plain = json_of(arena, "{\"algorithm\":\"" MEGOLM "\",\"forwarding_curve25519_key_chain\":[],\"sender_claimed_keys\":{%r},\"sender_key\":%s,\"session_key\":%s,\"shared_history\":%b}",
                           g->has_claimed ? json_of(arena, "\"ed25519\":%s", key64(arena, g->claimed)) : S(""), key64(arena, g->sender), base64_of(arena, export, sizeof export), g->shared_history);
    AzaBuf sealed = {0};
    if (box_seal(public, plain, ephemeral, mac, &sealed)) {
      AzaBuf *room = map_get(&by_room, g->room);
      if (!room) map_put(&by_room, g->room, room = AZA_NEW(AzaBuf));
      if (room->length) aza_add_byte(room, ',');
      aza_add(room, json_of(arena, "%s:{\"first_message_index\":%u,\"forwarded_count\":%d,\"is_verified\":false,\"session_data\":{\"ciphertext\":%s,\"ephemeral\":%s,\"mac\":%s}}", g->id, (uint64_t)g->in.first.index, (int64_t)g->imported,
                            base64_of(arena, sealed.at, sealed.length), key64(arena, ephemeral), base64_of(arena, mac, 8)));
      AZA_PUSH(rooms, aza_put_str(arena, g->room));
      AZA_PUSH(sessions, aza_put_str(arena, g->id));
    }
    aza_free(&sealed), group_free(g);
  }
  free(all);
  AzaBuf b = {0};
  AzaJsonOut o = {.buf = &b};
  aza_json_open(&o), aza_json_key(&o, "rooms"), aza_json_open(&o);
  MAP_EACH(k, &by_room) {
    AzaBuf *room = k->value;
    aza_json_key_str(&o, k->key), aza_json_put_raw(&o, CAT(arena, S("{\"sessions\":{"), aza_all(room), S("}}")));
    aza_free(room), free(room);
  }
  aza_json_close(&o), aza_json_close(&o);
  *body = built(arena, &b);
  map_free(&by_room, NULL);
  return rooms->count > 0;
}
void machine_backed_up(Machine *m, const Texts *rooms, const Texts *sessions) {
  for (size_t i = 0; i < rooms->count; i++) {
    Group *g = group_of(m, rooms->items[i], sessions->items[i]);
    if (g) g->backed = true, group_changed(m, g);
  }
  machine_save(m);
}

bool machine_take_key(Machine *m, AzaStr room, AzaStr session, const AzaJson *v, bool from_backup) {
  AzaBuf key = {0};
  Group *g = AZA_NEW(Group);
  AzaArena arena = {0};
  bool good = text_is(str_at(v, "algorithm"), MEGOLM) && base64_exactly(str_at(v, "sender_key"), g->sender, 32) && base64_read(&key, text_or(str_at(v, "session_key"), S(""))) && key.length >= GROUP_EXPORT && key.at[0] == 1 && group_in(&g->in, aza_all(&key));
  if (good) {
    g->room = kept(room), g->id = kept(key64(&arena, g->in.signer)), g->imported = true, g->backed = from_backup, g->has_claimed = base64_exactly(str_at(aza_json_get(v, "sender_claimed_keys"), "ed25519"), g->claimed, 32);
    g->shared_history = aza_json_true(aza_json_get(v, "shared_history")) || aza_json_true(aza_json_get(v, "org.matrix.msc3061.shared_history")) || aza_json_true(aza_json_get(v, "m.shared_history"));
    good = aza_same(g->id, session);
  }
  if (good) {
    Group *old = group_of(m, room, session);
    // One of ours that starts no later is worth as much, and says where it's from.
    if (old && group_compare(&g->in, &old->in) != GROUP_BETTER) good = false;
    else if (old) { old->in = g->in, old->backed = from_backup, group_changed(m, old), group_free(g), g = NULL; }
    else group_put(m, g), g = NULL;
  }
  if (g) group_free(g);
  if (key.at) aza_wipe(key.at, key.length);
  aza_free(&key), aza_arena_free(&arena);
  return good;
}

// ---- open and shut

Machine *machine_open(const char *folder, const uint8_t key[static 32], AzaStr me, AzaStr device, bool ours, Problem *p) {
  Machine *m = AZA_NEW(Machine);
  bool found = false;
  m->ours = ours, m->me = kept(me), m->device = kept(device);
  if (!store_open(m, folder, key, &found, p) || (!found && ours && !import_old(m, folder, key, &found, p))) { machine_close(m); return NULL; }
  if (!found) pair_curve(&m->own.curve), pair_ed(&m->own.ed), m->dirty.own = true;
  if (!device_of(m, me, device)) {
    AzaArena arena = {0};
    Device *d = device_read(m->me, m->device, own_device_json(m, &arena, false));
    d->trust = TRUST_VERIFIED;
    map_put(&person_of(m, m->me)->devices, d->id, d), device_changed(m, d);
    aza_arena_free(&arena);
  }
  machine_save(m);
  return m;
}

// What is read again when it's asked for: people, and the keys with them and of their chats. All of it has to be stored.
void machine_forget(Machine *m) {
  MAP_EACH(k, &m->peers) {
    Sessions *all = k->value;
    for (size_t i = 0; i < all->count; i++) session_free(all->items[i]);
    free(all->items), free(all);
  }
  map_free(&m->people, person_free), map_free(&m->groups, group_free), map_free(&m->peers, NULL);
}

void machine_close(Machine *m) {
  if (!m) return;
  if (m->store) aza_store_close(m->store);
  machine_forget(m);
  map_free(&m->rooms, outbound_free), map_free(&m->tracked, free), map_free(&m->failed, free);
  map_free(&m->claims, NULL), map_free(&m->wedged, NULL), map_free(&m->asked_claim, NULL), map_free(&m->asked_us, free);
  for (size_t i = 0; i < m->posts.count; i++) { Post *q = &m->posts.items[i]; free((char *)q->id.at), free((char *)q->type.at), free((char *)q->room.at), free((char *)q->body.at); }
  for (size_t i = 0; i < m->wanted.count; i++) free((char *)m->wanted.items[i].id.at), free((char *)m->wanted.items[i].name.at);
  for (size_t i = 0; i < m->flows.count; i++) flow_free(m->flows.items[i]);
  for (int i = 0; i < 8; i++) free((char *)m->queries[i].id.at);
  free(m->posts.items), free(m->wanted.items), free(m->flows.items), free(m->own.once.items);
  free((char *)m->me.at), free((char *)m->device.at), free((char *)m->backup.version.at), free((char *)m->backup.told.at);
  Map *dirty[] = {&m->dirty.devices, &m->dirty.identities, &m->dirty.groups, &m->dirty.sessions, &m->dirty.rooms, &m->dirty.tracked, &m->dirty.seen};
  for (size_t i = 0; i < sizeof dirty / sizeof *dirty; i++) map_free(dirty[i], NULL);
  map_free(&m->dirty.withheld, free);
  aza_wipe(m, sizeof *m), free(m);
}
