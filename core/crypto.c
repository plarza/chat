// Encryption in the account's life: what the machine (machine.h) wants asked goes out, what comes for it goes in, and messages that waited for a key
// are opened when it's here, wherever they're stored: exactly those, nothing else is looked through. Then the account's identity, its key backup, and
// recovery: the secrets of both kept with the server under a key only the person has.
//
// The network is asked for the machine by one at a time (`busy`), so that answers find it as they left it.

#include <stdlib.h>

#include "../.deps/protocol/c/base/snap.h"
#include "../.deps/protocol/c/crypto/curve25519.h"
#include "base64.h"
#include "engine.h"
#include "pack.h"
#include "secrets.h"
#include "verify.h"

struct Crypto {
  Machine *m;
  bool busy, pumping, again;    // `again`: go round once more
  uint64_t keys;                // one more each time keys came, or who's trusted changed
  Map came;                     // "room|session" whose keys came with the sync that's being taken in
  AZA_LIST(Heard) heard;        // and what else did, for a call; from malloc
  bool settled;                 // the first sync and our own keys are done: whether this device is verified is known
  char *enabling;               // JSON
  struct { char *keys, *session; Outs after; AzaArena arena; bool browser, on; } reset;  // an identity that waits to be allowed
  char *flow;                   // the verification that's shown
};

static const char *const SECRETS[] = {"m.cross_signing.master", "m.cross_signing.self_signing", "m.cross_signing.user_signing", "m.megolm_backup.v1"};
#define KEYS "/_matrix/client/v3/room_keys/"

static void changed(Engine *e) { e->crypto->keys++, engine_news(e); }

bool crypto_open(Engine *e, bool again, Problem *p) {
  Machine *m = machine_open(e->folder, e->key, e->me, e->device, e->keys_lock >= 0, p);
  if (!m) return false;
  e->crypto = AZA_NEW(Crypto), e->crypto->m = m;
  // The server may have forgotten the device meanwhile and made it anew with the sign-in: its keys go up once more. The same ones twice are nothing
  // to it, and nobody could write to a device without.
  if (again) machine_upload_again(m);
  return true;
}
static void forget_reset(Crypto *c) { free(c->reset.keys), free(c->reset.session), free(c->reset.after.items), aza_arena_free(&c->reset.arena), memset(&c->reset, 0, sizeof c->reset); }
void crypto_close(Engine *e) {
  Crypto *c = e->crypto;
  if (!c) return;
  machine_close(c->m), map_free(&c->came, NULL), forget_reset(c), free(c->enabling), free(c->flow);
  for (size_t i = 0; i < c->heard.count; i++) free((char *)c->heard.items[i].json.at);
  free(c->heard.items), free(c), e->crypto = NULL;
}

// ---- messages

void crypto_decrypt(Engine *e, AzaStr room, Record *rec, AzaArena *arena) {
  if (aza_find(rec->raw, S("\"m.room.encrypted\"")) < 0) return;
  const AzaJson *v = aza_json_read(arena, rec->raw, NULL), *c = aza_json_get(v, "content");
  if (!text_is(str_at(v, "type"), "m.room.encrypted") || aza_json_get(aza_json_get(v, "unsigned"), "redacted_because")) return;
  Read read;
  machine_open_event(e->crypto->m, arena, room, v, &read);
  if (!read.clear.at) {
    // One that was opened before and kept without what was sealed stays as it is.
    if (!rec->clear.at) rec->cause = read.cause, rec->session = text_or(read.session, str_at(c, "session_id"));
    return;
  }
  rec->clear = read.clear, rec->shield = read.shield, rec->red = read.red, rec->cause = rec->session = AZA_NONE;
  // Read once, what was sealed is only weight: who sent it, with which key and to what it belongs stays.
  AzaBuf b = {0};
  AzaJsonOut o = {.buf = &b};
  aza_json_open(&o);
  AZA_EACH(one, c) if (!text_is(one->key, "ciphertext")) aza_json_key_str(&o, one->key), aza_json_put(&o, one);
  aza_json_close(&o);
  rec->raw = json_text(arena, json_with(arena, v, "content", aza_json_read(arena, aza_put_str(arena, aza_all(&b)), NULL)));
  aza_free(&b);
}

// Another look at one that's stored. False: nothing new.
static bool again_with(Engine *e, AzaStr room, const Event *was, AzaArena *arena, Record *rec) {
  *rec = was->rec;
  crypto_decrypt(e, room, rec, arena);
  return rec->clear.at || !text_same(rec->cause, was->rec.cause);
}

void crypto_retry(Engine *e, AzaStr room, const int64_t *seqs, size_t count) {
  Chat *c = chat_of(e, room);
  for (size_t i = 0; c && i < c->events.count; i++) {
    const Event *one = aza_snap_hold(c->events.items[i]);
    bool asked = false;
    for (size_t k = 0; k < count && !asked; k++) asked = seqs[k] == one->rec.seq;
    AzaArena arena = {0};
    Record rec;
    if (asked && again_with(e, room, one, &arena, &rec)) chat_replace(c, &rec, true);
    aza_arena_free(&arena), aza_snap_drop(one);
  }
}

// Keys came: what waited for them is opened, loaded or not.
static void keys_came(Engine *e, const Texts *sessions) {
  if (!sessions->count) return;
  AzaArena arena = {0};
  Keeps waiting = {0};
  AWAY(e) archive_waiting(e->store, &arena, sessions, &waiting, NULL);
  Map rooms = {0};
  for (size_t i = 0; i < waiting.count && !e->closed; i++) {
    AzaArena one = {0};
    Record rec;
    AzaStr room = waiting.items[i].room;
    Chat *c = chat_of(e, room);
    if (c && again_with(e, room, waiting.items[i].event, &one, &rec)) {
      if (!chat_replace(c, &rec, true)) {
        const Event *now = event_new(&rec);
        if (now) { AZA_PUSH(&c->unsaved, now); c->written++; }
      }
      map_put(&rooms, room, NULL);
    }
    aza_arena_free(&one);
  }
  if (rooms.count && !e->closed) {
    Texts list = {0};
    MAP_EACH(k, &rooms) AZA_PUSH(&list, k->key);
    engine_save(e, NULL, false, NULL), chats_changed(e, &list);
    free(list.items);
  }
  map_free(&rooms, NULL), keeps_free(&waiting), aza_arena_free(&arena);
}

// ---- with sync

bool crypto_sync(Engine *e, const AzaJson *to_device, const AzaJson *e2ee, Problem *p) {
  (void)p;
  Crypto *c = e->crypto;
  AzaArena arena = {0};
  News news = {0};
  const AzaJson *lists = aza_json_get(e2ee, "device_lists");
  Came came = {.to_device = aza_json_get(to_device, "events"), .changed = aza_json_get(lists, "changed"), .left = aza_json_get(lists, "left"), .counts = aza_json_get(e2ee, "device_one_time_keys_count"), .fallback = aza_json_get(e2ee, "device_unused_fallback_key_types")};
  machine_receive(c->m, &arena, &came, &news);
  for (size_t i = 0; i < news.sessions.count; i++) map_put(&c->came, news.sessions.items[i], NULL);
  for (size_t i = 0; i < news.heard.count; i++) AZA_PUSH(&c->heard, ((Heard){{aza_text(news.heard.items[i].json), news.heard.items[i].json.length}, news.heard.items[i].sealed}));
  if (news.heard.count) c->keys++;
  news_free(&news), aza_arena_free(&arena);
  return true;
}

static void flow_look(Engine *e);

void crypto_synced(Engine *e) {
  Crypto *c = e->crypto;
  Texts sessions = {0};
  AzaArena arena = {0};
  MAP_EACH(k, &c->came) AZA_PUSH(&sessions, aza_put_str(&arena, k->key));
  map_free(&c->came, NULL);
  static const char *const inside[] = {"m.room_key", "m.secret.", "m.key.verification.", "m.forwarded_room_key", "m.dummy", "m.room.encrypted", NULL};
  for (size_t i = 0; i < c->heard.count; i++) {
    const AzaJson *v = e->watched.count ? aza_json_read(&arena, c->heard.items[i].json, NULL) : NULL;
    bool ours = !v;
    for (int k = 0; inside[k] && !ours; k++) ours = aza_starts(text_or(str_at(v, "type"), S("")), aza_str(inside[k]));
    if (!ours) feeds_event(e, "toDevice", AZA_NONE, json_text(&arena, json_with(&arena, v, "encrypted", aza_json_read(&arena, c->heard.items[i].sealed ? S("true") : S("false"), NULL))));
    free((char *)c->heard.items[i].json.at);
  }
  c->heard.count = 0;
  flow_look(e), engine_news(e);
  keys_came(e, &sessions);
  free(sessions.items), aza_arena_free(&arena);
}

static Texts members_of(Engine *e, AzaStr room, AzaArena *arena, bool invited) {
  Texts out = {0};
  Chat *c = chat_of(e, room);
  if (c) MAP_EACH(k, &room_names(&c->rec)->by_user) {
    AzaStr is = ((Named *)k->value)->membership;
    if (text_is(is, "join") || (invited && text_is(is, "invite"))) AZA_PUSH(&out, aza_put_str(arena, k->key));
  }
  return out;
}
void crypto_track(Engine *e, AzaStr room) {
  AzaArena arena = {0};
  Texts all = members_of(e, room, &arena, true);
  machine_track(e->crypto->m, &all), machine_save(e->crypto->m);
  free(all.items), aza_arena_free(&arena);
}

// ---- out

static bool take_turn(Engine *e, Problem *p) {
  UNTIL(e, 1ull << 40, !e->crypto->busy);
  if (engine_over(e, p)) return false;
  return e->crypto->busy = true;
}
static void give_turn(Engine *e) { if (e->crypto) e->crypto->busy = false, engine_news(e); }

static bool send_one(Engine *e, AzaArena *arena, const Out *o, Problem *p) {
  const AzaJson *v;
  if (!ask(e, arena, o->method, o->path, o->body, &v, p)) return false;
  machine_sent(e->crypto->m, arena, o->kind, o->id, v);
  // Whether this device is verified, and what others there are, may have changed.
  if (o->kind == OUT_QUERY && aza_find(o->body, e->me) >= 0) changed(e);
  if (o->kind == OUT_SIGNATURES) e->crypto->again = true;  // counts once it's read back
  return true;
}
static bool send_all(Engine *e, bool queries_only, Problem *p) {  // with the turn to
  AzaArena arena = {0};
  Outs outs = {0};
  machine_outgoing(e->crypto->m, &arena, &outs);
  bool good = true;
  for (size_t i = 0; i < outs.count && good; i++) if (!queries_only || outs.items[i].kind == OUT_QUERY) good = send_one(e, &arena, &outs.items[i], p);
  free(outs.items), aza_arena_free(&arena);
  return good;
}
static bool send_now(Engine *e, Problem *p) {  // what the machine wants, before going on
  if (!take_turn(e, p)) return false;
  bool good = send_all(e, false, p);
  give_turn(e);
  return good;
}

static void pump(Engine *e, void *of) {
  (void)of;
  do {
    e->crypto->again = false;
    Problem p = {0};
    if (!send_now(e, &p) && !e->closed) {
      if (p.is == SIGNED_OUT) { problem_free(&p); break; }
      aza_log("an encryption request failed: %d %s", p.status, p.code);
      engine_rest(e, 2000), e->crypto->again = true;
    }
    problem_free(&p);
    if (!e->closed) flow_look(e);
  } while (!e->closed && !e->stopped && e->crypto->again);
  e->crypto->pumping = false, engine_news(e);
}
void crypto_pump(Engine *e) {
  if (e->stopped) return;
  if (e->crypto->pumping) { e->crypto->again = true; return; }
  e->crypto->pumping = true;
  engine_go(e, pump, NULL, NULL);
}

// Everyone's devices are known and have a session with this one.
static bool reach(Engine *e, AzaArena *arena, const Texts *users, Problem *p) {  // with the turn to
  Machine *m = e->crypto->m;
  machine_track(m, users), machine_save(m);
  if (!send_all(e, true, p)) return false;  // their devices first: sealed for those of yesterday, somebody would be left out
  Out claim;
  return !machine_claim(m, arena, users, &claim) || send_one(e, arena, &claim, p);
}

bool crypto_encrypt(Engine *e, AzaArena *arena, AzaStr room, AzaStr kind, AzaStr content, AzaStr *out, Problem *p) {
  if (!members_known(e, room, p) || !take_turn(e, p)) return false;
  Chat *c = chat_of(e, room);
  bool good = c || problem(p, INVALID, "Unknown room");
  if (good) {
    AzaStr visibility = text_or(str_at(room_state(&c->rec, arena, "m.room.history_visibility", S("")), "history_visibility"), S("shared"));
    const AzaJson *settings = room_state(&c->rec, arena, "m.room.encryption", S(""));
    Rules2 rules = {.visibility = aza_put_str(arena, visibility), .period_ms = 604800000, .period = 100};
    json_uint(aza_json_get(settings, "rotation_period_ms"), &rules.period_ms), json_uint(aza_json_get(settings, "rotation_period_msgs"), &rules.period);
    Texts users = members_of(e, room, arena, !text_is(visibility, "joined"));
    good = reach(e, arena, &users, p);
    Outs shares = {0};
    if (good) machine_share(e->crypto->m, arena, room, &users, &rules, &shares);
    if (shares.count) changed(e);
    for (size_t i = 0; i < shares.count && good; i++) good = send_one(e, arena, &shares.items[i], p);
    if (good) *out = machine_seal(e->crypto->m, arena, room, kind, aza_json_read(arena, content, NULL)), good = out->at || problem(p, CRYPTO, "This chat's key couldn't be made");
    free(shares.items), free(users.items);
  }
  give_turn(e);
  return good;
}

bool crypto_to_device(Engine *e, AzaStr kind, const AzaJson *messages, Problem *p) {
  if (!take_turn(e, p)) return false;
  AzaArena arena = {0};
  Texts users = {0};
  Outs outs = {0};
  AZA_EACH(u, messages) AZA_PUSH(&users, u->key);
  bool good = reach(e, &arena, &users, p);
  if (good) machine_seal_for(e->crypto->m, &arena, kind, messages, &outs);
  for (size_t i = 0; i < outs.count && good; i++) good = send_one(e, &arena, &outs.items[i], p);
  give_turn(e);
  free(users.items), free(outs.items), aza_arena_free(&arena);
  return good;
}

// What was sent to this device since the app last synced, and nothing else of it.
bool crypto_catch_up(Engine *e, Problem *p) {
  AzaArena arena = {0};
  AzaStr kept;
  AWAY(e) archive_meta(e->store, &arena, "sync", &kept, NULL);
  const AzaJson *was = kept.at ? unpack_json(&(Unpack){.rest = kept}, &arena) : NULL, *v = NULL;
  AzaStr since = str_at(was, "to_device_since");
  AzaStr body = json_of(&arena, "{\"conn_id\":\"notifications\",\"extensions\":{\"e2ee\":{\"enabled\":true},\"to_device\":{\"enabled\":true,\"limit\":256,\"since\":%s}},\"lists\":{}}", since);
  bool good = ask(e, &arena, "POST", S("/_matrix/client/unstable/org.matrix.simplified_msc3575/sync?timeout=0"), body, &v, p);
  const AzaJson *more = aza_json_get(v, "extensions"), *to = aza_json_get(more, "to_device");
  if (good) {
    crypto_sync(e, to, aza_json_get(more, "e2ee"), p), crypto_synced(e);
    AzaStr next = str_at(to, "next_batch");
    if (next.at && !e->closed) {
      free(e->sync.pos), free(e->sync.to_device);
      e->sync.pos = aza_text(str_at(was, "pos")), e->sync.to_device = aza_text(next), e->sync.count = 0, json_uint(aza_json_get(was, "list_count"), &e->sync.count);
      Batch *b = batch_new();
      sync_put(b, e);
      AWAY(e) archive_commit(e->store, b, false, NULL);
    }
  }
  aza_arena_free(&arena);
  return good;
}

// ---- the state the screens show

static void show(Engine *e) {
  Crypto *c = e->crypto;
  Machine *m = c->m;
  AzaArena arena = {0};
  const Identity *own = identity_of(m, m->me);
  const Device *me = device_of(m, m->me, m->device);
  const char *key = account_data(e, "m.secret_storage.default_key");
  bool all = m->private.has[0] && m->private.has[1] && m->private.has[2], others = false, set = key && str_at(aza_json_read(&arena, aza_str(key), NULL), "key").at;
  MAP_EACH(k, &person_of(m, m->me)->devices) { const Device *d = k->value; others |= !device_own(m, d) && !d->dehydrated && identity_signs(own, d); }
  uint64_t total, backed;
  machine_backup_count(m, &total, &backed);
  AzaStr verified = !c->settled ? S("unknown") : me && identity_signs(own, me) ? S("verified") : S("unverified"), recovery = !set ? c->settled ? S("disabled") : S("unknown") : all && m->backup.has ? S("enabled") : S("incomplete");
  feeds_set(e, "crypto", AZA_NONE, json_of(&arena, "{\"backup\":%s,%r\"hasOtherDevices\":%b,\"keys\":{\"backedUp\":%u,\"total\":%u},\"recovery\":%s,\"verification\":%s}", m->backup.on ? S("enabled") : S("unknown"),
                                           c->enabling ? CAT(&arena, S("\"enabling\":"), aza_str(c->enabling), S(",")) : S(""), others, backed, total, recovery, verified));
  aza_arena_free(&arena);
}
static void enabling(Engine *e, AzaStr json) { free(e->crypto->enabling), e->crypto->enabling = aza_text(json), show(e); }

// ---- the backup

static bool server_backup(Engine *e, AzaArena *arena, const AzaJson **out, Problem *p) {  // `out` NULL: there's none
  Problem said = {0};
  *out = NULL;
  bool good = ask(e, arena, "GET", S(KEYS "version"), AZA_NONE, out, &said);
  if (!good && said.status == 404) good = true;
  else if (!good && p && !p->is) *p = said, said = (Problem){0};
  problem_free(&said);
  return good;
}
static bool backup_is(const AzaJson *info, const uint8_t key[static 32]) {
  uint8_t ours[32], theirs[32];
  aza_x25519_public(key, ours);
  return text_is(str_at(info, "algorithm"), "m.megolm_backup.v1.curve25519-aes-sha2") && str_at(info, "version").at && base64_exactly(str_at(aza_json_get(info, "auth_data"), "public_key"), theirs, 32) && !memcmp(ours, theirs, 32);
}

static bool create_backup(Engine *e, Problem *p) {
  AzaArena arena = {0};
  Pair key;
  const AzaJson *v;
  pair_curve(&key);
  bool good = ask(e, &arena, "POST", S(KEYS "version"), machine_backup_info(e->crypto->m, &arena, key.secret), &v, p) && (str_at(v, "version").at || problem(p, INVALID, "No backup version came back"));
  // It's empty: what was in the one before has to go into it too, and counts as backed up until that one is given up.
  if (good) machine_backup_off(e->crypto->m), machine_backup_set(e->crypto->m, key.secret, str_at(v, "version"));
  aza_wipe(&key, sizeof key), aza_arena_free(&arena);
  return good;
}
static bool resume_backup(Engine *e, Problem *p) {
  Machine *m = e->crypto->m;
  if (m->backup.on || !m->backup.has) return true;
  AzaArena arena = {0};
  const AzaJson *info;
  bool good = server_backup(e, &arena, &info, p);
  if (good && info && backup_is(info, m->backup.key)) machine_backup_set(m, m->backup.key, str_at(info, "version"));
  aza_arena_free(&arena);
  return good;
}

static bool take_keys(Engine *e, AzaStr room, AzaStr session, const AzaJson *v, Texts *took, AzaArena *arena) {
  const AzaJson *data = aza_json_get(v, "session_data");
  Pair key;
  uint8_t ephemeral[32];
  AzaBuf mac = {0}, sealed = {0}, plain = {0};
  memcpy(key.secret, e->crypto->m->backup.key, 32);
  bool good = base64_exactly(str_at(data, "ephemeral"), ephemeral, 32) && base64_read(&mac, text_or(str_at(data, "mac"), S(""))) && base64_read(&sealed, text_or(str_at(data, "ciphertext"), S(""))) && box_open(&key, ephemeral, aza_all(&mac), aza_all(&sealed), &plain);
  AzaArena one = {0};
  if (good && machine_take_key(e->crypto->m, room, session, aza_json_read(&one, aza_all(&plain), NULL), true)) AZA_PUSH(took, aza_put_str(arena, session));
  if (plain.at) aza_wipe(plain.at, plain.length);
  aza_wipe(&key, sizeof key), aza_free(&mac), aza_free(&sealed), aza_free(&plain), aza_arena_free(&one);
  return good;
}
void backup_fetch(Engine *e, const Missing *sessions, size_t count) {
  Machine *m = e->crypto->m;
  if (!m->backup.has || !m->backup.version.at) return;
  AzaArena arena = {0};
  Texts took = {0};
  AzaStr version = aza_put_str(&arena, m->backup.version);
  const AzaJson *v;
  for (size_t i = 0; i < count && !e->closed; i++) if (ask(e, &arena, "GET", net_path(&arena, KEYS "keys/%s/%s?version=%s", sessions[i].room, sessions[i].session, version), AZA_NONE, &v, NULL)) take_keys(e, sessions[i].room, sessions[i].session, v, &took, &arena);
  if (!sessions && ask(e, &arena, "GET", net_path(&arena, KEYS "keys?version=%s", version), AZA_NONE, &v, NULL)) {
    const AzaJson *rooms = aza_json_get(v, "rooms");
    if (aza_json_is(rooms, AZA_OBJECT)) AZA_EACH(r, rooms) {
      const AzaJson *all = aza_json_get(r, "sessions");
      if (aza_json_is(all, AZA_OBJECT)) AZA_EACH(s, all) take_keys(e, r->key, s->key, s, &took, &arena);
    }
  }
  if (!e->closed && took.count) machine_save(e->crypto->m), keys_came(e, &took);
  free(took.items), aza_arena_free(&arena);
}
static void fetch_all(Engine *e, void *of) { (void)of; backup_fetch(e, NULL, 0); }

// The backup's key, as another device of yours tells it to one it has just verified: with it, messages from before this one can be read.
static bool take_backup_key(Engine *e, Problem *p) {
  Machine *m = e->crypto->m;
  if (m->backup.has || !m->backup.told.at) return true;
  AzaArena arena = {0};
  uint8_t key[32];
  const AzaJson *info;
  bool good = server_backup(e, &arena, &info, p);
  if (good) {
    if (info && base64_exactly(m->backup.told, key, 32) && backup_is(info, key)) machine_backup_set(m, key, str_at(info, "version")), engine_go(e, fetch_all, NULL, NULL);
    free((char *)m->backup.told.at), m->backup.told = AZA_NONE, m->dirty.backup = true, machine_save(m);
  }
  aza_wipe(key, 32), aza_arena_free(&arena);
  return good;
}

static bool backup_round(Engine *e, bool tell, Problem *p) {
  bool good = true, more = true;
  while (good && more && !e->closed) {
    AzaArena arena = {0};
    AzaStr body;
    Texts rooms = {0}, sessions = {0};
    Machine *m = e->crypto->m;
    const AzaJson *v;
    Problem said = {0};
    if ((more = machine_backup_some(m, &arena, &body, &rooms, &sessions))) {
      good = ask(e, &arena, "PUT", net_path(&arena, KEYS "keys?version=%s", m->backup.version), body, &v, &said);
      if (good) machine_backed_up(e->crypto->m, &rooms, &sessions);
      else if (!strcmp(said.code, "M_WRONG_ROOM_KEYS_VERSION") || said.status == 404) machine_backup_off(e->crypto->m), more = false, good = true;  // it was replaced or deleted elsewhere
      else if (p && !p->is) *p = said, said = (Problem){0};
      if (good && tell) {
        uint64_t all, backed;
        machine_backup_count(e->crypto->m, &all, &backed);
        enabling(e, json_of(&arena, "{\"done\":%u,\"step\":\"Backing up keys\",\"total\":%u}", backed, all));
      }
    }
    problem_free(&said), free(rooms.items), free(sessions.items), aza_arena_free(&arena);
  }
  return good;
}

// ---- the identity

static bool send_outs(Engine *e, AzaArena *arena, const Outs *outs, Problem *p) {
  if (!take_turn(e, p)) return false;
  bool good = true;
  for (size_t i = 0; i < outs->count && good; i++) good = send_one(e, arena, &outs->items[i], p);
  give_turn(e);
  return good;
}
static bool upload_identity(Engine *e, AzaArena *arena, AzaStr keys, AzaStr auth, Problem *p) {
  const AzaJson *v = aza_json_read(arena, keys, NULL);
  if (auth.at) v = json_with(arena, v, "auth", aza_json_read(arena, auth, NULL));
  return ask(e, arena, "POST", S("/_matrix/client/v3/keys/device_signing/upload"), json_text(arena, v), NULL, p);
}

// A new account's: servers take the first without asking for a password.
static bool ensure_identity(Engine *e, Problem *p) {
  if (identity_of(e->crypto->m, e->me)) { resume_backup(e, NULL); return true; }
  AzaArena arena = {0};
  Outs after = {0};
  AzaStr keys = json_text(&arena, machine_make_identity(e->crypto->m, &arena, false, &after));
  const AzaJson *info;
  bool good = upload_identity(e, &arena, keys, AZA_NONE, p) && send_outs(e, &arena, &after, p) && server_backup(e, &arena, &info, p) && (info || create_backup(e, p));
  free(after.items), aza_arena_free(&arena);
  return good;
}

static bool ask_own_devices(Engine *e, Problem *p) {
  AzaArena arena = {0};
  Out q;
  bool good = take_turn(e, p);
  if (good) good = machine_query(e->crypto->m, &arena, &(Texts){.items = &e->me, .count = 1}, &q) && send_one(e, &arena, &q, p), give_turn(e);
  aza_arena_free(&arena);
  return good;
}

void crypto_run(Engine *e, void *of) {
  (void)of;
  show(e);  // what's known already, at once
  UNTIL(e, 60000, e->sync.pos && !e->crypto->pumping);
  if (e->closed || e->stopped) return;
  machine_track(e->crypto->m, &(Texts){.items = &e->me, .count = 1}), machine_save(e->crypto->m);
  send_now(e, NULL);
  Problem p = {0};
  if (!e->closed && !ensure_identity(e, &p)) aza_log("couldn't set up this account's identity: %d %s %s", p.status, p.code, p.message);
  problem_free(&p);
  if (e->closed) return;
  // Signed, but never read back: it would ask to be verified.
  Device *me = device_of(e->crypto->m, e->me, e->device);
  if (e->crypto->m->private.has[1] && !identity_signs(identity_of(e->crypto->m, e->me), me)) {
    AzaArena arena = {0};
    Out sign;
    if (machine_sign_device(e->crypto->m, &arena, me, &sign)) machine_post_out(e->crypto->m, &sign), send_now(e, NULL);
    if (!e->closed) ask_own_devices(e, NULL);
    aza_arena_free(&arena);
  }
  if (e->closed) return;
  e->crypto->settled = true, show(e);
  while (!e->closed && !e->stopped) {
    uint64_t keys = e->crypto->keys;
    bool good = take_backup_key(e, &p) && !e->closed && backup_round(e, false, &p);
    if (e->closed) break;
    if (!good) aza_log("backing up keys failed: %d %s", p.status, p.code);
    problem_free(&p);
    show(e);
    UNTIL(e, good ? 300000 : 10000, keys != e->crypto->keys || e->stopped);
  }
  problem_free(&p);
}

// ---- recovery

static const AzaJson *just(AzaArena *arena, const AzaJson *now, void *of) { (void)arena, (void)now; return of; }
static bool put_data(Engine *e, AzaArena *arena, AzaStr kind, AzaStr json, Problem *p) { return account_edit(e, kind.at, just, (void *)aza_json_read(arena, json, NULL), p); }

static bool store_secrets(Engine *e, AzaArena *arena, const Locker *l, Problem *p) {  // under this key, which then is the one
  Machine *m = e->crypto->m;
  if (!m->private.has[0] || !m->private.has[1] || !m->private.has[2]) return problem(p, INVALID, "Verify this device or enter your recovery key first");
  if (!put_data(e, arena, CAT(arena, S("m.secret_storage.key."), l->id), json_text(arena, l->about), p)) return false;
  AzaStr secrets[4];
  for (int i = 0; i < 3; i++) secrets[i] = base64_of(arena, m->private.pair[i].secret, 32);
  secrets[3] = m->backup.has ? base64_of(arena, m->backup.key, 32) : AZA_NONE;
  for (int i = 0; i < 4; i++) if (secrets[i].at && !put_data(e, arena, aza_str(SECRETS[i]), json_of(arena, "{\"encrypted\":{%s:%r}}", l->id, locker_seal(arena, l, aza_str(SECRETS[i]), secrets[i])), p)) return false;
  return put_data(e, arena, S("m.secret_storage.default_key"), json_of(arena, "{\"key\":%s}", l->id), p);
}

static AzaStr read_secret(Engine *e, AzaArena *arena, const Locker *l, const char *name) {
  const char *data = account_data(e, name);
  const AzaJson *all = data ? aza_json_get(aza_json_read(arena, aza_put_str(arena, aza_str(data)), NULL), "encrypted") : NULL;
  return aza_json_is(all, AZA_OBJECT) ? locker_read(arena, l, aza_str(name), aza_json_get(all, l->id.at)) : AZA_NONE;
}

static bool recover(Engine *e, AzaArena *arena, AzaStr input, Problem *p) {
  const char *key = account_data(e, "m.secret_storage.default_key"), *about = NULL;
  AzaStr id = key ? str_at(aza_json_read(arena, aza_put_str(arena, aza_str(key)), NULL), "key") : AZA_NONE;
  if (!id.at) return problem(p, INVALID, "Recovery isn't set up");
  about = account_data(e, CAT(arena, S("m.secret_storage.key."), id).at);
  if (!about) return problem(p, INVALID, "The recovery key's description is missing");
  Locker l;
  const AzaJson *described = aza_json_read(arena, aza_put_str(arena, aza_str(about)), NULL);
  AzaStr typed = aza_put_str(arena, aza_trim(input));
  bool right = false;
  AWAY(e) right = locker_open(arena, typed, id, described, &l);  // a passphrase takes its time
  if (engine_over(e, p)) return false;
  if (!right) return problem(p, INVALID, "That recovery key isn't right");
  uint8_t seed[4][32];
  const uint8_t *seeds[3] = {0};
  bool any = false;
  for (int i = 0; i < 3; i++) if (base64_exactly(read_secret(e, arena, &l, SECRETS[i]), seed[i], 32)) seeds[i] = seed[i], any = true;
  if (!any) return problem(p, INVALID, "That recovery key isn't right");
  // They only take against the identity the server has for us: on a device just signed in, it may not have been asked for yet.
  machine_track(e->crypto->m, &(Texts){.items = &e->me, .count = 1});
  if (!ask_own_devices(e, p) || !machine_take_identity(e->crypto->m, seeds, p)) return false;
  if (!e->crypto->m->private.has[1]) return problem(p, INVALID, "That recovery key doesn't hold this account's keys");
  Out sign;
  Device *me = device_of(e->crypto->m, e->me, e->device);
  if (me && machine_sign_device(e->crypto->m, arena, me, &sign)) {
    machine_post_out(e->crypto->m, &sign);
    if (!send_now(e, p) || !ask_own_devices(e, p)) return false;
  }
  const AzaJson *info;
  if (base64_exactly(read_secret(e, arena, &l, SECRETS[3]), seed[3], 32)) {
    if (!server_backup(e, arena, &info, p)) return false;
    if (info && str_at(info, "version").at) machine_backup_set(e->crypto->m, seed[3], str_at(info, "version")), engine_go(e, fetch_all, NULL, NULL);
  }
  aza_wipe(seed, sizeof seed), aza_wipe(l.key, 32);
  changed(e), show(e);
  return true;
}

static bool enable(Engine *e, AzaArena *arena, AzaStr passphrase, AzaStr *words, Problem *p) {
  enabling(e, S("{\"step\":\"Setting up\"}"));
  bool good = ensure_identity(e, p);
  Machine *m = e->crypto->m;
  if (good && !(m->private.has[0] && m->private.has[1] && m->private.has[2])) good = problem(p, INVALID, "Verify this device or enter your recovery key first");
  if (good && (!m->backup.has || !m->backup.on)) good = create_backup(e, p);
  if (good) {
    Locker l;
    AWAY(e) l = locker_new(arena, passphrase);
    good = !engine_over(e, p) && store_secrets(e, arena, &l, p) && backup_round(e, true, p);
    if (good) *words = locker_words(arena, &l);
    aza_wipe(l.key, 32);
  }
  if (!e->closed) enabling(e, AZA_NONE);
  return good;
}

static bool finish_reset(Engine *e, AzaArena *arena, const Outs *after, Problem *p) {
  if (!send_outs(e, arena, after, p)) return false;
  // The recovery key holds the old identity's keys: it's none any more, and the settings offer to make one.
  if (!put_data(e, arena, S("m.secret_storage.default_key"), S("{}"), p)) return false;
  // The old backup's key went with the old identity: a new one, with all this device can read in it.
  if (create_backup(e, NULL)) backup_round(e, false, NULL);
  if (!e->closed) changed(e), show(e);
  return !engine_over(e, p);
}

static bool reset_identity(Engine *e, AzaArena *arena, AzaStr *out, Problem *p) {
  Crypto *c = e->crypto;
  Outs after = {0};
  forget_reset(c);
  AzaStr keys = aza_put_str(&c->reset.arena, json_text(arena, machine_make_identity(c->m, &c->reset.arena, true, &after)));
  Problem said = {0};
  bool good = upload_identity(e, arena, keys, AZA_NONE, &said);
  if (good) good = finish_reset(e, arena, &after, p), free(after.items);
  else if (said.status == 401 && !e->closed) {  // it wants to be allowed
    const AzaJson *v = said.body ? aza_json_read(arena, aza_put_str(arena, aza_str(said.body)), NULL) : NULL, *flows = aza_json_get(v, "flows"), *params = aza_json_get(v, "params");
    bool browser = false, password = false;
    if (aza_json_is(flows, AZA_LISTED)) AZA_EACH(f, flows) {
      const AzaJson *stages = aza_json_get(f, "stages");
      if (aza_json_is(stages, AZA_LISTED)) AZA_EACH(s, stages) browser |= text_is(aza_json_str(s), "m.oauth") || text_is(aza_json_str(s), "org.matrix.cross_signing_reset");
      password |= aza_json_is(stages, AZA_LISTED) && stages->count == 1 && text_is(aza_json_str(stages->first), "m.login.password");
    }
    c->reset.keys = aza_text(keys), c->reset.session = aza_text(str_at(v, "session")), c->reset.browser = browser, c->reset.after = after, c->reset.on = true;
    good = browser || password || problem(p, INVALID, "This server can't reset your identity from here");
    if (browser) {
      AzaStr url = text_or(str_at(aza_json_get(params, "m.oauth"), "url"), str_at(aza_json_get(params, "org.matrix.cross_signing_reset"), "url"));
      const Session *s = net_session(e->net);
      if (!url.at && s->manage_at.at) url = CAT(arena, s->manage_at, S("?action=org.matrix.cross_signing_reset"));
      aza_snap_drop(s);
      *out = json_of(arena, "{\"approvalUrl\":%s,\"kind\":\"oauth\"}", url);
    } else if (password) *out = S("{\"kind\":\"password\"}");
  } else {
    free(after.items);
    if (p && !p->is) *p = said, said = (Problem){0};
  }
  problem_free(&said);
  return good;
}

static bool confirm_reset(Engine *e, AzaArena *arena, AzaStr password, Problem *p) {
  Crypto *c = e->crypto;
  if (!c->reset.on) return problem(p, INVALID, "No reset in progress");
  AzaStr auth = c->reset.browser ? json_of(arena, "{\"session\":%s,\"type\":\"m.oauth\"}", aza_str(c->reset.session))
                                 : json_of(arena, "{\"identifier\":{\"type\":\"m.id.user\",\"user\":%s},\"password\":%s,\"session\":%s,\"type\":\"m.login.password\"}", e->me, text_or(password, S("")), aza_str(c->reset.session));
  if (!upload_identity(e, arena, aza_put_str(arena, aza_str(c->reset.keys)), auth, p)) return false;
  Outs after = {0};
  for (size_t i = 0; i < c->reset.after.count; i++) {
    Out o = c->reset.after.items[i];
    o.id = aza_put_str(arena, o.id), o.body = aza_put_str(arena, o.body), o.path = aza_put_str(arena, o.path);
    AZA_PUSH(&after, o);
  }
  forget_reset(c);
  bool good = finish_reset(e, arena, &after, p);
  free(after.items);
  return good;
}

// ---- verifying: one at a time is shown

static Flow *flow_now(Engine *e) { return e->crypto->flow ? flow_named(e->crypto->m, aza_str(e->crypto->flow)) : NULL; }
static void flow_show(Engine *e) {
  AzaArena arena = {0};
  feeds_set(e, "verification", AZA_NONE, flow_json(&arena, e->crypto->m, flow_now(e)));
  aza_arena_free(&arena);
}
static void flow_take(Engine *e, const Flow *f) { free(e->crypto->flow), e->crypto->flow = aza_text(f->id), flow_show(e); }
// After each sync: a new request someone sent, or a change in the one that's going on.
static void flow_look(Engine *e) {
  const Flow *now = flow_now(e);
  if (!now || now->step >= FLOW_DONE) {  // none is, or only how it ended is shown, which gives way to a new one
    const Flow *new = flow_waiting(e->crypto->m);
    if (new) { flow_take(e, new); return; }
  }
  if (now && now->step == FLOW_DONE) e->crypto->keys++;
  flow_show(e);
}

static bool verify_ask(Engine *e, AzaArena *arena, AzaStr user, Problem *p) {
  send_now(e, NULL);
  if (engine_over(e, p)) return false;
  Machine *m = e->crypto->m;
  Flow *f;
  if (!user.length || aza_same(user, e->me)) {
    if (!(f = flow_ask(m, p))) return false;
  } else {
    if (!identity_of(m, user)) return problem(p, INVALID, "They can't be verified yet");
    AzaStr room = AZA_NONE;
    MAP_EACH(k, &derived_of(e)->direct) if (aza_same(aza_str(k->value), user)) room = aza_put_str(arena, k->key);
    if (!room.at) return problem(p, INVALID, "Start a chat with them first");
    uint8_t random[12];
    AzaBuf txn = {0};
    aza_random(random, sizeof random), aza_add_byte(&txn, 'v'), aza_add_hex(&txn, aza_bytes(random, sizeof random));
    AzaStr kind = S("m.room.message"), content = flow_request(m, arena, user);
    const AzaJson *v;
    Chat *c = chat_of(e, room);
    bool good = !c || !room_encrypted(&c->rec) || (crypto_encrypt(e, arena, room, kind, content, &content, p) && (kind = S("m.room.encrypted"), true));
    good = good && ask(e, arena, "PUT", net_path(arena, "/_matrix/client/v3/rooms/%s/send/%s/%s", room, kind, aza_all(&txn)), content, &v, p) && (str_at(v, "event_id").at || problem(p, INVALID, "No event id"));
    aza_free(&txn);
    if (!good) return false;
    f = flow_ask_in(e->crypto->m, user, room, str_at(v, "event_id"));
  }
  flow_take(e, f), crypto_pump(e);
  return true;
}

// ---- by name

static bool pumped(Engine *e) { flow_look(e), crypto_pump(e); return true; }

bool crypto_ask(Engine *e, AzaArena *arena, AzaStr method, const AzaJson *a, AzaStr *out, bool *mine, Problem *p) {
  AzaStr one = text_or(aza_json_str(a), S("")), words = AZA_NONE;
  Machine *m = e->crypto->m;
  Flow *f = flow_now(e);
  *mine = true;
#define NAMED(name) else if (text_is(method, name))
  if (text_is(method, "recover")) return recover(e, arena, one, p);
  NAMED("enableRecovery") { bool good = enable(e, arena, one, &words, p); if (good) *out = json_of(arena, "%s", words); return good; }
  NAMED("resetRecoveryKey") {
    Locker l = locker_new(arena, AZA_NONE);
    bool good = store_secrets(e, arena, &l, p);
    if (good) *out = json_of(arena, "%s", locker_words(arena, &l)), show(e);
    aza_wipe(l.key, 32);
    return good;
  }
  NAMED("resetIdentity") return reset_identity(e, arena, out, p);
  NAMED("confirmIdentityReset") return confirm_reset(e, arena, str_at(a, "password"), p);
  NAMED("cancelIdentityReset") { forget_reset(e->crypto); return true; }
  NAMED("requestVerification") return verify_ask(e, arena, one, p);
  NAMED("acceptVerification") { if (!f) return problem(p, INVALID, "Nothing to accept"); flow_accept(m, f); return pumped(e); }
  NAMED("startSas") { if (!f) return problem(p, INVALID, "No verification going on"); return flow_compare(m, f, p) && pumped(e); }
  NAMED("scanQr") {
    AzaBuf bytes = {0};
    if (aza_json_is(a, AZA_LISTED) || aza_json_is(a, AZA_OBJECT)) AZA_EACH(n, a) aza_add_byte(&bytes, (uint8_t)aza_json_int(n, 0));
    bool good = f ? flow_scan(m, f, aza_all(&bytes), p) : problem(p, INVALID, "No verification going on");
    aza_free(&bytes), pumped(e);
    return good;
  }
  NAMED("confirmQr") { if (!f || f->step != FLOW_SCANNED) return problem(p, INVALID, "No code was scanned"); flow_scanned(m, f); return pumped(e); }
  NAMED("confirmSas") { if (!f || f->step != FLOW_EMOJI) return problem(p, INVALID, "No emoji to compare"); flow_match(m, f, aza_json_true(a)); return pumped(e); }
  NAMED("cancelVerification") { if (f) flow_cancel(m, f, "m.user"); free(e->crypto->flow), e->crypto->flow = NULL, flow_show(e), crypto_pump(e); return true; }
  NAMED("dismissVerification") { free(e->crypto->flow), e->crypto->flow = NULL, flow_show(e); return true; }
#undef NAMED
  *mine = false;
  return true;
}
