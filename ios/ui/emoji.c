// The sheet with every emoji, your own and the rooms', stickers and GIFs; and emoji in their own colours for whoever draws one.
//
// In a reaction an emoji is a letter in colour, which the engine lays out, paints and keeps. Laying out one it never saw takes a quarter of a thousandth of a second, so
// here, where there are dozens at once, they are pictures (photo.h), painted on other threads and before they are wanted: the grid's 64 at a time on sheets of eight by
// eight, so that a whole screen is two or three pictures; those that were used lately, or are found, or have another skin, each by itself.
//
// Every row has a set height, so where anything is is a sum, and only what is seen is drawn: the last flag costs what the first smile does.
#define Rect MacRect                                          // Apple has one of its own
#include <CoreText/CoreText.h>
#undef Rect
#include "chats.h"
#include "emoji.h"
#include "task.h"
#include "unicode.h"
#include <stdatomic.h>
#include <stdlib.h>

enum { EM_GROUND = IN_EMOJI, EM_CELL, EM_SECTION, EM_TAB, EM_FIELD, EM_CLEAR, EM_BACK, EM_AWAY, EM_SKIN, EM_TILE, EM_GIF, EM_AGAIN };
#define FIND "emoji.find"

// ==== an emoji as a picture ========================================================================

enum { ACROSS = 8, SHEET = ACROSS * ACROSS, GLYPH = 96, GAPS = 4, CELL = GLYPH + GAPS, SHEETS = 32, EMOJI_MOST = SHEET * SHEETS };   // GLYPH: 32 points on a phone, and a size Apple drew them in
static void (*others)(const char *key, int pixels, AzWanted *w);

static CTFontRef font_made(int glyph) {
  CTFontRef f = CTFontCreateWithName(CFSTR("AppleColorEmoji"), 128, NULL);
  CGGlyph g = 0;
  CGSize wide = {128, 0};
  UniChar smile[2] = {0xd83d, 0xde00};
  CGGlyph both[2] = {};
  if (CTFontGetGlyphsForCharacters(f, smile, both, 2)) g = both[0], CTFontGetAdvancesForGlyphs(f, kCTFontOrientationHorizontal, &g, &wide, 1);
  CTFontRef as = CTFontCreateCopyWithAttributes(f, 128 * glyph / (wide.width > 1 ? wide.width : 128), NULL, NULL);
  CFRelease(f);
  return as;
}
static CTFontRef font(void) {                                 // in which an emoji is GLYPH wide; the same for every thread
  static _Atomic(CTFontRef) kept;
  CTFontRef f = kept, none = NULL;
  if (f) return f;
  f = font_made(GLYPH);
  if (atomic_compare_exchange_strong(&kept, &none, f)) return f;
  CFRelease(f);
  return none;
}
static CTLineRef line_of(CTFontRef f, const char *text) {
  CFStringRef s = CFStringCreateWithCString(NULL, text, kCFStringEncodingUTF8);
  if (!s) return NULL;
  CFDictionaryRef how = CFDictionaryCreate(NULL, (const void *[]){kCTFontAttributeName}, (const void *[]){f}, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
  CFAttributedStringRef a = CFAttributedStringCreate(NULL, s, how);
  CTLineRef l = CTLineCreateWithAttributedString(a);
  CFRelease(a), CFRelease(how), CFRelease(s);
  return l;
}
static CGContextRef paper(uint8_t **rgba, int side) {
  *rgba = aza_alloc((size_t)side * (size_t)side * 4);
  CGColorSpaceRef rgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
  CGContextRef c = CGBitmapContextCreate(*rgba, (size_t)side, (size_t)side, 8, (size_t)side * 4, rgb, (CGBitmapInfo)kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big);
  CGColorSpaceRelease(rgb);
  return c;
}
static void draw_one(CGContextRef c, CTFontRef f, const char *text, CGFloat x, CGFloat y) {   // into that square, y up
  CTLineRef l = line_of(f, text);
  if (!l) return;
  double wide = CTLineGetTypographicBounds(l, NULL, NULL, NULL);
  CFArrayRef runs = CTLineGetGlyphRuns(l);
  CGRect box = {{0, 0}, {GLYPH, GLYPH}};
  if (CFArrayGetCount(runs)) {
    CTRunRef r = CFArrayGetValueAtIndex(runs, 0);
    CGGlyph g;
    CTRunGetGlyphs(r, CFRangeMake(0, 1), &g);
    CTFontGetBoundingRectsForGlyphs(CFDictionaryGetValue(CTRunGetAttributes(r), kCTFontAttributeName), kCTFontOrientationHorizontal, &g, &box, 1);
  }
  CGContextSetTextPosition(c, x + (GLYPH - wide) / 2, y + (GLYPH - box.size.height) / 2 - box.origin.y);
  CTLineDraw(l, c);
  CFRelease(l);
}
static void find(const char *key, int pixels, AzWanted *w) {  // on a thread of the engine's
  bool sheet = !strncmp(key, "emojis:", 7);
  if (!sheet && strncmp(key, "emoji:", 6)) return others ? others(key, pixels, w) : az_photo_none(w, true);
  int from = sheet ? atoi(key + 7) * SHEET : 0, n = emoji_count(), side = sheet ? ACROSS * CELL : GLYPH;
  uint8_t *rgba;
  CGContextRef c = paper(&rgba, side);
  CTFontRef f = font();
  if (!sheet) draw_one(c, f, key + 6, 0, 0);
  for (int i = 0; sheet && i < SHEET && from + i < n && !az_photo_unwanted(w); i++) draw_one(c, f, emoji_at(from + i).text, i % ACROSS * CELL + GAPS / 2, side - (i / ACROSS + 1) * CELL + GAPS / 2);
  CGContextFlush(c);
  CGContextRelease(c);
  if (az_photo_unwanted(w)) az_photo_none(w, false);
  else az_photo_pixels(w, rgba, side, side);
  free(rgba);
}
static void finds(void) {                                     // in front of whoever finds all other pictures
  if (az_photo_find != find) others = az_photo_find, az_photo_find = find;
}

static bool pictured(const char *text) {                      // somebody may react with a word
  AzaStr s = aza_str(text);
  while (s.length) {
    uint32_t c = aza_take_char(&s);
    if (c >= 0x1f000 || c == 0xfe0f || c == 0x20e3 || (c >= 0x2190 && c < 0x2c00) || c == 0x203c || c == 0x2049 || c == 0x2122 || c == 0x2139 || c == 0x3030 || c == 0x303d || c == 0x3297 || c == 0x3299 || c == 0xa9 || c == 0xae) return true;
  }
  return false;
}
static TextStyle letter(float size, float a) {                // so that it is that wide
  static float wide;
  if (!wide) wide = az_text_width("😀", (TextStyle){.size = 32, .weight = 400}) / 32;
  return (TextStyle){.size = size / maxf(wide, .5f), .weight = 400, .color = fade(theme.fg, a), .flags = TEXT_CENTER};
}
void emoji_draw(const char *text, float x, float y, float size, float a) {
  if (!text || !*text || a <= 0) return;
  if (pictured(text)) az_text(x, y + size * .376f, text, letter(size, a));
  else az_text(x, y + size * .28f, text, (TextStyle){.size = size * .8f, .weight = 560, .color = fade(theme.fg, a), .flags = TEXT_CENTER, .max = size * 4});
}
// Each size is painted anew, so one that grows under a finger is the same picture made larger: a card of its own.
static void scaled(int begun, float x, float y, float size, float scale) {
  float side = size * scale + 8;
  if (fabsf(scale - 1) < .004f) az_card_keep(begun);
  else az_card_end(begun, (Rect){x - side / 2, y - side / 2, side, side}, 0, scale, (Vec2){x - x * scale, y - y * scale});
}
void emoji_draw_scaled(const char *text, float x, float y, float size, float scale, float a) {
  int begun = az_card_begin();
  typeof(az_text_seen) told = az_text_seen;
  az_text_seen = NULL;                                        // tests are told of words where they stand before they are made smaller
  emoji_draw(text, x, y, size, a);
  az_text_seen = told;
  scaled(begun, x, y, size, scale);
}
static const char *sheet_key(int i) {
  static char keys[SHEETS][16];
  if (!*keys[i]) snprintf(keys[i], sizeof keys[i], "emojis:%d", i);
  return keys[i];
}
static void draw_of_sheet(int i, float x, float y, float size, float a) {
  static const float ALL = ACROSS * CELL;
  int k = i % SHEET;
  az_photo(sheet_key(i / SHEET), (Rect){x - size / 2, y - size / 2, size, size}, &(AzPhoto){.alpha = a, .of = {(k % ACROSS * CELL + GAPS / 2) / ALL, (k / ACROSS * CELL + GAPS / 2) / ALL, GLYPH / ALL, GLYPH / ALL}});
}
static void draw_alone(const char *text, float x, float y, float scale, float a) {
  char key[80];
  snprintf(key, sizeof key, "emoji:%s", text);
  int begun = az_card_begin();
  az_photo(key, (Rect){x - 16, y - 16, 32, 32}, &(AzPhoto){.alpha = a});
  scaled(begun, x, y, 32, scale);
}
static void alone_soon(const char *text) {
  char key[80];
  snprintf(key, sizeof key, "emoji:%s", text);
  az_photo_soon(key, 32, 32);
}
static void recent_soon(void) {
  const char *const *recent;
  for (int n = emoji_recent(&recent); n--;) alone_soon(recent[n]);
}
static void sheets_soon(int from, int to) {
  for (int s = from < 0 ? 0 : from; s <= to && s * SHEET < emoji_count(); s++) az_photo_soon(sheet_key(s), ACROSS * CELL / 3.f, ACROSS * CELL / 3.f);
}

// ---- those this phone's letters have: newer ones come out as a box, or fall apart into several

static uint16_t order[EMOJI_MOST];
static int group_from[10], group_n[10], order_n;
static uint64_t order_turn;
static void in_order(const bool *missing) {
  order_n = 0;
  memset(group_n, 0, sizeof group_n);
  for (int i = 0, n = emoji_count(); i < n && i < EMOJI_MOST; i++) {
    int g = emoji_at(i).group;
    if (missing && missing[i]) continue;
    if (!group_n[g]++) group_from[g] = order_n;
    order[order_n++] = (uint16_t)i;
  }
  order_turn++;
}
static bool drawn_by(CTFontRef f, const char *text) {
  CTLineRef l = line_of(f, text);
  if (!l) return false;
  bool good = CTLineGetTypographicBounds(l, NULL, NULL, NULL) < CTFontGetSize(f) * 1.5;
  CFArrayRef runs = CTLineGetGlyphRuns(l);
  for (CFIndex i = 0; i < CFArrayGetCount(runs) && good; i++) {
    CTRunRef r = CFArrayGetValueAtIndex(runs, i);
    CGGlyph g = 0;
    char name[128] = "";
    CFStringRef ps = CTFontCopyPostScriptName(CFDictionaryGetValue(CTRunGetAttributes(r), kCTFontAttributeName));
    CFStringGetCString(ps, name, sizeof name, kCFStringEncodingUTF8);
    CFRelease(ps);
    if (CTRunGetGlyphCount(r)) CTRunGetGlyphs(r, CFRangeMake(0, 1), &g);
    good = g && strstr(name, "ColorEmoji");
  }
  CFRelease(l);
  return good;
}
static char *looked;                                          // what was found out the last time: "version of the letters, how many emoji|those that aren't there"
static void looks_for_them(void *of) {                        // aside, once for each version of iOS: it is a tenth of a second's work
  static bool missing[EMOJI_MOST];
  CTFontRef f = font();
  char version[128] = "", head[160];
  CFStringRef v = CTFontCopyName(f, kCTFontVersionNameKey);
  if (v) CFStringGetCString(v, version, sizeof version, kCFStringEncodingUTF8), CFRelease(v);
  int n = emoji_count();
  snprintf(head, sizeof head, "%s, %d|", version, n);
  bool same = looked && !strncmp(looked, head, strlen(head)), any = false;
  AzaBuf b = {};
  aza_add_text(&b, head);
  if (same)
    for (char *at = looked + strlen(head), *end; *at; at = end) {
      long i = strtol(at, &end, 10);
      if (end == at) break;
      if (i >= 0 && i < n) missing[i] = any = true;
    }
  else
    for (int i = 0; i < n; i++)
      if (!drawn_by(f, emoji_at(i).text)) missing[i] = any = true, aza_add_format(&b, "%d ", i);
  az_lock();
  if (!same) keep_set_text("emoji.letters", b.at);
  if (any) in_order(missing), az_wake();
  az_unlock();
  aza_free(&b);
  free(looked);
}

// ==== the sheet ====================================================================================

typedef enum { GIFS, STICKERS, EMOJI, TABS } Tab;             // Discord's order
static const char *const tab_name[TABS] = {"GIFs", "Stickers", "Emoji"}, *const tab_hint[TABS] = {"Search GIFs", "Search stickers", "Search emoji"};
static const struct { int id; const char *name; AzIcon icon; } groups[] = {
    {0, "Smileys & emotion", AZ_SMILE}, {1, "People & body", AZ_HAND}, {3, "Animals & nature", AZ_LEAF}, {4, "Food & drink", AZ_UTENSILS}, {5, "Travel & places", AZ_CAR},
    {6, "Activities", AZ_TROPHY},       {7, "Objects", AZ_LIGHTBULB},  {8, "Symbols", AZ_HEART},         {9, "Flags", AZ_FLAG}};
typedef struct { const char *name; AzIcon icon; bool pack, recent; int own, which, count, first; float top, high; } Shelf;   // own, which: where its things begin in `own` or `which`; first: the number of its first one
typedef struct { const char *text, *name; int emoji; const Emote *emote; bool alone; } Thing;   // emoji: which, or -1; alone: not from a sheet: those that were used lately or found would lie on as many as there are of them

enum { RECENT = 24, FOUND = 128 };
static const float TOP = 26, HEAD = 44, ROW = 44, STICKER = 92, PART = 38, TILE = 96, TILE_ROUND = 12;
static struct {
  bool open, stale, trending, felt;
  uint32_t turn;                                              // of its openings: one may still be on its way out as the next comes in
  char *room;
  Picks picks;
  void (*picked)(void *of, const Picked *p);
  void *of;
  Tab tab;
  char query[256], recent[RECENT][64];
  int recent_n, recent_of[RECENT], columns, primed;            // primed: so many first letters were made ready
  float w, row, end;
  uint64_t packs, order;                                      // what it was laid out from
  AZA_LIST(Shelf) sections;
  AZA_LIST(const Emote *) own;
  AZA_LIST(int) which;
  AzScroll list, bar, home, gifs;
  int chosen, at;                                             // the section that was touched, or -1; the one that is seen
  double chosen_at, typing_at;
  Spring slides;                                              // of the tabs' ground
  char *answered;                                             // what the GIFs on the screen answer
  struct { bool on; int emoji, n; Rect from; Spring in; } skins;   // from: where the one that is held lies on the sheet
  struct { bool on; char key[2048], name[256]; float w, h; Spring in; } large;
} e = {.chosen = -1};

static bool finding(void) { return aza_trim(aza_str(e.query)).length; }
static AzScroll *list_now(void) { return e.tab != GIFS ? &e.list : finding() || e.trending ? &e.gifs : &e.home; }

// ---- what is on it, row by row: made when something about it is another

static Shelf *section_new(const char *name, AzIcon icon) {
  Shelf s = {.name = name, .icon = icon, .own = (int)e.own.count, .which = (int)e.which.count};
  if (e.sections.count) s.first = e.sections.items[e.sections.count - 1].first + e.sections.items[e.sections.count - 1].count;
  AZA_PUSH(&e.sections, s);
  return e.sections.items + e.sections.count - 1;
}
static bool fits(const Emote *m) { return e.tab == STICKERS ? m->sticker : m->emoji; }
static void lower(const char *s, char *out, size_t room) {
  AzaBuf b = {};
  aza_add_lower(&b, aza_trim(aza_str(s)));
  az_copy_text(out, room, b.length ? b.at : "");            // room is made, but nothing written there, for no text
  aza_free(&b);
}
static void lay_out(void) {
  const EmotePack *packs;
  int n = emote_packs(e.room, &packs);
  char words[256];
  lower(e.query, words, sizeof words);
  e.stale = false;
  e.packs = emotes_turn(), e.order = order_turn;
  e.sections.count = e.own.count = e.which.count = 0;
  e.columns = e.tab == STICKERS ? 4 : 8;
  while (e.w / e.columns > (e.tab == STICKERS ? 128 : 64)) e.columns *= 2;   // on something wider than a phone
  e.row = e.tab == STICKERS ? STICKER : ROW;
  if (!*words) {
    if (e.tab == EMOJI && e.recent_n) {
      Shelf *s = section_new("Recent", AZ_CLOCK);
      s->recent = true, s->count = e.recent_n;
    }
    for (int i = 0; i < n; i++) {
      size_t before = e.own.count;
      for (int k = 0; k < packs[i].count; k++)
        if (fits(packs[i].emotes + k)) AZA_PUSH(&e.own, packs[i].emotes + k);
      if (e.own.count == before) continue;
      Shelf *s = section_new(packs[i].name, (AzIcon)AZ_NONE);
      s->pack = true, s->own = (int)before, s->count = (int)(e.own.count - before);
    }
    for (size_t g = 0; g < sizeof groups / sizeof *groups && e.tab == EMOJI; g++) {
      if (!group_n[groups[g].id]) continue;
      Shelf *s = section_new(groups[g].name, groups[g].icon);
      s->count = group_n[groups[g].id];
      for (int k = 0; k < s->count; k++) AZA_PUSH(&e.which, order[group_from[groups[g].id] + k]);
    }
  } else {
    if (*words == ':') memmove(words, words + 1, strlen(words));
    size_t long_ = strlen(words);
    if (long_ && words[long_ - 1] == ':') words[--long_] = 0;
    Shelf *s = section_new(NULL, (AzIcon)AZ_NONE);
    s->pack = true;
    for (int how = 0; how < 3; how++)                         // it, then what begins with it, then what has it anywhere
      for (int i = 0; i < n; i++)
        for (int k = 0; k < packs[i].count; k++) {
          const Emote *m = packs[i].emotes + k;
          char code[256];
          if (!fits(m)) continue;
          lower(m->code, code, sizeof code);
          const char *is = strstr(code, words);
          if (is && how == (is != code ? 2 : code[long_] ? 1 : 0)) AZA_PUSH(&e.own, m);
        }
    e.sections.items[0].count = (int)e.own.count;
    if (e.tab == EMOJI) {
      static uint8_t there[EMOJI_MOST];
      int hits[FOUND + 64], found = emoji_search(e.query, hits, FOUND + 64);
      memset(there, 0, sizeof there);
      for (int i = 0; i < order_n; i++) there[order[i]] = 1;
      s = section_new(NULL, (AzIcon)AZ_NONE);
      for (int i = 0; i < found && e.which.count < FOUND; i++)
        if (there[hits[i]]) AZA_PUSH(&e.which, hits[i]);
      s->count = (int)e.which.count;
    }
  }
  float y = *words ? GAP : 0;
  for (size_t i = 0; i < e.sections.count; i++) {
    Shelf *s = e.sections.items + i;
    s->top = y;
    s->high = (s->name ? HEAD : 0) + (float)((s->count + e.columns - 1) / e.columns) * e.row;
    y += s->high;
  }
  e.end = y;
}
static void fresh(void) {
  if (e.stale || e.packs != emotes_turn() || e.order != order_turn) lay_out();
}
static bool nothing(void) {
  for (size_t i = 0; i < e.sections.count; i++)
    if (e.sections.items[i].count) return false;
  return true;
}
static Thing thing_in(const Shelf *s, int i) {
  if (s->pack) {
    const Emote *m = e.own.items[s->own + i];
    return (Thing){m->url, e.tab == STICKERS && m->body ? m->body : say(":%s:", m->code), -1, m, true};
  }
  if (s->recent) return (Thing){e.recent[i], e.recent_of[i] < 0 ? e.recent[i] : emoji_at(e.recent_of[i]).label, e.recent_of[i], NULL, true};
  int k = e.which.items[s->which + i];
  const char *yours = emoji_yours(k);
  return (Thing){yours, emoji_at(k).label, k, NULL, !s->name || strcmp(yours, emoji_at(k).text)};
}
static bool thing(int n, Thing *out) {
  fresh();
  for (size_t i = 0; i < e.sections.count; i++) {
    const Shelf *s = e.sections.items + i;
    if (n >= s->first && n < s->first + s->count) return *out = thing_in(s, n - s->first), true;
  }
  return false;
}

// ---- picked

static void chose(const Picked *p) {
  void (*picked)(void *, const Picked *) = e.picked;
  void *of = e.of;
  if (!e.open || !picked) return;
  e.picked = NULL;                                            // once
  az_felt(AZ_TICK);
  az_type_end();
  az_sheet_close();
  picked(of, p);
}
// The first letter finds dozens: while the keyboard comes up, what each of them would is painted, a letter's in each frame.
static void first_letters(void) {
  if (!az_typing_is(FIND) || e.tab != EMOJI || finding() || e.primed == 26) return;
  int hits[32], n = emoji_search((char[]){(char)('a' + e.primed++), 0}, hits, 32);
  for (int i = 0; i < n; i++) alone_soon(emoji_yours(hits[i]));
  az_more();
}
static void chose_text(const char *text) {
  char now[64];                                               // it may be one of the recent ones, which are about to be others
  az_copy_text(now, sizeof now, text);
  if (!e.picked) return;
  emoji_used(now);
  recent_soon();
  chose(&(Picked){.kind = PICKED_EMOJI, .text = now});
}
static void chose_thing(const Thing *t) {
  const Emote *m = t->emote;
  if (!m) return chose_text(t->text);
  chose(&(Picked){.kind = e.tab == STICKERS ? PICKED_STICKER : PICKED_CUSTOM, .text = m->code, .address = m->url, .body = m->body ? m->body : m->code, .mime = m->mime, .w = m->w, .h = m->h, .bytes = m->bytes});
}

// ---- looking for something

static void wants_gifs(bool typed) {
  char words[256];
  az_copy_text(words, sizeof words, e.query);
  AzaStr s = aza_trim(aza_str(words));
  if (s.length) words[s.at - words + (ptrdiff_t)s.length] = 0;
  gifs_want(e.tab != GIFS ? NULL : s.length ? s.at : e.trending ? "" : NULL, typed);
}
static void look_for(const char *text, bool typed) {
  if (!strcmp(e.query, text)) return;
  bool was = finding();
  az_copy_text(e.query, sizeof e.query, text);
  e.stale = true;
  e.chosen = -1;
  if (e.tab != GIFS) az_scroll_reset(&e.list);
  else if (!was && !e.trending) az_scroll_reset(&e.gifs);
  wants_gifs(typed);
}
static void typed(const char *text, bool done) {
  (void)done;
  if (e.open) look_for(text, true);
}
static void goes_to(Tab t) {
  if (e.tab == t) return;
  az_felt(AZ_TICK);
  az_type_end();
  e.tab = t;
  e.trending = false;
  *e.query = 0;
  e.stale = true;
  e.chosen = -1, e.at = -1;
  e.slides.to = (float)t;
  az_scroll_reset(&e.list), az_scroll_reset(&e.bar), az_scroll_reset(&e.home), az_scroll_reset(&e.gifs);
  wants_gifs(false);
}

// ---- drawn

static float grid_wide(void) { return (e.w - 2 * MARGIN) / (float)e.columns; }
static void draw_thing(const Thing *t, Rect r, int n) {
  float in = az_press(EM_CELL, n), k = 1 + .15f * az_sprung(EM_CELL, n), x = r.x + r.w / 2, y = r.y + r.h / 2;
  bool sticker = e.tab == STICKERS;
  if (n == e.skins.n) e.skins.from = r;
  if (t->emoji >= 0 && az_pressed(EM_CELL, n))                // it may be held yet
    for (int i = emoji_at(t->emoji).skins; i--;) alone_soon(emoji_skin(t->emoji, i));
  if (in > .004f) {
    float side = sticker ? 88 : 44;
    az_fill((Rect){x - side / 2, y - side / 2, side, side}, 12, fade(theme.active, in));
  }
  if (t->emote) {
    float size = (sticker ? 76 : 30) * k;
    Rect at = {x - size / 2, y - size / 2, size, size};
    if (!az_photo(say("emote:%s", t->text), at, &(AzPhoto){.fit = AZ_FITS, .alpha = 1})) az_fill(at, sticker ? 14 : size / 2, theme.sunken);
  } else if (t->alone) draw_alone(t->text, x, y, k, 1);
  else if (k == 1) draw_of_sheet(t->emoji, x, y, 32, 1);
  else {
    int begun = az_card_begin();
    draw_of_sheet(t->emoji, x, y, 32, 1);
    scaled(begun, x, y, 32, k);
  }
  Rect seen = az_clipped(r);
  if (seen.h > 8) az_hot(seen, EM_CELL, n, t->name);
}
static void grid(Rect view, float foot) {
  float wide = grid_wide(), at = e.list.at, indent = maxf(0, (wide - (e.tab == STICKERS ? 76 : 32)) / 2);
  int least = SHEETS, most = -1;
  az_clip_soft(view, at);
  for (size_t i = 0; i < e.sections.count; i++) {
    const Shelf *s = e.sections.items + i;
    float y = view.y + s->top - at;
    if (y > view.y + view.h + 8 * e.row || y + s->high < view.y - 8 * e.row) continue;
    if (s->name && y + HEAD > view.y && y < view.y + view.h) kit_text(MARGIN + indent, y + HEAD - 6 - sized(13) * .3f, s->name, 13, 600, theme.subtle, e.w - 2 * MARGIN - indent), az_head((Rect){0, y, e.w, HEAD}, s->name);
    if (s->name) y += HEAD;
    int from = (int)maxf(0, floorf((view.y - y) / e.row)), rows = (s->count + e.columns - 1) / e.columns, to = (int)clampf(ceilf((view.y + view.h - y) / e.row), 0, (float)rows);
    for (int k = from * e.columns; k < to * e.columns && k < s->count; k++) {
      Thing t = thing_in(s, k);
      draw_thing(&t, (Rect){MARGIN + (float)(k % e.columns) * wide, y + (float)(k / e.columns) * e.row, wide, e.row}, s->first + k);
      if (!t.alone) least = t.emoji / SHEET < least ? t.emoji / SHEET : least, most = t.emoji / SHEET > most ? t.emoji / SHEET : most;
    }
    for (int k = to * e.columns; s->pack && k < (to + 4) * e.columns && k < s->count; k++) az_photo_soon(say("emote:%s", e.own.items[s->own + k]->url), e.tab == STICKERS ? 76 : 30, e.tab == STICKERS ? 76 : 30);
  }
  az_unclip();
  if (e.tab == EMOJI && !finding()) most < 0 ? sheets_soon(0, 2) : sheets_soon(least - 4, most + 4);   // further than a finger can throw it before they are there
  az_scroll_area(&e.list, view, e.end + 20 + foot - view.h);
}
static void bar(float y) {
  int n = (int)e.sections.count, at = 0;
  Rect view = {0, y, e.w, 44};
  for (int i = 0; i < n; i++)
    if (e.sections.items[i].top <= e.list.at + 8) at = i;
  if (e.chosen >= 0 && e.list.by_hand <= e.chosen_at) at = e.chosen;   // the last ones may be too short to come to the top
  if (at != e.at) {
    float x = (float)at * PART;
    if (e.at >= 0) az_scroll_show(&e.bar, x - PART, x + 2 * PART + 2 * MARGIN);
    e.at = at;
  }
  az_clip(view);
  for (int i = 0; i < n; i++) {
    const Shelf *s = e.sections.items + i;
    float x = MARGIN - 1 + (float)i * PART - e.bar.at, m = x + PART / 2, on = az_raised(EM_SECTION, i, i == at), in = az_press(EM_SECTION, i), k = 1 - .1f * az_sprung(EM_SECTION, i);
    if (x > e.w || x + PART < 0) continue;
    if (maxf(on, in) > .004f) az_fill((Rect){m - 18, y + 4, 36, 36}, 18, fade(theme.active, maxf(on, in * .6f)));
    if (s->pack) {
      Rect r = {m - 10 * k, y + 22 - 10 * k, 20 * k, 20 * k};
      if (!az_photo(say("emote:%s", e.own.items[s->own]->url), r, &(AzPhoto){.fit = AZ_FITS, .alpha = mixf(.72f, 1, on), .still = true})) az_fill(r, 10, theme.active);
    } else az_icon(s->icon, m, y + 22, 16 * k, mix(theme.subtle, on, theme.fg));
    Rect seen = az_clipped((Rect){x, y, PART, 44});
    if (seen.w > 8) az_hot(seen, EM_SECTION, i, s->name);
  }
  az_unclip();
  az_scroll_area(&e.bar, view, (float)n * PART + 2 * MARGIN - 2 - e.w);
}
static void tabs(float y) {
  Rect r = {MARGIN, y, e.w - 2 * MARGIN, 44};
  float wide = (r.w - 8 - 8) / TABS;
  bar_glass(r, 22, 1);
  az_fill((Rect){r.x + 4 + e.slides.at * (wide + 4), y + 4, wide, 36}, 18, theme.active);
  for (int i = 0; i < TABS; i++) {
    Rect t = {r.x + 4 + (float)i * (wide + 4), y, wide, 44};
    float in = az_press(EM_TAB, i), on = clampf(1 - fabsf(e.slides.at - (float)i), 0, 1);
    if (in > .004f && i != (int)e.tab) az_fill((Rect){t.x, y + 4, wide, 36}, 18, fade(theme.active, in * .6f));
    az_text(t.x + wide / 2, y + 22 + sized(15) * .355f, tab_name[i], (TextStyle){.size = sized(15), .weight = 600, .color = mix(theme.subtle, on, theme.fg), .flags = TEXT_CENTER, .max = wide - 8});
    az_hot(t, EM_TAB, i, tab_name[i]);
  }
}

// ---- GIFs: tiles until something is looked for, then two columns without gaps

static void gif_key(const char *address, char *out, size_t room) { snprintf(out, room, "gif:%s", address); }
static void gif_at(const char *address, Rect r, int what, int n, const char *name) {
  char key[2048];
  float small = .03f * az_sprung(what, n);
  gif_key(address, key, sizeof key);
  az_photo(key, (Rect){r.x + r.w * small / 2, r.y + r.h * small / 2, r.w * (1 - small), r.h * (1 - small)}, &(AzPhoto){.round = AZ_ROUND(TILE_ROUND), .alpha = 1, .ground = theme.sunken});
  Rect seen = az_clipped(r);
  if (seen.h > 8) az_hot(seen, what, n, name);
}
static void capital(const char *s, char *out, size_t room) {  // "Happy Birthday"
  size_t n = 0;
  for (bool first = true; *s && n + 1 < room; s++) out[n++] = first && *s >= 'a' && *s <= 'z' ? (char)(*s - 32) : *s, first = *s == ' ';
  out[n] = 0;
}
static void tiles(Rect view, float foot, const GifHome *home) {
  float wide = (e.w - 2 * MARGIN - GAP) / 2, high = maxf(TILE, sized(15) * 3);
  int n = home->count + (home->trending != NULL);
  for (int i = 0; i < n; i++) {
    Rect r = {MARGIN + (float)(i % 2) * (wide + GAP), view.y + GAP + (float)(i / 2) * (high + GAP) - e.home.at, wide, high};
    const GifKind *k = home->trending ? i ? home->kinds + i - 1 : NULL : home->kinds + i;
    const char *address = k ? k->address : home->trending->address;
    char name[128], key[2048];
    if (r.y > view.y + view.h * 2 || r.y + high < view.y) continue;
    if (r.y > view.y + view.h) {
      gif_key(address, key, sizeof key);
      az_photo_soon(key, wide, high);
      continue;
    }
    capital(k ? k->name : "trending GIFs", name, sizeof name);
    gif_at(address, r, EM_TILE, i, say("%s", name));         // it is asked for until the next frame
    float small = .03f * az_sprung(EM_TILE, i);               // words on a photograph bring their own dark
    az_fill((Rect){r.x + r.w * small / 2, r.y + r.h * small / 2, r.w * (1 - small), r.h * (1 - small)}, TILE_ROUND, fade(RGB(0x101012), .44f));
    az_text(r.x + wide / 2, r.y + high / 2 + sized(15) * .355f, name, (TextStyle){.size = sized(15), .weight = 640, .color = RGB(0xffffff), .flags = TEXT_CENTER, .max = wide - 16});
  }
  az_unclip();
  az_scroll_area(&e.home, view, GAP + (float)((n + 1) / 2) * (high + GAP) + 20 + foot - view.h);
}
static void columns(Rect view, float foot, const GifsFound *found) {
  float wide = (e.w - 2 * MARGIN - GAP) / 2, down[2] = {GAP, GAP};
  for (int i = 0; i < found->count; i++) {                    // each under the shorter one
    const Gif *g = found->all + i;
    int c = down[1] < down[0];
    float high = clampf(wide * (float)g->h / (float)g->w, 32, wide * 4);
    Rect r = {MARGIN + (float)c * (wide + GAP), view.y + down[c] - e.gifs.at, wide, high};
    down[c] += high + GAP;
    if (r.y > view.y + view.h * 2 || r.y + high < view.y) continue;
    if (r.y > view.y + view.h) {
      char key[2048];
      gif_key(g->address, key, sizeof key);
      az_photo_soon(key, wide, high);
    } else gif_at(g->address, r, EM_GIF, i, g->title);
  }
  az_unclip();
  az_scroll_area(&e.gifs, view, maxf(down[0], down[1]) + 20 + foot - view.h);
}
static void gifs(Rect view, float foot) {
  bool looked_for = finding() || e.trending;
  GifHome home = gifs_home();
  GifsFound found = gifs_found();
  const char *wrong = looked_for ? found.problem : home.problem;
  if (wrong) {
    float y = view.y + 48 + kit_words(MARGIN, view.y + 48, e.w - 2 * MARGIN, wrong, 15, 400, theme.subtle, true) + 12, wide = az_text_width("Retry", (TextStyle){.size = sized(15), .weight = 600}) + 48;
    kit_pill((Rect){(e.w - wide) / 2, y, wide, 44}, AZ_NONE, "Retry", PILL, true, 1, EM_AGAIN, 0);
    return;
  }
  if (looked_for && found.what && (!e.answered || strcmp(e.answered, found.what))) free(e.answered), e.answered = strdup(found.what), az_scroll_reset(&e.gifs);
  if (looked_for && !found.what) return;                      // a moment, the first time
  if (looked_for && !found.count) return (void)kit_empty(e.w, view.y + 48, AZ_SEARCH_X, "No GIFs found", NULL);
  az_clip_soft(view, list_now()->at);
  if (looked_for) columns(view, foot, &found);
  else tiles(view, foot, &home);
}

// ---- over it: the skins of the one that is held, and what is held seen large

static const char *skin_text(int k) { return k < 0 ? emoji_at(e.skins.emoji).text : emoji_skin(e.skins.emoji, k); }
static void skins(float w, float top) {
  float in = clampf(e.skins.in.at, 0, 1);
  if (in < .004f) return;
  int n = emoji_at(e.skins.emoji).skins;
  float wide = 6 * 44 + 16, high = (n > 5 ? 5 : 1) * 44 + 16, x = clampf(e.skins.from.x + e.skins.from.w / 2 - wide / 2, MARGIN / 2, w - MARGIN / 2 - wide), y = e.skins.from.y - high - 4;
  bool under = y < top;
  if (under) y = e.skins.from.y + e.skins.from.h + 4;
  y += (under ? -8 : 8) * (1 - in);
  if (e.skins.on) az_cover(false), az_hot((Rect){0, 0, w, 4096}, EM_AWAY, 0, "Close");
  az_shadow((Rect){x, y + 6, wide, high}, 30, 24, fade(BLACK, (theme.dark ? .5f : .18f) * in));
  az_fill((Rect){x, y, wide, high}, 30, fade(theme.floating, in));
  az_stroke((Rect){x, y, wide, high}, 30, .5f, fade(theme.line, in));
  for (int k = -1; k < n; k++) {                              // the plain one and those alike, then a column for each skin of the first with the others of the second
    int column = k < 5 ? k + 1 : (k - 5) / 4 + 1, row = k < 5 ? 0 : (k - 5) % 4 + 1;
    Rect r = {x + 8 + (float)column * 44, y + 8 + (float)row * 44, 44, 44};
    const char *text = skin_text(k);
    float on = maxf(az_press(EM_SKIN, k + 1), !strcmp(text, emoji_yours(e.skins.emoji)) ? .7f : 0);
    if (on > .004f) az_fill((Rect){r.x + 1, r.y + 1, 42, 42}, 21, fade(theme.active, on * in));
    draw_alone(text, r.x + 22, r.y + 22, 1 + .15f * az_sprung(EM_SKIN, k + 1), in);
    static const char *const names[] = {"No skin tone", "Light", "Medium light", "Medium", "Medium dark", "Dark"};
    if (e.skins.on) az_hot(r, EM_SKIN, k + 1, k < 5 ? names[k + 1] : say("%s and %s", names[(k - 5) / 4 + 1], names[(k - 5) % 4 + 1 + ((k - 5) % 4 >= (k - 5) / 4)]));
  }
}
static void large(float w, float h) {
  float in = clampf(e.large.in.at, 0, 1);
  if (in < .004f) return;
  float most = minf(w - 4 * MARGIN, minf(h * .5f, 320)), k = most / maxf(maxf(e.large.w, e.large.h), 1);
  Vec2 size = {e.large.w * k * mixf(.8f, 1, in), e.large.h * k * mixf(.8f, 1, in)};
  az_fill((Rect){0, 0, w, h + 64}, 0, fade(theme.main, .94f * in));
  az_photo(e.large.key, (Rect){(w - size.x) / 2, (h - size.y) / 2, size.x, size.y}, &(AzPhoto){.fit = AZ_FITS, .alpha = in, .round = AZ_ROUND(e.tab == GIFS ? TILE_ROUND : 0)});
  az_text(w / 2, (h + most) / 2 + 16 + sized(15), e.large.name, (TextStyle){.size = sized(15), .weight = 560, .color = fade(theme.muted, in), .flags = TEXT_CENTER, .max = w - 4 * MARGIN});
}

static void draw(void *of, float w, float h, Rect safe) {
  if (e.w != w) e.w = w, e.stale = true;
  finds();
  fresh();
  // What is on it ends above the keyboard, or where the phone does.
  float y = TOP, foot = maxf(h - safe.y - safe.h, az_keyboard()), left = MARGIN;
  az_behind((Rect){0, 0, w, 160});
  if (e.picks == PICK_ANY) tabs(y), y += 44 + GAP;
  if (e.tab == GIFS && e.trending && !*e.query) {
    float in = az_sprung(EM_BACK, 0);
    bar_piece((Rect){left, y, 44, 44}, EM_BACK, 0, 1);
    az_icon(AZ_LEFT, left + 21, y + 22, 16 * (1 - .06f * in), theme.fg);
    az_hot((Rect){left, y, 44, 44}, EM_BACK, 0, "Back");
    left += 44 + GAP;
  }
  look_field((Rect){left, y, w - MARGIN - left, 44}, FIND, e.query, e.tab == GIFS && e.trending ? "Trending GIFs" : tab_hint[e.tab], 1, EM_FIELD, EM_CLEAR);
  y += 44 + 4;
  if (e.tab == GIFS) gifs((Rect){0, y, w, h - y}, foot);
  else {
    bool looking = finding();
    if (!looking && e.sections.count) bar(y), y += 44;
    if (!nothing()) grid((Rect){0, y, w, h - y}, foot);
    else if (looking) kit_empty(w, y + 48, AZ_SEARCH_X, e.tab == STICKERS ? "No stickers found" : "No emoji found", NULL);
    else if (e.tab == STICKERS && emotes_known(e.room)) kit_empty(w, y + 48, AZ_SMILE, "No stickers yet", NULL);
  }
  first_letters();
  skins(w, 8);
  large(w, h - foot);
  if (az_typing_is(FIND) && list_now()->by_hand > e.typing_at) az_type_end();   // a list that is scrolled is looked at, not written over
}
static bool step(void *of, float dt) {
  if (e.large.on && !az_hand_down()) e.large.on = false;
  e.skins.in.to = e.skins.on, e.large.in.to = e.large.on;
  bool moving = az_moves(&e.slides, dt, AZ_FEEL_QUICK);
  moving |= az_moves(&e.skins.in, dt, AZ_FEEL_QUICK);
  return az_moves(&e.large.in, dt, AZ_FEEL_QUICK) || moving;
}
static void gone(void *of) {
  if ((uint32_t)(uintptr_t)of != e.turn) return;              // another was opened meanwhile
  e.open = false;
  e.picked = NULL;
  e.skins.on = e.large.on = false;
  free(e.room);
  e.room = NULL;
  gifs_want(NULL, false);
}
void open_emoji(const char *room, Picks picks, void (*picked)(void *of, const Picked *p), void *of) {
  const char *const *recent;
  char *its = room ? strdup(room) : NULL;
  az_type_end();
  free(e.room);
  e.room = its;
  e.open = e.stale = true;
  e.turn++;
  e.picks = picks, e.picked = picked, e.of = of;
  e.tab = EMOJI, e.slides = (Spring){EMOJI, EMOJI, 0};
  e.trending = false;
  *e.query = 0;
  e.chosen = e.at = -1, e.primed = 0;
  e.skins.on = e.large.on = false;
  e.skins.in = e.large.in = (Spring){};
  e.list = e.bar = e.home = e.gifs = (AzScroll){};
  e.recent_n = emoji_recent(&recent);                         // as they are now: they don't change places while it is open
  for (int i = 0; i < e.recent_n; i++) az_copy_text(e.recent[i], sizeof e.recent[i], recent[i]), e.recent_of[i] = emoji_index(recent[i]);
  finds();
  sheets_soon(0, 4), recent_soon();
  emotes_want(room);
  if (picks == PICK_ANY) gifs_want_home();
  az_sheet_open((AzSheetPage){.name = "Emoji", .draw = draw, .step = step, .gone = gone, .half = true, .of = (void *)(uintptr_t)e.turn});
  az_wake();
}

// ---- touched

static void show_large(const char *key, const char *name, float w, float h) {
  az_copy_text(e.large.key, sizeof e.large.key, key);
  az_copy_text(e.large.name, sizeof e.large.name, name);
  e.large.w = w > 0 ? w : 1, e.large.h = h > 0 ? h : 1;
  e.large.on = true;
  az_type_end();
  az_felt(AZ_GRAB);
}
static bool hold(AzHot h) {
  Thing t;
  if (h.what == EM_CELL && thing(h.n, &t)) {
    if (t.emote) return show_large(say("emote:%s", t.text), t.name, (float)t.emote->w, (float)t.emote->h), true;
    int i = t.emoji;
    if (i < 0 || !emoji_at(i).skins) return false;
    e.skins.emoji = i, e.skins.n = h.n, e.skins.on = true;
    az_type_end();
    az_felt(AZ_GRAB);
    return true;
  }
  GifsFound found = gifs_found();
  if (h.what != EM_GIF || h.n >= found.count) return false;
  char key[2048];
  gif_key(found.all[h.n].address, key, sizeof key);
  return show_large(key, found.all[h.n].title, (float)found.all[h.n].w, (float)found.all[h.n].h), true;
}
static void act(AzHot h, float x, float y) {
  if (h.what >= EM_SET) return emoji_settings_act(h);
  if (!e.open || e.large.on) return;                          // held, and let go of over another
  switch (h.what) {
  case EM_CELL: {
    Thing t;
    if (thing(h.n, &t)) chose_thing(&t);
    return;
  }
  case EM_SECTION:
    if (h.n >= (int)e.sections.count) return;
    az_felt(AZ_TICK);
    e.chosen = h.n, e.chosen_at = az_time();
    az_scroll_to(&e.list, e.sections.items[h.n].top);
    return;
  case EM_TAB: return goes_to((Tab)h.n);
  case EM_FIELD:
    az_type_end();
    e.typing_at = az_time();
    return az_type_as(FIND, e.query, false, AZ_FIELD_SEARCH);
  case EM_CLEAR:
    if (az_typing_is(FIND)) az_type_as(FIND, "", false, AZ_FIELD_SEARCH);
    return look_for("", false);
  case EM_BACK:
    e.trending = false;
    return wants_gifs(false);
  case EM_AWAY: e.skins.on = false; return;
  case EM_SKIN: {
    int k = h.n - 1;
    if (!e.skins.on || k >= emoji_at(e.skins.emoji).skins) return;
    emoji_give_skin(e.skins.emoji, k);
    return chose_text(skin_text(k));
  }
  case EM_TILE: {
    GifHome home = gifs_home();
    int k = h.n - (home.trending != NULL);
    if (k >= home.count) return;
    az_type_end();
    if (k < 0) e.trending = true, az_scroll_reset(&e.gifs), wants_gifs(false);
    else look_for(home.kinds[k].name, false);
    return;
  }
  case EM_GIF: {
    GifsFound found = gifs_found();
    char file[512];
    if (h.n >= found.count) return;
    const Gif *g = found.all + h.n;
    return chose(&(Picked){.kind = PICKED_GIF, .text = g->title, .address = g->address, .body = gif_file(g, file, sizeof file), .mime = "image/webp", .w = g->w, .h = g->h});
  }
  case EM_AGAIN: return gifs_again();
  }
}
static uint64_t which(int what, int n) {                      // a list that changes under a finger isn't touched where it was
  Thing t;
  if (what >= EM_SET) return emoji_settings_which(what, n);
  if (what == EM_CELL) return thing(n, &t) ? key_of(t.text) : 0;
  if (what == EM_GIF) {
    GifsFound found = gifs_found();
    return n < found.count ? key_of(found.all[n].id) : 0;
  }
  return 0;
}
static AzGrab grab(const AzHand *h) { return emoji_settings_grab(h); }
static AzValue value(int what, int n) {
  if (what >= EM_SET) return emoji_settings_value(what, n);
  return (AzValue){.kind = AZ_BUTTON, .on = (what == EM_TAB && n == (int)e.tab) || (what == EM_SECTION && n == e.at)};
}
static void nudge(int what, int n, int by) { emoji_settings_nudge(what, n, by); }

void emoji_start(void) {
  ui_part(&(Part){.from = IN_EMOJI, .act = act, .hold = hold, .grab = grab, .which = which, .value = value, .nudge = nudge});
  ui_typed(FIND, typed);
  emotes_start();
  emoji_settings_start();
  in_order(NULL);
  const char *last = keep_text("emoji.letters");
  looked = last ? strdup(last) : NULL;
  aza_run(aza_pool_new("emoji", 1), looks_for_them, NULL);
  finds();
  sheets_soon(0, 1), recent_soon();                           // what the first opening shows
}
