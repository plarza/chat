// Whether this device is trusted: verifying with another one, the recovery key, and another identity. The engine does it (sdk/src/crypto); this knows where it is at.
//
// Nothing here writes a key, a code or who asked anywhere: not to a log, not to the disk.
#include "yours.h"
#include "feel.h"
#include "host.h"
#include "task.h"
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

void (*trust_shows)(void);

static Trust now;
static bool shown;                                            // it is on the screen: what is heard of one that isn't, only counts if it begins
static char flow[256], ended[256];                            // which one it is, and the last that was left: what is still said of that one comes too late
static uint32_t account;                                      // another number: another account, and nothing that was asked before is an answer
static Follow *follows, *follows_keys;

static void *mine(void) { return (void *)(uintptr_t)account; }
static bool is_mine(void *of) { return (uint32_t)(uintptr_t)of == account; }

static char *quoted(const char *s) {
  AzaBuf b = {};
  AzaJsonOut out = {.buf = &b};
  aza_json_put_text(&out, s);
  return b.at;
}
static void copy(char *to, size_t room, AzaStr s) { az_copy_text(to, room, s.at ? s.at : ""); }

// ==== verifying ====================================================================================

const Trust *trust(void) { return &now; }
static bool over(TrustStep s) { return s == TRUST_NONE || s >= TRUST_DONE; }
bool trust_goes(void) { return !over(now.step); }
static void at(TrustStep s) {
  if (s != TRUST_READY) now.qr_length = 0;
  now.step = s;
  now.turn++;
  az_wake();
}
static void begins(void) {
  shown = true;
  if (trust_shows) trust_shows();
}

static void heard(void *of, const AzaJson *s) {
  AzaStr step = aza_json_str_at(s, "step");
#define IS(name) aza_same(step, AZA_STR(name))
  if (IS("incoming")) {
    char id[sizeof flow];
    copy(id, sizeof id, aza_json_str_at(s, "request.flowId"));
    if (!over(now.step) || (*id && !strcmp(id, ended))) return;
    memcpy(flow, id, sizeof flow);
    AzaStr who = aza_json_str_at(s, "request.senderId"), name = aza_json_str_at(s, "request.deviceName");
    now.person = who.length && you()->id && !aza_same(who, aza_str(you()->id));
    if (now.person) {
      char id_[256];
      copy(id_, sizeof id_, who);
      az_copy_text(now.asker, sizeof now.asker, short_name(id_));
    } else copy(now.asker, sizeof now.asker, name.length ? name : aza_json_str_at(s, "request.deviceId"));
    at(TRUST_ASKED);
    az_felt(AZ_TICK);
    begins();
    return;
  }
  if (!shown) return;
  if (IS("requesting")) {
    if (now.step != TRUST_ASKING) at(TRUST_ASKING);
  } else if (IS("ready")) {
    const AzaJson *qr = aza_json_get(s, "qr");
    now.qr_length = 0;
    if (qr && qr->count <= sizeof now.qr) AZA_EACH(n, qr) now.qr[now.qr_length++] = (uint8_t)aza_json_int(n, 0);
    at(TRUST_READY);
  } else if (IS("waiting")) at(TRUST_WAITS);
  else if (IS("qrScanned")) {
    if (now.step != TRUST_SCANNED) az_felt(AZ_TICK);
    at(TRUST_SCANNED);
  } else if (IS("sas")) {
    const AzaJson *emoji = aza_json_get(s, "emojis"), *numbers = aza_json_get(s, "decimals");
    if (emoji && emoji->count) {
      bool first = now.step != TRUST_EMOJI;
      now.emoji_count = 0;
      AZA_EACH(e, emoji) {
        if (now.emoji_count == 8) break;
        copy(now.emoji[now.emoji_count].symbol, sizeof now.emoji->symbol, aza_json_str_at(e, "symbol"));
        copy(now.emoji[now.emoji_count++].name, sizeof now.emoji->name, aza_json_str_at(e, "description"));
      }
      at(TRUST_EMOJI);
      if (first) az_felt(AZ_TICK);
    } else if (numbers && numbers->count == 3) {
      for (int i = 0; i < 3; i++) now.numbers[i] = (int)aza_json_int(aza_json_at(numbers, (size_t)i), 0);
      at(TRUST_NUMBERS);
    } else at(TRUST_WAITS);
  } else if (IS("done")) {
    if (now.step != TRUST_DONE) az_felt(AZ_DONE);
    at(TRUST_DONE);
  } else if (IS("cancelled")) {
    if (over(now.step)) return;
    AzaStr why = aza_json_str_at(s, "reason");                // matrix-sdk's own words for each code: the code itself isn't said
    bool late = aza_find(why, AZA_STR("timed out")) >= 0, differs = aza_find(why, AZA_STR("did not match")) >= 0;
    if (late || differs) az_felt(AZ_NO);
    at(late ? TRUST_LATE : differs ? TRUST_DIFFERS : TRUST_CANCELLED);
  } else if (IS("failed")) {
    az_felt(AZ_NO);
    at(TRUST_FAILED);
  }
#undef IS
}

static void went(void *of, const char *problem, const AzaJson *answer) {
  if (!problem || !is_mine(of) || !shown || over(now.step)) return;
  az_felt(AZ_NO);
  at(TRUST_FAILED);
}
static void run(const char *method, const char *json) { ask(method, json, went, mine()); }

void trust_ask(void) {
  if (trust_goes()) return begins();
  now.asker[0] = 0;
  now.person = false;
  flow[0] = 0;
  at(TRUST_ASKING);
  begins();
  run("requestVerification", NULL);
}
// Each only from the step it belongs to: two touches in one frame are one, and one that comes too late is none.
void trust_accept(void) {
  if (now.step != TRUST_ASKED) return;
  at(TRUST_WAITS);
  run("acceptVerification", NULL);
}
void trust_emoji(void) {
  if (now.step != TRUST_READY) return;
  at(TRUST_WAITS);
  run("startSas", NULL);
}
void trust_matches(bool same) {
  if (now.step != TRUST_EMOJI && now.step != TRUST_NUMBERS) return;
  at(TRUST_WAITS);
  run("confirmSas", same ? "true" : "false");
}
void trust_scanned(bool said) {
  if (now.step != TRUST_SCANNED) return;
  if (!said) {
    ask_quietly("cancelVerification", NULL);
    az_felt(AZ_NO);
    return at(TRUST_DIFFERS);
  }
  at(TRUST_WAITS);
  run("confirmQr", NULL);
}
static void read_code(void *of, const char *problem, const AzaJson *answer) {
  if (!problem || !is_mine(of) || !shown || now.step != TRUST_WAITS) return;
  at(TRUST_READY);                                            // it goes on as it was: ours can still be read, or another one tried
  say_problem("That isn’t the code on your other device");
}
void trust_scan(const void *code, size_t length) {
  if (now.step != TRUST_READY || !code || !length || length > 4096) return;
  AzaBuf b = {};
  AzaJsonOut out = {.buf = &b};
  aza_json_open_list(&out);
  for (size_t i = 0; i < length; i++) aza_json_put_int(&out, ((const uint8_t *)code)[i]);
  aza_json_close_list(&out);
  int kept = now.qr_length;
  at(TRUST_WAITS);
  now.qr_length = kept;
  ask("scanQr", b.at, read_code, mine());
  aza_free(&b);
}
void trust_end(void) {
  bool goes = trust_goes(), any = shown;
  shown = false;
  memcpy(ended, flow, sizeof ended);
  aza_wipe(now.qr, sizeof now.qr);
  at(TRUST_NONE);
  if (any) ask_quietly(goes ? "cancelVerification" : "dismissVerification", NULL);
}

// ==== the recovery key =============================================================================

static KeyMade made;
static char *made_key, made_step[64];

const KeyMade *key_made(void) { return &made; }
static void key_changed(void) {
  made.turn++;
  az_wake();
}
void key_put_away(void) {
  if (made_key) aza_wipe(made_key, strlen(made_key));
  free(made_key);
  made.key = made_key = NULL;
  key_changed();
}
static void key_came(void *of, const char *problem, const AzaJson *answer) {
  if (!is_mine(of)) return;
  made.busy = false;
  made.step = NULL;
  AzaStr key = aza_json_str(answer);
  if (problem || !key.length) say_problem(problem ? problem : "No key was made. Try again");
  else {
    key_put_away();
    made.key = made_key = aza_text(key);
    az_felt(AZ_DONE);
  }
  key_changed();
}
void key_make(bool another) {
  if (made.busy) return;
  made.busy = true;
  made.step = NULL;
  made.done = made.of = 0;
  key_changed();
  ask(another ? "resetRecoveryKey" : "enableRecovery", NULL, key_came, mine());
}
static void keys_heard(void *of, const AzaJson *s) {          // the `crypto` topic, for how far the backup is: the rest of it is session.c's
  const AzaJson *e = aza_json_get(s, "enabling");
  if (!made.busy || aza_json_is_null(e)) return;
  copy(made_step, sizeof made_step, aza_json_str_at(e, "step"));
  made.step = *made_step ? made_step : NULL;
  made.done = aza_json_int(aza_json_get(e, "done"), 0);
  made.of = aza_json_int(aza_json_get(e, "total"), 0);
  key_changed();
}

typedef struct { void (*done)(void *, const char *); void *of; uint32_t account; } Entered;
static void entered(void *of, const char *problem, const AzaJson *answer) {
  Entered e = *(Entered *)of;
  free(of);
  if (e.account != account) return e.done(e.of, "");
  az_felt(problem ? AZ_NO : AZ_DONE);
  e.done(e.of, problem);
}
void key_enter(const char *key, void (*done)(void *, const char *), void *of) {
  AzaStr k = aza_trim(aza_str(key));
  char *plain = aza_text(k), *json = quoted(plain);
  Entered *e = AZA_NEW(Entered);
  *e = (Entered){done, of, account};
  ask("recover", json, entered, e);
  aza_wipe(plain, strlen(plain));
  aza_wipe(json, strlen(json));
  free(plain);
  free(json);
}

// ==== another identity =============================================================================
// The server wants it allowed: by the password, or on the account's page. It doesn't say when that has happened, so it is asked again now and then while the page is
// open, for as long as somebody could reasonably take.

enum { AGAIN = 4096, PATIENCE = 256 };                         // milliseconds, seconds
static ResetStep reset;
static char reset_url[1024];
static uint64_t reset_since;
static uint32_t reset_n;                                      // which one: what was to be asked again for one that is over isn't

static uint64_t seconds(void) {                                // not the frame's: none is drawn while the page lies over the app
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return (uint64_t)t.tv_sec;
}
ResetStep reset_step(void) { return reset; }
static void reset_at(ResetStep s) {
  reset = s;
  now.turn++;
  az_wake();
}
static void reset_ends(const char *problem) {
  aza_wipe(reset_url, sizeof reset_url);
  reset_n++;
  reset_at(RESET_NONE);
  if (problem) say_problem(problem);
  else {
    az_felt(AZ_DONE);
    az_say("Identity reset", NULL, NULL);
  }
}
static void ask_again(void *of);
static void allowed(void *of, const char *problem, const AzaJson *answer) {
  if ((uint32_t)(uintptr_t)of != reset_n || reset != RESET_PAGE) return;
  if (!problem) return reset_ends(NULL);
  if (seconds() - reset_since > PATIENCE) {
    ask_quietly("cancelIdentityReset", NULL);
    return reset_ends(problem);
  }
  static AzaPool *later;
  if (!later) later = aza_pool_new("chat reset", 1);
  aza_run_later(later, AGAIN, ask_again, of);
}
static void ask_again(void *of) {
  az_lock();
  if ((uint32_t)(uintptr_t)of == reset_n && reset == RESET_PAGE) ask("confirmIdentityReset", "{}", allowed, of);
  az_unlock();
}
static void reset_answer(void *of, const char *problem, const AzaJson *answer) {
  if ((uint32_t)(uintptr_t)of != reset_n || reset != RESET_BUSY) return;
  if (problem || aza_json_is_null(answer)) return reset_ends(problem);
  AzaStr url = aza_json_str_at(answer, "approvalUrl");
  if (!aza_same(aza_json_str_at(answer, "kind"), AZA_STR("oauth"))) return reset_at(RESET_PASSWORD);
  if (!aza_starts(url, AZA_STR("https://")) && !aza_starts(url, AZA_STR("http://"))) return reset_ends("Your server doesn’t say where to allow this");
  copy(reset_url, sizeof reset_url, url);
  reset_since = seconds();
  reset_at(RESET_PAGE);
  host_web_page(reset_url);
  allowed(of, "", NULL);
}
void reset_start(void) {
  if (reset != RESET_NONE) return;
  reset_n++;
  reset_at(RESET_BUSY);
  ask("resetIdentity", NULL, reset_answer, (void *)(uintptr_t)reset_n);
}
static void password_answer(void *of, const char *problem, const AzaJson *answer) {
  if ((uint32_t)(uintptr_t)of != reset_n || reset != RESET_BUSY) return;
  if (!problem) return reset_ends(NULL);
  reset_at(RESET_PASSWORD);                                   // a wrong one can be typed again: the server still waits
  say_problem(problem);
}
void reset_password(const char *password) {
  if (reset != RESET_PASSWORD) return;
  char *json = json_of("{s:s}", "password", password);
  reset_at(RESET_BUSY);
  ask("confirmIdentityReset", json, password_answer, (void *)(uintptr_t)reset_n);
  aza_wipe(json, strlen(json));
  free(json);
}
void reset_page_again(void) {
  if (reset == RESET_PAGE) host_web_page(reset_url);
}
void reset_cancel(void) {
  if (reset == RESET_NONE) return;
  reset_n++;
  aza_wipe(reset_url, sizeof reset_url);
  reset_at(RESET_NONE);
  ask_quietly("cancelIdentityReset", NULL);
}

// ==== an account comes and goes ====================================================================

static void opened(void) {
  if (follows) return;
  follows = follow_state("verification", heard, NULL);
  follows_keys = follow_state("crypto", keys_heard, NULL);
}
static void closed(void) {
  account++;
  if (follows) unfollow(follows), unfollow(follows_keys);
  follows = follows_keys = NULL;
  shown = false;
  flow[0] = ended[0] = 0;
  aza_wipe(now.qr, sizeof now.qr);
  at(TRUST_NONE);
  made.busy = false;
  key_put_away();
  reset_n++;
  aza_wipe(reset_url, sizeof reset_url);
  reset = RESET_NONE;
}
void trust_begin(void) {
  when_open(opened);
  when_ended(closed);
}
