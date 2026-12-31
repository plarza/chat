// What a device keeps of its keys: a store of its own, encrypted as the account's is. A few tables of values, each JSON; the ratchets as olm.h packs
// them. Things are read when they're first asked for, and what changed is written together.

#include <stdlib.h>

#include "../.deps/protocol/c/crypto/curve25519.h"
#include "base64.h"
#include "machine.h"
#ifndef STORE_KEY                                              // in a browser it would lie beside the store: there it has none (web/shim)
#define STORE_KEY(key) (key)
#endif

static const char *const STEPS[] = {
  "CREATE TABLE own (k TEXT PRIMARY KEY, v BLOB NOT NULL) STRICT, WITHOUT ROWID;"
  "CREATE TABLE devices (user TEXT NOT NULL, id TEXT NOT NULL, v TEXT NOT NULL, PRIMARY KEY (user, id)) STRICT, WITHOUT ROWID;"
  "CREATE TABLE identities (user TEXT PRIMARY KEY, v TEXT NOT NULL) STRICT, WITHOUT ROWID;"
  "CREATE TABLE tracked (user TEXT PRIMARY KEY, dirty INTEGER NOT NULL) STRICT, WITHOUT ROWID;"
  "CREATE TABLE sessions (id TEXT PRIMARY KEY, peer BLOB NOT NULL, created INTEGER NOT NULL, used INTEGER NOT NULL, v BLOB NOT NULL) STRICT, WITHOUT ROWID;"
  "CREATE INDEX sessions_peer ON sessions (peer);"
  "CREATE TABLE groups (room TEXT NOT NULL, id TEXT NOT NULL, sender BLOB NOT NULL, backed INTEGER NOT NULL, about TEXT NOT NULL, v BLOB NOT NULL, PRIMARY KEY (room, id)) STRICT, WITHOUT ROWID;"
  "CREATE INDEX groups_sender ON groups (sender);"
  "CREATE INDEX groups_unbacked ON groups (backed) WHERE backed = 0;"
  "CREATE TABLE rooms (room TEXT PRIMARY KEY, v TEXT NOT NULL, shares TEXT NOT NULL) STRICT, WITHOUT ROWID;"
  "CREATE TABLE withheld (room TEXT NOT NULL, id TEXT NOT NULL, code TEXT NOT NULL, PRIMARY KEY (room, id)) STRICT, WITHOUT ROWID;"
  "CREATE TABLE seen (h BLOB PRIMARY KEY) STRICT, WITHOUT ROWID;"};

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

static AzaStr own_value(AzaDb *db, AzaArena *arena, const char *key) { return aza_one_str(db, arena, "SELECT v FROM own WHERE k = ?1", "t", key); }

static bool read_all(AzaDb *db, void *of) {
  Look *l = of;
  Machine *m = l->m;
  AzaArena arena = {0};
  AzaStr own = own_value(db, &arena, "keys"), private = own_value(db, &arena, "identity"), backup = own_value(db, &arena, "backup"), wanted = own_value(db, &arena, "wanted");
  if (own.at) l->found = own_from(aza_json_read(&arena, own, NULL), &m->own);
  static const char *const names[] = {"master", "self", "users"};
  const AzaJson *p = private.at ? aza_json_read(&arena, private, NULL) : NULL, *b = backup.at ? aza_json_read(&arena, backup, NULL) : NULL, *w = wanted.at ? aza_json_read(&arena, wanted, NULL) : NULL;
  for (int i = 0; i < 3; i++) if ((m->private.has[i] = take_key(p, names[i], m->private.pair[i].secret, 32))) aza_ed25519_public(m->private.pair[i].secret, m->private.pair[i].public);
  m->backup.has = take_key(b, "key", m->backup.key, 32), m->backup.version = kept(str_at(b, "version")), m->backup.told = kept(str_at(b, "told")), m->backup.on = is_at(b, "on");
  if (aza_json_is(w, AZA_LISTED)) AZA_EACH(one, w) AZA_PUSH(&m->wanted, ((Wanted){kept(str_at(one, "id")), kept(str_at(one, "name")), is_at(one, "sent")}));
  AzaQuery *q = aza_query(db, "SELECT user, dirty FROM tracked", "");
  while (aza_next(q)) {
    Tracked *t = AZA_NEW(Tracked);
    t->dirty = aza_col_int(q, 1), t->at = t->dirty ? ++m->looks : 0;
    map_put(&m->tracked, aza_col_str(q, 0), t);
  }
  aza_arena_free(&arena);
  return aza_db_good(db);
}

Device *device_read(AzaStr user, AzaStr id, const AzaJson *keys);         // machine.c
Identity *identity_read(AzaStr user, const AzaJson *master, const AzaJson *self, const AzaJson *users);

static bool read_devices(AzaDb *db, void *of) {
  Look *l = of;
  Person *p = l->out;
  AzaQuery *q = aza_query(db, "SELECT id, v FROM devices WHERE user = ?1", "s", l->key);
  while (aza_next(q)) {
    AzaArena arena = {0};
    const AzaJson *v = aza_json_read(&arena, aza_col_str(q, 1), NULL);
    Device *d = device_read(l->key, aza_col_str(q, 0), aza_json_get(v, "keys"));
    if (d) d->trust = (Trust)uint_at(v, "trust"), d->told_none = is_at(v, "told"), d->wedging = (uint32_t)uint_at(v, "wedging"), map_put(&p->devices, d->id, d);
    aza_arena_free(&arena);
  }
  AzaArena arena = {0};
  AzaStr identity = aza_one_str(db, &arena, "SELECT v FROM identities WHERE user = ?1", "s", l->key);
  if (identity.at) {
    const AzaJson *v = aza_json_read(&arena, identity, NULL);
    Identity *i = p->identity = identity_read(l->key, aza_json_get(v, "master"), aza_json_get(v, "self"), aza_json_get(v, "users"));
    if (i) take_key(v, "pinned", i->pinned, 32), i->was_verified = is_at(v, "was"), i->own = (OwnState)uint_at(v, "own");
  }
  aza_arena_free(&arena);
  return aza_db_good(db);
}
void store_person(Machine *m, AzaStr user, Person *p) { aza_read(m->store, NULL, read_devices, &(Look){.m = m, .key = user, .out = p}, NULL); }

static bool read_sessions(AzaDb *db, void *of) {
  Look *l = of;
  Sessions *all = l->out;
  AzaQuery *q = aza_query(db, "SELECT id, created, used, v FROM sessions WHERE peer = ?1 ORDER BY used, id", "b", l->key);
  while (aza_next(q)) {
    Session2 *s = AZA_NEW(Session2);
    if (!olm_unpack(aza_col_str(q, 3), &s->s)) { free(s); continue; }
    s->id = kept(aza_col_str(q, 0)), s->created = (uint64_t)aza_col_int(q, 1), s->used = (uint64_t)aza_col_int(q, 2), memcpy(s->peer, l->key.at, 32);
    AZA_PUSH(all, s);
  }
  return aza_db_good(db);
}
void store_sessions(Machine *m, AzaStr peer, Sessions *out) { aza_read(m->store, NULL, read_sessions, &(Look){.m = m, .key = peer, .out = out}, NULL); }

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
static bool read_groups(AzaDb *db, void *of) {
  Groups2 *w = of;
#define COLUMNS "SELECT room, id, sender, backed, about, v FROM groups WHERE "
  AzaQuery *q = w->room.at ? aza_query(db, COLUMNS "room = ?1 AND id = ?2", "ss", w->room, w->id) : w->sender.at ? aza_query(db, COLUMNS "sender = ?1", "b", w->sender) : aza_query(db, COLUMNS "backed = 0 LIMIT ?1", "i", w->limit);
  while (aza_next(q)) {
    Group *g = group_from(aza_col_str(q, 0), aza_col_str(q, 1), aza_col_str(q, 2), aza_col_int(q, 3), aza_col_str(q, 4), aza_col_str(q, 5));
    if (g) AZA_PUSH(&w->all, g);
  }
  return aza_db_good(db);
}
Group *store_group(Machine *m, AzaStr room, AzaStr id) {
  Groups2 w = {.room = room, .id = id};
  aza_read(m->store, NULL, read_groups, &w, NULL);
  Group *g = w.all.count ? w.all.items[0] : NULL;
  free(w.all.items);
  return g;
}
Group **store_groups(Machine *m, const uint8_t *sender, size_t limit, size_t *count) {  // of one device, or of those not backed up; from malloc
  Groups2 w = {.sender = sender ? aza_bytes(sender, 32) : AZA_NONE, .limit = (int64_t)limit};
  aza_read(m->store, NULL, read_groups, &w, NULL);
  *count = w.all.count;
  return w.all.items;
}

static bool read_room(AzaDb *db, void *of) {
  Look *l = of;
  AzaArena arena = {0};
  AzaStr v = aza_one_str(db, &arena, "SELECT v FROM rooms WHERE room = ?1", "s", l->key), s = aza_one_str(db, &arena, "SELECT shares FROM rooms WHERE room = ?1", "s", l->key);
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
  return aza_db_good(db);
}
Outbound *store_room(Machine *m, AzaStr room) {
  Outbound *r = NULL;
  aza_read(m->store, NULL, read_room, &(Look){.m = m, .key = room, .out = &r}, NULL);
  return r;
}

static bool read_withheld(AzaDb *db, void *of) {
  Look *l = of;
  *(AzaStr *)l->out = aza_one_str(db, (AzaArena *)(void *)l->m, "SELECT code FROM withheld WHERE room = ?1 AND id = ?2", "ss", l->key, l->other);
  return aza_db_good(db);
}
AzaStr store_withheld(Machine *m, AzaArena *arena, AzaStr room, AzaStr id) {
  AzaStr code = AZA_NONE;
  aza_read(m->store, NULL, read_withheld, &(Look){.m = (Machine *)(void *)arena, .key = room, .other = id, .out = &code}, NULL);
  return code;
}
static bool read_seen(AzaDb *db, void *of) { Look *l = of; l->found = aza_one_int(db, 0, "SELECT 1 FROM seen WHERE h = ?1", "b", l->key); return aza_db_good(db); }
bool store_seen(Machine *m, AzaStr hash) {
  Look l = {.key = hash};
  aza_read(m->store, NULL, read_seen, &l, NULL);
  return l.found || map_has(&m->dirty.seen, hash);
}
typedef struct { uint64_t all, backed; } Counts;
static bool read_counts(AzaDb *db, void *of) {
  Counts *c = of;
  c->all = (uint64_t)aza_one_int(db, 0, "SELECT count(*) FROM groups", ""), c->backed = c->all - (uint64_t)aza_one_int(db, 0, "SELECT count(*) FROM groups WHERE backed = 0", "");
  return aza_db_good(db);
}
void machine_backup_count(Machine *m, uint64_t *all, uint64_t *backed) {
  Counts c = {0};
  aza_read(m->store, NULL, read_counts, &c, NULL);
  *all = c.all, *backed = c.backed;
}

// ---- writing

static void put_own(AzaDb *db, const char *key, AzaBuf *b) {
  aza_sql(db, "INSERT OR REPLACE INTO own (k, v) VALUES (?1, ?2)", "tb", key, aza_all(b));
  if (b->at) aza_wipe(b->at, b->length);
  aza_clear(b);
}

static bool write_all(AzaDb *db, void *of) {
  Machine *m = of;
  AzaBuf b = {0}, more = {0};
  if (m->dirty.own) own_json(&b, &m->own), put_own(db, "keys", &b);
  if (m->dirty.private) {
    AzaJsonOut o = {.buf = &b};
    static const char *const names[] = {"master", "self", "users"};
    aza_json_open(&o);
    for (int i = 0; i < 3; i++) if (m->private.has[i]) put_key(&o, names[i], m->private.pair[i].secret, 32);
    aza_json_close(&o), put_own(db, "identity", &b);
  }
  if (m->dirty.backup) {
    AzaJsonOut o = {.buf = &b};
    aza_json_open(&o);
    if (m->backup.has) put_key(&o, "key", m->backup.key, 32);
    aza_json_key(&o, "version"), aza_json_put_str(&o, m->backup.version), aza_json_key(&o, "told"), aza_json_put_str(&o, m->backup.told), put_bool(&o, "on", m->backup.on), aza_json_close(&o);
    put_own(db, "backup", &b);
  }
  if (m->dirty.wanted) {
    AzaJsonOut o = {.buf = &b};
    aza_json_open_list(&o);
    for (size_t i = 0; i < m->wanted.count; i++)
      aza_json_open(&o), aza_json_key(&o, "id"), aza_json_put_str(&o, m->wanted.items[i].id), aza_json_key(&o, "name"), aza_json_put_str(&o, m->wanted.items[i].name), put_bool(&o, "sent", m->wanted.items[i].sent), aza_json_close(&o);
    aza_json_close_list(&o), put_own(db, "wanted", &b);
  }
  MAP_EACH(k, &m->dirty.devices) {
    AzaStr id = k->key, user = aza_split(&id, S("|"));
    const Person *p = map_get(&m->people, user);
    const Device *d = p ? map_get(&p->devices, id) : NULL;
    if (!d) { aza_sql(db, "DELETE FROM devices WHERE user = ?1 AND id = ?2", "ss", user, id); continue; }
    device_json(&b, d), aza_sql(db, "INSERT OR REPLACE INTO devices (user, id, v) VALUES (?1, ?2, ?3)", "sss", user, id, aza_all(&b)), aza_clear(&b);
  }
  MAP_EACH(k, &m->dirty.identities) {
    const Person *p = map_get(&m->people, k->key);
    if (p && p->identity) identity_json(&b, p->identity), aza_sql(db, "INSERT OR REPLACE INTO identities (user, v) VALUES (?1, ?2)", "ss", k->key, aza_all(&b)), aza_clear(&b);
  }
  MAP_EACH(k, &m->dirty.tracked) {
    const Tracked *t = map_get(&m->tracked, k->key);
    if (t) aza_sql(db, "INSERT OR REPLACE INTO tracked (user, dirty) VALUES (?1, ?2)", "si", k->key, (int64_t)t->dirty);
  }
  MAP_EACH(k, &m->dirty.sessions) {
    const Session2 *s = k->value;
    olm_pack(&b, &s->s);
    aza_sql(db, "INSERT OR REPLACE INTO sessions (id, peer, created, used, v) VALUES (?1, ?2, ?3, ?4, ?5)", "sbiib", s->id, aza_bytes(s->peer, 32), (int64_t)s->created, (int64_t)s->used, aza_all(&b));
    aza_wipe(b.at, b.length), aza_clear(&b);
  }
  MAP_EACH(k, &m->dirty.groups) {
    const Group *g = map_get(&m->groups, k->key);
    if (!g) continue;
    uint8_t v[GROUP_EXPORT];
    group_export(&g->in.first, g->in.signer, v), group_json(&b, g);
    aza_sql(db, "INSERT OR REPLACE INTO groups (room, id, sender, backed, about, v) VALUES (?1, ?2, ?3, ?4, ?5, ?6)", "ssbisb", g->room, g->id, aza_bytes(g->sender, 32), (int64_t)g->backed, aza_all(&b), aza_bytes(v, sizeof v));
    aza_clear(&b), aza_wipe(v, sizeof v);
  }
  MAP_EACH(k, &m->dirty.rooms) {
    Outbound *r = map_get(&m->rooms, k->key);
    if (!r) continue;
    outbound_json(&b, &more, r);
    if (r->shares_changed) aza_sql(db, "INSERT OR REPLACE INTO rooms (room, v, shares) VALUES (?1, ?2, ?3)", "sss", k->key, aza_all(&b), aza_all(&more));
    else aza_sql(db, "UPDATE rooms SET v = ?2 WHERE room = ?1", "ss", k->key, aza_all(&b));
    r->shares_changed = false;
    aza_wipe(b.at, b.length), aza_clear(&b), aza_clear(&more);
  }
  MAP_EACH(k, &m->dirty.withheld) {
    AzaStr id = k->key, room = aza_split(&id, S("|"));
    aza_sql(db, "INSERT OR REPLACE INTO withheld (room, id, code) VALUES (?1, ?2, ?3)", "sst", room, id, (const char *)k->value);
  }
  MAP_EACH(k, &m->dirty.seen) aza_sql(db, "INSERT OR IGNORE INTO seen (h) VALUES (?1)", "b", k->key);
  aza_free(&b), aza_free(&more);
  return aza_db_good(db);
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
  if (m->ours && !aza_write(m->store, write_all, m, &error)) { aza_log("the keys weren't stored: %s", error.message); return; }
  write_done(m);
}

static bool reset_backed(AzaDb *db, void *of) { (void)of; aza_sql(db, "UPDATE groups SET backed = 0 WHERE backed = 1", ""); return aza_db_good(db); }
void store_none_backed(Machine *m) { if (m->ours) aza_write(m->store, reset_backed, NULL, NULL); }

bool store_open(Machine *m, const char *folder, const uint8_t key[static 32], bool *found, Problem *p) {
  AzaArena arena = {0};
  AzaStr path = folder ? CAT(&arena, aza_str(folder), S("/keys.db")) : AZA_NONE;  // none: in memory, for the tests
  m->store = aza_store_open(&(AzaStoreOptions){.path = path.at, .migrations = STEPS, .migration_count = sizeof STEPS / sizeof *STEPS, .key = folder ? STORE_KEY(key) : NULL, .writer_cache = 1024, .reader_cache = 1024});
  AzaError error = {0};
  Look l = {.m = m};
  bool good = (aza_store_ready(m->store, &error) && aza_read(m->store, NULL, read_all, &l, &error)) || problem_of(p, &error);
  *found = l.found;
  aza_arena_free(&arena);
  return good;
}
