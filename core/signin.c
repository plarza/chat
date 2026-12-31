#include "signin.h"

#include <pthread.h>
#include <stdlib.h>

#include "../.deps/protocol/c/base/snap.h"
#include "../.deps/protocol/c/crypto/sha2.h"

enum { TIMEOUT_MS = 30000 };

// ---- the flow

static struct {
  pthread_mutex_t lock;
  uint64_t serial;
  AzaArena arena;                 // of the server
  AzaStr homeserver;
  const AzaJson *oauth;           // how it signs people in in a browser; NULL: it doesn't
  bool found, syncs;
  char *client, *verifier, *state, *redirect, *device;  // of the browser that's open; `client` NULL: none is
  const Session *accepted;
} flow = {.lock = PTHREAD_MUTEX_INITIALIZER};

static void end_browser(void) {
  char **all[] = {&flow.client, &flow.verifier, &flow.state, &flow.redirect, &flow.device};
  for (int i = 0; i < 5; i++) free(*all[i]), *all[i] = NULL;
}
static uint64_t advance(void) {
  end_browser();
  if (flow.accepted) aza_snap_drop(flow.accepted), flow.accepted = NULL;
  return ++flow.serial;
}
static bool still(uint64_t serial, Problem *p) { return serial == flow.serial || problem(p, CANCELLED, "Cancelled"); }

typedef struct { uint64_t serial; AzaStr homeserver; const AzaJson *oauth; } Target;
static bool begin(AzaArena *arena, Target *t, Problem *p) {  // with the lock
  if (!flow.found) return problem(p, INVALID, "Pick a server first");
  if (!flow.syncs) return problem(p, INVALID, "This server doesn't support sliding sync");
  *t = (Target){.homeserver = aza_put_str(arena, flow.homeserver)};
  if (flow.oauth) t->oauth = aza_json_read(arena, json_text(arena, flow.oauth), NULL);
  return true;
}
static bool accept(uint64_t serial, const Session *s, Problem *p) {  // taken over
  pthread_mutex_lock(&flow.lock);
  bool good = still(serial, p);
  if (good) {
    if (flow.accepted) aza_snap_drop(flow.accepted);
    flow.accepted = s;
  } else aza_snap_drop(s);
  pthread_mutex_unlock(&flow.lock);
  return good;
}

void signin_abort(void) { pthread_mutex_lock(&flow.lock), advance(), pthread_mutex_unlock(&flow.lock); }

AzaStr signin_whose(AzaArena *arena) {
  AzaStr out = AZA_NONE;
  pthread_mutex_lock(&flow.lock);
  const Session *s = flow.accepted;
  if (s) {
    AzaBuf b = {0};
    AzaJsonOut o = {.buf = &b};
    aza_json_open(&o), aza_json_key(&o, "deviceId"), aza_json_put_str(&o, s->device), aza_json_key(&o, "homeserver"), aza_json_put_str(&o, s->homeserver);
    aza_json_key(&o, "userId"), aza_json_put_str(&o, s->user), aza_json_close(&o);
    out = aza_put_str(arena, aza_all(&b));
    aza_free(&b);
  }
  pthread_mutex_unlock(&flow.lock);
  return out;
}

Taken signin_take(void) {
  pthread_mutex_lock(&flow.lock);
  Taken t = {flow.serial, flow.accepted};
  flow.accepted = NULL;
  pthread_mutex_unlock(&flow.lock);
  return t;
}
bool signin_done(Taken *t, Problem *p) {
  if (!t->session) return true;
  pthread_mutex_lock(&flow.lock);
  bool good = still(t->serial, p);
  pthread_mutex_unlock(&flow.lock);
  aza_snap_drop(t->session), t->session = NULL;
  return good;
}
void signin_put_back(Taken *t) { if (t->session) accept(t->serial, t->session, NULL), t->session = NULL; }

// ---- the server

// Any answer; false when none came.
static bool request(AzaArena *arena, const char *url, const char *type, const char *bearer, AzaStr body, int *status, const AzaJson **out, AzaStr *raw, Problem *p) {
  AzaHeader headers[3] = {{"Accept", "application/json"}};
  size_t count = 1;
  if (type) headers[count++] = (AzaHeader){"Content-Type", type};
  if (bearer) headers[count++] = (AzaHeader){"Authorization", bearer};
  AzaAnswer answer = {0};
  AzaError error = {0};
  bool came = aza_http(net_http(), &(AzaAsk){.url = url, .headers = headers, .header_count = count, .body = body, .quiet_ms = TIMEOUT_MS, .connect_ms = 15000}, &answer, &error);
  if (came) {
    *status = answer.status;
    AzaStr text = aza_put_str(arena, aza_all(&answer.body));
    if (raw) *raw = text;
    if (out) *out = aza_json_read(arena, text, NULL);
  } else problem(p, error.problem == AZA_NO_NETWORK ? NO_NETWORK : INVALID, "%s", error.problem == AZA_NO_NETWORK ? "Can't reach the server" : error.message);
  aza_answer_free(&answer);
  return came;
}
// The same, and only a 2xx is good.
static bool asked(AzaArena *arena, const char *url, const char *type, const char *bearer, AzaStr body, const AzaJson **out, Problem *p) {
  int status = 0;
  AzaStr raw = AZA_NONE;
  if (!request(arena, url, type, bearer, body, &status, out, &raw, p)) return false;
  if (status < 200 || status >= 300) return problem_answer(p, status, raw, NULL);
  return true;
}
static bool found(AzaArena *arena, AzaStr base, const char *path, const AzaJson **out) {
  int status = 0;
  return request(arena, CAT(arena, base, aza_str(path)).at, NULL, NULL, AZA_NONE, &status, out, NULL, NULL) && status == 200;
}
static AzaStr no_slash(AzaStr s) { while (aza_ends(s, S("/"))) s.length--; return s; }

bool signin_discover(AzaArena *arena, AzaStr server, AzaStr *out, Problem *p) {
  pthread_mutex_lock(&flow.lock);
  uint64_t serial = advance();
  flow.found = false;
  pthread_mutex_unlock(&flow.lock);
  AzaStr hs = no_slash(aza_trim(server));
  if (!aza_starts(hs, S("http://")) && !aza_starts(hs, S("https://"))) hs = CAT(arena, S("https://"), hs);
  const AzaJson *v = NULL;
  // A server's name: its well-known says where the homeserver is.
  if (found(arena, hs, "/.well-known/matrix/client", &v)) hs = no_slash(text_or(str_at(aza_json_get(v, "m.homeserver"), "base_url"), hs));
  const AzaJson *versions = NULL, *login = NULL, *oauth = NULL;
  if (!found(arena, hs, "/_matrix/client/versions", &versions) || !aza_json_is(aza_json_get(versions, "versions"), AZA_LISTED)) return problem(p, INVALID, "No Matrix server at %.*s", AZA_ARG(server));
  const AzaJson *unstable = aza_json_get(versions, "unstable_features");
  bool syncs = aza_json_true(aza_json_get(unstable, "org.matrix.simplified_msc3575")), password = false;
  int status;
  request(arena, CAT(arena, hs, S("/_matrix/client/v3/login")).at, NULL, NULL, AZA_NONE, &status, &login, NULL, NULL);
  const AzaJson *flows = aza_json_get(login, "flows");
  if (aza_json_is(flows, AZA_LISTED)) AZA_EACH(f, flows) password |= text_is(str_at(f, "type"), "m.login.password");
  static const char *const paths[] = {"/_matrix/client/v1/auth_metadata", "/_matrix/client/unstable/org.matrix.msc2965/auth_metadata"};
  for (int i = 0; i < 2 && !oauth; i++) if (found(arena, hs, paths[i], &v) && str_at(v, "authorization_endpoint").at && str_at(v, "token_endpoint").at) oauth = v;
  pthread_mutex_lock(&flow.lock);
  bool good = still(serial, p);
  if (good) {
    aza_arena_wipe(&flow.arena), flow.arena = (AzaArena){0};
    flow.homeserver = aza_put_str(&flow.arena, hs), flow.oauth = oauth ? aza_json_read(&flow.arena, aza_put_str(&flow.arena, json_text(arena, oauth)), NULL) : NULL;
    flow.found = true, flow.syncs = syncs;
  }
  pthread_mutex_unlock(&flow.lock);
  AzaBuf b = {0};
  AzaJsonOut o = {.buf = &b};
  aza_json_open(&o), aza_json_key(&o, "homeserver"), aza_json_put_str(&o, hs), aza_json_key(&o, "slidingSync"), aza_json_put_bool(&o, syncs);
  aza_json_key(&o, "supportsOAuth"), aza_json_put_bool(&o, oauth), aza_json_key(&o, "supportsPassword"), aza_json_put_bool(&o, password), aza_json_close(&o);
  *out = aza_put_str(arena, aza_all(&b));
  aza_free(&b);
  return good;
}

// ---- in a browser

static AzaStr random_text(AzaArena *arena, size_t length) {
  uint8_t bytes[64];
  AzaBuf b = {0};
  aza_random(bytes, length), aza_add_base64(&b, aza_bytes(bytes, length), AZA_BASE64_URL);
  AzaStr s = aza_put_str(arena, aza_all(&b));
  aza_wipe(bytes, sizeof bytes), aza_free(&b);
  return s;
}

bool signin_browser(AzaArena *arena, AzaStr redirect, AzaStr client, AzaStr name, AzaStr on, AzaStr *out, Problem *p) {
  Target t;
  pthread_mutex_lock(&flow.lock);
  bool good = begin(arena, &t, p);
  if (good) t.serial = advance();
  pthread_mutex_unlock(&flow.lock);
  if (!good) return false;
  if (!t.oauth) return problem(p, INVALID, "This server doesn't offer OAuth sign-in");
  AzaStr registers = str_at(t.oauth, "registration_endpoint");
  if (!registers.at) return problem(p, INVALID, "This server doesn't register clients");
  AzaBuf b = {0};
  AzaJsonOut o = {.buf = &b};
  aza_json_open(&o), aza_json_key(&o, "client_name"), aza_json_put_str(&o, name), aza_json_key(&o, "client_uri"), aza_json_put_str(&o, client);
  aza_json_key(&o, "redirect_uris"), aza_json_open_list(&o), aza_json_put_str(&o, redirect), aza_json_close_list(&o);
  aza_json_key(&o, "application_type"), aza_json_put_text(&o, "web"), aza_json_key(&o, "token_endpoint_auth_method"), aza_json_put_text(&o, "none");
  aza_json_key(&o, "grant_types"), aza_json_put_raw(&o, S("[\"authorization_code\",\"refresh_token\"]")), aza_json_key(&o, "response_types"), aza_json_put_raw(&o, S("[\"code\"]")), aza_json_close(&o);
  const AzaJson *v = NULL;
  good = asked(arena, registers.at, "application/json", NULL, aza_all(&b), &v, p);
  aza_free(&b);
  if (!good) return false;
  AzaStr id = str_at(v, "client_id"), verifier = random_text(arena, 48), state = random_text(arena, 16), device = on;
  if (!id.at) return problem(p, INVALID, "The server registered no client");
  uint8_t hash[32];
  aza_sha256(verifier, hash);
  if (!device.length) {
    char letters[10];
    for (int i = 0; i < 10; i++) letters[i] = (char)('A' + aza_random_below(26));
    device = aza_put_str(arena, (AzaStr){letters, 10});
  }
  AzaStr at = str_at(t.oauth, "authorization_endpoint");
  AzaBuf challenge = {0}, url = {0}, query = {0};
  aza_add_base64(&challenge, aza_bytes(hash, 32), AZA_BASE64_URL);
  aza_add_pair(&query, "response_type", S("code")), aza_add_pair(&query, "response_mode", S("query")), aza_add_pair(&query, "client_id", id), aza_add_pair(&query, "redirect_uri", redirect);
  aza_add_pair(&query, "scope", CAT(arena, S("urn:matrix:client:api:* urn:matrix:client:device:"), device)), aza_add_pair(&query, "state", state);
  aza_add_pair(&query, "code_challenge", aza_all(&challenge)), aza_add_pair(&query, "code_challenge_method", S("S256"));
  aza_add(&url, at), aza_add_byte(&url, aza_find(at, S("?")) < 0 ? '?' : '&'), aza_add(&url, aza_all(&query));
  *out = aza_put_str(arena, aza_all(&url));
  aza_free(&challenge), aza_free(&url), aza_free(&query);
  pthread_mutex_lock(&flow.lock);
  good = still(t.serial, p);
  if (good) end_browser(), flow.client = aza_text(id), flow.verifier = aza_text(verifier), flow.state = aza_text(state), flow.redirect = aza_text(redirect), flow.device = aza_text(device);
  pthread_mutex_unlock(&flow.lock);
  return good;
}

static AzaStr decoded(AzaArena *arena, AzaStr s) {
  AzaBuf plain = {0}, b = {0};
  for (size_t i = 0; i < s.length; i++) aza_add_byte(&plain, s.at[i] == '+' ? ' ' : (uint8_t)s.at[i]);
  aza_from_url(&b, aza_all(&plain));
  AzaStr out = aza_put_str(arena, aza_all(&b));
  aza_free(&plain), aza_free(&b);
  return out;
}

bool signin_browser_back(AzaStr address, Problem *p) {
  AzaArena arena = {0};
  Target t = {0};
  AzaStr client, verifier, state, redirect, device;
  pthread_mutex_lock(&flow.lock);
  bool good = flow.client || problem(p, INVALID, "No sign-in in progress");
  if (good) {
    client = aza_put_str(&arena, aza_str(flow.client)), verifier = aza_put_str(&arena, aza_str(flow.verifier)), state = aza_put_str(&arena, aza_str(flow.state));
    redirect = aza_put_str(&arena, aza_str(flow.redirect)), device = aza_put_str(&arena, aza_str(flow.device));
    good = begin(&arena, &t, p);
    t.serial = advance();
  }
  pthread_mutex_unlock(&flow.lock);
  // Its answer is in the query, or behind the '#'.
  AzaStr code = AZA_NONE, came = AZA_NONE, error = AZA_NONE, says = AZA_NONE, behind = address, before = aza_split(&behind, S("#")), query = before;
  aza_split(&query, S("?"));
  AzaStr parts[] = {query, behind};
  for (int i = 0; i < 2 && good; i++) while (parts[i].at) {
    AzaStr value = aza_split(&parts[i], S("&")), key = aza_split(&value, S("="));
    if (!key.length) continue;
    key = decoded(&arena, key), value = decoded(&arena, text_or(value, S("")));
    if (text_is(key, "code")) code = value;
    else if (text_is(key, "state")) came = value;
    else if (text_is(key, "error")) error = value;
    else if (text_is(key, "error_description")) says = value;
  }
  if (good && error.at) good = problem(p, INVALID, "%.*s", AZA_ARG(text_is(error, "access_denied") ? S("Sign-in was cancelled") : text_or(says, error)));
  if (good && !(came.at && aza_same(came, state))) good = problem(p, INVALID, "That sign-in answer is for another sign-in");
  if (good && !code.at) good = problem(p, INVALID, "The sign-in answer had no code");
  const AzaJson *v = NULL, *who = NULL;
  AzaStr tokens = str_at(t.oauth, "token_endpoint"), access = AZA_NONE;
  if (good) {
    AzaBuf form = {0};
    aza_add_pair(&form, "grant_type", S("authorization_code")), aza_add_pair(&form, "code", code), aza_add_pair(&form, "redirect_uri", redirect);
    aza_add_pair(&form, "client_id", client), aza_add_pair(&form, "code_verifier", verifier);
    good = asked(&arena, tokens.at, "application/x-www-form-urlencoded", NULL, aza_all(&form), &v, p);
    aza_wipe(form.at, form.length), aza_free(&form);
    access = str_at(v, "access_token");
    if (good && !access.at) good = problem(p, INVALID, "No token came back");
  }
  if (good) good = asked(&arena, CAT(&arena, t.homeserver, S("/_matrix/client/v3/account/whoami")).at, NULL, CAT(&arena, S("Bearer "), access).at, AZA_NONE, &who, p);
  if (good) {
    Session s = {.homeserver = t.homeserver, .user = text_or(str_at(who, "user_id"), S("")), .device = text_or(str_at(who, "device_id"), device), .access = access, .refresh = str_at(v, "refresh_token"),
                 .issuer = text_or(str_at(t.oauth, "issuer"), S("")), .client = client, .token_at = tokens, .revoke_at = str_at(t.oauth, "revocation_endpoint"), .manage_at = str_at(t.oauth, "account_management_uri")};
    if (json_uint(aza_json_get(v, "expires_in"), &s.expires.n)) s.expires.is = true, s.expires.n = (uint64_t)aza_now_ms() + s.expires.n * 1000;
    good = accept(t.serial, session_new(&s), p);
  }
  aza_arena_wipe(&arena);
  return good;
}

// ---- with a password

bool signin_password(AzaStr user, AzaStr password, AzaStr device, AzaStr on, Problem *p) {
  AzaArena arena = {0};
  Target t = {0};
  pthread_mutex_lock(&flow.lock);
  bool good = begin(&arena, &t, p);
  if (good) t.serial = advance();
  pthread_mutex_unlock(&flow.lock);
  if (good) {
    AzaBuf b = {0};
    AzaJsonOut o = {.buf = &b};
    aza_room(&b, 512 + 6 * (user.length + password.length + device.length));  // so that it doesn't move and leave a password behind
    aza_json_open(&o), aza_json_key(&o, "type"), aza_json_put_text(&o, "m.login.password");
    aza_json_key(&o, "identifier"), aza_json_open(&o), aza_json_key(&o, "type"), aza_json_put_text(&o, "m.id.user"), aza_json_key(&o, "user"), aza_json_put_str(&o, aza_starts(user, S("@")) ? user : aza_trim(user)), aza_json_close(&o);
    aza_json_key(&o, "password"), aza_json_put_str(&o, password), aza_json_key(&o, "initial_device_display_name"), aza_json_put_str(&o, device), aza_json_key(&o, "refresh_token"), aza_json_put_bool(&o, true);
    if (on.length) aza_json_key(&o, "device_id"), aza_json_put_str(&o, on);
    aza_json_close(&o);
    const AzaJson *v = NULL;
    good = asked(&arena, CAT(&arena, t.homeserver, S("/_matrix/client/v3/login")).at, "application/json", NULL, aza_all(&b), &v, p);
    aza_wipe(b.at, b.length), aza_free(&b);
    Session s = {.homeserver = t.homeserver, .user = text_or(str_at(v, "user_id"), S("")), .device = text_or(str_at(v, "device_id"), S("")), .access = str_at(v, "access_token"), .refresh = str_at(v, "refresh_token")};
    if (good && !s.access.at) good = problem(p, INVALID, "No token came back");
    if (json_uint(aza_json_get(v, "expires_in_ms"), &s.expires.n)) s.expires.is = true, s.expires.n += (uint64_t)aza_now_ms();
    good = good && accept(t.serial, session_new(&s), p);
  }
  aza_arena_wipe(&arena);
  return good;
}

// ---- out

void session_end(const Session *s) {
  AzaArena arena = {0};
  int status;
  if (s->client.at && s->revoke_at.at) {
    AzaStr tokens[] = {s->access, s->refresh};
    static const char *const hints[] = {"access_token", "refresh_token"};
    for (int i = 0; i < 2; i++) if (tokens[i].at) {
      AzaBuf form = {0};
      aza_add_pair(&form, "token", tokens[i]), aza_add_pair(&form, "token_type_hint", aza_str(hints[i])), aza_add_pair(&form, "client_id", s->client);
      request(&arena, s->revoke_at.at, "application/x-www-form-urlencoded", NULL, aza_all(&form), &status, NULL, NULL, NULL);
      aza_wipe(form.at, form.length), aza_free(&form);
    }
  } else request(&arena, CAT(&arena, s->homeserver, S("/_matrix/client/v3/logout")).at, "application/json", CAT(&arena, S("Bearer "), s->access).at, S("{}"), &status, NULL, NULL, NULL);
  aza_arena_wipe(&arena);
}
