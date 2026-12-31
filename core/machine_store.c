// What a device keeps of its keys: a store of its own, encrypted as the account's is. A few tables of values, each JSON; the ratchets as olm.h packs
// them. Things are read when they're first asked for, and what changed is written together.

#include <stdlib.h>
#include <unistd.h>

#include "../.deps/protocol/c/crypto/curve25519.h"
#include "base64.h"
#include "../.deps/protocol/c/keep/disk.h"
#include "machine.h"
#include "old_sqlite.h"

enum {
  K_OWN,         // name → JSON
  K_DEVICES,     // user, id → JSON
  K_IDENTITIES,  // user → JSON
  K_TRACKED,     // user → whether their devices have to be asked for again
  K_SESSIONS,    // the other device's key, id → when it was made and used, and its ratchet
  K_GROUPS,      // room, id → who sent it, whether it's backed up, about it, and its ratchet
  K_SENDERS,     // a device's key, room, id: the groups it sent
  K_UNBACKED,    // room, id
  K_ROOMS,       // room → the session this device sends with
  K_SHARES,      // room → who has it
  K_WITHHELD,    // room, id → why it wasn't sent to us
  K_SEEN,        // hashes of what came
};
static AzaKey two(AzaStr a, AzaStr b) { AzaKey k; return k.length = 0, aza_key_str_end(&k, a), aza_key_str(&k, b), k; }

// ---- values as JSON

static void put_key(AzaJsonOut *o, const char *name, const void *bytes, size_t length) {
  AzaBuf b = {0};
  aza_add_base64(&b, aza_bytes(bytes, length), AZA_BASE64_BARE);
  aza_json_key(o, name), aza_json_put_str(o, aza_all(&b));
  aza_wipe(b.at, b.length), aza_free(&b);
}
static bool take_key(const AzaJson *v, const char *name, void *out, size_t length) { return base64_exactly(str_at(v, name), out, length); }
static void put_uint(AzaJsonOut *o, const char *name, uint64_t n) { aza_json_key(o, name), aza_json_put_uint(o, n); }
static void put_bool(AzaJsonOut *o, const char *name, bool b) { aza_json_key(o, name), aza_json_put_bool(o, b); }
static uint64_t uint_at(const AzaJson *v, const char *name) { uint64_t n = 0; json_uint(aza_json_get(v, name), &n); return n; }
static bool is_at(const AzaJson *v, const char *name) { return aza_json_true(aza_json_get(v, name)); }
static AzaStr kept(AzaStr s) { return (AzaStr){aza_text(s), s.length}; }

static void put_once(AzaJsonOut *o, const OnceKey *k) {
  aza_json_open(o), put_uint(o, "id", k->id), put_key(o, "key", k->pair.secret, 32), put_bool(o, "published", k->published), aza_json_close(o);
}
static bool take_once(const AzaJson *v, OnceKey *k) {
  *k = (OnceKey){.id = uint_at(v, "id"), .published = is_at(v, "published")};
  if (!take_key(v, "key", k->pair.secret, 32)) return false;
  aza_x25519_public(k->pair.secret, k->pair.public);
  return true;
}

static void own_json(AzaBuf *b, const OwnKeys *k) {
  AzaJsonOut o = {.buf = b};
  aza_json_open(&o), put_key(&o, "curve", k->curve.secret, 32), put_key(&o, "ed", k->ed.secret, 32);
  put_uint(&o, "nextOnce", k->next_once), put_uint(&o, "nextFallback", k->next_fallback), put_uint(&o, "uploaded", k->uploaded), put_uint(&o, "fallbackMade", k->fallback_made), put_bool(&o, "shared", k->shared);
  aza_json_key(&o, "once"), aza_json_open_list(&o);
  for (size_t i = 0; i < k->once.count; i++) put_once(&o, &k->once.items[i]);
  aza_json_close_list(&o), aza_json_key(&o, "fallback"), aza_json_open_list(&o);
  for (int i = 0; i < k->fallbacks; i++) put_once(&o, &k->fallback[i]);
  aza_json_close_list(&o), aza_json_close(&o);
}
static bool own_from(const AzaJson *v, OwnKeys *k) {
  if (!take_key(v, "curve", k->curve.secret, 32) || !take_key(v, "ed", k->ed.secret, 32)) return false;
  aza_x25519_public(k->curve.secret, k->curve.public), aza_ed25519_public(k->ed.secret, k->ed.public);
  k->next_once = uint_at(v, "nextOnce"), k->next_fallback = uint_at(v, "nextFallback"), k->uploaded = uint_at(v, "uploaded"), k->fallback_made = uint_at(v, "fallbackMade"), k->shared = is_at(v, "shared");
  OnceKey one;
  const AzaJson *once = aza_json_get(v, "once"), *fallback = aza_json_get(v, "fallback");
  if (aza_json_is(once, AZA_LISTED)) AZA_EACH(n, once) if (take_once(n, &one)) AZA_PUSH(&k->once, one);
  if (aza_json_is(fallback, AZA_LISTED)) AZA_EACH(n, fallback) if (k->fallbacks < 2 && take_once(n, &one)) k->fallback[k->fallbacks++] = one;
  return true;
}

static void device_json(AzaBuf *b, const Device *d) {
  AzaJsonOut o = {.buf = b};
  aza_json_open(&o), aza_json_key(&o, "keys"), aza_json_put_sorted(&o, d->keys), put_uint(&o, "trust", d->trust), put_bool(&o, "told", d->told_none), put_uint(&o, "wedging", d->wedging), aza_json_close(&o);
}
static void identity_json(AzaBuf *b, const Identity *i) {
  AzaJsonOut o = {.buf = b};
  aza_json_open(&o), aza_json_key(&o, "master"), aza_json_put_sorted(&o, i->master), aza_json_key(&o, "self"), aza_json_put_sorted(&o, i->self);
  if (i->users) aza_json_key(&o, "users"), aza_json_put_sorted(&o, i->users);
  put_key(&o, "pinned", i->pinned, 32), put_bool(&o, "was", i->was_verified), put_uint(&o, "own", i->own), aza_json_close(&o);
}

static void group_json(AzaBuf *b, const Group *g) {
  AzaJsonOut o = {.buf = b};
  aza_json_open(&o);
  if (g->has_claimed) put_key(&o, "claimed", g->claimed, 32);
  put_bool(&o, "imported", g->imported), put_bool(&o, "history", g->shared_history), put_uint(&o, "from", g->from), put_bool(&o, "notTheirs", g->not_theirs);
  if (g->user.at) aza_json_key(&o, "user"), aza_json_put_str(&o, g->user);
  if (g->device.at) aza_json_key(&o, "device"), aza_json_put_str(&o, g->device);
  aza_json_close(&o);
}

static void put_shares(AzaJsonOut *o, const Map *shares) {
  aza_json_open(o);
  MAP_EACH(k, shares) {
    const Share *s = k->value;
    aza_json_key_str(o, k->key), aza_json_open(o), put_uint(o, "kind", s->kind);
    if (s->kind == SHARED_WITH) put_key(o, "peer", s->peer, 32), put_uint(o, "index", s->index), put_uint(o, "wedging", s->wedging);
    aza_json_close(o);
  }
  aza_json_close(o);
}
static void take_shares(const AzaJson *v, Map *shares) {
  if (aza_json_is(v, AZA_OBJECT)) AZA_EACH(one, v) {
    Share *s = AZA_NEW(Share);
    *s = (Share){.kind = (ShareKind)uint_at(one, "kind"), .index = (uint32_t)uint_at(one, "index"), .wedging = (uint32_t)uint_at(one, "wedging")};
    take_key(one, "peer", s->peer, 32);
    map_put(shares, one->key, s);
  }
}
static void outbound_json(AzaBuf *b, AzaBuf *shares, const Outbound *r) {
  AzaJsonOut o = {.buf = b}, s = {.buf = shares};
  aza_json_open(&o), aza_json_key(&o, "id"), aza_json_put_str(&o, r->id), put_key(&o, "ratchet", r->out.ratchet.bytes, 128), put_uint(&o, "index", r->out.ratchet.index), put_key(&o, "signer", r->out.signer.secret, 32);
  put_uint(&o, "made", r->made), put_uint(&o, "count", r->count), put_uint(&o, "periodMs", r->period_ms), put_uint(&o, "period", r->period), put_bool(&o, "over", r->over), put_bool(&o, "history", r->shared_history);
  aza_json_key(&o, "visibility"), aza_json_put_str(&o, r->visibility), aza_json_close(&o);
  aza_json_open(&s), aza_json_key(&s, "shares"), put_shares(&s, &r->shares), aza_json_key(&s, "sharing"), aza_json_open_list(&s);
  for (size_t i = 0; i < r->sharing.count; i++) {
    const Sharing *one = r->sharing.items[i];
    aza_json_open(&s), aza_json_key(&s, "id"), aza_json_put_str(&s, one->id), aza_json_key(&s, "type"), aza_json_put_str(&s, one->type), aza_json_key(&s, "messages"), aza_json_put_raw(&s, one->messages);
    aza_json_key(&s, "to"), put_shares(&s, &one->to), aza_json_close(&s);
  }
  aza_json_close_list(&s), aza_json_close(&s);
}

// ---- reading

typedef struct { Machine *m; AzaStr key, other; void *out; bool found; } Look;
typedef struct { AzaStr v; } OneText;

static AzaStr own_value(AzaTxn *t, AzaArena *arena, const char *key) { return aza_put_str(arena, aza_get(t, K_OWN, aza_str(key))); }

static bool read_all(AzaTxn *t, void *of) {
  Look *l = of;
  Machine *m = l->m;
  AzaArena arena = {0};
  AzaStr own = own_value(t, &arena, "keys"), private = own_value(t, &arena, "identity"), backup = own_value(t, &arena, "backup"), wanted = own_value(t, &arena, "wanted");
  if (own.at) l->found = own_from(aza_json_read(&arena, own, NULL), &m->own);
  static const char *const names[] = {"master", "self", "users"};
  const AzaJson *p = private.at ? aza_json_read(&arena, private, NULL) : NULL, *b = backup.at ? aza_json_read(&arena, backup, NULL) : NULL, *w = wanted.at ? aza_json_read(&arena, wanted, NULL) : NULL;
  for (int i = 0; i < 3; i++) if ((m->private.has[i] = take_key(p, names[i], m->private.pair[i].secret, 32))) aza_ed25519_public(m->private.pair[i].secret, m->private.pair[i].public);
  m->backup.has = take_key(b, "key", m->backup.key, 32), m->backup.version = kept(str_at(b, "version")), m->backup.told = kept(str_at(b, "told")), m->backup.on = is_at(b, "on");
  if (aza_json_is(w, AZA_LISTED)) AZA_EACH(one, w) AZA_PUSH(&m->wanted, ((Wanted){kept(str_at(one, "id")), kept(str_at(one, "name")), is_at(one, "sent")}));
  AzaWalk w1 = {0};
  for (bool on = aza_walk_from(&w1, t, K_TRACKED, AZA_NONE); on; on = aza_walk_on(&w1)) {
    Tracked *one = AZA_NEW(Tracked);
    one->dirty = aza_same(aza_walk_value(&w1), S("1")), one->at = one->dirty ? ++m->looks : 0;
    map_put(&m->tracked, aza_walk_key(&w1), one);
  }
  aza_walk_done(&w1);
  aza_arena_free(&arena);
  return aza_txn_good(t);
}

Device *device_read(AzaStr user, AzaStr id, const AzaJson *keys);         // machine.c
Identity *identity_read(AzaStr user, const AzaJson *master, const AzaJson *self, const AzaJson *users);

static bool read_devices(AzaTxn *t, void *of) {
  Look *l = of;
  Person *p = l->out;
  AzaKey under = two(l->key, AZA_NONE);
  AzaWalk w = {0};
  for (bool on = aza_walk_from(&w, t, K_DEVICES, aza_key(&under)); on && aza_starts(aza_walk_key(&w), aza_key(&under)); on = aza_walk_on(&w)) {
    AzaArena arena = {0};
    const AzaJson *v = aza_json_read(&arena, aza_walk_value(&w), NULL);
    Device *d = device_read(l->key, aza_from(aza_walk_key(&w), under.length), aza_json_get(v, "keys"));
    if (d) d->trust = (Trust)uint_at(v, "trust"), d->told_none = is_at(v, "told"), d->wedging = (uint32_t)uint_at(v, "wedging"), map_put(&p->devices, d->id, d);
    aza_arena_free(&arena);
  }
  aza_walk_done(&w);
  AzaArena arena = {0};
  AzaStr identity = aza_get(t, K_IDENTITIES, l->key);
  if (identity.at) {
    const AzaJson *v = aza_json_read(&arena, identity, NULL);
    Identity *i = p->identity = identity_read(l->key, aza_json_get(v, "master"), aza_json_get(v, "self"), aza_json_get(v, "users"));
    if (i) take_key(v, "pinned", i->pinned, 32), i->was_verified = is_at(v, "was"), i->own = (OwnState)uint_at(v, "own");
  }
  aza_arena_free(&arena);
  return aza_txn_good(t);
}
void store_person(Machine *m, AzaStr user, Person *p) { aza_keep_read(m->store, read_devices, &(Look){.m = m, .key = user, .out = p}, NULL); }

static int by_use(const void *a, const void *b) {
  const Session2 *x = *(Session2 *const *)a, *y = *(Session2 *const *)b;
  return x->used != y->used ? (x->used > y->used) - (x->used < y->used) : aza_compare(x->id, y->id);
}
static bool read_sessions(AzaTxn *t, void *of) {
  Look *l = of;
  Sessions *all = l->out;
  size_t first = all->count;
  AzaWalk w = {0};
  for (bool on = aza_walk_from(&w, t, K_SESSIONS, l->key); on && aza_starts(aza_walk_key(&w), l->key); on = aza_walk_on(&w)) {
    AzaStr v = aza_walk_value(&w);
    Session2 *s = AZA_NEW(Session2);
    if (v.length < 16 || !olm_unpack(aza_from(v, 16), &s->s)) { free(s); continue; }
    s->id = kept(aza_from(aza_walk_key(&w), 32)), s->created = aza_le64(v.at), s->used = aza_le64(v.at + 8), memcpy(s->peer, l->key.at, 32);
    AZA_PUSH(all, s);
  }
  aza_walk_done(&w);
  if (all->count - first > 1) qsort(all->items + first, all->count - first, sizeof *all->items, by_use);
  return aza_txn_good(t);
}
void store_sessions(Machine *m, AzaStr peer, Sessions *out) { aza_keep_read(m->store, read_sessions, &(Look){.m = m, .key = peer, .out = out}, NULL); }

static Group *group_from(AzaStr room, AzaStr id, AzaStr sender, bool backed, AzaStr about, AzaStr v) {
  AzaArena arena = {0};
  Group *g = AZA_NEW(Group);
  const AzaJson *a = aza_json_read(&arena, about, NULL);
  if (!group_in(&g->in, v) || sender.length != 32) { free(g), g = NULL; }
  else {
    g->room = kept(room), g->id = kept(id), g->backed = backed, memcpy(g->sender, sender.at, 32);
    g->has_claimed = take_key(a, "claimed", g->claimed, 32), g->imported = is_at(a, "imported"), g->shared_history = is_at(a, "history"), g->from = (From)uint_at(a, "from"), g->not_theirs = is_at(a, "notTheirs");
    g->user = kept(str_at(a, "user")), g->device = kept(str_at(a, "device"));
  }
  aza_arena_free(&arena);
  return g;
}
typedef struct { AZA_LIST(Group *) all; AzaStr sender; int64_t limit; AzaStr room, id; } Groups2;
static void one_group(AzaTxn *t, Groups2 *w, AzaStr key) {
  AzaStr id = key, room = aza_split(&id, AZA_STR("\0")), v = aza_get(t, K_GROUPS, key);
  if (v.length < 37 || v.length - 37 < aza_le32(v.at + 33)) return;
  AzaStr rest = aza_from(v, 37);
  uint32_t about = aza_le32(v.at + 33);
  Group *g = group_from(room, id, aza_upto(v, 32), v.at[32], aza_upto(rest, about), aza_from(rest, about));
  if (g) AZA_PUSH(&w->all, g);
}
static bool read_groups(AzaTxn *t, void *of) {
  Groups2 *w = of;
  if (w->room.at) { AzaKey k = two(w->room, w->id); return one_group(t, w, aza_key(&k)), aza_txn_good(t); }
  AzaWalk by = {0};
  int table = w->sender.at ? K_SENDERS : K_UNBACKED;
  for (bool on = aza_walk_from(&by, t, table, w->sender); on && aza_starts(aza_walk_key(&by), w->sender) && (w->sender.at || (int64_t)w->all.count < w->limit); on = aza_walk_on(&by)) one_group(t, w, aza_from(aza_walk_key(&by), w->sender.length));
  aza_walk_done(&by);
  return aza_txn_good(t);
}
Group *store_group(Machine *m, AzaStr room, AzaStr id) {
  Groups2 w = {.room = room, .id = id};
  aza_keep_read(m->store, read_groups, &w, NULL);
  Group *g = w.all.count ? w.all.items[0] : NULL;
  free(w.all.items);
  return g;
}
Group **store_groups(Machine *m, const uint8_t *sender, size_t limit, size_t *count) {  // of one device, or of those not backed up; from malloc
  Groups2 w = {.sender = sender ? aza_bytes(sender, 32) : AZA_NONE, .limit = (int64_t)limit};
  aza_keep_read(m->store, read_groups, &w, NULL);
  *count = w.all.count;
  return w.all.items;
}

static bool read_room(AzaTxn *t, void *of) {
  Look *l = of;
  AzaArena arena = {0};
  AzaStr v = aza_put_str(&arena, aza_get(t, K_ROOMS, l->key)), s = aza_put_str(&arena, aza_get(t, K_SHARES, l->key));
  const AzaJson *a = v.at ? aza_json_read(&arena, v, NULL) : NULL, *b = s.at ? aza_json_read(&arena, s, NULL) : NULL, *sharing = aza_json_get(b, "sharing");
  Outbound *r = AZA_NEW(Outbound);
  if (take_key(a, "ratchet", r->out.ratchet.bytes, 128) && take_key(a, "signer", r->out.signer.secret, 32)) {
    aza_ed25519_public(r->out.signer.secret, r->out.signer.public);
    r->room = kept(l->key), r->id = kept(str_at(a, "id")), r->out.ratchet.index = (uint32_t)uint_at(a, "index"), r->made = uint_at(a, "made"), r->count = uint_at(a, "count"), r->period_ms = uint_at(a, "periodMs"), r->period = uint_at(a, "period");
    r->over = is_at(a, "over"), r->shared_history = is_at(a, "history"), r->visibility = kept(str_at(a, "visibility"));
    take_shares(aza_json_get(b, "shares"), &r->shares);
    if (aza_json_is(sharing, AZA_LISTED)) AZA_EACH(one, sharing) {
      Sharing *n = AZA_NEW(Sharing);
      n->id = kept(str_at(one, "id")), n->type = kept(str_at(one, "type")), n->messages = kept(json_text(&arena, aza_json_get(one, "messages")));
      take_shares(aza_json_get(one, "to"), &n->to);
      AZA_PUSH(&r->sharing, n);
    }
    *(Outbound **)l->out = r;
  } else free(r);
  aza_arena_free(&arena);
  return aza_txn_good(t);
}
Outbound *store_room(Machine *m, AzaStr room) {
  Outbound *r = NULL;
  aza_keep_read(m->store, read_room, &(Look){.m = m, .key = room, .out = &r}, NULL);
  return r;
}

static bool read_withheld(AzaTxn *t, void *of) {
  Look *l = of;
  AzaKey k = two(l->key, l->other);
  *(AzaStr *)l->out = aza_put_str((AzaArena *)(void *)l->m, aza_get(t, K_WITHHELD, aza_key(&k)));
  return aza_txn_good(t);
}
AzaStr store_withheld(Machine *m, AzaArena *arena, AzaStr room, AzaStr id) {
  AzaStr code = AZA_NONE;
  aza_keep_read(m->store, read_withheld, &(Look){.m = (Machine *)(void *)arena, .key = room, .other = id, .out = &code}, NULL);
  return code;
}
static bool read_seen(AzaTxn *t, void *of) { Look *l = of; l->found = aza_has(t, K_SEEN, l->key); return aza_txn_good(t); }
bool store_seen(Machine *m, AzaStr hash) {
  Look l = {.key = hash};
  aza_keep_read(m->store, read_seen, &l, NULL);
  return l.found || map_has(&m->dirty.seen, hash);
}
typedef struct { uint64_t all, backed; } Counts;
static bool read_counts(AzaTxn *t, void *of) {
  Counts *c = of;
  AzaStr all = aza_get(t, K_OWN, S("groups"));
  c->all = c->backed = all.length == 8 ? aza_le64(all.at) : 0;
  AzaWalk w = {0};
  for (bool on = aza_walk_from(&w, t, K_UNBACKED, AZA_NONE); on && c->backed; on = aza_walk_on(&w)) c->backed--;
  aza_walk_done(&w);
  return aza_txn_good(t);
}
void machine_backup_count(Machine *m, uint64_t *all, uint64_t *backed) {
  Counts c = {0};
  aza_keep_read(m->store, read_counts, &c, NULL);
  *all = c.all, *backed = c.backed;
}

// ---- writing

static void put_own(AzaTxn *t, const char *key, AzaBuf *b) {
  aza_set(t, K_OWN, aza_str(key), aza_all(b));
  if (b->at) aza_wipe(b->at, b->length);
  aza_clear(b);
}

static void group_put(AzaTxn *t, AzaStr room, AzaStr id, AzaStr sender, bool backed, AzaStr about, AzaStr v) {
  AzaKey k = two(room, id), by = {0};
  AzaBuf b = {0};
  char head[5] = {(char)backed};
  aza_put_le32(head + 1, (uint32_t)about.length);
  if (!aza_has(t, K_GROUPS, aza_key(&k))) {
    AzaStr all = aza_get(t, K_OWN, S("groups"));
    char n[8];
    aza_put_le64(n, (all.length == 8 ? aza_le64(all.at) : 0) + 1), aza_set(t, K_OWN, S("groups"), aza_bytes(n, 8));
  }
  aza_add(&b, sender), aza_add(&b, aza_bytes(head, 5)), aza_add(&b, about), aza_add(&b, v);
  aza_set(t, K_GROUPS, aza_key(&k), aza_all(&b)), aza_wipe(b.at, b.length), aza_free(&b);
  aza_key_str(&by, sender), aza_key_str(&by, aza_key(&k));
  if (!aza_has(t, K_SENDERS, aza_key(&by))) aza_set(t, K_SENDERS, aza_key(&by), S(""));
  if (backed) aza_unset(t, K_UNBACKED, aza_key(&k)); else aza_set(t, K_UNBACKED, aza_key(&k), S(""));
}
static void session_put(AzaTxn *t, AzaStr peer, AzaStr id, uint64_t created, uint64_t used, AzaStr v) {
  AzaKey k = {0};
  AzaBuf b = {0};
  char when[16];
  aza_put_le64(when, created), aza_put_le64(when + 8, used), aza_add(&b, aza_bytes(when, 16)), aza_add(&b, v);
  aza_key_str(&k, peer), aza_key_str(&k, id);
  aza_set(t, K_SESSIONS, aza_key(&k), aza_all(&b)), aza_wipe(b.at, b.length), aza_free(&b);
}

static bool write_all(AzaTxn *t, void *of) {
  Machine *m = of;
  AzaBuf b = {0}, more = {0};
  if (m->dirty.own) own_json(&b, &m->own), put_own(t, "keys", &b);
  if (m->dirty.private) {
    AzaJsonOut o = {.buf = &b};
    static const char *const names[] = {"master", "self", "users"};
    aza_json_open(&o);
    for (int i = 0; i < 3; i++) if (m->private.has[i]) put_key(&o, names[i], m->private.pair[i].secret, 32);
    aza_json_close(&o), put_own(t, "identity", &b);
  }
  if (m->dirty.backup) {
    AzaJsonOut o = {.buf = &b};
    aza_json_open(&o);
    if (m->backup.has) put_key(&o, "key", m->backup.key, 32);
    aza_json_key(&o, "version"), aza_json_put_str(&o, m->backup.version), aza_json_key(&o, "told"), aza_json_put_str(&o, m->backup.told), put_bool(&o, "on", m->backup.on), aza_json_close(&o);
    put_own(t, "backup", &b);
  }
  if (m->dirty.wanted) {
    AzaJsonOut o = {.buf = &b};
    aza_json_open_list(&o);
    for (size_t i = 0; i < m->wanted.count; i++)
      aza_json_open(&o), aza_json_key(&o, "id"), aza_json_put_str(&o, m->wanted.items[i].id), aza_json_key(&o, "name"), aza_json_put_str(&o, m->wanted.items[i].name), put_bool(&o, "sent", m->wanted.items[i].sent), aza_json_close(&o);
    aza_json_close_list(&o), put_own(t, "wanted", &b);
  }
  MAP_EACH(k, &m->dirty.devices) {
    AzaStr id = k->key, user = aza_split(&id, S("|"));
    const Person *p = map_get(&m->people, user);
    const Device *d = p ? map_get(&p->devices, id) : NULL;
    AzaKey at = two(user, id);
    if (!d) { aza_unset(t, K_DEVICES, aza_key(&at)); continue; }
    device_json(&b, d), aza_set(t, K_DEVICES, aza_key(&at), aza_all(&b)), aza_clear(&b);
  }
  MAP_EACH(k, &m->dirty.identities) {
    const Person *p = map_get(&m->people, k->key);
    if (p && p->identity) identity_json(&b, p->identity), aza_set(t, K_IDENTITIES, k->key, aza_all(&b)), aza_clear(&b);
  }
  MAP_EACH(k, &m->dirty.tracked) {
    const Tracked *one = map_get(&m->tracked, k->key);
    if (one) aza_set(t, K_TRACKED, k->key, one->dirty ? S("1") : S("0"));
  }
  MAP_EACH(k, &m->dirty.sessions) {
    const Session2 *s = k->value;
    olm_pack(&b, &s->s);
    session_put(t, aza_bytes(s->peer, 32), s->id, s->created, s->used, aza_all(&b));
    aza_wipe(b.at, b.length), aza_clear(&b);
  }
  MAP_EACH(k, &m->dirty.groups) {
    const Group *g = map_get(&m->groups, k->key);
    if (!g) continue;
    uint8_t v[GROUP_EXPORT];
    group_export(&g->in.first, g->in.signer, v), group_json(&b, g);
    group_put(t, g->room, g->id, aza_bytes(g->sender, 32), g->backed, aza_all(&b), aza_bytes(v, sizeof v));
    aza_clear(&b), aza_wipe(v, sizeof v);
  }
  MAP_EACH(k, &m->dirty.rooms) {
    Outbound *r = map_get(&m->rooms, k->key);
    if (!r) continue;
    outbound_json(&b, &more, r);
    aza_set(t, K_ROOMS, k->key, aza_all(&b));
    if (r->shares_changed) aza_set(t, K_SHARES, k->key, aza_all(&more));
    r->shares_changed = false;
    aza_wipe(b.at, b.length), aza_clear(&b), aza_clear(&more);
  }
  MAP_EACH(k, &m->dirty.withheld) {
    AzaStr id = k->key, room = aza_split(&id, S("|"));
    AzaKey at = two(room, id);
    aza_set(t, K_WITHHELD, aza_key(&at), aza_str(k->value));
  }
  MAP_EACH(k, &m->dirty.seen) aza_set(t, K_SEEN, k->key, S(""));
  aza_free(&b), aza_free(&more);
  return aza_txn_good(t);
}

static void write_done(Machine *m) {
  m->dirty.own = m->dirty.private = m->dirty.backup = m->dirty.wanted = false;
  Map *all[] = {&m->dirty.devices, &m->dirty.identities, &m->dirty.groups, &m->dirty.sessions, &m->dirty.rooms, &m->dirty.tracked, &m->dirty.seen};
  for (size_t i = 0; i < sizeof all / sizeof *all; i++) map_free(all[i], NULL);
  map_free(&m->dirty.withheld, free);
}
void machine_save(Machine *m) {
  bool any = m->dirty.own || m->dirty.private || m->dirty.backup || m->dirty.wanted || m->dirty.devices.count || m->dirty.identities.count || m->dirty.groups.count || m->dirty.sessions.count || m->dirty.rooms.count ||
             m->dirty.tracked.count || m->dirty.seen.count || m->dirty.withheld.count;
  if (!any) return;
  AzaError error = {0};
  // Not stored, it stays to be: the next that is takes it along.
  if (m->ours && !aza_keep_write(m->store, write_all, m, &error)) { aza_log("the keys weren't stored: %s", error.message); return; }
  write_done(m);
}

static bool reset_backed(AzaTxn *t, void *of) {
  (void)of;
  AzaWalk w = {0};
  AzaBuf v = {0};
  for (bool on = aza_walk_from(&w, t, K_GROUPS, AZA_NONE); on; on = aza_walk_on(&w)) {
    aza_clear(&v), aza_add(&v, aza_walk_value(&w));
    if (v.length < 37 || !v.at[32]) continue;
    AzaKey k = {0};
    v.at[32] = 0, aza_key_str(&k, aza_walk_key(&w));
    aza_set(t, K_GROUPS, aza_key(&k), aza_all(&v)), aza_set(t, K_UNBACKED, aza_key(&k), S(""));
  }
  aza_walk_done(&w), aza_wipe(v.at, v.length), aza_free(&v);
  return aza_txn_good(t);
}

// ---- as the app before this one kept them (SQLCipher: keys.db). Goes when nobody has that file any more

typedef struct { OldFile *f; AzaTxn *t; } Before;
#define TAKE(name, least, ...) static bool name(void *of, int64_t id, const OldValue *v, int count) { AzaTxn *t = ((Before *)of)->t; (void)id; if (count >= least) { __VA_ARGS__; } return aza_txn_good(t); }
TAKE(old_own, 2, aza_set(t, K_OWN, v[0].s, v[1].s))
TAKE(old_devices, 3, AzaKey k = two(v[0].s, v[1].s); aza_set(t, K_DEVICES, aza_key(&k), v[2].s))
TAKE(old_identities, 2, aza_set(t, K_IDENTITIES, v[0].s, v[1].s))
TAKE(old_tracked, 2, aza_set(t, K_TRACKED, v[0].s, v[1].n ? S("1") : S("0")))
TAKE(old_sessions, 5, session_put(t, v[1].s, v[0].s, (uint64_t)v[2].n, (uint64_t)v[3].n, v[4].s))
TAKE(old_groups, 6, group_put(t, v[0].s, v[1].s, v[2].s, v[3].n, v[4].s, v[5].s))
TAKE(old_rooms, 3, aza_set(t, K_ROOMS, v[0].s, v[1].s); aza_set(t, K_SHARES, v[0].s, v[2].s))
TAKE(old_withheld, 3, AzaKey k = two(v[0].s, v[1].s); aza_set(t, K_WITHHELD, aza_key(&k), v[2].s))
TAKE(old_seen, 1, aza_set(t, K_SEEN, v[0].s, S("")))
static bool take_before(AzaTxn *t, void *of) {
  Before *b = of;
  b->t = t;
  if (aza_has(t, K_OWN, S("keys"))) return true;              // it was, and only the file is still there
  static const struct { const char *table; bool (*row)(void *of, int64_t id, const OldValue *v, int count); } all[] = {{"own", old_own}, {"devices", old_devices}, {"identities", old_identities},
    {"tracked", old_tracked}, {"sessions", old_sessions}, {"groups", old_groups}, {"rooms", old_rooms}, {"withheld", old_withheld}, {"seen", old_seen}};
  for (size_t i = 0; i < sizeof all / sizeof *all; i++) if (!old_each(b->f, all[i].table, all[i].row, b)) return aza_fail(aza_txn_error(t), AZA_MALFORMED, "the keys of the app before this one don't read: %s", all[i].table);
  return aza_txn_good(t);
}
static bool import_keys(Machine *m, AzaArena *arena, const char *folder, const uint8_t key[static 32], AzaError *error) {
  AzaStr path = CAT(arena, aza_str(folder), S("/keys.db"));
  if (!aza_disk_exists(path.at)) return true;
  Before b = {.f = old_open(path.at, key, error)};
  bool good = b.f && aza_keep_write_durable(m->store, take_before, &b, error);
  old_close(b.f);
  static const char *const ends[] = {"", "-wal", "-shm"};
  for (int i = 0; good && i < 3; i++) unlink(CAT(arena, path, aza_str(ends[i])).at);
  return good;
}
void store_none_backed(Machine *m) { if (m->ours) aza_keep_write(m->store, reset_backed, NULL, NULL); }

bool store_open(Machine *m, const char *folder, const uint8_t key[static 32], bool *found, Problem *p) {
  AzaArena arena = {0};
  AzaError error = {0};
  Look l = {.m = m};
  m->store = aza_keep_open(&(AzaKeepOptions){.path = CAT(&arena, aza_str(folder), S("/keys.keep")).at, .key = key, .cache = 1024}, &error);
  bool good = (m->store && import_keys(m, &arena, folder, key, &error) && aza_keep_read(m->store, read_all, &l, &error)) || problem_of(p, &error);
  *found = l.found;
  aza_arena_free(&arena);
  return good;
}
