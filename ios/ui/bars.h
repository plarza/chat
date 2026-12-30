// The glass that floats over a conversation: the pieces of its head, and the card one writes in (head.c, write.c).
#pragma once
#include "app.h"

#define COUNTED(a) (int)(sizeof(a) / sizeof *(a))

// What is long and up to 76 points high is a capsule (draw.c), so a card that grows past that goes on from there: from a capsule's end to a card's corner.
static inline float bar_round(float high) { return high <= 76 ? high / 2 : mixf(31.6f, CORNER * .85f, ease(high, 76, 192)); }
static inline void bar_glass(Rect r, float round, float alpha) {
  if (alpha <= .004f) return;
  if (alpha < .4f) az_fill(r, round, fade(theme.floating, .9f * alpha));   // glass can't fade: what comes or goes is its colour alone
  else az_glass(r, round, (Glass){.kind = theme.dark ? GLASS_DARK : GLASS_LIGHT, .tint = theme.dark ? (Color){} : (Color){0, 0, 0, .014f}});   // as the system's is: no colour of ours over it and no line round it, or nothing is seen through it and its rim has no light
}
// The same as something to touch: it gives a little under the finger.
static inline Rect bar_piece(Rect r, int what, int n, float alpha) {
  float in = az_sprung(what, n), by = 1.5f * in;
  Rect to = {r.x + by, r.y + by, r.w - 2 * by, r.h - 2 * by};
  bar_glass(to, to.h / 2, alpha);
  float lit = az_press(what, n);
  if (lit > .004f) az_fill(to, to.h / 2, fade(theme.fg, .08f * lit * alpha));
  return to;
}
