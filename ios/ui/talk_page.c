// A conversation: long.h's list over the chat's pages, with what floats over it. Where it stands, what a touch of it does, what has been read.
#include "talk_page.h"
#include "bars.h"
#include "voice.h"
#include "task.h"
#include <stdlib.h>

enum { ROWS = 2048, HASHED = 4096, PAGES = 16, LEFT = 32, SOON = 16, GLIDES = 64, BATCH = 16, MANY = 256, SEEN = 128, WANTS = 64 };
static const float TOP = 8, FOOT = 8;                         // clear of the bars at its ends
static const float REPLIES = 55, LANE = 64;                   // points a message is pulled to answer it; the room its sign has
static const float EDGE = 32, TIMES = 64;                                // how far the page is pulled aside for them
static const float FLIES = .64f, LANDS = .05f;                // a message on its way out of the field; and until its bubble is there
static const float FLASHES = 1.5f, TWICE = .30f;
static const double WAITS = 16;                               // for a message that is still on its way to a new phone

typedef struct TalkPage TalkPage;
// A line laid out. Its place in `rows` is the number it is touched by, for as long as it is kept.
typedef struct {
  uint64_t key, talk;
  const Line *line;
  Bubble *bubble;
  BubbleLook look;
  Rect at;                                                    // where it was drawn last
  TalkPage *on;
  int64_t page;
  uint32_t used;
  int next;                                                   // of the same hash, + 1
  const Line *newer;                                          // what it is by now, being laid out on the other thread; until then it is shown as it was
} Row;
static Row rows[ROWS];
static int heads[HASHED], clock_;
static uint32_t frame;
static double framed;

typedef struct { uint64_t key; bool mention; } New;
struct TalkPage {
  Talk *talk;
  char *room, *root;
  uint64_t id;
  AzLong *list;
  BubbleLook look;
  char named[32];
  int refs;
  bool gone, peek, dm;
  float x, w, h, head, foot, cover;                              // foot: with the keyboard, which covered `cover` then
  bool opened, looked, current, covered, looks_at, grows;
  double opened_at;
  // where it goes
  char *jump, *lit, *shown;                                   // still to be found; lit up; seen though it would be left out
  double jump_since, lit_since;
  AzSpot back;                                                // where you were before you followed something
  bool has_back, at_end;
  // what came
  uint64_t newest;
  const Line **live;                                          // of what is live, all that the list has: a long message that comes is laid out first, and what comes after it waits
  int live_count;
  int64_t remade[8];                                          // pages with a row that has been laid out anew since
  int remade_count;
  bool jumps, quietly;                                        // it goes elsewhere: this frame may take what it needs. quietly: how what waits came
  uint64_t at_once;                                           // yours, sent just now: it stands there in the next frame, however long it is
  uint64_t draft;                                             // the long text that is being written, laid out as it is typed
  New *fresh;
  int fresh_count, fresh_room;
  uint64_t from_new;                                          // everything after this line counts as new, if it isn't seen as it opens
  // what is done with it
  AzHot touch;
  AzSwipe swipe;
  Spring times;                                               // how far all of it is pulled aside to see when each was said, in points
  Spring down, bar, chooses;
  double tapped;
  Vec2 tapped_at;
  uint64_t tapped_key;
  int64_t day;
  struct { uint64_t key; double since; Rect from; } flight;
  struct { int64_t page; int row; Rect r; float alpha; } floats;
  uint64_t words;                                             // the row whose letters are chosen among
  AzRich *rich;
  bool choosing, slide_on;                                    // several
  const Line *chosen[MANY];
  int chosen_count;
  uint64_t slid;
  Search *found;
  int found_at;
  bool can_pin;
  // laid out ahead (the thread below)
  int64_t near_from, near_to, laid[64], measured;
  int laid_count;
  bool rests, all_measured;
};
static TalkPage *open_[PAGES];
static struct { uint64_t talk, newest; AzSpot spot; } left_[LEFT];
static int left_next;
static struct { char *room; Search *s; int at; } handed;      // a search for a chat that isn't open yet
static AzaSignal *work, *soon;                                // for the thread that lays all pages out, and the one whose work is waited for

static bool alive(const TalkPage *p) {
  for (int i = 0; i < PAGES; i++)
    if (open_[i] == p) return p && !p->gone;
  return false;
}
static int place_of(const TalkPage *p) {
  for (int i = 0; i < PAGES; i++)
    if (open_[i] == p) return i;
  return 0;
}
static bool says(const Line *l) { return l->kind != LINE_TYPING; }
static bool replies_right(void) { return prefs.reply_rightwards != text_right; }   // the pref is said for a page read from the left
static bool same_text(const char *a, const char *b) { return a == b || (a && b && !strcmp(a, b)); }
static void put_text(char **to, const char *s) {
  char *was = *to;
  *to = s ? strdup(s) : NULL;
  free(was);
}

// ==== lines laid out ===============================================================================

static uint32_t hash_of(uint64_t talk, uint64_t key) { return (uint32_t)((key ^ talk * 0x9e3779b97f4a7c15u) * 0xff51afd7ed558ccdu >> 40) & (HASHED - 1); }
// What has just come grows out of its tail; a reaction that is new swells for a moment.
static struct { uint64_t key; double at; } born[32];
static int born_n;
static void is_born(uint64_t key) { born[born_n++ % 32] = (typeof(*born)){key, az_time()}; }
static float age_of(uint64_t key) {                           // in seconds; a long time if it was there before
  for (int i = 0; i < 32; i++)
    if (born[i].key == key) return (float)(az_time() - born[i].at);
  return 1e3f;
}
static int find_row(uint64_t talk, uint64_t key) {
  for (int i = heads[hash_of(talk, key)]; i; i = rows[i - 1].next)
    if (rows[i - 1].key == key && rows[i - 1].talk == talk) return i - 1;
  return -1;
}
static void empty_row(Row *r) {
  if (!r->line) return;
  int *at = heads + hash_of(r->talk, r->key), me = (int)(r - rows) + 1;
  while (*at && *at != me) at = &rows[*at - 1].next;
  if (*at) *at = r->next;
  bubble_drop(r->bubble);
  aza_snap_drop(r->line), aza_snap_drop(r->newer);
  *r = (Row){};
}
static bool looks_same(BubbleLook a, BubbleLook b) { return a.rows == b.rows && a.width == b.width && a.text == b.text && a.right == b.right; }
static bool fits(const Row *r, const Line *l, BubbleLook k) { return looks_same(r->look, k) && (r->line == l || line_same(r->line, l)); }
// More words than are laid out while a frame is drawn: it can take several frames' time, in writing whose words the system has to set one by one.
static bool is_long(const Line *l) {
  const Message *m = l->kind == LINE_MESSAGE && l->item ? &l->item->m : NULL;
  return m && ((m->text && strnlen(m->text, WORDS_AT_ONCE + 1) > WORDS_AT_ONCE) || (m->html && strnlen(m->html, WORDS_AT_ONCE + 1) > WORDS_AT_ONCE));
}
static struct { TalkPage *p; int64_t page; const Line *line; } wants[WANTS];   // long ones nothing is there of yet, the first asked for first
static int want_count;
static void wants_line(TalkPage *p, int64_t page, const Line *l) {
  for (int i = 0; i < want_count; i++)
    if (wants[i].p == p && wants[i].line->key == l->key) {
      if (wants[i].line != l) aza_snap_drop(wants[i].line), wants[i].line = aza_snap_hold(l);
      return;
    }
  if (want_count == WANTS) return;                            // it is asked for again
  wants[want_count++] = (typeof(*wants)){p, page, aza_snap_hold(l)};
  aza_raise(soon);
}
// `made`: a bubble that was laid out elsewhere already, or NULL.
static Row *row_of(TalkPage *p, int64_t page, const Line *l, Bubble *made) {
  int i = find_row(p->id, l->key);
  Row *r = i < 0 ? NULL : rows + i;
  if (r && !made && !fits(r, l, p->look) && looks_same(r->look, p->look) && is_long(l)) {   // as it was, for the few frames until it is what it became
    if (r->newer != l) aza_snap_drop(r->newer), r->newer = aza_snap_hold(l);
    r->on = p, r->page = page, r->used = frame;
    wants_line(p, page, l);
    return r;
  }
  if (r && fits(r, l, p->look)) {
    if (r->line != l) aza_snap_drop(r->line), r->line = aza_snap_hold(l);
    if (made) bubble_drop(made);
  } else {
    if (!made) made = bubble_new(l, p->look);
    if (!r) {
      for (int k = 0; k < ROWS * 2; k++) {                    // the first that wasn't wanted lately
        r = rows + (clock_++ & (ROWS - 1));
        if (!r->line || r->used + (k < ROWS ? 64 : 2) < frame) break;
      }
      empty_row(r);
      int *head = heads + hash_of(p->id, l->key);
      *r = (Row){.key = l->key, .talk = p->id, .next = *head};
      *head = (int)(r - rows) + 1;
    } else bubble_news(r->bubble, made), bubble_drop(r->bubble), aza_snap_drop(r->line);
    r->line = aza_snap_hold(l), r->bubble = made, r->look = p->look;
  }
  if (r->newer && (r->newer == l || line_same(r->newer, l))) aza_snap_drop(r->newer), r->newer = NULL;
  r->on = p, r->page = page, r->used = frame;
  return r;
}
static Row *touched(int n) { return n >= 0 && n < ROWS && rows[n].line && alive(rows[n].on) ? rows + n : NULL; }

// ==== the list asks ================================================================================

static int its_pages(void *of) { return talk_pages(((TalkPage *)of)->talk); }
static int64_t its_page(void *of, int i) { return talk_page(((TalkPage *)of)->talk, i); }
static const Line *const *lines_of(TalkPage *p, int64_t page, int *n) { return page == LIVE ? *n = p->live_count, p->live : talk_lines(p->talk, page, n); }
static const Line *line_at(TalkPage *p, int64_t page, int row) {
  int n;
  const Line *const *l = lines_of(p, page, &n);
  return row >= 0 && row < n ? l[row] : NULL;
}
static void all_changed(TalkPage *p, bool quiet) {
  AzSeen seen[SEEN];
  int64_t told = -1;
  az_long_pages(p->list);
  for (int k = 0, all = az_long_seen(p->list, seen, SEEN); k < all; k++)
    if (seen[k].page != told && seen[k].page != LIVE) az_long_changed(p->list, told = seen[k].page, true);
  az_long_changed(p->list, LIVE, quiet);
}
static void looks_now(TalkPage *p, float w) {
  BubbleLook k = {.rows = looks.rows, .width = w, .text = text_scale, .right = text_right};
  if (looks_same(k, p->look)) return;
  p->look = k;
  bubble_look_name(k, p->named);
  p->laid_count = 0, p->measured = LIVE, p->all_measured = false;
}
static void row_remade(TalkPage *p, int64_t page) {           // the list asks again how high its rows are
  for (int i = 0; i < p->remade_count; i++)
    if (p->remade[i] == page || p->remade[i] < 0) return;
  if (p->remade_count == sizeof p->remade / sizeof *p->remade) p->remade_count = 0, page = -1;   // all of them
  p->remade[p->remade_count++] = page;
}
static float its_tall(void *of, int64_t page, float w) {
  TalkPage *p = of;
  if (page == LIVE) {
    int n;
    return lines_of(p, page, &n), n * 56.f;
  }
  PageTall t = talk_page_tall(p->talk, page, p->named);
  return t.known ? t.tall : bubble_guess(&t, p->look, p->dm);
}
static void looks_new(TalkPage *p, float w) {                 // another width, text size or look. Where it stands is a row and how far into it: that stays
  BubbleLook was = p->look;
  looks_now(p, w);
  if (!was.width || looks_same(was, p->look)) return;
  for (int i = talk_pages(p->talk); i--;) {
    int64_t page = talk_page(p->talk, i);
    if (page != LIVE) az_long_known(p->list, page, its_tall(p, page, w));
  }
  all_changed(p, true);
}
static int its_rows(void *of, int64_t page) {
  int n;
  return lines_of(of, page, &n), n;
}
static uint64_t its_key(void *of, int64_t page, int row) {
  const Line *l = line_at(of, page, row);
  return l ? l->key : 0;
}
static float long_guess(const Line *l, BubbleLook k) {
  const char *s = l->item->m.text ? l->item->m.text : "";
  size_t n = strnlen(s, WORDS_SHOWN), letters = 0;
  for (size_t i = 0; i < n; i++) letters += (s[i] & 0xc0) != 0x80;
  float em = 17 * k.text;
  return ceilf(letters * .5f * em / maxf(k.width - 125, 80)) * em * 1.22f + 32;
}
static float its_high(void *of, int64_t page, int row, float w) {
  TalkPage *p = of;
  const Line *l = line_at(p, page, row);
  if (!l) return 0;
  // A long one that is further on is guessed until the other thread has it: it isn't seen yet, and nothing that is moves by it.
  if (!p->jumps && p->looked && l->key != p->at_once && find_row(p->id, l->key) < 0 && is_long(l)) return wants_line(p, page, l), long_guess(l, p->look);
  return bubble_high(row_of(p, page, l, NULL)->bubble);
}
static void its_near(void *of, int64_t from, int64_t to) {
  TalkPage *p = of;
  if (p->near_from == from && p->near_to == to) return;
  p->near_from = from, p->near_to = to;
  talk_near(p->talk, from, to);
  aza_raise(soon);
}
static int64_t time_at(TalkPage *p, int64_t page, int row) {  // of a day's line or a notice: of what comes after it
  int n;
  const Line *const *l = lines_of(p, page, &n);
  for (int i = maxf(row, 0); i < n; i++)
    if (l[i]->item) return l[i]->item->at;
  for (int i = n; i--;)
    if (l[i]->item) return l[i]->item->at;
  return page == LIVE ? aza_now_ms() : talk_page_time(p->talk, page);
}
static void its_measured(void *of, int64_t page, float tall, float w) {
  TalkPage *p = of;
  if (page != LIVE && w == p->look.width && !p->peek) talk_measured(p->talk, page, tall, p->named);
}
static const char *its_mark(void *of, int64_t page, int row) {
  int64_t at = time_at(of, page, row);
  return at > 0 ? month_of(at) : NULL;                        // not known yet
}

static int chosen_at(const TalkPage *p, uint64_t key) {
  for (int i = 0; i < p->chosen_count; i++)
    if (p->chosen[i]->key == key) return i;
  return -1;
}
static bool can_choose(const Line *l) { return l->kind == LINE_MESSAGE && l->item->m.event && l->item->m.said != SAID_DELETED; }

static void chooses_words(TalkPage *p, Row *q, float x, float y) {
  Vec2 at = {};
  AzRich *r = p->words && q->key == p->words ? bubble_words(q->bubble, &at) : NULL;
  if (!r) return;
  if (p->rich != r) {                                         // it begins, or it was laid out anew
    if (p->rich) az_choose_end(), az_rich_drop(p->rich);
    p->rich = az_rich_hold(r);
    az_choose(r, x + at.x, y + at.y, 0, (int)strlen(az_rich_text(r)));
  } else if (!az_chooses(r)) az_rich_drop(p->rich), p->rich = NULL, p->words = 0;   // the hand is done with it
  else az_choose_at(r, x + at.x, y + at.y);
}
static void its_floats(void *of, int64_t page, int row, Rect r, float alpha) { ((TalkPage *)of)->floats = (typeof(((TalkPage *)of)->floats)){page, row, r, alpha}; }
// The day of what is at the top, while it moves. Touched, it opens a calendar: also while the list goes on, so it is drawn after the list and not by it.
static void draws_day(TalkPage *p) {
  int64_t page = p->floats.page;
  int row = p->floats.row;
  Rect r = p->floats.r;
  float alpha = p->floats.alpha;
  p->floats.alpha = 0;
  AzSeen seen[SEEN];
  float y = p->head + 6;
  for (int i = 0, n = az_long_seen(p->list, seen, SEEN); i < n && seen[i].r.y < y + 44; i++) {
    const Line *l = line_at(p, seen[i].page, seen[i].row);
    if (l && l->kind == LINE_DAY && seen[i].r.y + seen[i].r.h > y) alpha *= clampf((seen[i].r.y - y - 8) / 28, 0, 1);   // it says so itself
  }
  if (alpha < .01f || p->peek) return;
  p->day = time_at(p, page, row);
  const char *s = day_of(p->day);
  int n = place_of(p);
  TextStyle style = {.size = sized(12.5f), .weight = 600, .color = fade(theme.muted, alpha), .flags = TEXT_CENTER};
  float wide = az_text_width(s, style) + 24, high = style.size + 15.5f;
  Rect at = {r.x + (r.w - wide) / 2, y - 4 * (1 - alpha), wide, high};
  az_behind((Rect){at.x - 8, at.y - 8, at.w + 16, at.h + 16});
  bar_piece(at, HIT_DAY, n, alpha);
  az_text(r.x + r.w / 2, at.y + high / 2 + style.size * .355f, s, style);
  if (alpha > .5f) az_hot((Rect){at.x - 8, at.y - 8, at.w + 16, maxf(44, high + 16)}, HIT_DAY, n, say("%s, choose a day", s));
}
// A line is never laid out wider than WIDEST_LINE: what a wide window has over that lies beside it, and as it is pulled wider nothing is laid out anew.
static const float WIDEST_LINE = 720;
static float aside(const TalkPage *p, const Line *l) {
  float free = p->w - p->look.width;
  if (free <= 0 || p->look.rows) return 0;
  return l->kind != LINE_MESSAGE && l->kind != LINE_TYPING ? free / 2 : (l->kind == LINE_MESSAGE && l->item && l->item->m.mine) != text_right ? free : 0;
}
static void its_went(void *of, uint64_t key, Rect r, float alpha) {   // it was deleted: seen until its room has closed
  int n = find_row(((TalkPage *)of)->id, key);
  if (n < 0) return;
  AzMark m = az_mark();
  bubble_draw(rows[n].bubble, r.x + aside(of, rows[n].line), r.y, alpha, n);
  az_unmark(m);
}
// What a mouse rests on says when it was sent, and offers what is done most, beside it.
static void under_mouse(TalkPage *p, Row *q, int n, float x, Rect r, float alpha) {
  const Message *m = &q->line->item->m;
  float a = az_raised(HIT_ANSWER, n, held_key() ? held_key() == q->key : az_over((Rect){0, r.y, p->w, r.h})) * alpha;
  if (a < .01f || m->said == SAID_DELETED) return;
  Rect b = bubble_lift(q->bubble, NULL);
  bool left = (m->mine && !p->look.rows) != text_right;       // of it
  float side = left ? x + b.x - 8 : x + b.x + b.w + 8, y = r.y + b.y + b.h / 2, way = left ? -1 : 1;
  static const struct { AzIcon icon; int what; const char *name; } all[] = {{AZ_REPLY, HIT_ANSWER, "Reply"}, {AZ_SMILE, HIT_MORE, "React, and more"}};
  for (int i = 0; i < 2; i++) {
    if (!i && !m->can_reply) continue;
    float cx = side + way * 15;
    Rect at = {cx - 15, y - 15, 30, 30};
    float on = az_over(at) ? 1 : 0;
    az_fill(at, 15, fade(theme.active, (.0f + on + .4f * az_press(all[i].what, n)) * a));
    az_icon(all[i].icon, cx, y, 16, fade(mix(theme.subtle, on, theme.fg), a));
    az_hot(at, all[i].what, n, all[i].name);
    side += way * 32;
  }
  TextStyle t = {.size = sized(12), .weight = 500, .color = fade(theme.subtle, a), .flags = TEXT_DIGITS | (left ? TEXT_RIGHT : 0)};
  az_text(side + way * 6, y + t.size * .355f, time_of(q->line->item->at), t);
}
static void its_draw(void *of, int64_t page, int row, Rect r, float alpha) {
  TalkPage *p = of;
  const Line *l = line_at(p, page, row);
  if (!l) return;
  r.x += aside(p, l), r.w = p->look.width;
  Row *q = row_of(p, page, l, NULL);
  int n = (int)(q - rows);
  q->at = r;
  if (fabsf(r.h - bubble_high(q->bubble)) > .5f) row_remade(p, page), az_more();   // it was guessed, and is seen already
  if ((held_key() && held_key() == q->key && !az_window()) || p->flight.key == q->key) return;   // it is up, or on its way here
  float x = r.x, in = clampf(p->chooses.at, 0, 1);
  bool can = in > 0 && can_choose(l);
  if (p->swipe.what && p->swipe.n == n && p->swipe.key == q->key) {
    float by = p->swipe.at.at, part = clampf(fabsf(by) / REPLIES, 0, 1), side = by < 0 ? r.x + r.w - LANE / 2 : r.x + LANE / 2, scale = .4f + .6f * part;
    if (part > .02f) {
      float y = r.y + r.h / 2, full = p->swipe.far ? 1 : 0;
      az_fill((Rect){side - 17 * scale, y - 17 * scale, 34 * scale, 34 * scale}, 17 * scale, fade(mix(theme.active, full, theme.accent), part * alpha));
      az_icon(AZ_REPLY_FILL, side, y, 18 * scale, fade(mix(theme.fg, full, theme.accent_fg), part * alpha));
    }
    x += 64 * tanhf(by / 64);                                 // with the finger, and then less and less: nothing is pushed off the screen by it
  }
  float seen = p->times.at;
  if (seen > .5f && l->kind == LINE_MESSAGE && l->item) {
    Rect b = bubble_lift(q->bubble, NULL);
    TextStyle t = {.size = sized(12), .weight = 500, .color = fade(theme.subtle, clampf(seen / TIMES, 0, 1) * alpha), .flags = TEXT_DIGITS | (text_right ? 0 : TEXT_RIGHT)};
    az_text(text_right ? r.x - TIMES + seen + 12 : r.x + r.w + TIMES - seen - 12, r.y + b.y + b.h / 2 + t.size * .355f, time_of(l->item->at), t);
    if (l->item->m.mine || p->look.rows) x += text_right ? seen : -seen;
  }
  float gives = p->touch.what && p->touch.n == n ? az_holding(p->touch.what, n) : 0;   // it will be held in a moment: it shows
  float age = age_of(q->key), grows = age < .5f ? 1 - .5f * az_left(AZ_FEEL_ARRIVES, age) : 1;
  bool comes = age < .5f;
  if (comes) alpha *= clampf(age / .08f, 0, 1), az_more();
  int card = gives > 0 || comes ? az_card_begin() : -1;
  bubble_draw(q->bubble, x, r.y, alpha, n);
  if (card >= 0) {
    float k = (1 - .04f * ease(gives, 0, 1)) * grows;
    AzCorners round;
    Rect b = bubble_lift(q->bubble, &round);
    if (comes) {                                              // from its tail's corner
      if (l->kind == LINE_TYPING) b = (Rect){MARGIN + 40, 0, 60, r.h - 6};
      Vec2 from = {l->item && l->item->m.mine ? x + b.x + b.w : x + b.x, r.y + b.y + b.h};
      az_card_end(card, (Rect){0, 0, p->w, p->h}, 0, k, (Vec2){from.x * (1 - k), from.y * (1 - k)});
      goto drawn;
    }
    Vec2 mid = {x + b.x + b.w / 2, r.y + b.y + b.h / 2};
    az_card_end(card, (Rect){0, 0, p->w, p->h}, 0, k, (Vec2){mid.x * (1 - k), mid.y * (1 - k)});
  }
drawn:
  chooses_words(p, q, x, r.y);
  if (az_window() && l->kind == LINE_MESSAGE && l->item && !p->choosing && !p->peek) under_mouse(p, q, n, x, r, alpha);
  if (in <= 0) return;
  if (can) {
    bool on = chosen_at(p, q->key) >= 0;
    // Where faces are: nothing has to make way for it, and nothing is cut off.
    Rect b = bubble_lift(q->bubble, NULL);
    float inset = p->look.rows ? MARGIN + 19 : MARGIN + 15, cx = text_right ? r.x + r.w - inset : r.x + inset, cy = r.y + b.y + (!p->look.rows ? b.h - 15 : l->grouped ? 11 : -1), up = az_raised(HIT_CHOOSE, n, on);
    if (!l->item->m.mine || p->look.rows) az_fill((Rect){cx - 20, cy - 20, 40, 40}, 20, fade(l->highlighted || (p->look.rows && l->for_you) ? mix(theme.main, .14f, theme.accent) : theme.main, in * alpha));
    az_stroke((Rect){cx - 11, cy - 11, 22, 22}, 11, 1.5f, fade(theme.muted, in * alpha * (1 - up)));
    if (up > .01f) az_fill((Rect){cx - 11 * up, cy - 11 * up, 22 * up, 22 * up}, 11 * up, fade(theme.accent, in * alpha));
    if (up > .4f) az_icon(AZ_CHECK, cx, cy, 11 * up, fade(theme.accent_fg, up * in * alpha));
  }
  if (p->choosing) az_hot(r, HIT_CHOOSE, n, can ? say("%s, %s", chosen_at(p, q->key) >= 0 ? "Chosen" : "Not chosen", bubble_spoken(q->bubble)) : NULL);   // over all that is on it
}

static int index_of(const Line *const *l, int n, uint64_t key) {
  while (n--)
    if (l[n]->key == key) return n;
  return -1;
}

// ==== going somewhere ==============================================================================

static void view_now(TalkPage *p) {
  const Chat *r = room(p->room);
  p->dm = r && r->dm;
  View v = {.deleted = prefs.deleted, .updates = prefs.updates, .previews = prefs.previews && (!(r && r->encrypted) || prefs.previews_encrypted), .highlighted = p->lit, .revealed = p->jump ? p->jump : p->shown};
  talk_view(p->talk, &v);
}
static bool glides(const TalkPage *p) { return p->opened && p->looked && !az_still; }
static void forget_new(TalkPage *p) { p->fresh_count = 0; }
static void to_latest(TalkPage *p) {
  put_text(&p->jump, NULL), put_text(&p->lit, NULL);
  forget_new(p);
  p->has_back = false;
  p->jumps = true;
  az_long_end(p->list, glides(p));
}
static void lights(TalkPage *p, const char *event) {
  put_text(&p->lit, event);
  p->lit_since = az_time();
}
static bool is_near(TalkPage *p, int64_t page, uint64_t key) {   // within a few dozen rows of what is seen
  AzSeen seen[SEEN];
  int n = az_long_seen(p->list, seen, SEEN);
  if (!n) return false;
  int at = -1, count = talk_pages(p->talk);
  for (int lo = 0, hi = count; lo < hi;) {
    int mid = (lo + hi) / 2;
    if (talk_page(p->talk, mid) < seen[0].page) lo = mid + 1; else hi = mid, at = mid;
  }
  if (at < 0) return false;
  for (int way = -1; way <= 1; way += 2)
    for (int i = at, row = seen[0].row, left = GLIDES + (way > 0 ? n : 0); left > 0 && i >= 0 && i < count; i += way) {
      int rows_, first = i == at ? row : way > 0 ? 0 : -1;
      int64_t its = talk_page(p->talk, i);
      if (way < 0 ? its < page : its > page) break;
      const Line *const *l = lines_of(p, its, &rows_);
      if (first < 0) first = rows_ - 1;
      for (int k = first; k >= 0 && k < rows_ && left-- > 0; k += way)
        if (l[k]->key == key) return true;
    }
  return false;
}
static void shows(TalkPage *p, int64_t page, uint64_t key, AzAt at) {
  p->jumps = true;
  if (glides(p) && !is_near(p, page, key) && !p->has_back) p->back = az_long_spot(p->list), p->has_back = true;
  az_long_show(p->list, page, key, at, glides(p));
}
static void went_to_day(void *of, int64_t day) {
  TalkPage *p = of;
  int64_t page;
  uint64_t key;
  if (!alive(p) || !talk_find(p->talk, NULL, day, &page, &key)) return;
  shows(p, page, key, AZ_AT_TOP);
  az_felt(AZ_TICK);
  az_wake();
}
static void jumps(TalkPage *p) {
  if (!p->jump || !talk_ready(p->talk)) return;
  int64_t page;
  uint64_t key;
  if (!talk_find(p->talk, p->jump, 0, &page, &key)) {
    double left = p->jump_since + WAITS - az_time();
    if (!p->root && !talk_whole(p->talk) && left > 0) return az_wake_in((float)left);   // the chat is still coming: whoever brings it wakes this
    put_text(&p->jump, NULL);
    return say_problem("That message isn’t in this chat any more");
  }
  int live;
  const Line *const *given = lines_of(p, LIVE, &live);
  if (page == LIVE && index_of(given, live, key) < 0) return;   // it comes in a moment
  char *to = p->jump;
  p->jump = NULL;
  put_text(&p->shown, to);
  lights(p, to);
  free(to);
  view_now(p);
  shows(p, page, key, AZ_AT_MIDDLE);
  if (p->looked) az_felt(AZ_TICK);
}
void talk_page_go(void *of, const char *event) {
  TalkPage *p = of;
  if (!event) return to_latest(p), az_wake();
  put_text(&p->jump, event);
  p->jump_since = az_time();
  az_wake();
}
static void goes_down(TalkPage *p) {                          // back to where you were, then to what names you, then to the latest
  int at = -1;
  p->jumps = true;
  for (int i = 0; i < p->fresh_count && at < 0; i++)
    if (p->fresh[i].mention) at = i;
  if (p->has_back) {
    p->has_back = false;
    az_long_go(p->list, p->back, glides(p));
  } else if (at >= 0) {
    uint64_t key = p->fresh[at].key;
    memmove(p->fresh + at, p->fresh + at + 1, (size_t)(--p->fresh_count - at) * sizeof *p->fresh);
    int n;
    const Line *const *l = lines_of(p, LIVE, &n);
    for (int i = 0; i < n; i++)
      if (l[i]->key == key && l[i]->item) lights(p, l[i]->item->m.event);
    az_long_show(p->list, LIVE, key, AZ_AT_MIDDLE, glides(p));
  } else to_latest(p);
  az_felt(AZ_TICK);
}

// ==== what came ====================================================================================

static void arrived(TalkPage *p, const Line *const *l, int from, int n) {
  for (int i = from; i < n; i++) {
    if (l[i]->kind != LINE_MESSAGE || l[i]->item->m.mine) continue;
    if (p->fresh_count == p->fresh_room) p->fresh = realloc(p->fresh, (size_t)(p->fresh_room = p->fresh_room ? p->fresh_room * 2 : 64) * sizeof *p->fresh);
    p->fresh[p->fresh_count++] = (New){l[i]->key, l[i]->for_you};
  }
}
static void seen_now(TalkPage *p) {                           // what has come into sight isn't new any more
  if (!p->fresh_count) return;
  AzSeen seen[SEEN];
  int k = az_long_seen(p->list, seen, SEEN), n, kept = 0;
  if (!k || seen[k - 1].page != LIVE) return;
  const Line *const *l = lines_of(p, LIVE, &n);
  for (int i = 0; i < p->fresh_count; i++)
    if (index_of(l, n, p->fresh[i].key) > seen[k - 1].row) p->fresh[kept++] = p->fresh[i];
  p->fresh_count = kept;
}
static int last_said(const Line *const *l, int n) {
  while (n-- > 0 && !says(l[n])) {}
  return n;
}
static void opens(TalkPage *p) {
  if (p->opened || !talk_ready(p->talk)) return;
  p->opened = p->jumps = true;
  p->opened_at = az_time();
  int n;
  const Line *const *l = lines_of(p, LIVE, &n);
  int last = last_said(l, n);
  p->newest = last >= 0 ? l[last]->key : 0;                   // what comes after this is new
  if (p->jump) return;
  for (int i = 0; i < LEFT && !p->peek; i++)
    if (left_[i].talk == p->id) {                             // you were reading further up when you left
      az_long_go(p->list, left_[i].spot, false);
      p->from_new = left_[i].newest;
      left_[i].talk = 0;
      return;
    }
  int64_t page;
  uint64_t key;
  if (p->root || p->peek || !talk_new(p->talk, &page, &key)) return;
  az_long_show(p->list, page, key, AZ_AT_TOP, false);         // where you left off, if what is new is more than a screen; else the end is seen all the same
  p->from_new = page == LIVE ? key : 1;                       // 1: all that is live
}
static double took_off;
static void takes_off(TalkPage *p, const Line *l) {
  Rect from = {MARGIN + 60, p->h - p->foot + 12, 0, 0};
  write_words_at(&from);
  p->flight = (typeof(p->flight)){l->key, took_off = az_time(), from};
}
// What the list is given of what is live: all of it, but a long message that comes only once it is laid out. Then its row comes in whole, some milliseconds later, and
// those after it wait for it. True: there is another line, or one less.
static bool takes_in(TalkPage *p, bool quiet, bool changed) {
  int n, m = 0;
  const Line *const *l = talk_lines(p->talk, LIVE, &n);
  const Line **now = aza_alloc_many((size_t)n + 1, sizeof *now);
  bool first = !p->looked || !p->opened, waits = false, other = false;
  for (int i = 0, near = 0; i < n; i++) {
    int at = near < p->live_count && p->live[near]->key == l[i]->key ? near : index_of(p->live, p->live_count, l[i]->key);
    if (at >= 0) near = at + 1;
    if (!first && at < 0 && says(l[i])) {
      const Message *of = l[i]->item ? &l[i]->item->m : NULL;
      bool own = of && of->mine && (of->sending || of->txn), much = is_long(l[i]);
      int there = much ? find_row(p->id, l[i]->key) : -1;
      bool laid = there >= 0 && looks_same(rows[there].look, p->look);
      if (own && much) p->at_once = l[i]->key;
      if (much && !own && !laid) {
        wants_line(p, LIVE, l[i]);
        while (!waits && m && (now[m - 1]->kind == LINE_DAY || now[m - 1]->kind == LINE_NEW) && index_of(p->live, p->live_count, now[m - 1]->key) < 0) aza_snap_drop(now[--m]);   // its day comes with it
        waits = true;
      }
      if (waits && !own) continue;
    }
    if (!first && !quiet && !az_still && at < 0 && ((says(l[i]) && l[i]->item && !l[i]->item->m.mine && p->at_end) || l[i]->kind == LINE_TYPING)) is_born(l[i]->key);
    other |= at != m;
    now[m++] = aza_snap_hold(l[i]);
  }
  other |= m != p->live_count;
  if (waits && changed) p->quietly = quiet;
  for (int i = 0; i < p->live_count; i++) aza_snap_drop(p->live[i]);
  free(p->live);
  p->live = now, p->live_count = m;
  return other;
}
static void sync(TalkPage *p) {
  view_now(p);
  int64_t changed[64];
  bool quiet = false;
  int n = talk_changes(p->talk, changed, 64, &quiet), count;
  bool other = takes_in(p, quiet, n > 0), told = false;
  if (!n) quiet = p->quietly;
  if (n || other || p->remade_count) {
    const Line *const *l = lines_of(p, LIVE, &count);
    int last = last_said(l, count);
    uint64_t was = p->newest;
    p->newest = last >= 0 ? l[last]->key : 0;
    const Message *m = last >= 0 && l[last]->item ? &l[last]->item->m : NULL;
    bool sent = p->opened && m && m->mine && (m->sending || m->txn) && p->newest != was;   // written here; it may have gone out already
    bool moves = p->looked && p->opened && !az_still && !quiet && (p->at_end || sent);
    for (int i = 0; i < n; i++) {
      told |= changed[i] < 0 || changed[i] == LIVE;
      if (changed[i] >= 0) {
        az_long_changed(p->list, changed[i], changed[i] != LIVE || !moves);
        p->all_measured = false, p->measured = LIVE;          // it isn't as tall as it was, maybe
        for (int k = 0; k < p->laid_count; k++)
          if (p->laid[k] == changed[i]) p->laid[k--] = p->laid[--p->laid_count];
        continue;
      }
      all_changed(p, !moves);
      p->laid_count = 0, p->all_measured = false, p->measured = LIVE;
    }
    if (other && !told) az_long_changed(p->list, LIVE, !moves);
    for (int i = 0; i < p->remade_count; i++)
      if (p->remade[i] < 0) all_changed(p, true); else az_long_changed(p->list, p->remade[i], p->remade[i] != LIVE || !moves);
    p->remade_count = 0;
    if (sent && p->looked && !az_still) takes_off(p, l[last]);
    if (sent && !p->at_end) to_latest(p);
    else if (p->opened && !p->at_end && was && p->newest != was) {
      int from = index_of(l, count, was);
      if (from >= 0) arrived(p, l, from + 1, count);
    }
    aza_raise(work), aza_raise(soon);
  }
  opens(p);
  jumps(p);
}

// ==== laid out ahead ===============================================================================
// One thread for what is waited for: long messages, then the pages that will be wanted soon. Another, for nobody, lays out every page there is once nothing moves, so that
// how far it is to any day is known and not guessed. That is done once for a chat and a width: talk.c keeps it.

void talk_hold(Talk *t), talk_drop(Talk *t);                  // core/talk.h: for as long as something is under way for it
static void let_go(TalkPage *p);
static bool lays_page(TalkPage *p, int64_t page) {            // with the lock; gives it back meanwhile
  BubbleLook k = p->look;
  Talk *t = p->talk;
  p->refs++, talk_hold(t);                                    // the page may be left meanwhile, which closes the chat at once
  az_unlock();
  int n = 0;
  const Line **l = talk_lines_quietly(t, page, &n);
  Bubble *made[BATCH];
  for (int i = 0; i < n; i += BATCH) {
    int all = n - i < BATCH ? n - i : BATCH;
    for (int j = 0; j < all; j++) made[j] = bubble_new(l[i + j], k);
    az_lock();
    bool on = !p->gone && looks_same(k, p->look);
    for (int j = 0; j < all; j++)
      if (on) row_of(p, page, l[i + j], made[j]); else bubble_drop(made[j]);
    az_unlock();
    if (!on) break;
  }
  if (l) lines_free(l, n);
  az_lock();
  talk_drop(t), let_go(p);
  return true;
}
static bool lays_ahead(TalkPage *p) {
  if (p->gone || !p->look.width || !p->near_to) return false;
  int count = talk_pages(p->talk);
  for (int i = count; i--;) {
    int64_t page = talk_page(p->talk, i);
    if (page > p->near_to || page == LIVE) continue;
    if (page < p->near_from) break;
    bool done = false;
    for (int k = 0; k < p->laid_count && !done; k++) done = p->laid[k] == page;
    if (done) continue;
    if (p->laid_count == 64) memmove(p->laid, p->laid + 1, 63 * sizeof *p->laid), p->laid_count--;
    p->laid[p->laid_count++] = page;
    return lays_page(p, page);
  }
  return false;
}
static bool measures(TalkPage *p) {
  if (p->gone || p->all_measured || !p->rests || p->root || p->peek || !p->look.width) return false;
  int64_t some[BATCH];
  int n = talk_unmeasured(p->talk, p->named, p->measured, some, BATCH);
  if (!n) return p->all_measured = true, false;
  BubbleLook k = p->look;
  char named[32];
  memcpy(named, p->named, sizeof named);
  Talk *t = p->talk;
  p->refs++, talk_hold(t);
  for (int i = 0; i < n && p->rests && !p->gone && looks_same(k, p->look); i++) {
    az_unlock();
    int count = 0;
    const Line **l = talk_lines_quietly(t, some[i], &count);
    float tall = 0;
    for (int j = 0; j < count; j++) {
      Bubble *b = bubble_new(l[j], k);
      tall += bubble_high(b);
      bubble_drop(b);
    }
    if (l) lines_free(l, count);
    az_lock();
    if (p->gone || !looks_same(k, p->look)) break;
    p->measured = some[i];
    if (!l) continue;
    talk_measured(p->talk, some[i], tall, named);
    az_long_known(p->list, some[i], tall);
  }
  talk_drop(t), let_go(p);
  return true;
}
static bool lays_long(void) {                                 // the first of those that are wanted
  if (!want_count) return false;
  auto w = wants[0];
  memmove(wants, wants + 1, (size_t)--want_count * sizeof *wants);
  TalkPage *p = w.p;
  BubbleLook k = p->look;
  int at = find_row(p->id, w.line->key);
  if (at < 0 || !fits(rows + at, w.line, k)) {
    p->refs++;
    az_unlock();
    Bubble *b = bubble_new(w.line, k);
    az_lock();
    if (!p->gone && looks_same(k, p->look)) row_of(p, w.page, w.line, b); else bubble_drop(b);
    row_remade(p, w.page);
    let_go(p);
  } else row_remade(p, w.page);
  aza_snap_drop(w.line);
  az_wake();
  return true;
}
// A long text is laid out while it is typed, and thrown away: the system keeps the words it has set, and as it is sent it is there in a frame.
static struct { char *text; BubbleLook look; } typed;
static void is_typed(TalkPage *p, const char *s) {
  if (strnlen(s, WORDS_AT_ONCE + 1) <= WORDS_AT_ONCE) return;
  uint64_t is = aza_hash(aza_str(s));
  if (is == p->draft) return;
  p->draft = is;
  put_text(&typed.text, s);
  typed.look = p->look;
  aza_raise(soon);
}
static bool lays_typed(void) {
  if (!typed.text) return false;
  auto t = typed;
  typed.text = NULL;
  az_unlock();
  Item i = {.id = "", .kind = ITEM_MESSAGE, .m = {.who = "", .name = "", .text = t.text, .said = SAID_TEXT, .mine = true, .gone = -1}};
  Line *l = aza_snap_new(sizeof *l, NULL);
  *l = (Line){.kind = LINE_MESSAGE, .item = &i, .tail = true};
  bubble_drop(bubble_new(l, t.look));
  aza_snap_drop(l);
  free(t.text);
  az_lock();
  return true;
}
static void works(void *of) {
  bool first = of;                                            // the one that is waited for
  for (;;) {
    aza_wait(first ? soon : work, NULL, AZA_FOREVER);
    az_lock();
    for (bool more = true; more;) {
      more = first && (lays_long() || lays_typed());
      for (int i = 0; i < PAGES && !more; i++) more = open_[i] && (first ? lays_ahead(open_[i]) : measures(open_[i]));
      if (!more) break;
      az_unlock();                                            // whoever draws goes first
      az_lock();
    }
    az_unlock();
  }
}

static void works_begin(void) { aza_thread_new("chat.layout", AZA_BACKGROUND, works, NULL), aza_thread_new("chat.layout.soon", AZA_QUICK, works, soon); }

// ==== what is done =================================================================================

static struct { TalkPage *p; const Item *item; } later;       // the message a reaction is picked for
static void picked(void *of, const Picked *k) {
  if (!k || !later.item || !alive(later.p)) return;
  if (k->kind == PICKED_EMOJI) talk_react(later.p->talk, later.item, k->text);
  else if (k->kind == PICKED_CUSTOM) talk_react(later.p->talk, later.item, k->address);
}
static struct { TalkPage *p; const Item *items[MANY]; int n; } doomed;
static void forget_doomed(void) {
  for (int i = 0; i < doomed.n; i++) aza_snap_drop(doomed.items[i]);
  doomed.n = 0;
}
static void ends_choosing(TalkPage *p) {
  for (int i = 0; i < p->chosen_count; i++) aza_snap_drop(p->chosen[i]);
  p->chosen_count = 0;
  p->choosing = false;
}
static void deletes(void *of, bool yes) {
  if (yes && alive(doomed.p) && doomed.n) {
    if (doomed.n == 1) talk_delete(doomed.p->talk, doomed.items[0]);
    else talk_delete_many(doomed.p->talk, doomed.items, doomed.n);
    az_felt(AZ_DONE);
    ends_choosing(doomed.p);
  }
  forget_doomed();
}
static void asks_to_delete(TalkPage *p, const Item *const *items, int n) {
  forget_doomed();
  doomed.p = p;
  for (int i = 0; i < n && i < MANY; i++) doomed.items[doomed.n++] = aza_snap_hold(items[i]);
  az_ask(&(AzAsk){.title = n == 1 ? "Delete this message?" : say("Delete %d messages?", n), .text = n == 1 ? "It’s removed for everyone in the chat. This can’t be undone." : "They’re removed for everyone in the chat. This can’t be undone.",
                  .yes = "Delete for everyone", .no = "Cancel", .red = true, .did = deletes});
}
static bool has_reacted(const Message *m, const char *key) {
  for (int i = 0; i < m->reaction_count; i++)
    if (m->reactions[i].mine && !strcmp(m->reactions[i].key, key)) return true;
  return false;
}
static void reacts(TalkPage *p, const Item *i, const char *key, uint64_t row) {
  bool had = has_reacted(&i->m, key);
  talk_react(p->talk, i, key);
  az_felt(AZ_GRAB);
  int n = find_row(p->id, row);
  if (had || n < 0) return;
  AzCorners round;
  Rect b = bubble_lift(rows[n].bubble, &round);
  burst(p->id, row, key, rows[n].at.x + ((i->m.mine && !p->look.rows) != text_right ? b.x : b.x + b.w), rows[n].at.y + b.y);
}
bool reaction_place(uint64_t talk, uint64_t row, const char *key, Rect *r) {
  int n = find_row(talk, row);
  if (n < 0 || !rows[n].line || rows[n].used + 2 < frame || !bubble_reaction(rows[n].bubble, key, r)) return false;
  r->x += rows[n].at.x, r->y += rows[n].at.y;
  return true;
}
static void answers(TalkPage *p, const Item *i) {
  draft_reply(draft(p->room, p->root), i);
  write_focus(true);
}
static void chooses(TalkPage *p, const Line *l, bool on) {
  int at = chosen_at(p, l->key);
  if (!can_choose(l) || on == (at >= 0)) return;
  if (!on) aza_snap_drop(p->chosen[at]), p->chosen[at] = p->chosen[--p->chosen_count];
  else if (p->chosen_count < MANY) p->chosen[p->chosen_count++] = aza_snap_hold(l);
  az_felt(AZ_TICK);
}
static void saves(const Item *i) {
  if (i->m.said == SAID_IMAGE || i->m.said == SAID_VIDEO) host_save(i->m.media.source, i->m.said == SAID_VIDEO, i->m.file);
}
static void performs(void *of, uint64_t key, const Item *item, Do what, const char *with) {
  TalkPage *p = of;
  if (!alive(p)) return;
  int n = find_row(p->id, key);
  const Line *l = n >= 0 ? rows[n].line : NULL;
  if (l && l->item) {                                         // as it now is: it may have been edited, or gone out, while it was held
    if (!l->photo_count) item = l->item;
    for (int i = 0; i < l->photo_count; i++)
      if (!strcmp(l->photos[i]->id, item->id)) item = l->photos[i];
  }
  const Message *m = &item->m;
  switch (what) {
  case DO_REACT: reacts(p, item, with, key); break;
  case DO_MORE:
    aza_snap_drop(later.item);
    later = (typeof(later)){p, aza_snap_hold(item)};
    open_emoji(p->room, PICK_EMOJI, picked, NULL);
    break;
  case DO_REPLY: answers(p, item); break;
  case DO_THREAD: if (m->event) go_thread(p->room, m->event); break;
  case DO_COPY: host_copy(m->text), az_felt(AZ_TICK), az_say("Copied", NULL, NULL); break;
  case DO_SELECT: p->words = key; break;
  case DO_FORWARD: open_forward(p->room, item); break;
  case DO_EDIT: draft_edit(draft(p->room, p->root), item), write_focus(true); break;
  case DO_COPY_PHOTO: host_copy_picture(m->media.source); break;
  case DO_SAVE: saves(item); break;
  case DO_PIN: case DO_UNPIN: talk_pin(p->talk, item, what == DO_PIN); break;
  case DO_LINK: host_copy(say("https://matrix.to/#/%s/%s", p->room, m->event)), az_felt(AZ_TICK), az_say("Link copied", NULL, NULL); break;
  case DO_SEVERAL:
    write_focus(false);
    p->choosing = true;
    if (l) chooses(p, l, true);
    break;
  case DO_RETRY: talk_retry(p->talk, item); break;
  case DO_OTHERS: break;                                      // held.c's own
  case DO_DELETE: asks_to_delete(p, &item, 1); break;
  }
  az_wake();
}

// ---- with several
enum { MANY_FORWARD, MANY_COPY, MANY_SAVE, MANY_DELETE };
static int by_time(const void *a, const void *b) {
  const Item *x = *(const Item *const *)a, *y = *(const Item *const *)b;
  return (x->at > y->at) - (x->at < y->at);
}
static int all_chosen(const TalkPage *p, const Item *out[MANY]) {   // the photos of one line are messages of their own; in the order they were sent
  int n = 0;
  for (int i = 0; i < p->chosen_count; i++) {
    const Line *l = p->chosen[i];
    if (!l->photo_count && n < MANY) out[n++] = l->item;
    for (int k = 0; k < l->photo_count && n < MANY; k++) out[n++] = l->photos[k];
  }
  qsort(out, (size_t)n, sizeof *out, by_time);
  return n;
}
static bool can_many(const TalkPage *p, int what) {
  const Item *all[MANY];
  int n = all_chosen(p, all), fit = 0;
  for (int i = 0; i < n; i++) {
    const Message *m = &all[i]->m;
    fit += what == MANY_COPY ? m->text && *m->text : what == MANY_SAVE ? m->said == SAID_IMAGE || m->said == SAID_VIDEO : what == MANY_DELETE ? m->mine : m->said != SAID_POLL && m->said != SAID_LOCKED;
  }
  return n && (what == MANY_COPY || what == MANY_SAVE ? fit : fit == n);
}
static void does_many(TalkPage *p, int what) {
  if (!can_many(p, what)) return az_felt(AZ_NO);
  const Item *all[MANY];
  int n = all_chosen(p, all);
  if (what == MANY_DELETE) return asks_to_delete(p, all, n);
  if (what == MANY_FORWARD) open_forward_many(p->room, all, n);
  if (what == MANY_SAVE)
    for (int i = 0; i < n; i++) saves(all[i]);
  if (what == MANY_COPY) {
    AzaBuf b = {};
    bool one = true;
    for (int i = 1; i < n; i++) one &= same_text(all[i]->m.who, all[0]->m.who);
    for (int i = 0; i < n; i++) {
      if (!all[i]->m.text || !*all[i]->m.text) continue;
      if (b.length) aza_add_text(&b, "\n");
      if (!one) aza_add_format(&b, "%s: ", all[i]->m.name);
      aza_add_text(&b, all[i]->m.text);
    }
    host_copy(b.at);
    aza_free(&b);
    az_felt(AZ_TICK), az_say("Copied", NULL, NULL);
  }
  ends_choosing(p);
}

// ---- the results of a search, one after the other
static void to_found(TalkPage *p, int at) {
  const Found *f = search_found(p->found);
  if (at < 0 || at >= f->count) return az_felt(AZ_NO);
  p->found_at = at;
  if (at + 8 > f->count && f->more) search_more(p->found);
  talk_page_go(p, f->hits[at]->event);
}
static void takes_search(TalkPage *p, Search *s, int at) {
  if (p->found && p->found != s) search_free(p->found);
  p->found = s;
  p->found_at = at;
}
void chat_results(const char *id, Search *s, int at) {
  const Found *f = search_found(s);
  if (handed.s) search_free(handed.s);
  put_text(&handed.room, id);
  handed.s = s, handed.at = at;
  go_chat(id, at >= 0 && at < f->count ? f->hits[at]->event : NULL);
  for (int i = 0; i < PAGES && handed.s; i++)
    if (open_[i] && !open_[i]->gone && !open_[i]->peek && !open_[i]->root && !strcmp(open_[i]->room, id)) takes_search(open_[i], handed.s, at), handed.s = NULL;
}

// ==== touched ======================================================================================

static void follows(TalkPage *p, const char *url) {
  static const char *const to = "https://matrix.to/#/";
  if (!url || !*url) return;
  if (*url == '@') return open_member(p->room, url);
  if (strncmp(url, to, strlen(to))) return host_open(url);
  AzaBuf b = {};
  aza_from_url(&b, aza_str(url + strlen(to)));
  char *id = b.at ? b.at : "", *query = strchr(id, '?'), *event;
  if (query) *query = 0;
  event = strchr(id, '/');
  if (event) *event++ = 0;
  const Chat *c = *id == '!' ? room(id) : NULL;
  if (*id == '#') {
    Section all[4];
    for (int s = 0, n = rooms_sections(NULL, all); s < n; s++)
      for (int i = 0; i < all[s].count; i++)
        if (same_text(all[s].rooms[i]->alias, id)) c = all[s].rooms[i];
  }
  if (*id == '@') open_member(p->room, id);
  else if (c && !strcmp(c->id, p->room) && !p->root) talk_page_go(p, event && *event ? event : NULL);
  else if (c) go_chat(c->id, event && *event ? event : NULL);
  else open_address(url);
  aza_free(&b);
}
static void follows_there(void *of, const char *url) { if (alive(of)) follows(of, url); }   // from a sheet: the page may be gone
static const Item *part_item(const Line *l, int i) { return l->photo_count ? i >= 0 && i < l->photo_count ? l->photos[i] : l->photos[0] : l->item; }
static bool where(void *of, const Item *i, Rect *r) {         // of a photo, for the viewer to go back into
  TalkPage *p = of;
  if (!alive(p)) return false;
  Rect at;
  for (int n = 0; n < ROWS; n++) {
    const Line *l = rows[n].line;
    if (!l || rows[n].on != p || !l->item || rows[n].used + 2 < frame || !az_long_where(p->list, l->key, &at)) continue;
    for (int k = 0; k < (l->photo_count ? l->photo_count : 1); k++) {
      if (strcmp(part_item(l, k)->id, i->id)) continue;
      AzCorners round;
      *r = bubble_photo(rows[n].bubble, k, &round);
      r->x += at.x + aside(p, l) + p->x, r->y += at.y;
      return r->w > 0;
    }
  }
  return false;
}
static void puts_keyboard_away(TalkPage *p) {
  write_focus(false);                                         // the photos in the keyboard's place too
}
static void taps(TalkPage *p, Row *q, float x, float y) {
  double t = az_time();
  // The first of two puts the keyboard away at once, and the list may move under the second: that one is still for what the first was on.
  if (p->tapped_key && t - p->tapped < TWICE && hypotf(x - p->tapped_at.x, y - p->tapped_at.y) < 44 && (!q || q->key != p->tapped_key))
    for (int i = 0; i < ROWS; i++) if (rows[i].line && rows[i].on == p && rows[i].key == p->tapped_key) q = rows + i;
  const Message *m = q && q->line->item ? &q->line->item->m : NULL;
  if (m && prefs.double_tap && m->event && p->tapped_key == q->key && t - p->tapped < TWICE) {
    p->tapped_key = 0;
    if (m->said == SAID_IMAGE || m->said == SAID_VIDEO || m->said == SAID_STICKER || m->said == SAID_DELETED) return;   // that would open it too: words only
    return reacts(p, q->line->item, reactions[0], q->key);
  }
  p->tapped = t;
  p->tapped_key = m ? q->key : 0, p->tapped_at = (Vec2){x, y};
  puts_keyboard_away(p);
}
static void reads_who(TalkPage *p, const Line *l) {
  const Message *m = &l->item->m;
  Reader who[256];
  int n = l->latest_mine ? talk_seen_by(p->talk, l->item, who, 256) : m->reader_count < 256 ? m->reader_count : 256;
  if (!l->latest_mine) memcpy(who, m->readers, (size_t)n * sizeof *who);
  if (n > 0) open_readers(who, n);
}
static bool holds(TalkPage *p, Row *q, int what, float x, float y, const AzHand *hand);
static void act(AzHot h, float x, float y) {
  if (h.what >= HIT_LISTED) return h.what == HIT_LISTED ? held_act(h.n) : lists_act(h, x, y);
  if (h.what == HIT_ANSWER || h.what == HIT_MORE) {
    Row *q = touched(h.n);
    if (q && q->line->item) h.what == HIT_ANSWER ? answers(q->on, q->line->item) : (void)holds(q->on, q, HIT_ROW, x, y, NULL);
    return;
  }
  if (h.what >= HIT_DOWN && h.what <= HIT_FOUND) {
    TalkPage *p = h.what == HIT_CANCEL || h.what == HIT_DOWN || h.what == HIT_DAY ? (h.n >= 0 && h.n < PAGES ? open_[h.n] : NULL) : h.n >> 8 < PAGES ? open_[h.n >> 8] : NULL;
    if (!alive(p)) return;
    if (h.what == HIT_DOWN) goes_down(p);
    if (h.what == HIT_DAY) open_days(p->talk, p->day, went_to_day, p);
    if (h.what == HIT_MANY) does_many(p, h.n & 255);
    if (h.what == HIT_FOUND) to_found(p, p->found_at + (h.n & 255 ? 1 : -1));
    if (h.what == HIT_CANCEL) {
      if (p->choosing) ends_choosing(p);
      else if (p->found) search_free(p->found), p->found = NULL;
      else puts_keyboard_away(p), p->words = 0;
    }
    return;
  }
  Row *q = touched(h.n);
  if (!q) return;
  TalkPage *p = q->on;
  const Line *l = q->line;
  const Message *m = l->item ? &l->item->m : NULL;
  x -= p->x, h.r.x -= p->x;
  int part = bubble_part(q->bubble, h.what, x - q->at.x, y - q->at.y);
  if (h.what == HIT_CHOOSE) return chooses(p, l, chosen_at(p, q->key) < 0);
  if (h.what == HIT_RUN) return talk_unfold(p->talk, l->key), az_felt(AZ_TICK);
  if (h.what == HIT_ROW && l->kind == LINE_DAY) return open_days(p->talk, time_at(p, q->page, 0), went_to_day, p);
  if (h.what == HIT_ROW || !m) return taps(p, q, x + p->x, y);
  switch (h.what) {
  case HIT_QUOTE: if (m->reply && m->reply->event) talk_page_go(p, m->reply->event); break;
  case HIT_MEDIA: {
    const Item *i = part_item(l, part);
    AzCorners round;
    Rect r = bubble_photo(q->bubble, maxf(part, 0), &round);
    open_viewer(p->talk, i, (Rect){r.x + q->at.x + p->x, r.y + q->at.y, r.w, r.h}, round, where, p);
    break;
  }
  case HIT_FILE: host_look(m->media.source, m->file, NULL); break;
  case HIT_CARD: if (l->link) follows(p, l->link->url); break;
  case HIT_LINK: follows(p, bubble_link(q->bubble, part)); break;
  case HIT_ALL: open_whole(l->item, p->w, follows_there, p); break;
  case HIT_THREAD: if (m->event) go_thread(p->room, m->event); break;
  case HIT_RETRY: talk_retry(p->talk, l->item), az_felt(AZ_TICK); break;
  case HIT_READERS: reads_who(p, l); break;
  case HIT_FACE: open_member(p->room, m->who); break;
  case HIT_REACTION: {
    if (part < 0 || part >= m->reaction_count) break;
    const char *key = m->reactions[part].key;
    const Item *to = l->item;
    for (int k = l->photo_count; k--;)                        // of photos sent together, the one that has it, and first of all the one that has yours
      for (int j = 0; j < l->photos[k]->m.reaction_count; j++)
        if (!strcmp(l->photos[k]->m.reactions[j].key, key) && (l->photos[k]->m.reactions[j].mine || !has_reacted(&to->m, key))) to = l->photos[k];
    talk_react(p->talk, to, key), az_felt(AZ_TICK);
    break;
  }
  case HIT_VOICE: {
    VoiceNow v = voice_now();
    if (v.playing && same_text(v.source, m->media.source)) voice_pause(); else voice_play(m->media.source, p->room, m->event);
    az_felt(AZ_TICK);
    break;
  }
  case HIT_WAVE: voice_seek(m->media.source, clampf((x - h.r.x) / maxf(h.r.w, 1), 0, 1)); break;
  case HIT_SPEED: {
    float s = voice_now().speed;
    voice_speed(s < 1.25f ? 1.5f : s < 1.75f ? 2 : 1), az_felt(AZ_TICK);
  }
  }
}

// ---- held
static bool lies_at(void *of, uint64_t key, int photo, Rect *r) {
  TalkPage *p = of;
  int n = alive(p) ? find_row(p->id, key) : -1;
  Rect at;
  if (n < 0 || !az_long_where(p->list, key, &at)) return false;
  *r = photo < 0 ? bubble_lift(rows[n].bubble, NULL) : bubble_photo(rows[n].bubble, photo, NULL);
  r->x += at.x + aside(p, rows[n].line) + p->x, r->y += at.y;
  return true;
}
static bool holds(TalkPage *p, Row *q, int what, float x, float y, const AzHand *hand) {
  const Line *l = q->line;
  if (p->choosing || p->peek || l->kind != LINE_MESSAGE || !l->item) return false;
  const Message *m = &l->item->m;
  x -= p->x;
  if (what == HIT_REACTION) {                                 // held, it says who
    int part = bubble_part(q->bubble, what, x - q->at.x, y - q->at.y);
    if (part >= 0 && part < m->reaction_count) return az_felt(AZ_GRAB), open_reactors(p->room, m->reactions + part), true;
  }
  Held h = {.line = l, .bubble = q->bubble, .item = l->item, .photo = -1, .look = p->look, .in_thread = p->root, .can_pin = p->can_pin, .did = performs, .where = lies_at, .of = p};
  h.at = bubble_lift(q->bubble, &h.round);
  if (h.at.w <= 0) return false;
  if (l->photo_count) {                                       // one photo of several: the one under the finger
    int part = bubble_part(q->bubble, HIT_MEDIA, x - q->at.x, y - q->at.y);
    if (part >= 0 && part < l->photo_count) h.item = l->photos[part], h.photo = part, h.at = bubble_photo(q->bubble, part, &h.round);
  }
  h.at.x += q->at.x + p->x, h.at.y += q->at.y;
  held_open(&h, hand);
  return true;
}
// ---- the same for whoever hears it: a message's actions
typedef struct { Do what; const char *with; } Offer;
static int offers(const Row *q, Offer *out, int most) {
  const Line *l = q ? q->line : NULL;
  if (!l || q->on->choosing || q->on->peek || l->kind != LINE_MESSAGE || !l->item) return 0;
  const Message *m = &l->item->m;
  int n = 0;
  if (m->event && m->said != SAID_DELETED) {
    for (int i = 0; i < (int)(sizeof reactions / sizeof *reactions) && n < most; i++)
      if (strncmp(reactions[i], "mxc://", 6)) out[n++] = (Offer){DO_REACT, reactions[i]};   // a picture has no name to say
    if (n < most) out[n++] = (Offer){DO_MORE, NULL};
  }
  Do all[16];
  Held h = {.line = l, .item = l->item, .in_thread = q->on->root, .can_pin = q->on->can_pin};
  for (int i = 0, k = held_choices(&h, all); i < k && n < most; i++) out[n++] = (Offer){all[i], NULL};
  return n;
}
static int actions(int what, int n, const char **names, int most) {
  Offer all[32];
  const Row *q = what == HIT_ROW ? touched(n) : NULL;
  int k = offers(q, all, most < 32 ? most : 32);
  for (int i = 0; i < k; i++) names[i] = all[i].what == DO_REACT ? say(has_reacted(&q->line->item->m, all[i].with) ? "Remove %s" : "React %s", all[i].with) : do_title(all[i].what);
  return k;
}
static void acted(int what, int n, int i) {
  Offer all[32];
  const Row *q = what == HIT_ROW ? touched(n) : NULL;
  if (i >= 0 && i < offers(q, all, 32)) performs(q->on, q->key, q->line->item, all[i].what, all[i].with);
}
static bool hold(AzHot h) {
  if (h.what >= HIT_LISTED) return lists_hold(h);
  Row *q = h.what < HIT_CHOOSE ? touched(h.n) : NULL;
  if (!q) return false;
  Vec2 f;
  if (!az_finger(&f)) {                                       // a mouse, or a screen reader
    Vec2 m = az_mouse();
    return holds(q->on, q, h.what, m.x >= 0 ? m.x : h.r.x + h.r.w / 2, m.x >= 0 ? m.y : h.r.y + h.r.h / 2, NULL);
  }
  return holds(q->on, q, h.what, f.x, f.y, &(AzHand){.phase = AZ_TOUCH, .on = h, .x0 = f.x, .y0 = f.y, .x = f.x, .y = f.y});
}

// ---- what follows the finger
static struct { Rect wave; char *source; TalkPage *p; Row *row; } hand_;
static void scrubs(const AzHand *h) {
  if (hand_.source && h->phase != AZ_GONE) voice_seek(hand_.source, clampf((h->x - hand_.wave.x) / maxf(hand_.wave.w, 1), 0, 1));
}
static void pulls_aside(const AzHand *h) {
  TalkPage *p = hand_.p;
  if (!alive(p)) return;
  if (h->phase == AZ_TOUCH) p->swipe = (AzSwipe){.side = REPLIES};
  Row *q = p->swipe.what ? touched(p->swipe.n) : hand_.row;
  az_swipe_hand(&p->swipe, h, q ? q->key : 0, !replies_right(), replies_right());
  if (az_swiped(&p->swipe, h) && q && q->line->item) answers(p, q->line->item);
}
static void shows_times(const AzHand *h) {
  TalkPage *p = hand_.p;
  if (!alive(p)) return;
  float by = maxf(text_right ? h->x - h->x0 : h->x0 - h->x, 0);
  bool ends_ = h->phase == AZ_UP || h->phase == AZ_GONE;
  if (ends_) p->times.to = 0;
  else p->times.at = p->times.to = by < TIMES ? by : TIMES + az_give(by - TIMES, 320) * .4f, p->times.speed = 0;
  az_wake();
}
static void slides(const AzHand *h) {                         // down over several: each becomes what the first became
  TalkPage *p = hand_.p;
  if (!alive(p) || !p->choosing) return;
  for (int i = 0; i < ROWS; i++) {
    Row *q = rows + i;
    if (!q->line || q->on != p || q->used + 2 < frame || h->y < q->at.y || h->y >= q->at.y + q->at.h || !can_choose(q->line)) continue;
    if (h->phase == AZ_TOUCH) p->slide_on = chosen_at(p, q->key) < 0;
    if (h->phase == AZ_TOUCH || p->slid != q->key) chooses(p, q->line, p->slide_on);
    p->slid = q->key;
  }
}
static AzGrab grab(const AzHand *h) {
  int what = h->on.what;
  Row *q = what >= HIT_ROW && what <= HIT_CHOOSE ? touched(h->on.n) : NULL;
  if (!q || q->on->peek) return NULL;
  TalkPage *p = q->on;
  float x0 = h->x0 - p->x;
  if (h->way == AZ_AT_ONCE) return p->touch = h->on, NULL;
  hand_ = (typeof(hand_)){.p = p, .row = q, .source = hand_.source};
  if (what == HIT_CHOOSE) return (h->way == AZ_UPWARD || h->way == AZ_DOWNWARD) && (text_right ? x0 > p->w - 64 : x0 < 64) ? slides : NULL;
  if (h->way == AZ_LEFTWARD || h->way == AZ_RIGHTWARD) {
    const Message *m = q->line->item ? &q->line->item->m : NULL;
    if (what == HIT_WAVE && m) return put_text(&hand_.source, m->media.source), hand_.wave = h->on.r, scrubs;
    bool right = h->way == AZ_RIGHTWARD;
    // The times come from where they stand, the edge itself; from anywhere where a finger that way means nothing else.
    bool from_edge = text_right ? x0 < EDGE : x0 > p->w - EDGE;
    if (right == text_right && (from_edge || !prefs.swipe_to_reply || replies_right() == !text_right)) return p->tapped_key = 0, shows_times;
    if (!m || !prefs.swipe_to_reply || right != replies_right() || !m->can_reply || (text_right ? !right && x0 > p->w - 28 : right && x0 < 28)) return NULL;   // the edge is for going back
    p->tapped_key = 0;
    return pulls_aside;
  }
  return NULL;
}
static uint64_t which(int what, int n) {
  Row *q = what <= HIT_CHOOSE ? touched(n) : NULL;
  return q ? q->key : 0;
}
static AzValue value(int what, int n) {
  const Row *q = what == HIT_ROW || what == HIT_CHOOSE ? touched(n) : NULL;
  bool heads = what == HIT_ROW && q && (q->line->kind == LINE_DAY || q->line->kind == LINE_NEW);   // whoever listens goes from day to day by these
  return (AzValue){.kind = heads ? AZ_HEADED : AZ_BUTTON, .on = what == HIT_CHOOSE && q && chosen_at(q->on, q->key) >= 0};
}

// ==== a frame ======================================================================================

// What was sent is the field's own words, moved: never faded in.
bool talk_flies(void) { return az_time() - took_off < LANDS && az_time() >= took_off; }
static void flies(TalkPage *p) {
  if (!p->flight.key) return;
  int n = find_row(p->id, p->flight.key);
  float t = (float)(az_time() - p->flight.since) / FLIES;
  if (n < 0) return (void)(p->flight.key = 0, az_more());
  az_more();
  if (rows[n].used != frame || t < 0) return;
  Row *q = rows + n;
  float since = t * FLIES, across = 1 - az_left(AZ_FEEL_SENT_ACROSS, since), up = 1 - az_left(AZ_FEEL_SENT_UP, since - .017f), there = clampf(since / LANDS, 0, 1);
  AzCorners round;
  Rect b = bubble_lift(q->bubble, &round), from = p->flight.from;
  Vec2 in = {};
  AzRich *words = bubble_words(q->bubble, &in);
  if (words && !q->line->photo_count && !q->line->item->m.media.source) {
    float x = mixf(from.x - in.x, q->at.x, across), y = mixf(from.y - in.y, q->at.y, up);
    bubble_draw_lifted(q->bubble, (Rect){x + b.x, y + b.y, b.w, b.h}, there);
    if (there >= 1) return;
    AzInk ink = ink_of(true);
    ink.ink = mix(theme.fg, there, ink.ink);
    return az_rich_draw(words, x + in.x, y + in.y, &ink, 1);
  }
  float scale = mixf(.25f, 1, up), x = mixf(from.x, q->at.x + b.x, across), y = mixf(from.y, q->at.y + b.y, up);
  int card = az_card_begin();
  bubble_draw_lifted(q->bubble, (Rect){0, 0, b.w, b.h}, there);
  az_card_end(card, (Rect){x - b.w, y - b.h, b.w * 3, b.h * 3}, 0, scale, (Vec2){x, y});
}

static void draws_down(TalkPage *p, float w, float foot) {    // the way down, and how much is there
  float in = p->down.at;
  if (in < .01f) return;
  int n = place_of(p), names = 0;
  for (int i = 0; i < p->fresh_count; i++) names += p->fresh[i].mention;
  float a = clampf(in, 0, 1), size = 44 * mixf(.6f, 1, in), x = text_right ? MARGIN + 22 : w - MARGIN - 22, y = p->h - foot - MARGIN - 22;
  az_behind((Rect){x - 30, y - 30, 60, 60});
  bar_piece((Rect){x - size / 2, y - size / 2, size, size}, HIT_DOWN, n, a);
  az_icon(AZ_CHEVRON_DOWN, x, y + 1, 16 * mixf(.6f, 1, in), fade(theme.fg, a));
  if (p->fresh_count) {
    const char *s = names ? say("@ %d", names) : p->fresh_count > 99 ? "99+" : say("%d", p->fresh_count);
    TextStyle t = {.size = sized(11), .weight = 700, .color = fade(theme.accent_fg, a), .flags = TEXT_CENTER | TEXT_DIGITS};
    float high_ = sized(11) + 9, wide = maxf(high_, az_text_width(s, t) + 10);
    az_fill((Rect){x - wide / 2, y - 20 - high_ / 2, wide, high_}, high_ / 2, fade(theme.accent, a));
    az_text(x, y - 20 + t.size * .355f, s, t);
  }
  if (a > .5f && !p->at_end) az_hot((Rect){x - 22, y - 30, 44, 52}, HIT_DOWN, n, p->has_back ? "Back to where you were" : names ? "Go to where you’re mentioned" : p->fresh_count == 1 ? "1 new message" : p->fresh_count ? say("%d new messages", p->fresh_count) : "Jump to the latest");
}
// What stands at the foot instead of the field: for several messages, or for what a search found.
static float draws_bar(TalkPage *p, float w, float h, float bottom, float alpha) {
  int at = place_of(p);
  float y = h - maxf(bottom, 12) - 52, m = y + 26, right = w - MARGIN - 4;
  Rect r = {MARGIN, y, w - 2 * MARGIN, 52};
  az_wash_out((Rect){0, y - 32, w, h - y + 32}, 24, theme.main, alpha, true);
  az_behind((Rect){0, y - 8, w, 68});
  bar_glass(r, 26, alpha);
  bool live = alpha > .5f && (p->choosing || p->found);
  az_icon(AZ_X, r.x + 26, m, 14, fade(theme.fg, alpha));
  if (live) az_hot((Rect){r.x + 4, y + 4, 44, 44}, HIT_CANCEL, at, p->choosing ? "Done choosing" : "Leave the search");
  TextStyle t = {.size = sized(15), .weight = 600, .color = fade(theme.fg, alpha), .flags = TEXT_DIGITS};
  if (p->choosing || !p->found) {
    static const struct { AzIcon icon; const char *name; } all[] = {{AZ_FORWARD, "Forward"}, {AZ_COPY, "Copy"}, {AZ_DOWNLOAD, SAVES_IT}, {AZ_TRASH, "Delete"}};
    t.max = right - 176 - r.x - 58;
    const char *s = say("%d chosen", p->chosen_count);
    az_text(r.x + 54, m + t.size * .355f, az_text_width(s, (TextStyle){.size = t.size, .weight = t.weight}) > t.max ? say("%d", p->chosen_count) : s, t);
    for (int i = 0; i < 4; i++) {
      float x = right - 44 * (3 - i) - 22, in = az_press(HIT_MANY, at << 8 | i);
      bool can = can_many(p, i);
      if (in > 0) az_fill((Rect){x - 20, m - 20, 40, 40}, 20, fade(theme.fg, .1f * in * alpha));
      az_icon(all[i].icon, x, m, 19, fade(i == MANY_DELETE ? theme.danger : theme.fg, (can ? 1 : .3f) * alpha));
      if (live) az_hot((Rect){x - 22, m - 22, 44, 44}, HIT_MANY, at << 8 | i, all[i].name);
    }
  } else {
    const Found *f = search_found(p->found);
    t.max = right - 88 - r.x - 60;
    az_text(r.x + 54, m + t.size * .355f, say("%d of %d%s", p->found_at + 1, f->count, f->more ? "+" : ""), t);
    for (int i = 0; i < 2; i++) {                             // up is further back
      float x = right - (i ? 66 : 22);
      bool can = i ? p->found_at + 1 < f->count : p->found_at > 0;
      if (az_press(HIT_FOUND, at << 8 | i) > 0) az_fill((Rect){x - 20, m - 20, 40, 40}, 20, fade(theme.fg, .1f * az_press(HIT_FOUND, at << 8 | i) * alpha));
      az_icon(i ? AZ_ARROW_UP : AZ_ARROW_DOWN, x, m, 17, fade(theme.fg, (can ? 1 : .3f) * alpha));
      if (live) az_hot((Rect){x - 22, m - 22, 44, 44}, HIT_FOUND, at << 8 | i, i ? "The one before" : "The next one");
    }
  }
  return h - y + GAP;
}
static void looks_ahead(TalkPage *p) {                        // a few rows on, both ways: what comes into sight is there
  AzSeen seen[SEEN];
  int n = az_long_seen(p->list, seen, SEEN);
  if (!n || !az_long_moves(p->list)) return;
  for (int way = -1; way <= 1; way += 2) {
    AzSeen from = seen[way < 0 ? 0 : n - 1];
    int count;
    const Line *const *l = lines_of(p, from.page, &count);
    for (int i = from.row + way, k = 0; i >= 0 && i < count && k < SOON; i += way, k++) {
      int at = find_row(p->id, l[i]->key);
      if (at >= 0) bubble_soon(rows[at].bubble);
    }
  }
}
// Whether its end is looked at: in front, with nothing over it. talk.c waits a moment then, and marks it as read.
static void says_looked_at(TalkPage *p) {
  bool now = p->current && !p->covered && p->looked && !p->jump && p->at_end && !az_sheets() && !az_lifted();
  if (now != p->looks_at) talk_look(p->talk, p->looks_at = now);
}

static struct { TalkPage *last; int count; double at; } drew;
static void draw_list(TalkPage *p, Rect view, float head, float foot) {
  if (framed != az_time()) framed = az_time(), frame++;
  looks_new(p, minf(view.w, WIDEST_LINE));
  if (p->flight.key && az_time() - p->flight.since >= FLIES) p->flight.key = 0;   // from this frame on its row draws it again
  sync(p);
  az_long_draw(p->list, view, head + TOP, foot + FOOT);
  p->jumps = false;
  bool end = az_long_at_end(p->list);
  if (p->from_new) {
    int n;
    const Line *const *l = lines_of(p, LIVE, &n);
    if (!end) forget_new(p), arrived(p, l, p->from_new == 1 ? 0 : index_of(l, n, p->from_new) + 1, n);
    p->from_new = 0;
  }
  if (end && !p->at_end) forget_new(p), p->has_back = false;
  p->at_end = end;
  seen_now(p);
}
static void draw(void *of, float w, float h, Rect safe) {
  TalkPage *p = of;
  double t = az_time();
  if (drew.at != t) drew = (typeof(drew)){.at = t};
  p->x = az_pane_at().x;
  drew.last = p, drew.count++;
  p->covered = az_covered();
  float bottom = h - safe.y - safe.h, cover = maxf(az_keyboard(), bottom);
  const Chat *r = room(p->room);
  bool writes = !(r && r->invite);
  Draft *d = draft(p->room, p->root);
  float bar = clampf(p->bar.at, 0, 1);
  if (p->w != w || p->h != h) {                               // how high the bars are is known before the first message is laid down: nothing moves after that
    p->w = w, p->h = h;
    int card = az_card_begin();
    p->head = head_draw(p->talk, w, safe, 1);
    p->foot = writes ? write_draw(p->talk, d, w, h, safe, 1) : bottom;
    az_card_end(card, (Rect){-2, -2, 0, 0}, 0, 1, (Vec2){});
    p->cover = cover;
  }
  // The list and what is written move as one. What the field grows by is known only once it is drawn: while it does, it is asked first, unseen.
  float foot = bar < 1 ? p->foot + (cover - p->cover) * (1 - bar) : p->foot, thought = foot;
  if (writes && bar <= 0 && p->grows) {
    int card = az_card_begin();
    foot = write_draw(p->talk, d, w, h, safe, 1);
    az_card_end(card, (Rect){-2, -2, 0, 0}, 0, 1, (Vec2){});
  }
  screen_high = h;
  az_fill((Rect){0, 0, w, h}, 0, theme.main);
  Rect view = {0, 0, w, h};
  az_hot(view, HIT_CANCEL, place_of(p), NULL);                // the ground: a tap there puts the keyboard away
  az_keyboard_follows((Rect){0, 0, w, h - foot});
  draw_list(p, view, p->head, foot);
  draws_day(p);
  draws_down(p, w, foot);
  float high = bottom;
  if (writes && bar < 1) {
    AzMark m = az_mark();
    high = write_draw(p->talk, d, w, h, safe, 1 - bar);
    if (p->choosing || p->found) az_unmark(m);
  }
  if (bar > 0) high = mixf(high, draws_bar(p, w, h, bottom, bar), bar);
  p->grows = fabsf(high - thought) > .01f;
  p->foot = high, p->cover = cover;
  if (writes) is_typed(p, draft_text(d));
  flies(p);
  p->head = head_draw(p->talk, w, safe, 1);
  burst_draw();
  looks_ahead(p);
  says_looked_at(p);
  if (!p->current && drew.count == 1) az_more();              // it is known in the next frame that nothing else was drawn in this one

  if (p->lit) {                                               // a message that was gone to is lit up for a moment
    float left = (float)(p->lit_since + FLASHES - t);
    if (left > 0) az_wake_in(left); else put_text(&p->lit, NULL), az_more();
  }
  if (p->tapped_key && t - p->tapped > TWICE) p->tapped_key = 0;
  bool rests = p->current && p->opened && !az_long_moves(p->list);
  if (rests && t - p->opened_at < 1) rests = false, az_wake_in((float)(p->opened_at + 1 - t));
  if (rests && !p->rests) aza_raise(work);
  p->rests = rests;
  p->looked = p->opened;
}
static bool step_list(TalkPage *p, float dt) { return az_long_step(p->list, dt); }
static bool step(void *of, float dt) {
  TalkPage *p = of;
  p->current = drew.count == 1 && drew.last == p;
  bool moving = step_list(p, dt);
  if (moving) p->rests = false;
  p->down.to = p->opened && p->looked && !p->at_end;
  p->bar.to = p->choosing || p->found;
  p->chooses.to = p->choosing;
  moving |= az_moves(&p->down, dt, AZ_FEEL_QUICK);
  if (!az_hand_down() && !az_window()) p->times.to = 0;
  moving |= az_moves(&p->times, dt, AZ_FEEL_ROW);
  moving |= az_moves(&p->bar, dt, AZ_FEEL_QUICK);
  moving |= az_moves(&p->chooses, dt, AZ_FEEL_ROW);
  Row *q = p->swipe.what ? touched(p->swipe.n) : NULL;
  return az_swipe_step(&p->swipe, dt, q ? q->key : 0) || moving;
}

// ==== there and gone ===============================================================================

static void let_go(TalkPage *p) {
  if (--p->refs) return;
  az_long_free(p->list);
  if (p->found) search_free(p->found);
  if (p->rich) az_rich_drop(p->rich);
  for (int i = 0; i < p->live_count; i++) aza_snap_drop(p->live[i]);
  free(p->live);
  free(p->fresh), free(p->jump), free(p->lit), free(p->shown), free(p->room), free(p->root), free(p);
}
static void gone(void *of) {
  TalkPage *p = of;
  if (p->gone) return;
  if (!p->peek) {
    if (p->looks_at) talk_look(p->talk, false);
    drafts_flush();
    talk_typing(p->talk, false);
    if (p->looked && !p->at_end) left_[left_next++ & (LEFT - 1)] = (typeof(*left_)){p->id, p->newest, az_long_spot(p->list)};
  }
  if (p->rich) az_choose_end();
  ends_choosing(p);
  p->gone = true;
  for (int i = want_count; i--;)
    if (wants[i].p == p) aza_snap_drop(wants[i].line), memmove(wants + i, wants + i + 1, (size_t)(--want_count - i) * sizeof *wants);
  for (int i = 0; i < PAGES; i++)
    if (open_[i] == p) open_[i] = NULL;
  for (int i = 0; i < ROWS; i++)
    if (rows[i].on == p) rows[i].on = NULL;                   // what was laid out stays, for when it is opened again
  talk_close(p->talk);
  let_go(p);
}
static void may_pin(void *of, const char *problem, const AzaJson *answer) {
  TalkPage *p = of;
  if (alive(p)) p->can_pin = !problem && aza_json_true(aza_json_get(answer, "canPin"));
  let_go(p);
}
static TalkPage *new_page(const char *id, const char *root, bool peek) {
  TalkPage *p = calloc(1, sizeof *p);
  p->room = strdup(id);
  put_text(&p->root, root);
  p->id = aza_hash(aza_str(say("%s\n%s", id, root ? root : "")));
  p->peek = peek;
  p->refs = 1;
  p->measured = LIVE;
  p->at_end = true;
  p->talk = talk_open(id, root ? TALK_THREAD : TALK_ROOM, root);
  p->list = az_long_new((AzLongOf){its_pages, its_page, its_tall, its_rows, its_key, its_high, its_draw, its_near, its_mark, .went = its_went, .measured = its_measured, .floats = its_floats, .of = p});
  for (int i = 0; i < PAGES; i++)
    if (!open_[i]) return open_[i] = p;
  return p;
}
AzPage talk_page_new(const char *id, const char *root, const char *event) {
  TalkPage *p = new_page(id, root, false);
  if (event) talk_page_go(p, event);
  if (handed.s && !root && !strcmp(handed.room, id)) takes_search(p, handed.s, handed.at), handed.s = NULL;
  if (!root) {
    p->refs++;
    AzaBuf b = {};
    aza_json_put_text(&(AzaJsonOut){.buf = &b}, id);
    ask("permissions", b.at, may_pin, p);
    aza_free(&b);
  }
  return (AzPage){.name = "Conversation", .draw = draw, .step = step, .gone = gone, .of = p};
}
const char *talk_page_room(const void *of) { return ((const TalkPage *)of)->room; }
const char *talk_page_root(const void *of) { return ((const TalkPage *)of)->root; }

// ---- a look at it, from the list of chats
struct Peek { TalkPage *p; };
Peek *peek_new(const char *id) {
  Peek *k = calloc(1, sizeof *k);
  k->p = new_page(id, NULL, true);
  return k;
}
void peek_free(Peek *k) {
  if (!k) return;
  gone(k->p);
  free(k);
}
bool peek_step(Peek *k, float dt) { return step_list(k->p, dt); }
void peek_draw(Peek *k, Rect r, float alpha) {
  TalkPage *p = k->p;
  const Chat *c = room(p->room);
  AzMark before = az_mark();
  int card = az_card_begin();
  az_fill((Rect){0, 0, r.w, r.h}, 0, fade(theme.main, alpha));
  p->w = r.w, p->h = r.h, p->head = 56;
  draw_list(p, (Rect){0, 0, r.w, r.h}, 56, 0);
  kit_melt((Rect){0, 0, r.w, 80}, 8, theme.main, false);
  if (c) {
    avatar((Rect){MARGIN, 12, 32, 32}, c->face, c->name, c->dm && c->with ? c->with : c->id, alpha);
    kit_text(MARGIN + 42, 28 + sized(17) * .355f, c->name, 17, 600, fade(theme.fg, alpha), r.w - MARGIN * 2 - 42);
  }
  az_card_end(card, r, CORNER, 1, (Vec2){r.x, r.y});
  az_unmark(before);
  p->looked = p->opened;
}

static void ended(void) {                                     // the account is over: nothing of it is kept
  for (int i = 0; i < ROWS; i++) empty_row(rows + i);
  memset(left_, 0, sizeof left_);
  forget_doomed();
  aza_snap_drop(later.item);
  later = (typeof(later)){};
}
static bool step_all(float dt, double now) {
  bool moving = burst_step(dt);
  return held_step(dt) || moving;
}
void talk_start(void) {
  if (!work) {
    work = aza_signal_new(), soon = aza_signal_new();
    works_begin();
  }
  ui_part(&(Part){.from = IN_TALK, .act = act, .hold = hold, .grab = grab, .which = which, .value = value, .step = step_all, .actions = actions, .acted = acted});
  when_ended(ended);
}
