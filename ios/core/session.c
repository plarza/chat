// You: from the Keychain to an open account, through the background and back, and out again.
//
// Everything here is one state with the lock round it. Whatever takes time (the Keychain, the engine, the server) answers later and brings the number the account
// had when it was asked: another number, and nobody waits for that answer any more. `settle` compares how things are with how they should be and does the next step;
// it is called after each thing that happens, so that no order of events needs a case of its own.
//
// The store is in the app group, and iOS kills an app that is put to sleep with a lock on a file there (0xdead10cc). So while the app is away the account is closed,
// and the app is held awake for as long as any of its files is open.
#define Rect SystemRect                                       // two of them: the engine's is the one that is meant everywhere
#include <CoreFoundation/CoreFoundation.h>
#undef Rect
#include "session.h"
#include "host.h"
#include "task.h"

#include <stdio.h>
#include <stdlib.h>

static const char BEFORE[] = "account.before", UNREAD[] = "account.unread";   // a list of such, whose stores wait for who they belong to; one that couldn't be read
static const char ITEM[] = "account";                         // in the Keychain: {"folder":"chat/<UUID>","key":"<32 bytes, base64>"}, as the notifications read it
static const char REDIRECT[] = "network.aza.chat:/oauth/callback", SCHEME[] = "network.aza.chat", PAGE[] = "https://chat.aza.network";
static const char PRIVACY[] = "network.aza.chat.privacy";
static const char GATEWAY[] = "https://matrix.aza.network/_matrix/push/v1/notify";   // push/gateway.ts, whichever server you are on

enum { SPARE_S = 8, MOST_S = 32 };                            // of the time iOS gives: kept to close the files in, and the most that is waited for what is going out
enum { SAY_MS = 4096, AGAIN_MS = 4096 };                      // for "away" to be heard; until opening is tried once more

typedef enum { NO_ACCOUNT, OPENING, SAVING, HERE } Stands;
typedef enum { STAYS, SENDS, SAYS } Leaving;                  // away: what is going out goes, the server hears it, and then the files are closed
typedef struct { bool receipts, typing, presence; } Privacy;
typedef void (*SignedIn)(void *of, const char *problem);

// An account as the Keychain has it: where its store lies, the key to it, and whose it is, so that it is found again when they come back. The app before didn't write
// the last three down: they are added when it opens.
typedef struct { char *folder, *user, *device, *homeserver; uint8_t key[32]; } Place;
typedef AZA_LIST(Place) Places;

typedef struct Turn {
  struct Turn *next;
  char *key, *method, *json;
  Answered done;
  void *of;
  uint32_t account;
  bool asked;
} Turn;

static struct {
  You you;
  uint32_t account;
  Stands stands;
  Place at;                                                   // the account; also while it can't be opened, so that it can be signed out of
  bool fresh, old;                                            // it was signed in to just now and isn't in the Keychain yet; old: into a store that was here
  Place again;                                                // nobody is signed in, but this one was, and everything of theirs is here. It is the Keychain's
  Places before;                                              // those before it that are still here, the latest last
  Place on;                                                   // the one a sign-in that is under way goes on with
  char *server, *rather;                                      // the homeserver that was found last; who a sign-in is for, once that is known and it has to be done again
  bool keeps, safe;                                           // while when_ended is told: nothing is to be deleted; all the keys here are in the backup
  bool reading, out_after;                                    // the Keychain is being read; and you signed out meanwhile
  bool unlocking;
  int ending;                                                 // accounts that are over, whose files aren't gone yet

  bool front, paused, moving, held;                           // moving: the engine is closing or opening again
  Leaving leaving;
  uint64_t until;
  uint32_t leave_turn, retry_turn;
  bool retrying;
  int out;
  int work;                                                   // open though the app is away: a notification is answered
  bool late;                                                  // iOS's time is up: nothing is waited for any more
  int told;                                                   // what the server was told: -1 nothing, 0 away, 1 here
  uint32_t telling;
  bool heard;

  uint32_t finding, signing;
  SignedIn signed_in;
  void *signed_in_of;

  Privacy said, wanted;
  int wanting;
  char *token;
  bool push_due;

  Follow *follows[4];
  Turn *turns;
} S = {.front = true, .told = -1, .you = {.verified = -1, .other_devices = -1}};

typedef void (*Told)(void);
typedef void (*ToldSettings)(const AzaJson *settings);
typedef void (*ToldFront)(bool on);
static AZA_LIST(Told) opens, ends;
static AZA_LIST(ToldSettings) settings_told;
static AZA_LIST(ToldFront) fronts;

static AzaPool *files, *clock_;                                // one thread each: what is done to the Keychain is done in the order it was asked for
__attribute__((constructor)) static void make_threads(void) {   // neither starts before there is something to do
  files = aza_pool_new("chat files", 1);
  clock_ = aza_pool_new("chat clock", 1);
}

static void settle(void);
static void over(bool tell, bool kept, bool keeps);

const You *you(void) { return &S.you; }
bool you_keeps(void) { return S.keeps; }
uint32_t account_now(void) { return S.account; }
bool in_front(void) { return S.front; }
void when_open(void (*f)(void)) { AZA_PUSH(&opens, f); }
void when_ended(void (*f)(void)) { AZA_PUSH(&ends, f); }
void when_settings(void (*f)(const AzaJson *)) { AZA_PUSH(&settings_told, f); }
void when_front(void (*f)(bool)) { AZA_PUSH(&fronts, f); }

// ==== aside ========================================================================================

void run_aside(void (*work)(void *), void *of) { aza_run(files, work, of); }

static AZA_LIST(const void *) dropped;
static void drop_them(void *of) {
  az_lock();                                                  // whoever held it when they were given is through with them now
  typeof(dropped) them = dropped;
  dropped = (typeof(dropped)){};
  az_unlock();
  for (size_t i = 0; i < them.count; i++) aza_snap_drop(them.items[i]);
  free(them.items);
}
void let_go(const void *snap) {
  if (!snap) return;
  AZA_PUSH(&dropped, snap);
  if (dropped.count == 1) aza_run(files, drop_them, NULL);
}
const char *text_new(AzaStr s) {
  if (!s.at) return NULL;
  char *at = aza_snap_new(s.length + 1, NULL);
  memcpy(at, s.at, s.length);
  return at;
}
static bool set_text(const char **at, AzaStr s) {             // whether it is another
  if (!s.length) s = AZA_NONE;                                // a name or a picture that was taken away is an empty one to some servers
  if (!s.at == !*at && aza_same(aza_str(*at), s)) return false;
  let_go(*at);
  *at = text_new(s);
  return true;
}
static void unfollow_it(void *f) { unfollow(f); }
void unfollow_soon(Follow *f) { if (f) aza_run(files, unfollow_it, f); }

char *json_text(const char *text) {
  AzaBuf b = {};
  AzaJsonOut out = {.buf = &b};
  aza_json_put_text(&out, text);
  return b.at;
}

// ==== one after the other ==========================================================================

static void turn_answered(void *of, const char *problem, const AzaJson *answer);
static void turn_begins(Turn *t) {
  t->asked = true;
  ask(t->method, t->json, turn_answered, t);
}
static void turn_free(Turn *t) {
  free(t->key), free(t->method), free(t->json), free(t);
}
static Turn *turn_of(const char *key) {                       // the first of them
  for (Turn *t = S.turns; t; t = t->next) if (!strcmp(t->key, key)) return t;
  return NULL;
}
static void turn_answered(void *of, const char *problem, const AzaJson *answer) {
  Turn *t = of;
  bool ours = t->account == S.account;
  if (ours) for (Turn **at = &S.turns; *at; at = &(*at)->next) if (*at == t) { *at = t->next; break; }
  if (t->done) t->done(t->of, problem, answer);
  if (ours && t->account == S.account) {                      // it may have been the end of the account
    Turn *next = turn_of(t->key);
    if (next && !next->asked) turn_begins(next);
  }
  turn_free(t);
  busy(-1);
}
void ask_in_turn(const char *key, const char *method, const char *json, Answered done, void *of) {
  Turn *t = AZA_NEW(Turn);
  *t = (Turn){.key = aza_text(aza_str(key)), .method = aza_text(aza_str(method)), .json = aza_text(aza_str(json ? json : "")), .done = done, .of = of, .account = S.account};
  bool first = !turn_of(key);
  Turn **end = &S.turns;
  while (*end) end = &(*end)->next;
  *end = t;
  busy(1);                                                    // what was tapped goes out before the files are closed, or it would be taken back
  if (first) turn_begins(t);
}

// ==== whose store is where =========================================================================

static char *text_of(AzaStr s) { return s.length ? aza_text(s) : NULL; }
static void place_free(Place *p) {
  aza_wipe(p->key, sizeof p->key);
  free(p->folder), free(p->user), free(p->device), free(p->homeserver);
  *p = (Place){};
}
static Place place_copy(const Place *p) {
  Place c = {aza_text(aza_str(p->folder)), aza_text(aza_str(p->user)), aza_text(aza_str(p->device)), aza_text(aza_str(p->homeserver)), {}};
  memcpy(c.key, p->key, sizeof c.key);
  return c;
}
static bool place_read(const AzaJson *o, Place *out) {
  AzaStr where = aza_json_str(aza_json_get(o, "folder"));
  AzaBuf bytes = {};
  bool ok = where.length && aza_from_base64(&bytes, aza_json_str(aza_json_get(o, "key")), AZA_BASE64) && bytes.length == 32;
  if (ok) {
    *out = (Place){aza_text(where), text_of(aza_json_str(aza_json_get(o, "user"))), text_of(aza_json_str(aza_json_get(o, "device"))), text_of(aza_json_str(aza_json_get(o, "homeserver"))), {}};
    memcpy(out->key, bytes.at, 32);
  }
  if (bytes.at) aza_wipe(bytes.at, bytes.length);
  aza_free(&bytes);
  return ok;
}
static void place_write(AzaJsonOut *out, const Place *p) {
  AzaBuf key = {};
  aza_add_base64(&key, aza_bytes(p->key, 32), AZA_BASE64);
  aza_json_open(out);
  aza_json_key(out, "folder"), aza_json_put_text(out, p->folder);
  aza_json_key(out, "key"), aza_json_put_text(out, key.at);
  if (p->user) aza_json_key(out, "user"), aza_json_put_text(out, p->user);
  if (p->device) aza_json_key(out, "device"), aza_json_put_text(out, p->device);
  if (p->homeserver) aza_json_key(out, "homeserver"), aza_json_put_text(out, p->homeserver);
  aza_json_close(out);
  aza_wipe(key.at, key.length);
  aza_free(&key);
}
static void places_free(Places *l) {
  for (size_t i = 0; i < l->count; i++) place_free(&l->items[i]);
  free(l->items);
  *l = (Places){};
}
static bool places_drop(Places *l, const char *folder) {      // whether it was there
  for (size_t i = 0; i < l->count; i++) if (!strcmp(l->items[i].folder, folder)) {
    place_free(&l->items[i]);
    memmove(l->items + i, l->items + i + 1, (--l->count - i) * sizeof *l->items);
    return true;
  }
  return false;
}

// These wait for the Keychain: only aside.
static void secret_free(char *json) {
  if (json) aza_wipe(json, strlen(json));
  free(json);
}
static bool set_aside(const char *json) {                     // what can't be read isn't thrown away either
  return keychain_set(UNREAD, json) == KEYCHAIN_OK;
}
static bool item_write(const Place *p) {
  AzaBuf b = {};
  place_write(&(AzaJsonOut){.buf = &b}, p);
  bool ok = keychain_set(ITEM, b.at) == KEYCHAIN_OK;
  aza_wipe(b.at, b.length), aza_free(&b);
  return ok;
}
static bool places_read(Places *out) {                        // false: there may be some, but they can't be read now
  char *json = NULL;
  Keychain how = keychain_get(BEFORE, &json);
  bool ok = how == KEYCHAIN_NONE || how == KEYCHAIN_OK;
  if (how == KEYCHAIN_OK) {
    AzaArena arena = {};
    const AzaJson *all = aza_json_read(&arena, aza_str(json), NULL);
    Place p;
    AZA_EACH(o, all) if (place_read(o, &p)) AZA_PUSH(out, p);
    if (!aza_json_is(all, AZA_LISTED) || out->count != all->count) ok = set_aside(json);
    aza_arena_free(&arena);
  }
  secret_free(json);
  return ok;
}
static bool places_write(const Places *l) {
  if (!l->count) return keychain_delete(BEFORE) == KEYCHAIN_OK;
  AzaBuf b = {};
  AzaJsonOut out = {.buf = &b};
  aza_json_open_list(&out);
  for (size_t i = 0; i < l->count; i++) place_write(&out, &l->items[i]);
  aza_json_close_list(&out);
  bool ok = keychain_set(BEFORE, b.at) == KEYCHAIN_OK;
  aza_wipe(b.at, b.length), aza_free(&b);
  return ok;
}

static bool same_server(const char *a, const char *b) {
  size_t n = strlen(a), m = strlen(b);
  while (n && a[n - 1] == '/') n--;
  while (m && b[m - 1] == '/') m--;
  return n == m && !strncasecmp(a, b, n);
}
static bool names(const char *id, const char *typed) {        // "mira", "@mira" and "@mira:x.org" are all her
  if (*typed == '@') typed++;
  if (*id == '@') id++;
  size_t n = strchr(typed, ':') ? strlen(id) : strcspn(id, ":");
  return strlen(typed) == n && !strncasecmp(typed, id, n);
}
// Who a sign-in at the server that was found goes on as: only as the device it was does an account open its store again. `typed` NULL: that isn't known before, and
// if it is somebody else in the end, that store stays shut.
static const Place *place_for(const char *user, bool (*is)(const char *id, const char *typed)) {
  for (size_t i = 0; i <= S.before.count; i++) {
    const Place *p = i ? &S.before.items[S.before.count - i] : &S.again;
    if (p->folder && p->user && p->device && p->homeserver && S.server && same_server(p->homeserver, S.server) && (!user || is(p->user, user))) return p;
  }
  return NULL;
}
static bool same_id(const char *a, const char *b) { return !strcmp(a, b); }
static void choose(const char *typed) {
  place_free(&S.on);
  const Place *p = typed ? place_for(typed, names) : NULL;
  if (!p && S.rather) p = place_for(S.rather, same_id);
  if (!p && !typed) p = place_for(NULL, NULL);
  if (p) S.on = place_copy(p);
}
static void show_again(void) {
  set_text(&S.you.again, aza_str(S.again.user));
  set_text(&S.you.again_server, aza_str(S.again.homeserver));
  if (!S.again.folder) S.you.ended = false;
}

// ==== held awake ===================================================================================

static void awake(void) {
  bool open = S.stands == OPENING || S.stands == SAVING || (S.stands == HERE && (!S.paused || S.moving));
  bool need = !S.front && (open || S.ending > 0);
  if (need == S.held) return;
  S.held = need;
  if (need) host_hold_awake();
  else host_let_sleep();
}

// ==== in front and away ============================================================================

typedef struct { void (*then)(uint32_t turn); uint32_t turn; } Alarm;
static void rings(void *of) {
  Alarm *a = of;
  az_lock();
  a->then(a->turn);
  az_unlock();
  free(a);
}
static void alarm_in(uint64_t ms, void (*then)(uint32_t), uint32_t turn) {
  Alarm *a = AZA_NEW(Alarm);
  *a = (Alarm){then, turn};
  aza_run_later(clock_, ms ? (uint32_t)ms : 1, rings, a);
}
static void leave_rings(uint32_t turn) { if (turn == S.leave_turn) settle(); }
static void retry_rings(uint32_t turn) {
  if (turn != S.retry_turn) return;
  S.retrying = false;
  settle();
}

static void heard(void *of, const char *problem, const AzaJson *answer) {
  if ((uint32_t)(uintptr_t)of != S.telling) return;
  S.heard = true;
  settle();
}
// You are using the app, or it has gone to the background. The engine tells the server.
static void tell_here(bool on) {
  if (S.told == on) return;
  S.told = on;
  S.heard = false;
  ask("setActive", on ? "true" : "false", heard, (void *)(uintptr_t)++S.telling);
}

static void closed(void *of, const char *problem) {
  if (!account_is(of)) return;
  S.moving = false;
  S.paused = true;
  settle();
}
static void opened_again(void *of, const char *problem) {
  if (!account_is(of)) return;
  S.moving = false;
  if (problem) {
    aza_log("the account didn't open again");
    S.you.offline = true;
    az_wake();
    if (S.front || S.work > 0) {
      S.retrying = true;
      alarm_in(AGAIN_MS, retry_rings, ++S.retry_turn);
    }
  } else {
    S.paused = false;
    S.told = -1;                                              // the engine that was told is gone
  }
  settle();
}

static void settle(void) {
  if (S.stands != HERE || S.moving) { awake(); return; }
  if (S.front || (S.work > 0 && !S.late)) {
    if (S.leaving != STAYS) S.leaving = STAYS, S.leave_turn++;
    if (!S.paused) {
      if (S.front) tell_here(true);
    } else if (!S.retrying) {
      S.moving = true;
      awake();                                                // it may be away, with a notification to answer: before its files are open
      engine_resume(opened_again, account_of(S.account));
    }
  } else if (!S.paused) {
    awake();                                                  // before it is asked how long that may last
    uint64_t now = aza_ticks_ms();
    if (S.late) S.until = now;
    if (S.leaving == STAYS) {
      double left = S.late ? 0 : host_time_left() - SPARE_S;
      S.until = now + (uint64_t)((left < 0 ? 0 : left > MOST_S ? MOST_S : left) * 1000);
      S.leaving = SENDS;
      tell_here(false);
      if (S.out > 0 && S.until > now) alarm_in(S.until - now, leave_rings, ++S.leave_turn);
    }
    if (S.leaving == SENDS && (S.out <= 0 || now >= S.until)) {
      S.leaving = SAYS;
      if (S.until > now + SAY_MS) S.until = now + SAY_MS;
      if (!S.heard && S.until > now) alarm_in(S.until - now, leave_rings, ++S.leave_turn);
    }
    if (S.leaving == SAYS && (S.heard || now >= S.until)) {
      S.leaving = STAYS;
      S.leave_turn++;
      S.moving = true;
      engine_pause(closed, account_of(S.account));
    }
  }
  awake();
}

void busy(int by) {
  S.out += by;
  if (by < 0) settle();
}

void you_work(int by) {
  S.work += by;
  if (by > 0) S.late = false;
  settle();
}
void you_out_of_time(void) {
  if (S.front) return;
  S.late = true;
  settle();
}

static void push_say(void);
void you_front(bool on) {
  if (S.front == on) return;
  S.front = on;
  S.late = false;
  if (!on && S.retrying) S.retrying = false, S.retry_turn++;
  for (size_t i = 0; i < fronts.count; i++) fronts.items[i](on);
  if (on && S.stands == HERE && !S.paused && !S.moving) engine_wake();
  settle();
  if (on && S.push_due) push_say();
}

// ==== the account's state, as the engine says it ===================================================

static void show_privacy(void) {
  Privacy p = S.wanting ? S.wanted : S.said;
  S.you.receipts = p.receipts, S.you.typing = p.typing, S.you.presence = p.presence;
  az_wake();
}
static void settings_said(void *of, const AzaJson *s) {
  if (!account_is(of) || !aza_json_is(s, AZA_OBJECT)) return;
  const AzaJson *p = aza_json_get(s, "privacy");
  S.said = (Privacy){aza_json_true(aza_json_get(p, "readReceipts")), aza_json_true(aza_json_get(p, "typing")), aza_json_true(aza_json_get(p, "presence"))};
  S.you.known = true;
  show_privacy();
  for (size_t i = 0; i < settings_told.count && account_is(of); i++) settings_told.items[i](s);
}
static void session_said(void *of, const AzaJson *s) {
  if (!account_is(of) || !aza_json_is(s, AZA_OBJECT)) return;
  bool syncing = aza_json_true(aza_json_get(s, "syncing")), offline = aza_same(aza_json_str(aza_json_get(s, "sync")), AZA_STR("offline"));
  AzaStr name = aza_json_str(aza_json_get(s, "displayName"));
  if (!aza_trim(name).length) name = aza_str(S.you.id ? short_name(S.you.id) : NULL);   // as everybody without one is called
  bool other = set_text(&S.you.name, name);
  other |= set_text(&S.you.face, aza_json_str(aza_json_get(s, "avatarUrl")));
  other |= syncing != S.you.syncing || offline != S.you.offline;
  S.you.syncing = syncing, S.you.offline = offline;
  if (other) az_wake();
}
static void crypto_said(void *of, const AzaJson *s) {
  if (!account_is(of) || !aza_json_is(s, AZA_OBJECT)) return;
  AzaStr v = aza_json_str(aza_json_get(s, "verification")), r = aza_json_str(aza_json_get(s, "recovery"));
  const AzaJson *others = aza_json_get(s, "hasOtherDevices");
  S.you.verified = !v.length || aza_same(v, AZA_STR("unknown")) ? -1 : aza_same(v, AZA_STR("verified"));
  S.you.recovery = aza_same(r, AZA_STR("enabled")) ? RECOVERY_ON : aza_same(r, AZA_STR("disabled")) ? RECOVERY_OFF : aza_same(r, AZA_STR("incomplete")) ? RECOVERY_INCOMPLETE : RECOVERY_UNKNOWN;
  S.you.other_devices = aza_json_is_null(others) ? -1 : aza_json_true(others);
  const AzaJson *keys = aza_json_get(s, "keys");
  int64_t total = aza_json_int(aza_json_get(keys, "total"), -1), backed = aza_json_int(aza_json_get(keys, "backedUp"), 0);
  S.safe = total == 0 || (total > 0 && backed >= total && S.you.recovery == RECOVERY_ON);
  az_wake();
}
static void happened(void *of, RowsUpdate u, bool first) {    // without the lock
  bool gone = false, soft = false;
  RowsChange c;
  while (rows_next(&u, &c)) for (uint32_t i = 0; i < c.rows.count; i++) {
    if (!aza_same(rows_str(&c.rows, i, 0), AZA_STR("signedOut"))) continue;
    AzaArena arena = {};
    const AzaJson *how = aza_json_read(&arena, rows_str(&c.rows, i, 1), NULL);
    gone = true, soft |= !aza_json_is(aza_json_get(how, "soft"), AZA_FALSE);   // one that doesn't say deletes nothing
    aza_arena_free(&arena);
  }
  if (!gone) return;
  az_lock();
  if (account_is(of) && S.stands == HERE) {
    // Soft: only the session is over, and everything is still theirs. For good: what is also at the server goes; if this phone has the only key to something, or
    // something is still to go out, that isn't for a server to decide.
    bool asks = soft || !S.safe || S.out > 0;
    over(false, true, asks);
    if (asks) S.you.ended = !soft;
    else say_problem("Your server signed you out");
  }
  az_unlock();
}

static void privacy_said(void *of, const char *problem, const AzaJson *answer) {
  if (!account_is(of)) return;
  if (problem) say_problem(problem);
  if (--S.wanting == 0) show_privacy();                       // the last of them: what the account says counts again
}
void you_privacy(int receipts, int typing, int presence) {
  if (S.stands != HERE || !S.you.known) return;
  Privacy now = S.wanting ? S.wanted : S.said;
  S.wanted = (Privacy){receipts < 0 ? now.receipts : receipts, typing < 0 ? now.typing : typing, presence < 0 ? now.presence : presence};
  S.wanting++;
  show_privacy();
  AzaBuf b = {};
  AzaJsonOut out = {.buf = &b};
  aza_json_open(&out);
  aza_json_key(&out, "type"), aza_json_put_text(&out, PRIVACY);
  aza_json_key(&out, "content"), aza_json_open(&out);
  aza_json_key(&out, "readReceipts"), aza_json_put_bool(&out, S.wanted.receipts);
  aza_json_key(&out, "typing"), aza_json_put_bool(&out, S.wanted.typing);
  aza_json_key(&out, "presence"), aza_json_put_bool(&out, S.wanted.presence);
  aza_json_close(&out), aza_json_close(&out);
  ask_in_turn(PRIVACY, "setAccountData", b.at, privacy_said, account_of(S.account));
  aza_free(&b);
}

// ==== notifications while the app isn't open ========================================================

// The server gets a pusher for this phone's token that goes through Chat's own gateway, and tells it an event's id and nothing else: what it says is fetched and
// opened on the phone (ios/notifications). Set again with every start: the server keeps one per token, and a token can change.
static void pushed(void *of, const char *problem, const AzaJson *answer) {
  if (!account_is(of) || !problem) return;
  S.push_due = true;                                          // when the app is next in front
  if (S.front && !S.you.offline) say_problem(problem);
}
static AzaStr language(char *out, size_t size) {
  CFArrayRef all = CFLocaleCopyPreferredLanguages();
  bool ok = all && CFArrayGetCount(all) > 0 && CFStringGetCString(CFArrayGetValueAtIndex(all, 0), out, (CFIndex)size, kCFStringEncodingUTF8);
  if (all) CFRelease(all);
  return ok ? aza_str(out) : AZA_STR("en");
}
static void push_say(void) {
  if (S.stands != HERE || !S.token) return;
  S.push_due = false;
  char lang[64];
  AzaBuf b = {};
  AzaJsonOut out = {.buf = &b};
  aza_json_open(&out);
  aza_json_key(&out, "pushkey"), aza_json_put_text(&out, S.token);
  aza_json_key(&out, "kind"), aza_json_put_text(&out, "http");
  aza_json_key(&out, "app_id"), aza_json_put_text(&out, host_push_sandbox() ? "network.aza.chat.ios.dev" : "network.aza.chat.ios");
  aza_json_key(&out, "app_display_name"), aza_json_put_text(&out, "Chat");
  const char *device = host_device_name();
  aza_json_key(&out, "device_display_name"), aza_json_put_text(&out, device ? device : "iPhone");
  aza_json_key(&out, "lang"), aza_json_put_str(&out, language(lang, sizeof lang));
  aza_json_key(&out, "data"), aza_json_open(&out);
  aza_json_key(&out, "url"), aza_json_put_text(&out, GATEWAY);
  aza_json_key(&out, "format"), aza_json_put_text(&out, "event_id_only");
  aza_json_close(&out);
  aza_json_key(&out, "append"), aza_json_put_bool(&out, false);
  aza_json_close(&out);
  ask_server("POST", "/_matrix/client/v3/pushers/set", b.at, pushed, account_of(S.account));
  aza_free(&b);
}
static void token_came(const char *hex) {
  if (!hex || !*hex) return;
  free(S.token);
  S.token = aza_text(aza_str(hex));
  push_say();
}

// ==== opening ======================================================================================

static char *path_of(const char *folder) {
  AzaBuf b = {};
  aza_add_format(&b, "%s/%s", host_folder(), folder);
  return b.at;
}
static void is_now(YouAre are, const char *why) {
  S.you.are = are;
  S.you.why = why;
  az_wake();
}
static void could_not(const char *problem) {
  // Never signs you out by itself: a store that fails to open for a moment keeps your keys. Signing out is offered.
  is_now(YOU_FAILED, problem_offline(problem) ? "Can't reach the server" : "Chat couldn't open your chats");
}
static void sign_in_ends(const char *problem) {
  SignedIn done = S.signed_in;
  S.signed_in = NULL;
  if (done) done(S.signed_in_of, problem);
}

static void ready(void) {
  uint32_t n = S.account;
  S.stands = HERE;
  S.fresh = S.paused = S.moving = S.retrying = false;
  S.leaving = STAYS;
  S.told = -1;
  ChatEngine *e = engine_now();
  if (e) {
    set_text(&S.you.id, aza_str(chat_user(e)));
    set_text(&S.you.device, aza_str(chat_device(e)));
    set_text(&S.you.homeserver, aza_str(chat_homeserver(e)));
    if (!S.you.name && S.you.id) set_text(&S.you.name, aza_str(short_name(S.you.id)));   // until the engine says it
  }
  place_free(&S.again), place_free(&S.on);
  free(S.rather), S.rather = NULL;
  show_again();
  S.old = S.safe = false;
  is_now(YOU_READY, NULL);
  S.follows[0] = follow_state("settings", settings_said, account_of(n));
  S.follows[1] = follow_state("session", session_said, account_of(n));
  S.follows[2] = follow_state("crypto", crypto_said, account_of(n));
  S.follows[3] = follow("events", happened, account_of(n));
  for (size_t i = 0; i < opens.count; i++) {
    opens.items[i]();
    if (S.account != n) return;
  }
  host_ask_to_notify(token_came);
  sign_in_ends(NULL);
  if (S.account == n) settle();
}

// Written down in the Keychain. It holds one account, and the key to any other store is nowhere else: so whoever is there already is moved to the list before
// they are written over, and nothing goes on if that fails.
typedef struct { uint32_t account; bool only_names; Place at; } Kept;   // only_names: it is there already, and whose it is is added
static void save_it(void *of) {
  Kept *k = of;
  char *was = NULL;
  Keychain how = keychain_get(ITEM, &was);
  AzaArena arena = {};
  Place old = {};
  Places before = {};
  bool ok = how == KEYCHAIN_OK || how == KEYCHAIN_NONE, listed = false, twice = false;
  if (how == KEYCHAIN_OK && !place_read(aza_json_read(&arena, aza_str(was), NULL), &old)) ok = set_aside(was);
  aza_arena_free(&arena);
  bool same = old.folder && !strcmp(old.folder, k->at.folder);
  if (k->only_names) {
    if (same) item_write(&k->at);                             // else it is gone meanwhile
  } else {
    listed = places_read(&before);
    ok &= listed;
    if (ok && old.folder && !same) {
      places_drop(&before, old.folder);
      Place moved = place_copy(&old);
      AZA_PUSH(&before, moved);
      ok = places_write(&before);
    }
    ok = (ok && item_write(&k->at)) || same;
  }
  az_lock();
  if (!k->only_names) {
    bool wanted = k->account == S.account && S.stands == SAVING;
    if (!wanted && ok) {                                      // given up meanwhile: as it was
      if (was && !same) keychain_set(ITEM, was);
      else if (!was) keychain_delete(ITEM);
      if (old.folder) places_drop(&before, old.folder);
    } else if (ok) twice = places_drop(&before, k->at.folder);
    if (listed) {
      places_free(&S.before);
      S.before = before, before = (Places){};
    }
    if (wanted && ok) ready();
    else if (wanted) {
      // An account that would be gone with the next start is none: better said now than found out then.
      SignedIn done = S.signed_in;
      S.signed_in = NULL;
      over(!S.old, false, S.old);
      if (done) done(S.signed_in_of, "Chat couldn’t access the saved account");
    }
  }
  az_unlock();
  // Only now does the list let go of it: a sign-in that is given up while it is written down would leave its key nowhere. Twice is no harm: what the item says counts.
  if (twice) {
    places_free(&before);
    if (places_read(&before) && places_drop(&before, k->at.folder)) places_write(&before);
  }
  places_free(&before), place_free(&old), place_free(&k->at);
  secret_free(was);
  free(k);
}
static void save(bool only_names) {
  Kept *k = AZA_NEW(Kept);
  *k = (Kept){S.account, only_names, place_copy(&S.at)};
  aza_run(files, save_it, k);
}

static void store_gone(void *of, const ChatProblem *problem, ChatBytes *answer) {   // without the lock
  chat_bytes_drop(answer);
  az_lock();
  S.ending--;
  awake();
  az_unlock();
}
static void files_closed(void *path, const char *problem);
static void delete_store(char *path) {                        // S.ending counts it already
  chat_delete_stores(path, store_gone, NULL);
  free(path);
}

static void open_it(bool fresh);
static void place_new(void) {
  uint8_t id[16];
  aza_random(id, sizeof id);
  id[6] = (id[6] & 15) | 0x40, id[8] = (id[8] & 63) | 0x80;
  AzaBuf b = {};
  aza_add_text(&b, "chat/");
  for (int i = 0; i < 16; i++) aza_add_format(&b, "%s%02X", i == 4 || i == 6 || i == 8 || i == 10 ? "-" : "", id[i]);
  place_free(&S.at);
  S.at.folder = b.at;
  aza_random(S.at.key, sizeof S.at.key);
}
static bool whose_is(char **at, const char *now) {            // whether that wasn't written down
  if (!now || (*at && !strcmp(*at, now))) return false;
  free(*at);
  *at = aza_text(aza_str(now));
  return true;
}
static void opened(void *of, const char *problem) {
  if (!account_is(of) || S.stands != OPENING) return;
  if (!problem) {
    ChatEngine *e = engine_now();
    bool news = false;
    if (e) {
      news = whose_is(&S.at.user, chat_user(e));
      news |= whose_is(&S.at.device, chat_device(e));
      news |= whose_is(&S.at.homeserver, chat_homeserver(e));
    }
    if (S.fresh) {
      S.stands = SAVING;                                      // kept only once its store is open, and nothing is shown before it is kept
      save(false);
      return;
    }
    if (news) save(true);
    ready();
    return;
  }
  aza_log("the account didn't open");
  S.stands = NO_ACCOUNT;
  S.account++;
  if (S.fresh && S.old && aza_starts(aza_str(problem), AZA_STR("This store belongs to another"))) {
    // It is somebody else who signed in, or another device (sdk/src/account.rs). Nothing of that store was touched; the sign-in waits for one of its own.
    S.old = false;
    place_new();
    open_it(true);
    return;
  }
  if (S.fresh) {
    if (!S.old) {
      S.ending++;
      delete_store(path_of(S.at.folder));
    }
    place_free(&S.at);
    S.fresh = S.old = false;
    is_now(YOU_SIGNED_OUT, NULL);
    sign_in_ends(problem);
  } else if (!strcmp(problem, "Not signed in")) {             // its messages and encryption keys may still be there: nothing is deleted, and it waits for them
    place_free(&S.again);
    if (S.at.user) S.again = S.at, S.at = (Place){};
    else place_free(&S.at);                                   // the Keychain still has it
    show_again();
    is_now(YOU_SIGNED_OUT, NULL);
  } else could_not(problem);
  awake();
}
static void open_it(bool fresh) {                             // S.at
  S.account++;
  S.stands = OPENING;
  S.fresh = fresh;
  char *path = path_of(S.at.folder);
  awake();                                                    // before its files are open, not after
  engine_open(path, S.at.key, true, opened, account_of(S.account));
  free(path);
}

// ==== booting ======================================================================================

static void unlocked(void) {
  S.unlocking = false;
  you_boot();
}
static void read_keychain(void *of) {
  char *json = NULL;
  Keychain how = keychain_get(ITEM, &json);
  if (how == KEYCHAIN_LOCKED) {
    // iOS can start the app before the phone was first unlocked. The account can't be read until then, which isn't the same as there being none. And once more: it
    // may have been unlocked in between, and then nobody says so.
    az_lock();
    bool listens = S.unlocking;
    S.unlocking = true;
    az_unlock();
    if (!listens) host_when_unlocked(unlocked);
    how = keychain_get(ITEM, &json);
  }
  Place at = {};
  Places before = {};
  AzaArena arena = {};
  bool ok = how == KEYCHAIN_OK && json && place_read(aza_json_read(&arena, aza_str(json), NULL), &at);
  aza_arena_free(&arena);
  secret_free(json);
  if (how != KEYCHAIN_LOCKED && places_read(&before) && ok) places_drop(&before, at.folder);
  az_lock();
  places_free(&S.before);
  S.before = before;
  S.reading = false;
  bool out = S.out_after;
  S.out_after = false;
  if (S.stands == NO_ACCOUNT) {
    if (ok) {
      place_free(&S.at);
      S.at = at, at = (Place){};
    }
    if (out) {
      if (ok) open_it(false);                                 // only from an open one can the server be told
      over(true, true, false);
    } else if (ok) {
      is_now(YOU_OPENING, NULL);
      open_it(false);
    } else if (how == KEYCHAIN_NONE) is_now(YOU_SIGNED_OUT, NULL);
    else if (how != KEYCHAIN_LOCKED) could_not(NULL);
  }
  az_unlock();
  place_free(&at);
}
void you_boot(void) {
  static bool once;
  if (!once) once = true, rooms_start(), people_start();
  if (S.reading || S.stands != NO_ACCOUNT || (S.you.are != YOU_BOOTING && S.you.are != YOU_FAILED)) return;
  S.reading = true;
  aza_run(files, read_keychain, NULL);
}

// ==== signing in ===================================================================================

typedef struct { uint32_t turn; char *server; void (*found)(void *, const char *, HowToSignIn); void *of; } Finding;
static void server_found(void *of, const ChatProblem *problem, ChatBytes *answer) {   // without the lock
  Finding *f = of;
  AzaArena arena = {};
  const AzaJson *d = answer ? aza_json_read(&arena, aza_bytes(chat_bytes_at(answer), chat_bytes_length(answer)), NULL) : NULL;
  HowToSignIn how = {aza_json_true(aza_json_get(d, "supportsOAuth")), aza_json_true(aza_json_get(d, "supportsPassword"))};
  const AzaJson *sliding = aza_json_get(d, "slidingSync");
  char why[320] = "";
  if (problem) snprintf(why, sizeof why, "No Matrix server at %.200s", f->server);
  else if (aza_json_is(sliding, AZA_FALSE)) snprintf(why, sizeof why, "%.200s doesn't support sliding sync", f->server);
  else if (!how.oauth && !how.password) snprintf(why, sizeof why, "%.200s has no sign-in this app supports", f->server);
  az_lock();
  bool late = f->turn != S.finding || (problem && problem->cancelled);
  if (!late) free(S.server), S.server = text_of(aza_json_str(aza_json_get(d, "homeserver")));
  f->found(f->of, late ? "" : *why ? why : NULL, how);
  az_unlock();
  aza_arena_free(&arena);
  chat_bytes_drop(answer);
  free(f->server), free(f);
}
void sign_in_find(const char *server, void (*found)(void *, const char *, HowToSignIn), void *of) {
  Finding *f = AZA_NEW(Finding);
  *f = (Finding){++S.finding, aza_text(aza_trim(aza_str(server ? server : ""))), found, of};
  chat_discover(f->server, server_found, f);
}

static void nobody_asks(void *of, const char *problem) {}
// One at a time: whoever signs in anew has given up the one before. `turn` is which.
static bool sign_in_begins(SignedIn done, void *of) {
  if (S.stands != NO_ACCOUNT || S.reading) {
    if (done) done(of, "");
    return false;
  }
  sign_in_ends("");
  S.signing++;
  S.signed_in = done ? done : nobody_asks;
  S.signed_in_of = of;
  return true;
}
static void sign_in_fails(const char *problem) {
  is_now(YOU_SIGNED_OUT, NULL);
  sign_in_ends(problem);
}
static bool sign_in_is(const void *of) { return (uint32_t)(uintptr_t)of == S.signing && S.signed_in && S.stands == NO_ACCOUNT; }

// It was somebody else than was thought, whose store is here too, and opens only for the device they had. This session is given back, and the next goes on as that.
static void not_as_this(const char *user) {
  free(S.rather), S.rather = aza_text(aza_str(user));
  char *path;
  place_new();
  path = path_of(S.at.folder);
  S.ending++;
  awake();
  engine_open(path, S.at.key, false, NULL, NULL);
  engine_end(true, files_closed, path);
  place_free(&S.at);
  AzaBuf why = {};
  aza_add_format(&why, "Sign in once more as %s: your messages from before are still here", user);
  sign_in_fails(why.at);
  aza_free(&why);
}
static void signed_in(void *of, const ChatProblem *problem, ChatBytes *answer) {   // without the lock
  AzaArena arena = {};
  const AzaJson *who = answer ? aza_json_read(&arena, aza_bytes(chat_bytes_at(answer), chat_bytes_length(answer)), NULL) : NULL;
  const char *user = aza_json_str(aza_json_get(who, "userId")).at, *device = aza_json_str(aza_json_get(who, "deviceId")).at;
  chat_bytes_drop(answer);
  char why[512];
  if (problem) problem_words(problem, why, sizeof why);
  az_lock();
  if (sign_in_is(of)) {
    if (problem) sign_in_fails(why);
    else if (user && (!S.on.user || strcmp(S.on.user, user)) && place_for(user, same_id)) not_as_this(user);
    else {
      S.old = S.on.folder && (!user || !strcmp(S.on.user, user)) && (!device || !strcmp(S.on.device, device));
      if (S.old) place_free(&S.at), S.at = place_copy(&S.on);
      else place_new();
      open_it(true);                                          // behind the account before it, which may still be telling its server
    }
  }
  az_unlock();
  aza_arena_free(&arena);
}
static void page_done(void *of, const char *callback, const char *problem) {
  if (!sign_in_is(of)) return;
  if (!callback || !*callback) {
    chat_oauth_abort();
    sign_in_fails(problem ? problem : "");
    return;
  }
  is_now(YOU_SIGNING_IN, NULL);
  chat_oauth_finish(callback, signed_in, of);
}
static void page_known(void *of, const ChatProblem *problem, ChatBytes *answer) {   // without the lock
  AzaArena arena = {};
  AzaStr url = answer ? aza_trim(aza_bytes(chat_bytes_at(answer), chat_bytes_length(answer))) : AZA_NONE;
  if (aza_starts(url, AZA_STR("\""))) url = aza_json_str(aza_json_read(&arena, url, NULL));
  const char *text = aza_put_text(&arena, url);
  size_t scheme = !text ? 0 : !strncasecmp(text, "https://", 8) ? 8 : !strncasecmp(text, "http://", 7) ? 7 : 0;
  bool good = scheme && text[scheme] && !strchr("/?#", text[scheme]);
  char why[512];
  if (problem) problem_words(problem, why, sizeof why);
  az_lock();
  if (!sign_in_is(of)) { if (!problem) chat_oauth_abort(); }
  else if (problem) sign_in_fails(why);
  else if (!good) {
    chat_oauth_abort();
    sign_in_fails("Couldn’t open the sign-in window");
  } else host_web_sign_in(text, SCHEME, page_done, of);
  az_unlock();
  aza_arena_free(&arena);
  chat_bytes_drop(answer);
}
void sign_in_web(void (*done)(void *, const char *), void *of) {
  if (!sign_in_begins(done, of)) return;
  choose(NULL);
  if (S.on.device) chat_oauth_start_on(REDIRECT, PAGE, "Chat", S.on.device, page_known, account_of(S.signing));
  else chat_oauth_start(REDIRECT, PAGE, "Chat", page_known, account_of(S.signing));
}
void sign_in_password(const char *user, const char *password, void (*done)(void *, const char *), void *of) {
  if (!sign_in_begins(done, of)) return;
  is_now(YOU_SIGNING_IN, NULL);
  char *name = aza_text(aza_trim(aza_str(user ? user : "")));
  choose(name ? name : "");
  if (S.on.device) chat_password_on(name, password ? password : "", "Chat on iPhone", S.on.device, signed_in, account_of(S.signing));
  else chat_password(name, password ? password : "", "Chat on iPhone", signed_in, account_of(S.signing));
  free(name);
}

// ==== signing out ==================================================================================

typedef struct { uint32_t account; char *folder; } Forgets;
static void forget_it(void *of) {
  Forgets *f = of;
  Places before = {};
  bool gone = keychain_delete(ITEM) == KEYCHAIN_OK;
  // It may be in the list as well: whoever is there is moved to it before a sign-in is written down, and comes back if that is given up.
  if (f->folder && places_read(&before) && places_drop(&before, f->folder)) gone &= places_write(&before);
  places_free(&before);
  az_lock();
  if (f->folder) places_drop(&S.before, f->folder);
  if (!gone && account_is(account_of(f->account)) && S.stands == NO_ACCOUNT && !S.signed_in) {
    is_now(YOU_FAILED, "Chat couldn’t remove the saved account");
    say_problem("Chat couldn’t access the saved account");
  }
  az_unlock();
  free(f->folder), free(f);
}
static void files_closed(void *path, const char *problem) { delete_store(path); }   // the engine did it if it told the server; what isn't there any more is no trouble

static void only_closed(void *of, const char *problem) {
  S.ending--;
  awake();
}

// The account is over. What you see is gone at once, and its key from the Keychain; the server may take seconds, and then the files go. `tell` it to the server;
// `kept`: it is in the Keychain. `keeps`: only the session is over. The files are closed and stay, with the key, and they are asked to sign in again.
static void over(bool tell, bool kept, bool keeps) {
  uint32_t n = ++S.account;
  bool fresh = S.fresh;
  S.stands = NO_ACCOUNT;
  S.leave_turn++, S.retry_turn++, S.telling++;
  S.leaving = STAYS;
  S.paused = S.moving = S.retrying = S.fresh = S.old = S.push_due = false;
  S.wanting = 0;
  S.keeps = keeps || fresh;                                   // one that never opened had nothing here: what lies there is somebody else's
  if (keeps) drafts_flush();                                  // before anybody forgets what is being written, or waits to go out
  Turn *turns = S.turns;
  S.turns = NULL;
  for (int i = 0; i < 4; i++) unfollow_soon(S.follows[i]), S.follows[i] = NULL;
  let_go(S.you.id), let_go(S.you.device), let_go(S.you.homeserver), let_go(S.you.name), let_go(S.you.face), let_go(S.you.again), let_go(S.you.again_server);
  S.you = (You){.verified = -1, .other_devices = -1, .ended = S.you.ended};

  if (kept && !keeps) {
    Forgets *f = AZA_NEW(Forgets);
    *f = (Forgets){n, S.at.folder ? aza_text(aza_str(S.at.folder)) : NULL};
    aza_run(files, forget_it, f);
  }
  if (S.at.folder) {
    S.ending++;
    awake();
    if (keeps) {
      engine_end(false, only_closed, NULL);
      if (!fresh) place_free(&S.again), S.again = S.at, S.at = (Place){};
    } else engine_end(tell, files_closed, path_of(S.at.folder));   // one that couldn't be opened is tried once more: only from an open one can the server be told
    place_free(&S.at);
  }
  show_again();
  is_now(YOU_SIGNED_OUT, NULL);
  awake();

  for (size_t i = 0; i < ends.count; i++) ends.items[i]();
  S.keeps = false;
  while (turns) {
    Turn *t = turns;
    turns = t->next;
    if (t->asked) continue;                                   // the engine answers it, and then it goes
    if (t->done) t->done(t->of, "Signed out", NULL);
    turn_free(t);
    busy(-1);
  }
  if (S.account == n) sign_in_ends("");
}
void you_sign_out(void) {
  if (S.reading) { S.out_after = true; return; }
  if (S.stands == NO_ACCOUNT && S.you.are != YOU_FAILED) return;
  if (S.fresh) over(!S.old, false, S.old);                    // a sign-in that is given up: the Keychain has somebody else, or nobody
  else over(true, true, false);
}
void you_forget(void) {
  if (S.stands != NO_ACCOUNT || S.reading || !S.again.folder) return;
  place_free(&S.at);
  S.at = S.again, S.again = (Place){};
  over(false, true, false);
}
