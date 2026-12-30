// What the sheets that ask for something have in common: verifying, a new chat, choosing chats, a photo before it is sent (verify.c, newchat.c, pick.c, attachment.c). One ground, one
// way out at the head, one filled button at the foot, rows of people and chats that are the same everywhere.
#pragma once
#include "chats.h"
#include "rich.h"

enum { SHEET_HEAD = 72, SHEET_PAD = 16, SHEET_FACE = 40 };    // the bar's; from a card's edge to what is in it; a picture in a row
static inline Color sheet_ground(void) { return theme.sunken; }
static inline Color sheet_card(void) { return theme.dark ? mix(theme.sunken, .085f, WHITE) : theme.main; }
static inline void sheet_begin(float w, float h) {
  mirror_wide = w;
  az_fill((Rect){0, 0, w, h + 128}, 0, sheet_ground());       // and past its foot: it can be pulled up a little
}

// A paragraph in the middle whose lines are about as long as each other: no word is left alone on the last one.
static inline float sheet_words(float x, float y, float w, const char *text, float size, float weight, Color c) {
  float high = kit_words(0, 0, w, text, size, weight, (Color){}, true), least = w * .4f, most = w;
  if (c.a <= 0 || !high) return high;
  for (int i = 0; i < 6 && high > sized(size) * 1.5f; i++) {
    float half = (least + most) / 2;
    if (kit_words(0, 0, half, text, size, weight, (Color){}, true) > high + .5f) least = half;
    else most = half;
  }
  return kit_words(x + (w - most) / 2, y, most, text, size, weight, c, true);
}

// ---- the head: what has scrolled that far melts away under it. `turned`: from the × to the way back, one going before the other comes
static inline void sheet_bar(float w, const char *title, float titled, float turned, float scrolled, int what) {
  az_wash_out((Rect){0, 0, w, SHEET_HEAD + 24}, SHEET_HEAD * .5f, sheet_ground(), clampf(scrolled / 16, 0, 1), false);
  float m = SHEET_PAD + BAR / 2, x = MARGIN + BAR / 2, k = clampf(fabsf(turned * 2 - 1), 0, 1);
  bool back = turned > .5f;
  az_behind(flip((Rect){MARGIN - 8, SHEET_PAD - 8, BAR + 16, BAR + 16}));
  az_glass_button(flip_x(x), m, BAR / 2, back ? text_right ? AZ_RIGHT : AZ_LEFT : AZ_CLEAR, (back ? 18 : 14) * mixf(.5f, 1, k), 1, back ? what + 1 : what, back ? "Back" : "Close");
  if (!title || titled <= 0) return;
  TextStyle t = {.size = sized(17), .weight = 600, .color = fade(theme.fg, titled), .flags = TEXT_CENTER, .max = w - 2 * (MARGIN + BAR + GAP)};
  while (t.size > 13 && az_text_width(title, t) > t.max) t.size -= .5f;
  az_text(w / 2, m + t.size * .355f, title, t);
  if (titled > .5f) az_head((Rect){MARGIN + BAR + GAP, SHEET_PAD, t.max, BAR}, title);
}

// ---- the foot: the one thing to do, where the thumb is. `in`: how far it has come up
static inline float sheet_pill_high(void) { return maxf(50, sized(17) + 26); }
static inline float sheet_foot(float h, Rect safe) {          // how much of the sheet it keeps for itself
  static float rests = 34;
  if (az_keyboard() <= 0) rests = h - safe.y - safe.h;
  Stands s = kit_stands(h - safe.y - safe.h, rests);
  return h - safe.y - safe.h + s.over + sheet_pill_high();
}
static inline void sheet_do(float w, float h, Rect safe, const char *text, bool can, float in, int what) {
  if (in <= .004f) return;
  float high = sheet_pill_high(), foot = sheet_foot(h, safe), side = MARGIN + 12, down = (1 - in) * (foot + 16);
  az_wash_out((Rect){0, h - foot - 36 + down, w, foot + 36}, foot * .6f, sheet_ground(), clampf(in, 0, 1), true);
  az_hot((Rect){0, h - foot - 8 + down, w, foot + 8}, AZ_SHEET, 0, "");   // no row is touched through it
  kit_pill((Rect){side, h - foot + down, w - 2 * side, high}, AZ_NONE, text, PILL_FIRST, can, 1, what, 0);
}

// ---- where something is looked for: on the sheet itself, no glass
static inline float sheet_find_high(void) { return maxf(BAR, sized(17) + 27); }
static inline void sheet_find(float w, const char *id, const char *text, const char *hint, int what, int ends) {
  float high = sheet_find_high(), m = SHEET_HEAD + high / 2, x = MARGIN + SHEET_PAD, tx = x + 28, right = w - MARGIN - (*text ? 44 : SHEET_PAD), foot = m + sized(17) * .355f;
  put_fill((Rect){MARGIN, SHEET_HEAD, w - 2 * MARGIN, high}, high / 2, sheet_card());
  put_icon(AZ_SEARCH, x + 9, m, 17, theme.subtle);
  TextStyle t = set(17, 400, theme.fg);
  t.max = right - tx;
  bool typing = az_typing_is(id);
  float fits = 17;
  while (!*text && fits > 13 && az_text_width(hint, set(fits, 400, theme.fg)) > t.max) fits -= .5f;   // a little smaller rather than cut off
  if (!*text) put_words(tx, foot, hint, fits, 400, theme.subtle, t.max);
  else if (!typing) put_text(tx, foot, text, t);
  if (typing) t.flags = text_right ? TEXT_RIGHT : 0, az_field(flip_x(tx), foot, az_typed(), t);
  put_hot((Rect){MARGIN, SHEET_HEAD, w - 2 * MARGIN, high}, what, 0, hint);
  if (!*text) return;
  float side = 20 * (1 - .12f * az_sprung(ends, 0)), cx = w - MARGIN - 22;
  put_fill((Rect){cx - side / 2, m - side / 2, side, side}, side / 2, fade(theme.fg, .16f));
  put_icon(AZ_CLEAR, cx, m, side * .45f, fade(theme.fg, .8f));
  put_hot((Rect){cx - 22, m - 22, 44, 44}, ends, 0, "Clear");
}
static inline float sheet_top(void) { return SHEET_HEAD + sheet_find_high() + 16; }   // where the list under it begins

// ---- a card, and what is said over it
static inline float sheet_said(float x, float y, float w, const char *title, float a) {   // gives back where the card begins
  if (!title || !*title) return y;
  float line = sized(13) * 1.3f;
  put_words(x + SHEET_PAD, y + line * .78f, title, 13, 600, fade(theme.subtle, a), w - 2 * SHEET_PAD);
  if (a > .5f) az_head(flip((Rect){x, y, w, line}), title);
  return y + line + GAP;
}
static inline void sheet_ground_of(float x, float y, float w, float high, float a) {
  if (high > 0) put_fill((Rect){x, y, w, high}, minf(CORNER, high / 2), fade(sheet_card(), a));
}

// ---- a row of somebody, or of a chat
typedef struct {
  const char *name, *under, *face, *id, *words, *end;         // words: what was looked for; end: said at its end
  bool space, first, off;
  float marks, on;                                            // marks: how far the circle at its end has come; on: how far it is ticked
  Color tint;                                                 // of `end`
  float gone;                                                 // its picture is somewhere else for now
} Who;
static inline float who_high(void) { return maxf(56, sized(17) * 1.25f + sized(13) * 1.25f + 14); }
static inline void who_tick(float x, float m, float d, float on, float a) {   // an empty ring that fills; the tick comes with it, no second sign over the first
  float k = clampf(on, 0, 1);
  if (k < 1) az_stroke((Rect){flip_x(x) - d / 2 + 1, m - d / 2 + 1, d - 2, d - 2}, d / 2, 1.5f, fade(theme.subtle, .6f * a * (1 - k)));
  if (k <= 0) return;
  float s = d * mixf(.4f, 1, on);
  az_fill((Rect){flip_x(x) - s / 2, m - s / 2, s, s}, s / 2, fade(theme.accent, a * k));
  az_icon(AZ_CHECK, flip_x(x), m + .5f, d * .54f * on, fade(theme.accent_fg, a * k));
}
static inline void who_row(Rect r, const Who *p, float a, int what, int n, const char *said) {
  float m = r.y + r.h / 2, in = az_press(what, n), x = r.x + SHEET_PAD, right = r.x + r.w - SHEET_PAD, tx = x + SHEET_FACE + 12, dim = a * (p->off ? .4f : 1);
  if (!p->first) put_fill((Rect){tx, r.y, right - tx, .5f}, 0, fade(theme.line, a));
  if (in > .004f) put_fill((Rect){r.x + 4, r.y + 3, r.w - 8, r.h - 6}, minf(22, r.h / 2), fade(theme.active, in * a));
  put_face((Rect){x, m - SHEET_FACE / 2, SHEET_FACE, SHEET_FACE}, p->face, p->name, p->id, p->space, dim * (1 - p->gone));
  if (p->marks > .01f) who_tick(right - 12, m, 24 * mixf(.5f, 1, p->marks), p->on, a * clampf(p->marks, 0, 1)), right -= 36 * clampf(p->marks, 0, 1);
  if (p->end && *p->end) {
    TextStyle t = set(17, 400, fade(p->tint.a > 0 ? p->tint : theme.subtle, dim));
    t.max = (right - tx) * .4f, t.flags = TEXT_RIGHT;
    float wide = minf(az_text_width(p->end, (TextStyle){.size = t.size, .weight = t.weight}), t.max);
    put_text(right, m + t.size * .355f, p->end, t);
    right -= wide + 12;
  }
  float room = maxf(right - tx, 16), one = sized(17) * 1.25f, two = p->under && *p->under ? sized(13) * 1.25f + 1 : 0, top = m - (one + two) / 2;
  bool looks = p->words && *p->words;
  AzRich *name = marked(p->name, &(Marked){.words = p->words, .size = 17, .weight = 400, .lines = 1, .width = room, .ink = looks ? theme.muted : theme.fg, .lit = theme.fg});
  AzInk ink = ink_of(false);
  ink.ink = theme.fg;
  Vec2 size = az_rich_size(name);
  az_rich_draw(name, text_right ? mirror_wide - tx - size.x : tx, top + (one - size.y) / 2, &ink, dim);
  if (two) put_words(tx, top + one + 1 + sized(13) * .95f, p->under, 13, 400, fade(theme.subtle, dim), room);
  if (a > .5f && !p->off) put_hot(r, what, n, said);
}
// What stands still over a list: the ground down to `to`, and a little further melting away, once something has gone under it.
static inline void sheet_melt(float w, float to, float scrolled) { az_wash_out((Rect){0, 0, w, to + 20}, to - 8, sheet_ground(), clampf(scrolled / 16, 0, 1), false); }
