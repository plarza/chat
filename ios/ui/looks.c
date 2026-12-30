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

static Spring thumbs[16];
static int parts_on[16];

static const struct { const char *title, *names[3]; } PART[PARTS] = {
    [PART_MODE] = {"Mode", {"System", "Light", "Dark"}}, [PART_ROWS] = {"Messages", {"Bubbles", "Rows"}}, [PART_GROUPS] = {"Groups", {"All", "Mentions", "Off"}},
    [PART_DMS] = {"DMs", {"All", "Mentions", "Off"}}, [PART_WAY] = {"Swipe direction", {"Left", "Right"}}};
typedef struct { int count; float size, wide, high; bool under; } Fits;   // wide: each; under: they stand below their title, as large text wants it
static Fits part_fits(float w, int g) {
  Fits f = {.size = sized(14.5f), .high = maxf(34, sized(30))};
  float most = 0;
  while (f.count < 3 && PART[g].names[f.count]) most = maxf(most, az_text_width(PART[g].names[f.count++], (TextStyle){.size = f.size, .weight = 620}));
  f.wide = maxf(most + 22, 48);
  f.under = f.wide * f.count + az_text_width(PART[g].title, (TextStyle){.size = sized(16.5f), .weight = 520}) + 48 > w;
  if (f.under) f.wide = (w - 28) / f.count;
  while (f.size > 10.5f && most + 12 > f.wide) most *= (f.size - .5f) / f.size, f.size -= .5f;
  return f;
}
float parts_high(float w, int g) {
  Fits f = part_fits(w, g);
  return f.under ? sized(24) + f.high + 32 : maxf(54, f.high + 20);
}
void parts_draw(Rect r, int g, int on, bool can, float a, bool live) {
  Fits f = part_fits(r.w, g);
  float m = f.under ? r.y + r.h - 12 - f.high / 2 : r.y + r.h / 2, title = f.under ? r.y + 12 + sized(18) : m + sized(6);
  a *= can ? 1 : .38f;
  az_text(r.x + 18, title, PART[g].title, (TextStyle){.size = sized(16.5f), .weight = 520, .color = fade(theme.fg, a), .max = r.w - 36});
  Rect track = {r.x + r.w - 14 - f.wide * f.count, m - f.high / 2, f.wide * f.count, f.high};
  az_fill(track, f.high / 2, fade(theme.active, a));
  Spring *s = thumbs + g;
  if (parts_on[g] != on + 1) {                                // the first time it stands where it is
    if (!parts_on[g]) *s = (Spring){(float)on, (float)on, 0};
    s->to = (float)on;
    parts_on[g] = on + 1;
    az_wake();
  }
  float k = 1 - .04f * az_press(SET_PART, g << 4 | on);
  Rect t = {track.x + s->at * f.wide + 2, track.y + 2, f.wide - 4, f.high - 4};
  t = (Rect){t.x + t.w * (1 - k) / 2, t.y + t.h * (1 - k) / 2, t.w * k, t.h * k};
  if (on >= 0) {
    if (!theme.dark) az_shadow((Rect){t.x, t.y + 1, t.w, t.h}, t.h / 2, 4, fade(BLACK, .12f * a));
    az_fill(t, t.h / 2, fade(theme.dark ? mix(theme.floating, .24f, theme.fg) : theme.floating, a));
  }
  for (int i = 0; i < f.count; i++) {
    float x = track.x + i * f.wide, near = on < 0 ? 0 : clampf(1 - fabsf(s->at - i), 0, 1);
    az_text(x + f.wide / 2, m + f.size * .35f, PART[g].names[i],
            (TextStyle){.size = f.size, .weight = 560, .color = fade(mix(theme.muted, near, theme.fg), a * (1 - .4f * az_press(SET_PART, g << 4 | i))), .flags = TEXT_CENTER});
    float high = maxf(f.high + 12, 50);
    if (live && can) az_hot((Rect){x, m - high / 2, f.wide, high}, SET_PART, g << 4 | i, say("%s: %s", PART[g].title, PART[g].names[i]));
  }
}

// ==== colours ======================================================================================

float swatches_high(void) { return 114; }
static bool swatch_on(int which, int i) {
  char out[24];
  const char *now = which == INK_ACCENT ? looks.accent : which == INK_MINE ? looks.mine : which == INK_THEIRS ? looks.theirs : NULL, *its = swatch_choice(i, out);
  return its ? same(its, now) : now && *now == '#';
}
static int name_on = -1;                                      // of INK_NAME, whose choice isn't one of `looks`
const char *swatch_choice(int i, char out[24]) {
  Swatch s[16];
  int n = swatches(&theme, s);
  if (!i) return "theme";
  if (i > n) return NULL;
  snprintf(out, 24, "p:%s", s[i - 1].id);
  return out;
}
void swatches_draw(Rect r, int which, const char *choice, Color without, float a, bool live) {
  Swatch s[16];
  int n = swatches(&theme, s);
  float cell = (r.w - 16) / 7;
  for (int i = 0; i <= n + 1; i++) {
    char id[24];
    const char *its = swatch_choice(i, id), *name = !i ? "Default" : i <= n ? s[i - 1].name : "Custom";
    bool own = i == n + 1, on = own ? choice && *choice == '#' : i ? same(choice, its) : !choice || same(choice, "theme");
    float x = r.x + 8 + (i % 7 + .5f) * cell, y = r.y + 32 + i / 7 * 50, k = 1 - .10f * az_sprung(SET_SWATCH, which << 8 | i), up = az_raised(SET_SWATCH, which << 8 | i, on);
    if (which == INK_NAME && on) name_on = i;
    Color c = i ? own ? theme.subtle : s[i - 1].color : without;
    if (own && on) theme_color(&theme, choice, &c);
    Rect dot = {x - 15 * k, y - 15 * k, 30 * k, 30 * k};
    if (own && !on) {
      az_stroke(dot, 15 * k, 1.5f, fade(theme.line_strong, a));
      az_icon(AZ_PLUS, x, y, 12, fade(theme.subtle, a));
    } else {
      az_fill(dot, 15 * k, fade(c, a));
      az_stroke(dot, 15 * k, 1, rim(a));
    }
    if (up > .01f) az_stroke((Rect){x - 19 * k, y - 19 * k, 38 * k, 38 * k}, 19 * k, 2, fade(theme.fg, clampf(up, 0, 1) * a));
    if (live) az_hot((Rect){x - cell / 2, y - 23, cell, 46}, SET_SWATCH, which << 8 | i, name);
  }
}

// ==== messages to look at ==========================================================================
// The conversation's own, laid out by bubble.c as any other: so what is seen here is what will be.

typedef struct { Bubble *two[2]; char of[256]; float high; } Pair;
static Pair pairs[2];                                         // as wide as the page; as wide as a theme is thought to be
enum { WHOLE, TINY };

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
  BubbleLook k = {.rows = looks.rows, .width = w, .text = which == TINY ? 1 : text_scale};
  snprintf(of, sizeof of, "%d %.1f %.3f %s %s %s", k.rows, (double)w, (double)k.text, reactions[0] ? reactions[0] : "", you()->name ? you()->name : "", you()->face ? you()->face : "");
  if (p->two[0] && !strcmp(of, p->of)) return p;
  pair_free(p);
  memcpy(p->of, of, sizeof of);
  p->two[0] = message(false, which == TINY ? "New proof?" : "Did you see the new proof?", which == TINY ? NULL : reactions[0], k);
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
void preview_draw(Rect r, float a) {
  Pair *p = pair(WHOLE, r.w);
  Rect card = {r.x, r.y, r.w, p->high + 24};
  az_fill(card, CORNER, fade(theme.main, a));
  az_clip(card);
  pair_draw(p, card.x, card.y + 12, a);
  az_unclip();
  az_stroke(card, CORNER, 1, fade(theme.line, a));
}

// ---- themes
enum { ACROSS = 3 };
static const float APART = 12, SMALL = .5f;
static float tile_wide(float w) { return (w - APART * (ACROSS - 1)) / ACROSS; }
static float tile_high(float w) { return maxf(tile_wide(w) * .75f, 80); }
float themes_high(float w, bool dark) {
  int n;
  themes(dark, &n);
  int rows = (n + ACROSS - 1) / ACROSS;
  return rows * tile_high(w) + (rows - 1) * APART + 6;
}
void themes_draw(Rect r, bool dark, float a, bool live) {
  int n;
  const Theme *all = themes(dark, &n);
  float w = tile_wide(r.w), h = tile_high(r.w);
  const char *chosen = dark ? looks.dark : looks.light;
  Theme mine = theme;
  Pair *p = pair(TINY, w / SMALL);
  for (int i = 0; i < n; i++) {
    int id = dark << 8 | i;
    float in = az_sprung(SET_THEME, id), k = 1 - .03f * in, up = az_raised(SET_THEME, id, !strcmp(chosen, all[i].id));
    Rect at = {r.x + i % ACROSS * (w + APART), r.y + 3 + i / ACROSS * (h + APART), w, h}, to = {at.x + w * (1 - k) / 2, at.y + h * (1 - k) / 2, w * k, h * k};
    if (az_clipped(at).h <= 0) continue;
    Looks l = looks;
    snprintf(dark ? l.dark : l.light, sizeof l.dark, "%s", all[i].id);
    int card = az_card_begin();
    theme = theme_with(&l, dark);                             // drawn in that one: it is what would be seen
    az_fill((Rect){0, 0, w / SMALL, h / SMALL}, 0, fade(theme.main, a));
    pair_draw(p, 0, (h / SMALL - p->high) / 2, a);
    theme = mine;
    az_card_end(card, to, 16 * k, SMALL * k, (Vec2){to.x, to.y});
    az_stroke(to, 16 * k, 1, fade(theme.line, a));
    if (up > .01f) az_stroke((Rect){to.x - 3, to.y - 3, to.w + 6, to.h + 6}, 19, 2, fade(theme.fg, clampf(up, 0, 1) * a));
    if (live) az_hot(at, SET_THEME, id, all[i].name);
  }
}

// ==== what a finger does ===========================================================================

static struct { bool on; float t; Spring pull, press, react; int felt; } show;
static const float PULL = 56, TIMES[] = {.256f, .768f, 1.28f, 1.408f};   // it goes aside, comes back, is touched, and has its reaction

void gestures_play(void) {
  show = (typeof(show)){.on = true};
  az_wake();
}
static bool gestures_step(float dt) {
  if (!show.on) return false;
  show.t += dt;
  bool aside = prefs.swipe_to_reply && show.t > TIMES[0] && show.t < TIMES[1], twice = prefs.double_tap;
  float from = prefs.swipe_to_reply ? 0 : TIMES[2] - TIMES[0], t = show.t + from;
  show.pull.to = aside;
  show.press.to = twice && t > TIMES[2] && t < TIMES[3];
  show.react.to = twice && t > TIMES[3];
  bool moves = az_moves(&show.pull, dt, aside ? AZ_FEEL_MOVE : AZ_FEEL_LIVELY);
  moves |= az_moves(&show.press, dt, AZ_FEEL_PRESS);
  moves |= az_moves(&show.react, dt, AZ_FEEL_LIVELY);
  return show.on = moves || t <= TIMES[3] + .1f;
}
static const char *const SAID_BY[2] = {"Did you see the new proof?", "Reading it now"};
static float said_high(void) { return ceilf(sized(18)) + 16; }
float gestures_high(void) { return 32 + said_high() * 2 + 10 + 14 + 12; }
void gestures_draw(Rect r, float a) {
  Rect card = {r.x, r.y, r.w, r.h - 12};
  float h = said_high(), y = card.y + 16, dir = prefs.reply_rightwards ? 1 : -1, pull = show.pull.at, react = prefs.double_tap ? show.react.at : 0;
  if (!show.on && prefs.double_tap) react = 1;                // at rest it stands as it ends
  az_fill(card, CORNER, fade(theme.main, a));
  TextStyle t = {.size = sized(15), .weight = 420};
  while (t.size > 10.5f && az_text_width(SAID_BY[0], t) + 24 > card.w - 56) t.size -= .5f;
  az_clip(card);
  for (int i = 0; i < 2; i++) {
    float w = az_text_width(SAID_BY[i], t) + 24, x = i ? card.x + card.w - 16 - w : card.x + 16, k = i ? 1 - .06f * show.press.at : 1;
    Rect b = {x + w * (1 - k) / 2, y + h * (1 - k) / 2, w * k, h * k};
    if (!i) {
      float in = clampf(pull, 0, 1), cx = dir < 0 ? x + w - 15 + 6 : x + 15 - 6;
      if (in > .01f) {
        az_fill((Rect){cx - 15 * in, y + h / 2 - 15 * in, 30 * in, 30 * in}, 15 * in, fade(theme.active, in * a));
        az_icon(AZ_REPLY, cx, y + h / 2, 14 * in, fade(theme.muted, in * a));
      }
      b.x += pull * PULL * dir;
    }
    az_fill(b, 18, fade(i ? theme.mine : theme.theirs, a));
    TextStyle u = t;
    u.size *= k;
    u.color = fade(i ? theme.mine_fg : theme.theirs_fg, a);
    az_text(b.x + 12 * k, b.y + b.h / 2 + u.size * .35f, SAID_BY[i], u);
    if (i && react > .01f) {
      float s = mixf(.2f, 1, react), e = clampf(react, 0, 1) * a, cx = b.x + 8, cy = b.y + b.h + 3;
      Rect pill = {cx - 15 * s, cy - 11 * s, 30 * s, 22 * s};
      az_fill(pill, pill.h / 2, fade(theme.main, e));
      az_stroke(pill, pill.h / 2, 1, fade(theme.line, e));
      kit_emoji(reactions[0], cx, cy, 14 * s, e);
    }
    y += h + 10;
  }
  az_unclip();
  az_stroke(card, CORNER, 1, fade(theme.line, a));
}

// ==== the icon on the Home Screen ==================================================================

static const struct { const char *id, *name; } ICONS[] = {{NULL, "Chunky"}, {"Lattice", "Lattice"}, {"Smile", "Smile"}};
enum { ICON_COUNT = sizeof ICONS / sizeof *ICONS };
static int icon_now = -1;

const char *icon_picture(int i) {                             // Chunky.png, Lattice.png and Smile.png beside the app
  static char keys[ICON_COUNT][1100];
  if (*keys[i]) return keys[i];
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
float icons_high(void) { return 32 + 70; }
void icons_draw(Rect r, float a, bool live) {
  float cell = (r.w - 24) / 4;
  for (int i = 0; i < ICON_COUNT; i++) {
    float x = r.x + 12 + (i + .5f) * cell, y = r.y + r.h / 2, k = 1 - .05f * az_sprung(SET_ICON, i), half = 31 * k, round = 62 * .2237f * k, up = az_raised(SET_ICON, i, icon_on() == i);
    az_photo(icon_picture(i), (Rect){x - half, y - half, half * 2, half * 2}, &(AzPhoto){.round = AZ_ROUND(round), .alpha = a, .ground = theme.active});
    if (up > .01f) az_stroke((Rect){x - half - 4, y - half - 4, half * 2 + 8, half * 2 + 8}, round + 4, 2.5f, fade(theme.fg, clampf(up, 0, 1) * a));
    if (live) az_hot((Rect){x - cell / 2, y - 37, cell, 74}, SET_ICON, i, say("%s icon", ICONS[i].name));   // no names under them: the ring says which is yours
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
