// Somebody in a chat: who they are, writing to them, what they may do there, and being rid of them.
#include "info.h"
#include "yours.h"
#include "sheet.h"
#include <stdio.h>
#include <stdlib.h>

enum { COPY = IN_MEMBER, WRITE_TO, POWER, IGNORE, KICK, BAN, OUT };

typedef struct {
  char room[256], user[256];
  Crowd *crowd;
  char name[256], face[256];                                  // from their profile, where they aren't in the chat
  bool writes;                                                // a chat with them is on its way
  bool first, sheet;                                          // it is a page of its own that came out of what was touched; it lies on a sheet, over another one
  AzScroll scroll;
} Member_;
static Member_ *shown;
static int turns;                                             // of `now`: what comes back late is for one that may be gone

static void gone(void *of) {
  Member_ *m = of;
  if (shown == m) shown = NULL, turns++;
  az_scroll_forget(m, sizeof *m);
  crowd_drop(m->crowd);
  free(m);
}
static void goes_away(void) { shown->sheet ? az_sheet_close() : detail_back(); }
static bool is_ignored(const char *user) {
  const char *const *all;
  for (int n = ignored(&all); n--;)
    if (!strcmp(all[n], user)) return true;
  return false;
}

// ---- what is asked of the server

typedef struct { char room[256], user[256], name[128]; int level, was; bool ban; } Asks;
static Asks *asks(const Member_ *m) {
  Asks *a = AZA_NEW(Asks);
  memcpy(a->room, m->room, sizeof a->room);
  memcpy(a->user, m->user, sizeof a->user);
  const Somebody *s = crowd_find(m->crowd, m->user);
  az_copy_text(a->name, sizeof a->name, s ? s->name : *m->name ? m->name : m->user);
  a->was = s ? s->power : 0;
  return a;
}
// As it was, in whatever still shows it.
static void undone(const Asks *a, const char *problem) {
  Crowd *c = crowd_hold(a->room);
  Somebody *s = crowd_find(c, a->user);
  if (s) s->away = false, s->power = a->was, crowd_count(c);
  crowd_drop(c);
  say_problem(problem);
  az_wake();
}
static void out(void *of, const char *problem, const AzaJson *answer) {
  if (problem) undone(of, problem);
  else az_felt(AZ_DONE);
  free(of);
}
static void takes_out(void *of, bool yes) {
  Asks *a = of;
  if (!yes) return free(a);
  Crowd *c = crowd_hold(a->room);
  Somebody *s = crowd_find(c, a->user);
  if (s) s->away = true, crowd_count(c);
  crowd_drop(c);
  char *json = json_of("{s:s,s:s}", "roomId", a->room, "userId", a->user);
  ask(a->ban ? "ban" : "kick", json, out, a);
  free(json);
  if (shown && !strcmp(shown->user, a->user)) goes_away();
}
static void levelled(void *of, const char *problem, const AzaJson *answer) { out(of, problem, answer); }
// The levels as the server has them now, with theirs changed: another change of somebody else's isn't undone by it.
static void got_levels(void *of, const char *problem, const AzaJson *l) {
  Asks *a = of;
  if (problem) return undone(a, problem), free(a);
  AzaBuf b = {};
  AzaJsonOut o = {.buf = &b};
  aza_json_open(&o);
  AZA_EACH(k, l)
    if (!aza_same(k->key, AZA_STR("users"))) aza_json_key_str(&o, k->key), aza_json_put(&o, k);
  aza_json_key(&o, "users");
  aza_json_open(&o);
  AZA_EACH(k, aza_json_get(l, "users"))
    if (!aza_same(k->key, aza_str(a->user))) aza_json_key_str(&o, k->key), aza_json_put(&o, k);
  aza_json_key(&o, a->user);
  aza_json_put_int(&o, a->level);
  aza_json_close(&o);
  aza_json_close(&o);
  char *path = state_path(a->room, "m.room.power_levels");
  ask_server("PUT", path, b.at, levelled, a);
  aza_free(&b), free(path);
}
static void set_power(Asks *a) {                              // takes it over
  Crowd *c = crowd_hold(a->room);
  Somebody *s = crowd_find(c, a->user);
  if (s) s->power = a->level, c->turn++;
  crowd_drop(c);
  char *path = state_path(a->room, "m.room.power_levels");
  ask_server("GET", path, NULL, got_levels, a);
  free(path);
  az_wake();
}
static void promoted(void *of, bool yes) { yes ? set_power(of) : free(of); }

static void was_ignored(void *of, const char *problem, const AzaJson *answer) {
  Asks *a = of;
  if (problem) say_problem(problem);
  else az_felt(AZ_DONE), az_say(say("Ignored %s", a->name), NULL, NULL);
  free(a);
}
static void ignores(void *of, bool yes) {
  Asks *a = of;
  if (!yes) return free(a);
  char *json = json_one(a->user);
  ask("ignoreUser", json, was_ignored, a);
  free(json);
}

typedef struct { int turn; char user[]; } To;
static To *to(const Member_ *m) {
  To *t = aza_alloc(sizeof *t + strlen(m->user) + 1);
  t->turn = turns;
  strcpy(t->user, m->user);
  return t;
}
static void goes(To *t, const char *problem, const char *room) {
  bool here = shown && t->turn == turns;
  if (here) shown->writes = false;
  free(t);
  az_wake();
  if (problem) return say_problem(problem);
  if (!room || !here) return;                                 // the sheet was closed: it isn't wanted any more, and stands in the list
  char id[256];
  az_copy_text(id, sizeof id, room);
  go_chat(id, NULL);
}
static void made_chat(void *of, const char *problem, const AzaJson *answer) { goes(of, problem, aza_json_str(answer).at); }
static void had_chat(void *of, const char *problem, const AzaJson *answer) {
  To *t = of;
  AzaStr room = aza_json_str(answer);
  if (problem || room.length) return goes(t, problem, room.at);
  if (!shown || t->turn != turns) return free(t);
  const char *const them[] = {t->user, NULL};
  char *json = json_of("{s:b,s:b,s:a,s:b}", "isPublic", false, "encrypted", true, "invite", them, "isDm", true);
  ask("createRoom", json, made_chat, t);
  free(json);
}

// ---- the page

static const char *role(int power) { const char *is = role_of(power); return is ? is : "Member"; }
// What you may make them: of the three what is no more than you have yourself, and what they are.
static int roles(const Member_ *m, int out[3]) {
  const Crowd *c = m->crowd;
  const Somebody *s = crowd_find(c, m->user);
  bool me = you()->id && !strcmp(you()->id, m->user);
  if (me || !s || s->away || s->power >= c->mine || !c->can[NEEDS_ROLES]) return 0;
  int n = 0;
  if (c->mine >= 100) out[n++] = 100;
  if (c->mine > 50 || s->power == 50) out[n++] = 50;
  out[n++] = 0;
  return n > 1 ? n : 0;
}
static bool has_role(const Somebody *s, int level) { return level == 100 ? s->power >= 100 : level == 50 ? s->power >= 50 && s->power < 100 : s->power < 50; }
static AzChoice role_choice(int i) {
  int all[3], n = shown ? roles(shown, all) : 0;
  const Somebody *s = shown ? crowd_find(shown->crowd, shown->user) : NULL;
  if (i >= n || !s) return (AzChoice){.icon = AZ_NONE, .title = ""};
  bool on = has_role(s, all[i]);
  return (AzChoice){.icon = on ? AZ_CHECK : (AzIcon)AZ_NONE, .title = role(all[i]), .ticked = on};
}
static void role_did(int i) {
  int all[3], n = shown ? roles(shown, all) : 0;
  const Somebody *s = shown ? crowd_find(shown->crowd, shown->user) : NULL;
  if (i >= n || !s || (s->power == all[i])) return;
  Asks *a = asks(shown);
  a->level = all[i];
  if (a->level < 100) az_felt(AZ_TICK), set_power(a);
  else az_ask(&(AzAsk){.title = say("Make %s an admin?", a->name), .text = "They’ll have the same power as you, so you won’t be able to undo it.", .yes = "Make admin", .no = "Cancel", .did = promoted, .of = a});
}
typedef struct { KitRow rows[2][3]; int count[2]; bool writes; } Rows_;
static Rows_ rows_of(const Member_ *m) {
  Rows_ r = {};
  const Crowd *c = m->crowd;
  const Somebody *s = crowd_find(c, m->user);
  bool me = you()->id && !strcmp(you()->id, m->user), under = s && !s->away && s->power < c->mine;
#define ADD(g, ...) r.rows[g][r.count[g]++] = (KitRow){.icon = AZ_NONE, __VA_ARGS__}
  ADD(0, .title = "Address", .value = m->user, .what = COPY);
  int all[3];
  bool may = roles(m, all) > 0;
  if (s && (may || role_of(s->power))) ADD(0, .title = "Role", .value = role(s->power), .go = may, .what = may ? POWER : 0);
  if (me) return r;
  r.writes = true;
  bool ignored_ = is_ignored(m->user);
  ADD(1, .title = ignored_ ? "Stop ignoring" : "Ignore", .what = IGNORE, .n = ignored_);
  if (under && c->kick) ADD(1, .title = "Remove from chat", .red = true, .what = KICK);
  if (under && c->ban) ADD(1, .title = "Ban", .red = true, .what = BAN);
#undef ADD
  return r;
}
static const char *name_of(const Member_ *m) {
  const Somebody *s = crowd_find(m->crowd, m->user);
  return s ? s->name : *m->name ? m->name : short_name(m->user);
}
static void its_picture(void *of, Rect r, float a) {
  const Member_ *m = of;
  const Somebody *s = crowd_find(m->crowd, m->user);
  avatar(r, s ? s->face : *m->face ? m->face : NULL, name_of(m), m->user, a);
  avatar_here(r, m->user, m->sheet ? sheet_ground() : detail_ground(), a);
}
enum { PILL_HIGH = 50, SHEET_TOP = 28 };
static float high(void *of, float w) {                        // of the sheet
  Rows_ r = rows_of(of);
  float y = SHEET_TOP + 80 + 8 + sized(26) * 1.25f + (here(((Member_ *)of)->user) ? 2 + sized(13) * 1.3f : 0) + 24;
  for (int g = 0; g < 2; g++) {
    for (int k = 0; k < r.count[g]; k++) y += kit_row_high(w - 2 * MARGIN, &r.rows[g][k]);
    if (r.count[g]) y += 20;
  }
  return y + (r.writes ? PILL_HIGH + 20 : 0);
}
static void member_draw(void *of, float w, float h, Rect safe) {
  Member_ *m = of;
  Color ground = detail_ground();
  float foot = h - safe.y - safe.h;
  if (m->sheet) ground = sheet_ground(), safe.y = SHEET_TOP;
  if (!m->first) az_fill((Rect){0, 0, w, h + 128}, 0, ground);
  kit_ground = m->sheet ? sheet_card() : az_menu_group;
  Here is = here(m->user);
  float x = MARGIN, wide = w - 2 * MARGIN;
  float y = detail_face(&(DetailFace){.name = name_of(m), .under = is == HERE_ONLINE ? "Online" : is == HERE_AWAY ? "Away" : NULL, .picture = its_picture, .of = m, .first = m->first}, &m->scroll, w, safe), named = y + m->scroll.at;
  y += 24;
  Rows_ r = rows_of(m);
  for (int g = 0; g < 2; g++)
    if (r.count[g]) y = info_rows(x, y, wide, NULL, r.rows[g], r.count[g]) + 20;
  Stands at = kit_stands(foot, foot);
  float pill = h - foot - at.over - PILL_HIGH, under = r.writes ? h - pill : foot;
  az_scroll_area(&m->scroll, (Rect){0, 0, w, h}, y + m->scroll.at + under - h);
  if (r.writes) {
    if (!m->sheet) az_wash_out((Rect){0, pill - 40, w, h - pill + 40}, h - pill - 25, ground, 1, true);
    kit_pill((Rect){at.side, pill, w - 2 * at.side, PILL_HIGH}, AZ_NONE, "Message", PILL_FIRST, !m->writes, 1, WRITE_TO, 0);
  }
  if (m->sheet) mirror_wide = w, sheet_bar(w, NULL, 0, 0, m->scroll.at, OUT);
  else {
    float small = detail_gone(&m->scroll, named - safe.y - 26);
    if (m->first) detail_name_gone(small);
    detail_bar(name_of(m), &m->scroll, small, 0, w, safe);
  }
  kit_ground = (Color){};
}

void member_act(int what, int n) {
  Member_ *m = shown;
  if (!m) return;
  if (what == OUT) return az_sheet_close();
  Asks *a = asks(m);
  switch (what) {
    case COPY: host_copy(m->user), az_felt(AZ_TICK), az_say("Address copied", NULL, NULL); break;
    case WRITE_TO: {
      if (m->writes) break;
      m->writes = true;
      char *json = json_one(m->user);
      ask("dmRoom", json, had_chat, to(m));
      free(json);
      break;
    }
    case POWER: {
      int all[3];
      open_choices(&(AzChoices){.title = "Role", .count = roles(m, all), .at = role_choice, .did = role_did});
      break;
    }
    case IGNORE:
      if (n) unignore(m->user), az_felt(AZ_TICK);
      else az_ask(&(AzAsk){.title = say("Ignore %s?", a->name), .text = "You won’t see their messages or invites. Undo it in Settings → Security.", .yes = "Ignore", .no = "Cancel", .did = ignores, .of = a}), a = NULL;
      break;
    case KICK:
    case BAN:
      a->ban = what == BAN;
      az_ask(&(AzAsk){.title = say(a->ban ? "Ban %s?" : "Remove %s?", a->name), .text = a->ban ? "They’re removed and can’t come back until unbanned." : "They can come back if the chat lets them.", .yes = a->ban ? "Ban" : "Remove", .no = "Cancel", .red = true, .did = takes_out, .of = a});
      a = NULL;
      break;
  }
  free(a);
  az_wake();
}

static void got_profile(void *of, const char *problem, const AzaJson *answer) {
  To *t = of;
  if (shown && t->turn == turns && !problem) {
    AzaStr name = aza_json_str(aza_json_get(answer, "displayName")), face = aza_json_str(aza_json_get(answer, "avatarUrl"));
    if (name.at) az_copy_text(shown->name, sizeof shown->name, name.at);
    if (face.at) az_copy_text(shown->face, sizeof shown->face, face.at);
    az_wake();
  }
  free(t);
}
void open_member(const char *room, const char *user) {
  if (!user || !*user) return;
  Member_ *m = AZA_NEW(Member_);
  az_copy_text(m->room, sizeof m->room, room);
  az_copy_text(m->user, sizeof m->user, user);
  m->crowd = crowd_hold(room);
  shown = m, turns++;
  char *json = json_one(user);
  if (!crowd_find(m->crowd, user)) ask("profile", json, got_profile, to(m));
  free(json);
  m->sheet = az_sheets() > 0, m->first = !m->sheet && !detail_is_open();
  if (m->sheet) az_sheet_open((AzSheetPage){.name = "Profile", .draw = member_draw, .high = high, .gone = gone, .of = m});
  else if (m->first) detail_open((AzPage){"Profile", member_draw, NULL, gone, m}, false, room, its_picture);
  else detail_push((AzPage){"Profile", member_draw, NULL, gone, m});
}
