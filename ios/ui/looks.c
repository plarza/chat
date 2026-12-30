// What of the settings can't be said in a row: how messages will look, themes, colours, icons, and what a finger does.
#define Rect AppleRect                                        // it has one of its own
#include <CoreFoundation/CoreFoundation.h>
#undef Rect
#include "settings.h"
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

static bool same(const char *a, const char *b) { return !strcmp(a ? a : "", b ? b : ""); }
void hex_of(Color c, char out[8]) {
#define BYTE(v) ((unsigned)lroundf(clampf(v, 0, 1) * 255))
  snprintf(out, 8, "#%02x%02x%02x", BYTE(c.r), BYTE(c.g), BYTE(c.b));
}
static Color rim(float a) { return fade(theme.dark ? WHITE : BLACK, (theme.dark ? .16f : .10f) * a); }   // round a colour that may be the ground's own

// ==== one of a few =================================================================================

static const float EDGE = 16;                                 // from a card to what stands on it
static Spring thumbs[16];
static int parts_on[16];

static const struct { const char *title, *names[3]; } PART[PARTS] = {
    [PART_MODE] = {"Mode", {"System", "Light", "Dark"}}, [PART_ROWS] = {"Style", {"Bubbles", "Rows"}}, [PART_GROUPS] = {"Groups", {"All", "Mentions", "Off"}},
    [PART_DMS] = {"Direct messages", {"All", "Mentions", "Off"}}, [PART_WAY] = {"Swipe direction", {"Left", "Right"}}};
static TextStyle words(float size, float weight, Color c) { return (TextStyle){.size = sized(size), .weight = weight, .color = c}; }
static float line_of(float m, float size) { return m + sized(size) * .355f; }   // the baseline of words whose capitals have their middle there
typedef struct { int count; float size, high, wide[3], all; bool under; } Fits;   // wide: each, as its word wants it; under: they stand below their title, all alike, as large text wants it
static Fits part_fits(float w, int g) {
  Fits f = {.size = sized(14), .high = maxf(32, sized(28))};
  for (; f.count < 3 && PART[g].names[f.count]; f.count++) f.all += f.wide[f.count] = maxf(az_text_width(PART[g].names[f.count], (TextStyle){.size = f.size, .weight = 590}) + 20, 44);
  f.under = f.all + az_text_width(PART[g].title, words(17, 400, WHITE)) + 12 + 2 * EDGE > w;
  if (!f.under) return f;
  f.all = w - 2 * EDGE;
  for (int i = 0; i < f.count; i++) {
    f.wide[i] = f.all / f.count;
    while (f.size > 10.5f && az_text_width(PART[g].names[i], (TextStyle){.size = f.size, .weight = 590}) + 8 > f.wide[i]) f.size -= .5f;
  }
  return f;
}
float parts_high(float w, int g) {
  Fits f = part_fits(w, g);
  return f.under ? 12 + sized(24) + 6 + f.high + 14 : maxf(52, f.high + 20);
}
void parts_draw(Rect r, int g, int on, bool can, float a, bool live) {
  Fits f = part_fits(r.w, g);
  float m = f.under ? r.y + r.h - 14 - f.high / 2 : r.y + r.h / 2, from[4] = {};
  a *= can ? 1 : .38f;
  TextStyle title = words(17, 400, fade(theme.fg, a));
  title.max = r.w - 2 * EDGE;
  az_text(r.x + EDGE, line_of(f.under ? r.y + 12 + sized(12) : m, 17), PART[g].title, title);
  Rect track = {r.x + r.w - EDGE - f.all, m - f.high / 2, f.all, f.high};
  az_fill(track, f.high / 2, fade(theme.fg, (theme.dark ? .12f : .07f) * a));
  for (int i = 0; i < f.count; i++) from[i + 1] = from[i] + f.wide[i];
  Spring *s = thumbs + g;
  if (parts_on[g] != on + 1) {                                // the first time it stands where it is
    if (!parts_on[g]) *s = (Spring){(float)on, (float)on, 0};
    s->to = (float)on;
    parts_on[g] = on + 1;
    az_wake();
  }
  if (on >= 0) {                                              // it is as wide as what it is on, and between two as wide as is between them
    float k = 1 - .04f * az_press(SET_PART, g << 4 | on), at = clampf(s->at, 0, f.count - 1), part = at - floorf(at);
    int i = (int)at, j = i + 1 < f.count ? i + 1 : i;
    Rect t = {track.x + mixf(from[i], from[j], part) + 2, track.y + 2, mixf(f.wide[i], f.wide[j], part) - 4, f.high - 4};
    t = (Rect){t.x + t.w * (1 - k) / 2, t.y + t.h * (1 - k) / 2, t.w * k, t.h * k};
    if (!theme.dark) az_shadow((Rect){t.x, t.y + 1, t.w, t.h}, t.h / 2, 4, fade(BLACK, .12f * a));
    az_fill(t, t.h / 2, fade(theme.dark ? mix(theme.floating, .24f, theme.fg) : theme.floating, a));
  }
  for (int i = 0; i < f.count; i++) {
    float x = track.x + from[i], near = on < 0 ? 0 : clampf(1 - fabsf(s->at - i), 0, 1);
    az_text(x + f.wide[i] / 2, m + f.size * .355f, PART[g].names[i],
            (TextStyle){.size = f.size, .weight = 560, .color = fade(mix(theme.muted, near, theme.fg), a * (1 - .4f * az_press(SET_PART, g << 4 | i))), .flags = TEXT_CENTER});
    float high = maxf(f.high + 12, 50);
    if (live && can) az_hot((Rect){x, m - high / 2, f.wide[i], high}, SET_PART, g << 4 | i, say("%s: %s", PART[g].title, PART[g].names[i]));
  }
}

// ==== colours ======================================================================================
// Eight: what there is without choosing, six that are plainly not one another, and any other from the system's picker.

static const char *const HUES[] = {"p:red", "p:orange", "p:yellow", "p:green", "p:blue", "p:purple", "p:pink"}, *const HUE_NAMES[] = {"Red", "Orange", "Yellow", "Green", "Blue", "Purple", "Pink"};
enum { DOTS = 8, OWN = DOTS - 1 };
static int left_out[INK_NAME + 1];                            // of the seven hues, the one that is what there is without choosing; else the last
static int across(float w) { return w / DOTS >= 38 ? DOTS : DOTS / 2; }
float swatches_high(float w) { return DOTS / across(w) * 48 + 16; }
static int name_on = -1;                                      // of INK_NAME, whose choice isn't one of `looks`
static int hue(int which, int i) { return i - 1 + (i - 1 >= left_out[which]); }
const char *swatch_choice(int which, int i) { return !i ? "theme" : i < OWN ? HUES[hue(which, i)] : NULL; }
static int swatch_of(int which, const char *choice) {
  for (int i = 0; i < OWN; i++)
    if (same(choice ? choice : "theme", swatch_choice(which, i))) return i;
  return OWN;
}
static bool swatch_on(int which, int i) { return swatch_of(which, which == INK_ACCENT ? looks.accent : which == INK_MINE ? looks.mine : looks.theirs) == i; }
void swatches_draw(Rect r, int which, const char *choice, Color without, float a, bool live) {
  left_out[which] = OWN - 1;
  for (int i = 0; i < OWN; i++) {
    Color c;
    if (theme_color(&theme, HUES[i], &c) && fabsf(c.r - without.r) + fabsf(c.g - without.g) + fabsf(c.b - without.b) < .2f) left_out[which] = i;
  }
  int columns = across(r.w), on = swatch_of(which, choice);
  float cell = (r.w - 16) / columns;
  if (which == INK_NAME) name_on = on;
  for (int i = 0; i < DOTS; i++) {
    int id = which << 8 | i;
    float x = r.x + 8 + (i % columns + .5f) * cell, y = r.y + 32 + i / columns * 48, k = 1 - .10f * az_sprung(SET_SWATCH, id), up = clampf(az_raised(SET_SWATCH, id, on == i), 0, 1);
    Color c = without;
    if (i) theme_color(&theme, i < OWN ? swatch_choice(which, i) : choice, &c);
    if (i && which == INK_NAME) {                             // as it will be read, on this ground
      char hex[8], on_dark[8], on_light[8];
      hex_of(c, hex);
      color_pair(hex, on_dark, on_light);
      theme_color(&theme, theme.dark ? on_dark : on_light, &c);
    }
    Rect dot = {x - 14 * k, y - 14 * k, 28 * k, 28 * k};
    if (i == OWN && on != OWN) {
      az_fill(dot, 14 * k, fade(theme.fg, .10f * a));
      az_icon(AZ_PLUS, x, y, 13, fade(theme.muted, a));
    } else {
      az_fill(dot, 14 * k, fade(c, a));
      az_stroke(dot, 14 * k, .5f, rim(a));
    }
    if (up > .01f) az_stroke((Rect){x - 18 * k, y - 18 * k, 36 * k, 36 * k}, 18 * k, 2, fade(theme.fg, up * a));
    if (live) az_hot((Rect){x - cell / 2, y - 24, cell, 48}, SET_SWATCH, id, !i ? "Default" : i < OWN ? HUE_NAMES[hue(which, i)] : "Another colour");
  }
}

// ==== messages to look at ==========================================================================
// The conversation's own, laid out by bubble.c as any other: so what is seen here is what will be.

typedef struct { Bubble *two[2]; char of[256]; float high; } Pair;
static Pair pairs[2];                                         // with a reaction to the first, and before it had one
enum { WHOLE, BARE };

static void pair_free(Pair *p) {
  for (int i = 0; i < 2; i++)
    if (p->two[i]) bubble_drop(p->two[i]);
  *p = (Pair){};
}
void looks_forget(void) {
  for (int i = 0; i < 2; i++) pair_free(pairs + i);
}
static Bubble *message(bool mine, const char *text, const char *reaction, BubbleLook k) {
  static uint64_t key = UINT64_MAX / 2;
  AzaArena *a;
  Item *i = aza_snap_with_arena(sizeof *i, &a);
  *i = (Item){.id = mine ? "$preview2" : "$preview1", .kind = ITEM_MESSAGE, .at = ((int64_t)time(NULL) - !mine * 60) * 1000};
  i->m = (Message){.event = i->id, .who = mine ? you()->id ? aza_put_text(a, aza_str(you()->id)) : "@you:preview" : "@mira:preview", .at = i->at, .said = SAID_TEXT, .text = text, .mine = mine, .gone = -1};
  i->m.name = mine ? you()->name ? aza_put_text(a, aza_str(you()->name)) : "You" : "Mira";
  if (mine && you()->face) i->m.face = aza_put_text(a, aza_str(you()->face));
  if (reaction) {
    Reaction *r = AZA_PUT(a, Reaction);
    const char **who = AZA_PUT(a, const char *);
    *who = you()->id ? aza_put_text(a, aza_str(you()->id)) : "@you:preview";
    *r = (Reaction){aza_put_text(a, aza_str(reaction)), true, who, 1};
    i->m.reactions = r;
    i->m.reaction_count = 1;
  }
  Line *l = aza_snap_with_arena(sizeof *l, &a);
  *l = (Line){.key = key++, .kind = LINE_MESSAGE, .item = i, .tail = true, .dm = false, .grouped = mine && !k.rows, .latest_mine = false};
  aza_snap_also(l, i);                                        // the line has it from here
  Bubble *b = bubble_new(l, k);
  aza_snap_drop(l);
  return b;
}
static Pair *pair(int which, float w) {
  Pair *p = pairs + which;
  char of[sizeof p->of];
  BubbleLook k = {.rows = looks.rows, .width = w, .text = text_scale, .right = text_right};
  snprintf(of, sizeof of, "%d %.1f %.3f %s %s %s", k.rows, (double)w, (double)k.text, reactions[0] ? reactions[0] : "", you()->name ? you()->name : "", you()->face ? you()->face : "");
  if (p->two[0] && !strcmp(of, p->of)) return p;
  pair_free(p);
  memcpy(p->of, of, sizeof of);
  p->two[0] = message(false, "Did you see the new proof?", which == BARE ? NULL : reactions[0], k);
  p->two[1] = message(true, "Reading it now", NULL, k);
  p->high = bubble_high(p->two[0]) + bubble_high(p->two[1]);
  return p;
}
static void pair_draw(const Pair *p, float x, float y, float a) {
  AzMark before = az_mark();                                  // only to look at
  bubble_draw(p->two[0], x, y, a, -1);
  bubble_draw(p->two[1], x, y + bubble_high(p->two[0]), a, -1);
  az_unmark(before);
}

float preview_high(float w) { return pair(WHOLE, w)->high + 24 + 12; }
static Rect stage(Rect r, float high, float a) {              // the conversation's own ground
  Rect card = {r.x, r.y, r.w, high};
  az_fill(card, CORNER, fade(theme.main, a));
  if (theme.dark) az_stroke(card, CORNER, .5f, fade(theme.line_strong, a));
  return card;
}
void preview_draw(Rect r, float a) {
  Pair *p = pair(WHOLE, r.w);
  Rect card = stage(r, p->high + 24, a);
  az_clip(card);
  pair_draw(p, card.x, card.y + 12, a);
  az_unclip();
}

// ---- themes
enum { ACROSS = 3 };
static const float APART = 12;
static float tile_wide(float w) { return (w - 2 * EDGE - APART * (ACROSS - 1)) / ACROSS; }
static float tile_high(float w) { return roundf(tile_wide(w) * .72f); }
static float tile_step(float w) { return tile_high(w) + 6 + sized(18) + 12; }
float themes_high(float w, bool dark) {
  int n;
  themes(dark, &n);
  return EDGE + (n + ACROSS - 1) / ACROSS * tile_step(w) - 2;
}
void themes_draw(Rect r, bool dark, float a, bool live) {
  int n;
  const Theme *all = themes(dark, &n);
  float w = tile_wide(r.w), h = tile_high(r.w), step = tile_step(r.w);
  const char *chosen = dark ? looks.dark : looks.light;
  Theme mine = theme;
  for (int i = 0; i < n; i++) {
    int id = dark << 8 | i;
    float up = clampf(az_raised(SET_THEME, id, !strcmp(chosen, all[i].id)), 0, 1), k = 1 - .03f * az_sprung(SET_THEME, id);
    Rect at = {r.x + EDGE + i % ACROSS * (w + APART), r.y + EDGE + i / ACROSS * step, w, h}, to = {at.x + w * (1 - k) / 2, at.y + h * (1 - k) / 2, w * k, h * k};
    if (az_clipped((Rect){at.x, at.y, w, step}).h <= 0) continue;
    // What is said to you and what you say, in its colours: words so small would only be noise.
    Looks l = looks;
    snprintf(dark ? l.dark : l.light, sizeof l.dark, "%s", all[i].id);
    theme = theme_with(&l, dark);
    float high = to.h * .24f, x = to.x + to.w * .11f, y = to.y + to.h * .5f - high - to.h * .05f, wide = to.w * .52f;
    az_fill(to, 12, fade(theme.main, a));
    az_fill((Rect){x, y, wide, high}, high / 2, fade(theme.theirs, a));
    az_fill((Rect){to.x + to.w * .89f - wide * .84f, y + high + to.h * .10f, wide * .84f, high}, high / 2, fade(mine_at(screen_high * .6f), a));
    theme = mine;
    az_stroke(to, 12, .5f, rim(a));
    if (up > .01f) az_stroke((Rect){to.x - 4, to.y - 4, to.w + 8, to.h + 8}, 16, 2, fade(theme.accent, up * a));
    TextStyle t = words(13, 400, fade(mix(theme.subtle, up, theme.fg), a));
    while (t.size > 10.5f && az_text_width(all[i].name, t) > w + 6) t.size -= .5f;
    t.flags = TEXT_CENTER, t.max = w + 8;
    az_text(at.x + w / 2, at.y + h + 6 + sized(9) + t.size * .355f, all[i].name, t);
    if (live) az_hot((Rect){at.x, at.y, w, step - 6}, SET_THEME, id, all[i].name);
  }
}

// ==== what a finger does ===========================================================================
// Shown on the conversation's own bubbles, once, by a finger that can be seen: it draws the message aside, and then touches it twice.

static struct { bool on, reacted; float t; Spring pull, press, room; } show;   // room: for the reaction, that the next message makes
static const float PULL = 64, LANE = 64;                      // as in a conversation (talk_page.c)
static const float TAKES = .512f, LETS_GO = 1.024f, FIRST = 1.792f, SECOND = 1.984f, TOUCHES = .096f, ENDS = 2.56f;

void gestures_play(void) {
  show = (typeof(show)){.on = true};
  az_wake();
}
static float shown_time(void) { return show.t + (prefs.swipe_to_reply ? 0 : FIRST - TAKES); }   // what is off isn't waited for
static bool gestures_step(float dt) {
  if (!show.on) return false;
  show.t += dt;
  float t = shown_time();
  bool aside = prefs.swipe_to_reply && t > TAKES && t < LETS_GO, twice = prefs.double_tap;
  show.pull.to = aside;
  show.press.to = aside || (prefs.swipe_to_reply && t > TAKES - .128f && t <= TAKES) || (twice && ((t > FIRST && t < FIRST + TOUCHES) || (t > SECOND && t < SECOND + TOUCHES)));
  if (twice && t > SECOND + TOUCHES && !show.reacted) {
    show.reacted = true;
    if (pairs[BARE].two[0] && pairs[WHOLE].two[0]) bubble_news(pairs[BARE].two[0], pairs[WHOLE].two[0]);   // it comes up as it does there
  }
  bool moves = az_moves(&show.pull, dt, aside ? AZ_FEEL_MOVE : AZ_FEEL_LIVELY);
  moves |= az_moves(&show.press, dt, AZ_FEEL_QUICK);
  show.room.to = show.reacted;
  moves |= az_moves(&show.room, dt, AZ_FEEL_ROW);
  return show.on = moves || t <= ENDS;
}
float gestures_high(float w) { return preview_high(w); }
void gestures_draw(Rect r, float a) {
  Pair *after = pair(WHOLE, r.w), *before = pair(BARE, r.w);
  Rect card = stage(r, after->high + 24, a);
  bool reacted = prefs.double_tap && (!show.on || show.reacted);   // at rest it stands as it ends
  const Bubble *b = reacted ? after->two[0] : before->two[0];
  float dir = prefs.reply_rightwards ? 1 : -1, by = show.pull.at * PULL * dir, y = card.y + 12, foot = y + mixf(bubble_high(before->two[0]), bubble_high(after->two[0]), show.on ? show.room.at : prefs.double_tap), part = clampf(show.pull.at, 0, 1);
  Rect lift = bubble_lift(b, NULL);
  float m = y + lift.y + lift.h / 2;
  AzMark mark = az_mark();                                    // only to look at
  az_clip(card);
  if (part > .02f) {
    float side = dir < 0 ? r.x + r.w - LANE / 2 : r.x + LANE / 2, scale = .4f + .6f * part, full = show.pull.at * PULL > 55;
    az_fill((Rect){side - 17 * scale, m - 17 * scale, 34 * scale, 34 * scale}, 17 * scale, fade(mix(theme.active, full, theme.accent), part * a));
    az_icon(AZ_REPLY_FILL, side, m, 18 * scale, fade(mix(theme.fg, full, theme.accent_fg), part * a));
  }
  bubble_draw(b, r.x + by, y, a, -1);
  bubble_draw(after->two[1], r.x, foot, a, -1);
  float in = clampf(show.press.at, 0, 1), d = 30 * (1.25f - .25f * in);
  Rect finger = {r.x + lift.x + lift.w / 2 + by - d / 2, m - d / 2, d, d};
  if (in > .01f) az_fill(finger, d / 2, fade(theme.fg, .22f * in * a)), az_stroke(finger, d / 2, 1.5f, fade(theme.fg, .45f * in * a));
  az_unclip();
  az_unmark(mark);
}

// ==== the icon on the Home Screen ==================================================================

static const struct { const char *id, *name; } ICONS[] = {{NULL, "Chunky"}, {"Lattice", "Lattice"}, {"Smile", "Smile"}};
enum { ICON_COUNT = sizeof ICONS / sizeof *ICONS };
static int icon_now = -1;

const char *icon_picture(int i) {                             // Chunky.png, Lattice.png and Smile.png beside the app
  static char keys[ICON_COUNT][1100];
  if (*keys[i]) return keys[i];
#ifdef __wasm__
  return snprintf(keys[i], sizeof *keys, "file:%s.png", ICONS[i].name), keys[i];
#endif
  CFStringRef name = CFStringCreateWithCString(NULL, ICONS[i].name, kCFStringEncodingUTF8);
  CFBundleRef app = CFBundleGetMainBundle();
  CFURLRef url = app ? CFBundleCopyResourceURL(app, name, CFSTR("png"), NULL) : NULL;
  char path[1024];
  if (url && CFURLGetFileSystemRepresentation(url, true, (UInt8 *)path, sizeof path)) snprintf(keys[i], sizeof *keys, "file:%s", path);
  else {                                                      // in the tests
    snprintf(path, sizeof path, "ios/Chat/Resources/Pictures/%s.png", ICONS[i].name);
    const char *there = access(path, R_OK) ? path + 4 : path;
    if (!access(there, R_OK)) snprintf(keys[i], sizeof *keys, "file:%s", there);
  }
  if (url) CFRelease(url);
  CFRelease(name);
  return keys[i];
}
static int icon_on(void) {
  if (icon_now >= 0) return icon_now;
  const char *now = host_icon_now();
  icon_now = 0;
  for (int i = 1; i < ICON_COUNT; i++)
    if (now && !strcmp(now, ICONS[i].id)) icon_now = i;
  return icon_now;
}
void icon_pick(int i) {
  if (i < 0 || i >= ICON_COUNT || i == icon_on()) return;
  icon_now = i;
  az_felt(AZ_TICK);
  host_icon(ICONS[i].id);
}
void icons_read(void) { icon_now = -1; }
float icons_high(void) { return EDGE + 64 + 8 + sized(18) + 14; }
void icons_draw(Rect r, float a, bool live) {
  float cell = r.w / ICON_COUNT;
  for (int i = 0; i < ICON_COUNT; i++) {
    float x = r.x + (i + .5f) * cell, y = r.y + EDGE + 32, k = 1 - .05f * az_sprung(SET_ICON, i), half = 32 * k, round = 64 * .2237f * k, up = clampf(az_raised(SET_ICON, i, icon_on() == i), 0, 1);
    az_photo(icon_picture(i), (Rect){x - half, y - half, half * 2, half * 2}, &(AzPhoto){.round = AZ_ROUND(round), .alpha = a, .ground = theme.active});
    if (up > .01f) az_stroke((Rect){x - half - 4, y - half - 4, half * 2 + 8, half * 2 + 8}, round + 4, 2, fade(theme.accent, up * a));
    TextStyle t = words(13, 400, fade(mix(theme.subtle, up, theme.fg), a));
    t.flags = TEXT_CENTER, t.max = cell - 8;
    az_text(x, line_of(y + 32 + 8 + sized(9), 13), ICONS[i].name, t);
    if (live) az_hot((Rect){r.x + i * cell, r.y, cell, r.h}, SET_ICON, i, say("%s icon", ICONS[i].name));
  }
}

static bool said_by_app(const char *key, char out[32]) {
  CFBundleRef app = CFBundleGetMainBundle();
  CFStringRef name = CFStringCreateWithCString(NULL, key, kCFStringEncodingUTF8);
  CFTypeRef v = app ? CFBundleGetValueForInfoDictionaryKey(app, name) : NULL;
  CFRelease(name);
  return v && CFGetTypeID(v) == CFStringGetTypeID() && CFStringGetCString(v, out, 32, kCFStringEncodingUTF8) && *out;
}
const char *app_version(void) {
  static char all[72];
  char build[32] = "", version[32] = "1.0";
  if (*all) return all;
  if (!said_by_app("CFBundleShortVersionString", version)) strcpy(version, "1.0");
  if (said_by_app("CFBundleVersion", build) && strcmp(build, "1")) snprintf(all, sizeof all, "%s (%s)", version, build);
  else snprintf(all, sizeof all, "%s", version);
  return all;
}

// ===================================================================================================

bool looks_step(float dt) {
  bool on = gestures_step(dt);
  for (int i = 0; i < PARTS; i++) on |= az_moves(thumbs + i, dt, AZ_FEEL_ROW);
  return on;
}
AzValue looks_value(int what, int n) {
  bool on = false;
  if (what == SET_PART) on = parts_on[n >> 4 & 15] == (n & 15) + 1;
  else if (what == SET_SWATCH) on = n >> 8 == INK_NAME ? name_on == (n & 255) : swatch_on(n >> 8, n & 255);
  else if (what == SET_THEME) {
    int count;
    const Theme *all = themes(n >> 8, &count);
    on = (n & 255) < count && !strcmp(all[n & 255].id, n >> 8 ? looks.dark : looks.light);
  } else if (what == SET_ICON) on = icon_on() == n;
  return (AzValue){.kind = AZ_BUTTON, .on = on};
}
