// The settings' page for your emoji: your four reactions, your custom emoji and stickers, and other chats' packs that you use everywhere. It is a page of aza's menu whose
// rows are drawn here; one of yours, and one that is new, is a sheet of its own.
#ifndef __wasm__
#define Rect MacRect                                          // Apple has one of its own
#include <ImageIO/ImageIO.h>
#undef Rect
#endif
#include "chats.h"
#include "emoji.h"
#include "session.h"
#include "settings.h"
#include <stdlib.h>
#include <unistd.h>

enum { SE_SLOT = EM_SET, SE_ADD, SE_FIELD, SE_CLEAR, SE_ONE, SE_LEAVE, SE_NAME, SE_USE, SE_DELETE, SE_SAVE };
#define FIND "emoji.mine"
#define NAME "emoji.name"
enum { SLOTS = 4, SEARCHED = 32, KEEPS = 1 << 20, SMALL = 256, PLAIN = 512 };   // SEARCHED: more than so many and there is a field to find one; KEEPS: bytes a moving picture may have; SMALL: what others are made; PLAIN: the side up to which a PNG is as it is
static const float INSET = 16, SIZE = 34, LARGE = 96;

static char query[128];
static uint64_t made_of;
static double seen = -1;
static bool reading;                                          // a picture is being read
// The one that is on the sheet: a new one has a file yet, one of yours the name it had.
static struct { char *path; const char *mime; int w, h; char code[256], name[256], url[1024]; bool emoji, sticker; } its;

static float pic(void) { return clampf(roundf(sized(32)), 32, 44); }
static float line(float size) { return roundf(sized(size) * 1.3f); }
static float foot(float m, float size) { return m + sized(size) * .355f; }
static TextStyle type(float size, float weight, Color c, float a) { return (TextStyle){.size = sized(size), .weight = weight, .color = fade(c, a)}; }
static bool visible(float y, float high) { return az_clipped((Rect){0, y, 1, high}).h > 0 && y < 4096 && y + high > 0; }

// ==== your four reactions, in one row: the first is what a double tap adds =========================

static struct { int from, to; bool on; float x; Spring at[SLOTS]; double then; } drag = {.from = -1};
static float slot_step;

static void hand(const AzHand *h) {
  if (h->phase == AZ_TOUCH) {
    drag.on = true;
    drag.from = drag.to = h->on.n;
    az_felt(AZ_GRAB);
  }
  if (!drag.on) return;
  drag.x = h->x - h->x0;
  int to = (int)clampf((float)drag.from + roundf(drag.x / maxf(slot_step, 1)), 0, SLOTS - 1);
  if (to != drag.to) drag.to = to, az_felt(AZ_TICK);
  drag.at[drag.from].at = drag.x, drag.at[drag.from].speed = 0;
  if (h->phase < AZ_UP) return;
  drag.on = false;
  if (h->phase == AZ_GONE) drag.to = drag.from;
  // From here they are the slots they came to lie on, and each goes on from where it is seen.
  float stood[SLOTS];
  int which[SLOTS], n = 0;
  for (int i = 0; i < SLOTS; i++)
    if (i != drag.from) which[n++] = i;
  memmove(which + drag.to + 1, which + drag.to, sizeof *which * (size_t)(SLOTS - 1 - drag.to));
  which[drag.to] = drag.from;
  for (int i = 0; i < SLOTS; i++) stood[i] = (float)(which[i] - i) * slot_step + drag.at[which[i]].at;
  for (int i = 0; i < SLOTS; i++) drag.at[i] = (Spring){stood[i], 0, 0};
  if (drag.from != drag.to) reactions_move(drag.from, drag.to);
}
static void swipes(const AzHand *h);
AzGrab emoji_settings_grab(const AzHand *h) {
  if (h->on.what == SE_ONE && h->way == AZ_LEFTWARD) return swipes;
  return h->on.what == SE_SLOT && (h->way == AZ_LEFTWARD || h->way == AZ_RIGHTWARD || h->way == AZ_LIFTS || h->way == AZ_CARRIED) ? hand : NULL;
}
void emoji_settings_nudge(int what, int n, int by) {
  if (what == SE_SLOT && n + by >= 0 && n + by < SLOTS) reactions_move(n, n + by);
}
AzValue emoji_settings_value(int what, int n) {               // adjusted by VoiceOver it goes to another place
  AzValue v = {.kind = what == SE_SLOT ? AZ_SLIDER : what == SE_USE ? AZ_SWITCH : AZ_BUTTON, .on = what == SE_USE && (n ? its.sticker : its.emoji)};
  if (what == SE_SLOT) az_copy_text(v.text, sizeof v.text, n ? say("%d of %d. Double-tap to change it.", n + 1, SLOTS) : "First: a double tap adds it. Double-tap to change it.");
  return v;
}
static void slot_picked(void *of, const Picked *p) {
  const char *key = p->kind == PICKED_EMOJI ? p->text : p->address;
  if (key) reactions_set((int)(intptr_t)of, key);
}
static void slots(Rect r, float a, bool live) {
  double t = az_time();
  float dt = clampf((float)(t - drag.then), 0, 1 / 16.f);
  bool moves = false;
  drag.then = t;
  slot_step = (r.w - 12) / SLOTS;
  for (int i = 0; i < SLOTS; i++) {
    if (drag.on && i == drag.from) continue;
    drag.at[i].to = !drag.on ? 0 : i > drag.from && i <= drag.to ? -slot_step : i < drag.from && i >= drag.to ? slot_step : 0;
    moves |= az_moves(drag.at + i, dt, AZ_FEEL_ROW);
  }
  if (moves) az_more();
  for (int k = 0; k < SLOTS; k++) {                           // the one that is carried last: it is over the others
    int i = !drag.on ? k : k == SLOTS - 1 ? drag.from : k + (k >= drag.from);
    bool up = drag.on && i == drag.from;
    float x = r.x + 6 + ((float)i + .5f) * slot_step + drag.at[i].at, y = r.y + r.h / 2, scale = 1 + .15f * az_raised(SE_SLOT, i, up) - .06f * (up ? 0 : az_sprung(SE_SLOT, i)), size = SIZE * scale;
    if (strncmp(reactions[i], "mxc://", 6)) emoji_draw_scaled(reactions[i], x, y, SIZE, scale, a);
    else az_photo(say("emote:%s", reactions[i]), (Rect){x - size / 2, y - size / 2, size, size}, &(AzPhoto){.fit = AZ_FITS, .alpha = a, .round = AZ_ROUND(6)});
    const char *name = !strncmp(reactions[i], "mxc://", 6) ? "Custom emoji" : reactions[i];
    if (live) az_hot((Rect){x - slot_step / 2, r.y, slot_step, r.h}, SE_SLOT, i, name);   // its name alone: by that VoiceOver goes along with one that it moves
  }
}

// ==== your emoji and stickers ======================================================================

static int found(const Emote *const **out) {                  // those the search leaves, or all
  static const Emote **all;
  static size_t room;
  EmotesMine m = emotes_mine();
  char words[sizeof query];
  int n = 0;
  emotes_clean(query, words, sizeof words);
  if ((size_t)m.count > room) all = aza_grow(all, aza_times(room = (size_t)m.count * 2, sizeof *all));
  for (int i = 0; i < m.count; i++) {
    char code[256];
    emotes_clean(m.all[i].code, code, sizeof code);
    if (m.count <= SEARCHED || !*words || strstr(code, words) || strstr(m.all[i].code, query)) all[n++] = m.all + i;
  }
  *out = all;
  return n;
}
static AzSwipe swipe;
static float row_high(void) { return maxf(52, maxf(line(17), pic()) + 20); }
static float mine_high(void) {
  const Emote *const *all;
  return (float)(1 + found(&all) + (*query && !found(&all))) * row_high();
}
static void picture(const char *url, Rect r, float round, float a) {
  const char *file = !strncmp(url, "file:", 5) ? url : NULL, *here = emotes_file(url);
  if (!file && here) file = say("file:%s", here);             // it was picked on this phone: it isn't fetched to be seen
  az_photo(file ? file : say("emote:%s", url), r, &(AzPhoto){.fit = AZ_FITS, .alpha = a, .round = AZ_ROUND(round)});
}
static void pressed(Rect r, int what, int n, float a) {
  float in = az_press(what, n);
  if (in > .004f) az_fill((Rect){r.x + 4, r.y + 3, r.w - 8, r.h - 6}, 22, fade(theme.active, in * a));
}
static void line_over(Rect r, float a) { az_fill((Rect){r.x + INSET + pic() + 12, r.y, r.w - 2 * INSET - pic() - 12, .5f}, 0, fade(theme.line, a)); }
static void one(const Emote *e, int i, Rect r, float a, bool live) {
  float x = r.x + az_swipe_row(&swipe, SE_ONE, i, r, (AzSide){AZ_TRASH, theme.danger, WHITE}, (AzSide){}), m = r.y + r.h / 2, end = x + r.w - INSET;
  pressed((Rect){x, r.y, r.w, r.h}, SE_ONE, i, a);
  picture(e->url, (Rect){x + INSET, m - pic() / 2, pic(), pic()}, 6, a);
  az_icon(AZ_RIGHT, end - 4, m, 13 * pic() / 32, fade(theme.subtle, .7f * a));
  end -= 20;
  const char *only = e->emoji && e->sticker ? "" : e->sticker ? "Sticker" : "Emoji";   // most are both, and that needs no word
  TextStyle t = type(17, 400, theme.subtle, a), name = type(17, 400, theme.fg, a);
  float wide = az_text_width(only, t);
  if (*only) az_text(end - wide, foot(m, 17), only, t), end -= wide + 12;
  name.max = end - x - INSET - pic() - 12;
  az_text(x + INSET + pic() + 12, foot(m, 17), e->code, name);
  if (live) az_hot(r, SE_ONE, i, say(*only ? "%s, %s" : "%s", e->code, only));
}
static void mine(Rect r, float a, bool live) {
  const Emote *const *all;
  int n = found(&all);
  float high = row_high();
  Rect add = {r.x, r.y, r.w, high};
  float m = add.y + high / 2, on = !reading && emotes_mine().known ? 1 : .4f;
  az_clip(r);
  pressed(add, SE_ADD, 0, a);
  az_icon(AZ_PLUS, r.x + INSET + pic() / 2, m, 19 * pic() / 32, fade(theme.accent, a * on));
  az_text(r.x + INSET + pic() + 12, foot(m, 17), "Add emoji", type(17, 400, theme.accent, a * on));
  if (live && on == 1) az_hot(add, SE_ADD, 0, "Add emoji");
  for (int i = 0; i < n; i++) {
    Rect row = {r.x, r.y + (float)(i + 1) * high, r.w, high};
    if (!visible(row.y, high)) continue;
    one(all[i], i, row, a, live);
    line_over(row, a);
  }
  if (*query && !n) az_text(r.x + r.w / 2, foot(r.y + high * 1.5f, 17), say("Nothing called “%s”", query), (TextStyle){.size = sized(17), .weight = 400, .color = fade(theme.subtle, a), .flags = TEXT_CENTER, .max = r.w - 2 * INSET});
  az_unclip();
}

// ---- taking one away

static char asked[256];                                       // about which
static void deletes(void *of, bool yes) {
  if (!yes) return;
  emotes_remove(asked);
  if (*its.code && !strcmp(its.code, asked) && az_typing_is(NAME)) az_type_end();
  if (of && *its.code) az_sheet_close();                      // it was asked from its own sheet
}
static void asks_to_delete(const char *code, bool sheet) {
  az_copy_text(asked, sizeof asked, code);
  az_ask(&(AzAsk){.title = say("Delete “%s”?", asked), .text = "It stops showing in messages that use it.", .yes = "Delete", .no = "Cancel", .red = true, .did = deletes, .of = sheet ? asked : NULL});
}
static int swiped_n;
static void swipes(const AzHand *h) {
  if (h->phase == AZ_TOUCH) swiped_n = h->on.n;
  az_swipe_hand(&swipe, h, emoji_settings_which(SE_ONE, swiped_n), true, false);
  const Emote *const *all;
  int way = az_swiped(&swipe, h), n = found(&all);
  if (way && swiped_n < n) asks_to_delete(all[swiped_n]->code, false);
}
bool emoji_settings_step(float dt) { return az_swipe_step(&swipe, dt, swipe.what ? emoji_settings_which(SE_ONE, swipe.n) : 0); }

// ==== the sheet of one: a new one, or one of yours =================================================

static bool taken(const char *code) { return *code && strcmp(code, its.code) && emotes_taken(code); }
static bool as_it_was(EmotesMine m, const char *code) {
  for (int i = 0; i < m.count; i++)
    if (!strcmp(m.all[i].code, its.code)) return !strcmp(code, its.code) && m.all[i].emoji == its.emoji && m.all[i].sticker == its.sticker;
  return true;                                                // it isn't there any more
}
static AzScroll sheet_list;
static float sheet_at(float w, float a, float foot_) {        // gives back how high it is; `a` 0: only that. foot_: where the sheet ends for the eye
  bool new = its.path;
  char code[256];
  emotes_clean(its.name, code, sizeof code);
  bool is_taken = taken(code), can = *code && (new || (!is_taken && !as_it_was(emotes_mine(), code)));
  Color page = theme.main;
  theme.main = theme.sunken;                                  // what goes under the bar melts into this ground, not a conversation's
  KitBar bar = {.title = new ? "New emoji" : "Edit emoji"};
  float wide = w - 2 * MARGIN, y = kit_bar(w, &bar, 0) + 4 - (a > 0 ? sheet_list.at : 0);
  if (a > 0) picture(new ? say("file:%s", its.path) : its.url, (Rect){(w - LARGE) / 2, y, LARGE, LARGE}, 12, a);
  y += LARGE + 24;

  float high = row_high();
  if (a > 0) {
    Rect f = {MARGIN, y, wide, high};
    TextStyle t = type(17, 400, theme.fg, a);
    t.max = wide - 2 * INSET;
    az_fill(f, CORNER, kit_ground);
    pressed(f, SE_NAME, 0, a);
    if (az_typing_is(NAME)) az_field(f.x + INSET, foot(y + high / 2, 17), az_typed(), t);
    else if (*its.name) az_text(f.x + INSET, foot(y + high / 2, 17), its.name, t);
    if (!*its.name) t.color = fade(theme.subtle, a), az_text(f.x + INSET, foot(y + high / 2, 17), "Name", t);
    az_hot(f, SE_NAME, 0, "Name");
  }
  y += high + 8;
  const char *note = is_taken ? say(new ? "You already have “%s”. This one replaces it." : "You already have “%s”.", code) : *code ? "In a message, type : and its name." : "Letters, numbers, - and _.";
  y += maxf(kit_words(MARGIN + INSET, y, wide - 2 * INSET, note, 13, 400, fade(theme.subtle, a), false), line(13)) + 20;
  if (!new) {
    KitRow rows[] = {{.icon = AZ_SMILE, .title = "Use as emoji", .toggle = true, .on = its.emoji, .what = SE_USE, .n = 0}, {.icon = AZ_STICKER, .title = "Use as sticker", .toggle = true, .on = its.sticker, .what = SE_USE, .n = 1, .last = true}};
    float all = kit_row_high(wide, rows) + kit_row_high(wide, rows + 1);
    y = kit_group(MARGIN, y, wide, NULL, all, a);
    for (int i = 0; i < 2; i++) y += kit_row(MARGIN, y, wide, rows + i, a);
    y += 20;
    KitRow delete = {.icon = AZ_TRASH, .title = "Delete", .red = true, .what = SE_DELETE, .last = true};
    all = kit_row_high(wide, &delete);
    y = kit_group(MARGIN, y, wide, NULL, all, a);
    y += kit_row(MARGIN, y, wide, &delete, a) + 8;
  }
  y += 12;
  if (a > 0) {                                                // on a small phone, or over the keyboard, the rest goes by under the bar and the button
    float end = y + 50 + GAP + sheet_list.at;
    az_scroll_area(&sheet_list, (Rect){0, 0, w, foot_}, end - foot_);
    if (end > foot_ + 1) az_wash_out((Rect){0, foot_ - 106, w, 170}, 122, theme.sunken, 1, true);
    y = foot_ - 50 - GAP;
    kit_bar(w, &bar, a);
  }
  theme.main = page;
  if (a > 0) kit_pill((Rect){28, y, w - 56, 50}, AZ_NONE, !new ? "Save" : is_taken ? "Replace" : "Add", PILL_FIRST, can, a, SE_SAVE, 0);
  return y + 50 + GAP;
}
static void sheet_draw(void *of, float w, float h, Rect safe) {
  az_fill((Rect){0, 0, w, h + 64}, 0, theme.sunken);
  kit_ground = theme.dark ? fade(WHITE, .08f) : WHITE;
  sheet_at(w, 1, safe.y + safe.h);
  kit_ground = (Color){};
}
static float sheet_high(void *of, float w) { return sheet_at(w, 0, 0); }
static void sheet_gone(void *of) {
  if (of != (void *)its.path) return;                         // another was opened meanwhile
  if (its.path) unlink(its.path), free(its.path);
  its = (typeof(its)){};
}
static void sheet_opens(void) { sheet_list = (AzScroll){}, az_sheet_open((AzSheetPage){.name = its.path ? "New emoji" : "Edit emoji", .draw = sheet_draw, .high = sheet_high, .gone = sheet_gone, .of = its.path}); }
static void edits(const Emote *e) {
  if (!strncmp(e->url, "file:", 5)) return az_felt(AZ_NO);    // it is on its way to the server yet
  if (its.path) unlink(its.path), free(its.path);
  its = (typeof(its)){.emoji = e->emoji, .sticker = e->sticker};
  az_copy_text(its.code, sizeof its.code, e->code), az_copy_text(its.name, sizeof its.name, e->code), az_copy_text(its.url, sizeof its.url, e->url);
  sheet_opens();
}
static void saves(void) {
  char code[256];
  emotes_clean(its.name, code, sizeof code);
  if (!*code || (!its.path && taken(code))) return;
  az_type_end();
  if (its.path) {
    emotes_add(code, its.path, its.mime, its.w, its.h);
    free(its.path);                                           // the file is the pack's now
    its.path = NULL;
  } else {
    if (!as_it_was(emotes_mine(), its.code)) emotes_use(its.code, (EmoteUse)((its.emoji ? EMOTE_EMOJI : 0) | (its.sticker ? EMOTE_STICKER : 0)));
    emotes_rename(its.code, code);
  }
  az_felt(AZ_DONE);
  az_sheet_close();
}
static void typed_name(const char *text, bool done) {
  char clean[256];
  emotes_clean(text, clean, sizeof clean);
  if (!its.path && !*its.code) return;
  az_copy_text(its.name, sizeof its.name, clean);
  if (!done && strcmp(clean, text)) az_type_as(NAME, clean, false, AZ_FIELD_CODE);
  if (done && az_returned) saves();
}
static void typed_find(const char *text, bool done) {
  if (!strcmp(query, text)) return;
  az_copy_text(query, sizeof query, text);
  menu_again();
}

// ---- what holding one offers

static AzChoice held_at(int i) { return i ? (AzChoice){.icon = AZ_TRASH, .title = "Delete", .red = true} : (AzChoice){.icon = AZ_PENCIL, .title = "Edit"}; }
static void held_did(int i) {
  EmotesMine m = emotes_mine();
  if (i) return asks_to_delete(asked, false);
  for (int k = 0; k < m.count; k++)
    if (!strcmp(m.all[k].code, asked)) return edits(m.all + k);
}
bool emoji_settings_hold(AzHot h) {
  const Emote *const *all;
  if (h.what != SE_ONE || h.n >= found(&all)) return false;
  az_copy_text(asked, sizeof asked, all[h.n]->code);
  open_choices(&(AzChoices){.title = asked, .count = 2, .at = held_at, .did = held_did});
  return true;
}
int emoji_settings_actions(int what, int n, const char **names, int most) { return what == SE_ONE && most ? names[0] = "Delete", 1 : 0; }
void emoji_settings_acted(int what, int n, int i) {
  const Emote *const *all;
  if (what == SE_ONE && n < found(&all)) asks_to_delete(all[n]->code, false);
}

// A moving picture stays as it is, so that it keeps moving, and a small PNG too; anything else becomes a small PNG, which has its see-through parts.
typedef struct { char *path; uint32_t account; } Reads;
typedef struct { char *path; const char *mime; int w, h; } Emoted;   // path NULL: it can't be read. Else the file to send, which may be the one there was
#ifndef __wasm__
static char *small_png(CGImageSourceRef s, const char *path, int *w, int *h) {
  int most = SMALL;
  CFNumberRef side = CFNumberCreate(NULL, kCFNumberIntType, &most);
  const void *keys[] = {kCGImageSourceCreateThumbnailFromImageAlways, kCGImageSourceCreateThumbnailWithTransform, kCGImageSourceThumbnailMaxPixelSize}, *values[] = {kCFBooleanTrue, kCFBooleanTrue, side};
  CFDictionaryRef how = CFDictionaryCreate(NULL, keys, values, 3, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
  CGImageRef i = CGImageSourceCreateThumbnailAtIndex(s, 0, how);
  CFRelease(how), CFRelease(side);
  if (!i) return NULL;
  AzaBuf to = {};
  aza_add_format(&to, "%s.png", path);
  CFURLRef url = CFURLCreateFromFileSystemRepresentation(NULL, (const uint8_t *)to.at, (CFIndex)to.length, false);
  CGImageDestinationRef d = url ? CGImageDestinationCreateWithURL(url, CFSTR("public.png"), 1, NULL) : NULL;
  bool good = false;
  if (d) CGImageDestinationAddImage(d, i, NULL), good = CGImageDestinationFinalize(d), CFRelease(d);
  if (url) CFRelease(url);
  *w = (int)CGImageGetWidth(i), *h = (int)CGImageGetHeight(i);
  CGImageRelease(i);
  if (good) return to.at;
  aza_free(&to);
  return NULL;
}
static Emoted emoted(const char *from) {
  CFURLRef url = CFURLCreateFromFileSystemRepresentation(NULL, (const uint8_t *)from, (CFIndex)strlen(from), false);
  CGImageSourceRef s = url ? CGImageSourceCreateWithURL(url, NULL) : NULL;
  CFDictionaryRef is = s ? CGImageSourceCopyPropertiesAtIndex(s, 0, NULL) : NULL;
  int w = 0, h = 0;
  if (is) {
    CFNumberRef n = CFDictionaryGetValue(is, kCGImagePropertyPixelWidth), m = CFDictionaryGetValue(is, kCGImagePropertyPixelHeight);
    if (n) CFNumberGetValue(n, kCFNumberIntType, &w);
    if (m) CFNumberGetValue(m, kCFNumberIntType, &h);
    CFRelease(is);
  }
  CFStringRef kind = s ? CGImageSourceGetType(s) : NULL;
  bool moves = s && CGImageSourceGetCount(s) > 1 && aza_file_size(from) <= KEEPS;
  const char *mime = !kind || w < 1 || h < 1 ? NULL : CFEqual(kind, CFSTR("com.compuserve.gif")) && aza_file_size(from) <= KEEPS ? "image/gif" : moves && CFEqual(kind, CFSTR("org.webmproject.webp")) ? "image/webp"
                   : CFEqual(kind, CFSTR("public.png")) && w <= PLAIN && h <= PLAIN ? "image/png" : NULL;
  char *path = mime ? strdup(from) : NULL;
  if (!mime && s && (path = small_png(s, from, &w, &h))) mime = "image/png", unlink(from);
  if (s) CFRelease(s);
  if (url) CFRelease(url);
  return (Emoted){path, mime, w, h};
}
#else
JS_CALL(picture_kind) int js_kind(const char *path, int *w, int *h);   // 1 GIF, 2 a WebP that moves, 3 a PNG; 0: another, or none
static Emoted emoted(const char *from) {
  static const char *const kinds[] = {NULL, "image/gif", "image/webp", "image/png"};
  int w = 0, h = 0, kind = js_kind(from, &w, &h);
  return kind && w > 0 && h > 0 && (kind != 3 || (w <= PLAIN && h <= PLAIN)) ? (Emoted){strdup(from), kinds[kind], w, h} : (Emoted){};
}
#endif
static void reads(void *of) {
  Reads *q = of;
  Emoted e = emoted(q->path);
  char *path = e.path;
  const char *mime = e.mime;
  int w = e.w, h = e.h;
  az_lock();
  reading = false;
  if (!path || q->account != account_now()) {
    if (!path) say_problem("Couldn’t read that image");
    unlink(path ? path : q->path);
    free(path);
  } else {
    if (its.path) unlink(its.path), free(its.path);
    its = (typeof(its)){.path = path, .mime = mime, .w = w, .h = h};
    sheet_opens();
    az_type_as(NAME, "", false, AZ_FIELD_CODE);
  }
  az_wake();
  az_unlock();
  free(q->path);
  free(q);
}
static void got(void *of, const char *path) {                 // with the lock
  if (!path) return;
  Reads *q = AZA_NEW(Reads);
  *q = (Reads){strdup(path), account_now()};
  reading = true;
  run_aside(reads, q);
}

// ==== other chats' packs ===========================================================================

static float room_high(void) { return maxf(60, line(17) + line(13) + 22); }
static struct { char room[256], key[256]; } leaves;
static void leaves_it(void *of, bool yes) {
  if (yes) emotes_drop_room(leaves.room, leaves.key);
}
static const char *pack_name(const EmoteRoom *p) {            // one that has no name is its chat's
  const Chat *its = room(p->room);
  return !strcmp(p->name, "Room emoji") && its && its->name ? its->name : p->name;
}
static void room_rows(Rect r, float a, bool live) {
  EmotesMine m = emotes_mine();
  TextStyle word = type(17, 400, theme.accent, a);
  float high = room_high(), y = r.y, wide = az_text_width("Remove", word);
  for (int i = 0; i < m.room_count; i++, y += high) {
    const EmoteRoom *p = m.rooms + i;
    const Chat *its = room(p->room);
    float top = y + (high - line(17) - line(13) - 2) / 2, most = r.w - 2 * INSET - wide - 16;
    if (!visible(y, high)) continue;
    kit_text(r.x + INSET, foot(top + line(17) / 2, 17), pack_name(p), 17, 400, fade(theme.fg, a), most);
    kit_text(r.x + INSET, foot(top + line(17) + 2 + line(13) / 2, 13), its && its->name && strcmp(its->name, pack_name(p)) ? say("%s · %d emoji", its->name, p->count) : say("%d emoji", p->count), 13, 400, fade(theme.subtle, a), most);
    word.color = fade(theme.accent, a * (1 - .5f * az_press(SE_LEAVE, i)));
    az_text(r.x + r.w - INSET - wide, foot(y + high / 2, 17), "Remove", word);
    if (live) az_hot((Rect){r.x + r.w - 2 * INSET - wide, y, wide + 2 * INSET, high}, SE_LEAVE, i, say("Remove %s", pack_name(p)));
    if (i) az_fill((Rect){r.x + INSET, y, r.w - 2 * INSET, .5f}, 0, fade(theme.line, a));
  }
}

// ==== the page =====================================================================================

static AzRow row(AzRowKind kind, const char *id, const char *title, float high) { return (AzRow){.kind = kind, .id = id, .title = title, .value = "", .detail = "", .art = "", .high = high}; }
static void rows(const char *p) {
  AzRow all[12];
  int n = 0;
  bool only = strcmp(p, "emoji") != 0;                        // the reactions alone
  if (az_time() - seen > .5 && !only) {                       // it was just opened
    *query = 0;
    emotes_edit();
  }
  seen = az_time();
  EmotesMine m = emotes_mine();
  made_of = emotes_turn();
  if (!only) all[n++] = row(AZ_ROW_HEAD, "", "Reactions", 0);
  all[n++] = row(AZ_ROW_DRAWN, "reactions", "", 72);
  all[n++] = row(AZ_ROW_NOTE, "", "Touch one to change it, or drag it to another place. A double tap on a message adds the first.", 0);
  if (!only) {
    all[n++] = row(AZ_ROW_HEAD, "", "Your emoji", 0);
    if (m.count > SEARCHED) all[n] = row(AZ_ROW_DRAWN, "find", "", BAR + 12), all[n++].bare = true;
    all[n++] = row(AZ_ROW_DRAWN, "mine", "", mine_high());
    if (m.known && !m.count) all[n++] = row(AZ_ROW_NOTE, "", "Any picture can be an emoji or a sticker of yours, in every chat.", 0);
    if (m.room_count) {
      all[n++] = row(AZ_ROW_HEAD, "", "From other chats", 0);
      all[n++] = row(AZ_ROW_DRAWN, "rooms", "", (float)m.room_count * room_high());
      all[n++] = row(AZ_ROW_NOTE, "", "You can use these in every chat.", 0);
    }
  }
  az_menu_rows(p, all, n);
}
static void drawn(const char *p, const char *id, Rect r, float a, bool live) {
  static float scale;
  if (made_of != emotes_turn() || scale != text_scale) scale = text_scale, made_of = emotes_turn(), menu_again();
  seen = az_time();
  if (!strcmp(id, "reactions")) slots(r, a, live);
  else if (!strcmp(id, "find")) mirror_wide = r.w + 2 * r.x, look_field((Rect){r.x, r.y, r.w, BAR}, FIND, query, say("Search %d emoji", emotes_mine().count), live ? a : a * .5f, SE_FIELD, SE_CLEAR);
  else if (!strcmp(id, "mine")) mine(r, a, live);
  else if (!strcmp(id, "rooms")) room_rows(r, a, live);
}

void emoji_settings_act(AzHot h) {
  const Emote *const *all;
  EmotesMine m = emotes_mine();
  switch (h.what) {
  case SE_SLOT: return open_emoji(NULL, PICK_EMOJI, slot_picked, (void *)(intptr_t)h.n);
  case SE_ADD:
    az_type_end();
    return host_pick_picture(got, NULL);
  case SE_FIELD: return az_type_as(FIND, query, false, AZ_FIELD_SEARCH);
  case SE_CLEAR:
    if (az_typing_is(FIND)) az_type_as(FIND, "", false, AZ_FIELD_SEARCH);
    return typed_find("", false);
  case SE_ONE:
    az_type_end();
    if (h.n < found(&all)) edits(all[h.n]);
    return;
  case SE_LEAVE:
    if (h.n >= m.room_count) return;
    az_copy_text(leaves.room, sizeof leaves.room, m.rooms[h.n].room), az_copy_text(leaves.key, sizeof leaves.key, m.rooms[h.n].key);
    return az_ask(&(AzAsk){.title = say("Remove “%s”?", pack_name(m.rooms + h.n)), .text = "Its emoji stay in the chat they come from.", .yes = "Remove", .no = "Cancel", .red = true, .did = leaves_it});
  case SE_NAME: return az_type_as(NAME, its.name, false, AZ_FIELD_CODE);
  case SE_USE: {                                              // one of the two it always is
    bool *it = h.n ? &its.sticker : &its.emoji, *other = h.n ? &its.emoji : &its.sticker;
    az_felt(AZ_TICK);
    *it = !*it, *other |= !*it;
    return;
  }
  case SE_DELETE: return asks_to_delete(its.code, true);
  case SE_SAVE: return saves();
  }
}
uint64_t emoji_settings_which(int what, int n) {
  const Emote *const *all;
  EmotesMine m = emotes_mine();
  if (what == SE_ONE) return n < found(&all) ? key_of(all[n]->code) : 0;
  if (what == SE_LEAVE && n < m.room_count) return key_of(m.rooms[n].room) ^ key_of(m.rooms[n].key) << 1;
  return 0;
}
void emoji_settings_start(void) {
  menu_pages(&(MenuPages){.page = "emoji", .rows = rows, .drawn = drawn});
  ui_typed(FIND, typed_find);
  ui_typed(NAME, typed_name);
}
void open_emoji_settings(void) { az_menu_open("emoji", "Emoji"); }
void open_reactions_settings(void) { az_menu_open("emoji reactions", "Reactions"); }
