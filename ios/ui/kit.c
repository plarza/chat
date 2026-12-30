// The parts every screen of Chat is put together from: faces, badges, rows and the groups they stand in, bars of sheets, buttons, what is shown where there is nothing.
// They say what they look like and that they can be touched; what that does is said by whoever draws them.
#define Rect MacRect                                          // the system has one of its own
#include <CoreFoundation/CoreFoundation.h>
#undef Rect
#include "app.h"
#include "emoji.h"
#include <stdio.h>
#include <stdlib.h>

#define COUNT(a) (int)(sizeof(a) / sizeof *(a))
static const float INSET = 16, SIGNS = 28, FACE = 30;         // from a group's edge to its words; the column of a row's icon; a face there
enum { WORDS_MOST = 1 << 12 };

// ---- words

static TextStyle style(float size, float weight, Color c, float max) { return (TextStyle){.size = sized(size), .weight = weight, .color = c, .max = max}; }
static TextStyle middle(TextStyle t) { return t.flags |= TEXT_CENTER, t; }
// Where the phone's language runs from the right, all stands on its other side: `x` of something `wide`, in what begins at `from` and is `w` wide.
static float side(float from, float w, float x, float wide) { return text_right ? 2 * from + w - x - wide : x; }
static TextStyle ends(TextStyle t, bool far) { return far != text_right ? t.flags |= TEXT_RIGHT, t : t; }   // far: at the end of its line
void kit_text(float x, float baseline, const char *s, float size, float weight, Color c, float max) {
  if (s && *s && c.a > 0) az_text(x, baseline, s, style(size, weight, c, max));
}
static float leading(float size) { return roundf(sized(size) * 1.3f); }
static float under(float size) { return sized(size) * .355f; }   // from the middle of its capitals to its foot
float kit_words(float x, float y, float w, const char *text, float size, float weight, Color c, bool in_middle) {
  if (!text || !*text) return 0;
  TextStyle t = style(size, weight, c, 0);
  float step = leading(size);
  if (in_middle) t = middle(t), x += w / 2;
  else if (text_right) t = ends(t, false), x += w;
  return az_paragraph(x, y + step / 2 + under(size), w, text, t, step, c.a > 0);
}

// ---- what goes over from one state to another by itself. Whatever is seen for the first time, or again after a while, is where it belongs at once.

typedef struct { uint64_t key; Spring at; double seen; int was; } Settling;
static float settles(uint64_t key, float to, AzFeel how, int now, int *was) {
  static Settling all[128];
  double t = az_time();
  Settling *s = NULL, *old = all;
  for (int i = 0; i < COUNT(all) && !s; i++) {
    if (all[i].key == key) s = all + i;
    else if (all[i].seen < old->seen) old = all + i;
  }
  if (!s || t - s->seen > .25 || t < s->seen) {
    s = s ? s : old;
    *s = (Settling){key, {to, to, 0}, t, now};
  }
  if (now) s->was = now;
  if (was) *was = s->was;
  float dt = (float)(t - s->seen);
  s->seen = t;
  s->at.to = to;
  if (dt > 0 && az_moves(&s->at, minf(dt, 1 / 16.f), how)) az_more();
  else if (s->at.at != to) az_more();
  return s->at.at;
}
static uint64_t key_of(int kind, const char *text) { return aza_hash(aza_str(text ? text : "")) * 31 + (uint64_t)kind; }

// ---- faces

static uint32_t tint_of(const char *id) {
  uint32_t h = 0;
  for (const uint8_t *b = (const uint8_t *)(id ? id : ""); *b; b++) h = h * 31 + *b;
  return h % 8;
}
// Their name in the same hue, made to be read: on white, and on nearly black.
Color name_tint(const char *id, bool dark) {
  static const uint32_t light[8] = {0xd23f45, 0xc9620c, 0x9a6d00, 0x23894f, 0x0b8577, 0x0a72d1, 0x6d50d3, 0xc2358c}, black[8] = {0xff7b7f, 0xff9d5c, 0xf0c24f, 0x5fd193, 0x4fd2c2, 0x66b0ff, 0xab92ff, 0xff83c4};
  return RGB((dark ? black : light)[tint_of(id)]);
}
Color face_tint(const char *id) {
  static const uint32_t tints[8] = {0xe5484d, 0xf76b15, 0xffc53d, 0x30a46c, 0x12a594, 0x0090ff, 0x6e56cf, 0xd6409f};
  return RGB(tints[tint_of(id)]);
}
// The first letter of a name, large, whatever that is in its writing: an é of two parts, a flag, a family.
static const char *initial(const char *name) {
  static struct { uint64_t of; char letter[32]; } all[256];
  if (!name) name = "";
  while (*name == '@' || *name == '#' || *name == '!') name++;
  if (!*name) return "?";
  char head[129];
  az_copy_text(head, sizeof head, name);
  uint64_t of = aza_hash(aza_str(head)) | 1;
  typeof(*all) *a = all + (of >> 56);
  if (a->of == of) return a->letter;
  a->of = of;
  strcpy(a->letter, "?");
  CFStringRef s = CFStringCreateWithCString(NULL, head, kCFStringEncodingUTF8);
  if (!s) return a->letter;
  CFRange first = CFStringGetLength(s) ? CFStringGetRangeOfComposedCharactersAtIndex(s, 0) : (CFRange){0, 0};
  CFMutableStringRef one = CFStringCreateMutable(NULL, 0);
  CFStringRef part = CFStringCreateWithSubstring(NULL, s, first);
  CFStringAppend(one, part);
  CFStringUppercase(one, NULL);
  if (!CFStringGetCString(one, a->letter, sizeof a->letter, kCFStringEncodingUTF8)) az_copy_text(a->letter, sizeof a->letter, head);
  CFRelease(part), CFRelease(one), CFRelease(s);
  return a->letter;
}
static void face_draw(Rect r, float round, const char *face, const char *name, const char *id, float a) {
  if (a <= 0) return;
  // Letters on a colour of their own, and never seen through: it may lie over something.
  Color tint = face_tint(id), up = mix(tint, .52f, RGB(theme.dark ? 0x9aa3b8 : 0xc3cbdd)), down = mix(tint, .30f, RGB(theme.dark ? 0x4a5068 : 0x7d86a3));
  const char *key = face && *face ? say("face:%s", face) : NULL;
  if (key && !az_photo_failed(key)) return (void)az_photo(key, r, &(AzPhoto){.round = AZ_ROUND(round), .alpha = a, .ground = mix(up, .5f, down)});   // no letter where there is a picture, on its way or not
  if (key) az_photo(key, (Rect){r.x, r.y, r.w, r.h}, &(AzPhoto){.round = AZ_ROUND(round), .alpha = a});   // it is tried again
  az_gradient_corners(r, AZ_ROUND(round), fade(up, a), fade(down, a), 0, 1);
  float size = r.w * .44f;                                    // of the picture, not of the text: it doesn't grow with that
  az_text(r.x + r.w / 2, r.y + r.h / 2 + size * .355f, initial(name), (TextStyle){.size = size, .weight = 600, .color = fade(WHITE, a), .flags = TEXT_CENTER});
}
void avatar(Rect r, const char *face, const char *name, const char *id, float a) { face_draw(r, r.w / 2, face, name, id, a); }
void avatar_space(Rect r, const char *face, const char *name, const char *id, float a) { face_draw(r, r.w * .3f, face, name, id, a); }
void avatar_here(Rect r, const char *user, Color ground, float a) {
  if (!user) return;
  Here now = here(user);
  int seen = now == HERE_ONLINE ? 1 : now == HERE_AWAY ? 2 : 0, was = 0;
  float in = settles(key_of(1, user), seen != 0, AZ_FEEL_LIVELY, seen, &was);
  if (in < .01f || !was || a <= 0) return;
  float size = clampf(r.w * .28f, 9, 15), x = r.x + r.w - size / 2 + 1, y = r.y + r.h - size / 2 + 1, d = size * in, o = (size + 4) * in;
  az_fill((Rect){x - o / 2, y - o / 2, o, o}, o / 2, fade(ground, a));
  az_fill((Rect){x - d / 2, y - d / 2, d, d}, d / 2, fade(was == 1 ? RGB(0x34c759) : theme.warning, a));
}

// ---- badges

static void capsule(float right, float m, float high, float least, float pad, const char *text, float size, float weight, Color ground, Color ink, Color ring, float a) {
  TextStyle t = style(size, weight, fade(ink, a), 0);
  t.flags = TEXT_CENTER | TEXT_DIGITS;
  float w = maxf(az_text_width(text, t) + 2 * pad, least);
  Rect r = {right - w, m - high / 2, w, high};
  if (ring.a > 0) az_fill((Rect){r.x - 2, r.y - 2, r.w + 4, r.h + 4}, high / 2 + 2, fade(ring, a));
  az_fill(r, high / 2, fade(ground, a));
  az_text(r.x + w / 2, m + under(size), text, t);
}
void kit_badge(float right, float y, Badge b, float a) {
  if (a <= 0) return;
  if (b.count > 0) {
    float high = maxf(20, sized(20));
    capsule(right, y, high, high, b.named ? 8 : 6, b.named ? say("@ %d", b.count) : say("%d", b.count), 12, 600, b.mention ? theme.accent : theme.raised, b.mention ? theme.accent_fg : theme.muted, (Color){}, a);
  } else if (b.dot || b.mention) az_fill((Rect){right - 9, y - 4.5f, 9, 9}, 4.5f, fade(theme.accent, a));
}
void kit_space_badge(float right, float top, int mentions, int chats, float a) {
  int n = mentions > 0 ? mentions : chats;
  if (n <= 0 || a <= 0) return;
  float high = maxf(17, sized(17));
  Color ring = theme.main, quiet = theme.line_strong;         // on the page's own ground, so that no picture is seen through it
  quiet = (Color){mixf(ring.r, quiet.r, quiet.a * .6f + .06f), mixf(ring.g, quiet.g, quiet.a * .6f + .06f), mixf(ring.b, quiet.b, quiet.a * .6f + .06f), 1};
  capsule(right, top + high / 2, high, high, 4, n > 99 ? "99+" : say("%d", n), 10.5f, 700, mentions > 0 ? theme.accent : quiet, mentions > 0 ? theme.accent_fg : theme.fg, ring, a);
}

// ---- over pictures: these stand on whatever was photographed, so they bring their own light and dark

void kit_play(float x, float y, float size, float a) {
  if (a <= 0) return;
  Rect r = {x - size / 2, y - size / 2, size, size};
  az_shadow((Rect){r.x, r.y + 2, size, size}, size / 2, 6, fade(BLACK, .25f * a));
  az_fill(r, size / 2, fade(RGB(0x1c1c1e), .56f * a));
  az_stroke(r, size / 2, .75f, fade(WHITE, .35f * a));
  az_icon(AZ_PLAY, x + size * .015f, y, size * .4f, fade(WHITE, a));
}
void kit_ring(float x, float y, float size, float part, float a) {
  if (a <= 0) return;
  float wide = maxf(size * .07f, 2), r = size / 2 - wide * 1.6f;
  az_fill((Rect){x - size / 2, y - size / 2, size, size}, size / 2, fade(RGB(0x1c1c1e), .56f * a));
  az_stroke((Rect){x - r - wide / 2, y - r - wide / 2, 2 * r + wide, 2 * r + wide}, r + wide / 2, wide, fade(WHITE, .24f * a));
  az_arc(x, y, r, wide, clampf(part, .03f, 1), fade(WHITE, a));   // a little of it from the start: it has begun
}
void kit_still(Rect r, const char *source, bool video, float round, float a) {
  if (!source || a <= 0) return;
  // What lies on the phone is there at once, but only of pictures that were seen before, and it is small: a larger square, or one of a picture nobody has opened yet,
  // is the picture itself, with that one first.
  const char *small = say("still:%s", source);
  AzPhoto how = {.round = AZ_ROUND(round), .alpha = a, .ground = theme.raised, .still = true};
  if (r.w <= 64 && !az_photo_failed(small)) az_photo(small, r, &how);
  else how.small = small, az_photo(say("media:%s", source), r, &how);
  az_stroke(r, round, .5f, fade(theme.line, a));
  if (!video) return;
  float x = r.x + r.w / 2, y = r.y + r.h / 2, size = maxf(7, r.w * .34f);
  az_shadow((Rect){x - size / 2, y - size / 2, size, size}, size / 2, 3, fade(BLACK, .5f * a));
  az_icon(AZ_PLAY, x, y, size, fade(WHITE, a));
}
void kit_emoji(const char *key, float x, float y, float size, float a) {
  if (!key || !*key || a <= 0) return;
  if (!strncmp(key, "mxc://", 6)) az_photo(say("emote:%s", key), (Rect){x - size / 2, y - size / 2, size, size}, &(AzPhoto){.fit = AZ_FITS, .alpha = a});
  else emoji_draw(key, x, y, size, a);
}

float bar_tall = BAR;
Stands kit_stands(float edge, float safe_foot) {
  static const float REST = 28, NEAR = 8;
  float up = ease((edge - safe_foot) / 128, 0, 1);
  if (safe_foot < 20) return (Stands){MARGIN, NEAR};          // a screen with straight corners
  return (Stands){mixf(REST, MARGIN, up), mixf(REST - safe_foot, NEAR, up)};
}
void kit_melt(Rect r, float whole, Color c, bool up) {
  if (az_text_seen) az_text_seen(NULL, (Rect){r.x, up ? r.y + r.h * .4f : r.y, r.w, r.h * .6f}, (TextStyle){});   // for tests: what lies under it isn't read any more
  az_behind(r);
  az_edge(r, 10, fade(c, 0), 0, up ? 1 : -1);
  az_wash_out(r, whole, c, 1, up);
}
// The page's own ground behind a bar, and out of it over 24 points: as a curve and not a line, or its beginning is seen as an edge.
void kit_fade(Rect r, Color c, bool up) {
  static const float LONG = 24;
  enum { STEPS = 4 };
  float soft = minf(LONG, r.h), solid = r.h - soft;
  if (c.a <= 0 || r.w <= 0 || r.h <= 0) return;
  if (az_text_seen && c.a > .9f) az_text_seen(NULL, r, (TextStyle){});   // for tests: what lies under it isn't read any more
  if (solid > 0) az_fill((Rect){r.x, up ? r.y + soft : r.y, r.w, solid}, 0, c);
  for (int i = 0; i < STEPS; i++) {
    float a = i / (float)STEPS, b = (i + 1.f) / STEPS, high = soft / STEPS;
    Rect s = {r.x, up ? r.y + soft - (i + 1) * high : r.y + solid + i * high, r.w, high};
    az_gradient(s, 0, fade(c, 1 - ease(up ? b : a, 0, 1)), fade(c, 1 - ease(up ? a : b, 0, 1)), 0, 1);
  }
}

// ---- buttons

void kit_pill(Rect r, int icon, const char *text, PillKind kind, bool can, float a, int what, int n) {
  if (a <= 0) return;
  bool red = kind == PILL_RED || kind == PILL_RED_FIRST, first = kind == PILL_FIRST || kind == PILL_RED_FIRST;
  bool live = can && what;                                    // what 0: it is only drawn
  float in = live ? az_press(what, n) : 0, small = r.h * .03f * (live ? az_sprung(what, n) : 0), is = settles(key_of(what + (n << 16), text), can, AZ_FEEL_QUICK, 1, NULL), alive = a * mixf(.4f, 1, is);
  Rect at = {r.x + small, r.y + small, r.w - 2 * small, r.h - 2 * small};
  Color ground = first ? red ? theme.danger : theme.accent : red ? fade(theme.danger, theme.dark ? .18f : .12f) : fade(theme.fg, theme.dark ? .11f : .065f);
  Color ink = first ? red ? on_color(theme.danger, 3) : theme.accent_fg : red ? theme.danger : theme.fg;
  az_fill(at, at.h / 2, fade(ground, alive));
  if (in > .004f) az_fill(at, at.h / 2, fade(first ? ink : theme.fg, .12f * in * alive));
  TextStyle t = style(r.h >= 50 ? 17 : 15, 600, fade(ink, a * mixf(first ? .8f : .4f, 1, is)), 0);   // on a colour that is faint already it would be lost
  float sign = icon >= 0 ? 24 : 0, room = r.w - 28 - sign;
  while (t.size > 11 && az_text_width(text, t) > room) t.size -= .5f;   // a little smaller rather than cut off
  t.max = room;
  float wide = minf(az_text_width(text, t), room) + sign, x = r.x + (r.w - wide) / 2, y = r.y + r.h / 2;
  if (icon >= 0) az_icon((AzIcon)icon, x + 8, y, 16, t.color);
  az_text(x + sign, y + t.size * .355f, text, t);
  if (live && a > .5f) az_hot((Rect){r.x, r.y - maxf(44 - r.h, 0) / 2, r.w, maxf(r.h, 44)}, what, n, text);
}
void kit_switch(float x, float y, bool on, float a, int what, int n) {
  az_switch(x, y, clampf(settles(key_of(2, NULL) ^ ((uint64_t)what << 32 | (uint32_t)n), on, AZ_FEEL_QUICK, 1, NULL), 0, 1), a, what && az_pressed(what, n));
}

// ---- where there is nothing, and the head of a sheet that asks one thing

static float told(float w, float y, AzIcon icon, float sign, float high, float gap, const char *title, float size, float weight, const char *text, float small, float between, Color tint, Color faint, float edge, float a) {
  az_icon(icon, w / 2, y + high / 2, sign, fade(tint, a));
  y += high + gap;
  y += kit_words(edge, y, w - 2 * edge, title, size, weight, fade(theme.fg, a), true);
  if (text && *text) y += between + kit_words(edge, y + between, w - 2 * edge, text, small, 400, fade(faint, a), true);
  return y;
}
float kit_empty(float w, float y, AzIcon icon, const char *title, const char *text) { return told(w, y, icon, 34, 40, 14, title, 17, 600, text, 14.5f, 6, theme.subtle, theme.subtle, 40, 1) + 18; }
float kit_head(float w, float y, AzIcon icon, const char *title, const char *text, Color tint, float a) { return told(w, y, icon, 40, 44, 12, title, 22, 700, text, 15, 4, tint.a > 0 ? tint : theme.accent, theme.muted, MARGIN, a); }

// ---- a sheet's bar

static void round_button(float x, float y, AzIcon icon, float size, float a, int what, const char *name) {
  float in = az_sprung(what, 0), r = BAR / 2 * (1 - .06f * in);
  az_fill((Rect){x - r, y - r, 2 * r, 2 * r}, r, fade(theme.fg, ((theme.dark ? .11f : .065f) + .08f * az_press(what, 0)) * a));
  az_icon(icon, x, y, size, fade(theme.fg, a));
  if (a > .5f) az_hot((Rect){x - BAR / 2, y - BAR / 2, BAR, BAR}, what, 0, name);
}
float kit_bar(float w, const KitBar *b, float a) {
  static const float TOP = 16;
  float m = TOP + BAR / 2, high = TOP + BAR + 12, left = MARGIN, right = w - MARGIN;   // told from the left; `side` turns it round
  if (a <= 0) return high;
  az_wash_out((Rect){0, 0, w, high + 24}, high * .4f, theme.main, a, false);
  if (b->back) round_button(side(0, w, left, BAR) + BAR / 2, m, text_right ? AZ_RIGHT : AZ_LEFT, 17, a, b->what + 1, "Back"), left += BAR + GAP;
  else if (b->close) round_button(side(0, w, left, BAR) + BAR / 2, m, AZ_X, 15, a, b->what, "Close"), left += BAR + GAP;
  if (b->done) {
    float wide = az_text_width(b->done, style(15, 600, theme.fg, 0)) + 36;
    kit_pill((Rect){side(0, w, right - wide, wide), m - BAR / 2, wide, BAR}, AZ_NONE, b->done, PILL_FIRST, b->can, a, b->what + 2, 0);
    right -= wide + GAP;
  }
  if (!b->title) return high;
  // In the middle of the sheet, or of what the buttons leave where that is too narrow.
  float room = right - left, wide = az_text_width(b->title, style(17, 600, theme.fg, 0)), x = w / 2;
  if (x - wide / 2 < left || x + wide / 2 > right) x = clampf(x, left + minf(wide, room) / 2, maxf(right - minf(wide, room) / 2, left + minf(wide, room) / 2));
  if (a > .5f) az_head((Rect){side(0, w, x - minf(wide, room) / 2, minf(wide, room)), m - BAR / 2, minf(wide, room), BAR}, b->title);
  az_text(side(0, w, x, 0), m + under(17), b->title, middle(style(17, 600, fade(theme.fg, a), room)));
  return high;
}

// ---- rows, and the ground they stand on

typedef struct { float left, right, value, title, detail; } Laid;   // where its words begin and end, and how high they are
static Laid lay(float w, const KitRow *r) {
  Laid l = {.left = INSET + (r->icon != (AzIcon)AZ_NONE || r->face_id || r->face ? SIGNS + 12 : 0), .right = w - INSET};
  if (r->toggle) l.right -= 52 + 10;
  else if (r->go) l.right -= 18;
  else if (r->on) l.right -= 28;
  if (r->value && *r->value) {                                // what it is comes first; how it stands has the rest, and never less than a part of it
    float room = l.right - l.left, title = r->title && *r->title ? az_text_width(r->title, style(17, 400, theme.fg, 0)) + 12 : 0;
    l.value = minf(az_text_width(r->value, style(17, 400, theme.fg, 0)), maxf(room - title, title ? room * .38f : room));
  }
  l.title = leading(17);
  if (r->detail && *r->detail) l.detail = 2 + kit_words(0, 0, l.right - l.left - (l.value ? l.value + 12 : 0), r->detail, 13, 400, (Color){}, false);
  return l;
}
static float high_of(const Laid *l) { return maxf(52, l->title + l->detail + (l->detail > 0 ? 20 : 26)); }
float kit_row_high(float w, const KitRow *r) {
  Laid l = lay(w, r);
  return high_of(&l);
}
float kit_row(float x, float y, float w, const KitRow *r, float a) {
  Laid l = lay(w, r);
  float high = high_of(&l), m = y + high / 2, dim = (r->off ? .4f : 1) * a;
  if (a <= 0) return high;
  bool can = r->what && !r->off;
  float in = can ? az_press(r->what, r->n) : 0;
  if (in > .004f) az_fill((Rect){x + 4, y + 3, w - 8, high - 6}, 22, fade(theme.active, in * a));
  Color ink = r->red ? theme.danger : theme.fg;
  if (r->face_id || r->face) avatar((Rect){side(x, w, x + INSET + (SIGNS - FACE) / 2, FACE), m - FACE / 2, FACE, FACE}, r->face, r->title, r->face_id, dim);
  else if (r->icon != (AzIcon)AZ_NONE) az_icon(r->icon, side(x, w, x + INSET + SIGNS / 2, 0), m, 17, fade(r->red ? theme.danger : theme.muted, dim));
  float top = m - (l.title + l.detail) / 2, line = top + l.title / 2, room = l.right - l.left - (l.value ? l.value + 12 : 0);
  if (r->title && *r->title) {
    TextStyle t = style(17, 400, fade(ink, dim), 0);
    float least = t.size * .85f;
    while (t.size > least && az_text_width(r->title, t) > room) t.size -= .5f;
    t.max = room;
    az_text(side(x, w, x + l.left, 0), line + under(17), r->title, ends(t, false));
  }
  if (l.detail) kit_words(side(x, w, x + l.left, room), top + l.title + 2, room, r->detail, 13, 400, fade(theme.subtle, dim), false);
  if (l.value) {
    TextStyle t = style(17, 400, fade(theme.subtle, dim), l.value + 1);
    bool far = r->title && *r->title;
    az_text(side(x, w, x + (far ? l.right : l.left), 0), m + under(17), r->value, ends(t, far));
  }
  if (r->toggle) kit_switch(side(x, w, x + w - INSET - 52, 52), m, r->on, dim, r->what, r->n);
  else if (r->go) az_icon(text_right ? AZ_LEFT : AZ_RIGHT, side(x, w, x + w - INSET - 4, 0), m, 13, fade(theme.subtle, .7f * dim));
  else if (r->on) az_icon(AZ_CHECK, side(x, w, x + w - INSET - 8, 0), m, 15, fade(theme.accent, dim));
  if (!r->last) az_fill((Rect){side(x, w, x + l.left, w - l.left - INSET), y + high - .5f, w - l.left - INSET, .5f}, 0, fade(theme.line, a));
  if (can && a > .5f) az_hot((Rect){x, y, w, high}, r->what, r->n, r->title && *r->title ? r->title : r->value ? r->value : "");
  return high;
}
Color kit_ground;
float kit_group(float x, float y, float w, const char *title, float high, float a) {
  if (title && *title) {
    float line = leading(13);
    if (a > .5f) az_head((Rect){x, y, w, line}, title);
    az_text(side(x, w, x + INSET, 0), y + line / 2 + under(13), title, ends(style(13, 600, fade(theme.subtle, a), w - 2 * INSET), false));
    y += line + GAP;
  }
  if (high <= 0 || a <= 0) return y;
  // A single row is a capsule as everything low here is; from there on the corners are the group's.
  az_fill((Rect){x, y, w, high}, CORNER, fade(kit_ground.a > 0 ? kit_ground : theme.sunken, a));
  return y;
}
float kit_note(float x, float y, float w, const char *text, float a) {
  float high = kit_words(x + INSET, y + GAP, w - 2 * INSET, text, 13, 400, fade(theme.subtle, a), false);
  return high ? high + GAP : 0;
}
float kit_note_high(float w, const char *text) { return kit_note(0, 0, w, text, 0); }

// ---- the rest

AzIcon file_icon(const char *name) {
  static const struct { AzIcon icon; const char *ends; } kinds[] = {
      {AZ_FILE_TEXT, " pdf txt text md markdown rtf rtfd doc docx odt pages tex log epub ics vcf srt vtt "},
      {AZ_IMAGE, " jpg jpeg png gif heic heif avif webp tif tiff bmp svg ico dng raw cr2 cr3 nef arw psd ai jxl jp2 "},
      {AZ_FILM, " mov mp4 m4v mkv webm avi mpg mpeg 3gp 3g2 wmv flv ts m2ts mts "},
      {AZ_AUDIO_LINES, " mp3 m4a aac wav aif aiff flac ogg oga opus caf wma mid midi amr m4b "},
      {AZ_FILE_ARCHIVE, " zip gz tgz tar bz2 tbz xz txz zst 7z rar dmg iso jar cab deb rpm pkg lz lzma aar "},
      {AZ_FILE_SPREADSHEET, " xls xlsx xlsm ods numbers csv tsv "},
      {AZ_PRESENTATION, " ppt pptx pps ppsx odp key "},
      {AZ_FILE_CODE, " c h m mm cc cpp cxx hpp hh swift rs go py rb js mjs cjs jsx tsx java kt kts cs php pl lua sh zsh bash fish sql json yaml yml toml xml html htm css scss svelte vue wgsl metal glsl zig hs ml ex exs r jl nix patch diff plist "},
  };
  const char *dot = name ? strrchr(name, '.') : NULL;
  size_t n = dot ? strlen(dot + 1) : 0;
  if (!n || n > 12) return AZ_FILE;
  char end[16] = " ";
  for (size_t i = 0; i < n; i++) end[i + 1] = dot[i + 1] >= 'A' && dot[i + 1] <= 'Z' ? (char)(dot[i + 1] + 32) : dot[i + 1];
  end[n + 1] = ' ', end[n + 2] = 0;
  if (strchr(end + 1, ' ') != end + n + 1) return AZ_FILE;    // "a.b c" has no kind
  for (int i = 0; i < COUNT(kinds); i++)
    if (strstr(kinds[i].ends, end)) return kinds[i].icon;
  return AZ_FILE;
}
void open_choices(const AzChoices *c) {
  if (!c || c->count <= 0) return;
  az_felt(AZ_GRAB);
  az_choices_open(c);
  az_wake();
}
