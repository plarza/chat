// A chat's details: what it is called and what it is about, what notifies you of it, what was sent there, who may come in, who is in it and what they may, and leaving it.
//
// All that changes shows in the frame it is touched in. When the server says no it is as it was, and that is said.
#include "info.h"
#include "chats.h"
#include "yours.h"
#include "unicode.h"
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

enum { CARD = IN_INFO, TOPIC_LINK, ADDRESS, TELLS_ROW, EDITS, WHOLE, LOOKS, MEDIA_ALL, STILL, FIND, FIND_ENDS, ADD, PEOPLE, PERSON, PROFILE_ROW, LEAVE, SAVES, FACE, NAME, TOPIC, JOIN, READ, LOCK, CHIP, SHOT, THING };
#define TOPIC_FIELD "edit"
#define NAME_FIELD "info.name"
#define FIND_FIELD "info.find"

// ==== who is in it, and what you may ===============================================================

static Crowd *crowds;
static unsigned account;

char *json_one(const char *text) {
  AzaBuf b = {};
  AzaJsonOut out = {.buf = &b};
  aza_json_put_text(&out, text);
  return b.at;
}
char *state_path(const char *room, const char *type) {
  AzaBuf b = {};
  aza_add_text(&b, "/_matrix/client/v3/rooms/");
  aza_add_url(&b, aza_str(room));
  aza_add_format(&b, "/state/%s/", type);
  return b.at;
}
const char *role_of(int power) { return power >= 100 ? "Admin" : power >= 50 ? "Moderator" : NULL; }
static Crowd *crowd_named(const char *room) {
  for (Crowd *c = crowds; c; c = c->next)
    if (!strcmp(c->room, room)) return c;
  return NULL;
}
Somebody *crowd_find(const Crowd *c, const char *user) {
  for (int i = 0; c && i < c->count; i++)
    if (!strcmp(c->all[i].id, user)) return c->all + i;
  return NULL;
}
void crowd_count(Crowd *c) {
  c->in = 0, c->turn++;
  for (int i = 0; i < c->count; i++) c->in += !c->all[i].away;
}
static void may(Crowd *c) {
  const char *me = you()->id;
  const Somebody *mine = me ? crowd_find(c, me) : NULL;
  if (mine) c->mine = mine->power;                            // the engine knows who made it, which its levels needn't say
  for (int i = 0; i < NEEDS; i++) c->can[i] = c->need[i] >= 0 && c->mine >= c->need[i];
  az_wake();
}
static Crowd *asked(void *of) {                               // the crowd an answer is for, if anybody still looks at it
  char *room = of;
  Crowd *c = crowd_named(room);
  free(room);
  return c;
}
static int by_power(const void *a, const void *b) {
  const Somebody *x = a, *y = b;
  return x->power != y->power ? (x->power < y->power) - (x->power > y->power) : strcmp(x->folded, y->folded);
}
static void got_members(void *of, const char *problem, const Member *m, int n) {
  Crowd *c = asked(of);
  if (!c || problem) return;
  aza_arena_free(&c->arena);
  c->all = AZA_PUTS(&c->arena, Somebody, (size_t)n + 1), c->count = 0, c->here = true;
  for (int i = 0; i < n; i++) {
    if (strcmp(m[i].membership, "join")) continue;
    const char *name = m[i].name && *m[i].name ? m[i].name : m[i].id;
    AzaBuf low = {};
    aza_add_lower(&low, aza_str(name));
    c->all[c->count++] = (Somebody){aza_put_text(&c->arena, aza_str(m[i].id)), aza_put_text(&c->arena, aza_str(name)), aza_put_text(&c->arena, aza_str(m[i].face)), aza_put_text(&c->arena, aza_all(&low)), m[i].power, false};
    aza_free(&low);
  }
  qsort(c->all, (size_t)c->count, sizeof *c->all, by_power);
  crowd_count(c);
  may(c);
}
static void got_levels(void *of, const char *problem, const AzaJson *answer) {
  Crowd *c = asked(of);
  if (!c || problem) return;
  static const char *const types[NEEDS] = {"m.room.name", "m.room.topic", "m.room.avatar", "m.room.join_rules", "m.room.history_visibility", "m.room.encryption", "m.room.power_levels"};
  const AzaJson *l = aza_json_path(answer, "0.content"), *events = aza_json_get(l, "events");
  int64_t usual = aza_json_int(aza_json_get(l, "state_default"), 50);
  for (int i = 0; i < NEEDS; i++) c->need[i] = (int)clampf(aza_json_int(aza_json_get(events, types[i]), usual), 0, 1 << 20);
  c->mine = (int)clampf(aza_json_int(aza_json_get(aza_json_get(l, "users"), you()->id ? you()->id : ""), aza_json_int(aza_json_get(l, "users_default"), 0)), -1, 1 << 20);
  may(c);
}
static void got_allowed(void *of, const char *problem, const AzaJson *answer) {
  Crowd *c = asked(of);
  if (!c || problem) return;
  c->invite = aza_json_true(aza_json_get(answer, "canInvite")), c->kick = aza_json_true(aza_json_get(answer, "canKick")), c->ban = aza_json_true(aza_json_get(answer, "canBan"));
  az_wake();
}
static void got_join(void *of, const char *problem, const AzaJson *answer) {
  Crowd *c = asked(of);
  AzaStr rule = aza_json_str_at(answer, "0.content.join_rule");
  if (!c || problem) return;
  c->join = aza_same(rule, AZA_STR("public")) ? JOIN_OPEN : aza_same(rule, AZA_STR("knock")) || aza_same(rule, AZA_STR("knock_restricted")) ? JOIN_KNOCK : JOIN_INVITE;
  az_wake();
}
static void got_read(void *of, const char *problem, const AzaJson *answer) {
  Crowd *c = asked(of);
  AzaStr how = aza_json_str_at(answer, "0.content.history_visibility");
  if (!c || problem) return;
  c->read = aza_same(how, AZA_STR("joined")) ? READ_JOINED : aza_same(how, AZA_STR("invited")) ? READ_INVITED : aza_same(how, AZA_STR("world_readable")) ? READ_WORLD : READ_SHARED;
  az_wake();
}
static void ask_state(const char *room, const char *type, Answered done) {
  char *json = json_of("{s:s,s:s}", "roomId", room, "type", type);
  ask("roomState", json, done, strdup(room));
  free(json);
}
void crowd_again(Crowd *c) {
  members(c->room, got_members, strdup(c->room));
  ask_state(c->room, "m.room.power_levels", got_levels);
  ask_state(c->room, "m.room.join_rules", got_join);
  ask_state(c->room, "m.room.history_visibility", got_read);
  char *json = json_one(c->room);
  ask("permissions", json, got_allowed, strdup(c->room));
  free(json);
}
Crowd *crowd_hold(const char *room) {
  Crowd *c = crowd_named(room);
  if (c) return c->refs++, c;
  c = AZA_NEW(Crowd);
  az_copy_text(c->room, sizeof c->room, room);
  c->refs = 1, c->next = crowds, crowds = c;
  for (int i = 0; i < NEEDS; i++) c->need[i] = -1;
  crowd_again(c);
  return c;
}
void crowd_drop(Crowd *c) {
  if (!c || --c->refs) return;
  for (Crowd **at = &crowds; *at; at = &(*at)->next)
    if (*at == c) {
      *at = c->next;
      break;
    }
  aza_arena_free(&c->arena);
  free(c);
}

// ==== the page =====================================================================================

typedef struct Info {
  int refs;                                                   // the pages that show it: they leave each at its own pace
  char room[256];
  const Chat *last;                                           // as it was last known: a chat that was left is still seen as its page goes
  Crowd *crowd;
  AzScroll scroll, people, edit, media_list;
  char find[128];
  int *found, found_count;                                    // which of the crowd are looked for
  uint64_t found_turn;
  char found_for[128];
  bool whole;                                                 // all of its topic is shown
  AzRich *topic;
  uint64_t topic_is;
  bool adds;                                                  // people are being asked in on a sheet over it
  // Its name and topic while they are changed: they stay until they are saved, whatever becomes of the page.
  char name[256];
  char *about;
  bool changing;
  char *face;                                                 // the file of a picture that is on its way
  Search *stills_of, *media;
  int kind, drawn;                                            // drawn: the kind that is seen, until the first of another are here
  Spring slid;                                                // where the light under the chosen kind stands
} Info;
static Info *now;                                             // the one that is there, if only on its way out
enum { SHOWN = 8, STILLS = 4 };                               // members on the first page, and photos

static void info_free(void *of) {
  Info *i = of;
  if (--i->refs) return;
  if (now == i) now = NULL;
  if (az_typing_is(NAME_FIELD) || az_typing_is(FIND_FIELD)) az_type_end();
  az_scroll_forget(i, sizeof *i);
  crowd_drop(i->crowd);
  aza_snap_drop(i->last);
  if (i->stills_of) search_free(i->stills_of);
  if (i->media) search_free(i->media);
  az_rich_drop(i->topic);
  if (i->face) unlink(i->face);
  free(i->found), free(i->about), free(i->face), free(i);
}
void info_away(const char *room) {
  az_sheet_close_all(false);
  for (int k = 0; k < 4 && at_chat() && !strcmp(at_chat(), room); k++) go_back();   // a thread lies over its chat
  detail_close();                                             // after it: there is no head to go back into
}
static void opens(Info *i, const char *name, void (*draw)(void *of, float w, float h, Rect safe), bool (*step)(void *of, float dt)) {
  i->refs++;
  detail_push((AzPage){name, draw, step, info_free, i});
}

float info_rows(float x, float y, float w, const char *title, KitRow *rows, int n) {
  float high = 0;
  if (!n) return y;
  for (int i = 0; i < n; i++) rows[i].last = i == n - 1, high += kit_row_high(w, rows + i);
  y = kit_group(x, y, w, title, high, 1);
  for (int i = 0; i < n; i++) y += kit_row(x, y, w, rows + i, 1);
  return y;
}
static float words_at(float mid, float size) { return mid + sized(size) * .355f; }

static const Chat *chat_of(Info *i) {
  const Chat *is = room(i->room);
  if (is && is != i->last) aza_snap_drop(i->last), i->last = aza_snap_hold(is);
  return i->last;
}
static void its_picture(void *of, Rect r, float a) {
  Info *i = of;
  const Chat *c = chat_of(i);
  if (!c) return;
  if (c->space) avatar_space(r, c->face, c->name, c->id, a);
  else avatar(r, c->face, c->name, c->dm && c->with ? c->with : c->id, a);
  if (i->face) az_photo(say("file:%s", i->face), r, &(AzPhoto){.round = AZ_ROUND(r.w * (c->space ? .3f : .5f)), .alpha = a});
  if (c->dm && c->with) avatar_here(r, c->with, detail_ground(), a);
}
static bool can_edit(const Crowd *c) { return c->can[NEEDS_NAME] || c->can[NEEDS_TOPIC] || c->can[NEEDS_FACE]; }

// What it is about, in two lines until it is touched, each about as long as the other.
static float draw_topic(Info *i, const Chat *r, float w, float y) {
  if (!r->topic || !*r->topic) return y;
  float room = minf(w - 64, 320);
  uint64_t is = aza_hash(aza_str(r->topic)) ^ (uint64_t)(room * 8) << 32 ^ (uint64_t)(text_scale * 64) << 2 ^ i->whole;
  if (!i->topic || i->topic_is != is) {
    AzSet set = {.size = sized(13), .weight = 400, .width = room, .lines = i->whole ? 0 : 2, .align = TEXT_CENTER};
    AzRich *best = rich_of(r->topic, NULL, NULL, set);
    float high = az_rich_size(best).y, narrow = room / 2, wide = room;
    AzSet all = set;
    all.lines = 0;
    AzRich *full = rich_of(r->topic, NULL, NULL, all);
    bool cut = az_rich_size(full).y > high + 1;
    az_rich_drop(full);
    for (int k = 0; k < 4 && !cut; k++) {
      all.width = (narrow + wide) / 2;
      AzRich *it = rich_of(r->topic, NULL, NULL, all);
      if (az_rich_size(it).y > high + 1) az_rich_drop(it), narrow = all.width;
      else az_rich_drop(best), best = it, wide = all.width;
    }
    az_rich_drop(i->topic), i->topic = best, i->topic_is = is;
  }
  Vec2 size = az_rich_size(i->topic);
  y += 4;
  float lit = az_press(WHOLE, 0), more = maxf(44 - size.y, 8) / 2, x = w / 2 - size.x / 2;
  az_hot((Rect){x, y - more, size.x, size.y + 2 * more}, WHOLE, 0, "What it is about");
  az_rich_draw(i->topic, x, y, &(AzInk){.ink = theme.muted, .link = theme.accent, .name = theme.accent}, 1 - .4f * lit);
  az_rich_hots(i->topic, x, y, TOPIC_LINK);
  return y + size.y;
}

// ---- who is in it

static void search_people(Info *i) {
  const Crowd *c = i->crowd;
  if (i->found && i->found_turn == c->turn && !strcmp(i->found_for, i->find)) return;
  i->found_turn = c->turn;
  strcpy(i->found_for, i->find);
  i->found = aza_grow(i->found, (size_t)(c->count + 1) * sizeof *i->found);
  i->found_count = 0;
  AzaBuf q = {};
  aza_add_lower(&q, aza_trim(aza_str(i->find)));
  aza_add_text(&q, "");
  for (int k = 0; k < c->count; k++)
    if (!c->all[k].away && (!q.length || strstr(c->all[k].folded, q.at) || strcasestr(c->all[k].id, q.at))) i->found[i->found_count++] = k;
  aza_free(&q);
}
static bool namesake(const Crowd *c, const Somebody *s) {     // two of one name: only then the address says anything
  for (int k = 0; k < c->count; k++)
    if (c->all + k != s && !c->all[k].away && !strcmp(c->all[k].folded, s->folded)) return true;
  return false;
}
static float person_high(void) { return maxf(56, sized(17) * 1.3f + 30); }
static const float NAMES = 16 + 36 + 12;                      // from a card's edge
static void person_line(float x, float y, float w, bool last) {
  if (!last) az_fill((Rect){x + NAMES, y + person_high() - .5f, w - NAMES - 16, .5f}, 0, theme.line);
}
static void person_row(const Crowd *c, const Somebody *s, float x, float y, float w, int n, bool last) {
  float row = person_high(), mid = y + row / 2, right = x + w - 16, lit = az_press(PERSON, n);
  if (lit > .004f) az_fill((Rect){x + 4, y + 3, w - 8, row - 6}, CORNER - 4, fade(theme.active, lit));
  Rect face = {x + 16, mid - 18, 36, 36};
  avatar(face, s->face, s->name, s->id, 1);
  avatar_here(face, s->id, az_menu_group, 1);
  const char *role = role_of(s->power);
  if (role) {
    TextStyle t = {.size = sized(17), .weight = 400, .color = theme.subtle, .flags = TEXT_RIGHT};
    right -= az_text(right, words_at(mid, 17), role, t) + 12;
  }
  bool two = strcmp(s->name, s->id) && namesake(c, s);
  kit_text(x + NAMES, two ? mid - sized(2) : words_at(mid, 17), s->name, 17, 400, theme.fg, right - x - NAMES);
  if (two) kit_text(x + NAMES, mid + sized(15), s->id, 13, 400, theme.subtle, right - x - NAMES);
  person_line(x, y, w, last);
  az_hot((Rect){x, y, w, row}, PERSON, n, role ? say("%s, %s", s->name, role) : s->name);
}
static void add_row(float x, float y, float w, bool last) {   // first of them, with its sign where they have a face
  float row = person_high(), mid = y + row / 2, lit = az_press(ADD, 0);
  if (lit > .004f) az_fill((Rect){x + 4, y + 3, w - 8, row - 6}, CORNER - 4, fade(theme.active, lit));
  az_fill((Rect){x + 16, mid - 18, 36, 36}, 18, fade(theme.accent, .15f));
  az_icon(AZ_PLUS, x + 34, mid, 16, theme.accent);
  kit_text(x + NAMES, words_at(mid, 17), "Add people", 17, 400, theme.accent, w - NAMES - 16);
  person_line(x, y, w, last);
  az_hot((Rect){x, y, w, row}, ADD, 0, "Add people");
}
static float draw_people(Info *i, float x, float y, float w) {
  Crowd *c = i->crowd;
  *i->find = 0;                                               // it is only looked for on the page of all of them
  search_people(i);
  bool more = i->found_count > 2 * SHOWN;                     // a page for one or two more is none
  int n = more ? SHOWN : i->found_count;
  float row = person_high();
  KitRow all = {.icon = AZ_NONE, .title = say("All %d members", c->in), .go = true, .last = true, .what = PEOPLE};
  float high = (c->invite + n) * row + (more ? kit_row_high(w, &all) : 0);
  if (high < 1) return y;
  y = kit_group(x, y, w, c->in == 1 ? "1 member" : c->in ? say("%d members", c->in) : "Members", high, 1);
  if (c->invite) add_row(x, y, w, !n), y += row;
  for (int k = 0; k < n; k++, y += row) person_row(c, c->all + i->found[k], x, y, w, k, !more && k == n - 1);
  return (more ? y + kit_row(x, y, w, &all, 1) : y) + 20;
}
static void people_draw(void *of, float w, float h, Rect safe) {
  Info *i = of;
  Crowd *c = i->crowd;
  Color ground = detail_ground();
  az_fill((Rect){0, 0, w, h}, 0, ground);
  mirror_wide = w, kit_ground = az_menu_group;
  search_people(i);
  bool adds = c->invite && !*i->find;
  float foot = h - safe.y - safe.h, edge = maxf(foot, az_keyboard()), x = MARGIN, wide = w - 2 * MARGIN, row = person_high(), top = safe.y + DETAIL_BAR, y = top - i->people.at, high = (adds + i->found_count) * row;
  Stands at = kit_stands(edge, foot);
  float field = maxf(BAR, sized(17) + 26), field_y = h - edge - at.over - field;
  if (high) kit_group(x, y, wide, NULL, high, 1);
  if (adds) add_row(x, y, wide, !i->found_count), y += row;
  for (int k = (int)maxf(-y / row, 0); k < i->found_count && y + k * row < h; k++) person_row(c, c->all + i->found[k], x, y + k * row, wide, k, k == i->found_count - 1);   // only those that are seen, of however many there are
  if (!high) kit_empty(w, top + 40, AZ_SEARCH, say("No “%s” here", i->find), NULL);
  az_scroll_area(&i->people, (Rect){0, 0, w, h}, top + high + 20 + h - field_y - h);
  az_keyboard_follows((Rect){0, top, w, field_y - top});
  az_wash_out((Rect){0, field_y - 40, w, h - field_y + 40}, h - field_y - field / 2, ground, 1, true);
  detail_bar(c->in == 1 ? "1 member" : say("%d members", c->in), &i->people, 1, 0, w, safe);
  az_behind((Rect){0, field_y - 4, w, field + 8});
  look_field((Rect){at.side, field_y, w - 2 * at.side, field}, FIND_FIELD, i->find, "Search", 1, FIND, FIND_ENDS);
  kit_ground = (Color){};
}

// ---- what was sent there

static Search *media_search(Search *s, const char *room, unsigned kinds) {
  if (!s) s = search_new();
  search_sift(s, "", &room, 1, &(Sift){.kinds = kinds});
  return s;
}
static const char *still_said(const Hit *h) { return say("Photo from %s, %s", h->name ? h->name : short_name(h->who), list_time(h->at)); }
static uint64_t which(int what, int n);
static bool tile_stands(void *of, const Item *t, Rect *r) {   // where that photo is among those here, for the viewer to go back into
  int n;
  const AzHot *all = az_hots(&n);
  uint64_t is = t->m.event ? aza_hash(aza_str(t->m.event)) : 0;
  for (int k = n; is && k--;)
    if ((all[k].what == STILL || all[k].what == SHOT) && which(all[k].what, all[k].n) == is) return *r = all[k].r, true;
  return false;
}
static float draw_media(Info *i, float x, float y, float w) {
  const Found *f = i->stills_of ? search_found(i->stills_of) : NULL;
  int n = 0;
  for (int k = 0; f && k < f->count && n < STILLS; k++) n += f->hits[k]->still != NULL;
  KitRow rows[2] = {{.icon = AZ_NONE, .title = "Photos, links and files", .go = true, .what = MEDIA_ALL}, {.icon = AZ_NONE, .title = "Search", .go = true, .last = true, .what = LOOKS}};
  float side = (w - 32 - (STILLS - 1) * 4) / STILLS, strip = n ? side + 16 : 0, high = strip + kit_row_high(w, rows) + kit_row_high(w, rows + 1);
  y = kit_group(x, y, w, NULL, high, 1);
  for (int k = 0, at = 0; k < (f ? f->count : 0) && at < n; k++) {
    if (!f->hits[k]->still) continue;
    float by = 1.5f * az_sprung(STILL, k);
    Rect r = {x + 16 + at++ * (side + 4), y + 16, side, side};
    if (!viewer_has(f->hits[k]->event)) kit_still((Rect){r.x + by, r.y + by, side - 2 * by, side - 2 * by}, f->hits[k]->still, false, 12, 1);
    az_hot(r, STILL, k, still_said(f->hits[k]));
  }
  y += strip;
  for (int k = 0; k < 2; k++) y += kit_row(x, y, w, rows + k, 1);
  return y + 20;
}

// ---- what may be chosen, each from a short list

static const char *const tell_ways[] = {"Default", "All messages", "Mentions only", "Mute"};
static const struct { Joins is; const char *name, *shortly; } join_ways[] = {{JOIN_INVITE, "Only people invited", "People invited"}, {JOIN_KNOCK, "Anyone can ask to join", "People who ask"}, {JOIN_OPEN, "Anyone", "Anyone"}};
static const struct { Reads is; const char *name, *shortly; } read_ways[] = {{READ_JOINED, "Members, since they joined", "Once joined"}, {READ_INVITED, "Members, since they were invited", "Once invited"}, {READ_SHARED, "All members", "All members"}, {READ_WORLD, "Anyone", "Anyone"}};
static AzChoice choice(const char *name, bool on) { return (AzChoice){.icon = on ? AZ_CHECK : (AzIcon)AZ_NONE, .title = name, .ticked = on}; }
static AzChoice tell_choice(int k) {
  const Chat *r = now ? room(now->room) : NULL;
  return choice(tell_ways[k], r && (int)r->tells == k);
}
static void told(int k) { if (now) room_tell(now->room, (Tells)k), az_felt(AZ_TICK); }
static AzChoice join_choice(int k) { return choice(join_ways[k].name, now && now->crowd->join == join_ways[k].is); }
static AzChoice read_choice(int k) { return choice(read_ways[k].name, now && now->crowd->read == read_ways[k].is); }

static void info_draw(void *of, float w, float h, Rect safe) {
  Info *i = of;
  const Chat *r = chat_of(i);
  if (!r) return;
  // Asked anew only then: whoever was just taken out is in the engine's list until the server's word of it has come round.
  if (i->adds && !az_sheets()) i->adds = false, crowd_again(i->crowd);
  Crowd *c = i->crowd;
  kit_ground = az_menu_group;
  float x = MARGIN, wide = w - 2 * MARGIN;
  Here is = r->dm && r->with ? here(r->with) : HERE_UNKNOWN;
  bool can = can_edit(c);
  float y = detail_face(&(DetailFace){.name = r->name, .under = is == HERE_ONLINE ? "Online" : is == HERE_AWAY ? "Away" : NULL, .label = can ? say("%s. Edit", r->name) : r->name, .picture = its_picture, .of = i, .what = CARD, .first = true}, &i->scroll, w, safe);
  float named = y + i->scroll.at;
  y = draw_topic(i, r, w, y) + 24;

  if (!r->space) y = draw_media(i, x, y, wide);
  KitRow rows[8];
  int n = 0;
  const char *joins = "", *reads = "";
  for (int k = 0; k < 3; k++) if (join_ways[k].is == c->join) joins = join_ways[k].shortly;
  for (int k = 0; k < 4; k++) if (read_ways[k].is == c->read) reads = read_ways[k].shortly;
  bool locked = r->encrypted || c->locks;
  if (!r->space) rows[n++] = (KitRow){.icon = AZ_NONE, .title = "Notifications", .value = tell_ways[r->tells], .go = true, .what = TELLS_ROW};
  if (c->can[NEEDS_JOIN]) rows[n++] = (KitRow){.icon = AZ_NONE, .title = "Who can join", .value = joins, .go = true, .what = JOIN};
  if (c->can[NEEDS_READ]) rows[n++] = (KitRow){.icon = AZ_NONE, .title = "Who can read", .value = reads, .go = true, .what = READ};
  if (c->can[NEEDS_LOCK] && !locked && !r->space) rows[n++] = (KitRow){.icon = AZ_NONE, .title = "Encryption", .value = "Off", .go = true, .what = LOCK};
  if (r->dm && r->with) rows[n++] = (KitRow){.icon = AZ_NONE, .title = "Profile", .value = r->with, .go = true, .what = PROFILE_ROW};
  else if (r->alias) rows[n++] = (KitRow){.icon = AZ_NONE, .title = "Address", .value = r->alias, .what = ADDRESS};
  if (n) y = info_rows(x, y, wide, NULL, rows, n) + 20;

  if (!r->dm) y = draw_people(i, x, y, wide);
  rows[0] = (KitRow){.icon = AZ_NONE, .title = r->space ? "Leave space" : "Leave chat", .red = true, .what = LEAVE};
  y = info_rows(x, y, wide, NULL, rows, 1);
  if (!r->space) y += kit_note(x, y, wide, locked ? "Messages here are end-to-end encrypted." : "Messages here are not encrypted.", 1);

  float small = detail_gone(&i->scroll, named - safe.y - 26);
  detail_name_gone(small);
  az_scroll_area(&i->scroll, (Rect){0, 0, w, h}, y + i->scroll.at + 20 + maxf(h - safe.y - safe.h, 16) - h);
  TextStyle edit = {.size = sized(17), .weight = 500, .color = theme.fg, .flags = TEXT_CENTER};
  float side = can ? maxf(az_text_width("Edit", edit) + 32, BAR) : 0;
  detail_bar(r->name, &i->scroll, small, side, w, safe);
  if (can) {
    float high = BAR;
    Rect b = {x, safe.y + 4, side, high};
    float by = 1.5f * az_sprung(EDITS, 0);
    az_behind((Rect){x - 8, safe.y - 4, side + 16, 60});
    az_panel((Rect){b.x + by, b.y + by, b.w - 2 * by, b.h - 2 * by}, high / 2, 1);
    az_text(b.x + side / 2, words_at(b.y + high / 2, 17), "Edit", edit);
    az_hot(b, EDITS, 0, "Edit");
  }
  kit_ground = (Color){};
}

void open_info(const char *id) {
  if (!room(id) || detail_turns(id)) return;
  detail_shut();                                              // another one, still on its way out
  Info *i = AZA_NEW(Info);
  az_copy_text(i->room, sizeof i->room, id);
  i->crowd = crowd_hold(id);
  i->refs = 1, now = i;
  if (!room(id)->space) i->stills_of = media_search(NULL, id, FIND_PHOTOS);
  detail_open((AzPage){"Details", info_draw, NULL, info_free, i}, true, id, its_picture);
}

// ==== its name, topic and picture ==================================================================

static bool edited(const Info *i, const Chat *r) {
  AzaStr name = aza_trim(aza_str(i->name)), about = aza_trim(aza_str(i->about ? i->about : ""));
  return (name.length && !aza_same(name, aza_str(r->name))) || !aza_same(about, aza_trim(aza_str(r->topic ? r->topic : "")));
}
static void edit_draw(void *of, float w, float h, Rect safe) {
  Info *i = of;
  const Chat *r = room(i->room);
  Color ground = detail_ground();
  az_fill((Rect){0, 0, w, h}, 0, ground);
  if (!r) return;
  kit_ground = az_menu_group;
  const Crowd *c = i->crowd;
  float foot = h - safe.y - safe.h, edge = maxf(foot, az_keyboard()), x = MARGIN, wide = w - 2 * MARGIN, y = safe.y + DETAIL_BAR - i->edit.at;
  float by = 2 * az_sprung(FACE, 0);
  its_picture(i, (Rect){w / 2 - 40 + by, y + by, 80 - 2 * by, 80 - 2 * by}, 1);
  y += 80;
  if (c->can[NEEDS_FACE]) {
    TextStyle t = {.size = sized(17), .weight = 400, .color = fade(theme.accent, 1 - .4f * az_press(FACE, 0)), .flags = TEXT_CENTER};
    az_text(w / 2, words_at(y + 22, 17), "Change picture", t);
    az_hot((Rect){w / 2 - 80, y - 80, 160, 80 + 44}, FACE, 0, "Change picture");
    y += 44;
  }
  y += 12;
  if (c->can[NEEDS_NAME]) {
    float high = maxf(52, sized(17) * 1.3f + 26);
    y = kit_group(x, y, wide, "Name", high, 1);
    TextStyle t = {.size = sized(17), .weight = 400, .color = theme.fg, .max = wide - 32};
    float base = words_at(y + high / 2, 17);
    if (az_typing_is(NAME_FIELD)) az_field(x + 16, base, i->name, t);
    if (!az_typing_is(NAME_FIELD) || !*i->name) t.color = *i->name ? theme.fg : theme.subtle, az_text(x + 16, base, *i->name ? i->name : "Name", t);
    az_hot((Rect){x, y, wide, high}, NAME, 0, "Name");
    y += high + 20;
  }
  if (c->can[NEEDS_TOPIC]) {
    static float words;                                       // as high as it wanted to be the last time
    float line = sized(17) * 1.1934f, high = clampf(words, line * 2, line * 6) + 30;
    y = kit_group(x, y, wide, "What it is about", high, 1);
    az_hot((Rect){x, y, wide, high}, TOPIC, 0, "What it is about");
    words = az_editor((Rect){x + 16, y + 15, wide - 32, high - 30}, &(AzEditor){.id = TOPIC_FIELD, .hint = "A line or two", .size = sized(17), .weight = 400, .ink = theme.fg, .faint = theme.subtle, .accent = theme.accent, .most = 6}, 1);
    if (fabsf(clampf(words, line * 2, line * 6) + 30 - high) > .5f) az_more();
    y += high + 20;
  }
  // What it is all for stands at the foot, over the keyboard.
  Stands at = kit_stands(edge, foot);
  float pill = h - edge - at.over - 50;
  az_scroll_area(&i->edit, (Rect){0, 0, w, h}, y + i->edit.at + h - pill - h);
  az_keyboard_follows((Rect){0, safe.y + DETAIL_BAR, w, pill - safe.y - DETAIL_BAR});
  az_wash_out((Rect){0, pill - 40, w, h - pill + 40}, h - pill, ground, 1, true);   // all of it: what can't be done yet is faint, and nothing is to be read through it
  kit_pill((Rect){at.side, pill, w - 2 * at.side, 50}, AZ_NONE, "Save", PILL_FIRST, edited(i, r), 1, SAVES, 0);
  detail_bar("Edit", &i->edit, 1, 0, w, safe);
  kit_ground = (Color){};
}
static void open_edit(Info *i) {
  const Chat *r = room(i->room);
  if (!r) return;
  if (!i->changing) {
    az_copy_text(i->name, sizeof i->name, r->name ? r->name : "");
    free(i->about), i->about = strdup(r->topic ? r->topic : "");
    i->changing = true;
  }
  int n = (int)strlen(i->about);
  az_editor_text(TOPIC_FIELD, i->about, n, n);
  az_scroll_reset(&i->edit);
  opens(i, "Edit", edit_draw, NULL);
}

static Info *showing(const char *room) {
  return now && !strcmp(now->room, room) ? now : NULL;
}
static void saved(void *of, const char *problem, const AzaJson *answer) {
  char *id = of;
  Info *i = showing(id);
  free(id);
  if (!problem) return;
  if (i) i->changing = true;                                  // what was written is there when it is opened again
  say_problem(problem);
}
static void save(Info *i) {
  const Chat *r = room(i->room);
  if (!r || !edited(i, r)) return;
  char *name = aza_text(aza_trim(aza_str(i->name))), *about = aza_text(aza_trim(aza_str(i->about)));
  bool names = i->crowd->can[NEEDS_NAME] && *name && strcmp(name, r->name ? r->name : ""), tells = i->crowd->can[NEEDS_TOPIC] && strcmp(about, r->topic ? r->topic : "");
  i->changing = false;
  if (names) {
    char *json = json_of("{s:s,s:s}", "roomId", i->room, "name", name);
    ask("setRoomName", json, saved, strdup(i->room));
    free(json);
  }
  if (tells) {
    char *json = json_of("{s:s,s:s}", "roomId", i->room, "topic", about);
    ask("setRoomTopic", json, saved, strdup(i->room));
    free(json);
  }
  free(name), free(about);
  az_type_end();
  az_editor_focus(TOPIC_FIELD, false);
  az_felt(AZ_DONE);
  detail_back();
}

typedef struct { char room[256]; unsigned account; } Pictured;
static void face_done(Pictured *p, const char *problem) {
  Info *i = showing(p->room);
  if (i && i->face) unlink(i->face), free(i->face), i->face = NULL;   // the chat has it by now, or it is as it was
  if (problem) say_problem(problem);
  else az_felt(AZ_DONE);
  free(p);
  az_wake();
}
static void face_set(void *of, const char *problem, const AzaJson *answer) { face_done(of, problem); }
static void face_sent(void *of, const char *problem, const PictureSent *is) {
  Pictured *p = of;
  if (problem || p->account != account) return face_done(p, problem);
  char *info = json_of("{s:i,s:i,s:s,s:i}", "w", (int64_t)is->w, "h", (int64_t)is->h, "mimetype", is->mime, "size", is->bytes);
  char *json = json_of("{s:s,s:j}", "url", is->address, "info", info), *path = state_path(p->room, "m.room.avatar");
  ask_server("PUT", path, json, face_set, p);
  free(info), free(json), free(path);
}
static void face_picked(void *of, const char *path) {
  Pictured *p = of;
  if (!path || p->account != account) return free(p);
  Info *i = showing(p->room);
  if (i) {                                                    // it is seen at once, by a name of its own: the file itself goes as it is sent
    if (i->face) unlink(i->face), free(i->face);
    i->face = NULL;
    char *mine;
    if (asprintf(&mine, "%s.shown", path) > 0) {
      unlink(mine);
      if (!link(path, mine)) i->face = mine;
      else free(mine);
    }
  }
  picture_send_told(path, 800, face_sent, p);
  az_wake();
}

// ==== who may come in, and who may read ============================================================

typedef struct { char room[256], type[40]; int was; } Set;    // was: what it goes back to when the server says no
static void state_set(void *of, const char *problem, const AzaJson *answer) {
  Set *s = of;
  Crowd *c = crowd_named(s->room);
  if (c && problem) {
    if (!strcmp(s->type, "m.room.join_rules")) c->join = (Joins)s->was;
    else if (!strcmp(s->type, "m.room.encryption")) c->locks = false;
    else c->read = (Reads)s->was;
  }
  if (problem) say_problem(problem);
  free(s);
  az_wake();
}
static void set_state(const char *room, const char *type, const char *key, const char *value, int was) {
  Set *s = AZA_NEW(Set);
  az_copy_text(s->room, sizeof s->room, room);
  az_copy_text(s->type, sizeof s->type, type);
  s->was = was;
  char *json = json_of("{s:s}", key, value), *path = state_path(room, type);
  ask_server("PUT", path, json, state_set, s);
  free(json), free(path);
  az_wake();
}
static void set_join(Crowd *c, Joins j) {
  static const char *const names[] = {"", "invite", "knock", "public"};
  int was = c->join;
  c->join = j;
  set_state(c->room, "m.room.join_rules", "join_rule", names[j], was);
}
static void set_read(Crowd *c, Reads r) {
  static const char *const names[] = {"", "joined", "invited", "shared", "world_readable"};
  int was = c->read;
  c->read = r;
  set_state(c->room, "m.room.history_visibility", "history_visibility", names[r], was);
}
static void opened(void *of, bool yes) {
  if (yes && now) of ? set_read(now->crowd, READ_WORLD) : set_join(now->crowd, JOIN_OPEN);
}
static void locked(void *of, bool yes) {
  if (!yes || !now) return;
  now->crowd->locks = true;
  set_state(now->room, "m.room.encryption", "algorithm", "m.megolm.v1.aes-sha2", 0);
}
// ==== what was sent there ==========================================================================

static const char *const KINDS[4] = {"Photos", "Links", "Files", "Voice"};
static const unsigned KIND[4] = {FIND_PHOTOS, FIND_LINKS, FIND_FILES, FIND_VOICE};
static AzIcon thing_icon(int kind, const char *title) { return kind == 1 ? AZ_LINK : kind == 3 ? AZ_MIC : file_icon(title); }
static float draw_stills(const Found *f, float x, float y, float w, float h) {   // three beside each other
  float side = (w - 8) / 3;
  int n = 0;
  for (int k = 0; k < f->count; k++) {
    if (!f->hits[k]->still) continue;
    Rect r = {x + n % 3 * (side + 4), y + n / 3 * (side + 4), side, side};
    n++;
    if (r.y + side < 0 || r.y > h) continue;
    float by = 2 * az_sprung(SHOT, k);
    if (!viewer_has(f->hits[k]->event)) kit_still((Rect){r.x + by, r.y + by, side - 2 * by, side - 2 * by}, f->hits[k]->still, false, 12, 1);
    az_hot(r, SHOT, k, still_said(f->hits[k]));
  }
  return (float)((n + 2) / 3) * (side + 4);
}
static float draw_things(const Found *f, int kind, float x, float y, float w, float h) {   // rows on a card: what it is, and who sent it when
  float row = maxf(64, sized(17 + 13) * 1.3f + 22), words = 16 + 28 + 12;
  if (f->count) kit_group(x, y, w, NULL, f->count * row, 1);
  for (int k = 0; k < f->count; k++) {
    float at = y + k * row, mid = at + row / 2, lit = az_press(THING, k);
    if (at + row < 0 || at > h) continue;
    const Hit *t = f->hits[k];
    if (lit > .004f) az_fill((Rect){x + 4, at + 3, w - 8, row - 6}, CORNER - 4, fade(theme.active, lit));
    int length = 0;
    const char *link = kind == 1 && t->text ? first_link(t->text, &length) : NULL;
    if (link) for (int skip = 0; skip < 2; skip++) { const char *head = skip ? "www." : "https://"; int l = (int)strlen(head); if (length > l && !strncmp(link, head, (size_t)l)) link += l, length -= l; }
    const char *title = link ? say("%.*s", length, link) : t->text && *t->text ? t->text : kind == 3 ? "Voice message" : "File";
    az_icon(thing_icon(kind, title), x + 16 + 14, mid, 20, theme.muted);
    kit_text(x + words, mid - sized(3), title, 17, 400, theme.fg, w - words - 16);
    kit_text(x + words, mid + sized(16), say("%s, %s", t->name ? t->name : short_name(t->who), list_time(t->at)), 13, 400, theme.subtle, w - words - 16);
    if (k < f->count - 1) az_fill((Rect){x + words, at + row - .5f, w - words - 16, .5f}, 0, theme.line);
    az_hot((Rect){x, at, w, row}, THING, k, title);
  }
  return f->count * row;
}
static bool media_step(void *of, float dt) {
  Info *i = of;
  i->slid.to = i->kind;
  return az_moves(&i->slid, dt, AZ_FEEL_ROW);
}
static void media_draw(void *of, float w, float h, Rect safe) {
  Info *i = of;
  Color ground = detail_ground();
  float foot = h - safe.y - safe.h, x = MARGIN, wide = w - 2 * MARGIN, top = safe.y + DETAIL_BAR, y = top - i->media_list.at, begun = y;
  az_fill((Rect){0, 0, w, h}, 0, ground);
  kit_ground = az_menu_group;
  const Found *f = search_found(i->media);
  if (!f->looking) i->drawn = i->kind;
  y += i->drawn ? draw_things(f, i->drawn, x, y, wide, h) : draw_stills(f, x, y, wide, h);
  if (!f->count && !f->looking) {
    static const char *const none[] = {"No photos yet", "No links yet", "No files yet", "No voice messages yet"};
    static const AzIcon signs[] = {AZ_IMAGES, AZ_LINK, AZ_FILE, AZ_MIC};
    kit_empty(w, safe.y + safe.h * .36f, signs[i->kind], none[i->kind], NULL);
  }
  if (f->more && !f->looking && y < 3 * h) search_more(i->media);
  // Which kind: one piece of glass at the foot, and a light in it that goes over to what is touched.
  Stands at = kit_stands(foot, foot);
  float high = maxf(50, sized(15) + 30);
  Rect bar = {at.side, h - foot - at.over - high, w - 2 * at.side, high};
  float one = (bar.w - 8) / 4;
  az_scroll_area(&i->media_list, (Rect){0, 0, w, h}, top + y - begun + 20 + h - bar.y - h);
  az_wash_out((Rect){0, bar.y - 40, w, h - bar.y + 40}, h - bar.y - high / 2, ground, 1, true);
  az_behind((Rect){bar.x - 8, bar.y - 8, bar.w + 16, bar.h + 16});
  bar_glass(bar, high / 2, 1);
  az_fill((Rect){bar.x + 4 + i->slid.at * one, bar.y + 4, one, high - 8}, high / 2 - 4, fade(theme.fg, .11f));
  for (int k = 0; k < 4; k++) {
    float on = 1 - clampf(fabsf(i->slid.at - k), 0, 1);
    TextStyle t = {.size = sized(15), .weight = 590, .color = mix(theme.muted, on, theme.fg), .flags = TEXT_CENTER, .max = one - 6};
    t.color.a *= 1 - .4f * az_press(CHIP, k);
    while (t.size > 11 && az_text_width(KINDS[k], t) > t.max) t.size -= .5f;
    az_text(bar.x + 4 + (k + .5f) * one, bar.y + high / 2 + t.size * .355f, KINDS[k], t);
    az_hot((Rect){bar.x + 4 + k * one, bar.y, one, high}, CHIP, k, KINDS[k]);
  }
  detail_bar(i->drawn == 0 ? "Photos" : i->drawn == 1 ? "Links" : i->drawn == 2 ? "Files" : "Voice messages", &i->media_list, 1, 0, w, safe);
  kit_ground = (Color){};
}
static void open_media(Info *i) {
  i->kind = i->drawn = 0, i->slid = (Spring){};
  i->media = media_search(i->media, i->room, KIND[0]);
  az_scroll_reset(&i->media_list);
  opens(i, "Photos, links and files", media_draw, media_step);
}
static void go_hit(const Found *f, int k) {
  if (!f || k < 0 || k >= f->count) return;
  char room[256], event[256];
  az_copy_text(room, sizeof room, f->hits[k]->room);
  az_copy_text(event, sizeof event, f->hits[k]->event);
  go_chat(room, event);
}

// A photo opens out of its place here, with those round it to go on to.
static void show_hit(const Found *f, int k, Rect from) {
  if (!f || k < 0 || k >= f->count) return;
  const Hit *t = f->hits[k];
  Talk *talk = talk_open(t->room, TALK_ROOM, NULL);
  const Item **all = NULL;
  int at = 0, n = talk ? talk_photos(talk, t->event, &all, &at) : 0;
  bool has = at < n && all[at]->m.event && !strcmp(all[at]->m.event, t->event);
  if (has) open_viewer(talk, all[at], from, (AzCorners)AZ_ROUND(12), tile_stands, NULL);
  for (int i = 0; i < n; i++) aza_snap_drop(all[i]);
  free(all);
  if (talk) talk_close(talk);
  if (!has) go_hit(f, k);
}

// ==== touched ======================================================================================

static void left(void *of) {
  char *id = of;
  info_away(id);
  free(id);
}
static void joined(int k) {
  Crowd *c = now ? now->crowd : NULL;
  if (!c || c->join == join_ways[k].is) return;
  if (join_ways[k].is != JOIN_OPEN) az_felt(AZ_TICK), set_join(c, join_ways[k].is);
  else az_ask(&(AzAsk){.title = "Let anyone join?", .text = "Anyone with the address can join without an invite.", .yes = "Let anyone join", .no = "Cancel", .did = opened});
}
static void reads(int k) {
  Crowd *c = now ? now->crowd : NULL;
  if (!c || c->read == read_ways[k].is) return;
  if (read_ways[k].is != READ_WORLD) az_felt(AZ_TICK), set_read(c, read_ways[k].is);
  else az_ask(&(AzAsk){.title = "Let anyone read it?", .text = "Anyone can read what’s said from now on, without joining.", .yes = "Let anyone read", .no = "Cancel", .did = opened, .of = (void *)1});
}
static void act(AzHot h, float x, float y) {
  if (h.what == DETAIL_CLOSE) return detail_close();
  if (h.what == DETAIL_BACK) return detail_back();
  if (h.what >= IN_MEMBER) return member_act(h.what, h.n);
  Info *i = now;
  const Chat *r = i ? room(i->room) : NULL;
  if (!r) return;
  Crowd *c = i->crowd;
  switch (h.what) {
    case CARD:
      if (can_edit(c)) open_edit(i);
      break;
    case TOPIC_LINK: {
      const char *link = i->topic ? az_rich_link(i->topic, h.n) : NULL;
      Address a;
      if (link) address_in(link, &a) ? open_address(link) : host_open(link);
      break;
    }
    case ADDRESS: host_copy(r->alias), az_felt(AZ_TICK), az_say("Address copied", NULL, NULL); break;
    case TELLS_ROW: open_choices(&(AzChoices){.title = "Notifications", .count = 4, .at = tell_choice, .did = told}); break;
    case JOIN: open_choices(&(AzChoices){.title = "Who can join", .count = 3, .at = join_choice, .did = joined}); break;
    case READ: open_choices(&(AzChoices){.title = "Who can read earlier messages", .count = 4, .at = read_choice, .did = reads}); break;
    case LOCK: az_ask(&(AzAsk){.title = "Turn on encryption?", .text = "It can’t be turned off again, and bridges and bots may stop working.", .yes = "Turn on", .no = "Cancel", .did = locked}); break;
    case EDITS: open_edit(i); break;
    case WHOLE: i->whole = !i->whole; break;
    case LOOKS: open_room_search(i->room); break;
    case PROFILE_ROW: open_member(i->room, r->with); break;
    case MEDIA_ALL: open_media(i); break;
    case PEOPLE: az_scroll_reset(&i->people), opens(i, "Members", people_draw, NULL); break;
    case STILL: show_hit(search_found(i->stills_of), h.n, h.r); break;
    case SHOT: show_hit(search_found(i->media), h.n, h.r); break;
    case THING: go_hit(search_found(i->media), h.n); break;
    case CHIP:
      if (h.n == i->kind) break;
      i->kind = h.n, i->media = media_search(i->media, i->room, KIND[h.n]);
      az_felt(AZ_TICK), az_scroll_reset(&i->media_list);
      break;
    case FIND: az_type_as(FIND_FIELD, i->find, false, AZ_FIELD_SEARCH); break;
    case FIND_ENDS: az_type_end(), *i->find = 0; break;
    case ADD: open_add_people(i->room), i->adds = az_sheets() > 0; break;
    case PERSON:
      if (h.n < i->found_count) open_member(i->room, c->all[i->found[h.n]].id);
      break;
    case LEAVE: ask_leave(i->room, left, strdup(i->room)); break;
    case SAVES: save(i); break;
    case FACE: {
      Pictured *p = AZA_NEW(Pictured);
      memcpy(p->room, i->room, sizeof p->room);
      p->account = account;
      host_pick_picture(face_picked, p);
      break;
    }
    case NAME: az_type_as(NAME_FIELD, i->name, false, AZ_FIELD_NAME); break;
    case TOPIC: az_editor_focus(TOPIC_FIELD, true); break;
  }
  az_wake();
}
static uint64_t which(int what, int n) {
  if (what == PERSON && now && n < now->found_count && now->found[n] < now->crowd->count) return aza_hash(aza_str(now->crowd->all[now->found[n]].id));
  const Found *f = !now ? NULL : what == STILL ? search_found(now->stills_of) : what == SHOT || what == THING ? search_found(now->media) : NULL;
  return f && n < f->count ? aza_hash(aza_str(f->hits[n]->event)) : 0;
}
static void typed_name(const char *text, bool done) {
  if (now) az_copy_text(now->name, sizeof now->name, text);
}
static void typed_find(const char *text, bool done) {
  if (now) az_copy_text(now->find, sizeof now->find, text);
}
static void (*changed_before)(const char *, const char *, int, int);
static void changed(const char *id, const char *text, int from, int to) {
  if (!now || !now->changing || strcmp(id, TOPIC_FIELD)) return changed_before ? changed_before(id, text, from, to) : (void)0;
  free(now->about), now->about = strdup(text);
  az_wake();
}
static void ended(void) { account++; }                        // the sheets are ui.c's to close: each frees what it has as it goes
static bool stepped(float dt, double t) { return detail_step(dt); }
void info_start(void) {
  changed_before = az_editor_changed, az_editor_changed = changed;
  ui_part(&(Part){.from = IN_INFO, .act = act, .which = which, .step = stepped});
  ui_typed(NAME_FIELD, typed_name);
  ui_typed(FIND_FIELD, typed_find);
  when_ended(ended);
}
