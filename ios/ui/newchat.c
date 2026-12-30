// Who with: a touch goes to the chat with them. For a group they are picked, one after the other, and stand over the list with their pictures; so are those who are to come into a chat there
// is. And what an address or a link leads to.
#include "sheet.h"
#include <stdio.h>
#include <stdlib.h>

static const char *const FIELD = "newchat", *const NAMED = "newchat.name";
enum { MOST = 128 };

static struct {
  uint64_t turn;                                              // 0: it isn't open. Another number for each time it is
  char *room;                                                 // the chat they are asked into; NULL: a new one
  char **here;                                                // who is in it
  int here_count;
  Directory *people;
  bool several;                                               // a group, or people for a chat: they are picked. Else a touch is all
  struct Pick { const Listing *who; Spring in, x; Rect from; bool goes; } picks[MOST];   // in the order they were picked; goes: not any more, and it is still seen
  int pick_count;
  Rect faces[64];                                             // where the pictures of the rows stand, by their number: a picture that is picked comes out of there
  char query[512], name[256], starting[256];                  // starting: whose chat is being made
  bool busy, making, leaves;                                          // leaves: it is on its way out, and another may be opened already
  Address address;                                            // what is typed is one
  AzScroll scroll, across;
  Spring group, strip, naming, rise;                          // to picking several; the pictures over the list; the group's name; the button
} at;
static uint64_t turns;
static char at_foot[256];                                      // what the button says
enum { NC_GROUP = NC_CHAT + 1 };

static bool is_here(const char *id) {
  for (int i = 0; i < at.here_count; i++)
    if (!strcmp(at.here[i], id)) return true;
  return false;
}
static int chosen_at(const char *id) {
  for (int i = 0; i < at.pick_count; i++)
    if (!at.picks[i].goes && !strcmp(at.picks[i].who->id, id)) return i;
  return -1;
}
static int chosen_count(void) {
  int n = 0;
  for (int i = 0; i < at.pick_count; i++) n += !at.picks[i].goes;
  return n;
}
static const Listing *chosen(int n) {
  for (int i = 0; i < at.pick_count; i++)
    if (!at.picks[i].goes && !n--) return at.picks[i].who;
  return NULL;
}
static void unpick(int i) { at.picks[i].goes = true, at.picks[i].in.to = 0; }
static void drop_pick(int i) {
  aza_snap_drop(at.picks[i].who);
  memmove(at.picks + i, at.picks + i + 1, (size_t)(--at.pick_count - i) * sizeof *at.picks);
}
static void pick(const Listing *l, int row) {
  if (at.pick_count == MOST) return;
  Rect from = row >= 0 ? at.faces[row & 63] : (Rect){};
  at.picks[at.pick_count++] = (struct Pick){.who = aza_snap_hold(l), .in = {0, 1, 0}, .x = {-1, 0, 0}, .from = from};
  az_felt(AZ_TICK);
}
// Those there are to pick, or to go to.
static const Listing *found_at(bool person, int n) {
  const Listings *f = directory_found(at.people);
  for (int i = 0; i < f->count; i++) {
    const Listing *l = f->all[i];
    if (l->person != person || (person && is_here(l->id)) || (!person && at.room)) continue;
    if (!n--) return l;
  }
  return NULL;
}
static int found_count(bool person) {
  int n = 0;
  while (found_at(person, n)) n++;
  return n;
}

// ---- opening and closing

static void leaves(void *of) {
  if ((uint64_t)(uintptr_t)of == at.turn) at.leaves = true;
}
static void gone(void *of) {
  if ((uint64_t)(uintptr_t)of != at.turn) return;
  if (az_typing_is(FIELD) || az_typing_is(NAMED)) az_type_end();
  for (int i = 0; i < at.pick_count; i++) aza_snap_drop(at.picks[i].who);
  for (int i = 0; i < at.here_count; i++) free(at.here[i]);
  directory_free(at.people);
  free(at.here), free(at.room);
  az_scroll_forget(&at, sizeof at);
  at = (typeof(at)){};
}
static void looks_for(const char *typed) {
  az_copy_text(at.query, sizeof at.query, typed);
  address_in(at.query, &at.address);
  directory_for(at.people, at.query);
  az_scroll_reset(&at.scroll);
  az_wake();
}
static void starts_with(const Listing *l, bool asks);
static void clears(void) {                                    // free for the next name
  looks_for("");
  if (az_typing_is(FIELD)) az_type_as(FIELD, "", false, AZ_FIELD_ADDRESS);
}
static void typed(const char *text, bool done) {
  if (at.turn && strcmp(text, at.query)) looks_for(text);
  if (!at.turn || !done || !az_returned || !*at.query) return;   // return is the first of them
  const Listing *first = NULL;
  for (int n = 0; (first = found_at(true, n)) && at.several && chosen_at(first->id) >= 0;) n++;
  if (!first || at.busy) return;
  if (!at.several) return starts_with(first, true);
  pick(first, 0);
  looks_for("");
  az_type_as(FIELD, "", false, AZ_FIELD_ADDRESS);
}
static void named(const char *text, bool done) {
  if (at.turn) az_copy_text(at.name, sizeof at.name, text), az_wake();
}

static void came(void *of, const char *problem, const Member *m, int n) {
  uint64_t turn = (uint64_t)(uintptr_t)of;
  if (turn != at.turn || problem) return;
  at.here = aza_alloc_many((size_t)n + 1, sizeof *at.here);
  for (int i = 0; i < n; i++) at.here[at.here_count++] = strdup(m[i].id);
  az_wake();
}
static void draw(void *of, float w, float h, Rect safe);
static bool step(void *of, float dt);
static bool to_one(void *of);
static void open_with(const char *room, const char *typed_) {
  if (at.turn && !at.leaves) return;
  if (at.turn) gone((void *)(uintptr_t)at.turn);
  at.turn = ++turns;
  at.room = room ? strdup(room) : NULL;
  at.several = room, at.group = (Spring){at.several, at.several, 0};
  at.people = directory_new();
  looks_for(typed_ ? typed_ : "");
  if (room) members(room, came, (void *)(uintptr_t)at.turn);
  az_sheet_open((AzSheetPage){.name = room ? "Add people" : "New chat", .draw = draw, .step = step, .gone = gone, .back = leaves, .step_back = to_one, .of = (void *)(uintptr_t)at.turn});
}
void open_new_chat(void) { open_with(NULL, NULL); }
void open_add_people(const char *room) { open_with(room, NULL); }
static const Chat *chat_with_address(const char *is) {
  const Chat *r = room(is);
  if (r) return r;
  Section s[4];
  for (int i = 0, n = rooms_sections(NULL, s); i < n; i++)
    for (int k = 0; k < s[i].count; k++)
      if (s[i].rooms[k]->alias && !strcmp(s[i].rooms[k]->alias, is)) return s[i].rooms[k];
  return NULL;
}
void open_address(const char *typed_) {
  Address a;
  if (!address_in(typed_, &a)) return;
  const Chat *r = a.kind == ADDRESS_ROOM ? chat_with_address(a.is) : NULL;
  if (r && !r->invite && !r->space) return go_chat(r->id, *a.event ? a.event : NULL);
  if (r && r->space && !r->invite) return go_space(r->id);
  open_with(NULL, typed_);
}

// ---- starting it

static void goes_to(const char *id) {
  az_felt(AZ_DONE);
  az_sheet_close();
  go_chat(id, NULL);
}
static void made(void *of, const char *problem, const AzaJson *answer) {
  if ((uint64_t)(uintptr_t)of != at.turn) return;
  at.busy = at.making = false, *at.starting = 0;
  AzaStr id = aza_json_str(answer);
  if (problem) say_problem(problem);
  else if (id.length) goes_to(id.at);
  az_wake();
}
static void make(void) {                                      // with whoever `starting` is, else with those that are picked
  AzaBuf buf = {};
  AzaJsonOut out = {.buf = &buf};
  AzaStr name = aza_trim(aza_str(at.name));
  int n = *at.starting ? 1 : chosen_count();
  aza_json_open(&out);
  aza_json_key(&out, "isPublic"), aza_json_put_bool(&out, false);
  aza_json_key(&out, "encrypted"), aza_json_put_bool(&out, true);
  aza_json_key(&out, "isDm"), aza_json_put_bool(&out, n == 1);
  aza_json_key(&out, "invite");
  aza_json_open_list(&out);
  for (int i = 0; i < n; i++) aza_json_put_text(&out, *at.starting ? at.starting : chosen(i)->id);
  aza_json_close_list(&out);
  if (n > 1 && name.length) aza_json_key(&out, "name"), aza_json_put_str(&out, name);
  aza_json_close(&out);
  at.making = true;
  ask("createRoom", buf.at, made, (void *)(uintptr_t)at.turn);
  aza_free(&buf);
}
static void invites_them(void *of, bool yes) {
  if ((uint64_t)(uintptr_t)of != at.turn) return;
  if (yes) return make();
  at.busy = false, *at.starting = 0;
}
// The chat you already have with someone, rather than a second one. Where there is none they are sent an invitation, and one touch of a name in a list isn't enough for that.
static bool asks_first;
static void known(void *of, const char *problem, const AzaJson *answer) {
  if ((uint64_t)(uintptr_t)of != at.turn) return;
  AzaStr id = aza_json_str(answer);
  if (problem) at.busy = false, *at.starting = 0, say_problem(problem);
  else if (id.length) goes_to(id.at);
  else if (!asks_first) make();
  else az_ask(&(AzAsk){.title = say("Start a chat with %s?", short_name(at.starting)), .text = say("%s gets an invitation, and can write to you once they accept it.", at.starting), .yes = "Start chat", .no = "Cancel", .did = invites_them, .of = of});
  az_wake();
}
static void starts_with(const Listing *l, bool asks) {
  if (at.busy) return;
  at.busy = true, asks_first = asks;
  az_copy_text(at.starting, sizeof at.starting, l->id);
  AzaBuf buf = {};
  aza_json_put_text(&(AzaJsonOut){.buf = &buf}, l->id);
  ask("dmRoom", buf.at, known, (void *)(uintptr_t)at.turn);
  aza_free(&buf);
}

// One after the other: whoever couldn't be asked stays picked.
typedef struct { uint64_t turn; char *room, **ids, *first; int count, next, went; } Inviting;
static void invites(Inviting *v);
static void invited(void *of, const char *problem, const AzaJson *answer) {
  Inviting *v = of;
  if (problem) say_problem(problem);
  else {
    v->went++;
    int i = v->turn == at.turn ? chosen_at(v->ids[v->next]) : -1;
    if (i >= 0) unpick(i);
  }
  if (!problem && ++v->next < v->count) return invites(v);
  if (!problem) {
    az_felt(AZ_DONE);
    az_say(v->count == 1 ? say("Invited %s", v->first) : say("Invited %d people", v->count), NULL, NULL);
    if (v->turn == at.turn) az_sheet_close();
  }
  if (v->turn == at.turn) at.busy = false;
  for (int i = 0; i < v->count; i++) free(v->ids[i]);
  free(v->ids), free(v->room), free(v->first), free(v);
  az_wake();
}
static void invites(Inviting *v) {
  char *json = json_of("{s:s,s:s}", "roomId", v->room, "userId", v->ids[v->next]);
  ask("invite", json, invited, v);
  free(json);
}
static void start(void) {
  int n = chosen_count();
  if (at.busy || !n) return;
  if (!at.room && n == 1) return starts_with(chosen(0), false);
  at.busy = true;
  if (!at.room) return make();
  Inviting *v = AZA_NEW(Inviting);
  *v = (Inviting){.turn = at.turn, .room = strdup(at.room), .ids = aza_alloc_many((size_t)n, sizeof *v->ids), .first = strdup(chosen(0)->name), .count = n};
  for (int i = 0; i < n; i++) v->ids[i] = strdup(chosen(i)->id);
  invites(v);
}

// ---- a chat that isn't yours yet

typedef struct { uint64_t turn; bool space, knock; char event[256]; } Joining;
static void joined(void *of, const char *problem, const AzaJson *answer) {
  Joining *j = of;
  AzaStr id = aza_json_str(answer);
  if (j->turn == at.turn) at.busy = false;
  if (problem) say_problem(problem);
  else {
    az_felt(AZ_DONE);
    if (j->turn == at.turn) az_sheet_close();
    if (j->knock) az_say("Asked to join", NULL, NULL);
    else if (j->space) go_space(id.at);
    else if (id.length && j->turn == at.turn) go_chat(id.at, *j->event ? j->event : NULL);
  }
  free(j);
  az_wake();
}
static void goes_in(const Listing *l) {
  const Chat *mine = room(l->id);
  if (mine && !mine->invite) {
    char *id = strdup(l->id), *event = *at.address.event ? strdup(at.address.event) : NULL;
    bool space = mine->space;
    az_sheet_close();
    if (space) go_space(id);
    else go_chat(id, event);
    free(id), free(event);
    return;
  }
  if (at.busy) return;
  at.busy = true;
  Joining *j = AZA_NEW(Joining);
  *j = (Joining){.turn = at.turn, .space = l->space, .knock = l->knock};
  az_copy_text(j->event, sizeof j->event, at.address.event);
  Address a = at.address;
  if (a.kind != ADDRESS_ROOM) {                               // one that was found by its name
    a = (Address){.kind = ADDRESS_ROOM};
    az_copy_text(a.is, sizeof a.is, l->alias ? l->alias : l->id);
  }
  if (!l->knock) return directory_join(&a, joined, j);
  AzaBuf path = {};
  aza_add_text(&path, "/_matrix/client/v3/knock/");
  aza_add_url(&path, aza_str(a.is));
  for (int i = 0; i < a.vias; i++) aza_add_text(&path, i ? "&server_name=" : "?server_name="), aza_add_url(&path, aza_str(a.via[i]));
  ask_server("POST", path.at, "{}", joined, j);
  aza_free(&path);
}

// ---- drawing

static const float PICTURE = 56, CELL = 72;                   // of somebody who is picked
static float strip_high(void) { return PICTURE + 6 + sized(12) * 1.3f + 12; }
static bool written_with(const char *id) {                    // there is a chat with them: their name says enough
  Section s[4];
  for (int i = 0, n = rooms_sections(NULL, s); i < n; i++)
    for (int k = 0; k < s[i].count; k++)
      if (s[i].rooms[k]->with && !strcmp(s[i].rooms[k]->with, id)) return true;
  return false;
}
static bool namesake(const Listing *l) {
  for (int i = 0; i < 64; i++) {
    const Listing *o = found_at(true, i);
    if (!o) return false;
    if (o != l && !strcmp(o->name, l->name) && strcmp(o->id, l->id)) return true;
  }
  return false;
}
static const char *about(const Listing *l) {
  const char *who = l->members >= 0 ? l->members == 1 ? "1 member" : say("%d members", l->members) : NULL, *kind = l->space ? "Space" : NULL;
  const char *head = kind && who ? say("%s · %s", kind, who) : kind ? kind : who, *tail = l->topic ? l->topic : l->alias ? l->alias : NULL;
  return head && tail ? say("%s · %s", head, tail) : head ? head : tail ? tail : "";
}
// Those that are picked, side by side. Each comes out of its row and stands there from then on; a touch takes it away again.
static void strip_draw(float y, float w, float a, float g) {   // g: how much it is a group: on the way back they are gone before anything takes their place
  float end = 0, view_x = gone_by(&at.across);
  for (int i = 0, n = 0; i < at.pick_count; i++) {
    struct Pick *p = at.picks + i;
    float k = p->in.at, in = clampf(k, 0, 1), to = MARGIN + p->x.at * CELL + (CELL - PICTURE) / 2 - 8 - view_x;
    Rect r = {to, y, PICTURE, PICTURE};
    if (!p->goes && p->from.w > 0 && !az_still) r = (Rect){mixf(p->from.x, r.x, k), mixf(p->from.y, r.y, k), mixf(p->from.w, r.w, k), mixf(p->from.h, r.h, k)};
    else r = (Rect){r.x + r.w * (1 - k) * .3f, r.y + r.h * (1 - k) * .3f, r.w * mixf(.4f, 1, k), r.h * mixf(.4f, 1, k)};
    float seen = (p->goes || p->from.w <= 0 ? in : 1) * clampf(g * 2 - 1, 0, 1), said = clampf(in * 4 - 3, 0, 1) * clampf(a * 4 - 3, 0, 1) * clampf(g * 2 - 1, 0, 1);
    put_face(r, p->who->face, p->who->name, p->who->id, false, seen);
    float cross = clampf(in * 3 - 2, 0, 1) * clampf(g * 2 - 1, 0, 1), d = 20 * cross;
    if (cross > 0) {
      float cx = r.x + r.w - 5, cy = r.y + 5;
      put_fill((Rect){cx - d / 2 - 2, cy - d / 2 - 2, d + 4, d + 4}, d / 2 + 2, sheet_ground());
      put_fill((Rect){cx - d / 2, cy - d / 2, d, d}, d / 2, mix(sheet_ground(), .5f, theme.fg));
      put_icon(AZ_CLEAR, cx, cy, 8 * cross, sheet_ground());
    }
    TextStyle t = set(12, 400, fade(theme.muted, said));
    t.flags = TEXT_CENTER, t.max = CELL - 6;
    az_text(flip_x(to + PICTURE / 2), y + PICTURE + 6 + sized(12) * .95f, p->who->name, t);
    if (!p->goes && a > .5f) put_hot((Rect){to - 6, y - 4, CELL - 4, strip_high()}, NC_CHOSEN, n, say("Remove %s", p->who->name));
    n += !p->goes, end = maxf(end, (p->x.to + 1) * CELL);
  }
  across_area(&at.across, (Rect){0, y - 8, w, strip_high() + 4}, end + 2 * MARGIN - 8 - w);
}

static bool step(void *of, float dt) {
  if ((uint64_t)(uintptr_t)of != at.turn) return false;
  int n = chosen_count(), place = 0;
  at.group.to = at.several, at.strip.to = n > 0, at.naming.to = !at.room && n > 1, at.rise.to = at.several && n > 0;
  bool on = az_moves(&at.rise, dt, AZ_FEEL_SHEET);
  on |= az_moves(&at.group, dt, AZ_FEEL_ROW), on |= az_moves(&at.strip, dt, AZ_FEEL_ROW), on |= az_moves(&at.naming, dt, AZ_FEEL_ROW);
  for (int i = 0; i < at.pick_count; i++) {
    struct Pick *p = at.picks + i;
    if (p->x.at < 0) p->x = (Spring){place, place, 0};
    p->x.to = place, place += !p->goes;
    on |= az_moves(&p->x, dt, AZ_FEEL_ROW);
    on |= az_moves(&p->in, dt, p->goes ? AZ_FEEL_QUICK : AZ_FEEL_ZOOM);
    if (p->goes && p->in.at < .01f) drop_pick(i--), on = true;
  }
  return on;
}
static void draw(void *of, float w, float h, Rect safe) {
  sheet_begin(w, h);
  if ((uint64_t)(uintptr_t)of != at.turn) return;
  int n = chosen_count();
  float row = who_high(), x = MARGIN, wide = w - 2 * MARGIN, g = clampf(at.group.at, 0, 1), s = clampf(at.strip.at, 0, 1), up = clampf(at.rise.at, 0, 1);
  float top = sheet_top() + s * strip_high(), foot = mixf(maxf(az_keyboard(), h - safe.y - safe.h) + 16, sheet_foot(h, safe) + 24, up);
  Rect view = {0, top, w, h - top};
  float y = top - at.scroll.at, from = y;
  if (at.naming.at > .01f) {                                  // what it is called, if it is to be called something
    float k = clampf(at.naming.at, 0, 1), tall = maxf(52, sized(17) + 32), a = clampf(k * 2 - 1, 0, 1);
    sheet_ground_of(x, y, wide, tall, a);
    TextStyle t = set(17, 400, fade(theme.fg, a));
    t.max = wide - 2 * SHEET_PAD;
    float base = y + tall / 2 + t.size * .355f;
    if (az_typing_is(NAMED)) {
      if (!*az_typed()) put_words(x + SHEET_PAD, base, "Group name", 17, 400, fade(theme.subtle, a), t.max);
      t.flags = text_right ? TEXT_RIGHT : 0, az_field(flip_x(x + SHEET_PAD), base, az_typed(), t);
    } else put_words(x + SHEET_PAD, base, *at.name ? at.name : "Group name", 17, 400, *at.name ? t.color : fade(theme.subtle, a), t.max);
    if (a > .5f) put_hot((Rect){x, y, wide, tall}, NC_NAME, 0, "Group name");
    y += (tall + 20) * k;
  }
  if (!at.room && !*at.query && g < .99f) {                   // the way to several: it goes once it was taken
    float tall = maxf(52, sized(17) + 32), k = 1 - g, a = clampf(k * 2 - 1, 0, 1), m = y + tall / 2, in = az_press(NC_GROUP, 0);
    sheet_ground_of(x, y, wide, tall, a);
    if (in > .004f) put_fill((Rect){x + 4, y + 3, wide - 8, tall - 6}, tall / 2 - 3, fade(theme.active, in * a));
    put_icon(AZ_USERS, x + SHEET_PAD + SHEET_FACE / 2, m, 20, fade(theme.accent, a));
    put_words(x + SHEET_PAD + SHEET_FACE + 12, m + sized(17) * .355f, "New group", 17, 400, fade(theme.accent, a), wide - 96);
    if (a > .5f) put_hot((Rect){x, y, wide, tall}, NC_GROUP, 0, "New group");
    y += (tall + 20) * k;
  }
  int people = found_count(true), chats = at.several ? 0 : found_count(false);
  bool address = at.address.kind == ADDRESS_ROOM;
  if (people) {
    y = sheet_said(x, y, wide, *at.query ? NULL : "Recent", 1);
    sheet_ground_of(x, y, wide, people * row, 1);
    for (int i = 0; i < people; i++) {
      float ry = y + i * row;
      if (ry > h || ry + row < 0) continue;
      const Listing *l = found_at(true, i);
      bool on = chosen_at(l->id) >= 0, tells = !written_with(l->id) || namesake(l);   // an address only where a name isn't enough
      at.faces[i & 63] = (Rect){x + SHEET_PAD, ry + (row - SHEET_FACE) / 2, SHEET_FACE, SHEET_FACE};
      Who who = {.name = l->name, .under = tells ? l->id : NULL, .face = l->face, .id = l->id, .words = at.query, .first = !i, .marks = at.group.at, .on = az_raised(NC_PERSON, (int)(key_of(l->id) & 0x3fffffff), on), .end = at.making && !strcmp(at.starting, l->id) ? "Starting" : NULL};
      who_row((Rect){x, ry, wide, row}, &who, 1, NC_PERSON, i, say("%s, %s%s", l->name, l->id, on ? ", Selected" : ""));
    }
    y += people * row + 20;
  }
  if (chats) {
    y = sheet_said(x, y, wide, address ? NULL : "Anybody can join", 1);
    sheet_ground_of(x, y, wide, chats * row, 1);
    for (int i = 0; i < chats; i++) {
      float ry = y + i * row;
      if (ry > h || ry + row < 0) continue;
      const Listing *l = found_at(false, i);
      const Chat *mine = room(l->id);
      const char *does = mine && !mine->invite ? "Open" : l->knock ? "Ask to join" : "Join";
      Who who = {.name = l->name, .under = about(l), .face = l->face, .id = l->id, .space = l->space, .words = at.query, .first = !i, .end = does, .tint = theme.accent};
      who_row((Rect){x, ry, wide, row}, &who, 1, NC_CHAT, i, say("%s %s, %s", does, l->name, about(l)));
    }
    y += chats * row + 20;
  }
  if (!people && !chats) {
    if (!*at.query) y = kit_empty(w, y + 32, AZ_USERS, at.room ? "Who to add?" : "Who with?", "Search by name or @address.");
    else if (!directory_found(at.people)->looking) y = kit_empty(w, y + 32, AZ_SEARCH, address ? "No such chat" : "Nobody found", address ? "Check the address." : "Try their whole @address.");
  }
  az_scroll_area(&at.scroll, view, y - from - 20 + foot - view.h);
  az_keyboard_follows(view);
  sheet_melt(w, top - 8, at.scroll.at);
  sheet_find(w, FIELD, at.query, "Name or @address", NC_FIELD, NC_CLEAR);
  bool turns = !at.room;
  sheet_bar(w, at.room ? "Add people" : g > .5f ? "New group" : "New chat", turns ? fabsf(g * 2 - 1) : 1, 0);
  const char *does = at.room ? n == 1 ? say("Add %s", chosen(0)->name) : say("Add %d people", n) : n > 1 ? "Start group" : "Start chat";
  if (n) az_copy_text(at_foot, sizeof at_foot, does);         // what it says as it goes down is what it said
  sheet_do(w, h, safe, at_foot, n && !at.busy, at.rise.at, NC_BAR + 2);
  if (at.pick_count) strip_draw(sheet_top() + 2, w, s, at.room ? 1 : g);
}

// ---- touch

static bool to_one(void *of) {                                // back from a group to one: whoever was picked for it isn't any more
  if (at.room || !at.several) return false;
  for (int i = 0; i < at.pick_count; i++) unpick(i);
  return at.several = false, true;
}
void newchat_act(AzHot h) {
  const Listing *l;
  if (!at.turn) return;
  switch (h.what) {
  case NC_BAR + 2: start(); break;
  case NC_GROUP: at.several = true, az_felt(AZ_TICK); break;
  case NC_FIELD: az_type_as(FIELD, at.query, false, AZ_FIELD_ADDRESS); break;
  case NC_CLEAR: clears(); break;
  case NC_NAME: az_type_as(NAMED, at.name, false, AZ_FIELD_NAME); break;
  case NC_PERSON:
    if (!(l = found_at(true, h.n)) || at.busy) break;
    if (!at.several) {
      starts_with(l, true);
      break;
    }
    if (chosen_at(l->id) >= 0) unpick(chosen_at(l->id)), az_felt(AZ_TICK);
    else {
      pick(l, h.n);
      if (*at.query) clears();
    }
    break;
  case NC_CHOSEN:
    if ((l = chosen(h.n)) && !at.busy) unpick(chosen_at(l->id)), az_felt(AZ_TICK);
    break;
  case NC_CHAT:
    if ((l = found_at(false, h.n))) goes_in(l);
    break;
  }
  az_wake();
}
uint64_t newchat_which(int what, int n) {
  if (!at.turn) return 0;
  const Listing *l = what == NC_CHOSEN ? chosen(n) : what == NC_PERSON ? found_at(true, n) : what == NC_CHAT ? found_at(false, n) : NULL;
  return l ? key_of(l->id) : 0;
}
static void account_ended(void) {
  if (at.turn) az_sheet_close();
}
void newchat_start(void) {
  ui_typed(FIELD, typed);
  ui_typed(NAMED, named);
  when_ended(account_ended);
}
