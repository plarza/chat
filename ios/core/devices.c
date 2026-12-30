// Where you are signed in, and who you are there: the account's sessions and your profile, as the server has them.
#include "yours.h"
#include "engine.h"
#include "feel.h"
#include "host.h"
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

static uint32_t account;
static void *mine(void) { return (void *)(uintptr_t)account; }
static bool is_mine(void *of) { return (uint32_t)(uintptr_t)of == account; }
static const char *escaped(AzaArena *a, const char *s) {
  AzaBuf b = {};
  aza_add_url(&b, aza_str(s));
  const char *out = aza_put_text(a, aza_all(&b));
  aza_free(&b);
  return out;
}

// ==== devices ======================================================================================

static struct { AzaArena words; Device *all; int count; } list;
static uint64_t turn;
static uint32_t asked;                                        // the last that was asked for: an answer from before a change is old
static int leaving;                                           // sign-outs under way

uint64_t devices_turn(void) { return turn; }
bool devices_busy(void) { return leaving > 0; }
static void changed(void) {
  turn++;
  az_wake();
}
static DeviceKind kind_of(const char *name) {
  if (!name) return DEVICE_OTHER;
  static const struct { const char *in; DeviceKind kind; } known[] = {
      {"ipad", DEVICE_TABLET}, {"tablet", DEVICE_TABLET}, {"iphone", DEVICE_PHONE}, {"ios", DEVICE_PHONE}, {"android", DEVICE_PHONE}, {"mobile", DEVICE_PHONE},
      {"mac", DEVICE_LAPTOP}, {"windows", DEVICE_LAPTOP}, {"linux", DEVICE_LAPTOP}, {"desktop", DEVICE_LAPTOP}};
  for (size_t i = 0; i < sizeof known / sizeof *known; i++)
    if (strcasestr(name, known[i].in)) return known[i].kind;
  return DEVICE_OTHER;
}
int devices(const Device **out) {
  if (!list.count && you()->device) {                         // the server hasn't said yet: this one is known all the same
    list.all = AZA_PUT(&list.words, Device);
    *list.all = (Device){.id = aza_put_text(&list.words, aza_str(you()->device)), .name = "This device", .here = true, .kind = DEVICE_PHONE};
    list.count = 1;
  }
  *out = list.all;
  return list.count;
}
const Device *device(const char *id) {
  const Device *all;
  for (int i = 0, n = devices(&all); i < n; i++)
    if (!strcmp(all[i].id, id)) return all + i;
  return NULL;
}
static int by_use(const void *a, const void *b) {
  const Device *x = a, *y = b;
  if (x->here != y->here) return x->here ? -1 : 1;
  return x->seen == y->seen ? strcmp(x->id, y->id) : x->seen > y->seen ? -1 : 1;
}
static const char *some(AzaArena *a, const AzaJson *v) {
  AzaStr s = aza_json_str(v);
  return s.length ? aza_put_text(a, s) : NULL;
}
static bool quietly;                                          // what was asked last
static void loaded(void *of, const char *problem, const AzaJson *answer) {
  if ((uint32_t)(uintptr_t)of != asked) return;
  if (problem) return quietly ? (void)0 : say_problem(problem);
  const AzaJson *from = aza_json_get(answer, "devices");
  AzaArena words = {};
  Device *all = AZA_PUTS(&words, Device, from ? from->count + 1 : 1);
  int n = 0;
  AZA_EACH(d, from) {
    const char *id = some(&words, aza_json_get(d, "device_id")), *name = some(&words, aza_json_get(d, "display_name"));
    if (!id) continue;
    all[n++] = (Device){id, name, some(&words, aza_json_get(d, "last_seen_ip")), aza_json_int(aza_json_get(d, "last_seen_ts"), 0), you()->device && !strcmp(id, you()->device), kind_of(name)};
  }
  if (!n) return aza_arena_free(&words);
  qsort(all, (size_t)n, sizeof *all, by_use);
  aza_arena_free(&list.words);
  list.words = words;
  list.all = all;
  list.count = n;
  changed();
}
void devices_load(void) {
  static uint32_t each;
  asked = ++each;
  quietly = false;
  ask_server("GET", "/_matrix/client/v3/devices", NULL, loaded, (void *)(uintptr_t)asked);
}
void devices_again(void) {
  devices_load();
  quietly = true;
}
static void renamed(void *of, const char *problem, const AzaJson *answer) {
  if (!problem || !is_mine(of)) return;
  say_problem(problem);
  devices_load();
}
void device_rename(const char *id, const char *name) {
  AzaStr to = aza_trim(aza_str(name));
  Device *d = (Device *)device(id);
  if (!d || !to.length || (d->name && aza_same(to, aza_str(d->name)))) return;
  asked = 0;
  d->name = aza_put_text(&list.words, to);
  d->kind = kind_of(d->name);
  changed();
  AzaArena a = {};
  char *json = json_of("{s:s}", "display_name", d->name);
  ask_server("PUT", aza_put_format(&a, "/_matrix/client/v3/devices/%s", escaped(&a, d->id)).at, json, renamed, mine());
  free(json);
  aza_arena_free(&a);
}

// Signing others out has to be allowed: by the password where the server takes one, else on the account's page. What the server wants to know stands in the answer with
// which it says no, so this goes to the engine by itself: `ask_server` only tells what went wrong.
typedef struct { AzaArena words; const char **ids; int count; char *password; bool with_password; void (*done)(void *, SignedOut); void *of; uint32_t account; } Leaving;

static void left(Leaving *l, SignedOut how) {
  leaving--;
  if (l->account == account) {
    if (how == OUT_DONE) {
      Device *all = list.all;
      int n = 0;
      for (int i = 0; i < list.count; i++) {
        bool gone = false;
        for (int k = 0; k < l->count; k++) gone |= !strcmp(all[i].id, l->ids[k]);
        if (!gone) all[n++] = all[i];
      }
      list.count = n;
      az_felt(AZ_DONE);
      az_say(l->count == 1 ? "Signed out" : say("Signed out %d sessions", l->count), NULL, NULL);
      devices_load();
    }
    if (l->done) l->done(l->of, how);
  }
  changed();
  if (l->password) aza_wipe(l->password, strlen(l->password));
  free(l->password);
  aza_arena_free(&l->words);
  free(l);
}
static void to_page(void *of, const char *problem, const AzaJson *answer) {
  Leaving *l = of;
  AzaStr base = aza_json_str(answer);
  if (l->account != account) return left(l, OUT_FAILED);
  if (problem || !aza_starts(base, AZA_STR("http"))) {
    say_problem(problem ? problem : "Your server doesn’t allow this here");
    return left(l, OUT_FAILED);
  }
  char join = memchr(base.at, '?', base.length) ? '&' : '?';
  AzaStr url = l->count == 1 ? aza_put_format(&l->words, "%.*s%caction=org.matrix.device_delete&device_id=%s", AZA_ARG(base), join, escaped(&l->words, l->ids[0]))
                             : aza_put_format(&l->words, "%.*s%caction=org.matrix.devices_list", AZA_ARG(base), join);
  host_web_page(url.at);
  left(l, OUT_PAGE);
}
static void leaves(Leaving *l, AzaStr session);
static void answered(void *of, const ChatProblem *problem, ChatBytes *answer) {   // on the engine's thread
  Leaving *l = of;
  chat_bytes_drop(answer);
  az_lock();
  AzaArena a = {};
  const AzaJson *body = problem && problem->status == 401 && problem->body ? aza_json_read(&a, aza_str(problem->body), &(AzaError){}) : NULL, *flows = aza_json_get(body, "flows");
  if (l->account != account) left(l, OUT_FAILED);
  else if (!problem) left(l, OUT_DONE);
  else if (!flows) {
    char why[512];
    problem_words(problem, why, sizeof why);
    say_problem(why);
    left(l, OUT_FAILED);
  } else if (l->with_password) {                              // it was given, and it wasn't the one
    say_problem("That password isn’t right");
    left(l, OUT_PASSWORD);
  } else if (l->password) {
    l->with_password = true;
    leaves(l, aza_json_str_at(body, "session"));
  } else {
    bool takes = false;
    AZA_EACH(f, flows) {
      const AzaJson *stages = aza_json_get(f, "stages");
      takes |= stages && stages->count == 1 && aza_same(aza_json_str(stages->first), AZA_STR("m.login.password"));
    }
    if (takes) left(l, OUT_PASSWORD);
    else ask("accountUrl", NULL, to_page, l);
  }
  aza_arena_free(&a);
  az_unlock();
}
static void leaves(Leaving *l, AzaStr session) {
  AzaBuf b = {};
  AzaJsonOut out = {.buf = &b};
  aza_json_open(&out);
  aza_json_key(&out, "method"), aza_json_put_text(&out, "POST");
  aza_json_key(&out, "path"), aza_json_put_text(&out, "/_matrix/client/v3/delete_devices");
  aza_json_key(&out, "body"), aza_json_open(&out);
  aza_json_key(&out, "devices"), aza_json_open_list(&out);
  for (int i = 0; i < l->count; i++) aza_json_put_text(&out, l->ids[i]);
  aza_json_close_list(&out);
  if (l->with_password) {
    aza_json_key(&out, "auth"), aza_json_open(&out);
    aza_json_key(&out, "type"), aza_json_put_text(&out, "m.login.password");
    aza_json_key(&out, "session"), aza_json_put_str(&out, session.at ? session : AZA_STR(""));
    aza_json_key(&out, "identifier"), aza_json_open(&out);
    aza_json_key(&out, "type"), aza_json_put_text(&out, "m.id.user");
    aza_json_key(&out, "user"), aza_json_put_text(&out, you()->id ? you()->id : "");
    aza_json_close(&out);
    aza_json_key(&out, "password"), aza_json_put_text(&out, l->password);
    aza_json_close(&out);
  }
  aza_json_close(&out);
  aza_json_close(&out);
  ChatEngine *e = engine_now();
  if (e) chat_call(e, "api", b.at, answered, l);
  else {
    say_problem("Couldn’t reach your server. Check your connection");
    left(l, OUT_FAILED);
  }
  aza_wipe(b.at, b.length);
  aza_free(&b);
}
void devices_sign_out(const char *const *ids, int count, const char *password, void (*done)(void *, SignedOut), void *of) {
  if (count < 1) return;
  Leaving *l = AZA_NEW(Leaving);
  *l = (Leaving){.count = count, .password = password ? aza_text(aza_str(password)) : NULL, .done = done, .of = of, .account = account};
  l->ids = AZA_PUTS(&l->words, const char *, (size_t)count);
  for (int i = 0; i < count; i++) l->ids[i] = aza_put_text(&l->words, aza_str(ids[i]));
  leaving++;
  changed();
  leaves(l, AZA_NONE);
}

static const char *ago(int64_t at) {
  struct timespec t;
  clock_gettime(CLOCK_REALTIME, &t);
  int64_t s = t.tv_sec - at / 1000, days = s < 86400 && same_day(at, (int64_t)t.tv_sec * 1000) ? 0 : (day_starts((int64_t)t.tv_sec * 1000) - day_starts(at) + 43200000) / 86400000;
  if (s < 60) return "Just now";
  if (s < 3600) return say("%lld min. ago", s / 60);
  if (days < 1) return say("%lld hr. ago", s / 3600);
  if (days < 2) return "Yesterday";
  if (days < 7) return say("%lld days ago", days);
  if (days < 14) return "Last week";
  if (days < 31) return say("%lld wk. ago", days / 7);
  if (days < 61) return "Last month";
  if (days < 365) return say("%lld mo. ago", days / 30);
  return days < 730 ? "Last year" : say("%lld yr. ago", days / 365);
}
const char *device_detail(const Device *d) {
  const char *parts[3];
  int n = 0;
  if (d->seen > 0) parts[n++] = ago(d->seen);
  if (d->ip) parts[n++] = d->ip;
  if (!d->name) parts[n++] = d->id;
  return !n ? d->id : n == 1 ? parts[0] : n == 2 ? say("%s · %s", parts[0], parts[1]) : say("%s · %s · %s", parts[0], parts[1], parts[2]);
}

// ==== your profile =================================================================================

#define BANNER "chat.commet.profile_banner"                    // as the web app and others have them, until MSC4427 and MSC4522 are accepted: then the other names
static Profile me;
static char *banner, *page;
static char dark[8], light[8];
static uint32_t recolored;                                    // an answer from before that says the old colour

const Profile *profile(void) { return &me; }
static void profile_changed(void) {
  me.turn++;
  az_wake();
}
static void set(char **to, const char **shown, AzaStr s) {
  free(*to);
  *shown = *to = s.length ? aza_text(s) : NULL;
}
static bool hex(AzaStr s) {
  if (s.length != 7 || *s.at != '#') return false;
  for (int i = 1; i < 7; i++)
    if (!strchr("0123456789abcdefABCDEF", s.at[i])) return false;
  return true;
}
static void profile_came(void *of, const char *problem, const AzaJson *answer) {
  if (!is_mine(of) || problem) return;                        // nothing to say about that: what is known of you stands there
  me.known = true;
  if (me.busy != PROFILE_BANNER) {
    AzaStr url = aza_json_str(aza_json_get(answer, BANNER));
    set(&banner, &me.banner, url.length ? url : aza_json_str(aza_json_get(answer, "m.banner_url")));
  }
  const AzaJson *color = aza_json_get(answer, "eu.she-a.color");
  if (aza_json_is_null(color)) color = aza_json_get(answer, "m.color_preference");
  AzaStr d = aza_json_str(aza_json_get(color, "on_dark")), l = aza_json_str(aza_json_get(color, "on_light"));
  if (!recolored) {
    me.on_dark = me.on_light = NULL;
    if (hex(d) && hex(l)) me.on_dark = memcpy(dark, d.at, 7), me.on_light = memcpy(light, l.at, 7);
  }
  profile_changed();
}
static void page_came(void *of, const char *problem, const AzaJson *answer) {
  AzaStr url = aza_json_str(answer);
  if (!is_mine(of) || problem) return;
  set(&page, &me.page, aza_starts(url, AZA_STR("http")) ? url : AZA_NONE);
  profile_changed();
}
static const char *own_path(AzaArena *a, const char *field) {
  return aza_put_format(a, "/_matrix/client/v3/profile/%s%s%s", escaped(a, you()->id ? you()->id : ""), field ? "/" : "", field ? field : "").at;
}
static void profile_load(void) {
  if (!you()->id) return;
  AzaArena a = {};
  ask_server("GET", own_path(&a, NULL), NULL, profile_came, mine());
  ask("accountUrl", NULL, page_came, mine());
  aza_arena_free(&a);
}
static void profile_ends(const char *problem) {
  me.busy = PROFILE_NOTHING;
  az_felt(problem ? AZ_NO : AZ_DONE);
  if (problem) say_problem(problem);
  profile_changed();
}
static void done(void *of, const char *problem, const AzaJson *answer) {
  if (is_mine(of)) profile_ends(problem);
}
void profile_name(const char *name) {
  AzaStr n = aza_trim(aza_str(name));
  if (me.busy || !n.length || (you()->name && aza_same(n, aza_str(you()->name)))) return;
  me.busy = PROFILE_NAME;
  profile_changed();
  char *plain = aza_text(n);
  AzaBuf b = {};
  AzaJsonOut out = {.buf = &b};
  aza_json_put_text(&out, plain);
  ask("setDisplayName", b.at, done, mine());
  aza_free(&b);
  free(plain);
}
static void face_sent(void *of, const char *problem, const char *address) {
  if (!is_mine(of)) return;
  if (problem) return profile_ends(problem);
  char *json = json_of("{s:s}", "url", address);
  ask("setAvatarUrl", json, done, mine());
  free(json);
}
void profile_face(const char *path) {
  if (me.busy) return;
  me.busy = PROFILE_FACE;
  profile_changed();
  if (path) picture_send(path, 1024, face_sent, mine());
  else ask("removeAvatar", NULL, done, mine());
}
static void banner_set(void *of, const char *problem, const AzaJson *answer) {
  char *address = of;                                         // which it is now; with the account it was for in front
  uint32_t whose;
  memcpy(&whose, address, sizeof whose);
  if (whose == account) {
    if (!problem) set(&banner, &me.banner, aza_str(address + sizeof whose));
    profile_ends(problem);
    if (!problem && !address[sizeof whose]) az_say("Banner removed", NULL, NULL);
  }
  free(address);
}
static void banner_sent(void *of, const char *problem, const char *address) {
  if (!is_mine(of)) return;
  if (problem) return profile_ends(problem);
  AzaArena a = {};
  size_t n = address ? strlen(address) : 0;
  char *kept = aza_alloc(sizeof account + n + 1), *json = address ? json_of("{s:s}", BANNER, address) : NULL;
  memcpy(kept, &account, sizeof account);
  if (n) memcpy(kept + sizeof account, address, n);
  ask_server(address ? "PUT" : "DELETE", own_path(&a, BANNER), json, banner_set, kept);
  free(json);
  aza_arena_free(&a);
}
void profile_banner(const char *path) {
  if (me.busy) return;
  me.busy = PROFILE_BANNER;
  profile_changed();
  if (path) picture_send(path, 2048, banner_sent, mine());
  else banner_sent(mine(), NULL, NULL);
}
void color_pair(const char *from, char on_dark[8], char on_light[8]) {   // the web app's own sums
  long n = strtol(from + 1, NULL, 16);
  double rgb[] = {(double)(n >> 16 & 255), (double)(n >> 8 & 255), (double)(n & 255)}, luma = (.299 * rgb[0] + .587 * rgb[1] + .114 * rgb[2]) / 255;
  int to[2][3];
  for (int i = 0; i < 3; i++) {
    to[0][i] = (int)lround(luma < .55 ? rgb[i] + (255 - rgb[i]) * (.45 - luma * .4) : rgb[i]);
    to[1][i] = (int)lround(luma > .45 ? rgb[i] - rgb[i] * (luma - .35) * .9 : rgb[i]);
  }
  snprintf(on_dark, 8, "#%02x%02x%02x", to[0][0] & 255, to[0][1] & 255, to[0][2] & 255);
  snprintf(on_light, 8, "#%02x%02x%02x", to[1][0] & 255, to[1][1] & 255, to[1][2] & 255);
}
void profile_color(const char *picked) {
  recolored++;
  me.on_dark = me.on_light = NULL;
  if (picked) color_pair(picked, dark, light), me.on_dark = dark, me.on_light = light;
  name_color_set(me.on_dark, me.on_light);                    // people.c shows it and tells the server
  profile_changed();
}

// ---- those you ignore: the `settings` topic says
static struct { AzaArena words; const char **all; int count; } unheard;
int ignored(const char *const **out) {
  *out = unheard.all;
  return unheard.count;
}
static void settings_came(const AzaJson *s) {
  const AzaJson *from = aza_json_get(s, "ignored");
  aza_arena_free(&unheard.words);
  unheard.words = (AzaArena){};
  unheard.count = 0;
  unheard.all = AZA_PUTS(&unheard.words, const char *, from ? from->count + 1 : 1);
  AZA_EACH(id, from)
    if (aza_json_str(id).length) unheard.all[unheard.count++] = aza_put_text(&unheard.words, aza_json_str(id));
  profile_changed();
}
void unignore(const char *id) {
  AzaBuf b = {};
  AzaJsonOut out = {.buf = &b};
  aza_json_put_text(&out, id);
  ask_loudly("unignoreUser", b.at);
  aza_free(&b);
}

// ==== an account comes and goes ====================================================================

static void closed(void) {
  account++;
  asked = 0;
  aza_arena_free(&list.words);
  list = (typeof(list)){};
  aza_arena_free(&unheard.words);
  unheard = (typeof(unheard)){};
  free(banner);
  free(page);
  banner = page = NULL;
  recolored = 0;
  me = (Profile){.turn = me.turn};
  changed();
  profile_changed();
}
void devices_begin(void) {
  when_ended(closed);
  when_settings(settings_came);
}
void yours_load(void) {
  devices_load();
  tells_load();
  profile_load();
}
