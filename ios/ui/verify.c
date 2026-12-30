// Verifying: asked, asking, seven emoji, a code to show and one to read, and how it ended. A page of the menu, so that it comes over whatever is there, the settings too.
//
// What says yes to another device is dead for a moment after it appears: a second touch meant for what stood there before does nothing.
#include "settings.h"
#include <stdio.h>
#include <stdlib.h>

enum { VER_DO = IN_VERIFY, VER_NOT, VER_SCAN, VER_LEAVE, VER_READ };
static const float SETTLES = 1.024f, TOP = 8, FOOT = 12, CODE = 216;
static bool up;
static TrustStep last;
static Spring in = {1, 1, 0};                                 // what is said now, once the step is another
static double since;
static struct { int side, length; uint64_t of; uint8_t dark[QR_SIDE * QR_SIDE]; } code;

typedef struct {
  AzIcon icon;
  const char *title, *text, *first, *second;                  // first: goes on; second: the way out
  Color tint;
  bool waits;                                                 // `first` only after a moment
} Says;
static Says says(const Trust *t) {
  static const char NOTHING[] = "Nothing changed. You can try again from Settings.";
  switch (t->step) {
  case TRUST_ASKED:
    if (t->person) return (Says){AZ_SHIELD, say("%s wants to verify", t->asker), "You compare emoji with them, so that both know who they are writing to.", "Continue", "Ignore", {}, true};
    return (Says){AZ_SHIELD, "Verification request", say("%s is asking to be verified. Continue if it’s yours.", t->asker), "Continue", "Ignore", {}, true};
  case TRUST_ASKING: return (Says){AZ_MONITOR_SMARTPHONE, "Open Chat on another device", "Accept the request there to continue.", NULL, "Cancel", {}, false};
  case TRUST_READY:
    if (t->qr_length) return (Says){AZ_NONE, "Scan this with the other device", "Or compare emoji: both will show the same when it’s really you.", "Show emoji", "Cancel", {}, false};
    return (Says){AZ_SMILE, "Compare emoji", "Both devices will show the same emoji when it’s really you.", "Show emoji", "Cancel", {}, false};
  case TRUST_EMOJI: return (Says){AZ_SHIELD_CHECK, "Do these match?", "Check they show in the same order on your other device.", "They match", "They don’t match", {}, true};
  case TRUST_NUMBERS: return (Says){AZ_HASH, "Do these match?", "Check they show in the same order on your other device.", "They match", "They don’t match", {}, true};
  case TRUST_SCANNED: return (Says){AZ_QR, "Does the other device say it worked?", "It has just read the code from this screen. If it wasn’t yours, say no.", "Yes", "No", {}, true};
  case TRUST_DONE:
    return (Says){AZ_BADGE_CHECK, "Verified", t->person ? "You’ll be told if their identity ever changes." : *t->asker ? say("%s can now read your encrypted messages.", t->asker) : "This device can read your encrypted messages.", "Done", NULL, theme.success, false};
  case TRUST_CANCELLED: return (Says){AZ_OCTAGON_X, "Verification cancelled", NOTHING, *t->asker ? NULL : "Try again", "Close", theme.danger, false};
  case TRUST_LATE: return (Says){AZ_CLOCK, "Nobody answered in time", NOTHING, *t->asker ? NULL : "Try again", "Close", theme.danger, false};
  case TRUST_DIFFERS: return (Says){AZ_OCTAGON_X, "They didn’t match", "Nothing was verified. If it happens again, look through your sessions for one that isn’t yours.", NULL, "Close", theme.danger, false};
  case TRUST_FAILED: return (Says){AZ_OCTAGON_X, "Verification failed", NOTHING, *t->asker ? NULL : "Try again", "Close", theme.danger, false};
  default: return (Says){AZ_HOURGLASS, "Waiting for the other device", "", NULL, "Cancel", {}, false};
  }
}

// ---- the code: only the theme's two furthest colours, always dark on light: not every camera reads the other way
static void read_code(const Trust *t) {
  if (code.of == t->turn && code.length == t->qr_length) return;
  code.of = t->turn;
  code.length = t->qr_length;
  code.side = qr_make(t->qr, t->qr_length, code.dark);
}
static void code_draw(float x, float y, float a) {
  if (!code.side) return;
  Color light = theme.dark ? theme.fg : theme.main, dark = theme.dark ? theme.main : theme.fg;
  float each = floorf((CODE - 24) / code.side * 3) / 3, all = each * code.side, x0 = roundf((x + (CODE - all) / 2) * 3) / 3, y0 = roundf((y + (CODE - all) / 2) * 3) / 3;
  az_fill((Rect){x, y, CODE, CODE}, 20, fade(light, a));
  az_stroke((Rect){x, y, CODE, CODE}, 20, 1, fade(theme.line, a));
  for (int j = 0; j < code.side; j++)
    for (int i = 0, from = -1; i <= code.side; i++) {
      bool on = i < code.side && code.dark[j * code.side + i];
      if (on && from < 0) from = i;
      if (!on && from >= 0) az_fill((Rect){x0 + from * each, y0 + j * each, (i - from) * each, each}, 0, fade(dark, a)), from = -1;
    }
}

// ---- laid out once for its height and once to be seen: the same lines do both
static float body(Rect r, float a, bool live, bool draw) {
  const Trust *t = trust();
  Says s = says(t);
  float y = r.y + TOP, mid = r.x + r.w / 2, side = r.x + 8, w = r.w - 16, show = draw ? a : 0;
  if (t->qr_length && t->step == TRUST_READY) {
    if (draw) {
      read_code(t);
      code_draw(mid - CODE / 2, y, a);
      az_hot((Rect){mid - CODE / 2, y, CODE, CODE}, VER_READ, 100, "Verification QR code");
    }
    y += CODE + 20;
  } else {
    if (draw) az_icon(s.icon, mid, y + 22, 40, fade(s.tint.a ? s.tint : theme.accent, a));
    y += 44 + 14;
  }
  float from = y;
  y += kit_words(side, y, w, s.title, 22, 700, fade(theme.fg, show), true);
  if (*s.text) y += 6 + kit_words(side, y + 6, w, s.text, 15, 430, fade(theme.muted, show), true);
  if (draw) az_hot((Rect){side, from, w, y - from}, VER_READ, 101, say("%s. %s", s.title, s.text));   // to be read out: touched, it does nothing

  if (t->step == TRUST_EMOJI) {                               // rows of four, the last centred under them
    float cell = minf(84, w / 4), size = 40, high = size + 8 + sized(14) + 18;
    y += 24;
    for (int i = 0; i < t->emoji_count; i++) {
      int row = i / 4, in_row = t->emoji_count - row * 4 > 4 ? 4 : t->emoji_count - row * 4;
      float x = mid + (i % 4 - (in_row - 1) / 2.f) * cell, top = y + row * high;
      if (!draw) continue;
      kit_emoji(t->emoji[i].symbol, x, top + size / 2, size, a);
      TextStyle u = {.size = sized(12), .weight = 520, .color = fade(theme.muted, a), .flags = TEXT_CENTER};
      while (u.size > 8 && az_text_width(t->emoji[i].name, u) > cell - 4) u.size -= .5f;
      u.max = cell - 2;
      az_text(x, top + size + 8 + sized(10), t->emoji[i].name, u);
      az_hot((Rect){x - cell / 2, top - 4, cell, high - 10}, VER_READ, i, say("%d, %s", i + 1, t->emoji[i].name));
    }
    y += (t->emoji_count + 3) / 4 * high - 18;
  } else if (t->step == TRUST_NUMBERS) {
    y += 24;
    TextStyle u = {.size = 34, .weight = 620, .color = fade(theme.fg, a), .flags = TEXT_CENTER | TEXT_DIGITS};
    const char *all = say("%d  %d  %d", t->numbers[0], t->numbers[1], t->numbers[2]);
    while (u.size > 17 && az_text_width(all, u) > w) u.size -= .5f;
    if (draw) az_text(mid, y + 32, all, u), az_hot((Rect){side, y, w, 44}, VER_READ, 102, all);
    y += 44;
  }
  y += 28;
#define BUTTON(icon, text, kind, can, what)                                               \
  do {                                                                                    \
    if (draw) kit_pill((Rect){side, y, w, 48}, icon, text, kind, can, a, live && (can) ? what : 0, 0); \
    y += 48 + GAP;                                                                        \
  } while (0)
  bool settled = !s.waits || az_time() - since > SETTLES;
  if (draw && !settled) az_wake_in(SETTLES - (float)(az_time() - since) + .01f);
  if (s.first) BUTTON(AZ_NONE, s.first, PILL_FIRST, settled, VER_DO);
  if (t->step == TRUST_READY) BUTTON(AZ_QR, "Scan the other device’s code", PILL, true, VER_SCAN);
  if (s.second) BUTTON(AZ_NONE, s.second, PILL, true, VER_NOT);
#undef BUTTON
  return y - GAP + FOOT - r.y;
}

static float wide = 361;
static void rows(const char *page) {
  AzRow r = {.kind = AZ_ROW_DRAWN, .id = "verify", .title = "", .value = "", .detail = "", .art = "", .bare = true, .high = body((Rect){0, 0, wide, 0}, 0, false, false)};
  az_menu_rows(page, &r, 1);
}
static void drawn(const char *page, const char *id, Rect r, float a, bool live) {
  if (fabsf(r.w - wide) > .5f) wide = r.w, menu_again();
  TrustStep now = trust()->step;
  if (now == TRUST_NONE) return;                              // it is on its way out
  if (now != last) {
    last = now;
    since = az_time();
    in = (Spring){0, 1, 0};
    az_more();
  }
  body(r, a * clampf(in.at, 0, 1), live, true);
}

// ==== what is done =================================================================================

static void stops(void *of, bool yes) {
  if (yes) az_menu_leave("verify");
}
// Leaving it ends it on the other device too: that is asked, once a hand wants to while it is still going on.
static bool holds(const char *page, bool tried) {
  switch (trust()->step) {
  case TRUST_NONE: case TRUST_DONE: case TRUST_CANCELLED: case TRUST_LATE: case TRUST_DIFFERS: case TRUST_FAILED: return false;
  default: break;
  }
  if (tried) az_ask(&(AzAsk){.title = "Stop verifying?", .text = "The other device is told, and nothing is verified.", .yes = "Stop", .no = "Go on", .red = true, .did = stops});
  return true;
}

static void scanned(void *of, const void *bytes, size_t length) {
  if (bytes) trust_scan(bytes, length);
}
static void act(AzHot h, float x, float y) {
  const Trust *t = trust();
  if (h.what == VER_SCAN) {
    if (t->step == TRUST_READY) host_scan(scanned, NULL);
    return;
  }
  if (h.what != VER_DO && h.what != VER_NOT) return;
  bool yes = h.what == VER_DO;
  if (yes && says(t).waits && az_time() - since < SETTLES) return;
  switch (t->step) {
  case TRUST_ASKED:
    if (yes) return trust_accept();
    break;
  case TRUST_READY:
    if (yes) return trust_emoji();
    break;
  case TRUST_EMOJI:
  case TRUST_NUMBERS: return trust_matches(yes);
  case TRUST_SCANNED: return trust_scanned(yes);
  case TRUST_CANCELLED:
  case TRUST_LATE:
  case TRUST_FAILED:
    if (yes) return trust_ask();
    break;
  default: break;
  }
  az_menu_leave("verify");
}
static bool step(float dt, double now) {
  if (up && !az_menu_has("verify")) {                         // left, however that was: with it goes what it was about
    up = false;
    last = TRUST_NONE;
    code.of = 0;
    aza_wipe(code.dark, sizeof code.dark);
    trust_end();
  }
  return up && az_moves(&in, dt, AZ_FEEL_QUICK);
}
static void shows(void) {
  if (up && az_menu_has("verify")) return;
  az_hand_ends();
  az_type_end();
  write_focus(false);
  az_menu_open("verify", "Verification");
  up = true;
}
void open_verification(void) {
  if (trust()->step == TRUST_NONE) trust_ask();
  else shows();
}
void verify_start(void) {
  trust_shows = shows;
  menu_pages(&(MenuPages){.page = "verify", .rows = rows, .drawn = drawn, .holds = holds});
  ui_part(&(Part){.from = IN_VERIFY, .act = act, .step = step});
}
