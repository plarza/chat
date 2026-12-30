// What notifies you: the account's rules (sdk/src/ops/notifications.rs), as six switches and some words. What was chosen shows at once; of several changes to one
// switch the last is what is sent, one after the other, so that an old one can't land on a new one.
#include "yours.h"
#include <stdlib.h>

enum { GROUPS, DMS, FIRST_BIT, COUNT = 6 };
static const char *const names[COUNT] = {"groups", "dms", "userMention", "roomMention", "invites", "calls"};
static struct { int want; bool goes, again; } each[COUNT];
static TellsNow now;
static AzaArena words;
static const char **all;
static int going;                                             // changes that aren't through yet: what the server says meanwhile is old
static uint32_t account, asked;

const TellsNow *tells(void) { return &now; }
static void changed(void) {
  now.turn++;
  az_wake();
}
static int get(int i) { return i == GROUPS ? (int)now.groups : i == DMS ? (int)now.dms : (int)(const bool[]){now.mention, now.everyone, now.invites, now.calls}[i - FIRST_BIT]; }
static void put(int i, int v) {
  if (i == GROUPS) now.groups = (Tells)v;
  else if (i == DMS) now.dms = (Tells)v;
  else *(bool *[]){&now.mention, &now.everyone, &now.invites, &now.calls}[i - FIRST_BIT] = v;
}
static void words_from(const AzaJson *list) {
  aza_arena_free(&words);
  words = (AzaArena){};
  all = AZA_PUTS(&words, const char *, (list ? list->count : 0) + 1);
  now.word_count = 0;
  AZA_EACH(w, list)
    if (aza_json_str(w).length) all[now.word_count++] = aza_put_text(&words, aza_json_str(w));
  now.words = all;
}
static Tells mode(AzaStr s) { return aza_same(s, AZA_STR("all")) ? TELLS_ALL : aza_same(s, AZA_STR("mute")) ? TELLS_NOTHING : TELLS_MENTIONS; }

static void loaded(void *of, const char *problem, const AzaJson *n) {
  if ((uint32_t)(uintptr_t)of != asked || going || problem || aza_json_is_null(n)) return;
  now.known = true;
  now.groups = mode(aza_json_str(aza_json_get(n, "groups")));
  now.dms = mode(aza_json_str(aza_json_get(n, "dms")));
  for (int i = FIRST_BIT; i < COUNT; i++) {
    const AzaJson *v = aza_json_get(n, names[i]);
    put(i, aza_json_is_null(v) || aza_json_true(v));
  }
  words_from(aza_json_get(n, "keywords"));
  changed();
}
void tells_load(void) {
  static uint32_t n;
  asked = ++n;
  ask("notificationSettings", NULL, loaded, (void *)(uintptr_t)asked);
}
static void through(const char *problem) {
  going--;
  if (problem) say_problem(problem);
  if (!going) tells_load();                                   // what the server has now is what shows
}

static void send(int i);
static void sent(void *of, const char *problem, const AzaJson *answer) {
  uint32_t v = (uint32_t)(uintptr_t)of, i = v & 7;
  if (v >> 3 != account) return;
  each[i].goes = false;
  if (each[i].again && !problem) {
    each[i].again = false;
    going--;
    return send((int)i);
  }
  each[i].again = false;
  through(problem);
}
static void send(int i) {
  if (each[i].goes) return (void)(each[i].again = true);
  each[i].goes = true;
  going++;
  int v = each[i].want;
  char *json = i < FIRST_BIT ? json_of("{s:s,s:s}", "key", names[i], "value", v == TELLS_ALL ? "all" : v == TELLS_NOTHING ? "mute" : "mentions") : json_of("{s:s,s:b}", "key", names[i], "value", v != 0);
  ask("setNotificationSetting", json, sent, (void *)(uintptr_t)(account << 3 | (uint32_t)i));
  free(json);
}
static void change(int i, int v) {
  if (!now.known || get(i) == v) return;
  put(i, v);
  each[i].want = v;
  changed();
  send(i);
}
void tells_mode(bool dms, Tells t) { change(dms ? DMS : GROUPS, (int)t); }
void tells_set(TellsOf what, bool on) { change(FIRST_BIT + (int)what, on); }

static void word_sent(void *of, const char *problem, const AzaJson *answer) {
  if ((uint32_t)(uintptr_t)of == account) through(problem);
}
void tells_word(const char *word, bool on) {
  char *w = aza_text(aza_trim(aza_str(word)));
  int at = -1;
  for (int i = 0; i < now.word_count; i++)
    if (!strcmp(now.words[i], w)) at = i;
  if (now.known && *w && on == (at < 0)) {
    const char **next = AZA_PUTS(&words, const char *, (size_t)now.word_count + 1);
    int n = 0;
    for (int i = 0; i < now.word_count; i++)
      if (i != at) next[n++] = now.words[i];
    if (on) next[n++] = aza_put_text(&words, aza_str(w));
    now.words = all = next;
    now.word_count = n;
    changed();
    going++;
    char *json = json_of("{s:s,s:b}", "keyword", w, "on", on);
    ask("setKeyword", json, word_sent, (void *)(uintptr_t)account);
    free(json);
  }
  free(w);
}

static void closed(void) {
  account++;
  asked = 0;
  going = 0;
  memset(each, 0, sizeof each);
  aza_arena_free(&words);
  words = (AzaArena){};
  now = (TellsNow){.turn = now.turn};
  all = NULL;
  changed();
}
void tells_begin(void) { when_ended(closed); }
