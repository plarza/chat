// Picks people: for a new chat with one of them, or a named one with several, or to come into a chat there is. And what an address or a link leads to.
#include "chats.h"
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
  const Listing *chosen[MOST];
  int chosen_count;
  char query[512], name[256];
  bool busy, leaves;                                          // leaves: it is on its way out, and another may be opened already
  Address address;                                            // what is typed is one
  AzScroll scroll;
} at;
static uint64_t turns;

static bool is_here(const char *id) {
  for (int i = 0; i < at.here_count; i++)
    if (!strcmp(at.here[i], id)) return true;
  return false;
}
static int chosen_at(const char *id) {
  for (int i = 0; i < at.chosen_count; i++)
    if (!strcmp(at.chosen[i]->id, id)) return i;
  return -1;
}
// Those there are to pick, or to go to.
static const Listing *found_at(bool person, int n) {
  const Listings *f = directory_found(at.people);
  for (int i = 0; i < f->count; i++) {
    const Listing *l = f->all[i];
    if (l->person != person || (person && (chosen_at(l->id) >= 0 || is_here(l->id))) || (!person && at.room)) continue;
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
  for (int i = 0; i < at.chosen_count; i++) aza_snap_drop(at.chosen[i]);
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
static void typed(const char *text, bool done) {
  if (at.turn && strcmp(text, at.query)) looks_for(text);
  if (!at.turn || !done || !az_returned || !*at.query) return;   // return picks the first of them, and the field is free for the next
  const Listing *first = found_at(true, 0);
  if (!first || at.chosen_count == MOST) return;
  at.chosen[at.chosen_count++] = aza_snap_hold(first);
  az_felt(AZ_TICK);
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
static void open_with(const char *room, const char *typed_) {
  if (at.turn && !at.leaves) return;
  if (at.turn) gone((void *)(uintptr_t)at.turn);
  at.turn = ++turns;
  at.room = room ? strdup(room) : NULL;
  at.people = directory_new();
  looks_for(typed_ ? typed_ : "");
  if (room) members(room, came, (void *)(uintptr_t)at.turn);
  az_sheet_open((AzSheetPage){.name = room ? "Add people" : "New chat", .draw = draw, .gone = gone, .back = leaves, .of = (void *)(uintptr_t)at.turn});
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
  at.busy = false;
  AzaStr id = aza_json_str(answer);
  if (problem) say_problem(problem);
  else if (id.length) goes_to(id.at);
  az_wake();
}
static void make(void) {
  AzaBuf buf = {};
  AzaJsonOut out = {.buf = &buf};
  AzaStr name = aza_trim(aza_str(at.name));
  aza_json_open(&out);
  aza_json_key(&out, "isPublic"), aza_json_put_bool(&out, false);
  aza_json_key(&out, "encrypted"), aza_json_put_bool(&out, true);
  aza_json_key(&out, "isDm"), aza_json_put_bool(&out, at.chosen_count == 1);
  aza_json_key(&out, "invite");
  aza_json_open_list(&out);
  for (int i = 0; i < at.chosen_count; i++) aza_json_put_text(&out, at.chosen[i]->id);
  aza_json_close_list(&out);
  if (at.chosen_count > 1 && name.length) aza_json_key(&out, "name"), aza_json_put_str(&out, name);
  aza_json_close(&out);
  ask("createRoom", buf.at, made, (void *)(uintptr_t)at.turn);
  aza_free(&buf);
}
// The chat you already have with someone, rather than a second one.
static void known(void *of, const char *problem, const AzaJson *answer) {
  if ((uint64_t)(uintptr_t)of != at.turn) return;
  AzaStr id = aza_json_str(answer);
  if (problem) at.busy = false, say_problem(problem);
  else if (id.length) {
    az_sheet_close();
    go_chat(id.at, NULL);
  } else make();
  az_wake();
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
    if (i >= 0) {
      aza_snap_drop(at.chosen[i]);
      memmove(at.chosen + i, at.chosen + i + 1, (size_t)(--at.chosen_count - i) * sizeof *at.chosen);
    }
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
  if (at.busy || !at.chosen_count) return;
  at.busy = true;
  if (at.room) {
    Inviting *v = AZA_NEW(Inviting);
    *v = (Inviting){.turn = at.turn, .room = strdup(at.room), .ids = aza_alloc_many((size_t)at.chosen_count, sizeof *v->ids), .first = strdup(at.chosen[0]->name), .count = at.chosen_count};
    for (int i = 0; i < v->count; i++) v->ids[i] = strdup(at.chosen[i]->id);
    return invites(v);
  }
  if (at.chosen_count > 1) return make();
  AzaBuf buf = {};
  aza_json_put_text(&(AzaJsonOut){.buf = &buf}, at.chosen[0]->id);
  ask("dmRoom", buf.at, known, (void *)(uintptr_t)at.turn);
  aza_free(&buf);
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

static float person_high(void) { return maxf(56, sized(16) * 1.2f + sized(13) * 1.2f + 19); }
static void two_lines(float x, float m, float most, const char *name, const char *under, float a) {
  float high = sized(16) * 1.2f + 1 + sized(13) * 1.2f, top = m - high / 2;
  put_words(x, *under ? top + sized(15.3f) : m + sized(16) * .352f, name, 16, 500, fade(theme.fg, a), most);
  if (*under) put_words(x, top + sized(16) * 1.2f + 1 + sized(12.4f), under, 13, 430, fade(theme.subtle, a), most);
}
static void person(const Listing *l, Rect r, bool on, float a, int what, int n) {
  float in = az_press(what, n), m = r.y + r.h / 2;
  if (in > .004f) put_fill(r, minf(CORNER, r.h / 2), fade(theme.active, in * a));
  put_face((Rect){r.x + 14, m - 18, 36, 36}, l->face, l->name, l->id, false, a);
  two_lines(r.x + 62, m, r.w - 62 - 48, l->name, l->id, a);
  put_icon(on ? AZ_CIRCLE_CHECK : AZ_CIRCLE, r.x + r.w - 26, m, 20 * (1 - .1f * az_sprung(what, n)), fade(on ? theme.accent : theme.subtle, a));
  if (a > .5f) put_hot(r, what, n, say("%s, %s%s", l->name, l->id, on ? ", Selected" : ""));
}
static const char *about(const Listing *l) {
  const char *who = l->members >= 0 ? l->members == 1 ? "1 member" : say("%d members", l->members) : NULL, *kind = l->space ? "Space" : NULL;
  const char *head = kind && who ? say("%s · %s", kind, who) : kind ? kind : who, *tail = l->topic ? l->topic : l->alias ? l->alias : NULL;
  return head && tail ? say("%s · %s", head, tail) : head ? head : tail ? tail : "";
}
static void chat(const Listing *l, Rect r, float a, int n) {
  float m = r.y + r.h / 2, in = az_press(NC_CHAT, n);
  const Chat *mine = room(l->id);
  const char *does = mine && !mine->invite ? "Open" : l->knock ? "Ask" : "Join";
  if (in > .004f) put_fill(r, minf(CORNER, r.h / 2), fade(theme.active, in * a));
  put_face((Rect){r.x + 14, m - 18, 36, 36}, l->face, l->name, l->id, l->space, a);
  TextStyle t = set(14, 600, fade(theme.accent_fg, a));
  t.flags = TEXT_CENTER;
  float wide = az_text_width(does, t) + 28, high = maxf(32, sized(14) + 16);
  put_fill((Rect){r.x + r.w - 12 - wide, m - high / 2, wide, high}, high / 2, fade(theme.accent, a * (at.busy ? .5f : 1)));
  put_text(r.x + r.w - 12 - wide / 2, m + t.size * .352f, does, t);
  two_lines(r.x + 62, m, r.w - 62 - wide - 24, l->name, about(l), a);
  if (a > .5f && !at.busy) put_hot(r, NC_CHAT, n, say("%s %s, %s", does, l->name, about(l)));
}

static void draw(void *of, float w, float h, Rect safe) {
  put_fill((Rect){0, 0, w, h}, 0, theme.main);
  if ((uint64_t)(uintptr_t)of != at.turn) return;
  mirror_wide = w;
  float bar = maxf(BAR, sized(16) + 26), row = person_high(), x = MARGIN, wide = w - 2 * MARGIN;
  float head = kit_bar(w, &(KitBar){.title = at.room ? "Add people" : "New chat", .close = true, .done = at.room ? "Add" : "Start", .can = at.chosen_count && !at.busy, .what = NC_BAR}, 1);
  float top = head + bar + 16, below = maxf(az_keyboard(), h - safe.y - safe.h);
  Rect view = {0, top, w, h - top};
  float y = top + 4 - at.scroll.at, from = y;
  az_clip_soft(view, at.scroll.at);
  if (!at.room && at.chosen_count > 1) {
    float tall = maxf(50, sized(16) + 30);
    y = kit_group(x, y, wide, "Name", tall, 1);
    TextStyle t = set(16, 430, theme.fg);
    t.max = wide - 28;
    float foot = y + tall / 2 + t.size * .352f;
    if (!*at.name) put_text(x + 14, foot, "Optional", (TextStyle){.size = t.size, .weight = t.weight, .color = theme.subtle, .max = t.max});
    else if (!az_typing_is(NAMED)) put_text(x + 14, foot, at.name, t);
    if (az_typing_is(NAMED)) t.flags = text_right ? TEXT_RIGHT : 0, az_field(text_right ? mirror_wide - x - 14 : x + 14, foot, az_typed(), t);
    put_hot((Rect){x, y, wide, tall}, NC_NAME, 0, "Name, Optional");
    y += tall + 20;
  }
  if (at.chosen_count) {
    y = kit_group(x, y, wide, at.room ? "Adding" : at.chosen_count == 1 ? "With" : say("With %d people", at.chosen_count), at.chosen_count * row, 1);
    for (int i = 0; i < at.chosen_count; i++) person(at.chosen[i], (Rect){x, y + i * row, wide, row}, true, 1, NC_CHOSEN, i);
    y += at.chosen_count * row + 20;
  }
  int people = found_count(true), chats = found_count(false);
  bool address = at.address.kind == ADDRESS_ROOM;
  if (people) {
    y = kit_group(x, y, wide, *at.query || at.chosen_count ? NULL : "Recent", people * row, 1);
    for (int i = 0; i < people; i++) {
      float ry = y + i * row;
      if (ry < h && ry + row > top) person(found_at(true, i), (Rect){x, ry, wide, row}, false, 1, NC_PERSON, i);
    }
    y += people * row + 20;
  }
  if (chats) {
    y = kit_group(x, y, wide, address ? NULL : "Open to everyone", chats * row, 1);
    for (int i = 0; i < chats; i++) {
      float ry = y + i * row;
      if (ry < h && ry + row > top) chat(found_at(false, i), (Rect){x, ry, wide, row}, 1, i);
    }
    y += chats * row + 20;
  }
  if (!people && !chats) {
    if (!*at.query && !at.chosen_count) y = kit_empty(w, y + 40, AZ_USERS, at.room ? "Who to add?" : "Who with?", "Search by name or @address.");
    else if (*at.query && !directory_found(at.people)->looking) y = kit_empty(w, y + 40, AZ_SEARCH, address ? "No such chat" : "Nobody found", NULL);
  }
  az_unclip();
  az_scroll_area(&at.scroll, view, y - from + 4 + below - view.h);
  az_keyboard_follows(view);
  az_behind((Rect){0, head + 4, w, bar});                          // the sheet itself, and not what lies under it
  look_field((Rect){MARGIN, head + 4, wide, bar}, FIELD, at.query, "Name or @address", 1, NC_FIELD, NC_CLEAR);
}

// ---- touch

void newchat_act(AzHot h) {
  const Listing *l;
  if (!at.turn) return;
  switch (h.what) {
  case NC_BAR: az_sheet_close(); break;
  case NC_BAR + 2: start(); break;
  case NC_FIELD: az_type_as(FIELD, at.query, false, AZ_FIELD_ADDRESS); break;
  case NC_CLEAR:
    looks_for("");
    if (az_typing_is(FIELD)) az_type_as(FIELD, "", false, AZ_FIELD_ADDRESS);
    break;
  case NC_NAME: az_type_as(NAMED, at.name, false, AZ_FIELD_NAME); break;
  case NC_PERSON:
    if (!(l = found_at(true, h.n)) || at.chosen_count == MOST || at.busy) break;
    at.chosen[at.chosen_count++] = aza_snap_hold(l);
    az_felt(AZ_TICK);
    break;
  case NC_CHOSEN:
    if (h.n >= at.chosen_count || at.busy) break;
    aza_snap_drop(at.chosen[h.n]);
    memmove(at.chosen + h.n, at.chosen + h.n + 1, (size_t)(--at.chosen_count - h.n) * sizeof *at.chosen);
    az_felt(AZ_TICK);
    break;
  case NC_CHAT:
    if ((l = found_at(false, h.n))) goes_in(l);
    break;
  }
}
uint64_t newchat_which(int what, int n) {
  if (!at.turn) return 0;
  const Listing *l = what == NC_CHOSEN ? n < at.chosen_count ? at.chosen[n] : NULL : what == NC_PERSON ? found_at(true, n) : what == NC_CHAT ? found_at(false, n) : NULL;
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
