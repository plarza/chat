// The sheet with every emoji, your own and the rooms', stickers and GIFs; and emoji in their own colours for whoever draws one.
//
// In a reaction an emoji is a letter in colour, which the engine lays out, paints and keeps. Laying out one it never saw takes a quarter of a thousandth of a second, so
// here, where there are dozens at once, they are pictures (photo.h), painted on other threads and before they are wanted: the grid's 64 at a time on sheets of eight by
// eight, so that a whole screen is two or three pictures; those that were used lately, or are found, or have another skin, each by itself.
//
// Every row has a set height, so where anything is is a sum, and only what is seen is drawn: the last flag costs what the first smile does.
#ifndef __wasm__
#define Rect MacRect                                          // Apple has one of its own
#include <CoreText/CoreText.h>
#undef Rect
#endif
#include "bars.h"
#include "chats.h"
#include "emoji.h"
#include "task.h"
#include "unicode.h"
#include <stdatomic.h>
#include <stdlib.h>

enum { EM_CELL = IN_EMOJI, EM_SECTION, EM_ABOUT, EM_TAB, EM_FIELD, EM_CLEAR, EM_AWAY, EM_SKIN, EM_GIF, EM_SEND, EM_AGAIN };
#define FIND "emoji.find"

// ==== an emoji as a picture ========================================================================

enum { ACROSS = 8, SHEET = ACROSS * ACROSS, GLYPH = 96, GAPS = 4, CELL = GLYPH + GAPS, SHEETS = 32, EMOJI_MOST = SHEET * SHEETS };   // GLYPH: 32 points on a phone, and a size Apple drew them in
static void (*others)(const char *key, int pixels, AzWanted *w);

#ifndef __wasm__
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
#else                                                         // Chrome paints them, in its own letters
JS_CALL(emoji_paper) void js_paper(int side);
JS_CALL(emoji_one) void js_one(const char *text, int x, int y, int size);
JS_CALL(emoji_pixels) void js_pixels(uint8_t *rgba);
static void find(const char *key, int pixels, AzWanted *w) {
  bool sheet = !strncmp(key, "emojis:", 7);
  if (!sheet && strncmp(key, "emoji:", 6)) return others ? others(key, pixels, w) : az_photo_none(w, true);
  int from = sheet ? atoi(key + 7) * SHEET : 0, n = emoji_count(), side = sheet ? ACROSS * CELL : GLYPH;
  uint8_t *rgba = aza_alloc((size_t)side * (size_t)side * 4);
  js_paper(side);
  if (!sheet) js_one(key + 6, 0, 0, GLYPH);
  for (int i = 0; sheet && i < SHEET && from + i < n; i++) js_one(emoji_at(from + i).text, i % ACROSS * CELL + GAPS / 2, i / ACROSS * CELL + GAPS / 2, GLYPH);
  js_pixels(rgba);
  az_photo_pixels(w, rgba, side, side);
  free(rgba);
}
#endif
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
  if (!strncmp(text, "mxc://", 6)) return az_photo_soon(say("emote:%s", text), 32, 32);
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
#ifndef __wasm__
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
#endif
static char *looked;                                          // what was found out the last time: "version of the letters, how many emoji|those that aren't there"
#ifndef __wasm__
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
#else
static void looks_for_them(void *of) {}                       // Chrome draws what it has in whatever letters the computer has
#endif

// ==== the sheet ====================================================================================
// One line at its head: what is looked for, and beside it which of the three this is. All the rest is what one came for, up to the sheet's foot, where one bar floats with
// its places: the kinds of emoji, the packs of stickers, what GIFs are about. The three are the same page with something else on it.

typedef enum { EMOJI, STICKERS, GIFS, TABS } Tab;
static const char *const tab_name[TABS] = {"Emoji", "Stickers", "GIFs"}, *const tab_hint[TABS] = {"Search emoji", "Search stickers", "Search GIFs"};
static const struct { int id; const char *name; AzIcon icon; } groups[] = {
    {0, "Smileys & emotion", AZ_SMILE}, {1, "People & body", AZ_HAND}, {3, "Animals & nature", AZ_LEAF}, {4, "Food & drink", AZ_UTENSILS}, {5, "Travel & places", AZ_CAR},
    {6, "Activities", AZ_TROPHY},       {7, "Objects", AZ_LIGHTBULB},  {8, "Symbols", AZ_HEART},         {9, "Flags", AZ_FLAG}};
typedef struct { const char *name; AzIcon icon; bool pack; int first, count; float top, high; } Shelf;   // first: which of the cells it begins with
typedef struct { const char *text; const Emote *emote; int emoji; bool alone; } Cell;   // text: as it was used, or NULL; emoji: which, or -1; alone: not from a sheet: those that were used lately or found would lie on as many as there are of them
typedef struct { const char *text, *name; int emoji; const Emote *emote; bool alone; } Thing;
typedef struct { AzaArena words; char *what; Gif *all; int count, *come, n; bool *is; } Set;   // GIFs that answer `what`. come: those whose picture is here, in the order they came in: only they have a place

enum { RECENT = 24, FOUND = 128, AHEAD = 8, PACKS = 4 };      // AHEAD: GIFs that are fetched at a time, and that make a page; PACKS: so many of stickers and there is a bar to go from one to the next
static const float TOP = 18, SIGN = 32, SIGN_ROUND = 6, ROW = 46, TILE_ROUND = 12, GRIP = 36, PLACE = 36;
static struct {
  bool open, stale, places;                                   // places: those in the bar fade too, for it is another of the three
  uint32_t turn;                                              // of its openings: one may still be on its way out as the next comes in
  char *room;
  Picks picks;
  void (*picked)(void *of, const Picked *p);
  void *of;
  Tab tab, to;                                                // to: where it is going: what is here fades first
  char query[256], recent[RECENT][64], about[128];            // about: what the GIFs are, if nothing is looked for: "" is what is trending
  int recent_n, columns, primed;                              // primed: so many first letters were made ready
  float w, h, side, step, row, end;                              // side: of what is in a cell; step: from one to the next
  uint64_t packs, order;                                      // what it was laid out from
  AZA_LIST(Shelf) shelves;
  AZA_LIST(Cell) cells;
  AzScroll list, bar, gifs;
  int chosen, at;                                             // the shelf that was touched, or -1; the one that is seen
  double chosen_at, typing_at;
  Spring slides, veil, foot, mark, mark_wide;                 // the ground of the tab that is on; what is fading; the bar, and what is on in it
  bool marked;
  struct { bool on; int emoji, n; Rect from; Spring in; } skins;   // from: where the one that is held lies on the sheet
  struct { AzCard card; char key[2048], name[256]; int n; float w, h; Rect from; Tab tab; } large;
} e = {.chosen = -1};
static Set on, coming;                                        // the GIFs that are seen, and those that will be once enough of them is here

// ---- where one can go: what the bar at the foot has
typedef struct { float x, wide; int what, n, to; const char *name; AzIcon icon; const char *picture; } Place_;   // n up to `to`: the shelves it stands for
static AZA_LIST(Place_) places;
static bool finding(void) { return aza_trim(aza_str(e.query)).length; }
static AzScroll *list_now(void) { return e.tab == GIFS ? &e.gifs : &e.list; }
static Color ground(void) { return theme.sunken; }            // in the dark it is lighter than the page behind it
static float head_high(void) { return TOP + BAR + 4; }
static float name_high(void) { return maxf(36, sized(13) + 22) + (e.tab == STICKERS ? 6 : 0); }

// ---- what is on it, row by row: made when something about it is another

static Shelf *shelf_new(const char *name, AzIcon icon) {
  AZA_PUSH(&e.shelves, ((Shelf){.name = name, .icon = icon, .first = (int)e.cells.count}));
  return e.shelves.items + e.shelves.count - 1;
}
static bool shelf_ends(void) {                                // one with nothing on it isn't there
  Shelf *s = e.shelves.items + e.shelves.count - 1;
  s->count = (int)e.cells.count - s->first;
  if (!s->count) e.shelves.count--;
  return s->count;
}
static bool fits(const Emote *m) { return e.tab == STICKERS ? m->sticker : m->emoji; }
static void adds_own(const Emote *m) { AZA_PUSH(&e.cells, ((Cell){.emote = m, .emoji = -1, .alone = true})); }
static void lower(const char *s, char *out, size_t room) {
  AzaBuf b = {};
  aza_add_lower(&b, aza_trim(aza_str(s)));
  az_copy_text(out, room, b.length ? b.at : "");            // room is made, but nothing written there, for no text
  aza_free(&b);
}
static const Emote *own_at(const EmotePack *packs, int n, const char *url) {
  for (int i = 0; i < n; i++)
    for (int k = 0; k < packs[i].count; k++)
      if (packs[i].emotes[k].emoji && !strcmp(packs[i].emotes[k].url, url)) return packs[i].emotes + k;
  return NULL;
}
static bool begins_word(const char *name, const char *words) {   // a word of it does, which isn't the first
  size_t n = strlen(words);
  for (const char *at = name; (at = strstr(at, words)); at += n)
    if (at > name && strchr(" _-", at[-1])) return true;
  return false;
}
static void finds_them(const EmotePack *packs, int n, char *words) {
  if (*words == ':') memmove(words, words + 1, strlen(words));
  size_t length = strlen(words);
  if (length && words[length - 1] == ':') words[--length] = 0;
  bool few = length < 3;                                      // so few letters are in everything: they begin a word
  shelf_new(NULL, (AzIcon)AZ_NONE);
  for (int how = 0; how < 3 + !few; how++)                    // it, what begins with it, what has a word that does, what has it anywhere
    for (int i = 0; i < n; i++)
      for (int k = 0; k < packs[i].count; k++) {
        const Emote *m = packs[i].emotes + k;
        char code[256];
        if (!fits(m)) continue;
        lower(m->code, code, sizeof code);
        const char *is = strstr(code, words);
        if (is && how == (is == code ? code[length] != 0 : begins_word(code, words) ? 2 : 3)) adds_own(m);
      }
  if (e.tab == EMOJI) {
    static uint8_t there[EMOJI_MOST];
    int hits[FOUND + 64], found = emoji_search(e.query, hits, FOUND + 64), named = 0, from = (int)e.cells.count;
    memset(there, 0, sizeof there);
    for (int i = 0; i < order_n; i++) there[order[i]] = 1;
    // Of one or two letters: what is called so, and after that the best of the rest, no more than fill a row: "hi" is a hibiscus, and a hand that waves.
    for (int pass = few ? 0 : 1; pass < 2; pass++)
      for (int i = 0; i < found && (int)e.cells.count - from < FOUND; i++) {
        if (!there[hits[i]]) continue;
        const char *label = emoji_at(hits[i]).label;
        bool is = few && (!strncasecmp(label, words, length) || begins_word(label, words));
        if (few && is != !pass) continue;
        if (pass && few && (int)e.cells.count >= (from + named + 4 + e.columns - 1) / e.columns * e.columns) break;
        named += is;
        AZA_PUSH(&e.cells, ((Cell){.emoji = hits[i], .alone = true}));
      }
  }
  shelf_ends();
}
static const char *pack_name(const EmotePack *p) {            // one that has no name is its chat's
  if (!strcmp(p->id, "user")) return e.tab == STICKERS ? "Your stickers" : "Your emoji";
  if (strcmp(p->name, "Room emoji")) return p->name;
  char id[256];
  az_copy_text(id, sizeof id, p->id);
  id[strcspn(id, "|")] = 0;
  const Chat *its = room(id);
  return its && its->name ? its->name : "From this chat";
}
static void lay_out(void) {
  const EmotePack *packs;
  int n = emote_packs(e.room, &packs);
  char words[256];
  lower(e.query, words, sizeof words);
  e.stale = false;
  e.packs = emotes_turn(), e.order = order_turn;
  e.shelves.count = e.cells.count = 0;
  // What is in a row begins and ends where the words do: the first one's left and the last one's right are the margins.
  float wide = e.w - 2 * MARGIN;
  e.columns = e.tab == STICKERS ? 4 : 8;
  while (wide / (float)e.columns > (e.tab == STICKERS ? 128 : 64)) e.columns *= 2;   // on something wider than a phone
  if (e.tab == STICKERS) e.side = (wide - GAP * (float)(e.columns - 1)) / (float)e.columns, e.step = e.side + GAP, e.row = e.step;
  else e.side = SIGN, e.step = (wide - SIGN) / (float)(e.columns - 1), e.row = ROW;
  if (*words) finds_them(packs, n, words);
  else {
    if (e.tab == EMOJI) {
      shelf_new("Recent", AZ_CLOCK);
      for (int i = 0; i < e.recent_n && (int)e.cells.count < 2 * e.columns; i++) {
        const char *is = e.recent[i];
        if (strncmp(is, "mxc://", 6)) AZA_PUSH(&e.cells, ((Cell){.text = is, .emoji = emoji_index(is), .alone = true}));
        else if (own_at(packs, n, is)) adds_own(own_at(packs, n, is));   // one that was taken away since, or is another chat's, isn't offered
      }
      shelf_ends();
    }
    for (int i = 0; i < n; i++) {
      shelf_new(pack_name(packs + i), AZ_SPARKLES)->pack = true;
      for (int k = 0; k < packs[i].count; k++)
        if (fits(packs[i].emotes + k)) adds_own(packs[i].emotes + k);
      shelf_ends();
    }
    for (size_t g = 0; g < sizeof groups / sizeof *groups && e.tab == EMOJI; g++) {
      shelf_new(groups[g].name, groups[g].icon);
      for (int k = 0; k < group_n[groups[g].id]; k++) {
        int i = order[group_from[groups[g].id] + k];
        AZA_PUSH(&e.cells, ((Cell){.emoji = i, .alone = strcmp(emoji_yours(i), emoji_at(i).text) != 0}));
      }
      shelf_ends();
    }
  }
  float y = *words ? GAP : 0;
  for (size_t i = 0; i < e.shelves.count; i++) {
    Shelf *s = e.shelves.items + i;
    s->top = y;
    s->high = (s->name ? name_high() : 0) + (float)((s->count + e.columns - 1) / e.columns) * e.row;
    y += s->high;
  }
  e.end = y;
}
static void fresh(void) {
  static float scale;
  if (e.stale || e.packs != emotes_turn() || e.order != order_turn || scale != text_scale) scale = text_scale, lay_out();
}
static bool thing(int n, Thing *out) {
  fresh();
  if (n < 0 || n >= (int)e.cells.count) return false;
  const Cell *c = e.cells.items + n;
  const Emote *m = c->emote;
  if (m) *out = (Thing){m->url, e.tab == STICKERS && m->body && *m->body ? m->body : m->code, -1, m, true};
  else if (c->emoji < 0) *out = (Thing){c->text, c->text, -1, NULL, true};
  else *out = (Thing){c->text ? c->text : emoji_yours(c->emoji), emoji_at(c->emoji).label, c->emoji, NULL, c->alone};
  return true;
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
  if (e.picked && e.tab == EMOJI) emoji_used(m->url);         // yours are among the recent ones as all others are
  chose(&(Picked){.kind = e.tab == STICKERS ? PICKED_STICKER : PICKED_CUSTOM, .text = m->code, .address = m->url, .body = m->body ? m->body : m->code, .mime = m->mime, .w = m->w, .h = m->h, .bytes = m->bytes});
}
static void chose_gif(int n) {
  char file[512];
  if (n < 0 || n >= on.count) return;
  const Gif *g = on.all + n;
  chose(&(Picked){.kind = PICKED_GIF, .text = g->title, .address = g->address, .body = gif_file(g, file, sizeof file), .mime = "image/webp", .w = g->w, .h = g->h});
}

// ---- GIFs: fetched before anybody looks at them, and shown once they are here

static void gif_key(const char *address, char *out, size_t room) { snprintf(out, room, "gif:%s", address); }
static const char *gifs_wanted(void) {                        // the words, "" for what is trending
  static char words[256];
  if (e.to != GIFS || !finding()) return e.about;
  AzaStr s = aza_trim(aza_str(e.query));
  snprintf(words, sizeof words, "%.*s", (int)s.length, s.at);
  return words;
}
static void set_free(Set *s) {
  aza_arena_free(&s->words);
  *s = (Set){};
}
static void set_copy(Set *s, const GifsFound *f) {
  set_free(s);
  s->what = (char *)aza_put_text(&s->words, aza_str(f->what));
  s->all = AZA_PUTS(&s->words, Gif, (size_t)f->count + 1), s->come = AZA_PUTS(&s->words, int, (size_t)f->count + 1), s->is = AZA_PUTS(&s->words, bool, (size_t)f->count + 1);
  memset(s->is, 0, (size_t)f->count + 1);
  for (int i = 0; i < f->count; i++) {
    const Gif *g = f->all + i;
    s->all[i] = (Gif){aza_put_text(&s->words, aza_str(g->id)), aza_put_text(&s->words, aza_str(g->title)), aza_put_text(&s->words, aza_str(g->address)), g->w, g->h};
  }
  s->count = f->count;
}
static float gif_wide(void) { return (e.w - 2 * MARGIN - GAP) / 2; }
static float gif_high(const Gif *g) { return clampf(gif_wide() * (float)g->h / (float)g->w, 32, gif_wide() * 4); }
static bool set_comes(Set *s, int ahead) {                    // true: more is on its way
  int asked = 0;
  for (int i = 0; i < s->count && asked < ahead; i++) {
    char key[2048];
    if (s->is[i]) continue;
    gif_key(s->all[i].address, key, sizeof key);
    if (az_photo_size(key).x > 0) s->is[i] = true, s->come[s->n++] = i;
    else if (az_photo_soon(key, gif_wide(), gif_high(s->all + i)), !az_photo_failed(key)) asked++;   // one that can't be had doesn't hold up the others
  }
  return asked;
}
static bool set_ready(void) { return coming.what && !strcmp(coming.what, gifs_wanted()) && (!coming.count || coming.n >= AHEAD || (coming.n && coming.n == coming.count)); }
static void gifs_come(void) {
  if (e.picks != PICK_ANY) return;
  GifsFound f = gifs_found();
  const char *what = gifs_wanted();
  bool here = on.what && !strcmp(on.what, what);
  if (!here && f.what && !strcmp(f.what, what) && (!coming.what || strcmp(coming.what, what))) set_copy(&coming, &f);
  bool more = !here && coming.what && !strcmp(coming.what, what) && set_comes(&coming, AHEAD);
  if (!here && set_ready() && e.tab != GIFS) set_free(&on), on = coming, coming = (Set){}, az_scroll_reset(&e.gifs);   // nobody sees it
  if (more) az_wake_in(1 / 16.f);                             // what isn't on the screen doesn't say that it has come
}
static void wants_gifs(bool typed) { gifs_want(e.picks == PICK_ANY ? gifs_wanted() : NULL, typed); }

// ---- looking for something, and going from one of the three to another

static void look_for(const char *text, bool typed) {
  if (!strcmp(e.query, text)) return;
  az_copy_text(e.query, sizeof e.query, text);
  e.stale = true;
  e.chosen = -1;
  if (e.tab != GIFS) az_scroll_reset(&e.list);
  else wants_gifs(typed);
}
static void typed(const char *text, bool done) {
  (void)done;
  if (e.open) look_for(text, true);
}
static void goes_to(Tab t) {
  if (e.to == t) return;
  az_felt(AZ_TICK);
  az_type_end();
  e.to = t;
  e.slides.to = (float)t;
  e.skins.on = false;
}
static void turns(void) {                                     // what was here has faded: now the other
  if (e.tab != e.to) {
    e.tab = e.to;
    *e.query = *e.about = 0;
    e.stale = true, e.marked = false;
    e.chosen = e.at = -1;
    az_scroll_reset(&e.list), az_scroll_reset(&e.bar);
    wants_gifs(false);
  }
  if (e.tab == GIFS && set_ready()) set_free(&on), on = coming, coming = (Set){}, az_scroll_reset(&e.gifs);
}

// ---- drawn

static void draw_thing(const Thing *t, Rect r, int n) {
  float k = 1 + (e.tab == STICKERS ? -.04f : .15f) * az_sprung(EM_CELL, n), x = r.x + r.w / 2, y = r.y + r.h / 2;
  if (n == e.skins.n) {
    e.skins.from = r;
    float in = clampf(e.skins.in.at, 0, 1);                   // they are this one's
    if (in > .004f) az_fill((Rect){x - 22, y - 22, 44, 44}, 22, fade(theme.active, in));
  }
  if (t->emoji >= 0 && az_pressed(EM_CELL, n))                // it may be held yet
    for (int i = emoji_at(t->emoji).skins; i--;) alone_soon(emoji_skin(t->emoji, i));
  bool out = n == e.large.n && e.tab == e.large.tab && e.large.card.in.at > .001f;   // it is over there
  if (out) e.large.from = r;
  else if (t->emote) {
    float size = e.side * k;
    Rect at = {x - size / 2, y - size / 2, size, size};
    az_photo(say("emote:%s", t->text), at, &(AzPhoto){.fit = AZ_FITS, .alpha = 1, .round = AZ_ROUND(e.tab == STICKERS ? TILE_ROUND : SIGN_ROUND)});
  } else if (t->alone) draw_alone(t->text, x, y, k, 1);
  else if (k == 1) draw_of_sheet(t->emoji, x, y, SIGN, 1);
  else {
    int begun = az_card_begin();
    draw_of_sheet(t->emoji, x, y, SIGN, 1);
    scaled(begun, x, y, SIGN, k);
  }
  Rect seen = az_clipped((Rect){x - e.step / 2, y - e.row / 2, e.step, e.row});
  if (seen.h > 8) az_hot(seen, EM_CELL, n, t->name);
}
// Any place in the bar is one touch away: how each kind begins is painted before that, and as much as a screen shows of it once a finger is on the bar.
static void begins_soon(void) {
  bool touched = false;
  for (size_t i = 0; i < places.count; i++) touched |= az_pressed(places.items[i].what, places.items[i].n);
  for (size_t i = 0; i < e.shelves.count; i++) {
    const Cell *c = e.cells.items + e.shelves.items[i].first;
    if (!c->emote && !c->text && c->emoji >= 0) sheets_soon(c->emoji / SHEET, c->emoji / SHEET + 2 * touched);
  }
}
static void grid(float h, float foot) {
  float top = head_high(), at = e.list.at, named = name_high();
  int least = SHEETS, most = -1;
  for (size_t i = 0; i < e.shelves.count; i++) {
    const Shelf *s = e.shelves.items + i;
    float y = top + s->top - at;
    if (y > h + 8 * e.row || y + s->high < -8 * e.row) continue;
    if (s->name) {
      if (y + named > 0 && y < h) kit_text(MARGIN, y + named - (e.tab == STICKERS ? 13 : 10), s->name, 13, 600, theme.subtle, e.w - 2 * MARGIN), az_head((Rect){0, y, e.w, named}, s->name);
      y += named;
    }
    int from = (int)maxf(0, floorf(-y / e.row)), rows = (s->count + e.columns - 1) / e.columns, to = (int)clampf(ceilf((h - y) / e.row), 0, (float)rows);
    for (int k = from * e.columns; k < to * e.columns && k < s->count; k++) {
      Thing t;
      if (!thing(s->first + k, &t)) break;
      float high = e.tab == STICKERS ? e.side : e.row;
      draw_thing(&t, (Rect){MARGIN + (float)(k % e.columns) * e.step, y + (float)(k / e.columns) * e.row + (high - e.side) / 2, e.side, e.side}, s->first + k);
      if (!t.alone) least = t.emoji / SHEET < least ? t.emoji / SHEET : least, most = t.emoji / SHEET > most ? t.emoji / SHEET : most;
    }
    for (int k = to * e.columns; s->pack && k < (to + 4) * e.columns && k < s->count; k++) az_photo_soon(say("emote:%s", e.cells.items[s->first + k].emote->url), e.side, e.side);
  }
  if (e.tab == EMOJI && !finding()) begins_soon();
  if (e.tab == EMOJI && !finding()) most < 0 ? sheets_soon(0, 2) : sheets_soon(least - 4, most + 4);   // further than a finger can throw it before they are there
  e.list.head = top, e.list.foot = foot;
  az_scroll_area(&e.list, (Rect){0, 0, e.w, h}, top + e.end + foot + GAP - h);
}
static void gifs(float h, float foot) {                       // two columns without gaps, each under the shorter one
  float top = head_high() + GAP, wide = gif_wide(), down[2] = {};
  if (on.what && strcmp(on.what, gifs_wanted()) && gifs_found().problem) set_free(&on);   // what was asked for can't be had, and this isn't it
  if (!on.what) {
    if (!gifs_found().problem) return;
    static const char wrong[] = "GIFs can’t be reached right now";   // why is nothing one could do something about
    float y = top + 40 + kit_words(MARGIN, top + 40, e.w - 2 * MARGIN, wrong, 17, 400, theme.subtle, true) + 16, pill = az_text_width("Try again", (TextStyle){.size = sized(15), .weight = 600}) + 48;
    return kit_pill((Rect){(e.w - pill) / 2, y, pill, 44}, AZ_NONE, "Try again", PILL, true, 1, EM_AGAIN, 0);
  }
  if (!on.count) return (void)kit_empty(e.w, top + 40, AZ_SEARCH_X, *on.what ? say("No GIFs for “%s”", on.what) : "No GIFs", NULL);
  for (int k = 0; k < on.n; k++) {
    int i = on.come[k], c = down[1] < down[0];
    const Gif *g = on.all + i;
    float high = gif_high(g);
    Rect r = {MARGIN + (float)c * (wide + GAP), top + down[c] - e.gifs.at, wide, high};
    down[c] += high + GAP;
    if (r.y > h * 2 || r.y + high < -h) continue;
    char key[2048];
    gif_key(g->address, key, sizeof key);
    if (i == e.large.n && e.large.tab == GIFS && e.large.card.in.at > .001f) {
      e.large.from = r;
      continue;
    }
    if (r.y > h || r.y + high < 0) {
      az_photo_soon(key, wide, high);
      continue;
    }
    float small = .04f * az_sprung(EM_GIF, i);
    az_photo(key, (Rect){r.x + wide * small / 2, r.y + high * small / 2, wide * (1 - small), high * (1 - small)}, &(AzPhoto){.round = AZ_ROUND(TILE_ROUND), .alpha = 1, .ground = theme.active});
    Rect seen = az_clipped(r);
    if (seen.h > 8) az_hot(seen, EM_GIF, i, g->title);
  }
  float end = top + maxf(down[0], down[1]);
  if (end - e.gifs.at < h * 3 && set_comes(&on, AHEAD)) az_wake_in(1 / 16.f);
  e.gifs.head = top, e.gifs.foot = foot;
  az_scroll_area(&e.gifs, (Rect){0, 0, e.w, h}, end + foot - h);
}

// ---- its head: one line

static void tab_sign(int i, float x, float y, float k, Color c) {
  if (i != GIFS) return az_icon(i == EMOJI ? AZ_SMILE : AZ_STICKER, x, y, 20 * k, c);
  Rect r = {x - 12.5f * k, y - 8.5f * k, 25 * k, 17 * k};        // there is no sign for it but its name
  az_stroke(r, 4.5f * k, 1.6f * k, c);
  az_text(x, y + 3.7f * k, "GIF", (TextStyle){.size = 10.5f * k, .weight = 800, .color = c, .flags = TEXT_CENTER});
}
static void head(void) {
  static const float WIDE = 42;
  float y = TOP, right = e.w - MARGIN;
  mirror_wide = e.w;
  float under = clampf(list_now()->at, 0, 32);                // at its top nothing lies under it
  if (under > 0) kit_melt((Rect){0, 0, e.w, head_high() + under}, TOP + BAR * .5f, ground(), false);
  else az_behind((Rect){0, 0, e.w, head_high()});
  az_fill((Rect){(e.w - GRIP) / 2, 6, GRIP, 5}, 2.5f, fade(theme.fg, .22f));
  if (e.picks == PICK_ANY) {
    float from = right - TABS * WIDE + (WIDE - PLACE) / 2;
    put_fill((Rect){from + e.slides.at * WIDE, y + (BAR - PLACE) / 2, PLACE, PLACE}, PLACE / 2, theme.active);
    for (int i = 0; i < TABS; i++) {
      float x = from + (float)i * WIDE + PLACE / 2, in = clampf(1 - fabsf(e.slides.at - (float)i), 0, 1);
      tab_sign(i, flip_x(x), y + BAR / 2, 1 - .08f * az_sprung(EM_TAB, i), mix(theme.muted, in, theme.fg));
      put_hot((Rect){x - WIDE / 2, y, WIDE, BAR}, EM_TAB, i, tab_name[i]);
    }
    right -= TABS * WIDE + GAP - (WIDE - PLACE) / 2;
  }
  float wide = right - MARGIN;
  const char *hint = tab_hint[e.to];                          // "Search" alone where there is no room for all of it
  if (az_text_width(hint, set(16, 430, theme.fg)) > wide - 56) hint = "Search";
  look_field((Rect){MARGIN, y, wide, BAR}, FIND, e.tab == e.to ? e.query : "", hint, 1, EM_FIELD, EM_CLEAR);
}

// ---- its foot: where one can go

static const char *capital(const char *s) { return say("%c%s", *s >= 'a' && *s <= 'z' ? *s - 32 : *s, *s ? s + 1 : s); }
static TextStyle word_style(Color c) { return (TextStyle){.size = sized(15), .weight = 560, .color = c, .flags = TEXT_CENTER}; }
static bool has_places(Tab t) {
  const EmotePack *packs;
  int n = t == STICKERS ? emote_packs(e.room, &packs) : 0, some = 0;
  for (int i = 0; i < n; i++)
    for (int k = 0; k < packs[i].count; k++)
      if (packs[i].emotes[k].sticker) {
        some++;
        break;
      }
  return t == EMOJI || (t == GIFS ? gifs_home().count > 0 : some >= PACKS);
}
static float places_made(float wide) {                        // gives back how wide they are, all of them
  float x = 0;
  places.count = 0;
  if (e.tab == GIFS) {
    GifHome home = gifs_home();
    for (int i = -1; i < home.count; i++) {
      const char *name = i < 0 ? "Trending" : home.kinds[i].name;
      if (i >= 0 && !strcasecmp(name, "trending gifs")) continue;
      float w = az_text_width(capital(name), word_style(theme.fg)) + 28;
      AZA_PUSH(&places, ((Place_){.x = x, .wide = w, .what = EM_ABOUT, .n = i + 1, .to = i + 2, .name = name}));
      x += w;
    }
    return home.count ? x : 0;
  }
  if (finding() || (e.tab == STICKERS && e.shelves.count < PACKS)) return 0;
  for (int i = 0, n = (int)e.shelves.count; i < n; i++) {
    const Shelf *s = e.shelves.items + i;
    // All packs are one place, and what follows one another in the end is two and two: so each has room for a finger, and all of them are there at once.
    static const struct { const char *first, *second, *name; AzIcon icon; } pairs[] = {{"Activities", "Objects", "Activities & objects", AZ_TROPHY}, {"Symbols", "Flags", "Symbols & flags", AZ_FLAG}};
    Place_ *was = places.count ? places.items + places.count - 1 : NULL;
    bool joins = e.tab == EMOJI && i && s->pack && s[-1].pack;
    for (int k = 0; k < 2 && e.tab == EMOJI && i && !s->pack; k++)
      if (!strcmp(s->name, pairs[k].second) && !strcmp(s[-1].name, pairs[k].first)) joins = true, was->name = pairs[k].name, was->icon = pairs[k].icon;
    if (joins) {
      was->to = i + 1;
      continue;
    }
    AZA_PUSH(&places, ((Place_){.what = EM_SECTION, .n = i, .to = i + 1, .name = s->name, .icon = s->icon, .picture = e.tab == STICKERS ? e.cells.items[s->first].emote->url : NULL}));
  }
  float each = e.tab == EMOJI && places.count ? wide / (float)places.count : BAR;
  if (e.tab == EMOJI && each < PLACE) each = wide / (floorf(wide / PLACE) - .5f);   // on a narrow phone they go by to the side, and half of one says so
  for (size_t i = 0; i < places.count; i++) places.items[i].x = (float)i * each, places.items[i].wide = each;
  return each * (float)places.count;
}
static void shelf_shown(int n) {
  if (n < 0 || n >= (int)e.shelves.count) return;
  e.chosen = n, e.chosen_at = az_time();
  az_scroll_reset(&e.list);                                   // at once: what lies between is nothing one wants to see go by
  e.list.at = clampf(e.shelves.items[n].top, 0, maxf(e.list.end, 0));
}
static Rect bar_at;
static void along(const AzHand *h) {                          // a finger goes from one to the next without being lifted
  static int last = -1;
  if (h->phase == AZ_TOUCH) last = -1;
  for (size_t i = 0; i < places.count; i++) {
    const Place_ *p = places.items + i;
    float x = h->x - bar_at.x - 4;
    if (h->phase == AZ_GONE || (x < p->x && i) || (x >= p->x + p->wide && i + 1 < places.count) || last == p->n) continue;
    az_felt(AZ_TICK), last = p->n;
    return shelf_shown(p->n);
  }
}
static void bar(float h, float edge, float safe_foot) {
  Stands s = kit_stands(edge, safe_foot);
  Rect r = {s.side, h - edge - s.over - BAR, e.w - 2 * s.side, BAR};
  float all = places_made(r.w - 8), in = clampf(e.foot.at, 0, 1), a = in * (e.places ? 1 - clampf(e.veil.at, 0, 1) : 1);
  e.foot.to = has_places(e.to) && (e.to != e.tab || !finding());
  if (in < .004f) return;
  if (all > 0 && all < r.w - 9) r.w = all + 8, r.x = (e.w - r.w) / 2;
  bar_at = r;
  az_shadow((Rect){r.x, r.y + 4, r.w, r.h}, BAR / 2, 20, fade(BLACK, (theme.dark ? .30f : .10f) * in));
  bar_glass(r, BAR / 2, in);
  if (a < .004f || !places.count) return;

  int at = 0, one = 0;
  for (size_t i = 0; i < e.shelves.count; i++)
    if (e.shelves.items[i].top <= e.list.at + 8) at = (int)i;
  if (e.chosen >= 0 && e.list.by_hand <= e.chosen_at) at = e.chosen;   // the last ones may be too short to come to the top
  if (e.tab == GIFS) at = 0;
  for (size_t i = 0; i < places.count; i++) {
    const Place_ *p = places.items + i;
    if (e.tab == GIFS ? p->n && !strcmp(p->name, e.about) : at >= p->n && at < p->to) one = (int)i;
  }
  Place_ is = places.items[one];
  float round = minf(is.wide, PLACE), wide = e.tab == GIFS ? is.wide : maxf(round, minf(PLACE, is.wide + 2));
  if (one != e.at && e.at >= 0) az_scroll_show(&e.bar, is.x - 44, is.x + is.wide + 44);
  e.at = one;
  e.mark.to = is.x + is.wide / 2, e.mark_wide.to = wide;
  if (!e.marked) e.mark = (Spring){e.mark.to, e.mark.to, 0}, e.mark_wide = (Spring){wide, wide, 0}, e.marked = true;

  int begun = az_card_begin();                                // cut to its round ends
  float x0 = r.x + 4 - e.bar.at, m = r.y + BAR / 2, ground_high = e.tab == GIFS ? PLACE : minf(PLACE, wide);
  az_fill((Rect){x0 + e.mark.at - e.mark_wide.at / 2, m - ground_high / 2, e.mark_wide.at, ground_high}, ground_high / 2, fade(theme.active, a));
  for (size_t i = 0; i < places.count; i++) {
    const Place_ *p = places.items + i;
    float x = x0 + p->x, lit = az_raised(p->what, p->n, (int)i == one), k = 1 - .08f * az_sprung(p->what, p->n);
    if (x > r.x + r.w || x + p->wide < r.x) continue;
    Color c = fade(mix(theme.muted, lit, theme.fg), a);
    if (p->picture) az_photo(say("emote:%s", p->picture), (Rect){x + p->wide / 2 - 12 * k, m - 12 * k, 24 * k, 24 * k}, &(AzPhoto){.fit = AZ_FITS, .alpha = a, .round = AZ_ROUND(SIGN_ROUND), .still = true});
    else if (e.tab == GIFS) az_text(x + p->wide / 2, m + sized(15) * .355f, capital(p->name), word_style(c));
    else az_icon(p->icon, x + p->wide / 2, m, 17 * k, c);
  }
  az_card_end(begun, (Rect){r.x + 1, r.y + 1, r.w - 2, r.h - 2}, BAR / 2 - 1, 1, (Vec2){});
  for (size_t i = 0; i < places.count && in > .5f; i++) {     // not on the card, whose cut would take some of it
    const Place_ *p = places.items + i;
    float left = maxf(x0 + p->x, r.x), right = minf(x0 + p->x + p->wide, r.x + r.w);
    if (right - left < PLACE / 2) continue;
    if (right - left < PLACE && left > r.x) right = left + PLACE;   // one that is cut in half has as much room for a finger as any
    else if (right - left < PLACE) left = right - PLACE;
    az_hot((Rect){left, r.y, right - left, BAR}, p->what, p->n, e.tab == GIFS ? capital(p->name) : p->name);
  }
  e.bar.across = true;
  if (all > r.w - 7) az_scroll_area(&e.bar, r, all + 8 - r.w);
  else e.bar.end = 0;
}

// ---- over it: the skins of the one that is held, and what is held seen large. Both come out of it and go back into it.

static const char *skin_text(int k) { return k < 0 ? emoji_at(e.skins.emoji).text : emoji_skin(e.skins.emoji, k); }
static void skins(float w) {
  float in = e.skins.in.at;
  if (in < .004f) return;
  int n = emoji_at(e.skins.emoji).skins, yours = -1;
  for (int k = 0; k < n; k++)
    if (!strcmp(skin_text(k), emoji_yours(e.skins.emoji))) yours = k;
  // The one you use stands over the finger, as far as the screen lets it.
  Rect f = e.skins.from;
  int its = yours < 5 ? yours + 1 : 0;
  float slot = minf(46, (w - 2 * MARGIN - 12) / 6), wide = 6 * slot + 12, high = (n > 5 ? 5 : 1) * slot + 12;
  float x = clampf(f.x + f.w / 2 - ((float)its + .5f) * slot - 6, MARGIN, w - MARGIN - wide), y = f.y - high - 10;
  if (y < 6) y = f.y + f.h + 10;
  Vec2 on_it = {x + 6 + ((float)its + .5f) * slot, y + 6 + slot / 2}, there = {f.x + f.w / 2, f.y + f.h / 2};
  float k_ = clampf(in, 0, 1), a = clampf(in * 4, 0, 1), scale = mixf(.72f, 1, in);
  if (e.skins.on) az_cover(false), az_hot((Rect){0, 0, w, 4096}, EM_AWAY, 0, "Close");
  Rect cut = {mixf(f.x - 6, x, in), mixf(f.y - 6, y, in), mixf(f.w + 12, wide, in), mixf(f.h + 12, high, in)};
  float round = minf(slot / 2 + 6, minf(cut.w, cut.h) / 2);
  az_shadow((Rect){cut.x, cut.y + 6, cut.w, cut.h}, round, 24, fade(BLACK, (theme.dark ? .5f : .18f) * k_));
  int begun = az_card_begin();
  az_fill((Rect){x - w, y - 512, 3 * w, 2048}, 0, fade(theme.floating, a));
  for (int k = -1; k < n; k++) {                              // the plain one and those alike, then a column for each skin of the first with the others of the second
    int column = k < 5 ? k + 1 : (k - 5) / 4 + 1, row = k < 5 ? 0 : (k - 5) % 4 + 1;
    Rect r = {x + 6 + (float)column * slot, y + 6 + (float)row * slot, slot, slot};
    float lit = maxf(az_press(EM_SKIN, k + 1), k == yours ? .6f : 0);
    if (lit > .004f) az_fill((Rect){r.x + 1, r.y + 1, slot - 2, slot - 2}, slot / 2 - 1, fade(theme.active, lit * k_));
    draw_alone(skin_text(k), r.x + slot / 2, r.y + slot / 2, 1 + .15f * az_sprung(EM_SKIN, k + 1), k == yours ? a : k_);
    static const char *const names[] = {"No skin tone", "Light", "Medium light", "Medium", "Medium dark", "Dark"};
    if (e.skins.on) az_hot(r, EM_SKIN, k + 1, k < 5 ? names[k + 1] : say("%s and %s", names[(k - 5) / 4 + 1], names[(k - 5) % 4 + 1 + ((k - 5) % 4 >= (k - 5) / 4)]));
  }
  az_card_end(begun, cut, round, scale, (Vec2){mixf(there.x, on_it.x, in) - scale * on_it.x, mixf(there.y, on_it.y, in) - scale * on_it.y});
  az_stroke(cut, round, .5f, fade(theme.line, a));
}
static void large(float w, float h, float edge, float safe_foot) {
  float in = clampf(e.large.card.in.at, 0, 1), tall = clampf(e.large.card.tall.at, 0, 1.2f);
  bool up = e.large.card.in.to > 0;
  if (in < .001f && !up) return;
  Stands s = kit_stands(edge, safe_foot);
  float button = h - edge - s.over - 50, far = az_card_away(&e.large.card, h), a = in * (1 - far);
  float room = maxf(button - 56 - sized(17) - TOP - 24, 96), k = minf((w - 4 * MARGIN) / e.large.w, minf(room, 360) / e.large.h), shrinks = 1 - .4f * far;
  Vec2 size = {e.large.w * k * shrinks, e.large.h * k * shrinks};
  Rect f = e.large.from;
  Vec2 to = {w / 2 + e.large.card.x.at, TOP + 8 + room / 2 + e.large.card.y.at};
  Rect r = {.w = mixf(f.w, size.x, in), .h = mixf(f.h, size.y, tall)};
  r.x = mixf(f.x + f.w / 2, to.x, in) - r.w / 2, r.y = mixf(f.y + f.h / 2, to.y, tall) - r.h / 2;
  if (up) az_cover(false), az_hot((Rect){0, 0, w, 4096}, EM_AWAY, 1, "Close");
  az_behind((Rect){0, 0, w, h});
  az_edge((Rect){0, -h, w, 2 * h}, 12 * a, fade(ground(), .5f * a), 0, 1);
  az_fill((Rect){0, 0, w, h + 64}, 0, fade(ground(), .5f * a));
  bool sign = e.large.tab == EMOJI;
  az_text(w / 2, minf(to.y + size.y / 2 + 20 + sized(17), button - 20), e.large.name, (TextStyle){.size = sized(17), .weight = 600, .color = fade(theme.fg, a), .flags = TEXT_CENTER, .max = w - 4 * MARGIN});
  kit_pill((Rect){s.side, button, w - 2 * s.side, 50}, AZ_NONE, sign ? "Use" : "Send", PILL_FIRST, true, a, up ? EM_SEND : 0, 0);
  az_photo(e.large.key, r, &(AzPhoto){.fit = AZ_FITS, .alpha = 1, .round = AZ_ROUND(mixf(sign ? SIGN_ROUND : TILE_ROUND, CORNER, in))});
}
static void throws(const AzHand *h) { az_card_hand(&e.large.card, h, e.w, e.h); }

static void draw(void *of, float w, float h, Rect safe) {
  if (e.w != w) e.w = w, e.stale = true;
  e.h = h;
  finds();
  fresh();
  gifs_come();
  // What the phone keeps at its foot, or the keyboard.
  float safe_foot = maxf(h - safe.y - safe.h, 0), edge = maxf(safe_foot, az_keyboard()), foot = edge + (e.foot.to > 0 ? BAR + GAP : 0) + 16;
  if (az_keyboard() > 1) safe_foot = minf(safe_foot, 34);     // `safe` ends above the keyboard while there is one
  az_fill((Rect){0, 0, w, h + 64}, 0, ground());
  if (e.tab == GIFS) gifs(h, foot);
  else if (e.shelves.count) grid(h, foot);
  else if (finding()) kit_empty(w, head_high() + 40, AZ_SEARCH_X, say(e.tab == STICKERS ? "No stickers for “%s”" : "No emoji for “%s”", e.query), NULL);
  else if (e.tab == STICKERS && emotes_known(e.room)) kit_empty(w, head_high() + 40, AZ_STICKER, "No stickers yet", "Add your own in Settings, under Emoji.");
  if (e.veil.at > .004f) az_fill((Rect){0, 0, w, h + 64}, 0, fade(ground(), clampf(e.veil.at, 0, 1)));
  float over = mixf(16, 72, clampf(e.foot.at, 0, 1));         // no more of what is there than the bar needs
  kit_melt((Rect){0, h - edge - over, w, edge + over}, edge, ground(), true);
  bar(h, edge, safe_foot);
  head();
  first_letters();
  skins(w);
  large(w, h, edge, safe_foot);
  if (az_typing_is(FIND) && list_now()->by_hand > e.typing_at) az_type_end();   // a list that is scrolled is looked at, not written over
}
static bool step(void *of, float dt) {
  bool turning = e.tab != e.to || (e.tab == GIFS && set_ready());
  e.skins.in.to = e.skins.on, e.veil.to = turning;
  if (turning) e.places = e.tab != e.to;
  if (turning && e.veil.at > .98f) turns(), e.veil.to = 0;
  bool moving = az_moves(&e.slides, dt, AZ_FEEL_ROW);
  moving |= az_moves(&e.veil, dt, turning ? AZ_FEEL_TOUCH : AZ_FEEL_QUICK);
  moving |= az_moves(&e.foot, dt, AZ_FEEL_QUICK);
  moving |= az_moves(&e.mark, dt, AZ_FEEL_ROW);
  moving |= az_moves(&e.mark_wide, dt, AZ_FEEL_ROW);
  moving |= az_moves(&e.skins.in, dt, e.skins.on ? AZ_FEEL_MENU : AZ_FEEL_QUICK);
  return az_card_step(&e.large.card, dt) || moving || turning;
}
static void gone(void *of) {
  if ((uint32_t)(uintptr_t)of != e.turn) return;              // another was opened meanwhile
  e.open = false;
  e.picked = NULL;
  e.skins.on = false;
  e.large.card = (AzCard){};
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
  e.tab = e.to = EMOJI, e.slides = (Spring){};
  *e.query = *e.about = 0;
  e.chosen = e.at = -1, e.primed = 0;
  e.marked = e.places = e.skins.on = false;
  e.skins.in = e.veil = (Spring){}, e.foot = (Spring){1, 1, 0};
  e.large.card = (AzCard){};
  e.list = e.bar = e.gifs = (AzScroll){};
  e.recent_n = emoji_recent(&recent);                         // as they are now: they don't change places while it is open
  for (int i = 0; i < e.recent_n; i++) az_copy_text(e.recent[i], sizeof e.recent[i], recent[i]);
  finds();
  sheets_soon(0, 4), recent_soon();
  emotes_want(room);
  if (picks == PICK_ANY) gifs_want_home(), wants_gifs(false);
  az_sheet_open((AzSheetPage){.name = "Emoji", .draw = draw, .step = step, .gone = gone, .half = true, .of = (void *)(uintptr_t)e.turn});
  az_wake();
}

// ---- touched

static bool show_large(int n, const char *key, const char *name, float w, float h) {
  az_copy_text(e.large.key, sizeof e.large.key, key);
  az_copy_text(e.large.name, sizeof e.large.name, name);
  e.large.n = n, e.large.tab = e.tab;
  e.large.w = w > 0 ? w : 256, e.large.h = h > 0 ? h : 256;
  e.large.card = (AzCard){};
  az_card_open(&e.large.card);
  az_type_end();
  az_felt(AZ_GRAB);
  return true;
}
static bool hold(AzHot h) {
  Thing t;
  char key[2048];
  if (h.what >= EM_SET) return emoji_settings_hold(h);
  if (e.large.card.in.to > 0) return false;
  if (h.what == EM_CELL && thing(h.n, &t)) {
    if (t.emote) {
      snprintf(key, sizeof key, "emote:%s", t.text);
      Vec2 is = az_photo_size(key);                           // the pack may not say
      return show_large(h.n, key, t.name, t.emote->w > 0 ? (float)t.emote->w : is.x, t.emote->h > 0 ? (float)t.emote->h : is.y);
    }
    int i = t.emoji;
    if (i < 0 || !emoji_at(i).skins) return false;
    e.skins.emoji = i, e.skins.n = h.n, e.skins.on = true, e.skins.in = (Spring){};
    az_type_end();
    az_felt(AZ_GRAB);
    return true;
  }
  if (h.what != EM_GIF || h.n >= on.count) return false;
  gif_key(on.all[h.n].address, key, sizeof key);
  return show_large(h.n, key, on.all[h.n].title, (float)on.all[h.n].w, (float)on.all[h.n].h);
}
static void act(AzHot h, float x, float y) {
  if (h.what >= EM_SET) return emoji_settings_act(h);
  if (!e.open) return;
  Thing t;
  switch (h.what) {
  case EM_CELL:
    if (thing(h.n, &t)) chose_thing(&t);
    return;
  case EM_GIF: return chose_gif(h.n);
  case EM_SECTION:
    az_felt(AZ_TICK);
    return shelf_shown(h.n);
  case EM_ABOUT: {
    GifHome home = gifs_home();
    if (h.n > home.count) return;
    az_felt(AZ_TICK);
    az_copy_text(e.about, sizeof e.about, h.n ? home.kinds[h.n - 1].name : "");
    return wants_gifs(false);
  }
  case EM_TAB: return goes_to((Tab)h.n);
  case EM_FIELD:
    az_type_end();
    e.typing_at = az_time();
    return az_type_as(FIND, e.query, false, AZ_FIELD_SEARCH);
  case EM_CLEAR:
    if (az_typing_is(FIND)) az_type_as(FIND, "", false, AZ_FIELD_SEARCH);
    return look_for("", false);
  case EM_AWAY:
    if (h.n) az_card_back(&e.large.card);
    e.skins.on = false;
    return;
  case EM_SKIN: {
    int k = h.n - 1;
    if (!e.skins.on || k >= emoji_at(e.skins.emoji).skins) return;
    emoji_give_skin(e.skins.emoji, k);
    return chose_text(skin_text(k));
  }
  case EM_SEND:
    if (e.large.tab == GIFS) return chose_gif(e.large.n);
    if (thing(e.large.n, &t) && t.emote) chose_thing(&t);
    return;
  case EM_AGAIN: return gifs_again();
  }
}
static uint64_t which(int what, int n) {                      // a list that changes under a finger isn't touched where it was
  Thing t;
  if (what >= EM_SET) return emoji_settings_which(what, n);
  if (what == EM_CELL) return thing(n, &t) ? key_of(t.text) : 0;
  if (what == EM_GIF) return n < on.count ? key_of(on.all[n].id) : 0;
  return 0;
}
static AzGrab grab(const AzHand *h) {
  if (h->on.what >= EM_SET) return emoji_settings_grab(h);
  if (!e.open) return NULL;
  if (e.large.card.in.to > 0) return h->way == AZ_AT_ONCE || h->way == AZ_LIFTS ? NULL : throws;
  return h->on.what == EM_SECTION && e.tab == EMOJI && e.bar.end < 1 && (h->way == AZ_LEFTWARD || h->way == AZ_RIGHTWARD || h->way == AZ_LIFTS || h->way == AZ_CARRIED) ? along : NULL;
}
static AzValue value(int what, int n) {
  if (what >= EM_SET) return emoji_settings_value(what, n);
  const Place_ *p = e.at >= 0 && e.at < (int)places.count ? places.items + e.at : NULL;
  return (AzValue){.kind = AZ_BUTTON, .on = (what == EM_TAB && n == (int)e.to) || (p && what == p->what && n == p->n)};
}
static void nudge(int what, int n, int by) { emoji_settings_nudge(what, n, by); }
static bool moves(float dt, double now) { return emoji_settings_step(dt); }

void emoji_start(void) {
  ui_part(&(Part){.from = IN_EMOJI, .act = act, .hold = hold, .grab = grab, .which = which, .value = value, .nudge = nudge, .step = moves, .actions = emoji_settings_actions, .acted = emoji_settings_acted});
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
