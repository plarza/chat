// Whole devices of ours and of the Rust library's in the same chats, on a server made here. Every person has one of each, side by side: both see the
// same, so both have to say the same: which messages they can read, what those say, and whom they'd warn about. Everybody writes to everybody, people
// come and go, sign devices and each other, start their identity anew, and verify one device of theirs with the other.

#include "../base64.h"
#include "../engine.h"
#include "../machine.h"
#include "../verify.h"
#include "oracle.h"

enum { PEOPLE = 4, ROOMS = 2 };
typedef struct { AzaStr id, json; } Named2;
typedef struct {
  int user, rust;               // `rust` below 0: it's ours
  Machine *m;
  AzaStr id;
  const AzaJson *keys;          // as the server has them
  AZA_LIST(Named2) once;
  Named2 fallback;
  bool fallback_used, gone, secrets, apart;  // `secrets`: it was given the identity's keys; `apart`: its twin replaced the identity, or it did, and so knew first
  Texts queue;                  // JSON, to be fetched
  Map changed;                  // users
} Dev;
typedef struct { AzaStr id; const AzaJson *master, *self, *users; } Person2;
typedef struct { int room, by; AzaStr json, text; bool reads[2 * PEOPLE * 4]; } Said;
typedef struct {
  Dice d;
  uint64_t world;
  AzaArena arena;
  Person2 people[PEOPLE];
  Dev devs[2 * PEOPLE * 4];     // twins beside each other: ours, theirs
  int count, events;
  bool in[ROOMS][PEOPLE];
  AZA_LIST(Said) said;
  size_t checks;
  bool bad;
  AzaBuf log;
} World;

#define FAIL(...) do { if (!w->bad) { flockfile(stdout), printf("world %llu, line %d: ", (unsigned long long)w->world, __LINE__), printf(__VA_ARGS__), printf("\n%s\n", w->log.at ? w->log.at + (w->log.length > 1600 ? w->log.length - 1600 : 0) : ""), funlockfile(stdout); } w->bad = true; } while (0)
#define CHECK(that, ...) do { w->checks++; if (!(that)) FAIL(__VA_ARGS__); } while (0)
#define NOTE(...) (aza_add_format(&w->log, __VA_ARGS__), aza_add_byte(&w->log, '\n'))

static const AzaJson *read(World *w, AzaStr s) { return aza_json_read(&w->arena, s, NULL); }
static const AzaJson *rust(World *w, int n, const char *what, AzaStr more) {
  AzaStr q = json_of(&w->arena, "{\"do\":%s,\"n\":%d,\"world\":%u%r}", aza_str(what), (int64_t)n, w->world, text_or(more, S("")));
  char *out;
  size_t length;
  if (!oracle("machine", 7, q.at, q.length, &out, &length)) { FAIL("Rust broke on %.600s", q.at); return NULL; }
  const AzaJson *v = read(w, aza_put_str(&w->arena, aza_bytes(out, length)));
  oracle_free(out, length);
  return v;
}
static AzaStr list_of(World *w, const Texts *t) {
  AzaBuf b = {0};
  AzaJsonOut o = {.buf = &b};
  aza_json_open_list(&o);
  for (size_t i = 0; i < t->count; i++) aza_json_put_str(&o, t->items[i]);
  aza_json_close_list(&o);
  AzaStr s = aza_put_str(&w->arena, aza_all(&b));
  aza_free(&b);
  return s;
}

// ---- the server

static void tell_changed(World *w, AzaStr user) { for (int i = 0; i < w->count; i++) map_put(&w->devs[i].changed, user, NULL); }
static Dev *dev_named(World *w, AzaStr id) { for (int i = 0; i < w->count; i++) if (aza_same(w->devs[i].id, id) && !w->devs[i].gone) return &w->devs[i]; return NULL; }
static Person2 *who(World *w, AzaStr id) { for (int i = 0; i < PEOPLE; i++) if (aza_same(w->people[i].id, id)) return &w->people[i]; return NULL; }

static const AzaJson *merged(World *w, const AzaJson *old, const AzaJson *new) {  // the signatures of both
  const AzaJson *all = aza_json_get(old, "signatures"), *more = aza_json_get(new, "signatures");
  AZA_EACH(u, more) {
    const AzaJson *mine = aza_json_get(all, u->key.at);
    AZA_EACH(s, u) mine = json_with(&w->arena, mine, s->key.at, s);
    all = json_with(&w->arena, all, u->key.at, mine);
  }
  return json_with(&w->arena, old, "signatures", all);
}

static void put(AzaBuf *b, bool *more, AzaStr key, AzaStr json) {
  if (*more) aza_add_byte(b, ',');
  *more = true, aza_json_put_str(&(AzaJsonOut){.buf = b}, key), aza_add_byte(b, ':'), aza_add(b, json);
}

static const AzaJson *serve(World *w, Dev *from, OutKind kind, AzaStr path, const AzaJson *body) {
  AzaArena *a = &w->arena;
  if (kind == OUT_UPLOAD) {
    const AzaJson *keys = aza_json_get(body, "device_keys"), *once = aza_json_get(body, "one_time_keys"), *fallback = aza_json_get(body, "fallback_keys");
    if (!aza_json_is_null(keys)) from->keys = read(w, json_text(a, keys)), tell_changed(w, w->people[from->user].id);
    if (aza_json_is(once, AZA_OBJECT)) AZA_EACH(k, once) {
      bool there = false;
      for (size_t i = 0; i < from->once.count; i++) there |= aza_same(from->once.items[i].id, k->key);
      if (!there) AZA_PUSH(&from->once, ((Named2){aza_put_str(a, k->key), json_text(a, k)}));
    }
    if (aza_json_is(fallback, AZA_OBJECT)) AZA_EACH(k, fallback) from->fallback = (Named2){aza_put_str(a, k->key), json_text(a, k)}, from->fallback_used = false;
    return read(w, json_of(a, "{\"one_time_key_counts\":{\"signed_curve25519\":%d}}", (int64_t)from->once.count));
  }
  if (kind == OUT_SIGNATURES) {
    AZA_EACH(u, body) AZA_EACH(k, u) {
      Dev *d = dev_named(w, k->key);
      if (d) d->keys = merged(w, d->keys, k);
      else if (who(w, u->key)->master) who(w, u->key)->master = merged(w, who(w, u->key)->master, k);
      tell_changed(w, u->key);
    }
    return read(w, S("{\"failures\":{}}"));
  }
  AzaBuf b = {0};
  bool more = false;
  if (kind == OUT_QUERY) {
    AzaBuf master = {0}, self = {0}, users = {0};
    bool any[3] = {0};
    AZA_EACH(u, aza_json_get(body, "device_keys")) {
      AzaBuf one = {0};
      bool some = false;
      for (int i = 0; i < w->count; i++) if (!w->devs[i].gone && w->devs[i].keys && aza_same(w->people[w->devs[i].user].id, u->key)) put(&one, &some, w->devs[i].id, json_text(a, w->devs[i].keys));
      put(&b, &more, u->key, CAT(a, S("{"), aza_all(&one), S("}"))), aza_free(&one);
      const Person2 *p = who(w, u->key);
      if (p && p->master) put(&master, &any[0], u->key, json_text(a, p->master)), put(&self, &any[1], u->key, json_text(a, p->self));
      if (p && p->master && p == &w->people[from->user]) put(&users, &any[2], u->key, json_text(a, p->users));
    }
    AzaStr s = CAT(a, S("{\"device_keys\":{"), aza_all(&b), S("},\"failures\":{},\"master_keys\":{"), aza_all(&master), S("},\"self_signing_keys\":{"), aza_all(&self), S("},\"user_signing_keys\":{"), aza_all(&users), S("}}"));
    aza_free(&b), aza_free(&master), aza_free(&self), aza_free(&users);
    return read(w, s);
  }
  if (kind == OUT_CLAIM) {
    AZA_EACH(u, aza_json_get(body, "one_time_keys")) {
      AzaBuf one = {0};
      bool some = false;
      AZA_EACH(k, u) {
        Dev *d = dev_named(w, k->key);
        if (!d) continue;
        if (d->once.count) { Named2 key = d->once.items[0]; memmove(d->once.items, d->once.items + 1, --d->once.count * sizeof key); put(&one, &some, k->key, CAT(a, S("{\""), key.id, S("\":"), key.json, S("}"))); }
        else if (d->fallback.id.at) d->fallback_used = true, put(&one, &some, k->key, CAT(a, S("{\""), d->fallback.id, S("\":"), d->fallback.json, S("}")));
      }
      if (some) put(&b, &more, u->key, CAT(a, S("{"), aza_all(&one), S("}")));
      aza_free(&one);
    }
    AzaStr s = CAT(a, S("{\"failures\":{},\"one_time_keys\":{"), aza_all(&b), S("}}"));
    aza_free(&b);
    return read(w, s);
  }
  // To devices: ".../sendToDevice/TYPE/ID"
  AzaStr rest = aza_from(path, sizeof "/_matrix/client/v3/sendToDevice/" - 1), type = aza_split(&rest, S("/"));
  AZA_EACH(u, aza_json_get(body, "messages")) AZA_EACH(one, u) {
    AzaStr event = json_of(a, "{\"content\":%r,\"sender\":%s,\"type\":%s}", json_text(a, one), w->people[from->user].id, type);
    for (int i = 0; i < w->count; i++) {
      Dev *d = &w->devs[i];
      if (d->gone || !aza_same(w->people[d->user].id, u->key) || (!aza_same(one->key, S("*")) && !aza_same(one->key, d->id)) || d == from) continue;
      AZA_PUSH(&d->queue, event);
      if (chance(&w->d, 64) && aza_find(type, S("verification")) < 0) AZA_PUSH(&d->queue, event);  // servers may say something twice
    }
  }
  return read(w, S("{}"));
}

// ---- one device

static const char *const KINDS[] = {"upload", "query", "claim", "to_device", "signatures", "room"};
static void perform(World *w, Dev *d, OutKind kind, AzaStr id, AzaStr path, const AzaJson *body) {
  const AzaJson *answer = serve(w, d, kind, path, body);
  if (d->rust >= 0) rust(w, d->rust, "sent", json_of(&w->arena, ",\"kind\":%s,\"id\":%s,\"answer\":%r", aza_str(KINDS[kind]), id, json_text(&w->arena, answer)));
  else machine_sent(d->m, &w->arena, kind, id, answer);
}
static size_t perform_all(World *w, Dev *d, const AzaJson *outs) {  // theirs
  size_t n = 0;
  if (aza_json_is(outs, AZA_LISTED)) AZA_EACH(o, outs) for (int k = 0; k < 6; k++) if (text_is(str_at(o, "kind"), KINDS[k])) n++, perform(w, d, (OutKind)k, str_at(o, "id"), str_at(o, "path"), aza_json_get(o, "body"));
  return n;
}
static void perform_outs(World *w, Dev *d, Outs *outs) {
  for (size_t i = 0; i < outs->count; i++) perform(w, d, outs->items[i].kind, outs->items[i].id, outs->items[i].path, read(w, outs->items[i].body));
  free(outs->items), *outs = (Outs){0};
}
static void pump(World *w, Dev *d) {
  for (int i = 0; i < 5; i++) {
    size_t n;
    if (d->rust >= 0) n = perform_all(w, d, rust(w, d->rust, "out", AZA_NONE));
    else { Outs outs = {0}; machine_outgoing(d->m, &w->arena, &outs), n = outs.count, perform_outs(w, d, &outs); }
    if (!n) break;
  }
}
static void sync(World *w, Dev *d) {
  Texts users = {0};
  MAP_EACH(k, &d->changed) AZA_PUSH(&users, k->key);
  AzaBuf b = {0};
  aza_add_byte(&b, '[');
  for (size_t i = 0; i < d->queue.count; i++) { if (i) aza_add_byte(&b, ','); aza_add(&b, d->queue.items[i]); }
  aza_add_byte(&b, ']');
  AzaStr events = aza_put_str(&w->arena, aza_all(&b)), changed = list_of(w, &users);
  aza_free(&b), free(users.items), d->queue.count = 0, map_free(&d->changed, NULL);
  // Whoever is in a chat with them is followed, as the app does when it hears who's in one.
  Texts near = {0};
  for (int i = 0; i < PEOPLE; i++) for (int r = 0; r < ROOMS; r++) if (w->in[r][i] && w->in[r][d->user]) { AZA_PUSH(&near, w->people[i].id); break; }
  if (d->rust >= 0) rust(w, d->rust, "track", json_of(&w->arena, ",\"users\":%r", list_of(w, &near)));
  else machine_track(d->m, &near);
  free(near.items);
  if (d->rust >= 0) rust(w, d->rust, "sync", json_of(&w->arena, ",\"events\":%r,\"changed\":%r,\"count\":%d,\"fallback\":%b", events, changed, (int64_t)d->once.count, !d->fallback_used));
  else {
    News news = {0};
    Came came = {.to_device = read(w, events), .changed = read(w, changed), .counts = read(w, json_of(&w->arena, "{\"signed_curve25519\":%d}", (int64_t)d->once.count)), .fallback = read(w, d->fallback_used ? S("[]") : S("[\"signed_curve25519\"]"))};
    machine_receive(d->m, &w->arena, &came, &news), news_free(&news);
  }
  pump(w, d);
}
static void sync_twins(World *w, int at) { sync(w, &w->devs[at]), sync(w, &w->devs[at + 1]); }

static void arrive(World *w, int user) {  // a new pair of devices
  for (int i = 0; i < 2; i++) {
    Dev *d = &w->devs[w->count];
    *d = (Dev){.user = user, .rust = -1, .id = aza_put_format(&w->arena, "DEV%d%c", w->count, i ? 'R' : 'C')};
    if (i) d->rust = (int)aza_json_int(rust(w, 0, "new", json_of(&w->arena, ",\"user\":%s,\"device\":%s", w->people[user].id, d->id)), -1);
    else {
      Problem p = {0};
      uint8_t key[32] = {0};
      d->m = machine_open(NULL, key, w->people[user].id, d->id, true, &p);
      if (!d->m) FAIL("it doesn't open: %s", p.message);
    }
    w->count++;
    if (w->bad) return;
    sync(w, d);
  }
  NOTE("%s: a new pair", w->people[user].id.at);
}

// ---- the identity

static void give_secrets(World *w, Dev *from, Dev *to) {
  AzaStr seeds[3] = {0};
  if (from->rust >= 0) { const AzaJson *v = rust(w, from->rust, "export", AZA_NONE); for (int i = 0; i < 3; i++) seeds[i] = aza_json_str(aza_json_at(v, (size_t)i)); }
  else for (int i = 0; i < 3; i++) if (from->m->private.has[i]) seeds[i] = base64_of(&w->arena, from->m->private.pair[i].secret, 32);
  sync(w, to);
  if (!seeds[0].at) return;
  if (to->rust >= 0) {
    const AzaJson *v = rust(w, to->rust, "import", json_of(&w->arena, ",\"seeds\":[%s,%s,%s]", seeds[0], seeds[1], seeds[2]));
    CHECK(aza_json_true(aza_json_get(v, "good")), "theirs takes our identity");
    AzaBuf b = {0};
    const AzaJson *o = aza_json_get(v, "out");
    if (!aza_json_is_null(o)) aza_add_byte(&b, '['), aza_add(&b, json_text(&w->arena, o)), aza_add_byte(&b, ']'), perform_all(w, to, read(w, aza_put_str(&w->arena, aza_all(&b))));
    aza_free(&b);
  } else {
    uint8_t seed[3][32];
    const uint8_t *all[3];
    Problem p = {0};
    for (int i = 0; i < 3; i++) base64_exactly(seeds[i], seed[i], 32), all[i] = seed[i];
    CHECK(machine_take_identity(to->m, all, &p), "ours takes their identity: %s", p.message);
    Outs outs = {0};
    Out o;
    if (machine_sign_device(to->m, &w->arena, device_of(to->m, to->m->me, to->m->device), &o)) { AZA_PUSH(&outs, o); perform_outs(w, to, &outs); }
  }
  to->secrets = true;
}
static void new_identity(World *w, int at) {
  Dev *d = &w->devs[at + (int)below(&w->d, 2)];
  Person2 *p = &w->people[d->user];
  const AzaJson *keys, *after = NULL;
  Outs outs = {0};
  bool anew = p->master != NULL;
  if (d->rust >= 0) { const AzaJson *v = rust(w, d->rust, "identity", json_of(&w->arena, ",\"reset\":%b", anew)); keys = aza_json_get(v, "keys"), after = aza_json_get(v, "out"); }
  else keys = machine_make_identity(d->m, &w->arena, anew, &outs);
  p->master = read(w, json_text(&w->arena, aza_json_get(keys, "master_key"))), p->self = read(w, json_text(&w->arena, aza_json_get(keys, "self_signing_key"))), p->users = read(w, json_text(&w->arena, aza_json_get(keys, "user_signing_key")));
  tell_changed(w, p->id);
  for (int i = 0; i < w->count; i++) if (w->devs[i].user == d->user) w->devs[i].secrets = false, w->devs[i].apart |= anew;
  d->secrets = true;
  if (after) perform_all(w, d, after);
  else perform_outs(w, d, &outs);
  sync_twins(w, at);
  NOTE("%s: %s identity, by %s", p->id.at, anew ? "another" : "an", d->id.at);
}
static void sign_someone(World *w, int at) {
  Dev *d = &w->devs[at + (int)below(&w->d, 2)];
  AzaStr user = w->people[below(&w->d, PEOPLE)].id;
  if (aza_same(user, w->people[d->user].id)) return;
  Texts one = {.items = &user, .count = 1};
  if (d->rust >= 0) {
    rust(w, d->rust, "track", json_of(&w->arena, ",\"users\":%r", list_of(w, &one))), pump(w, d);
    const AzaJson *v = rust(w, d->rust, "sign_user", json_of(&w->arena, ",\"user\":%s", user));
    if (!aza_json_is_null(v)) perform_all(w, d, read(w, CAT(&w->arena, S("["), json_text(&w->arena, v), S("]"))));
  } else {
    machine_track(d->m, &one), pump(w, d);
    Identity *i = identity_of(d->m, user);
    Out o;
    if (i && machine_sign_user(d->m, &w->arena, i, &o)) { Outs outs = {0}; AZA_PUSH(&outs, o); perform_outs(w, d, &outs); i->was_verified = i->was_verified; }
  }
  sync_twins(w, at);
  NOTE("%s signs %s", d->id.at, user.at);
}

// ---- saying something

static void say(World *w, int at) {
  Dev *d = &w->devs[at + (int)below(&w->d, 2)];
  int room = (int)below(&w->d, ROOMS);
  if (!w->in[room][d->user]) return;
  AzaArena *a = &w->arena;
  AzaStr id = aza_put_format(a, "!room%d:x", room), text = aza_put_format(a, "said %d", w->events), visibility = chance(&w->d, 3) ? S("joined") : S("shared");
  Texts users = {0};
  for (int i = 0; i < PEOPLE; i++) if (w->in[room][i]) AZA_PUSH(&users, w->people[i].id);
  sync_twins(w, at);
  uint64_t period = chance(&w->d, 4) ? 2 : 100;
  AzaStr all = list_of(w, &users);
  const AzaJson *content = read(w, json_of(a, "{\"body\":%s,\"msgtype\":\"m.text\"%r}", text, chance(&w->d, 3) ? S(",\"m.relates_to\":{\"event_id\":\"$other\",\"rel_type\":\"m.thread\"}") : S(""))), *sealed;
  if (d->rust >= 0) {
    rust(w, d->rust, "track", json_of(a, ",\"users\":%r", all)), pump(w, d);
    const AzaJson *claim = rust(w, d->rust, "claim", json_of(a, ",\"users\":%r", all));
    if (!aza_json_is_null(claim)) perform_all(w, d, read(w, CAT(a, S("["), json_text(a, claim), S("]"))));
    perform_all(w, d, rust(w, d->rust, "share", json_of(a, ",\"users\":%r,\"room\":%s,\"visibility\":%s,\"period\":%u", all, id, visibility, period)));
    sealed = rust(w, d->rust, "seal", json_of(a, ",\"room\":%s,\"type\":\"m.room.message\",\"content\":%r", id, json_text(a, content)));
  } else {
    machine_track(d->m, &users), pump(w, d);
    Outs outs = {0};
    Out claim;
    if (machine_claim(d->m, a, &users, &claim)) { AZA_PUSH(&outs, claim); perform_outs(w, d, &outs); }
    machine_share(d->m, a, id, &users, &(Rules2){.visibility = visibility, .period_ms = 604800000, .period = period}, &outs), perform_outs(w, d, &outs);
    sealed = read(w, machine_seal(d->m, a, id, S("m.room.message"), content));
  }
  CHECK(aza_json_is(sealed, AZA_OBJECT), "%s seals", d->id.at);
  Said s = {.room = room, .by = (int)(d - w->devs), .text = text};
  s.json = json_of(a, "{\"content\":%r,\"event_id\":%s,\"origin_server_ts\":%u,\"sender\":%s,\"type\":\"m.room.encrypted\",\"unsigned\":{\"age\":5}}", json_text(a, sealed), aza_put_format(a, "$e%d", w->events), 1700000000000ull + (uint64_t)w->events, w->people[d->user].id);
  for (int i = 0; i < w->count; i++) s.reads[i] = w->in[room][w->devs[i].user] && !w->devs[i].gone;
  AZA_PUSH(&w->said, s);
  w->events++;
  NOTE("%s says %s in %d, every %llu, %s", d->id.at, text.at, room, (unsigned long long)period, visibility.at);
  free(users.items);
}

typedef struct { AzaStr clear, shield, cause; } Seen2;
static Seen2 open_it(World *w, Dev *d, const Said *s) {
  AzaStr room = aza_put_format(&w->arena, "!room%d:x", s->room);
  if (d->rust >= 0) {
    const AzaJson *v = rust(w, d->rust, "open", json_of(&w->arena, ",\"room\":%s,\"event\":%r", room, s->json));
    return (Seen2){aza_json_get(v, "clear") ? json_text(&w->arena, aza_json_get(v, "clear")) : AZA_NONE, str_at(v, "shield"), str_at(v, "cause")};
  }
  Read r;
  machine_open_event(d->m, &w->arena, room, read(w, s->json), &r);
  return (Seen2){r.clear, r.shield, r.cause};
}

static void compare(World *w, int at, const Said *s) {  // what twins make of it
  Dev *ours = &w->devs[at], *theirs = ours + 1;
  Seen2 a = open_it(w, ours, s), b = open_it(w, theirs, s);
  if (s->by != at && s->by != at + 1) {
    CHECK(text_same(a.clear, b.clear), "%s and its twin read %s apart\n   ours: %s (%s)\n theirs: %s (%s)", ours->id.at, s->text.at, a.clear.at, a.cause.at, b.clear.at, b.cause.at);
    CHECK(a.clear.at || text_same(a.cause, b.cause), "%s says %s, its twin %s", ours->id.at, a.cause.at, b.cause.at);
    if (ours->secrets == theirs->secrets && !ours->apart && w->devs[s->by].user != ours->user)  // Ours may know more: it looks again whenever a device's keys are read, theirs when somebody opens the message, and by then the device may be gone.
      CHECK(text_same(a.shield, b.shield) || (!a.shield.at && text_is(b.shield, "Unverified device")), "%s of %s (by %s): ours warns %s, theirs %s", ours->id.at, s->text.at, w->devs[s->by].id.at, a.shield.at, b.shield.at);
  }
  // Whoever was there when it was said can read it, and what they read is what was said.
  if (s->reads[at] && s->by != at) CHECK(a.clear.at, "%s can't read %s of %s: %s", ours->id.at, s->text.at, w->devs[s->by].id.at, a.cause.at);
  if (s->reads[at + 1] && s->by != at + 1) CHECK(b.clear.at, "%s can't read %s of %s: %s", theirs->id.at, s->text.at, w->devs[s->by].id.at, b.cause.at);
  if (a.clear.at) CHECK(aza_find(a.clear, CAT(&w->arena, S("\""), s->text, S("\""))) >= 0, "it says something else: %s", a.clear.at);
}

static void compare_people(World *w, int at) {
  Dev *ours = &w->devs[at], *theirs = ours + 1;
  if (ours->secrets != theirs->secrets) return;
  for (int i = 0; i < PEOPLE; i++) {
    AzaStr user = w->people[i].id;
    if (i == ours->user || !map_has(&ours->m->tracked, user)) continue;
    const AzaJson *v = rust(w, theirs->rust, "about", json_of(&w->arena, ",\"user\":%s", user)), *devices = aza_json_get(v, "devices"), *identity = aza_json_get(v, "identity");
    const Identity *id = identity_of(ours->m, user);
    if (!devices || !devices->count) continue;  // it hasn't looked at them
    CHECK(aza_json_is_null(identity) == !id, "%s: whether %s has an identity", ours->id.at, user.at);
    if (id && !w->bad) CHECK(aza_json_true(aza_json_at(identity, 0)) == identity_verified(ours->m, id), "%s: whether %s is verified (theirs: %s)", ours->id.at, user.at, json_text(&w->arena, v).at);
    AZA_EACH(d, devices) {
      const Device *mine = device_of(ours->m, user, aza_json_str(aza_json_at(d, 0)));
      CHECK(mine && aza_json_true(aza_json_at(d, 1)) == device_verified(ours->m, mine) && aza_json_true(aza_json_at(d, 2)) == identity_signs(id, mine), "%s: how it trusts %s's %s", ours->id.at, user.at, aza_json_str(aza_json_at(d, 0)).at);
    }
  }
}

// ---- one device verifies the other

typedef struct { AzaStr step; const AzaJson *emoji, *code; bool good; } Stands;
static Stands flow_do(World *w, Dev *d, AzaStr id, const char *what, AzaStr more) {
  AzaArena *a = &w->arena;
  if (d->rust >= 0) {
    const AzaJson *v = rust(w, d->rust, "flow", json_of(a, ",\"what\":%s,\"flow\":%s%r", aza_str(what), id, text_or(more, S(""))));
    perform_all(w, d, aza_json_get(v, "out"));
    return (Stands){str_at(v, "step"), aza_json_get(v, "emoji"), aza_json_get(v, "code"), !aza_json_is(aza_json_get(v, "good"), AZA_FALSE)};
  }
  Flow *f = flow_named(d->m, id);
  Stands s = {.good = true, .step = S("none")};
  if (!f) return s;
  const AzaJson *args = more.at ? read(w, CAT(a, S("{\"x\":0"), more, S("}"))) : NULL;
  if (!strcmp(what, "accept")) flow_accept(d->m, f);
  else if (!strcmp(what, "compare")) flow_compare(d->m, f, NULL);
  else if (!strcmp(what, "match")) flow_match(d->m, f, aza_json_true(aza_json_get(args, "same")));
  else if (!strcmp(what, "scanned")) flow_scanned(d->m, f);
  else if (!strcmp(what, "scan")) {
    AzaBuf code = {0};
    AZA_EACH(n, aza_json_get(args, "code")) aza_add_byte(&code, (uint8_t)aza_json_int(n, 0));
    s.good = flow_scan(d->m, f, aza_all(&code), NULL), aza_free(&code);
  }
  pump(w, d);
  const AzaJson *v = read(w, flow_json(a, d->m, f));
  s.step = str_at(v, "step");
  static const char *const names[][2] = {{"qrScanned", "scanned"}};
  if (text_is(s.step, names[0][0])) s.step = S("scanned");
  if (!strcmp(what, "code") && f->code.length) s.code = aza_json_get(v, "qr");
  const AzaJson *emoji = aza_json_get(v, "emojis");
  if (emoji) {
    AzaBuf b = {0};
    aza_add_byte(&b, '[');
    AZA_EACH(e, emoji) { if (b.length > 1) aza_add_byte(&b, ','); aza_add(&b, json_of(a, "%s", str_at(e, "description"))); }
    aza_add_byte(&b, ']'), s.emoji = read(w, aza_put_str(a, aza_all(&b))), aza_free(&b);
  }
  return s;
}

static void verify(World *w, int at) {
  if (!w->people[w->devs[at].user].master) return;
  int first = (int)below(&w->d, 2);
  Dev *a = &w->devs[at + first], *b = &w->devs[at + 1 - first];
  sync_twins(w, at), sync_twins(w, at);
  AzaStr id;
  if (a->rust >= 0) { const AzaJson *v = rust(w, a->rust, "flow", S(",\"what\":\"ask\"")); id = str_at(v, "flow"), perform_all(w, a, aza_json_get(v, "out")); }
  else { Flow *f = flow_ask(a->m, NULL); if (!f) return; id = aza_put_str(&w->arena, f->id), pump(w, a); }
  // Only a device its owner's identity has signed is asked: the others don't hear of it.
  sync(w, b);
  Stands s = flow_do(w, b, id, "look", AZA_NONE);
  if (text_is(s.step, "none") || text_is(s.step, "cancelled")) { NOTE("%s isn't asked by %s", b->id.at, a->id.at); return; }
  CHECK(text_is(s.step, "incoming"), "%s was asked and says %s", b->id.at, s.step.at);
  flow_do(w, b, id, "accept", AZA_NONE), sync(w, a);
  bool codes = chance(&w->d, 2), wrong = chance(&w->d, 8);
  if (codes) {
    Dev *shows = chance(&w->d, 2) ? a : b, *scans = shows == a ? b : a;
    Stands c = flow_do(w, shows, id, "code", AZA_NONE);
    Flow *f = shows->rust < 0 ? flow_named(shows->m, id) : NULL;
    if (f && !texts_have(&f->methods, S("m.qr_code.scan.v1"))) return;
    CHECK(aza_json_is(c.code, AZA_LISTED), "%s has a code to show (%s)", shows->id.at, c.step.at);
    if (w->bad) return;
    AzaStr code = json_text(&w->arena, c.code);
    if (wrong) {  // a code of something else
      AzaBuf t = {0};
      size_t n = 0, bad = c.code->count - 30;
      AZA_EACH(x, c.code) aza_add_format(&t, n ? ",%lld" : "%lld", (long long)(aza_json_int(x, 0) ^ (n == bad))), n++;
      code = CAT(&w->arena, S("["), aza_all(&t), S("]")), aza_free(&t);
    }
    Stands got = flow_do(w, scans, id, "scan", CAT(&w->arena, S(",\"code\":"), code));
    CHECK(got.good == !wrong, "%s scans what %s shows: %d", scans->id.at, shows->id.at, got.good);
    if (wrong) { NOTE("a wrong code"); return; }
    sync(w, shows);
    CHECK(text_is(flow_do(w, shows, id, "look", AZA_NONE).step, "scanned"), "%s hears it was scanned", shows->id.at);
    flow_do(w, shows, id, "scanned", AZA_NONE);
    sync(w, scans), pump(w, scans), sync(w, shows), sync(w, scans);
  } else {
    Dev *starts = chance(&w->d, 2) ? a : b, *follows = starts == a ? b : a;
    flow_do(w, starts, id, "compare", AZA_NONE);
    Stands x = {0}, y = {0};
    for (int i = 0; i < 4; i++) sync(w, follows), y = flow_do(w, follows, id, "look", AZA_NONE), sync(w, starts), x = flow_do(w, starts, id, "look", AZA_NONE);
    CHECK(text_is(x.step, "sas") && text_is(y.step, "sas"), "emoji are there: %s says %s, %s %s", starts->id.at, x.step.at, follows->id.at, y.step.at);
    CHECK(x.emoji && y.emoji && aza_json_same(x.emoji, y.emoji), "and the same: %s, %s", json_text(&w->arena, x.emoji).at, json_text(&w->arena, y.emoji).at);
    if (w->bad) return;
    flow_do(w, starts, id, "match", wrong ? S(",\"same\":false") : S(",\"same\":true"));
    if (!wrong) flow_do(w, follows, id, "match", S(",\"same\":true"));
    for (int i = 0; i < 3; i++) sync(w, follows), sync(w, starts);
  }
  AzaStr want = wrong ? S("cancelled") : S("done"), x = flow_do(w, a, id, "look", AZA_NONE).step, y = flow_do(w, b, id, "look", AZA_NONE).step;
  // Theirs forgets one that's over.
  if (a->rust >= 0 && text_is(x, "none")) x = want;
  if (b->rust >= 0 && text_is(y, "none")) y = want;
  CHECK(aza_same(x, want) && aza_same(y, want), "%s %s: %s says %s, %s %s", codes ? "a code" : "emoji", wrong ? "wrong" : "right", a->id.at, x.at, b->id.at, y.at);
  if (wrong || w->bad) return;
  // Now either trusts the other, and whoever lacked the identity's keys is told them by whoever has them.
  for (int i = 0; i < 6; i++) sync_twins(w, at);
  Dev *ours = &w->devs[at], *theirs = ours + 1;
  const AzaJson *about = rust(w, theirs->rust, "about", json_of(&w->arena, ",\"user\":%s", w->people[ours->user].id));
  bool they_trust = false;
  AZA_EACH(d, aza_json_get(about, "devices")) if (aza_same(aza_json_str(aza_json_at(d, 0)), ours->id)) they_trust = aza_json_true(aza_json_at(d, 1));
  CHECK(they_trust && device_verified(ours->m, device_of(ours->m, ours->m->me, theirs->id)), "they trust each other after: theirs %d", they_trust);
  bool we = ours->m->private.has[0] && ours->m->private.has[1] && ours->m->private.has[2], they = !aza_json_is_null(aza_json_at(rust(w, theirs->rust, "export", AZA_NONE), 0));
  if (ours->secrets || theirs->secrets) {
    CHECK(we && they, "both have the identity's keys after: ours %d, theirs %d", we, they);
    ours->secrets = theirs->secrets = we && they;
  }
  NOTE("%s and %s verified each other by %s", a->id.at, b->id.at, codes ? "code" : "emoji");
}

// ---- a life

static void live(World *w) {
  static const char *const names[PEOPLE] = {"@ana:x", "@ben:x", "@cleo:y", "@dora:z"};
  for (int i = 0; i < PEOPLE; i++) w->people[i].id = aza_str(names[i]);
  for (int r = 0; r < ROOMS; r++) for (int i = 0; i < PEOPLE; i++) w->in[r][i] = !chance(&w->d, 3);
  for (int i = 0; i < PEOPLE; i++) arrive(w, i);
  size_t steps = 12 + below(&w->d, 40);
  for (size_t i = 0; i < steps && !w->bad; i++) {
    int at = 2 * (int)below(&w->d, (size_t)w->count / 2);
    if (w->devs[at].gone) continue;
    switch (below(&w->d, 16)) {
      default: say(w, at); break;
      case 0: sync_twins(w, at); break;
      case 1: case 2: new_identity(w, at); if (chance(&w->d, 3)) break; [[fallthrough]];
      case 3: {
        Dev *has = &w->devs[at], *lacks = has + 1;
        if (!has->secrets) { Dev *t = has; has = lacks, lacks = t; }
        if (has->secrets && !lacks->secrets) give_secrets(w, has, lacks), NOTE("%s gets the identity's keys", lacks->id.at);
        break;
      }
      case 4: sign_someone(w, at); break;
      case 5: { int r = (int)below(&w->d, ROOMS), u = (int)below(&w->d, PEOPLE); w->in[r][u] = !w->in[r][u]; NOTE("%s %s %d", w->people[u].id.at, w->in[r][u] ? "joins" : "leaves", r); break; }
      case 6: if (w->count < 2 * PEOPLE * 2) arrive(w, w->devs[at].user); break;
      case 7: if (chance(&w->d, 3)) { w->devs[at].gone = w->devs[at + 1].gone = true, tell_changed(w, w->people[w->devs[at].user].id); NOTE("%s and its twin are gone", w->devs[at].id.at); } break;
      case 8: verify(w, at); break;
      case 9: if (w->said.count) { sync_twins(w, at), sync_twins(w, at); compare(w, at, &w->said.items[below(&w->d, w->said.count)]); } break;
      case 10: sync_twins(w, at), sync_twins(w, at), compare_people(w, at); break;
    }
  }
  for (int k = 0; k < 3 && !w->bad; k++) for (int at = 0; at < w->count; at += 2) if (!w->devs[at].gone) sync_twins(w, at);
  for (size_t i = 0; i < w->said.count && !w->bad; i++) for (int at = 0; at < w->count && !w->bad; at += 2) if (!w->devs[at].gone) compare(w, at, &w->said.items[i]);
  for (int at = 0; at < w->count && !w->bad; at += 2) if (!w->devs[at].gone) compare_people(w, at);
}

static _Atomic size_t next, checks, wrong, first;
static size_t cases = 256;
static void *thread(void *of) {
  (void)of;
  for (size_t i; (i = atomic_fetch_add(&next, 1)) < cases && wrong < 4;) {
    World *w = AZA_NEW(World);
    w->world = first + i, w->d.state = (first + i) * 0x2545f4914f6cdd1d + 13;
    live(w), rust(w, 0, "end", AZA_NONE);
    checks += w->checks, wrong += w->bad;
    for (int k = 0; k < w->count; k++) machine_close(w->devs[k].m), free(w->devs[k].once.items), free(w->devs[k].queue.items), map_free(&w->devs[k].changed, NULL);
    aza_free(&w->log), free(w->said.items), aza_arena_free(&w->arena), free(w);
  }
  return NULL;
}
int main(int argc, char **argv) {
  if (argc > 1) cases = strtoul(argv[1], NULL, 10);
  if (argc > 2) first = strtoul(argv[2], NULL, 10);
  pthread_t t[8];
  pthread_attr_t big;
  pthread_attr_init(&big), pthread_attr_setstacksize(&big, 1 << 23);
  int n = cases < 8 ? (int)cases : 8;
  for (int i = 0; i < n; i++) pthread_create(&t[i], &big, thread, NULL);
  for (int i = 0; i < n; i++) pthread_join(t[i], NULL);
  printf("machine: %zu lives, %zu checks, %zu wrong\n", cases, (size_t)checks, (size_t)wrong);
  return wrong != 0;
}
