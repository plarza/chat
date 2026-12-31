// The list of chats: spaces across the top, every chat or a space's with the latest first, and search under the thumb.
#include "chats.h"
#include "talk_page.h"
#include "unicode.h"
#include <stdio.h>
#include <stdlib.h>

#define COUNT(a) (int)(sizeof(a) / sizeof *(a))
static const float SIDE = 8;                                  // rows reach so near the screen's edge: their ground when they are pressed goes past what is on them
static const float FACE = 52, STEP = 58;                      // a chat's picture; from one space to the next
static const char *const FIELD = "chats";

float mirror_wide;
static float W, H, foot_at;                                   // of the last frame; where the bar at the foot begins

// ==== parts that others use too ====================================================================

typedef struct { uint64_t key; AzRich *rich; double seen; } Laid;
AzRich *marked(const char *text, const Marked *m) {
  static Laid laid[256];
  struct { float size, weight, width; int lines; Color ink, lit; } how = {sized(m->size), m->weight, m->width, m->lines, m->ink, m->lit};
  static_assert(sizeof how == 12 * 4);
  uint64_t key = aza_hash(aza_bytes(&how, sizeof how)) * 0x9E3779B97F4A7C15 ^ aza_hash(aza_str(text));
  key = key * 0x9E3779B97F4A7C15 ^ aza_hash(aza_str(m->words ? m->words : ""));
  key = (key * 0x9E3779B97F4A7C15 ^ (uint64_t)m->emote_count) | 1;
  Laid *at = laid + (key >> 32 & 63) * 4, *old = at;
  for (int i = 0; i < 4; i++) {
    if (at[i].key == key) return at[i].seen = az_time(), at[i].rich;
    if (at[i].seen < old->seen) old = at + i;
  }
  AzaArena arena = {};
  int marks[32][2], n = m->words && *m->words ? words_in(text, m->words, marks, 32) : 0;
  if (n < 0) {                                                // not all of them are in it: those that are
    n = 0;
    AzaStr rest = aza_str(m->words);
    while (rest.length && n < 32) {
      AzaStr one = aza_trim(aza_split(&rest, AZA_STR(" ")));
      if (!one.length) continue;
      int k = words_in(text, aza_put_text(&arena, one), marks + n, 32 - n);
      if (k > 0) n += k;
    }
  }
  int length = (int)strlen(text);
  AzRun runs[128] = {};
  int count = 0, from = 0;
  while (from < length && count < COUNT(runs) - 1) {
    int to = length, emote = -1;
    Color c = m->ink;
    for (int i = 0; i < m->emote_count; i++) {                // the next emoji; one that begins here is drawn
      const char *found = strstr(text + from, m->emotes[i][0]);
      if (!found || !*m->emotes[i][0]) continue;
      int a = (int)(found - text);
      if (a == from) emote = i;
      else if (a < to) to = a;
    }
    if (emote >= 0) {
      runs[count++] = (AzRun){.text = m->emotes[emote][0], .picture = aza_put_format(&arena, "emote:%s", m->emotes[emote][1]).at};
      from += (int)strlen(m->emotes[emote][0]);
      continue;
    }
    for (int i = 0; i < n; i++) {
      if (marks[i][0] > from && marks[i][0] < to) to = marks[i][0];
      if (marks[i][0] <= from && marks[i][1] > from) c = m->lit, to = marks[i][1] < to ? marks[i][1] : to;
    }
    runs[count++] = (AzRun){.text = aza_put_text(&arena, aza_bytes(text + from, (size_t)(to - from))), .color = c};
    from = to;
  }
  az_rich_drop(old->rich);
  *old = (Laid){key, az_rich(runs, count, (AzSet){.size = how.size, .weight = how.weight, .lines = how.lines, .width = how.width}), az_time()};
  aza_arena_free(&arena);
  return old->rich;
}
static void rich_at(AzRich *r, float x, float y, Color ink, float alpha) {
  AzInk k = ink_of(false);
  k.ink = ink;
  az_rich_draw(r, text_right ? mirror_wide - x - az_rich_size(r).x : x, y, &k, alpha);
}

bool words_find(const char *text, const char *words) {
  int marks[1][2];
  return text && words_in(text, words, marks, 1) >= 0;
}
void row_ground(Rect r, int what, int n, float alpha) {
  float in = az_press(what, n);
  if (az_over(flip(r))) in = maxf(in, .4f);
  if (in > .004f) put_fill(r, minf(r.h / 2, 38), fade(theme.active, in * alpha));
}

void look_field(Rect r, const char *id, const char *text, const char *hint, float alpha, int what, int ends) {
  put_piece(r, az_typing_is(id) ? 0 : what, 0, alpha);
  float m = r.y + r.h / 2, x = r.x + 14, tx = x + 27, foot = m + sized(17) * .352f, right = r.x + r.w - (ends && *text ? 44 : 14);
  put_icon(AZ_SEARCH, x + 9, m, 17 + az_press(what, 0), fade(theme.fg, alpha));
  TextStyle t = set(17, 400, fade(theme.fg, alpha));
  t.max = right - tx;
  bool typing = az_typing_is(id);
  if (!*text) {
    TextStyle h = t;
    h.color = fade(theme.subtle, alpha);
    put_text(tx, foot, hint, h);
  } else if (!typing) put_text(tx, foot, text, t);
  if (typing) t.flags = text_right ? TEXT_RIGHT : 0, az_field(text_right ? mirror_wide - tx : tx, foot, az_typed(), t);
  if (alpha <= .5f) return;
  put_hot(r, what, 0, hint);
  if (!ends || !*text) return;
  float side = 20 * (1 - .12f * az_sprung(ends, 0));
  put_fill((Rect){r.x + r.w - 22 - side / 2, m - side / 2, side, side}, side / 2, fade(theme.fg, .16f * alpha));
  put_icon(AZ_X, r.x + r.w - 22, m, side * .45f, fade(theme.fg, .8f * alpha));
  put_hot((Rect){r.x + r.w - 44, m - 22, 44, 44}, ends, 0, "Clear");
}

float chat_line_high(void) { return maxf(56, sized(20) + 24); }
void chat_line(const Chat *r, const char *words, float right, Rect at, float a, int what, int n) {
  row_ground(at, what, n, a);
  float m = at.y + at.h / 2, x = at.x + MARGIN - SIDE;
  put_face((Rect){x, m - 20, 40, 40}, r->face, r->name, r->with ? r->with : r->id, false, a);
  x += 52;
  AzRich *name = marked(r->name, &(Marked){.words = words, .size = 16, .weight = 500, .lines = 1, .width = maxf(at.x + at.w - MARGIN + SIDE - right - x, 16), .ink = words && *words ? theme.muted : theme.fg, .lit = theme.fg});
  rich_at(name, x, m - az_rich_size(name).y / 2, theme.fg, a);
}

// ==== a message that was found =====================================================================

// From a little before the first word that was looked for, where that is far in: so it is on the line, and not cut off.
static const char *around(const char *text, const char *words) {
  static char out[1024];
  int marks[16][2], n = words && *words ? words_in(text, words, marks, 16) : 0, from = 0;
  if (n > 0 && aza_count_chars(aza_bytes(text, (size_t)marks[0][0])) > 40) {
    from = marks[0][0];
    for (int back = 0; back < 24 && from > 0; back++)
      do from--;
      while (from > 0 && (text[from] & 0xC0) == 0x80);
    int space = from;
    while (space > 0 && text[space] != ' ' && text[space] != '\n') space--;
    if (space > 0) from = space + 1;
  }
  size_t dots = from ? strlen("…") : 0;
  memcpy(out, "…", dots);
  az_copy_text(out + dots, sizeof out - dots, text + from);
  for (char *c = out; *c; c++)
    if (*c == '\n' || *c == '\r' || *c == '\t') *c = ' ';
  return out;
}
float hit_high(void) { return maxf(FACE + 20, sized(62) + 14); }
void hit_draw(const Hit *h, const char *words, bool where, Rect r, float a, int what, int n) {
  row_ground(r, what, n, a);
  const Chat *in = where ? room(h->room) : NULL;
  const char *who = h->name ? h->name : short_name(h->who), *title = in && !in->dm ? say("%s in %s", who, in->name) : who, *when = list_time(h->at);
  float x = r.x + (where ? 27 : MARGIN) - SIDE, right = r.x + r.w - MARGIN + SIDE, m = r.y + r.h / 2;   // among chats it stands on their lines
  put_face((Rect){x, m - FACE / 2, FACE, FACE}, h->face, who, h->who, false, a);
  x += FACE + 12;
  if (h->still) {
    Rect at = {right - 48, m - 24, 48, 48};
    kit_still(flip(at), h->still, false, 10, a);
    right -= 58;
  }
  AzRich *text = marked(around(h->text, words), &(Marked){.words = words, .emotes = h->emotes, .emote_count = h->emote_count, .size = 15, .weight = 400, .lines = 2, .width = maxf(right - x, 16), .ink = theme.subtle, .lit = theme.fg});
  float high = sized(20) + 2 + az_rich_size(text).y, y = m - high / 2;
  TextStyle t = set(15, 400, fade(theme.subtle, a));
  t.flags = TEXT_RIGHT | TEXT_DIGITS;
  float wide = put_text(right, y + sized(16.2f), when, t);
  put_words(x, y + sized(16.2f), title, 17, 600, fade(theme.fg, a), maxf(right - wide - 12 - x, 16));
  rich_at(text, x, y + sized(20) + 2, theme.subtle, a);
  if (a > .5f) put_hot(r, what, n, say("%s, %s, %s", title, when, h->text));
}

// ==== leaving ======================================================================================

typedef struct { char *id; void (*left)(void *of); void *of; } Leaving;
static void has_left(void *of, const char *problem, const AzaJson *answer) {
  Leaving *l = of;
  if (problem) say_problem(problem);
  else {
    az_felt(AZ_DONE);
    if (l->left) l->left(l->of);
  }
  free(l->id);
  free(l);
}
static void leaves(void *of, bool yes) {
  Leaving *l = of;
  if (yes) return room_leave(l->id, has_left, l);
  free(l->id);
  free(l);
}
void ask_leave(const char *id, void (*left)(void *of), void *of) {
  const Chat *r = room(id);
  if (!r) return;
  Leaving *l = AZA_NEW(Leaving);
  *l = (Leaving){strdup(id), left, of};
  az_ask(&(AzAsk){.title = say("Leave %s?", r->name), .text = r->dm ? "You won’t see new messages in this conversation." : "You’ll need an invite or the address to join again.", .yes = "Leave", .no = "Cancel", .red = true, .did = leaves, .of = l});
}

// ==== the rows =====================================================================================

typedef enum { ROW_CHAT, ROW_INVITE, ROW_LABEL } RowKind;
typedef struct {
  RowKind kind;
  uint64_t key;
  const Chat *chat;                                           // held: it is drawn as it was if it is gone by now
  const char *label;
  float y, high;
  Spring off, in;                                             // how far from its place it still is; and how much it is there
} Row;
typedef struct { Row row; float y; Spring out; } Ghost;       // one that went, where it stood on the screen
static struct { Row *rows; int count, room; float high; } list;
static Ghost ghosts[8];
static AzScroll scroll;
static AzSwipe swipe;
static struct { uint64_t turn; char space[256]; float w, text; bool loaded, any; } laid;   // what the rows were laid out for
static bool rows_move;
static Spring sweeps;                                         // another space's chats come in from its side; 1 or -1, to 0
static Spring shown;                                          // 0 until there is anything
static struct { char id[8][256]; int count; } joining;        // invites that are being answered

static float label_high(void) { return sized(16) + 18; }
static float row_high(void) { return maxf(78, sized(60) + 18); }
static bool is_joining(const char *id) {
  for (int i = 0; i < joining.count; i++)
    if (!strcmp(joining.id[i], id)) return true;
  return false;
}
static float invite_text(void) { return maxf(W - 2 * MARGIN - 10 - 40 - 12 - 8 - 46 - 28 - az_text_width("Join", set(14, 600, theme.fg)) - 10, 48); }
static const char *invite_says(const Chat *r) {
  return r->space ? r->inviter ? say("Space · %s", r->inviter) : "Space" : r->inviter ? say("%s invited you", r->inviter) : "Invited you";
}
static AzRich *invite_name(const Chat *r) { return marked(r->name, &(Marked){.size = 16, .weight = 600, .lines = 2, .width = invite_text(), .ink = theme.fg, .lit = theme.fg}); }
static AzRich *invite_by(const Chat *r) { return marked(invite_says(r), &(Marked){.size = 14.5f, .weight = 430, .lines = 2, .width = invite_text(), .ink = theme.subtle, .lit = theme.subtle}); }
static float invite_high(const Chat *r) { return maxf(44, az_rich_size(invite_name(r)).y + 2 + az_rich_size(invite_by(r)).y) + 20 + 6; }

static const char *label_of(const Section *all, int n, int i) {
  return all[i].group == GROUP_LOW ? "Low priority" : NULL;     // what the others are is seen
}
static float list_top(void);
static bool finds(void);
static float ring_goes(void);
static Row *push_row(Row **rows, int *n, int *room_) {
  if (*n == *room_) {
    *room_ = *room_ ? *room_ * 2 : 64;
    *rows = aza_grow(*rows, aza_times((size_t)*room_, sizeof **rows));
  }
  return *rows + (*n)++;
}
// All of the rows anew. What was there before goes from where it was seen to where it belongs; and where the list was scrolled down, what is read stays where it is.
static void lay_out(void) {
  const char *place = at_space();
  Section all[4];
  int sections = rooms_sections(place, all);
  Row *old = list.rows;
  int old_n = list.count, room_ = 0;
  bool same_width = laid.w == W && laid.text == text_scale, same_place = !strcmp(laid.space, place ? place : ""), glides = laid.any && same_width && same_place;
  list.rows = NULL, list.count = 0;
  float y = 0;
  for (int i = 0; i < sections; i++) {
    if (!all[i].count) continue;
    const char *label = label_of(all, sections, i);
    if (label) {
      *push_row(&list.rows, &list.count, &room_) = (Row){.kind = ROW_LABEL, .key = key_of(label), .label = label, .y = y, .high = label_high()};
      y += label_high();
    }
    for (int k = 0; k < all[i].count; k++) {
      const Chat *r = all[i].rooms[k];
      bool invite = all[i].group == GROUP_INVITES;
      float high = invite ? invite_high(r) : row_high();
      *push_row(&list.rows, &list.count, &room_) = (Row){.kind = invite ? ROW_INVITE : ROW_CHAT, .key = key_of(r->id), .chat = aza_snap_hold(r), .y = y, .high = high};
      y += high;
    }
    if (all[i].group == GROUP_INVITES) y += 8;
  }
  list.room = room_, list.high = y;

  uint32_t slots = 64;                                        // which row it was before, by its key
  while (slots < (uint32_t)old_n * 2) slots *= 2;
  int *at = aza_alloc_many(slots, sizeof *at);
  for (int i = 0; i < old_n; i++) {
    uint32_t k = (uint32_t)(old[i].key >> 7) & (slots - 1);
    while (at[k]) k = (k + 1) & (slots - 1);
    at[k] = i + 1;
  }
  float top = list_top(), view = H - top, was_at = scroll.at;
  int *before = aza_alloc_many((size_t)list.count + 1, sizeof *before);
  for (int i = 0; i < list.count; i++)
    for (uint32_t k = (uint32_t)(list.rows[i].key >> 7) & (slots - 1); at[k]; k = (k + 1) & (slots - 1))
      if (old[at[k] - 1].key == list.rows[i].key) {
        before[i] = at[k];
        break;
      }
  if (!same_place && laid.any) az_scroll_reset(&scroll), sweeps = (Spring){az_still ? 0 : ring_goes(), 0, 0};
  else if (scroll.at > 1 && glides) {                         // whatever most of those that are seen would move by, the list goes along with: they stay
    float by[64];
    int n = 0, best = 0, most = 0;
    for (int i = 0; i < list.count && n < COUNT(by); i++) {
      const Row *o = before[i] ? old + before[i] - 1 : NULL;
      if (o && o->y + o->high > was_at && o->y < was_at + view) by[n++] = list.rows[i].y - o->y;
    }
    for (int i = 0; i < n; i++) {
      int as = 0;
      for (int k = 0; k < n; k++) as += fabsf(by[k] - by[i]) < .5f;
      if (as > most) most = as, best = i;
    }
    if (n) scroll.at = maxf(scroll.at + by[best], 0);
  }
  int swiped = -1;
  for (int i = 0; i < list.count; i++) {
    Row *r = list.rows + i;
    if (swipe.what == CH_ROW && r->key == swipe.key) swiped = i;
    if (!before[i]) {
      r->in = (Spring){glides && r->kind != ROW_LABEL ? 0 : 1, 1, 0};
      rows_move |= glides;
      continue;
    }
    const Row *o = old + before[i] - 1;
    r->in = o->in;
    float from = o->y + o->off.at - was_at, to = r->y - scroll.at;
    bool seen = (from < view && from + o->high > 0) || (to < view && to + r->high > 0);
    if (!glides || !seen || fabsf(from - to) < .5f) continue;
    from = clampf(from, -2 * r->high, view + r->high);        // from far away it comes in at the edge
    r->off = (Spring){from - to, 0, o->off.speed};
    rows_move = true;
  }
  if (!finds()) {
    swipe.n = swiped;
    if (swiped < 0) swipe = (AzSwipe){};
  }
  // Those that went fade where they stood.
  for (int i = 0; i < list.count; i++)
    if (before[i]) old[before[i] - 1].key = 0;
  for (int i = 0; i < old_n; i++) {
    float y_ = old[i].y - was_at;
    bool ghost = old[i].key && old[i].chat && glides && same_place && y_ < view && y_ + old[i].high > 0;
    int k = 0;
    while (ghost && k < COUNT(ghosts) && ghosts[k].row.chat) k++;
    if (ghost && k < COUNT(ghosts)) ghosts[k] = (Ghost){old[i], y_, {1, 0, 0}}, rows_move = true;
    else aza_snap_drop(old[i].chat);
  }
  free(old), free(at), free(before);
  laid = (typeof(laid)){.turn = rooms_turn(), .w = W, .text = text_scale, .loaded = rooms_loaded(), .any = laid.any || list.count};
  az_copy_text(laid.space, sizeof laid.space, place ? place : "");
}
static bool stands(void) {                                    // nothing is taken away from under a finger
  return az_hand_down() || swipe.held || az_lifted();
}
static void look(void) {
  const char *place = at_space();
  bool another = laid.turn != rooms_turn() || strcmp(laid.space, place ? place : "") || laid.loaded != rooms_loaded();
  bool must = laid.w != W || laid.text != text_scale;
  if (must || (another && !(laid.any && stands()))) lay_out();
}
static const Chat *chat_at(int n) { return n >= 0 && n < list.count ? list.rows[n].chat : NULL; }

// ---- a chat

static const Latest *latest_of(const Chat *r) {               // NULL: nothing was said yet
  const Latest *l = !prefs.updates && r->latest.update ? &r->message : &r->latest;
  return l->at ? l : NULL;
}
static bool is_unread(Badge b) { return b.count > 0 || b.dot; }
static const char *who_types(const Chat *r) {
  if (r->typing_count > 2) return "Several people are typing…";
  if (r->typing_count == 2) return say("%s, %s are typing…", r->typing[0], r->typing[1]);
  return r->dm ? say("%s typing…", r->typing[0]) : say("%s is typing…", r->typing[0]);
}
static const char *in_one_line(const char *s) {
  static char out[512];
  az_copy_text(out, sizeof out, s);
  for (char *c = out; *c; c++)
    if (*c == '\n' || *c == '\r') *c = ' ';
  return out;
}
// A number that grew is a little larger for a moment, 0 to 1.
static float swells(const Chat *r, int count) {
  static struct { uint64_t key; int count; double at; } all[128];
  uint64_t key = key_of(r->id) | 1;
  typeof(*all) *s = all + (key >> 9 & 127);
  if (s->key != key) *s = (typeof(*all)){key, count, -1e9};
  if (count > s->count && !az_still) s->at = az_time();
  s->count = count;
  float t = (float)(az_time() - s->at);
  if (t < 0 || t > .5f) return 0;
  return az_more(), az_left(AZ_FEEL_POPS, t);
}
// What there is to say beside the dot: that you are named, that it is muted. Gives back how wide it is.
static float status(const Chat *r, float right, float y, float a) {
  float from = right;
  if (r->tells == TELLS_NOTHING) put_icon(AZ_BELL_OFF, right - 7, y, 13, fade(theme.subtle, a)), right -= 14 + 6;
  Badge b = room_badge(r);
  if (b.mention && !r->dm && b.count > 0) {
    TextStyle t = set(15, 600, fade(theme.accent, a));
    t.flags = TEXT_RIGHT;
    right -= put_text(right, y + t.size * .34f, "@", t) + 6;
  }
  return from - right;
}
static const char *spoken(const Chat *r, const char *line) {
  Badge b = room_badge(r);
  const Latest *l = latest_of(r);
  const char *has = r->tells == TELLS_NOTHING ? ", Muted" : b.count > 0 ? say(b.mention ? ", %d mentions" : ", %d unread", b.count) : b.dot ? ", Unread" : "";
  const char *state = !l || !l->mine || l->update ? "" : l->failed ? ", Not sent" : l->sending ? ", Sending" : ", Sent";
  return say("%s%s, %s%s%s%s", r->name, has, line, state, l ? ", " : "", l ? list_time(l->at) : "");
}
static void draw_chat(const Chat *r, const char *words, Rect at, float a, int what, int n) {
  Badge b = room_badge(r);
  bool unread = is_unread(b);
  float x = at.x + 27 - SIDE, right = at.x + at.w - MARGIN + SIDE - 14, m = at.y + at.h / 2;
  bool muted = r->tells == TELLS_NOTHING;
  if (unread) {                                               // a dot in the margin, and nothing else shouts
    float d = 11 * (1 + .5f * swells(r, b.count + b.dot));
    put_fill((Rect){at.x - SIDE + 14 - d / 2, m - d / 2, d, d}, d / 2, fade(muted ? theme.subtle : theme.accent, a));
  }
  float small = what ? 2 * az_sprung(what, n) : 0;
  Rect face = {x + small, m - FACE / 2 + small, FACE - 2 * small, FACE - 2 * small};
  put_face(face, r->face, r->name, r->with ? r->with : r->id, false, a);
  if (r->dm && r->with) avatar_here(flip(face), r->with, theme.main, a);
  x += FACE + 12;
  float top = m - sized(59) / 2, first = top + sized(16.2f), under_ = top + sized(22), second = under_ + sized(15), mid = second - sized(5.3f);
  if (what == CH_ROW && a > .5f) put_fill((Rect){x, at.y + at.h - .5f, W - x - MARGIN, .5f}, 0, theme.line);

  const Latest *l = latest_of(r);
  float end = right;
  if (l) {
    TextStyle t = set(15, 400, fade(theme.subtle, a));
    t.flags = TEXT_RIGHT | TEXT_DIGITS;
    put_icon(AZ_RIGHT, right + 10, first - sized(5), 11, fade(theme.subtle, .6f * a));
    end -= put_text(right, first, list_time(l->at), t) + 10;
    if (r->favourite) put_icon(AZ_PINS, end + 2, first - sized(5), 11, fade(theme.subtle, a)), end -= 14;
  }
  if (words && *words) {
    AzRich *name = marked(r->name, &(Marked){.words = words, .size = 17, .weight = 600, .lines = 1, .width = maxf(end - x, 16), .ink = theme.muted, .lit = theme.fg});
    rich_at(name, x, first - az_rich_first(name), theme.fg, a);
  } else put_words(x, first, r->name, 17, 600, fade(theme.fg, a), maxf(end - x, 16));

  float wide = status(r, right + 14, mid, a);
  end = right + 14 - (wide ? wide + 4 : 0);
  Color ink = fade(unread ? theme.muted : theme.subtle, a);
  const Draft *d = draft(r->id, NULL);
  const char *written = d ? draft_text(d) : NULL, *line;
  bool waits = d && !d->edit && ((written && *aza_trim(aza_str(written)).at && aza_trim(aza_str(written)).length) || d->file_count || d->reply);
  if (r->typing_count) {
    put_words(x, second, line = who_types(r), 15, 400, fade(theme.subtle, a), maxf(end - x, 16));
  } else if (waits) {
    TextStyle t = set(15, 400, fade(theme.danger, a));
    x += put_text(x, second, "Draft: ", t);
    line = written && aza_trim(aza_str(written)).length ? in_one_line(written) : d->file_count > 1 ? say("%d attachments", d->file_count) : d->file_count ? d->files[0]->kind == ATTACH_IMAGE ? "Photo" : d->files[0]->name : "Reply";
    put_words(x, second, line, 15, 400, ink, maxf(end - x, 16));
    line = say("Draft: %s", line);
  } else {
    if (l && l->mine && !l->update) {                         // yours says where it stands: on its way, or there
      float size = l->failed ? 12 : 10;
      put_icon(l->failed ? AZ_CIRCLE_ALERT : l->sending ? AZ_CLOCK : AZ_CHECK, x + size / 2 + .5f, mid, size + 1, fade(l->failed ? theme.danger : l->sending ? theme.subtle : theme.accent, a));
      x += size + 7;
      if (l->failed) x += put_text(x, second, "Not sent", set(14.5f, 500, fade(theme.danger, a))) + 6;
    }
    if (l && l->still) {
      float side = sized(18);
      kit_still(flip((Rect){x, mid - side / 2, side, side}), l->still, false, 4, a);
      x += side + 6;
    }
    line = !l ? r->topic ? r->topic : "" : l->update || l->mine || r->dm || !l->who ? l->text ? l->text : "" : say("%s: %s", l->who, l->text ? l->text : "");
    if (*line) {                                              // two lines of it, unless a sign or a picture stands before them
      line = in_one_line(line);
      if (x > at.x + 27 - SIDE + FACE + 13) put_words(x, second, line, 15, 400, ink, maxf(end - x, 16));
      else {
        Color plain = unread ? theme.muted : theme.subtle;
        AzRich *both = marked(line, &(Marked){.size = 15, .weight = 400, .lines = 2, .width = maxf(end - x, 16), .ink = plain, .lit = plain});
        rich_at(both, x, second - az_rich_first(both), plain, a);
      }
    }
  }
  if (a > .5f && what) put_hot(at, what, n, spoken(r, line));
}

static void draw_invite(const Row *row, Rect at, float a, int n) {
  const Chat *r = row->chat;
  Rect card = {MARGIN, at.y + 3, W - 2 * MARGIN, at.h - 6};
  bool busy = is_joining(r->id);
  put_fill(card, 22, fade(mix(theme.main, .6f, theme.theirs), a));
  float m = card.y + card.h / 2, x = 27;                      // on the lines of the chats under it
  put_face((Rect){x + 3, m - 23, 46, 46}, r->face, r->name, r->id, r->space, a);
  x += FACE + 12;
  AzRich *name = invite_name(r), *by = invite_by(r);
  float y = m - (az_rich_size(name).y + 2 + az_rich_size(by).y) / 2;
  rich_at(name, x, y, theme.fg, a), rich_at(by, x, y + az_rich_size(name).y + 2, theme.subtle, a);
  TextStyle t = set(14, 600, fade(theme.accent_fg, a * (busy ? .6f : 1)));
  t.flags = TEXT_CENTER;
  float wide = az_text_width("Join", t) + 28, high = maxf(34, sized(14) + 18), right = card.x + card.w - 10, in = az_sprung(CH_JOIN, n);
  Rect join = {right - wide, m - high / 2, wide, high};
  put_fill((Rect){join.x + in, join.y + in, join.w - 2 * in, join.h - 2 * in}, high / 2 - in, fade(theme.accent, a * (busy ? .5f : 1 - .15f * az_press(CH_JOIN, n))));
  put_text(join.x + wide / 2, m + t.size * .352f, "Join", t);
  float cx = join.x - 2 - 22;
  float gives = az_sprung(CH_DECLINE, n);
  put_fill((Rect){cx - 17 + gives, m - 17 + gives, 34 - 2 * gives, 34 - 2 * gives}, 17 - gives, fade(theme.fg, (.08f + .08f * az_press(CH_DECLINE, n)) * a * (busy ? .5f : 1)));
  put_icon(AZ_X, cx, m, 12, fade(theme.muted, a * (busy ? .5f : 1)));
  if (a <= .5f) return;
  put_hot(card, CH_GROUND, n, NULL);
  if (busy) return;
  const char *from = !r->space ? invite_says(r) : r->inviter ? say("Space, %s invited you", r->inviter) : "Space";   // whichever of the two one comes to first
  put_hot((Rect){cx - 22, m - 22, 44, 44}, CH_DECLINE, n, say("Decline %s, %s", r->name, from));
  put_hot((Rect){join.x, m - 22, wide + 10, 44}, CH_JOIN, n, say("Join %s, %s", r->name, from));
}

static float swiped_by(const Chat *r, int n, Rect at) {       // how far it is pulled aside; what that would do is drawn under it
  bool unread = is_unread(room_badge(r)), muted = r->tells == TELLS_NOTHING;
  float by = az_swipe_row(&swipe, CH_ROW, n, at, (AzSide){muted ? AZ_BELL : AZ_BELL_OFF, theme.muted, theme.main}, (AzSide){unread ? AZ_MAIL_OPEN : AZ_MAIL, theme.accent, theme.accent_fg});
  return text_right ? -by : by;
}
static void draw_row(const Row *row, float y, float a, int n) {
  Rect at = {SIDE, y, W - 2 * SIDE, row->high};
  if (row->kind == ROW_LABEL) {
    if (n >= 0) az_head((Rect){0, y, W, row->high}, row->label);
    return (void)put_text(27, y + 14 + sized(12.4f), row->label, set(13, 600, fade(theme.subtle, a)));
  }
  const Chat *now = room(row->chat->id);
  Row it = *row;
  if (now) it.chat = now;
  if (row->kind == ROW_INVITE) return draw_invite(&it, at, a, n);
  float by = n >= 0 ? swiped_by(it.chat, n, at) : 0;
  at.x += by;
  bool open = ui_beside() && at_chat() && !strcmp(at_chat(), it.chat->id);   // the one that stands beside the list
  float is = az_raised(CH_ROW, n, open);
  if (n >= 0 && is > .004f) put_fill(at, minf(at.h / 2, 38), fade(theme.active, a * is));
  if (n >= 0 && !by && !open) row_ground(at, CH_ROW, n, a);   // pulled aside it isn't pressed: nothing grey goes along
  draw_chat(it.chat, NULL, at, a, n < 0 ? 0 : CH_ROW, n);
}

static float list_top(void);
static void draw_rows(float top, float foot, float a) {
  a *= clampf(shown.at, 0, 1);
  float y0 = top - scroll.at;
  int first = 0, last = list.count;
  while (first < last) {                                      // the first that can be seen from here on; those that still move are found below
    int m = (first + last) / 2;
    if (y0 + list.rows[m].y + list.rows[m].high <= 0) first = m + 1;
    else last = m;
  }
  for (int i = 0; i < COUNT(ghosts); i++)
    if (ghosts[i].row.chat) draw_row(&ghosts[i].row, top + ghosts[i].y, a * clampf(ghosts[i].out.at, 0, 1), -1);
  for (int over = 0; over < (rows_move ? 2 : 1); over++)      // what comes up from below goes over the others
    for (int i = rows_move ? 0 : first; i < list.count; i++) {
      const Row *r = list.rows + i;
      float y = y0 + r->y + r->off.at;
      if (!rows_move && y > foot) break;
      if (y > foot || y + r->high < 0 || (r->off.at > r->high * 1.5f) != over) continue;
      float in = clampf(r->in.at, 0, 1), late = clampf(fabsf(sweeps.at) * (1 + .05f * (y - top) / maxf(r->high, 1)), 0, 1.4f);
      if (late > .002f) {                                     // each a little after the one above it
        int card = az_card_begin();
        draw_row(r, y, a * in * clampf(1.15f - .85f * late, 0, 1), i);
        az_card_end(card, (Rect){0, 0, W, H}, 0, 1, (Vec2){(sweeps.at > 0) != text_right ? late * 44 : -late * 44, 0});
        continue;
      }
      if (over) put_fill((Rect){0, y, W, r->high}, 0, fade(theme.main, a));
      draw_row(r, y + (az_still ? 0 : (1 - in) * -12), a * in, i);
    }
}

// ==== the spaces ===================================================================================

static AzScroll strip = {.across = true};
static AzCarry carry;
static Spring syncs, away;                                    // of the dot on your picture: hollow while it syncs, red while there is no network

static void put_stroke_(Rect r, float round, float wide, Color c) { az_stroke(flip(r), round, wide, c); }
static uint64_t space_key(int i) {
  const Space *const *all;
  return i < spaces_top(&all) ? key_of(all[i]->id) : 0;
}
static const Space *space_at(int n) {
  const Space *const *all;
  return n >= 0 && n < spaces_top(&all) ? all[n] : NULL;
}
static const char *space_name(const char *id) {
  const Space *const *all;
  for (int i = 0, n = id ? spaces(&all) : 0; i < n; i++)
    if (!strcmp(all[i]->id, id)) return all[i]->name;
  return NULL;
}
static float strip_high(void) { return 62; }
static float ring_goes(void);
static Spring ring_at, ring_in;                             // what is chosen: one ground that goes from picture to picture, and is drawn out as it does
static void draw_space(int what, int i, const Space *s, float x, float y, bool on, float a) {   // x: its middle
  bool up = s && az_carries(&carry, i);
  float in = az_sprung(what, i), lit = az_raised(what, i, on), side = 44 * (1 - .10f * in + (up ? .12f * clampf(carry.lift.at, 0, 1) : 0)), m = y + 30;
  Rect r = {x - side / 2, m - side / 2, side, side};
  if (up) az_shadow(flip((Rect){r.x, r.y + 6, r.w, r.h}), 13, 18, fade(BLACK, .3f * clampf(carry.lift.at, 0, 1) * a));
  put_face(r, s->face, s->name, s->id, true, a * mixf(1, mixf(.45f, 1, lit), clampf(ring_in.at, 0, 1)));
  int mentions = 0, chats = 0;
  if (s) space_badge(s, &mentions, &chats);
  int n = mentions ? mentions : chats;
  if (n > 0) {
    TextStyle t = {.size = 11, .weight = 700, .color = fade(theme.accent_fg, a), .flags = TEXT_CENTER | TEXT_DIGITS};
    const char *text = n > 99 ? "99+" : say("%d", n);
    float wide = maxf(18, az_text_width(text, t) + 9), right = x + 22 + 6, top = m - 22 - 5;
    put_fill((Rect){right - wide - 2, top - 2, wide + 4, 22}, 11, fade(theme.main, a));
    put_fill((Rect){right - wide, top, wide, 18}, 9, fade(theme.accent, a));
    put_text(right - wide / 2, top + 9 + t.size * .352f, text, t);
  }
  if (a <= .5f) return;
  Rect touch = {x - STEP / 2, y + 2, STEP, 56};
  put_hot(touch, CH_SPACE, i, say("%s%s%s", s->name, mentions ? say(", %d mentions", mentions) : chats ? say(", %d unread", chats) : "", on ? ", Selected, touch again for all chats" : ""));
}
static float ring_goes(void) {                                // which way: 1 from the right, -1 from the left
  const Space *const *all;
  const char *place = at_space();
  int on = 0;
  for (int i = 0, n = spaces_top(&all); i < n; i++) if (place && !strcmp(place, all[i]->id)) on = i + 1;
  return on >= ring_at.at ? 1 : -1;
}
static Rect me_at;                                        // your picture
static void draw_spaces(float y, float a) {
  const You *me = you();
  const char *name = me->name ? me->name : me->id ? me->id : "?", *place = at_space();
  const Space *const *all;
  int n = spaces_top(&all), on = 0;
  float side = 44, in = 1.5f * az_sprung(CH_ME, 0), mx = W - MARGIN - side, m = y + 30;
  Rect view = {0, y, mx - 10, strip_high()};
  az_clip(flip(view));
  float x = MARGIN - 7 + STEP / 2 - gone_by(&strip);
  for (int i = 0; i < n; i++) if (place && !strcmp(place, all[i]->id)) on = i + 1;
  ring_in.to = on > 0;
  if (on) { if (ring_in.at < .05f) ring_at = (Spring){(float)on, (float)on, 0}; ring_at.to = (float)on; }
  float rx = x + STEP * (ring_at.at - 1), shows = clampf(ring_in.at, 0, 1), wide = 50 + minf(fabsf(ring_at.speed) * 1.6f, 26), high = 50 - minf(fabsf(ring_at.speed) * .5f, 7);
  wide += 10 * (1 - shows), high += 10 * (1 - shows);
  if (shows > .01f) put_stroke_((Rect){rx - wide / 2, m - high / 2, wide, high}, 15.5f, 2, fade(theme.accent, a * shows));
  int carried = -1;
  for (int i = 0; i < n; i++) {
    if (az_carries(&carry, i)) { carried = i; continue; }
    float at = x + STEP * i + az_carry_row(&carry, i);
    if (at > -STEP && at < view.w + STEP) draw_space(CH_SPACE, i, all[i], at, y, on == i + 1, a);
  }
  if (carried >= 0) draw_space(CH_SPACE, carried, all[carried], x + STEP * carried + az_carry_row(&carry, carried), y, on == carried + 1, a);
  az_unclip();
  if (a > .5f) across_area(&strip, view, 10 + STEP * n - view.w);

  me_at = flip((Rect){mx, m - side / 2, side, side});
  put_face((Rect){mx + in, m - side / 2 + in, side - 2 * in, side - 2 * in}, me->face, name, me->id ? me->id : "", false, az_menu_out() ? 0 : a);   // while the settings are open it is there
  float busy = az_menu_out() ? 0 : maxf(clampf(syncs.at, 0, 1), clampf(away.at, 0, 1));   // a dot only while something isn't as it should be
  if (busy > .01f) {
    float d = 11 * busy, dx = mx + side - 5, dy = m + side / 2 - 5;
    put_fill((Rect){dx - d / 2 - 2, dy - d / 2 - 2, d + 4, d + 4}, d, fade(theme.main, a));
    put_fill((Rect){dx - d / 2, dy - d / 2, d, d}, d, fade(mix(theme.subtle, clampf(away.at, 0, 1), theme.danger), a));
  }
  if (a > .5f) put_hot((Rect){mx - 8, y + 2, side + 8 + MARGIN, 56}, CH_ME, 0, me->syncing ? "Settings, Syncing" : me->offline ? "Settings, Offline" : "Settings");
}

// ==== searching ====================================================================================

static char query[256];
static Spring seek;                                           // 1: it is searched, and the spaces are out of the way
static Search *search;
static Sifter sifter;
static AzScroll results;
static bool every;                                            // all the chats that fit, not only the best
static struct { const Chat **is; int count, room; char words[256], space[256]; uint64_t turn; } fits;
enum { BEST = 8 };

static const char *term(void) {
  const char *s = query;
  while (*s == ' ') s++;
  return s;
}
static bool finds(void) { return *term() || sifter_on(&sifter); }
static bool about_to_search(void) { return az_typing_is(FIELD) || finds(); }

// How well a name fits: it begins with what is typed, one of its words does, it is somewhere in it.
static int how_well(const char *name, const char *words) {
  int marks[16][2], n = words_in(name, words, marks, 16);
  if (n < 0) return 0;
  if (!n || !marks[0][0]) return 3;
  for (int i = 0; i < n; i++)
    if (strchr(" -_#@(/.", name[marks[i][0] - 1])) return 2;
  return 1;
}
static void look_for(void) {
  const char *words = term(), *place = at_space() ? at_space() : "";
  if (fits.turn == rooms_turn() && !strcmp(fits.words, words) && !strcmp(fits.space, place)) return;
  if (fits.count && !strcmp(fits.words, words) && !strcmp(fits.space, place) && stands()) return;
  for (int i = 0; i < fits.count; i++) aza_snap_drop(fits.is[i]);
  fits.count = 0;
  fits.turn = rooms_turn();
  az_copy_text(fits.words, sizeof fits.words, words);
  az_copy_text(fits.space, sizeof fits.space, place);
  if (!*words) return;
  Section all[4];
  int sections = rooms_sections(*place ? place : NULL, all), most = 0;
  for (int i = 0; i < sections; i++) most += all[i].count;
  if (most > fits.room) fits.is = aza_grow(fits.is, aza_times((size_t)(fits.room = most), sizeof *fits.is));
  uint8_t *well = aza_alloc((size_t)most + 1);
  const Chat **found = aza_alloc_many((size_t)most + 1, sizeof *found);
  int n = 0;
  for (int i = 0; i < sections; i++)
    for (int k = 0; k < all[i].count && all[i].group != GROUP_INVITES; k++)
      if ((well[n] = (uint8_t)how_well(all[i].rooms[k]->name, words))) found[n++] = all[i].rooms[k];
  for (int w = 3; w; w--)
    for (int i = 0; i < n; i++)
      if (well[i] == w) fits.is[fits.count++] = aza_snap_hold(found[i]);
  free(well), free(found);
}
static int by_text(const void *a, const void *b) { return strcmp(*(const char *const *)a, *(const char *const *)b); }
static void ask_for(void) {                                   // the messages, everywhere or in the chats of this space
  if (!search) search = search_new();
  Sift w = sifter_sift(&sifter);
  const char *place = at_space();
  if (!place || !finds()) return search_sift(search, term(), NULL, 0, &w);
  Section all[4];
  int sections = rooms_sections(place, all), n = 0, most = 0;
  for (int i = 0; i < sections; i++) most += all[i].count;
  const char **in = aza_alloc_many((size_t)most + 1, sizeof *in);
  for (int i = 0; i < sections; i++)
    for (int k = 0; k < all[i].count; k++) in[n++] = all[i].rooms[k]->id;
  qsort(in, (size_t)n, sizeof *in, by_text);                  // in an order of their own: one that something was said in isn't another question
  search_sift(search, term(), in, n, &w);
  free(in);
}
static void asked_anew(void) {
  every = false;
  az_scroll_reset(&results);
  ask_for();
  az_wake();
}
static void sifted(bool typed) {
  if (typed) {
    *query = 0;
    if (az_typing_is(FIELD)) az_type_as(FIELD, "", false, AZ_FIELD_SEARCH);
  }
  asked_anew();
}
static void ends_search(void) {
  if (az_typing_is(FIELD)) az_type_end();                     // which says once more what was in it
  *query = 0;
  sifter_clear(&sifter);
  asked_anew();
}
static void opens(const char *id, const char *event) {
  if (az_typing_is(FIELD)) az_type_end();
  go_chat(id, event);
}
static void typed(const char *text, bool done) {
  if (strcmp(text, query)) {
    az_copy_text(query, sizeof query, text);
    asked_anew();
  }
  if (!done || !az_returned || !*term()) return;              // the keyboard's search opens the best that fits
  look_for();
  if (fits.count) opens(fits.is[0]->id, NULL);
}

static const Hit *hit_at(int n) {
  const Found *f = search ? search_found(search) : NULL;
  return f && n >= 0 && n < f->count ? f->hits[n] : NULL;
}
static float words_at(float y, const char *s, float a) {      // a line of its own in the middle
  TextStyle t = set(13, 430, fade(theme.subtle, a));
  t.flags = TEXT_CENTER;
  t.max = W - 2 * MARGIN;
  put_text(W / 2, y + sized(13), s, t);
  return sized(18);
}
static void pill(float y, const char *text, float a, int what) {
  TextStyle t = set(15, 600, fade(theme.fg, a));
  t.flags = TEXT_CENTER;
  float wide = az_text_width(text, t) + 36, high = maxf(44, sized(15) + 26), in = az_sprung(what, 0);
  Rect r = {W / 2 - wide / 2 + in, y + in, wide - 2 * in, high - 2 * in};
  put_fill(r, r.h / 2, fade(mix(theme.raised, az_press(what, 0), theme.active), a));
  put_text(W / 2, y + high / 2 + t.size * .352f, text, t);
  if (a > .5f) put_hot((Rect){W / 2 - wide / 2, y, wide, high}, what, 0, text);
}

// What was found, read from the foot up: the chats by their names, the best next to the thumb; the messages above them, the latest first.
static void draw_found(float top, float foot, float a) {
  const Found *f = search ? search_found(search) : &(Found){};
  look_for();
  bool only_messages = sifter_on(&sifter);
  int chats = only_messages ? 0 : every || !f->count ? fits.count : fits.count < BEST ? fits.count : BEST, left = only_messages ? 0 : fits.count - chats;
  float row = row_high(), hit = hit_high(), label = label_high(), more = maxf(44, sized(14) + 24), line = sized(18) + 24;
  float high = chats * row + (left ? more : 0) + (chats ? label : 0) + f->count * hit + (f->count ? label : 0) + 8;
  bool none = !chats && !f->count, says = none && f->arriving && !f->failed;
  if (f->failed) high += more + 16;
  if (says) high += line;
  results.from = -maxf(high - (foot - top), 0);
  float y = foot - results.at;
  for (int i = 0; i < chats; i++) {
    y -= row;
    if (y > foot || y + row < top) continue;
    const Chat *now = room(fits.is[i]->id);
    Rect at = {SIDE, y, W - 2 * SIDE, row};
    float by = swiped_by(now ? now : fits.is[i], i, at);
    at.x += by;
    if (!by) row_ground(at, CH_ROW, i, a);
    draw_chat(now ? now : fits.is[i], term(), at, a, CH_ROW, i);
  }
  if (left) {
    y -= more;
    if (y < foot && y + more > top) {
      const char *s = say("%d more chats", left);
      put_text(27 + FACE + 12, y + more / 2 + sized(14) * .352f, s, set(14, 560, fade(theme.muted, a * (1 - .4f * az_press(CH_MORE, 0)))));
      if (a > .5f) put_hot((Rect){SIDE, y, W - 2 * SIDE, more}, CH_MORE, 0, s);
    }
  }
  if (chats) {
    y -= label;
    if (y < foot && y + label > top) put_text(27, y + 14 + sized(12.4f), "Chats", set(13, 600, fade(theme.subtle, a)));
  }
  int first = (int)maxf((y - foot) / hit, 0);
  for (int i = first; i < f->count; i++) {
    float at = y - (i + 1) * hit;
    if (at + hit < top) break;
    hit_draw(f->hits[i], term(), true, (Rect){SIDE, at, W - 2 * SIDE, hit}, a, CH_HIT, i);
  }
  y -= f->count * hit;
  if (f->count) {
    y -= label;
    if (y < foot && y + label > top) put_text(27, y + 14 + sized(12.4f), "Messages", set(13, 600, fade(theme.subtle, a)));
  }
  if (f->failed) pill(y -= more + 8, "Search failed. Try again", a, CH_AGAIN);
  else if (says) words_at(y - line + 12, "Older messages are still arriving", a);
  else if (none && !f->looking) {
    bool space = at_space();
    float high_ = 80 + sized(20) + (space ? 60 : 0), at = maxf(top + 8, foot - high_ - 80);
    at = kit_empty(W, at, AZ_SEARCH, "No results", NULL);
    if (space) pill(at + 12, "Search every chat", a, CH_EVERY);
  }
  if (f->more && results.at < results.from + 2 * (foot - top)) search_more(search);
}

// ==== the bar at the foot ==========================================================================

static bool asks_to_verify(void) { return you()->verified == 0; }
static Spring verify;                                         // it comes and goes
static Stands bar_;                                            // where the bar at the foot stands
static float bar_top(float *field) {
  float below = maxf(az_keyboard(), foot_at), high = maxf(48, sized(17) + 31);
  bar_ = kit_stands(below, foot_at);
  *field = H - below - bar_.over - high;
  return *field - 8 - clampf(verify.at, 0, 1) * 54 - clampf(seek.at, 0, 1) * (sifter_high() + 4);
}
static void draw_bar(void) {
  float y, top = bar_top(&y), high = maxf(48, sized(17) + 31), s = clampf(seek.at, 0, 1), v = clampf(verify.at, 0, 1);
  kit_melt((Rect){0, top - 32, W, H - top + 32}, foot_at * .7f, theme.main, true);
  az_behind((Rect){0, top, W, H - top});
  az_hot((Rect){0, top, W, H - top}, CH_GROUND, -1, NULL);     // no chat is touched through it
  if (v > .01f) {
    const char *text = "Verify this device";
    TextStyle t = set(15, 600, fade(theme.warning, v));
    float wide = az_text_width(text, t) + 24 + 36, tall = maxf(46, sized(15) + 28);
    Rect r = {W / 2 - wide / 2, y - 8 - tall, wide, tall};
    put_piece(r, CH_VERIFY, 0, v);
    put_icon(AZ_SHIELD_ALERT, r.x + 26, r.y + tall / 2, 16, t.color);
    put_text(r.x + 42, r.y + tall / 2 + t.size * .352f, text, t);
    if (v > .5f) put_hot(r, CH_VERIFY, 0, text);
  }
  if (s > .01f) sifter_draw(&sifter, term(), y - 4 - sifter_high(), W, ease(s, .5f, 1), CH_SIFT);   // once the last of the rows is out of its way
  const char *place = space_name(at_space());
  look_field((Rect){bar_.side, y, W - 2 * bar_.side - high - 8, high}, FIELD, query, place ? say("Search %s", place) : "Search", 1, CH_FIELD, 0);
  float x = W - bar_.side - high, m = y + high / 2;
  int what = about_to_search() ? CH_ENDS : CH_NEW;
  put_piece((Rect){x, m - high / 2, high, high}, what, 0, 1);
  if (s < .99f) put_icon(AZ_SQUARE_PEN, x + high / 2, m - 1, 17.5f * mixf(1, .6f, s), fade(theme.fg, 1 - s));
  if (s > .01f) put_icon(AZ_X, x + high / 2, m, 15 * mixf(.6f, 1, s), fade(theme.fg, s));
  put_hot((Rect){x, m - high / 2, high, high}, what, 0, what == CH_NEW ? "New chat" : "Stop searching");
}

// ==== the page =====================================================================================

static float safe_top;
static bool drawn;                                            // since the last step: it can be seen, if only beside a chat
static float list_top(void) { return safe_top + strip_high(); }   // the same while it is searched: what is there leaves, and nothing is pushed about
bool my_face(Rect *r) {                                       // where your picture stands: the settings come out of it
  if (!me_at.w || at_chat()) return false;
  return *r = me_at, true;
}

static void draw_nothing(float top, float foot) {
  const char *place = at_space();
  float at = top + maxf((foot - top) * .16f, 24);
  if (!rooms_loaded()) {                                      // nothing to say while it comes: your picture shows that it does. Without a network it can't
    if (you()->offline) kit_empty(W, at, AZ_CLOUD, "You’re offline", "Your chats come as soon as there is a connection.");
    return;
  }
  if (place) {
    bool editable = false;
    const Space *const *all;
    for (int i = 0, n = spaces(&all); i < n; i++) editable |= !strcmp(all[i]->id, place) && all[i]->editable;
    at = kit_empty(W, at, AZ_LAYERS_2, "Nothing here yet", NULL) + 12;
    if (editable) pill(at, "Add existing room", 1, CH_ADD), at += maxf(44, sized(15) + 26) + 10;
    return pill(at, "Show every chat", 1, CH_EVERY);
  }
  at = kit_empty(W, at, AZ_MESSAGES_SQUARE, "No chats yet", NULL);
  pill(at + 12, "New chat", 1, CH_START);
}

static uint64_t pressed;                                      // the chat a finger rests on is made ready
static double pressed_at;
static void make_ready(void) {
  uint64_t now = 0;
  int at = -1;
  for (int i = 0; i < list.count && az_hand_down() && !finds(); i++)
    if (list.rows[i].kind == ROW_CHAT && az_pressed(CH_ROW, i)) now = list.rows[i].key, at = i;
  if (now != pressed) pressed = now, pressed_at = az_time();
  if (!now || pressed_at < 0) return;
  if (az_time() - pressed_at < .064) return az_wake_in(.064f);
  pressed_at = -1;
  talk_close(talk_open(chat_at(at)->id, TALK_ROOM, NULL));    // the last few stay as they are
}

static void draw(void *of, float w, float h, Rect safe) {
  drawn = true;
  W = mirror_wide = w, H = h, safe_top = safe.y, foot_at = maxf(h - safe.y - safe.h, 0);
  look();
  float field, foot = bar_top(&field), top = list_top(), s = clampf(seek.at, 0, 1), high = safe.y + 8;
  put_fill((Rect){0, 0, w, h}, 0, theme.main);
  // The page leaves where it stands, faster and faster and only a little, and what is found takes its place: neither pushes the other.
  float gone = 1 - ease(s, 0, 1);
  if (s < .99f) {
    int card = s > .004f ? az_card_begin() : -1;
    Rect view = {0, top, w, h - top};
    scroll.head = 0;
    draw_rows(top, h, 1);
    if (!list.count) draw_nothing(top, foot);
    az_hot((Rect){0, 0, w, top}, CH_GROUND, -2, NULL);
    kit_melt((Rect){0, 0, w, top + 16}, safe.y, theme.main, false);
    draw_spaces(safe.y, 1);
    if (card >= 0) az_card_end(card, (Rect){0, 0, w, h}, 0, 1, (Vec2){0, -64 * s * s}), put_fill((Rect){0, 0, w, h}, 0, fade(theme.main, 1 - gone));
    if (s < .5f) az_scroll_area(&scroll, view, list.high + 8 + (h - foot) - view.h), az_keyboard_follows(view);
  }
  if (s > .5f) az_hot((Rect){0, 0, w, h}, CH_GROUND, -2, NULL);   // what has left isn't touched any more
  if (finds()) {
    draw_found(high, foot, ease(s, .4f, 1));
    kit_melt((Rect){0, 0, w, safe.y + 24}, safe.y * .7f, theme.main, false);
    az_scroll_area(&results, (Rect){0, high, w, foot - high}, 0);
    az_keyboard_follows((Rect){0, high, w, h - high});
  }
  draw_bar();
  make_ready();
}

// ==== a chat that is held ==========================================================================

typedef enum { HELD_READ, HELD_PIN, HELD_LOW, HELD_TELL, HELD_MOVE, HELD_OUT, HELD_LEAVE } Doing;
static struct { char id[256]; Doing doing[8]; int count; char out[160]; Peek *peek; const Chat *chat; float low, high, wide; } held;   // low: the row; high, wide: once it is open
static const char *held_space(const Space **parent) {
  *parent = space_of(held.id);
  return *parent ? (*parent)->id : NULL;
}

static const char *const tells[] = {"Default", "All messages", "Mentions only", "Mute"};
static AzChoice tell_choice(int i) {
  const Chat *r = room(held.id);
  bool on = r && (int)r->tells == i;
  return (AzChoice){.icon = on ? AZ_CHECK : (AzIcon)AZ_NONE, .title = tells[i], .ticked = on};
}
static void told(int i) {
  room_tell(held.id, (Tells)i);
  az_felt(AZ_TICK);
}
static int editable_at(int i, const Space **out) {            // the i-th space chats can be put in; below 0: how many there are
  const Space *const *all;
  int k = 0;
  for (int j = 0, n = spaces(&all); j < n; j++)
    if (all[j]->editable && k++ == i) return *out = all[j], 1;
  return i < 0 ? k : 0;
}
static AzChoice space_choice(int i) {
  const Space *s = NULL, *parent;
  if (!editable_at(i, &s)) return (AzChoice){.icon = (AzIcon)AZ_NONE, .title = ""};
  const char *in = held_space(&parent);
  bool on = in && !strcmp(in, s->id);
  return (AzChoice){.icon = on ? AZ_CHECK : (AzIcon)AZ_NONE, .title = s->name, .ticked = on};
}
static void moved_to(int i) {
  const Space *s = NULL, *parent;
  if (!editable_at(i, &s)) return;
  const char *in = held_space(&parent);
  if (!in || strcmp(in, s->id)) room_to_space(held.id, s->id);
}
static AzChoice doing_choice(const Chat *r, Doing what, const char *out) {
  switch (what) {
  case HELD_READ: return is_unread(room_badge(r)) ? (AzChoice){.icon = AZ_MAIL_OPEN, .title = "Mark as read"} : (AzChoice){.icon = AZ_MAIL, .title = "Mark as unread"};
  case HELD_PIN: return (AzChoice){.icon = r->favourite ? AZ_PIN_OFF : AZ_PINS, .title = r->favourite ? "Unpin" : "Pin"};
  case HELD_LOW: return (AzChoice){.icon = r->low ? AZ_CHECK : AZ_ARROW_DOWN_TO_LINE, .title = "Low priority", .ticked = r->low};
  case HELD_TELL: return (AzChoice){.icon = AZ_BELL, .title = "Notifications"};
  case HELD_MOVE: return (AzChoice){.icon = AZ_FOLDER_INPUT, .title = "Move to space"};
  case HELD_OUT: return (AzChoice){.icon = AZ_FOLDER_MINUS, .title = out};
  case HELD_LEAVE: break;
  }
  return (AzChoice){.icon = AZ_LOG_OUT, .title = "Leave", .red = true};
}
static AzChoice held_choice(void *of, int i) {
  const Chat *r = room(held.id);
  return doing_choice(r ? r : held.chat, held.doing[i], held.out);
}
static int held_group(void *of, int i) { return held.doing[i] == HELD_LEAVE ? 2 : held.doing[i] >= HELD_TELL; }
static void held_did(void *of, int i) {
  if (i < 0 || i >= held.count) return;
  const Chat *r = room(held.id);
  const Space *parent;
  if (!r) return;
  switch (held.doing[i]) {
  case HELD_READ: is_unread(room_badge(r)) ? room_read(held.id) : room_unread(held.id); break;
  case HELD_PIN: room_favourite(held.id, !r->favourite), az_felt(AZ_TICK); break;
  case HELD_LOW: room_low(held.id, !r->low), az_felt(AZ_TICK); break;
  case HELD_TELL: open_choices(&(AzChoices){.title = "Notifications", .detail = r->name, .count = COUNT(tells), .at = tell_choice, .did = told}); break;
  case HELD_MOVE: open_choices(&(AzChoices){.title = "Move to space", .detail = r->name, .count = editable_at(-1, NULL), .at = space_choice, .did = moved_to}); break;
  case HELD_OUT:
    if (held_space(&parent)) room_from_space(held.id, parent->id);
    break;
  case HELD_LEAVE: ask_leave(held.id, NULL, NULL); break;
  }
}
// The row opens into a look at its chat, and closes into the row again.
static void held_draw(void *of, Rect r, float a) {
  const Chat *now = room(held.id);
  float k = held.high > held.low ? clampf((r.h - held.low) / (held.high - held.low), 0, 1) : 0, round = mixf(minf(held.low / 2, 38), CORNER, k), row = 1 - ease(k, 0, .4f);
  az_fill(r, round, fade(theme.main, a));
  if (held.peek && k > .02f) peek_draw(held.peek, (Rect){r.x, r.y, minf(r.w, held.wide), r.h}, a * ease(k, 0, .5f));
  if (row < .01f) return;
  Rect at = {r.x, r.y, r.w, held.low};
  az_fill(r, round, fade(mix(theme.main, 1 - k, theme.raised), row * a));
  mirror_wide = W;
  draw_chat(now ? now : held.chat, NULL, flip(at), row * a, 0, 0);
}
static bool held_where(void *of, Rect *r) {                   // it may have moved since: read, pinned, or something was said there
  if (finds()) return false;
  for (int i = 0; i < list.count; i++)
    if (list.rows[i].kind == ROW_CHAT && !strcmp(list.rows[i].chat->id, held.id)) {
      *r = (Rect){SIDE, list_top() + list.rows[i].y - scroll.at, W - 2 * SIDE, list.rows[i].high};
      return r->y + r->h > list_top() && r->y < H;
    }
  return false;
}
static void held_enter(void *of) { opens(held.id, NULL); }
static void held_gone(void *of) {
  peek_free(held.peek);
  aza_snap_drop(held.chat);
  held.peek = NULL;
  held.chat = NULL;                                           // the id stays: a list of choices may still ask about it
}
static int doings(const Chat *r, Doing all[8], const Space **out) {   // out: what HELD_OUT takes it from
  int n = 0;
  all[n++] = HELD_READ, all[n++] = HELD_PIN, all[n++] = HELD_LOW, all[n++] = HELD_TELL;
  if (editable_at(-1, NULL)) all[n++] = HELD_MOVE;
  *out = space_of(r->id);
  if (*out && (*out)->editable) all[n++] = HELD_OUT;
  all[n++] = HELD_LEAVE;
  return n;
}
static bool hold_chat(const Chat *r, Rect from) {
  if (held.chat) return false;
  az_copy_text(held.id, sizeof held.id, r->id);
  held.chat = aza_snap_hold(r);
  const Space *parent;
  held.count = doings(r, held.doing, &parent);
  if (parent) snprintf(held.out, sizeof held.out, "Remove from %.120s", parent->name);
  held.peek = peek_new(r->id);
  Rect all;                                                   // what was touched may be cut by the edge of the list
  if (held_where(NULL, &all)) from = all;
  held.low = from.h;
  held.high = clampf(H - safe_top - foot_at - held.count * (sized(20) + 24) - 72, from.h, 352);   // all of the choices are to be seen under it
  if (held.high < 160) held.high = from.h;
  held.wide = held.high > from.h ? from.w - 16 : from.w;
  if (az_typing_is(FIELD)) az_type_end();
  az_lift(&(AzLift){.from = from, .round = AZ_ROUND(CORNER), .draw = held_draw, .size = {held.wide, held.high}, .at = held_choice, .count = held.count, .group = held_group, .did = held_did, .gone = held_gone,
                    .where = held_where, .tapped = held_enter, .right = text_right}, NULL);
  return true;
}

// ---- a space that is held: what can be done with it, or it is carried

typedef enum { SP_SHOW, SP_ADD, SP_READ } SpaceDoing;
static char space_held[256];
static SpaceDoing space_doing[4];
static int space_doings(const Space *s, SpaceDoing out[4]) {
  int n = 0, mentions, chats;
  space_badge(s, &mentions, &chats);
  out[n++] = SP_SHOW;
  if (s->editable) out[n++] = SP_ADD;
  if (mentions || chats) out[n++] = SP_READ;
  return n;
}
static AzChoice space_choice_of(const char *id, SpaceDoing what) {
  bool on = at_space() && !strcmp(at_space(), id);
  switch (what) {
  case SP_SHOW: return (AzChoice){.icon = on ? AZ_LAYERS : AZ_LAYERS_2, .title = on ? "Show every chat" : "Show its chats"};
  case SP_ADD: return (AzChoice){.icon = AZ_LIST_PLUS, .title = "Add existing room"};
  case SP_READ: break;
  }
  return (AzChoice){.icon = AZ_MAIL_OPEN, .title = "Mark all as read"};
}
static AzChoice space_does(int i) { return space_choice_of(space_held, space_doing[i]); }
static void space_did(int i) {
  Section all[4];
  switch (space_doing[i]) {
  case SP_SHOW: go_space(at_space() && !strcmp(at_space(), space_held) ? NULL : space_held); break;
  case SP_ADD: open_add_to_space(space_held); break;
  case SP_READ: {
    char *ids[256];
    int n = 0;
    for (int k = 0, sections = rooms_sections(space_held, all); k < sections; k++)
      for (int j = 0; j < all[k].count && n < COUNT(ids); j++)
        if (all[k].group != GROUP_INVITES && is_unread(room_badge(all[k].rooms[j]))) ids[n++] = strdup(all[k].rooms[j]->id);
    for (int k = 0; k < n; k++) room_read(ids[k]), free(ids[k]);   // each makes another list
    az_felt(AZ_DONE);
    break;
  }
  }
}
static bool hold_space(const Space *s) {
  if (!s) return false;
  az_copy_text(space_held, sizeof space_held, s->id);
  int n = space_doings(s, space_doing);
  open_choices(&(AzChoices){.title = s->name, .detail = "Space", .count = n, .at = space_does, .did = space_did});
  return true;
}
// The strip lies on its side: a row that is carried knows only up and down.
static void carries(const AzHand *h) {
  AzHand on_side = *h;
  on_side.x0 = h->y0, on_side.y0 = h->x0, on_side.x = h->y, on_side.y = h->x, on_side.dx = h->dy, on_side.dy = h->dx;
  on_side.speed = (Vec2){h->speed.y, h->speed.x};
  if (text_right) on_side.y0 = W - on_side.y0, on_side.y = W - on_side.y, on_side.dy = -on_side.dy, on_side.speed.y = -on_side.speed.y;
  const Space *const *all;
  int n = spaces_top(&all);
  az_carry_hand(&carry, &on_side, h->on.n, n, space_key(h->on.n), STEP, text_right ? NULL : &strip);
  bool rested = hypotf(h->x - h->x0, h->y - h->y0) < 8;
  if (az_carry_done(&carry, &on_side)) {
    const Space *it = space_at(carry.n);
    int before = carry.to > carry.n ? carry.to + 1 : carry.to;
    if (it) {
      char *id = strdup(it->id), *next = before < n ? strdup(all[before]->id) : NULL;
      space_move(id, next);
      free(id), free(next);
    }
    az_felt(AZ_TICK);
  } else if (h->phase == AZ_UP && rested) hold_space(space_at(h->on.n));
}

// ==== touch ========================================================================================

static const Chat *row_chat(int n) { return finds() ? n >= 0 && n < fits.count ? fits.is[n] : NULL : chat_at(n); }

typedef struct { char *id; bool join, space; } Answering;
static void answered_invite(void *of, const char *problem, const AzaJson *answer) {
  Answering *a = of;
  for (int i = 0; i < joining.count; i++)
    if (!strcmp(joining.id[i], a->id)) memmove(joining.id + i, joining.id + i + 1, (size_t)(--joining.count - i) * sizeof *joining.id);
  if (problem) say_problem(problem);
  else {
    az_felt(a->join ? AZ_DONE : AZ_TICK);
    if (a->join && a->space) go_space(a->id);                 // a space has no chat of its own: its chats are shown
  }
  free(a->id);
  free(a);
  az_wake();
}
static void answer_invite(const Chat *r, bool join) {
  if (!r || is_joining(r->id) || joining.count == COUNT(joining.id)) return;
  az_copy_text(joining.id[joining.count++], sizeof *joining.id, r->id);
  Answering *a = AZA_NEW(Answering);
  *a = (Answering){strdup(r->id), join, r->space};
  (join ? room_join : room_leave)(a->id, answered_invite, a);
}

static void act(AzHot h, float x, float y) {
  if (h.what >= RS_FIELD) return roomsearch_act(h);
  if (h.what >= PK_BAR) return pick_act(h);
  if (h.what >= NC_BAR) return newchat_act(h);
  const Hit *hit;
  const Space *s;
  switch (h.what) {
  case CH_ROW:
    if (row_chat(h.n)) opens(row_chat(h.n)->id, NULL);
    break;
  case CH_HIT:
    if ((hit = hit_at(h.n))) opens(hit->room, hit->event);
    break;
  case CH_ALL: go_space(NULL), az_felt(AZ_TICK); break;
  case CH_SPACE:
    if (!(s = space_at(h.n))) break;
    go_space(at_space() && !strcmp(at_space(), s->id) ? NULL : s->id);
    az_felt(AZ_TICK);
    break;
  case CH_ME: open_settings(NULL); break;
  case CH_FIELD: az_type_as(FIELD, query, false, AZ_FIELD_SEARCH); break;
  case CH_ENDS: ends_search(); break;
  case CH_NEW: case CH_START: open_new_chat(); break;
  case CH_VERIFY: open_recovery(); break;
  case CH_JOIN: answer_invite(chat_at(h.n), true); break;
  case CH_DECLINE: answer_invite(chat_at(h.n), false); break;
  case CH_EVERY:
    go_space(NULL);
    az_felt(AZ_TICK);
    if (finds()) asked_anew();
    break;
  case CH_MORE: every = true; break;
  case CH_AGAIN: search_more(search); break;
  case CH_ADD:
    if (at_space()) open_add_to_space(at_space());
    break;
  case CH_SIFT: sifter_act(&sifter, h.n); break;
  }
}
bool chats_seeks(void) { return about_to_search(); }
void chats_seek_ends(void) { ends_search(); }
void chats_seek(void) { az_type_as(FIELD, query, false, AZ_FIELD_SEARCH), az_wake(); }
void chats_step(int by) {
  int at = -1, to = -1;
  for (int i = 0; at_chat() && i < list.count && at < 0; i++)
    if (list.rows[i].kind == ROW_CHAT && !strcmp(list.rows[i].chat->id, at_chat())) at = i;
  for (int i = at < 0 ? (by > 0 ? 0 : list.count - 1) : at + by; i >= 0 && i < list.count && to < 0; i += by)
    if (list.rows[i].kind == ROW_CHAT) to = i;
  if (to < 0) return;
  az_scroll_show(&scroll, list.rows[to].y - list.rows[to].high, list.rows[to].y + 2 * list.rows[to].high);
  go_chat(list.rows[to].chat->id, NULL);
}
static bool hold(AzHot h) {
  if (h.what == CH_SPACE) return hold_space(space_at(h.n));
  const Chat *r = h.what == CH_ROW ? row_chat(h.n) : NULL;
  return r && hold_chat(r, h.r);
}
static uint64_t which(int what, int n) {
  if (what >= RS_FIELD) return roomsearch_which(what, n);
  if (what >= PK_BAR) return pick_which(what, n);
  if (what >= NC_BAR) return newchat_which(what, n);
  if (what == CH_SPACE) return space_key(n);
  if (what == CH_HIT) return hit_at(n) ? key_of(hit_at(n)->event) : 0;
  if (what == CH_ROW || what == CH_JOIN || what == CH_DECLINE) return row_chat(n) ? key_of(row_chat(n)->id) : 0;
  return 0;
}
static void mutes(const Chat *r, const char *id) { room_tell(id, r->tells == TELLS_NOTHING ? TELLS_DEFAULT : TELLS_NOTHING); }
static void swipes(const AzHand *h) {
  int n = h->on.n;
  az_swipe_hand(&swipe, h, which(CH_ROW, n), true, true);
  int way = az_swiped(&swipe, h);
  const Chat *r = way ? row_chat(n) : NULL;
  if (!r) return;
  const Chat *now = room(r->id);
  if (now) r = now;
  char *id = strdup(r->id);
  if (way > 0) is_unread(room_badge(r)) ? room_read(id) : room_unread(id);
  else mutes(r, id);
  free(id);
}
// The same for whoever hears it: what a swipe does, and what holding it offers. The first of those is a swipe's too; Mute, the other way, comes after it.
static const Chat *offered(int what, int n) {
  const Chat *r = what != CH_ROW || held.chat || (!finds() && (n < 0 || n >= list.count || list.rows[n].kind != ROW_CHAT)) ? NULL : row_chat(n), *now = r ? room(r->id) : NULL;
  return now ? now : r;
}
static int actions(int what, int n, const char **names, int most) {
  const Space *s = what == CH_SPACE ? space_at(n) : NULL;
  if (s) {
    SpaceDoing does[4];
    int k = 0;
    for (int count = space_doings(s, does); k < count && k < most; k++) names[k] = space_choice_of(s->id, does[k]).title;
    return k;
  }
  const Chat *r = offered(what, n);
  Doing all[8];
  const Space *out;
  if (!r || most < COUNT(all) + 1) return 0;
  int k = 0;
  for (int i = 0, count = doings(r, all, &out); i < count; i++) {
    AzChoice c = doing_choice(r, all[i], out ? say("Remove from %.120s", out->name) : "");
    names[k++] = c.ticked ? say("%s, Selected", c.title) : c.title;
    if (!i) names[k++] = r->tells == TELLS_NOTHING ? "Unmute" : "Mute";
  }
  return k;
}
static void acted(int what, int n, int i) {
  const Space *s = what == CH_SPACE ? space_at(n) : NULL;
  if (s) {
    az_copy_text(space_held, sizeof space_held, s->id);
    if (i >= 0 && i < space_doings(s, space_doing)) space_did(i);
    return;
  }
  const Chat *r = offered(what, n);
  const Space *out;
  if (!r || i < 0) return;
  az_copy_text(held.id, sizeof held.id, r->id);               // what opens a list of choices asks about it later
  if (i == 1) return mutes(r, held.id);
  held.count = doings(r, held.doing, &out);
  held_did(NULL, i ? i - 1 : 0);
}
static AzGrab grab(const AzHand *h) {
  if (h->on.what == CH_SPACE && (h->way == AZ_LIFTS || h->way == AZ_CARRIED)) return carries;
  if (h->on.what != CH_ROW || !row_chat(h->on.n) || (!finds() && list.rows[h->on.n].kind != ROW_CHAT)) return NULL;
  return h->way == AZ_LEFTWARD || h->way == AZ_RIGHTWARD ? swipes : NULL;
}

// The search opens with the keyboard, on the same spring from the same moment on, and not before it. Where none comes, one with keys is there: known after the first time.
static bool awaits_keys(void) {
#ifdef __wasm__
  return false;
#else
  static double since;
  static bool none;
  double now = az_time();
  if (az_keyboard() > 0) return none = false, since = 0, false;
  if (none) return false;
  if (!since || now - since > 1) since = now;
  if (now - since < .5) return true;
  return none = true, since = 0, false;
#endif
}

static bool step(float dt, double now) {
  bool moving = false;
  static bool warmed;
  if (!warmed && rooms_loaded()) warmed = true, talk_warm();
  if (warmed && !rooms_loaded()) warmed = false;
  // Going into a chat ends the writing. The spaces would unfold and push the list down beside the chat that comes: that waits until nobody sees it.
  bool seeks = about_to_search(), goes = !seeks && seek.to > 0 && at_chat() && !ui_beside();
  if ((!goes || !drawn) && !(seeks && !seek.to && (moving |= awaits_keys()))) {
    seek.to = seeks;
    verify.to = asks_to_verify() && !seeks;
    if (goes) seek = (Spring){}, verify.at = verify.to, verify.speed = 0;
  }
  drawn = false;
  moving |= az_moves(&seek, dt, AZ_FEEL_QUICK);
  moving |= az_moves(&verify, dt, AZ_FEEL_QUICK);
  shown.to = laid.any;
  moving |= az_moves(&shown, dt, AZ_FEEL_QUICK);
  syncs.to = you()->syncing, away.to = you()->offline && !you()->syncing;
  moving |= az_moves(&syncs, dt, AZ_FEEL_QUICK);
  moving |= az_moves(&away, dt, AZ_FEEL_QUICK);
  moving |= az_swipe_step(&swipe, dt, swipe.what ? which(CH_ROW, swipe.n) : 0);
  const Space *const *all;
  moving |= az_carry_step(&carry, dt, spaces_top(&all), space_key, text_right ? NULL : &strip, 0, W - MARGIN - 48);
  static bool ringed;                                         // where it is at first it hasn't come from anywhere
  if (!ringed) ringed = true, ring_at.at = ring_at.to;
  moving |= az_moves(&ring_at, dt, AZ_FEEL_LIVELY);
  moving |= az_moves(&ring_in, dt, AZ_FEEL_QUICK);
  if (sweeps.at || sweeps.speed) moving |= az_moves(&sweeps, dt, AZ_FEEL_ROW);
  if (rows_move) {
    rows_move = false;
    for (int i = 0; i < list.count; i++) {
      if (list.rows[i].off.at || list.rows[i].off.speed) rows_move |= az_moves(&list.rows[i].off, dt, AZ_FEEL_ROW);
      if (list.rows[i].in.at != 1) rows_move |= az_moves(&list.rows[i].in, dt, AZ_FEEL_QUICK);
    }
    for (int i = 0; i < COUNT(ghosts); i++) {
      if (!ghosts[i].row.chat) continue;
      if (az_moves(&ghosts[i].out, dt, AZ_FEEL_TOUCH)) rows_move = true;
      else aza_snap_drop(ghosts[i].row.chat), ghosts[i] = (Ghost){};
    }
    moving |= rows_move;
  }
  if (held.peek) moving |= peek_step(held.peek, dt);
  return moving;
}
static bool page_step(void *of, float dt) { return false; }   // all of it moves in `step`, also while something lies over it

static void account_ended(void) {
  for (int i = 0; i < list.count; i++) aza_snap_drop(list.rows[i].chat);
  for (int i = 0; i < COUNT(ghosts); i++) aza_snap_drop(ghosts[i].row.chat), ghosts[i] = (Ghost){};
  for (int i = 0; i < fits.count; i++) aza_snap_drop(fits.is[i]);
  list.count = fits.count = joining.count = 0;
  *fits.words = *query = 0;
  laid = (typeof(laid)){};
  shown = (Spring){};
  swipe = (AzSwipe){};
  carry = (AzCarry){};
  sifter_clear(&sifter);
  az_scroll_reset(&scroll);
  az_scroll_reset(&results);
  az_scroll_reset(&strip);
  if (az_lifted()) az_lift_back();
}

AzPage chats_page(void) { return (AzPage){.name = "Chats", .draw = draw, .step = page_step}; }
void chats_start(void) {
  sifter.changed = sifted;
  ui_part(&(Part){.from = IN_CHATS, .act = act, .hold = hold, .grab = grab, .which = which, .step = step, .actions = actions, .acted = acted});
  ui_typed(FIELD, typed);
  when_ended(account_ended);
  newchat_start(), pick_start(), roomsearch_start();
}
