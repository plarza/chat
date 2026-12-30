// A chat's details: what it is called and what it is about, what notifies you of it, what was sent there, who may come in, who is in it and what they may, and leaving it.
//
// All that changes shows in the frame it is touched in. When the server says no it is as it was, and that is said.
#include "info.h"
#include "yours.h"
#include "unicode.h"
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

enum { CARD = IN_INFO, TOPIC_LINK, ADDRESS, TELLS_ROW, QUIETS, EDITS, WHOLE, LOOKS, ACCESS, MEDIA_ALL, STILL, FIND, FIND_ENDS, ADD, PERSON, PROFILE_ROW, LEAVE, SAVE_BAR, SAVE_BAR_BACK, SAVE_BAR_DONE, FACE, NAME, TOPIC, ACCESS_BAR, ACCESS_BAR_BACK, ACCESS_BAR_DONE, JOIN, READ, LOCK,
       MEDIA_BAR, MEDIA_BAR_BACK, MEDIA_BAR_DONE, CHIP, SHOT, THING };
#define TOPIC_FIELD "edit"
#define NAME_FIELD "info.name"
#define FIND_FIELD "info.find"
static const float TOP = 28;                                  // clear of the sheet's grabber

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

// ==== the sheet ====================================================================================

typedef struct Info {
  struct Info *under;                                         // another chat's, that this one was opened over
  int refs;                                                   // the sheets that show it: they leave each at its own pace
  char room[256];
  Crowd *crowd;
  AzScroll scroll, stills, access, edit, media_list;
  char find[128];
  int *found, found_count;                                    // which of the crowd are looked for
  uint64_t found_turn;
  char found_for[128];
  bool whole;                                                 // all of its topic is shown
  AzRich *topic;
  uint64_t topic_is;
  int sheets;                                                 // that lay there with this one: fewer than now, and another is over it
  bool adds;                                                  // people are being asked in on the one over it
  // Its name and topic while they are changed: they stay until they are saved, whatever becomes of the sheet.
  char name[256];
  char *about;
  bool changing;
  char *face;                                                 // the file of a picture that is on its way
  Search *stills_of, *media;
  int kind;
} Info;
static Info *now;                                             // the uppermost

static void info_free(void *of) {
  Info *i = of;
  if (--i->refs) return;
  for (Info **at = &now; *at; at = &(*at)->under)
    if (*at == i) {
      *at = i->under;
      break;
    }
  if (az_typing_is(NAME_FIELD) || az_typing_is(FIND_FIELD)) az_type_end();
  az_scroll_forget(i, sizeof *i);
  crowd_drop(i->crowd);
  if (i->stills_of) search_free(i->stills_of);
  if (i->media) search_free(i->media);
  az_rich_drop(i->topic);
  if (i->face) unlink(i->face);
  free(i->found), free(i->about), free(i->face), free(i);
}
void info_away(const char *room) {
  az_sheet_close_all(false);
  for (int k = 0; k < 4 && at_chat() && !strcmp(at_chat(), room); k++) go_back();   // a thread lies over its chat
}

static void shows(Info *i, AzSheetPage p) {
  i->refs++;
  p.of = i, p.gone = info_free;
  az_sheet_open(p);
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

// Who or what it is, as large as that deserves, and what one mostly comes here to do.
static float draw_card(Info *i, const Chat *r, float x, float y, float w) {
  const Crowd *c = i->crowd;
  bool can = c->can[NEEDS_NAME] || c->can[NEEDS_TOPIC] || c->can[NEEDS_FACE];
  // Pulled down it comes nearer; pushed up it draws back, and the name comes to where it was.
  float pull = i->scroll.at, side = 112 + clampf(-pull * .55f, 0, 120) - clampf(pull * .5f, 0, 48), mid = x + w / 2, in = 1.5f * az_sprung(CARD, 0), faint = 1 - ease(pull, 60, 130);
  y += pull < 0 ? pull * .55f : pull * .5f > 48 ? 48 : pull * .5f;
  Rect face = {mid - side / 2 + in, y + in, side - 2 * in, side - 2 * in};
  if (r->space) avatar_space(face, r->face, r->name, r->id, faint);
  else avatar(face, r->face, r->name, r->dm && r->with ? r->with : r->id, faint);
  if (i->face) az_photo(say("file:%s", i->face), face, &(AzPhoto){.round = AZ_ROUND(r->space ? side * .3f : side / 2), .alpha = faint});
  if (r->dm && r->with) avatar_here(face, r->with, theme.sunken, faint);
  az_hot(face, CARD, 0, can ? say("%s. Edit", r->name) : r->name);
  y += side + 14;
  y += kit_words(x + 8, y, w - 16, r->name ? r->name : "", 28, 720, theme.fg, true);
  int now_ = 0;
  for (int k = 0; !r->dm && c->count <= 64 && k < c->count; k++) now_ += here(c->all[k].id) == HERE_ONLINE;
  Here is = r->dm && r->with ? here(r->with) : HERE_UNKNOWN;
  const char *under = r->dm ? is == HERE_ONLINE ? "Online" : is == HERE_AWAY ? "Away" : NULL : now_ > 1 ? say("%d members, %d online", r->members, now_) : r->members == 1 ? "1 member" : say("%d members", r->members);
  if (under) y += 2 + kit_words(x, y + 2, w, under, 15, 400, theme.muted, true);
  if (r->topic && *r->topic) {
    float tw = minf(w - 24, 320);
    uint64_t is_ = aza_hash(aza_str(r->topic)) ^ (uint64_t)(tw * 8) << 32 ^ (uint64_t)(text_scale * 64) << 2 ^ i->whole;
    if (!i->topic || i->topic_is != is_) az_rich_drop(i->topic), i->topic = rich_of(r->topic, NULL, NULL, (AzSet){.size = sized(15), .weight = 400, .width = tw, .lines = i->whole ? 0 : 3, .align = TEXT_CENTER}), i->topic_is = is_;
    Vec2 size = az_rich_size(i->topic);
    y += 10;
    float lit = az_press(WHOLE, 0), more = maxf(44 - size.y, 8) / 2;
    if (lit > .004f) az_fill((Rect){mid - tw / 2 - 8, y - 6, tw + 16, size.y + 12}, 14, fade(theme.active, lit));
    az_hot((Rect){mid - tw / 2, y - more, tw, size.y + 2 * more}, WHOLE, 0, "What it is about");
    az_rich_draw(i->topic, mid - size.x / 2, y, &(AzInk){.ink = theme.fg, .link = theme.accent, .name = theme.accent}, 1);
    az_rich_hots(i->topic, mid - size.x / 2, y, TOPIC_LINK);
    y += size.y;
  }
  y += 18;
  bool quiet = r->tells == TELLS_NOTHING;
  struct { AzIcon icon; const char *name; int what; } does[4];
  int n = 0;
  if (!r->space) does[n].icon = AZ_SEARCH, does[n].name = "Search", does[n++].what = LOOKS;
  if (!r->space) does[n].icon = quiet ? AZ_BELL : AZ_BELL_OFF, does[n].name = quiet ? "Unmute" : "Mute", does[n++].what = QUIETS;
  if (c->invite && !r->dm) does[n].icon = AZ_USER_PLUS, does[n].name = "Add", does[n++].what = ADD;
  if (r->dm && r->with) does[n].icon = AZ_USER, does[n].name = "Profile", does[n++].what = PROFILE_ROW;
  if (can) does[n].icon = AZ_PENCIL, does[n].name = "Edit", does[n++].what = EDITS;
  float gap = 18, wide = 52, high = 52, at = mid - (n * wide + (n - 1) * gap) / 2;
  for (int k = 0; k < n; k++, at += wide + gap) {
    float by = 2 * az_sprung(does[k].what, 0);
    Rect b = {at + by, y + by, wide - 2 * by, high - 2 * by};
    az_fill(b, b.h / 2, kit_ground);
    float lit = az_press(does[k].what, 0);
    if (lit > .004f) az_fill(b, b.h / 2, fade(theme.active, lit));
    az_icon(does[k].icon, at + wide / 2, y + high / 2, 21, theme.fg);
    az_hot((Rect){at, y, wide, high}, does[k].what, 0, does[k].name);
  }
  return n ? y + high : y;
}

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
static float draw_people(Info *i, float x, float y, float w, float h) {
  Crowd *c = i->crowd;
  search_people(i);
  bool looks = c->in > 8, none = !i->found_count && *i->find, adds = false;
  float row = maxf(56, sized(16 + 12.5f) * 1.2f + 16), field = 48;
  KitRow add = {.icon = AZ_USER_PLUS, .title = "Add people", .what = ADD, .last = !i->found_count};
  float adding = adds ? kit_row_high(w, &add) : 0, high = (looks ? field : 0) + adding + (none ? 48 + sized(15) : i->found_count * row);
  if (high < 1) return y;
  y = kit_group(x, y, w, c->in ? say("Members · %d", c->in) : "Members", high, 1);
  if (looks) {
    az_find_field((Rect){x, y, w, field}, FIND_FIELD, i->find, "Search members", 1, FIND, *i->find ? FIND_ENDS : 0, "Clear");
    y += field;
    az_fill((Rect){x + 50, y - .5f, w - 66, .5f}, 0, theme.line);
  }
  if (adds) y += kit_row(x, y, w, &add, 1);
  if (none) kit_text(x + 16, y + 24 + sized(15) * .85f, say("No one here matches “%s”", i->find), 15, 400, theme.subtle, w - 32), y += 48 + sized(15);
  // Only those that are seen, of however many there are.
  int from = (int)maxf(-y / row, 0), to = i->found_count;
  for (int k = from; k < to; k++) {
    float at = y + k * row, mid = at + row / 2, right = x + w - 16;
    if (at > h) break;
    const Somebody *s = c->all + i->found[k];
    float lit = az_press(PERSON, k);
    if (lit > .004f) az_fill((Rect){x + 4, at + 2, w - 8, row - 4}, 16, fade(theme.active, lit));
    Rect face = {x + 16, mid - 19, 38, 38};
    avatar(face, s->face, s->name, s->id, 1);
    avatar_here(face, s->id, theme.sunken, 1);
    const char *role = role_of(s->power);
    if (role) {
      TextStyle t = {.size = sized(12), .weight = 600, .color = theme.muted};
      float wide = az_text_width(role, t) + 16, tall = sized(12) + 10;
      az_fill((Rect){right - wide, mid - tall / 2, wide, tall}, tall / 2, theme.active);
      az_text(right - wide + 8, words_at(mid, 12), role, t);
      right -= wide + 8;
    }
    bool two = strcmp(s->name, s->id) != 0;
    float tx = x + 66;
    kit_text(tx, two ? words_at(mid - sized(8.5f), 16) : words_at(mid, 16), s->name, 16, 500, theme.fg, right - tx);
    if (two) kit_text(tx, words_at(mid + sized(9.5f), 12.5f), s->id, 12.5f, 400, theme.subtle, right - tx);
    if (k < to - 1) az_fill((Rect){tx, at + row - .5f, x + w - 16 - tx, .5f}, 0, theme.line);
    az_hot((Rect){x, at, w, row}, PERSON, k, role ? say("%s, %s", s->name, role) : s->name);
  }
  return none ? y : y + i->found_count * row;
}

static Search *media_search(Search *s, const char *room, unsigned kinds) {
  if (!s) s = search_new();
  search_sift(s, "", &room, 1, &(Sift){.kinds = kinds});
  return s;
}
static float draw_media(Info *i, float x, float y, float w) {
  const Found *f = i->stills_of ? search_found(i->stills_of) : NULL;
  int n = 0;
  for (int k = 0; f && k < f->count && n < 32; k++) n += f->hits[k]->still != NULL;
  KitRow all = {.icon = AZ_IMAGES, .title = "Photos, links and files", .go = true, .last = true, .what = MEDIA_ALL};
  float side = 80, strip = n ? side + 16 : 0, row = kit_row_high(w, &all);
  y = kit_group(x, y, w, NULL, strip + row, 1);
  if (n) {
    Rect view = {x, y, w, strip};
    i->stills.across = true;
    az_scroll_area(&i->stills, view, n * (side + 4) - 4 + 16 - w);
    az_clip((Rect){x + 1, y, w - 2, strip});
    float at = x + 8 - i->stills.at;
    for (int k = 0, shown = 0; k < f->count && shown < n; k++) {
      if (!f->hits[k]->still) continue;
      float by = 1.5f * az_sprung(STILL, k);
      Rect r = {at + by, y + 8 + by, side - 2 * by, side - 2 * by};
      if (at + side > x && at < x + w) {
        kit_still(r, f->hits[k]->still, false, CORNER - 8, 1);
        az_hot((Rect){at, y + 8, side, side}, STILL, k, say("Photo from %s, %s", f->hits[k]->name ? f->hits[k]->name : "", list_time(f->hits[k]->at)));
      }
      at += side + 4, shown++;
    }
    az_unclip();
    y += strip;
  }
  return y + kit_row(x, y, w, &all, 1);
}

static const char *const tell_ways[] = {"Default", "All messages", "Mentions only", "Mute"};
static AzChoice tell_choice(int k) {
  const Chat *r = now ? room(now->room) : NULL;
  bool on = r && (int)r->tells == k;
  return (AzChoice){.icon = on ? AZ_CHECK : (AzIcon)AZ_NONE, .title = tell_ways[k], .ticked = on};
}
static void told(int k) { if (now) room_tell(now->room, (Tells)k), az_felt(AZ_TICK); }

static void info_draw(void *of, float w, float h, Rect safe) {
  Info *i = of;
  const Chat *r = room(i->room);
  az_fill((Rect){0, 0, w, h}, 0, theme.sunken);
  if (!r) return;                                             // it was left meanwhile
  kit_ground = theme.dark ? fade(WHITE, .08f) : WHITE;
  // Asked anew only then: whoever was just taken out is in the engine's list until the server's word of it has come round.
  if (i->adds && az_sheets() <= i->sheets) i->adds = false, crowd_again(i->crowd);
  Crowd *c = i->crowd;
  float x = MARGIN, wide = w - 2 * MARGIN, y = TOP + 14 - i->scroll.at, foot = maxf(h - safe.y - safe.h, az_keyboard());
  y = draw_card(i, r, x, y, wide);

  // Under it the chat's address, or who it is with: a touch copies it.
  const char *address = r->dm ? r->with : r->alias;
  if (address) {
    TextStyle t = {.size = sized(14), .weight = 400, .color = fade(theme.subtle, 1 - .4f * az_press(ADDRESS, 0)), .max = wide - 48};
    float has = minf(az_text(x + 16, words_at(y + 22, 14), address, t), t.max);
    az_icon(AZ_COPY, x + 16 + has + 14, y + 22, 13, t.color);
    az_hot((Rect){x, y, has + 48, 44}, ADDRESS, 0, say("Copy address, %s", address));
    y += 44 + GAP;
  } else y += 20;

  KitRow rows[8];
  int n = 0;
  if (!r->space) y = draw_media(i, x, y, wide) + 20;

  n = 0;
  if (!r->space) rows[n++] = (KitRow){.icon = AZ_BELL, .title = "Notifications", .value = tell_ways[r->tells], .go = true, .what = TELLS_ROW};
  bool encrypts = c->can[NEEDS_LOCK] && !r->encrypted && !r->space;
  if (c->can[NEEDS_JOIN] || c->can[NEEDS_READ] || encrypts) rows[n++] = (KitRow){.icon = AZ_LOCK, .title = "Access", .go = true, .what = ACCESS};
  if (n) y = info_rows(x, y, wide, NULL, rows, n) + 20;

  if (!r->dm) y = draw_people(i, x, y, wide, h) + 20;
  rows[0] = (KitRow){.icon = AZ_LOG_OUT, .title = r->dm ? "Leave conversation" : "Leave", .red = true, .what = LEAVE};
  y = info_rows(x, y, wide, NULL, rows, 1) + 24;

  // It goes under the grabber without its words crossing it.
  Color top = theme.sunken;
  az_gradient((Rect){0, 0, w, 24}, 0, top, fade(top, 0), 0, 1);
  az_scroll_area(&i->scroll, (Rect){0, 0, w, h}, y + i->scroll.at + foot - h);
  kit_ground = (Color){};
}

void open_info(const char *id) {
  if (!room(id)) return;
  Info *i = AZA_NEW(Info);
  az_copy_text(i->room, sizeof i->room, id);
  i->crowd = crowd_hold(id);
  i->under = now, now = i;
  if (!room(id)->space) i->stills_of = media_search(NULL, id, FIND_PHOTOS);
  shows(i, (AzSheetPage){.name = "Details", .draw = info_draw});
  i->sheets = az_sheets();
}

// ==== its name, topic and picture ==================================================================

static bool edited(const Info *i, const Chat *r) {
  AzaStr name = aza_trim(aza_str(i->name)), about = aza_trim(aza_str(i->about ? i->about : ""));
  return (name.length && !aza_same(name, aza_str(r->name))) || !aza_same(about, aza_trim(aza_str(r->topic ? r->topic : "")));
}
static float edit_tall;                                       // all that was on it when it was last drawn
static float edit_high(void *of, float w) { return (edit_tall > 0 ? edit_tall : 416) + az_keyboard(); }
static void edit_draw(void *of, float w, float h, Rect safe) {
  Info *i = of;
  const Chat *r = room(i->room);
  az_fill((Rect){0, 0, w, h}, 0, theme.main);
  if (!r) return;
  const Crowd *c = i->crowd;
  float foot = maxf(h - safe.y - safe.h, az_keyboard()), x = MARGIN, wide = w - 2 * MARGIN, bar = kit_bar(w, &(KitBar){.title = "Edit", .back = true, .done = "Save", .can = edited(i, r), .what = SAVE_BAR}, 0), y = bar + 8 - i->edit.at;
  float by = 3 * az_sprung(FACE, 0);
  Rect face = {w / 2 - 48 + by, y + 8 + by, 96 - 2 * by, 96 - 2 * by};
  if (r->space) avatar_space(face, r->face, r->name, r->id, 1);
  else avatar(face, r->face, r->name, r->dm && r->with ? r->with : r->id, 1);
  if (i->face) az_photo(say("file:%s", i->face), face, &(AzPhoto){.round = AZ_ROUND(face.w * (r->space ? .3f : .5f)), .alpha = 1});
  if (c->can[NEEDS_FACE]) {
    Rect mark = {w / 2 + 48 - 32, y + 8 + 96 - 32, 32, 32};
    az_fill(mark, 16, theme.floating);
    az_stroke(mark, 16, .5f, theme.line_strong);
    az_icon(AZ_CAMERA, mark.x + 16, mark.y + 16, 14, theme.fg);
    az_hot((Rect){w / 2 - 52, y + 4, 104, 104}, FACE, 0, "Change picture");
  }
  y += 128;
  if (c->can[NEEDS_NAME]) {
    float high = maxf(48, sized(16) * 1.2f + 26);
    y = kit_group(x, y, wide, "Name", high, 1);
    TextStyle t = {.size = sized(16), .weight = 400, .color = *i->name ? theme.fg : theme.subtle, .max = wide - 32};
    float base = words_at(y + high / 2, 16);
    if (az_typing_is(NAME_FIELD)) t.color = theme.fg, az_field(x + 16, base, i->name, t);
    if (!az_typing_is(NAME_FIELD) || !*i->name) t.color = *i->name ? theme.fg : theme.subtle, az_text(x + 16, base, *i->name ? i->name : "Name", t);
    az_hot((Rect){x, y, wide, high}, NAME, 0, "Name");
    y += high + 20;
  }
  if (c->can[NEEDS_TOPIC]) {
    static float words;                                       // as high as it wanted to be the last time
    float line = sized(16) * 1.1934f, high = clampf(words, line * 2, line * 6) + 26;
    y = kit_group(x, y, wide, "Topic", high, 1);
    az_hot((Rect){x, y, wide, high}, TOPIC, 0, "Topic");
    words = az_editor((Rect){x + 16, y + 13, wide - 32, high - 26}, &(AzEditor){.id = TOPIC_FIELD, .hint = "What it’s about", .size = sized(16), .weight = 400, .ink = theme.fg, .faint = theme.subtle, .accent = theme.accent, .most = 6}, 1);
    if (fabsf(clampf(words, line * 2, line * 6) + 26 - high) > .5f) az_more();
    y += high + 20;
  }
  edit_tall = y + i->edit.at;
  az_scroll_area(&i->edit, (Rect){0, bar, w, h - bar}, y + i->edit.at + foot - h);
  kit_bar(w, &(KitBar){.title = "Edit", .back = true, .done = "Save", .can = edited(i, r), .what = SAVE_BAR}, 1);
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
  shows(i, (AzSheetPage){.name = "Edit", .draw = edit_draw, .high = edit_high});
}

static Info *showing(const char *room) {
  for (Info *i = now; i; i = i->under)
    if (!strcmp(i->room, room)) return i;
  return NULL;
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
  az_sheet_close();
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
static int access_rows(const Info *i, const Chat *r, KitRow join[3], KitRow read[4], KitRow lock[1]) {
  const Crowd *c = i->crowd;
  join[0] = (KitRow){.icon = AZ_MAIL, .title = "Only people invited", .on = c->join == JOIN_INVITE, .what = JOIN, .n = JOIN_INVITE};
  join[1] = (KitRow){.icon = AZ_HAND, .title = "Anyone can ask to join", .on = c->join == JOIN_KNOCK, .what = JOIN, .n = JOIN_KNOCK};
  join[2] = (KitRow){.icon = AZ_GLOBE, .title = "Anyone", .on = c->join == JOIN_OPEN, .what = JOIN, .n = JOIN_OPEN, .last = true};
  read[0] = (KitRow){.icon = AZ_USER_ROUND_CHECK, .title = "Members, since they joined", .on = c->read == READ_JOINED, .what = READ, .n = READ_JOINED};
  read[1] = (KitRow){.icon = AZ_MAIL_PLUS, .title = "Members, since they were invited", .on = c->read == READ_INVITED, .what = READ, .n = READ_INVITED};
  read[2] = (KitRow){.icon = AZ_USERS, .title = "All members", .on = c->read == READ_SHARED, .what = READ, .n = READ_SHARED};
  read[3] = (KitRow){.icon = AZ_EYE, .title = "Anyone", .on = c->read == READ_WORLD, .what = READ, .n = READ_WORLD, .last = true};
  bool is = r->encrypted || c->locks;
  lock[0] = is ? (KitRow){.icon = AZ_LOCK, .title = "End-to-end encrypted", .on = true, .what = 0} : c->can[NEEDS_LOCK] ? (KitRow){.icon = AZ_LOCK, .title = "Turn on encryption", .what = LOCK} : (KitRow){.icon = AZ_LOCK_OPEN, .title = "Not encrypted", .what = 0};
  lock[0].last = true;
  return !r->space;
}
static float access_high(void *of, float w) {
  const Info *i = of;
  const Chat *r = room(i->room);
  if (!r) return 128;
  KitRow join[3], read[4], lock[1];
  bool locks = access_rows(i, r, join, read, lock);
  float y = 64 + 16, wide = w - 2 * MARGIN, head = sized(13) * 1.2f + 32;
  if (i->crowd->can[NEEDS_JOIN]) for (int k = -1; k < 3; k++) y += k < 0 ? head : kit_row_high(wide, join + k);
  if (i->crowd->can[NEEDS_READ]) for (int k = -1; k < 4; k++) y += k < 0 ? head : kit_row_high(wide, read + k);
  if (locks) y += head + kit_row_high(wide, lock);
  return y + 40;
}
static void access_draw(void *of, float w, float h, Rect safe) {
  Info *i = of;
  const Chat *r = room(i->room);
  az_fill((Rect){0, 0, w, h}, 0, theme.main);
  if (!r) return;
  KitRow join[3], read[4], lock[1];
  bool locks = access_rows(i, r, join, read, lock);
  KitBar b = {.title = "Access", .back = true, .what = ACCESS_BAR};
  float bar = kit_bar(w, &b, 0), x = MARGIN, wide = w - 2 * MARGIN, y = bar + 8 - i->access.at;
  if (i->crowd->can[NEEDS_JOIN]) y = info_rows(x, y, wide, "Who can join", join, 3) + 20;
  if (i->crowd->can[NEEDS_READ]) y = info_rows(x, y, wide, "Who can read the history", read, 4) + 20;
  if (locks) y = info_rows(x, y, wide, "Encryption", lock, 1) + 20;
  az_scroll_area(&i->access, (Rect){0, bar, w, h - bar}, y + i->access.at + h - safe.y - safe.h - h);
  kit_bar(w, &b, 1);
}

// ==== what was sent there ==========================================================================

static const char *const KINDS[4] = {"Photos", "Links", "Files", "Voice"};
static const unsigned KIND[4] = {FIND_PHOTOS, FIND_LINKS, FIND_FILES, FIND_VOICE};
static void media_draw(void *of, float w, float h, Rect safe) {
  Info *i = of;
  KitBar b = {.title = "Photos, links and files", .back = true, .what = MEDIA_BAR};
  float bar = kit_bar(w, &b, 0), head = bar + 48, foot = h - safe.y - safe.h, x = MARGIN, y = head + 4 - i->media_list.at, begun = y;
  az_fill((Rect){0, 0, w, h}, 0, theme.main);
  const Found *f = search_found(i->media);
  if (!i->kind) {
    float side = (w - 2 * MARGIN - 8) / 3;
    int n = 0;
    for (int k = 0; k < f->count; k++) {
      if (!f->hits[k]->still) continue;
      Rect r = {x + n % 3 * (side + 4), y + n / 3 * (side + 4), side, side};
      n++;
      if (r.y + side < head || r.y > h) continue;
      float by = 2 * az_sprung(SHOT, k);
      kit_still((Rect){r.x + by, r.y + by, side - 2 * by, side - 2 * by}, f->hits[k]->still, false, 12, 1);
      az_hot(r, SHOT, k, say("Photo from %s, %s", f->hits[k]->name ? f->hits[k]->name : "", list_time(f->hits[k]->at)));
    }
    y += (n + 2) / 3 * (side + 4);
  } else {
    float row = maxf(60, sized(16 + 13) * 1.2f + 20);
    for (int k = 0; k < f->count; k++, y += row) {
      if (y + row < head || y > h) continue;
      const Hit *t = f->hits[k];
      float lit = az_press(THING, k), mid = y + row / 2;
      if (lit > .004f) az_fill((Rect){8, y + 2, w - 16, row - 4}, 16, fade(theme.active, lit));
      int length = 0;
      const char *link = i->kind == 1 && t->text ? first_link(t->text, &length) : NULL, *title = link ? say("%.*s", length, link) : t->text && *t->text ? t->text : i->kind == 3 ? "Voice message" : "File";
      az_fill((Rect){x, mid - 20, 40, 40}, 12, theme.sunken);
      az_icon(i->kind == 1 ? AZ_LINK : i->kind == 3 ? AZ_MIC : file_icon(title), x + 20, mid, 17, theme.muted);
      kit_text(x + 52, words_at(mid - sized(9), 16), title, 16, 500, theme.fg, w - x - 52 - MARGIN);
      kit_text(x + 52, words_at(mid + sized(10), 13), say("%s · %s", t->name ? t->name : short_name(t->who), list_time(t->at)), 13, 400, theme.subtle, w - x - 52 - MARGIN);
      az_hot((Rect){0, y, w, row}, THING, k, title);
    }
  }
  if (!f->count && !f->looking) kit_empty(w, head + 64, i->kind == 1 ? AZ_LINK : i->kind == 2 ? AZ_FILE : i->kind == 3 ? AZ_MIC : AZ_IMAGES, i->kind == 1 ? "No links yet" : i->kind == 2 ? "No files yet" : i->kind == 3 ? "No voice messages yet" : "No photos yet", NULL);
  if (f->more && !f->looking && y < h + 2 * h) search_more(i->media);
  az_scroll_area(&i->media_list, (Rect){0, head, w, h - head}, y - begun + 4 + foot - (h - head));
  az_fill((Rect){0, 0, w, head}, 0, theme.main);
  kit_bar(w, &b, 1);
  az_chips(x - 6, bar + 4, KINDS, 4, 15, i->kind, 1, CHIP);
}
static void open_media(Info *i) {
  i->kind = 0;
  i->media = media_search(i->media, i->room, KIND[0]);
  az_scroll_reset(&i->media_list);
  shows(i, (AzSheetPage){.name = "Photos, links and files", .draw = media_draw});
}
static void go_hit(const Found *f, int k) {
  if (!f || k < 0 || k >= f->count) return;
  char room[256], event[256];
  az_copy_text(room, sizeof room, f->hits[k]->room);
  az_copy_text(event, sizeof event, f->hits[k]->event);
  az_sheet_close_all(false);
  go_chat(room, event);
}

// ==== touched ======================================================================================

static void left(void *of) {
  char *id = of;
  info_away(id);
  free(id);
}
static void act(AzHot h, float x, float y) {
  if (h.what >= IN_MEMBER) return member_act(h.what, h.n);
  Info *i = now;
  const Chat *r = i ? room(i->room) : NULL;
  if (!r) return;
  Crowd *c = i->crowd;
  switch (h.what) {
    case CARD:
      if (c->can[NEEDS_NAME] || c->can[NEEDS_TOPIC] || c->can[NEEDS_FACE]) open_edit(i);
      else i->whole = !i->whole;
      break;
    case TOPIC_LINK: {
      const char *link = i->topic ? az_rich_link(i->topic, h.n) : NULL;
      Address a;
      if (link) address_in(link, &a) ? open_address(link) : host_open(link);
      break;
    }
    case ADDRESS: host_copy(r->dm ? r->with : r->alias), az_felt(AZ_TICK), az_say("Copied", NULL, NULL); break;
    case TELLS_ROW: open_choices(&(AzChoices){.title = "Notifications", .detail = r->name, .count = 4, .at = tell_choice, .did = told}); break;
    case QUIETS: az_felt(AZ_TICK), room_tell(i->room, r->tells == TELLS_NOTHING ? TELLS_DEFAULT : TELLS_NOTHING); break;
    case EDITS: open_edit(i); break;
    case WHOLE: i->whole = !i->whole; break;
    case LOOKS: {
      char id[256];
      az_copy_text(id, sizeof id, i->room);
      az_sheet_close_all(false);
      open_room_search(id);
      break;
    }
    case PROFILE_ROW: open_member(i->room, r->with); break;
    case ACCESS: az_scroll_reset(&i->access), shows(i, (AzSheetPage){.name = "Access", .draw = access_draw, .high = access_high}); break;
    case MEDIA_ALL: open_media(i); break;
    case STILL: go_hit(search_found(i->stills_of), h.n); break;
    case SHOT:
    case THING: go_hit(search_found(i->media), h.n); break;
    case CHIP:
      if (h.n == i->kind) break;
      i->kind = h.n, i->media = media_search(i->media, i->room, KIND[h.n]);
      az_felt(AZ_TICK), az_scroll_reset(&i->media_list);
      break;
    case FIND: az_type_as(FIND_FIELD, i->find, false, AZ_FIELD_SEARCH); break;
    case FIND_ENDS: az_type_end(), *i->find = 0; break;
    case ADD: open_add_people(i->room), i->adds = az_sheets() > i->sheets; break;
    case PERSON:
      if (h.n < i->found_count) open_member(i->room, c->all[i->found[h.n]].id);
      break;
    case LEAVE: ask_leave(i->room, left, strdup(i->room)); break;
    case SAVE_BAR:
    case SAVE_BAR_BACK:
    case ACCESS_BAR:
    case ACCESS_BAR_BACK:
    case MEDIA_BAR:
    case MEDIA_BAR_BACK: az_sheet_close(); break;
    case SAVE_BAR_DONE: save(i); break;
    case FACE: {
      Pictured *p = AZA_NEW(Pictured);
      memcpy(p->room, i->room, sizeof p->room);
      p->account = account;
      host_pick_picture(face_picked, p);
      break;
    }
    case NAME: az_type_as(NAME_FIELD, i->name, false, AZ_FIELD_NAME); break;
    case TOPIC: az_editor_focus(TOPIC_FIELD, true); break;
    case JOIN:
      az_felt(AZ_TICK);
      if ((Joins)h.n == c->join) break;
      if (h.n != JOIN_OPEN) set_join(c, (Joins)h.n);
      else az_ask(&(AzAsk){.title = "Let anyone join?", .text = "Anyone with the address can join without an invite.", .yes = "Let anyone join", .no = "Cancel", .did = opened});
      break;
    case READ:
      az_felt(AZ_TICK);
      if ((Reads)h.n == c->read) break;
      if (h.n != READ_WORLD) set_read(c, (Reads)h.n);
      else az_ask(&(AzAsk){.title = "Let anyone read it?", .text = "Anyone can read what’s said from now on, without joining.", .yes = "Let anyone read", .no = "Cancel", .did = opened, .of = (void *)1});
      break;
    case LOCK: az_ask(&(AzAsk){.title = "Turn on encryption?", .text = "It can’t be turned off again, and bridges and bots may stop working.", .yes = "Turn on", .no = "Cancel", .did = locked}); break;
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
void info_start(void) {
  changed_before = az_editor_changed, az_editor_changed = changed;
  ui_part(&(Part){.from = IN_INFO, .act = act, .which = which});
  ui_typed(NAME_FIELD, typed_name);
  ui_typed(FIND_FIELD, typed_find);
  when_ended(ended);
}
