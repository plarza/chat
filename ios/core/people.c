// The people in your chats: who they are in one, whether they are there now, the colour they gave their name; and the four reactions you use.
//
// Presence and colours are asked for by being drawn. A frame that shows somebody asks `here`, and only then is the server asked, when it is time to; the frame says
// when it is to be drawn again for that. So whoever isn't on the screen isn't asked about, and while the app is away nobody is: there is no timer that could.
#include "session.h"
#include "task.h"

#include <stdlib.h>

enum { PEOPLE = 1024, AT_ONCE = 4, KEPT = 256 };              // known at the same time; requests of a kind; colours that the next start shows at once
enum { SETTLE_MS = 64, FRESH_MS = 1 << 14 };                  // a face that is swiped past isn't asked about; coming back, what is older than this is
enum { MINUTE = 60000, COLOR_MS = 600000, STALE_MS = 600000 };   // as the web app has them: presence once a minute, a colour once in ten; ten minutes without a sign is away
static const char COLOR[] = "eu.she-a.color", COLOR_STABLE[] = "m.color_preference";   // MSC4522: the name it has until it is accepted, and after
static const char REACTIONS[] = "network.aza.chat.reactions", COLORS_KEPT[] = "nameColors";

typedef struct {
  char *id;
  uint64_t hash, seen;
  uint64_t due, fetched;                                      // presence; fetched 0: never
  Here here;
  uint8_t failed;                                             // in a row
  bool asking, met;                                           // met: `due` was set since it was first seen
  uint64_t color_due;
  uint32_t color_ask;                                         // the last that was asked or set: an older answer doesn't count
  bool color_asking, colored;
  char dark_hex[8], light_hex[8];
  Color dark, light;
} Person;

static struct {
  bool on, colors_other;
  Person all[PEOPLE];
  int count;
  uint16_t index[PEOPLE * 2];                                 // by id: a number in `all`, from 1; 0 is none
  int asking, color_asking;
  bool waits;                                                 // somebody drawn wasn't asked about, for as many were as may be at once
  int reacting;                                               // changes of the reactions that weren't answered yet
  const char *said[4];                                        // the reactions as the account has them
} P;

// ==== who ==========================================================================================

static void index_put(int i) {
  size_t at = P.all[i].hash & (PEOPLE * 2 - 1);
  while (P.index[at]) at = (at + 1) & (PEOPLE * 2 - 1);
  P.index[at] = (uint16_t)(i + 1);
}
static Person *person(const char *id, bool make) {
  if (!id || !*id) return NULL;
  uint64_t hash = aza_hash(aza_str(id));
  for (size_t at = hash & (PEOPLE * 2 - 1); P.index[at]; at = (at + 1) & (PEOPLE * 2 - 1)) {
    Person *p = &P.all[P.index[at] - 1];
    if (p->hash == hash && !strcmp(p->id, id)) return p;
  }
  if (!make) return NULL;
  int i = P.count;
  if (i < PEOPLE) P.count++;
  else {                                                      // in place of who wasn't seen for the longest
    i = -1;
    for (int k = 0; k < PEOPLE; k++) if (!P.all[k].asking && !P.all[k].color_asking && (i < 0 || P.all[k].seen < P.all[i].seen)) i = k;
    if (i < 0) return NULL;
    free(P.all[i].id);
  }
  P.all[i] = (Person){.id = aza_text(aza_str(id)), .hash = hash, .seen = aza_ticks_ms()};
  if (P.count == PEOPLE) {
    memset(P.index, 0, sizeof P.index);
    for (int k = 0; k < PEOPLE; k++) index_put(k);
  } else index_put(i);
  return &P.all[i];
}

const char *short_name(const char *user) {
  if (!user) return "";
  while (*user == '@') user++;
  return say("%.*s", (int)strcspn(user, ":"), user);
}

typedef struct { uint32_t account, ask; char id[]; } About;
static About *about(const char *id, uint32_t ask) {
  size_t n = strlen(id) + 1;
  About *a = aza_alloc(sizeof *a + n);
  a->account = account_now();
  a->ask = ask;
  memcpy(a->id, id, n);
  return a;
}
static void ask_path(const char *before, const char *id, const char *after, Answered done, About *of) {
  AzaBuf path = {};
  aza_add_text(&path, before);
  aza_add_url(&path, aza_str(id));
  aza_add_text(&path, after);
  ask_server("GET", path.at, NULL, done, of);
  aza_free(&path);
}

// ==== whether they are there =======================================================================

static void one_less(int *asking) {
  --*asking;
  if (P.waits) P.waits = false, az_wake();                    // the next frame asks about who is still on it
}
static void here_said(void *of, const char *problem, const AzaJson *s) {
  About *a = of;
  Person *p = a->account == account_now() && P.on ? person(a->id, false) : NULL;
  if (p && p->asking) {
    p->asking = false;
    AzaStr state = problem ? AZA_NONE : aza_json_str(aza_json_get(s, "presence"));
    Here now = HERE_UNKNOWN;
    if (state.at) {
      bool stale = !aza_json_true(aza_json_get(s, "currently_active")) && aza_json_number(aza_json_get(s, "last_active_ago"), 0) > STALE_MS;
      bool online = aza_same(state, AZA_STR("online"));
      now = online && !stale ? HERE_ONLINE : online || aza_same(state, AZA_STR("unavailable")) ? HERE_AWAY : HERE_OFFLINE;
      p->failed = 0;
    } else if (p->failed < 4) p->failed++;                    // a server that doesn't say is asked less and less, up to every eight minutes
    p->fetched = aza_ticks_ms();
    p->due = p->fetched + ((uint64_t)MINUTE << (p->failed ? p->failed - 1 : 0));
    if (p->here != now) p->here = now, az_wake();
    one_less(&P.asking);
  }
  free(a);
}
Here here(const char *user) {
  Person *p = person(user, true);
  if (!p) return HERE_UNKNOWN;
  uint64_t now = aza_ticks_ms();
  p->seen = now;
  if (!p->met) p->met = true, p->due = now + SETTLE_MS;
  if (!P.on || !in_front() || p->asking) return p->here;
  if (now < p->due) az_wake_in((float)(p->due - now) / 1000.f + .001f);
  else if (P.asking >= AT_ONCE) P.waits = true;
  else {
    p->asking = true;
    P.asking++;
    ask_path("/_matrix/client/v3/presence/", p->id, "/status", here_said, about(p->id, 0));
  }
  return p->here;
}

// ==== the colour of their name =====================================================================

static bool hex_color(AzaStr s, char out[8], Color *c) {      // "#rgb" and "#rrggbb"
  uint8_t rgb[3];
  char six[6];
  if (s.length == 4) for (int i = 0; i < 6; i++) six[i] = s.at[1 + i / 2];
  else if (s.length == 7) memcpy(six, s.at + 1, 6);
  else return false;
  if (s.at[0] != '#' || !aza_from_hex(aza_bytes(six, 6), rgb, 3)) return false;
  out[0] = '#', memcpy(out + 1, six, 6), out[7] = 0;
  *c = (Color){rgb[0] / 255.f, rgb[1] / 255.f, rgb[2] / 255.f, 1};
  return true;
}
static void color_put(Person *p, AzaStr on_dark, AzaStr on_light) {   // one of the two is enough
  char dark[8] = "", light[8] = "";
  Color d, l;
  bool has_dark = hex_color(on_dark, dark, &d), has_light = hex_color(on_light, light, &l);
  if (!has_dark && has_light) memcpy(dark, light, 8), d = l;
  if (!has_light && has_dark) memcpy(light, dark, 8), l = d;
  bool colored = has_dark || has_light;
  if (colored == p->colored && !strcmp(dark, p->dark_hex) && !strcmp(light, p->light_hex)) return;
  p->colored = colored;
  memcpy(p->dark_hex, dark, 8), memcpy(p->light_hex, light, 8);
  if (colored) p->dark = d, p->light = l;
  P.colors_other = true;
  az_wake();
}
static void color_said(void *of, const char *problem, const AzaJson *s) {
  About *a = of;
  Person *p = a->account == account_now() && P.on ? person(a->id, false) : NULL;
  if (p && p->color_asking) {
    p->color_asking = false;
    if (p->color_ask == a->ask) {
      if (problem) p->color_due = aza_ticks_ms() + MINUTE;    // nobody answered: that says nothing about their colour
      else {
        const AzaJson *c = aza_json_get(s, COLOR_STABLE);
        AzaStr on_dark = aza_json_str(aza_json_get(c, "on_dark")), on_light = aza_json_str(aza_json_get(c, "on_light"));
        char hex[8];
        Color any;
        if (!hex_color(on_dark, hex, &any) && !hex_color(on_light, hex, &any)) {
          c = aza_json_get(s, COLOR);
          on_dark = aza_json_str(aza_json_get(c, "on_dark")), on_light = aza_json_str(aza_json_get(c, "on_light"));
        }
        color_put(p, on_dark, on_light);
      }
    }
    one_less(&P.color_asking);
  }
  free(a);
}
Color name_color(const char *user, bool dark, Color otherwise) {
  Person *p = person(user, true);
  if (!p) return otherwise;
  uint64_t now = aza_ticks_ms();
  p->seen = now;
  if (P.on && in_front() && !p->color_asking && now >= p->color_due) {
    if (P.color_asking >= AT_ONCE) P.waits = true;
    else {
      p->color_asking = true;
      p->color_due = now + COLOR_MS;
      P.color_asking++;
      ask_path("/_matrix/client/v3/profile/", p->id, "", color_said, about(p->id, ++p->color_ask));
    }
  }
  return p->colored ? dark ? p->dark : p->light : otherwise;
}

typedef struct { uint32_t account, ask; char dark[8], light[8]; } Colored;
static void color_kept(void *of, const char *problem, const AzaJson *answer) {
  Colored *was = of;
  if (was->account == account_now() && P.on) {
    Person *p = person(you()->id, false);
    if (problem) {
      if (p && p->color_ask == was->ask) color_put(p, aza_str(was->dark), aza_str(was->light));   // unless another was chosen since
      say_problem(problem);
    }
  }
  free(was);
}
void name_color_set(const char *on_dark, const char *on_light) {
  const char *me = you()->id;
  Person *p = P.on ? person(me, true) : NULL;
  if (!p) return;
  Colored *was = AZA_NEW(Colored);
  *was = (Colored){.account = account_now(), .ask = ++p->color_ask};
  memcpy(was->dark, p->dark_hex, 8), memcpy(was->light, p->light_hex, 8);
  p->color_due = aza_ticks_ms() + COLOR_MS;
  color_put(p, aza_str(on_dark), aza_str(on_light));
  AzaBuf path = {}, b = {};
  aza_add_text(&path, "/_matrix/client/v3/profile/");
  aza_add_url(&path, aza_str(me));
  aza_add_format(&path, "/%s", COLOR);
  AzaJsonOut out = {.buf = &b};
  aza_json_open(&out);
  aza_json_key(&out, "method"), aza_json_put_text(&out, p->colored ? "PUT" : "DELETE");
  aza_json_key(&out, "path"), aza_json_put_text(&out, path.at);
  if (p->colored) {
    aza_json_key(&out, "body"), aza_json_open(&out);
    aza_json_key(&out, COLOR), aza_json_open(&out);
    aza_json_key(&out, "on_dark"), aza_json_put_text(&out, p->dark_hex);
    aza_json_key(&out, "on_light"), aza_json_put_text(&out, p->light_hex);
    aza_json_close(&out), aza_json_close(&out);
  }
  aza_json_close(&out);
  ask_in_turn(COLOR, "api", b.at, color_kept, was);
  aza_free(&path), aza_free(&b);
}

// The colours of those seen last are there in the first frame of the next start, instead of coming in one by one.
static int seen_last(const void *a, const void *b) {
  const Person *x = &P.all[*(const uint16_t *)a], *y = &P.all[*(const uint16_t *)b];
  return x->seen < y->seen ? 1 : x->seen > y->seen ? -1 : 0;
}
static void colors_keep(void) {
  if (!P.colors_other) return;
  P.colors_other = false;
  uint16_t *order = AZA_ARRAY(uint16_t, PEOPLE);
  int n = 0;
  for (int i = 0; i < P.count; i++) if (P.all[i].colored) order[n++] = (uint16_t)i;
  qsort(order, (size_t)n, sizeof *order, seen_last);
  AzaBuf b = {};
  AzaJsonOut out = {.buf = &b};
  aza_json_open(&out);
  for (int i = 0; i < n && i < KEPT; i++) {
    const Person *p = &P.all[order[i]];
    aza_json_key(&out, p->id), aza_json_open_list(&out);
    aza_json_put_text(&out, p->dark_hex), aza_json_put_text(&out, p->light_hex);
    aza_json_close_list(&out);
  }
  aza_json_close(&out);
  keep_set_json(COLORS_KEPT, b.at);
  aza_free(&b);
  free(order);
}
static void colors_read(void) {
  AzaArena arena = {};
  AZA_EACH(c, keep_json(&arena, COLORS_KEPT)) {
    const char *id = aza_put_text(&arena, c->key);
    Person *p = person(id, true);
    if (p) color_put(p, aza_json_str(aza_json_at(c, 0)), aza_json_str(aza_json_at(c, 1)));
  }
  aza_arena_free(&arena);
  P.colors_other = false;
}

// ==== who is in a chat =============================================================================

typedef struct { uint32_t account; void (*got)(void *, const char *, const Member *, int); void *of; } Members;
static AzaStr some(AzaStr s) { return s.length ? s : AZA_NONE; }
static void members_came(void *of, const char *problem, const ChatBytes *bytes) {   // without the lock
  Members *m = of;
  AzaArena arena = {};
  Member *all = NULL;
  int n = 0;
  RowsUpdate u = bytes ? rows_update(bytes) : (RowsUpdate){};
  RowsChange c;
  if (!problem && bytes && rows_next(&u, &c)) {
    all = AZA_ARRAY(Member, c.rows.count + 1);
    for (uint32_t i = 0; i < c.rows.count; i++) {
      const char *id = aza_put_text(&arena, rows_str(&c.rows, i, 0));
      if (!id) continue;
      const char *is = aza_put_text(&arena, rows_str(&c.rows, i, 3));
      all[n++] = (Member){id, aza_put_text(&arena, some(rows_str(&c.rows, i, 1))), aza_put_text(&arena, some(rows_str(&c.rows, i, 2))), is ? is : "", (int)rows_int(&c.rows, i, 4)};
    }
  }
  az_lock();
  m->got(m->of, problem, all, n);
  az_unlock();
  free(all);
  aza_arena_free(&arena);
  free(m);
}
void members(const char *room, void (*got)(void *, const char *, const Member *, int), void *of) {
  Members *m = AZA_NEW(Members);
  *m = (Members){account_now(), got, of};
  char *json = json_text(room);
  ask_list("members", json, members_came, m);
  free(json);
}

// ==== your reactions ===============================================================================

// Offered first wherever you react; the first is what a double tap adds. In the account's data, so that the web app has the same four.
static const char *const USUAL[4] = {"❤️", "👍", "😂", "😮"};
const char *reactions[4] = {"❤️", "👍", "😂", "😮"};

static bool among(const char *const *all, int n, const char *key) {
  for (int i = 0; i < n; i++) if (!strcmp(all[i], key)) return true;
  return false;
}
static void reactions_are(const char *const four[4]) {        // counted, or USUAL's own: both are copied
  static const char *mine[4];
  bool other = false;
  for (int i = 0; i < 4; i++) other |= strcmp(reactions[i], four[i]) != 0;
  if (!other) return;
  const char *next[4];
  for (int i = 0; i < 4; i++) next[i] = text_new(aza_str(four[i]));
  for (int i = 0; i < 4; i++) let_go(mine[i]), reactions[i] = mine[i] = next[i];
  az_wake();
}
static void said_go(void) { for (int i = 0; i < 4; i++) let_go(P.said[i]), P.said[i] = NULL; }
static void settings_came(const AzaJson *s) {                 // four that differ: the first of what was saved, and the usual ones for what is missing
  said_go();
  int n = 0;
  AZA_EACH(k, aza_json_get(s, "reactions")) {
    if (n < 4 && aza_json_is(k, AZA_STRING) && k->text.length && !among(P.said, n, k->text.at)) P.said[n++] = text_new(k->text);
  }
  for (int i = 0; i < 4 && n < 4; i++) if (!among(P.said, n, USUAL[i])) P.said[n++] = text_new(aza_str(USUAL[i]));
  if (!P.reacting) reactions_are(P.said);
}
static void reactions_kept(void *of, const char *problem, const AzaJson *answer) {
  if (!account_is(of) || !P.on) return;
  if (--P.reacting == 0 && (problem || P.said[0])) reactions_are(P.said[0] ? P.said : USUAL);   // the last of them: what the account has counts again
  if (problem) say_problem(problem);
}
static void reactions_save(const char *const next[4]) {
  AzaBuf b = {};
  AzaJsonOut out = {.buf = &b};
  aza_json_open(&out);
  aza_json_key(&out, "type"), aza_json_put_text(&out, REACTIONS);
  aza_json_key(&out, "content"), aza_json_open(&out);
  aza_json_key(&out, "reactions"), aza_json_open_list(&out);
  for (int i = 0; i < 4; i++) aza_json_put_text(&out, next[i]);
  aza_json_close_list(&out), aza_json_close(&out), aza_json_close(&out);
  P.reacting++;
  reactions_are(next);
  ask_in_turn(REACTIONS, "setAccountData", b.at, reactions_kept, account_of(account_now()));
  aza_free(&b);
}
void reactions_set(int i, const char *key) {                  // one that stands in another place changes places with it
  if (!P.on || i < 0 || i > 3 || !key || !*key || !strcmp(reactions[i], key)) return;
  const char *next[4];
  memcpy(next, reactions, sizeof next);
  for (int k = 0; k < 4; k++) if (!strcmp(next[k], key)) next[k] = next[i];
  next[i] = key;
  reactions_save(next);
}
void reactions_move(int from, int to) {
  if (!P.on || from == to || from < 0 || from > 3 || to < 0 || to > 3) return;
  const char *next[4], *it = reactions[from];
  memcpy(next, reactions, sizeof next);
  for (int k = from; k != to; k += to > from ? 1 : -1) next[k] = next[k + (to > from ? 1 : -1)];
  next[to] = it;
  reactions_save(next);
}

// ==== an account comes and goes ====================================================================

static void opened(void) {
  P.on = true;
  colors_read();
}
static void ended(void) {
  P.on = false;
  for (int i = 0; i < P.count; i++) free(P.all[i].id);
  memset(P.all, 0, sizeof P.all);
  memset(P.index, 0, sizeof P.index);
  P.count = P.asking = P.color_asking = P.reacting = 0;
  P.waits = P.colors_other = false;
  keep_set_json(COLORS_KEPT, NULL);
  said_go();
  reactions_are(USUAL);
}
static void front(bool on) {
  if (!on) { colors_keep(); return; }
  uint64_t now = aza_ticks_ms();
  for (int i = 0; i < P.count; i++) if (P.all[i].fetched && now - P.all[i].fetched >= FRESH_MS && P.all[i].due > now) P.all[i].due = now;
  az_wake();
}
void people_start(void) {
  when_open(opened);
  when_ended(ended);
  when_settings(settings_came);
  when_front(front);
}
