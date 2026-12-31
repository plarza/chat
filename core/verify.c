#include "verify.h"

#include <stdlib.h>

#include "../.deps/protocol/c/crypto/curve25519.h"
#include "../.deps/protocol/c/crypto/sha2.h"
#include "base64.h"

enum { FLOW_MS = 600000, EVENT_MS = 120000 };
#define KIND "m.key.verification."
#define METHODS "[\"m.sas.v1\",\"m.qr_code.scan.v1\",\"m.qr_code.show.v1\",\"m.reciprocate.v1\"]"

AzaStr json_of(AzaArena *arena, const char *format, ...);  // engine.c

static AzaStr kept(AzaStr s) { return (AzaStr){aza_text(s), s.length}; }
static bool same32(const void *a, const void *b) { return !memcmp(a, b, 32); }
static void texts_drop(Texts *t) { for (size_t i = 0; i < t->count; i++) free((char *)t->items[i].at); free(t->items), *t = (Texts){0}; }

void flow_free(Flow *f) {
  AzaStr all[] = {f->id, f->user, f->device, f->name, f->room};
  for (int i = 0; i < 5; i++) free((char *)all[i].at);
  texts_drop(&f->methods), texts_drop(&f->asked), free(f->start), aza_free(&f->code), aza_wipe(f, sizeof *f), free(f);
}

static const struct { const char *code, *says; } CODES[] = {
  {"m.user", "The user cancelled the verification."}, {"m.timeout", "The verification process timed out."}, {"m.unknown_method", "The device doesn't know how to do that."},
  {"m.unexpected_message", "The device received an unexpected message."}, {"m.key_mismatch", "The key was not verified."}, {"m.user_mismatch", "The expected user did not match the user verified."},
  {"m.invalid_message", "The message received was invalid."}, {"m.accepted", "A request was accepted by a different device."}, {"m.mismatched_commitment", "The hash commitment did not match."},
  {"m.mismatched_sas", "The SAS did not match."}};
static const char *why_of(AzaStr code) {
  for (size_t i = 0; i < sizeof CODES / sizeof *CODES; i++) if (text_is(code, CODES[i].code)) return CODES[i].says;
  return "The verification was cancelled.";
}

// ---- out

// `fields`: the content without what says which flow it's of, as ` "a":1`.
static void post(Machine *m, const Flow *f, const char *kind, AzaStr fields) {
  AzaArena arena = {0};
  AzaStr type = CAT(&arena, S(KIND), aza_str(kind)), comma = fields.length ? S(",") : S("");
  if (f->room.at) machine_post(m, type, f->room, json_of(&arena, "{%r%r\"m.relates_to\":{\"event_id\":%s,\"rel_type\":\"m.reference\"}}", fields, comma, f->id), AZA_NONE);
  else {
    AzaStr content = json_of(&arena, "{%r%r\"transaction_id\":%s}", fields, comma, f->id);
    AzaBuf b = {0};
    AzaJsonOut o = {.buf = &b};
    aza_json_open(&o), aza_json_key(&o, "messages"), aza_json_open(&o), aza_json_key_str(&o, f->user), aza_json_open(&o);
    if (f->device.at) aza_json_key_str(&o, f->device), aza_json_put_raw(&o, content);
    else for (size_t i = 0; i < f->asked.count; i++) aza_json_key_str(&o, f->asked.items[i]), aza_json_put_raw(&o, content);
    aza_json_close(&o), aza_json_close(&o), aza_json_close(&o);
    machine_post(m, type, AZA_NONE, aza_all(&b), AZA_NONE);
    aza_free(&b);
  }
  aza_arena_free(&arena);
}

static void ended(Flow *f, const char *code) { f->step = FLOW_CANCELLED, f->why = why_of(aza_str(code)); }
void flow_cancel(Machine *m, Flow *f, const char *code) {
  if (f->step >= FLOW_DONE) return;
  AzaArena arena = {0};
  post(m, f, "cancel", json_of(&arena, "\"code\":%s,\"reason\":%s", aza_str(code), aza_str(why_of(aza_str(code)))));
  ended(f, code);
  aza_arena_free(&arena);
}

static Flow *flow_new(Machine *m, AzaStr id, AzaStr user, AzaStr room, bool ours) {
  Flow *f = AZA_NEW(Flow);
  f->id = kept(id), f->user = kept(user), f->room = kept(room), f->ours = ours, f->step = ours ? FLOW_ASKING : FLOW_ASKED, f->began = f->last = aza_ticks_ms();
  AZA_PUSH(&m->flows, f);
  return f;
}
Flow *flow_named(Machine *m, AzaStr id) {
  for (size_t i = m->flows.count; i-- > 0;) if (aza_same(m->flows.items[i]->id, id)) return m->flows.items[i];
  return NULL;
}
Flow *flow_waiting(Machine *m) {
  for (size_t i = 0; i < m->flows.count; i++) if (m->flows.items[i]->step == FLOW_ASKED) return m->flows.items[i];
  return NULL;
}
void flows_tidy(Machine *m) {
  uint64_t now = aza_ticks_ms();
  for (size_t i = 0; i < m->flows.count; i++) {
    Flow *f = m->flows.items[i];
    if (f->step < FLOW_DONE && (now - f->began > FLOW_MS || (f->step >= FLOW_COMPARING && now - f->last > EVENT_MS))) flow_cancel(m, f, "m.timeout");
  }
  while (m->flows.count > 16) {  // what's over is only kept to be looked at
    size_t i = 0;
    while (i < m->flows.count && m->flows.items[i]->step < FLOW_DONE) i++;
    if (i == m->flows.count) break;
    flow_free(m->flows.items[i]);
    memmove(m->flows.items + i, m->flows.items + i + 1, (--m->flows.count - i) * sizeof *m->flows.items);
  }
}
void flows_sent(Machine *m, AzaStr id) { (void)m, (void)id; }

Flow *flow_ask(Machine *m, Problem *p) {
  const Identity *own = identity_of(m, m->me);
  if (!own) { problem(p, INVALID, "Set up this account's identity first"); return NULL; }
  AzaArena arena = {0};
  uint8_t random[16];
  AzaBuf id = {0};
  aza_random(random, sizeof random), aza_add_hex(&id, aza_bytes(random, sizeof random));
  Flow *f = flow_new(m, aza_all(&id), m->me, AZA_NONE, true);
  MAP_EACH(k, &person_of(m, m->me)->devices) if (!device_own(m, k->value) && identity_signs(own, k->value)) AZA_PUSH(&f->asked, kept(k->key));
  post(m, f, "request", json_of(&arena, "\"from_device\":%s,\"methods\":" METHODS ",\"timestamp\":%u", m->device, (uint64_t)aza_now_ms()));
  aza_free(&id), aza_arena_free(&arena);
  return f;
}
AzaStr flow_request(Machine *m, AzaArena *arena, AzaStr user) {
  return json_of(arena, "{\"body\":%s,\"from_device\":%s,\"methods\":" METHODS ",\"msgtype\":\"m.key.verification.request\",\"to\":%s}",
                 CAT(arena, m->me, S(" is requesting to verify your key, but your client does not support in-chat key verification. You will need to use legacy key verification to verify keys.")), m->device, user);
}
Flow *flow_ask_in(Machine *m, AzaStr user, AzaStr room, AzaStr event) { return flow_new(m, event, user, room, true); }

// ---- what's trusted from then on

static bool they_are(Machine *m, Flow *f) {  // false: what was compared isn't what's published any more
  AzaArena arena = {0};
  Device *d = f->trust_device ? device_of(m, f->user, f->device) : NULL;
  Identity *i = f->trust_identity ? identity_of(m, f->user) : NULL;
  bool ours = aza_same(f->user, m->me), good = false;
  if (d && d->has_ed && same32(d->ed, f->about_device)) {
    good = true;
    if (d->trust != TRUST_VERIFIED) d->trust = TRUST_VERIFIED, device_changed(m, d);
    Out out;
    if (ours && machine_sign_device(m, &arena, d, &out)) machine_post_out(m, &out);
  }
  if (i && same32(i->master_key, f->about_identity)) {
    good = true;
    if (ours) i->own = OWN_VERIFIED;
    else i->was_verified = true;
    memcpy(i->pinned, i->master_key, 32), identity_changed(m, i);
    Out out;
    if (!ours && machine_sign_user(m, &arena, i, &out)) machine_post_out(m, &out);
    if (ours) machine_want_secrets(m);
  }
  aza_arena_free(&arena);
  return good;
}

static void finish(Machine *m, Flow *f) {  // our part is done
  if (!they_are(m, f)) { flow_cancel(m, f, "m.key_mismatch"); return; }
  post(m, f, "done", S(""));
  f->finished = true, f->step = f->they_done ? FLOW_DONE : FLOW_WAITING;
}

// ---- codes: "MATRIX", 2, who shows it, the flow, two keys, a secret

static void add_code(AzaBuf *b, uint8_t mode, AzaStr id, const uint8_t first[static 32], const uint8_t second[static 32], AzaStr secret) {
  uint8_t length[2];
  aza_put_be16(length, (uint16_t)id.length);
  aza_add_text(b, "MATRIX"), aza_add_byte(b, 2), aza_add_byte(b, mode), aza_add(b, aza_bytes(length, 2)), aza_add(b, id), aza_add(b, aza_bytes(first, 32)), aza_add(b, aza_bytes(second, 32)), aza_add(b, secret);
}

static bool can(const Flow *f, const char *method) { return texts_have(&f->methods, aza_str(method)); }

static void become_ready(Machine *m, Flow *f) {
  f->step = FLOW_READY, f->last = aza_ticks_ms();
  const Identity *own = identity_of(m, m->me), *their = identity_of(m, f->user);
  const Device *d = device_of(m, f->user, f->device);
  if (!own || !their || !d || !d->has_ed || !can(f, "m.qr_code.scan.v1")) return;
  aza_random(f->secret, sizeof f->secret);
  AzaStr secret = aza_bytes(f->secret, sizeof f->secret);
  aza_clear(&f->code);
  memcpy(f->about_device, d->ed, 32), memcpy(f->about_identity, their->master_key, 32);
  if (!aza_same(f->user, m->me)) {
    if (m->private.has[0]) add_code(&f->code, 0, f->id, m->private.pair[0].public, their->master_key, secret);
  } else if (m->private.has[0] && m->private.has[1]) add_code(&f->code, 1, f->id, own->master_key, d->ed, secret);
  else add_code(&f->code, 2, f->id, m->own.ed.public, own->master_key, secret);
}

bool flow_scan(Machine *m, Flow *f, AzaStr code, Problem *p) {
  if (code.length < 10 || memcmp(code.at, "MATRIX", 6) || code.at[6] != 2 || (uint8_t)code.at[7] > 2) return problem(p, INVALID, "That isn't a verification code");
  size_t id = aza_be16(code.at + 8);
  if (code.length < 10 + id + 64 + 8) return problem(p, INVALID, "That isn't a verification code");
  uint8_t mode = (uint8_t)code.at[7];
  const uint8_t *first = (const uint8_t *)code.at + 10 + id, *second = first + 32;
  AzaStr secret = aza_from(code, 10 + id + 64);
  if (f->step != FLOW_READY) return problem(p, INVALID, "That code can't be used now");
  if (!aza_same((AzaStr){code.at + 10, id}, f->id)) return problem(p, INVALID, "That code is of another verification");
  const Identity *own = identity_of(m, m->me), *their = identity_of(m, f->user);
  const Device *d = device_of(m, f->user, f->device);
  bool ours = aza_same(f->user, m->me), good = own && their && d && d->has_ed && (mode == 0) == !ours;
  if (good && mode == 0) good = same32(first, their->master_key) && same32(second, own->master_key);
  else if (good && mode == 1) good = same32(first, own->master_key) && same32(second, m->own.ed.public);
  else if (good) good = same32(first, d->ed) && same32(second, own->master_key);
  if (!good) { flow_cancel(m, f, "m.key_mismatch"); return problem(p, CRYPTO, "That code is of somebody else"); }
  f->trust_identity = mode < 2, f->trust_device = mode == 2;
  memcpy(f->about_device, d->ed, 32), memcpy(f->about_identity, their->master_key, 32);
  AzaArena arena = {0};
  post(m, f, "start", json_of(&arena, "\"from_device\":%s,\"method\":\"m.reciprocate.v1\",\"secret\":%s", m->device, base64_of(&arena, secret.at, secret.length)));
  f->step = FLOW_WAITING, f->last = aza_ticks_ms();
  aza_arena_free(&arena);
  return true;
}
void flow_scanned(Machine *m, Flow *f) {
  if (f->step != FLOW_SCANNED) return;
  uint8_t mode = (uint8_t)f->code.at[7];
  f->trust_identity = mode != 1, f->trust_device = mode == 1;
  finish(m, f);
}

// ---- emoji

static void derive(const Flow *f, AzaStr info, void *out, size_t length) {
  uint8_t key[32];
  AzaStr from = aza_bytes(f->shared, 32);
  aza_hkdf_extract(AZA_NONE, &from, 1, key), aza_hkdf_expand(key, &info, 1, out, length);
  aza_wipe(key, 32);
}
static AzaStr mac_of(AzaArena *arena, const Flow *f, AzaStr text, AzaStr info) {
  uint8_t key[32], mac[32];
  derive(f, info, key, 32), aza_hmac_sha256(aza_bytes(key, 32), &text, 1, mac), aza_wipe(key, 32);
  return base64_of(arena, mac, 32);
}
static AzaStr mac_info(AzaArena *arena, Machine *m, const Flow *f, bool from_us) {
  AzaStr us = CAT(arena, m->me, m->device), them = CAT(arena, f->user, f->device);
  return CAT(arena, S("MATRIX_KEY_VERIFICATION_MAC"), from_us ? us : them, from_us ? them : us, f->id);
}
static void commit(const uint8_t key[static 32], AzaStr start, uint8_t out[static 32]) {
  AzaArena arena = {0};
  aza_sha256_parts((AzaStr[]){key64(&arena, key), start}, 2, out);
  aza_arena_free(&arena);
}

static AzaStr full_content(AzaArena *arena, const Flow *f, AzaStr fields) {  // as the other side sees it, its keys in order
  AzaStr v = f->room.at ? json_of(arena, "{%r,\"m.relates_to\":{\"event_id\":%s,\"rel_type\":\"m.reference\"}}", fields, f->id) : json_of(arena, "{%r,\"transaction_id\":%s}", fields, f->id);
  return json_text(arena, aza_json_read(arena, v, NULL));
}

bool flow_compare(Machine *m, Flow *f, Problem *p) {
  if (f->step != FLOW_READY || !can(f, "m.sas.v1")) return problem(p, INVALID, "Emoji verification can't start now");
  AzaArena arena = {0};
  AzaStr fields = json_of(&arena, "\"from_device\":%s,\"hashes\":[\"sha256\"],\"key_agreement_protocols\":[\"curve25519-hkdf-sha256\"],\"message_authentication_codes\":[\"hkdf-hmac-sha256.v2\"],\"method\":\"m.sas.v1\",\"short_authentication_string\":[\"decimal\",\"emoji\"]", m->device);
  pair_curve(&f->sas), free(f->start);
  f->started = true, f->start = aza_text(full_content(&arena, f, fields));
  post(m, f, "start", fields);
  f->step = FLOW_COMPARING, f->last = aza_ticks_ms();
  aza_arena_free(&arena);
  return true;
}

static bool lists(const AzaJson *v, const char *key, const char *what) {
  const AzaJson *all = aza_json_get(v, key);
  if (aza_json_is(all, AZA_LISTED)) AZA_EACH(one, all) if (text_is(aza_json_str(one), what)) return true;
  return false;
}

static void took_start(Machine *m, Flow *f, const AzaJson *c) {
  AzaArena arena = {0};
  AzaStr method = str_at(c, "method");
  AzaBuf told = {0};
  if (text_is(method, "m.reciprocate.v1")) {
    base64_read(&told, text_or(str_at(c, "secret"), S("")));
    if (f->step == FLOW_READY && f->code.length && told.length == sizeof f->secret && aza_same_secret(told.at, f->secret, sizeof f->secret)) f->step = FLOW_SCANNED;
    else flow_cancel(m, f, f->code.length ? "m.key_mismatch" : "m.unknown_method");
  } else if (!text_is(method, "m.sas.v1")) flow_cancel(m, f, "m.unknown_method");
  else if (!f->started && f->start && aza_same(aza_str(f->start), json_text(&arena, c))) {}
  else {
    // Both started: the one whose name comes first counts.
    if (f->step == FLOW_COMPARING && f->started) {
      int order = aza_compare(m->me, f->user);
      if (!order) order = aza_compare(m->device, f->device);
      if (order < 0) goto over;
      f->started = false;
    } else if (f->step != FLOW_READY) { flow_cancel(m, f, "m.unexpected_message"); goto over; }
    if (!lists(c, "key_agreement_protocols", "curve25519-hkdf-sha256") || !lists(c, "hashes", "sha256") || !lists(c, "message_authentication_codes", "hkdf-hmac-sha256.v2") || !lists(c, "short_authentication_string", "decimal")) {
      flow_cancel(m, f, "m.unknown_method");
      goto over;
    }
    pair_curve(&f->sas), free(f->start), f->start = aza_text(json_text(&arena, c));
    commit(f->sas.public, aza_str(f->start), f->commitment);
    // They started comparing: this side goes along, as nobody is asked to.
    post(m, f, "accept", json_of(&arena, "\"commitment\":%s,\"hash\":\"sha256\",\"key_agreement_protocol\":\"curve25519-hkdf-sha256\",\"message_authentication_code\":\"hkdf-hmac-sha256.v2\",\"method\":\"m.sas.v1\",\"short_authentication_string\":%r",
                                 base64_of(&arena, f->commitment, 32), lists(c, "short_authentication_string", "emoji") ? S("[\"decimal\",\"emoji\"]") : S("[\"decimal\"]")));
    f->step = FLOW_COMPARING;
  }
over:
  aza_free(&told), aza_arena_free(&arena);
}

static void send_key(Machine *m, Flow *f) {
  AzaArena arena = {0};
  post(m, f, "key", json_of(&arena, "\"key\":%s", key64(&arena, f->sas.public)));
  aza_arena_free(&arena);
}

static void took_key(Machine *m, Flow *f, const AzaJson *c) {
  AzaArena arena = {0};
  uint8_t check[32], came[32];
  // Servers may say something twice.
  if (f->has_key && base64_exactly(str_at(c, "key"), came, 32) && same32(came, f->their_key)) {}
  else if (f->step != FLOW_COMPARING) flow_cancel(m, f, "m.unexpected_message");
  else if (!base64_exactly(str_at(c, "key"), f->their_key, 32) || !aza_x25519(f->sas.secret, f->their_key, f->shared)) flow_cancel(m, f, "m.invalid_message");
  else if (f->started && (commit(f->their_key, aza_str(f->start), check), !aza_same_secret(check, f->commitment, 32))) flow_cancel(m, f, "m.mismatched_commitment");
  else {
    if (!f->started) send_key(m, f);
    AzaStr us = CAT(&arena, m->me, S("|"), m->device, S("|"), key64(&arena, f->sas.public)), them = CAT(&arena, f->user, S("|"), f->device, S("|"), key64(&arena, f->their_key));
    derive(f, CAT(&arena, S("MATRIX_KEY_VERIFICATION_SAS|"), f->started ? us : them, S("|"), f->started ? them : us, S("|"), f->id), f->bytes, 6);
    f->step = FLOW_EMOJI, f->has_key = true;
  }
  aza_arena_free(&arena);
}

void flow_match(Machine *m, Flow *f, bool same) {
  if (f->step != FLOW_EMOJI || f->confirmed) return;
  if (!same) { flow_cancel(m, f, "m.mismatched_sas"); return; }
  AzaArena arena = {0};
  const Identity *own = identity_of(m, m->me);
  AzaStr info = mac_info(&arena, m, f, true), device = ed_id(&arena, m->device), ed = key64(&arena, m->own.ed.public), ids = device, macs = json_of(&arena, "%s:%s", device, mac_of(&arena, f, ed, CAT(&arena, info, device)));
  if (own && own->own == OWN_VERIFIED) {
    AzaStr key = key64(&arena, own->master_key), id = ed_id(&arena, key), mac = json_of(&arena, "%s:%s", id, mac_of(&arena, f, key, CAT(&arena, info, id)));
    bool before = aza_compare(id, device) < 0;
    ids = CAT(&arena, before ? id : device, S(","), before ? device : id), macs = CAT(&arena, macs, S(","), mac);
  }
  post(m, f, "mac", json_of(&arena, "\"keys\":%s,\"mac\":{%r}", mac_of(&arena, f, ids, CAT(&arena, info, S("KEY_IDS"))), macs));
  f->confirmed = true, f->last = aza_ticks_ms();
  if (f->theirs_good) finish(m, f);
  aza_arena_free(&arena);
}

static void took_mac(Machine *m, Flow *f, const AzaJson *c) {
  AzaArena arena = {0};
  const AzaJson *macs = aza_json_get(c, "mac");
  const Device *d = device_of(m, f->user, f->device);
  const Identity *i = identity_of(m, f->user);
  Texts ids = {0};
  AzaStr info = mac_info(&arena, m, f, false), all = S("");
  if (f->theirs_good) goto over;
  if (f->step != FLOW_EMOJI || !aza_json_is(macs, AZA_OBJECT) || !d || !d->has_ed) { flow_cancel(m, f, f->step == FLOW_EMOJI ? "m.invalid_message" : "m.unexpected_message"); goto over; }
  AZA_EACH(one, macs) AZA_PUSH(&ids, one->key);
  texts_sort(&ids);
  for (size_t k = 0; k < ids.count; k++) all = CAT(&arena, all, k ? S(",") : S(""), ids.items[k]);
#define GOOD(text, about, mac) ({ AzaStr ours_ = mac_of(&arena, f, text, CAT(&arena, info, about)), theirs_ = mac; while (aza_ends(theirs_, S("="))) theirs_.length--; ours_.length == theirs_.length && aza_same_secret(ours_.at, theirs_.at, ours_.length); })
  bool good = GOOD(all, S("KEY_IDS"), text_or(str_at(c, "keys"), S("")));
  AZA_EACH(one, macs) {
    AzaStr mac = text_or(aza_json_str(one), S(""));
    if (!good) break;
    if (aza_same(one->key, ed_id(&arena, d->id))) good = f->trust_device = GOOD(key64(&arena, d->ed), one->key, mac), memcpy(f->about_device, d->ed, 32);
    else if (i && aza_same(one->key, ed_id(&arena, key64(&arena, i->master_key)))) good = f->trust_identity = GOOD(key64(&arena, i->master_key), one->key, mac), memcpy(f->about_identity, i->master_key, 32);
  }
#undef GOOD
  if (!good || (!f->trust_device && !f->trust_identity)) flow_cancel(m, f, "m.key_mismatch");
  else if ((f->theirs_good = true, f->confirmed)) finish(m, f);
over:
  free(ids.items), aza_arena_free(&arena);
}

// ---- in

static void take_methods(Flow *f, const AzaJson *c) {
  const AzaJson *all = aza_json_get(c, "methods");
  texts_drop(&f->methods);
  if (aza_json_is(all, AZA_LISTED)) AZA_EACH(one, all) if (aza_json_str(one).at) AZA_PUSH(&f->methods, kept(one->text));
}
static void take_device(Machine *m, Flow *f, AzaStr id) {
  const Device *d = device_of(m, f->user, id);
  free((char *)f->device.at), free((char *)f->name.at);
  f->device = kept(id), f->name = kept(d ? str_at(aza_json_get(d->keys, "unsigned"), "device_display_name") : AZA_NONE);
}

void flow_accept(Machine *m, Flow *f) {
  if (f->step != FLOW_ASKED) return;
  AzaArena arena = {0};
  post(m, f, "ready", json_of(&arena, "\"from_device\":%s,\"methods\":" METHODS, m->device));
  become_ready(m, f);
  aza_arena_free(&arena);
}

void flows_hear(Machine *m, AzaStr type, AzaStr sender, const AzaJson *c) {
  AzaStr id = text_or(str_at(c, "transaction_id"), str_at(aza_json_get(c, "m.relates_to"), "event_id")), from = str_at(c, "from_device");
  AzaStr kind = aza_from(type, sizeof KIND - 1);
  if (!id.at) return;
  Flow *f = flow_named(m, id);
  if (text_is(kind, "request")) {
    uint64_t at;
    int64_t age = json_uint(aza_json_get(c, "timestamp"), &at) ? aza_now_ms() - (int64_t)at : 0;
    if (f || !from.at || age > FLOW_MS || age < -300000 || !device_of(m, sender, from) || (aza_same(sender, m->me) && aza_same(from, m->device))) return;
    f = flow_new(m, id, sender, AZA_NONE, false);
    take_device(m, f, from), take_methods(f, c);
    return;
  }
  if (!f || !aza_same(sender, f->user) || f->step >= FLOW_DONE) return;
  f->last = aza_ticks_ms();
  if (text_is(kind, "ready")) {
    if (f->step != FLOW_ASKING || !from.at || !device_of(m, sender, from)) return;
    // The other devices that were asked needn't be any more.
    Texts others = {0};
    for (size_t i = 0; i < f->asked.count; i++) if (!aza_same(f->asked.items[i], from)) AZA_PUSH(&others, f->asked.items[i]);
    if (others.count) {
      Flow rest = {.id = f->id, .user = f->user, .asked = others};
      AzaArena arena = {0};
      post(m, &rest, "cancel", json_of(&arena, "\"code\":\"m.accepted\",\"reason\":%s", aza_str(why_of(S("m.accepted")))));
      aza_arena_free(&arena);
    }
    free(others.items);
    take_device(m, f, from), take_methods(f, c), become_ready(m, f);
  } else if (text_is(kind, "start")) took_start(m, f, c);
  else if (text_is(kind, "accept")) {
    if (f->step != FLOW_COMPARING || !f->started || f->accepted) return;
    if (!text_is(str_at(c, "key_agreement_protocol"), "curve25519-hkdf-sha256") || !text_is(str_at(c, "hash"), "sha256") || !text_is(str_at(c, "message_authentication_code"), "hkdf-hmac-sha256.v2") || !base64_exactly(str_at(c, "commitment"), f->commitment, 32)) flow_cancel(m, f, "m.unknown_method");
    else f->accepted = true, send_key(m, f);
  } else if (text_is(kind, "key")) took_key(m, f, c);
  else if (text_is(kind, "mac")) took_mac(m, f, c);
  else if (text_is(kind, "done")) {
    f->they_done = true;
    if (f->step != FLOW_WAITING) return;
    if (f->finished) f->step = FLOW_DONE;
    else finish(m, f);  // we scanned theirs: now they say it was us
  } else if (text_is(kind, "cancel")) ended(f, text_or(str_at(c, "code"), S("m.user")).at);
}

// ---- shown

static const struct { const char *symbol, *says; } EMOJI[64] = {
  {"🐶", "Dog"}, {"🐱", "Cat"}, {"🦁", "Lion"}, {"🐎", "Horse"}, {"🦄", "Unicorn"}, {"🐷", "Pig"}, {"🐘", "Elephant"}, {"🐰", "Rabbit"}, {"🐼", "Panda"}, {"🐓", "Rooster"}, {"🐧", "Penguin"}, {"🐢", "Turtle"}, {"🐟", "Fish"},
  {"🐙", "Octopus"}, {"🦋", "Butterfly"}, {"🌷", "Flower"}, {"🌳", "Tree"}, {"🌵", "Cactus"}, {"🍄", "Mushroom"}, {"🌏", "Globe"}, {"🌙", "Moon"}, {"☁️", "Cloud"}, {"🔥", "Fire"}, {"🍌", "Banana"}, {"🍎", "Apple"}, {"🍓", "Strawberry"},
  {"🌽", "Corn"}, {"🍕", "Pizza"}, {"🎂", "Cake"}, {"❤️", "Heart"}, {"😀", "Smiley"}, {"🤖", "Robot"}, {"🎩", "Hat"}, {"👓", "Glasses"}, {"🔧", "Spanner"}, {"🎅", "Santa"}, {"👍", "Thumbs Up"}, {"☂️", "Umbrella"}, {"⌛", "Hourglass"},
  {"⏰", "Clock"}, {"🎁", "Gift"}, {"💡", "Light Bulb"}, {"📕", "Book"}, {"✏️", "Pencil"}, {"📎", "Paperclip"}, {"✂️", "Scissors"}, {"🔒", "Lock"}, {"🔑", "Key"}, {"🔨", "Hammer"}, {"☎️", "Telephone"}, {"🏁", "Flag"}, {"🚂", "Train"},
  {"🚲", "Bicycle"}, {"✈️", "Aeroplane"}, {"🚀", "Rocket"}, {"🏆", "Trophy"}, {"⚽", "Ball"}, {"🎸", "Guitar"}, {"🎺", "Trumpet"}, {"🔔", "Bell"}, {"⚓", "Anchor"}, {"🎧", "Headphones"}, {"📁", "Folder"}, {"📌", "Pin"}};

AzaStr flow_json(AzaArena *arena, Machine *m, const Flow *f) {
  (void)m;
  if (!f) return S("{\"step\":\"idle\"}");
  switch (f->step) {
    case FLOW_ASKING: return json_of(arena, "{\"step\":\"requesting\",\"userId\":%s}", f->user);
    case FLOW_ASKED: return json_of(arena, "{\"request\":{\"deviceId\":%s,\"deviceName\":%s,\"flowId\":%s,\"senderId\":%s},\"step\":\"incoming\"}", f->device, f->name, f->id, f->user);
    case FLOW_READY: {
      if (!f->code.length) return S("{\"step\":\"ready\"}");
      AzaBuf b = {0};
      for (size_t i = 0; i < f->code.length; i++) aza_add_format(&b, i ? ",%d" : "%d", (uint8_t)f->code.at[i]);
      AzaStr s = CAT(arena, S("{\"qr\":["), aza_all(&b), S("],\"step\":\"ready\"}"));
      aza_free(&b);
      return s;
    }
    case FLOW_EMOJI: {
      if (f->confirmed) return S("{\"step\":\"waiting\"}");
      const uint8_t *b = f->bytes;
      uint64_t all = (uint64_t)aza_be32(b) << 16 | aza_be16(b + 4);
      AzaStr emoji = S("");
      for (int i = 0; i < 7; i++) {
        size_t n = all >> (42 - 6 * i) & 63;
        emoji = CAT(arena, emoji, i ? S(",") : S(""), json_of(arena, "{\"description\":%s,\"symbol\":%s}", aza_str(EMOJI[n].says), aza_str(EMOJI[n].symbol)));
      }
      return json_of(arena, "{\"decimals\":[%d,%d,%d],\"emojis\":[%r],\"step\":\"sas\"}", (int64_t)((b[0] << 5 | b[1] >> 3) + 1000), (int64_t)(((b[1] & 7) << 10 | b[2] << 2 | b[3] >> 6) + 1000), (int64_t)(((b[3] & 63) << 7 | b[4] >> 1) + 1000), emoji);
    }
    case FLOW_SCANNED: return S("{\"step\":\"qrScanned\"}");
    case FLOW_COMPARING: case FLOW_WAITING: return S("{\"step\":\"waiting\"}");
    case FLOW_DONE: return S("{\"step\":\"done\"}");
    case FLOW_CANCELLED: return json_of(arena, "{\"reason\":%s,\"step\":\"cancelled\"}", aza_str(f->why));
  }
  return S("{\"step\":\"idle\"}");
}
