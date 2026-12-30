// The colours of everything: the web app's themes with the accent and the bubbles that were chosen, melting from one into another.
#include "app.h"
#include <stdio.h>
#include <stdlib.h>

#include "themes.inc"
#define COUNT(a) (int)(sizeof(a) / sizeof *(a))
// So many colours, one after the other, are what a theme is beside its names.
enum { INKS = (sizeof(Theme) - offsetof(Theme, main)) / sizeof(Color) };
static_assert(INKS == 21 && offsetof(Theme, main) % sizeof(float) == 0);
#define INK(t) ((Color *)((char *)(t) + offsetof(Theme, main)))

Theme theme;
uint64_t theme_turn = 1;
Looks looks = {.light = "default", .dark = "default", .accent = "theme", .mine = "theme", .theirs = "theme"};
static bool system_dark, begun;
static Theme from, to;                                        // `theme` is on its way from the one to the other
static float gone = 1;

// ---- colours

static float linear(float c) { return c <= .04045f ? c / 12.92f : powf((c + .055f) / 1.055f, 2.4f); }
static float curved(float c) { return clampf(c <= .0031308f ? c * 12.92f : 1.055f * powf(maxf(c, 0), 1 / 2.4f) - .055f, 0, 1); }
typedef struct { float l, a, b; } Lab;
static Lab lab(Color c) {
  float r = linear(c.r), g = linear(c.g), b = linear(c.b);
  float l = cbrtf(.4122214708f * r + .5363325363f * g + .0514459929f * b), m = cbrtf(.2119034982f * r + .6806995451f * g + .1073969566f * b), s = cbrtf(.0883024619f * r + .2817188376f * g + .6299787005f * b);
  return (Lab){.2104542553f * l + .7936177850f * m - .0040720468f * s, 1.9779984951f * l - 2.4285922050f * m + .4505937099f * s, .0259040371f * l + .7827717662f * m - .8086757660f * s};
}
// As SwiftUI mixes: by what is seen, so that nothing between two colours is muddy.
Color mix(Color a, float k, Color b) {
  if (k <= 0) return a;
  if (k >= 1) return b;
  Lab p = lab(a), q = lab(b), c = {mixf(p.l, q.l, k), mixf(p.a, q.a, k), mixf(p.b, q.b, k)};
  float l = c.l + .3963377774f * c.a + .2158037573f * c.b, m = c.l - .1055613458f * c.a - .0638541728f * c.b, s = c.l - .0894841775f * c.a - 1.2914855480f * c.b;
  l = l * l * l, m = m * m * m, s = s * s * s;
  return (Color){curved(4.0767416621f * l - 3.3077115913f * m + .2309699292f * s), curved(-1.2684380046f * l + 2.6097574011f * m - .3413193965f * s),
                 curved(-.0041960863f * l - .7034186147f * m + 1.7076147010f * s), mixf(a.a, b.a, k)};
}
Color on_color(Color c, float least) {
  float l = .2126f * linear(c.r) + .7152f * linear(c.g) + .0722f * linear(c.b);
  return 1.05f / (l + .05f) >= least ? WHITE : RGB(0x0b0b0c);
}

// ---- themes

const Theme *themes(bool dark, int *count) {
  *count = dark ? COUNT(dark_themes) : COUNT(light_themes);
  return dark ? dark_themes : light_themes;
}
static const Theme *named(const char *id, bool dark) {
  int n;
  const Theme *all = themes(dark, &n);
  for (int i = 0; i < n; i++)
    if (!strcmp(all[i].id, id)) return all + i;
  return all;
}
static const uint32_t *palette(const Theme *t) {
  int own = -1, plain = 0;
  for (int i = 0; i < COUNT(palettes); i++) {
    if (palettes[i].dark != t->dark) continue;
    if (!strcmp(palettes[i].id, t->id ? t->id : "")) own = i;
    if (!strcmp(palettes[i].id, "default")) plain = i;
  }
  return palettes[own < 0 ? plain : own].colors;
}
static Color grey(const uint32_t *p) {                        // halfway between the theme's two neutrals, the last two places
  uint32_t a = p[PLACES - 2], b = p[PLACES - 1], c = 0;
  for (int s = 0; s < 24; s += 8) c |= ((a >> s & 255) + (b >> s & 255) + 1) / 2 << s;
  return RGB(c);
}
// The hues and a grey. The neutrals themselves only repeat what Default gives already.
int swatches(const Theme *t, Swatch out[16]) {
  const uint32_t *p = palette(t);
  int n = 0;
  for (int i = 0; i < PLACES - 2; i++) out[n++] = (Swatch){places[i].id, places[i].name, RGB(p[i])};
  out[n++] = (Swatch){"grey", "Grey", grey(p)};
  return n;
}
bool theme_color(const Theme *t, const char *choice, Color *out) {
  if (!choice) return false;
  if (*choice == '#' && strlen(choice) == 7 && strspn(choice + 1, "0123456789abcdefABCDEF") == 6) return *out = RGB((uint32_t)strtoul(choice + 1, NULL, 16)), true;
  if (strncmp(choice, "p:", 2)) return false;
  const uint32_t *p = palette(t);
  if (!strcmp(choice + 2, "grey")) return *out = grey(p), true;
  for (int i = 0; i < PLACES; i++)
    if (!strcmp(places[i].id, choice + 2)) return *out = RGB(p[i]), true;
  return false;
}
Theme theme_with(const Looks *l, bool dark) {
  Theme t = *named(dark ? l->dark : l->light, dark);
  Color c;
  if (!strcmp(t.id, "default")) {                             // the web's is black on white; on a phone that is the loudest thing on the screen
    t.accent = t.mention = RGB(dark ? 0x4c7dff : 0x2f6bff), t.accent_fg = WHITE;
    t.mine = RGB(dark ? 0x3f6df5 : 0x2f6bff), t.mine_fg = WHITE;
    if (dark) t.main = RGB(0x0a0a0c), t.theirs = t.raised = RGB(0x232327);
    else t.theirs = WHITE, t.theirs_fg = RGB(0x111113), t.raised = RGB(0xf0f0f4);
  }
  if (theme_color(&t, l->accent, &c)) t.accent = t.mention = c, t.accent_fg = on_color(c, 3);
  if (theme_color(&t, l->mine, &c)) t.mine = c, t.mine_fg = on_color(c, 3);
  if (theme_color(&t, l->theirs, &c)) t.raised = t.theirs = mix(c, .82f, t.main);
  return t;
}

float screen_high = 874;
Color mine_at(float y) {
  float k = clampf(y / maxf(screen_high, 1), 0, 1);
  Color top = theme.dark ? mix(theme.mine, .16f, WHITE) : mix(theme.mine, .34f, RGB(0x62d0ff));
  return mix(top, k, theme.mine);
}
// Two lights: the one of whoever it is with, and the accent's. Both are hardly there: words are read on it.
const char *light_who(const char *id) {
  const Chat *r = id ? room(id) : NULL;
  return r && r->dm && r->with ? r->with : id;
}
static Color light_of(const char *who) { return who ? face_tint(who) : theme.accent; }
Color ground_at(const char *who, float part) {
  Color a = mix(theme.main, theme.dark ? .07f : .07f, light_of(who)), b = mix(theme.main, theme.dark ? .05f : .12f, mix(theme.accent, .3f, light_of(who)));
  return mix(a, part, b);
}
void ground_draw(Rect r, const char *who, float alpha) {
  if (alpha <= 0) return;
  Color a = ground_at(who, 0), b = ground_at(who, 1), warm = light_of(who), cool = theme.accent;
  az_gradient(r, 0, fade(a, alpha), fade(b, alpha), 0, 1);
  float side = maxf(r.w, r.h) * .5f, strong = theme.dark ? .09f : .10f;
  az_clip(r);
  az_shadow((Rect){r.x - side * .55f, r.y + r.h * .12f, side, side}, side / 2, side * .42f, fade(warm, strong * alpha));
  az_shadow((Rect){r.x + r.w - side * .45f, r.y + r.h * .48f, side, side}, side / 2, side * .42f, fade(cool, strong * .8f * alpha));
  az_unclip();
}

// ---- which one it is now

static Color solid(Color c, Color ground) { return (Color){mixf(ground.r, c.r, c.a), mixf(ground.g, c.g, c.a), mixf(ground.b, c.b, c.a), 1}; }
static void shown(void) {                                     // the parts of the engine are drawn in it too
  const Theme *t = &theme;
  az_skin_set(&(AzSkin){.light = !t->dark, .ground = t->main, .raised = t->floating, .ink = t->fg, .faint = solid(t->muted, t->main), .fainter = solid(t->subtle, t->main), .line = t->line,
                        .accent = t->accent, .on_accent = t->accent_fg, .red = t->danger, .group = t->sunken, .text = text_scale});
  az_menu_accent = t->accent;
  theme_turn++;
}
void theme_again(void) { shown(); }
static void turns(bool at_once) {
  bool dark = looks.mode == LOOK_DARK || (looks.mode == LOOK_SYSTEM && system_dark);
  Theme t = theme_with(&looks, dark);
  if (!at_once && !memcmp(INK(&t), INK(&to), INKS * sizeof(Color)) && t.id == to.id) return;
  from = theme;
  to = t;
  gone = at_once ? 1 : 0;
  if (at_once) theme = t, shown();
  az_wake();
}
bool theme_step(float dt) {
  if (gone >= 1) return false;
  gone = minf(gone + dt / az_feels[AZ_FEEL_QUICK].seconds, 1);
  if (gone >= 1) theme = to;
  else {
    float k = ease(gone, 0, 1);
    theme = to;                                               // its names are the new one's from the start
    for (int i = 0; i < INKS; i++) {
      Color a = INK(&from)[i], b = INK(&to)[i];
      float w = mixf(a.a, b.a, k), part = w > 0 ? k * b.a / w : k;   // a colour that is hardly there says little of what is between
      INK(&theme)[i] = (Color){mixf(a.r, b.r, part), mixf(a.g, b.g, part), mixf(a.b, b.b, part), w};
    }
  }
  shown();
  return true;
}

static void keeps(char *out, size_t size, const char *name, const char *otherwise) {
  const char *is = keep_text(name);
  az_copy_text(out, size, is && *is ? is : otherwise);
}
void theme_start(void) {
  const char *mode = keep_text("mode");
  looks.mode = !mode ? LOOK_SYSTEM : !strcmp(mode, "light") ? LOOK_LIGHT : !strcmp(mode, "dark") ? LOOK_DARK : LOOK_SYSTEM;
  keeps(looks.light, sizeof looks.light, "theme.light", "default");
  keeps(looks.dark, sizeof looks.dark, "theme.dark", "default");
  keeps(looks.accent, sizeof looks.accent, "theme.accent", "theme");
  keeps(looks.mine, sizeof looks.mine, "bubble.mine", "theme");
  keeps(looks.theirs, sizeof looks.theirs, "bubble.theirs", "theme");
  const char *layout = keep_text("layout");
  looks.rows = layout && !strcmp(layout, "rows");
  begun = true;
  host_light(looks.mode);
  turns(true);
}
void looks_set(const Looks *l) {
  static const char *const modes[] = {"system", "light", "dark"};
  Looks was = looks;
  looks = *l;
  if (was.mode != looks.mode) keep_set_text("mode", modes[looks.mode]), host_light(looks.mode);
  if (strcmp(was.light, looks.light)) keep_set_text("theme.light", looks.light);
  if (strcmp(was.dark, looks.dark)) keep_set_text("theme.dark", looks.dark);
  if (strcmp(was.accent, looks.accent)) keep_set_text("theme.accent", looks.accent);
  if (strcmp(was.mine, looks.mine)) keep_set_text("bubble.mine", looks.mine);
  if (strcmp(was.theirs, looks.theirs)) keep_set_text("bubble.theirs", looks.theirs);
  if (was.rows != looks.rows) keep_set_text("layout", looks.rows ? "rows" : "bubbles"), theme_turn++, az_wake();
  turns(false);
}
void looks_system(bool dark) {
  if (system_dark == dark) return;
  system_dark = dark;
  if (begun) turns(false);
}

// Words in a bubble. In yours the links are the text's own colour: an accent on it might not be read.
AzInk ink_of(bool mine) {
  Color ink = mine ? theme.mine_fg : theme.theirs_fg;
  return (AzInk){.ink = ink, .link = mine ? ink : theme.accent, .name = mine ? ink : theme.mention, .name_ground = fade(mine ? ink : theme.mention, .12f), .code = ink, .code_ground = fade(ink, .12f),
                 .quote = mine ? fade(ink, .7f) : theme.muted, .chosen = fade(mine ? ink : theme.accent, .3f)};
}
