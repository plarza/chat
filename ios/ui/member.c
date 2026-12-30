// Somebody in a chat: who they are, writing to them, what they may do there, and being rid of them.
#include "info.h"
#include "yours.h"
#include <stdio.h>
#include <stdlib.h>

enum { COPY = IN_MEMBER, WRITE_TO, POWER, IGNORE, KICK, BAN };

typedef struct {
  char room[256], user[256];
  Crowd *crowd;
  char name[256], face[256];                                  // from their profile, where they aren't in the chat
  bool writes;                                                // a chat with them is on its way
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
  if (shown && !strcmp(shown->user, a->user)) az_sheet_close();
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
  az_sheet_close_all(false);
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

// ---- the sheet

typedef struct { KitRow rows[3][4]; int count[3]; } Rows_;
static Rows_ rows_of(const Member_ *m) {
  Rows_ r = {};
  const Crowd *c = m->crowd;
  const Somebody *s = crowd_find(c, m->user);
  bool me = you()->id && !strcmp(you()->id, m->user), under = s && !s->away && s->power < c->mine;
#define ADD(g, ...) r.rows[g][r.count[g]++] = (KitRow){__VA_ARGS__}
  if (!me) ADD(0, .icon = AZ_MESSAGE_CIRCLE, .title = "Message", .what = WRITE_TO, .off = m->writes);
  ADD(0, .icon = AZ_COPY, .title = "Copy user ID", .what = COPY);
  if (me) return r;
  if (c->can[NEEDS_ROLES] && under) {
    if (s->power < 100 && c->mine >= 100) ADD(1, .icon = AZ_CROWN, .title = "Make admin", .what = POWER, .n = 100);
    if (s->power != 50 && c->mine > 50) ADD(1, .icon = AZ_SHIELD, .title = "Make moderator", .what = POWER, .n = 50);
    if (s->power > 0) ADD(1, .icon = AZ_USER, .title = "Make member", .what = POWER, .n = 0);
  }
  bool ignored_ = is_ignored(m->user);
  ADD(2, .icon = ignored_ ? AZ_USER : AZ_USER_X, .title = ignored_ ? "Stop ignoring" : "Ignore", .red = !ignored_, .what = IGNORE, .n = ignored_);
  if (under && c->kick) ADD(2, .icon = AZ_LOG_OUT, .title = "Remove from chat", .red = true, .what = KICK);
  if (under && c->ban) ADD(2, .icon = AZ_BAN, .title = "Ban", .red = true, .what = BAN);
#undef ADD
  return r;
}
static float head_high(void) { return 28 + 88 + 12 + sized(21) * 1.2f + 4 + sized(14) * 1.2f + 20; }
static float high(void *of, float w) {
  Rows_ r = rows_of(of);
  float y = head_high();
  for (int g = 0; g < 3; g++) {
    for (int k = 0; k < r.count[g]; k++) y += kit_row_high(w - 2 * MARGIN, &r.rows[g][k]);
    if (r.count[g]) y += 28;
  }
  return y + 32;
}
static void member_draw(void *of, float w, float h, Rect safe) {
  Member_ *m = of;
  const Somebody *s = crowd_find(m->crowd, m->user);
  const char *name = s ? s->name : *m->name ? m->name : short_name(m->user), *face = s ? s->face : *m->face ? m->face : NULL;
  az_fill((Rect){0, 0, w, h}, 0, theme.main);
  float y = 28 - m->scroll.at;
  Rect at = {w / 2 - 44, y, 88, 88};
  avatar(at, face, name, m->user, 1);
  avatar_here(at, m->user, theme.main, 1);
  y += 88 + 12;
  az_text(w / 2, y + sized(21) * .95f, name, (TextStyle){.size = sized(21), .weight = 700, .track = -.5f, .color = name_color(m->user, theme.dark, theme.fg), .flags = TEXT_CENTER, .max = w - 2 * MARGIN});
  y += sized(21) * 1.2f + 4;
  Here is = here(m->user);
  const char *role = s ? role_of(s->power) : NULL, *there = is == HERE_ONLINE ? "Online" : is == HERE_AWAY ? "Away" : NULL;
  az_text(w / 2, y + sized(14) * .95f, say("%s%s%s%s%s", m->user, role ? " · " : "", role ? role : "", there ? " · " : "", there ? there : ""), (TextStyle){.size = sized(14), .weight = 400, .color = theme.subtle, .flags = TEXT_CENTER, .max = w - 2 * MARGIN});
  y += sized(14) * 1.2f + 20;
  Rows_ r = rows_of(m);
  for (int g = 0; g < 3; g++)
    if (r.count[g]) y = info_rows(MARGIN, y, w - 2 * MARGIN, NULL, r.rows[g], r.count[g]) + 16;
  az_scroll_area(&m->scroll, (Rect){0, 0, w, h}, y + m->scroll.at + h - safe.y - safe.h - h);
}

void member_act(int what, int n) {
  Member_ *m = shown;
  if (!m) return;
  Asks *a = asks(m);
  switch (what) {
    case COPY: host_copy(m->user), az_felt(AZ_TICK), az_say("Copied", NULL, NULL); break;
    case WRITE_TO: {
      if (m->writes) break;
      m->writes = true;
      char *json = json_one(m->user);
      ask("dmRoom", json, had_chat, to(m));
      free(json);
      break;
    }
    case POWER:
      az_felt(AZ_TICK);
      a->level = n;
      if (n < 100) set_power(a);
      else az_ask(&(AzAsk){.title = say("Make %s an admin?", a->name), .text = "They’ll have the same power as you, so you won’t be able to undo it.", .yes = "Make admin", .no = "Cancel", .did = promoted, .of = a});
      a = NULL;
      break;
    case IGNORE:
      if (n) unignore(m->user), az_felt(AZ_TICK);
      else az_ask(&(AzAsk){.title = say("Ignore %s?", a->name), .text = "You won’t see their messages or invites. Undo it in Settings → Security.", .yes = "Ignore", .no = "Cancel", .red = true, .did = ignores, .of = a}), a = NULL;
      break;
    case KICK:
    case BAN:
      a->ban = what == BAN;
      az_ask(&(AzAsk){.title = say(a->ban ? "Ban %s?" : "Remove %s?", a->name), .text = a->ban ? "They’re removed and can’t come back until unbanned." : "They can come back if the room lets them.", .yes = a->ban ? "Ban" : "Remove", .no = "Cancel", .red = true, .did = takes_out, .of = a});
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
  az_sheet_open((AzSheetPage){.name = "Profile", .draw = member_draw, .high = high, .gone = gone, .of = m});
}
