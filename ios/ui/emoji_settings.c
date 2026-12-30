// The settings' page for your emoji: your four reactions, your custom emoji and stickers, and the rooms' packs you use everywhere. It is a page of aza's menu whose
// rows are drawn here; naming a new one is a sheet of its own.
#define Rect MacRect                                          // Apple has one of its own
#include <ImageIO/ImageIO.h>
#undef Rect
#include "chats.h"
#include "emoji.h"
#include "session.h"
#include "settings.h"
#include <stdlib.h>
#include <unistd.h>

enum { SE_SLOT = EM_SET, SE_ADD, SE_FIELD, SE_CLEAR, SE_NAME, SE_KIND, SE_DELETE, SE_LEAVE, SE_NEW, SE_NEW_ADD, SE_NEW_CANCEL };
#define FIND "emoji.mine"
#define NAME "emoji.name"
#define NEW "emoji.new"
enum { SLOTS = 4, SEARCHED = 6, KEEPS = 1 << 20, SMALL = 256, PLAIN = 512 };   // KEEPS: bytes a moving picture may have; SMALL: what others are made; PLAIN: the side up to which a PNG is as it is
static const float CIRCLE = 46;

static char query[128], naming[256];                          // naming: the one whose name is typed in
static uint64_t made_of;
static double seen = -1;
static bool reading;                                          // a picture is being read
static struct { char *path; const char *mime; int w, h; char name[256]; } fresh;   // the one that is being named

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
AzGrab emoji_settings_grab(const AzHand *h) { return h->on.what == SE_SLOT && (h->way == AZ_LEFTWARD || h->way == AZ_RIGHTWARD || h->way == AZ_LIFTS || h->way == AZ_CARRIED) ? hand : NULL; }
void emoji_settings_nudge(int what, int n, int by) {
  if (what == SE_SLOT && n + by >= 0 && n + by < SLOTS) reactions_move(n, n + by);
}
AzValue emoji_settings_value(int what, int n) {               // adjusted by VoiceOver it goes to another place
  AzValue v = {.kind = what == SE_SLOT ? AZ_SLIDER : AZ_BUTTON};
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
    float x = r.x + 6 + ((float)i + .5f) * slot_step + drag.at[i].at, y = r.y + r.h / 2, size = CIRCLE * (up ? 1.08f : 1 - .06f * az_sprung(SE_SLOT, i));
    Rect c = {x - size / 2, y - size / 2, size, size};
    if (up) az_shadow((Rect){c.x, c.y + 5, size, size}, size / 2, 18, fade(BLACK, (theme.dark ? .5f : .18f) * a));
    az_fill(c, size / 2, fade(theme.main, a));
    if (strncmp(reactions[i], "mxc://", 6)) emoji_draw_scaled(reactions[i], x, y, 28, size / CIRCLE, a);
    else kit_emoji(reactions[i], x, y, 28 * size / CIRCLE, a);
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
    if (!*words || strstr(code, words) || strstr(m.all[i].code, query)) all[n++] = m.all + i;
  }
  *out = all;
  return n;
}
static float row_high(void) { return maxf(48, line(15) + 16); }
static float none_high(float w) { return 24 + kit_words(0, 0, w - 80, "No custom emoji yet", 17, 600, (Color){}, true) + 40 + 14 + 18 + 44 + 24; }
static float mine_high(float w) {
  EmotesMine m = emotes_mine();
  const Emote *const *all;
  if (!m.known) return 128;
  if (!m.count) return none_high(w);
  int n = found(&all);
  return 8 + 44 + 6 + (n ? (float)n * row_high() : maxf(52, line(14) + 24)) + 8;
}
static const char *use_name(const Emote *e) { return e->emoji && e->sticker ? "Both" : e->sticker ? "Sticker" : "Emoji"; }
static void picture(const char *url, Rect r, float a) {
  const char *file = !strncmp(url, "file:", 5) ? url : NULL, *here = emotes_file(url);
  if (!file && here) file = say("file:%s", here);             // it was picked on this phone: it isn't fetched to be seen
  if (!az_photo(file ? file : say("emote:%s", url), r, &(AzPhoto){.fit = AZ_FITS, .alpha = a})) az_fill(r, 8, fade(theme.active, a));
}
static void one(const Emote *e, int i, Rect r, float a, bool live) {
  float m = r.y + r.h / 2, end = r.x + r.w - 40, pressed = az_press(SE_DELETE, i);
  bool on = az_typing_is(NAME) && !strcmp(naming, e->code);
  picture(e->url, (Rect){r.x + 4, m - 16, 32, 32}, a);
  if (pressed > .004f) az_fill((Rect){end, m - 20, 40, 40}, 20, fade(theme.active, pressed * a));
  az_icon(AZ_TRASH, end + 20, m, 15, fade(theme.subtle, a));
  if (live) az_hot((Rect){end - 2, m - 22, 44, 44}, SE_DELETE, i, say("Delete :%s:", e->code));

  TextStyle t = type(13, 560, theme.muted, a);
  const char *use = use_name(e);
  float wide = az_text_width(use, t) + 28, lit = az_press(SE_KIND, i);
  end -= wide;
  if (lit > .004f) az_fill((Rect){end, m - 18, wide - 2, 36}, 18, fade(theme.active, lit * a));
  az_text(end + 8, foot(m, 13), use, t);
  az_icon(AZ_CHEVRON_DOWN, end + wide - 12, m, 9, fade(theme.muted, .6f * a));
  if (live) az_hot((Rect){end, m - 22, wide - 2, 44}, SE_KIND, i, say("Use :%s: as %s", e->code, use));

  Rect name = {r.x + 40, m - 20, end - r.x - 40 - 4, 40};
  float in = on ? 1 : .5f * az_press(SE_NAME, i);
  if (in > .004f) az_fill(name, 20, fade(theme.main, in * a));
  if (on) az_stroke(name, 20, 1, fade(theme.accent, a));
  TextStyle colon = type(15, 430, theme.subtle, a), its = type(15, 430, theme.fg, a);
  float x = name.x + 12, dot = az_text_width(":", colon);
  its.max = name.w - 24 - 2 * dot;
  az_text(x, foot(m, 15), ":", colon);
  float w = on ? az_field(x + dot, foot(m, 15), az_typed(), its) : az_text(x + dot, foot(m, 15), e->code, its);
  az_text(x + dot + minf(w, its.max) + (on ? 3 : 0), foot(m, 15), ":", colon);
  if (live) az_hot((Rect){name.x, m - 22, name.w, 44}, SE_NAME, i, say("Name of :%s:", e->code));
}
static void mine(Rect r, float a, bool live) {
  EmotesMine m = emotes_mine();
  const Emote *const *all;
  if (!m.known) return;
  const char *add = "Add images";
  float wide = az_text_width(add, type(15, 600, theme.fg, 1)) + 28 + 24;
  if (!m.count) {
    float y = r.y + 24;
    az_icon(AZ_SMILE, r.x + r.w / 2, y + 20, 34, fade(theme.subtle, a));
    y += 40 + 14;
    y += kit_words(r.x + 40, y, r.w - 80, "No custom emoji yet", 17, 600, fade(theme.fg, a), true) + 18;
    kit_pill((Rect){r.x + (r.w - wide) / 2, y, wide, 44}, AZ_IMAGE_PLUS, add, PILL_FIRST, !reading && live, a, SE_ADD, 0);
    return;
  }
  int n = found(&all);
  float x = r.x + 8, y = r.y + 8, w = r.w - 16, high = row_high();
  wide = az_text_width("Add", type(15, 600, theme.fg, 1)) + 28 + 28;
  kit_pill((Rect){x + w - wide, y, wide, 44}, AZ_IMAGE_PLUS, "Add", PILL_FIRST, !reading && live, a, SE_ADD, 0);
  if (m.count > SEARCHED) {
    Rect f = {x, y, w - wide - GAP, 44};
    az_fill(f, 22, fade(theme.main, a));
    look_field(f, FIND, query, say("Search %d images", m.count), live ? a : a * .5f, SE_FIELD, SE_CLEAR);
  } else kit_text(x + 10, foot(y + 22, 13), say("%d %s", m.count, m.count == 1 ? "image" : "images"), 13, 430, fade(theme.subtle, a), w - wide - 20);
  y += 44 + 6;
  for (int i = 0; i < n; i++, y += high)
    if (visible(y, high)) one(all[i], i, (Rect){x, y, w, high}, a, live);
  if (!n) az_text(r.x + r.w / 2, foot(y + maxf(52, line(14) + 24) / 2, 14), say("Nothing called “%s”", query), (TextStyle){.size = sized(14), .weight = 430, .color = fade(theme.subtle, a), .flags = TEXT_CENTER, .max = w - 24});
}

// ---- changing one

static char asked[256];                                       // about which
static AzChoice use_at(int i) {
  static const char *const names[] = {"Emoji", "Sticker", "Both"};
  static const AzIcon icons[] = {AZ_SMILE, AZ_STICKER, AZ_LAYERS_2};
  EmotesMine m = emotes_mine();
  bool on = false;
  for (int k = 0; k < m.count; k++) on |= !strcmp(m.all[k].code, asked) && !strcmp(use_name(m.all + k), names[i]);
  return (AzChoice){.icon = icons[i], .title = names[i], .ticked = on};
}
static void use_did(int i) {
  static const EmoteUse uses[] = {EMOTE_EMOJI, EMOTE_STICKER, EMOTE_BOTH};
  az_felt(AZ_TICK);
  emotes_use(asked, uses[i]);
}
static void deletes(void *of, bool yes) {
  if (yes) emotes_remove(asked);
}
static void typed_name(const char *text, bool done) {
  char clean[256];
  emotes_clean(text, clean, sizeof clean);
  if (!done) {
    if (strcmp(clean, text)) az_type_as(NAME, clean, false, AZ_FIELD_CODE);
    return;
  }
  if (*naming && *clean) emotes_rename(naming, clean);        // one that is taken stays what it was, and that is said
  *naming = 0;
}
static void typed_find(const char *text, bool done) {
  if (!strcmp(query, text)) return;
  az_copy_text(query, sizeof query, text);
  menu_again();
}

// ==== a new one ====================================================================================

static float new_draw_at(float w, float a, bool live) {       // gives back how high it is; `a` 0: only that
  char code[256];
  emotes_clean(fresh.name, code, sizeof code);
  bool taken = *code && emotes_taken(code);
  float y = 32, side = w - 2 * MARGIN;
  const char *key = fresh.path ? say("file:%s", fresh.path) : "";
  if (a > 0) az_photo(key, (Rect){w / 2 - 44, y, 88, 88}, &(AzPhoto){.fit = AZ_FITS, .alpha = a});
  y += 88 + 14;
  y += kit_words(MARGIN, y, side, "New emoji", 22, 700, fade(theme.fg, a), true) + 12;
  // How it will sit in a message.
  TextStyle t = type(16, 430, theme.mine_fg, a);
  float nice = az_text_width("nice", t), pic = sized(22), wide = nice + 5 + pic + 28, high = maxf(38, line(16) + 16);
  if (a > 0) {
    Rect b = {(w - wide) / 2, y, wide, high};
    az_fill(b, high / 2, fade(theme.mine, a));
    az_text(b.x + 14, foot(y + high / 2, 16), "nice", t);
    az_photo(key, (Rect){b.x + 14 + nice + 5, y + (high - pic) / 2, pic, pic}, &(AzPhoto){.fit = AZ_FITS, .alpha = a});
  }
  y += high + 24;
  // Its name, between the colons it will be typed with.
  high = maxf(52, line(20) + 20);
  if (a > 0) {
    Rect f = {MARGIN, y, side, high};
    TextStyle c = type(20, 600, theme.subtle, a), n = type(20, 600, theme.fg, a);
    float dot = az_text_width(":", c), most = side - 48 - 2 * dot;
    n.max = most;
    bool on = az_typing_is(NEW);
    const char *text = *fresh.name ? fresh.name : "name";
    float its = minf(az_text_width(text, n), most), x = w / 2 - its / 2;
    az_fill(f, high / 2, fade(theme.sunken, a));
    az_text(x - dot - 2, foot(y + high / 2, 20), ":", c);
    if (!*fresh.name) n.color = c.color, az_text(x, foot(y + high / 2, 20), text, n), n.color = fade(theme.fg, a);
    else if (!on) az_text(x, foot(y + high / 2, 20), text, n);
    if (on) az_field(x, foot(y + high / 2, 20), az_typed(), n);
    az_text(x + its + 2, foot(y + high / 2, 20), ":", c);
    if (live) az_hot(f, SE_NEW, 0, "Name");
  }
  y += high + 8;
  const char *note = taken ? say("You already have :%s:. Adding replaces it.", code) : *code ? say("Type :%s: in any chat to use it.", code) : "Letters, numbers, - and _.";
  y += maxf(kit_words(MARGIN, y, side, note, 13, 430, fade(taken ? theme.warning : theme.subtle, a), true), line(13)) + 28;
  if (a > 0) {
    kit_pill((Rect){MARGIN, y, side, 48}, AZ_NONE, taken ? "Replace" : "Add", PILL_FIRST, *code, a, SE_NEW_ADD, 0);
    kit_pill((Rect){MARGIN, y + 48 + GAP, side, 48}, AZ_NONE, "Cancel", PILL, true, a, SE_NEW_CANCEL, 0);
  }
  return y + 48 + GAP + 48;
}
static void new_draw(void *of, float w, float h, Rect safe) { new_draw_at(w, 1, true); }
static float new_high(void *of, float w) { return new_draw_at(w, 0, false) + GAP; }
static void new_gone(void *of) {
  if (fresh.path && of == (void *)fresh.path) unlink(fresh.path), free(fresh.path), fresh = (typeof(fresh)){};
}
static void new_adds(void) {
  char code[256];
  emotes_clean(fresh.name, code, sizeof code);
  if (!*code || !fresh.path) return;
  az_type_end();
  emotes_add(code, fresh.path, fresh.mime, fresh.w, fresh.h);
  free(fresh.path);                                           // the file is the pack's now
  fresh.path = NULL;
  az_sheet_close();
}
static void typed_new(const char *text, bool done) {
  char clean[256];
  emotes_clean(text, clean, sizeof clean);
  if (!fresh.path) return;
  az_copy_text(fresh.name, sizeof fresh.name, clean);
  if (!done && strcmp(clean, text)) az_type_as(NEW, clean, false, AZ_FIELD_CODE);
  if (done && az_returned) new_adds();
}

// A moving picture stays as it is, so that it keeps moving, and a small PNG too; anything else becomes a small PNG, which has its see-through parts.
typedef struct { char *path; uint32_t account; } Reads;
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
static void reads(void *of) {
  Reads *q = of;
  CFURLRef url = CFURLCreateFromFileSystemRepresentation(NULL, (const uint8_t *)q->path, (CFIndex)strlen(q->path), false);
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
  bool moves = s && CGImageSourceGetCount(s) > 1 && aza_file_size(q->path) <= KEEPS;
  const char *mime = !kind || w < 1 || h < 1 ? NULL : CFEqual(kind, CFSTR("com.compuserve.gif")) && aza_file_size(q->path) <= KEEPS ? "image/gif" : moves && CFEqual(kind, CFSTR("org.webmproject.webp")) ? "image/webp"
                   : CFEqual(kind, CFSTR("public.png")) && w <= PLAIN && h <= PLAIN ? "image/png" : NULL;
  char *path = mime ? strdup(q->path) : NULL;
  if (!mime && s && (path = small_png(s, q->path, &w, &h))) mime = "image/png", unlink(q->path);
  if (s) CFRelease(s);
  if (url) CFRelease(url);
  az_lock();
  reading = false;
  if (!path || q->account != account_now()) {
    if (!path) say_problem("Couldn’t read that image");
    unlink(path ? path : q->path);
    free(path);
  } else {
    if (fresh.path) unlink(fresh.path), free(fresh.path);
    fresh = (typeof(fresh)){.path = path, .mime = mime, .w = w, .h = h};
    az_sheet_open((AzSheetPage){.name = "New emoji", .draw = new_draw, .high = new_high, .gone = new_gone, .of = path});
    az_type_as(NEW, "", false, AZ_FIELD_CODE);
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

// ==== the rooms' packs =============================================================================

static float room_high(void) { return maxf(60, line(16) + line(13) + 22); }
static void room_rows(Rect r, float a, bool live) {
  EmotesMine m = emotes_mine();
  float high = room_high(), y = r.y, wide = az_text_width("Remove", type(15, 600, theme.fg, 1)) + 32;
  for (int i = 0; i < m.room_count; i++, y += high) {
    const EmoteRoom *p = m.rooms + i;
    const Chat *its = room(p->room);
    float top = y + (high - line(16) - line(13) - 2) / 2, most = r.w - 40 - wide - 12;
    if (!visible(y, high)) continue;
    kit_text(r.x + 20, foot(top + line(16) / 2, 16), p->name, 16, 430, fade(theme.fg, a), most);
    kit_text(r.x + 20, foot(top + line(16) + 2 + line(13) / 2, 13), say("%s · %d %s", its && its->name ? its->name : p->room, p->count, p->count == 1 ? "image" : "images"), 13, 430, fade(theme.subtle, a), most);
    kit_pill((Rect){r.x + r.w - 12 - wide, y + high / 2 - 18, wide, 36}, AZ_NONE, "Remove", PILL, live, a, SE_LEAVE, i);
    if (i) az_fill((Rect){r.x + 20, y, r.w - 40, .5f}, 0, fade(theme.line, a));
  }
}

// ==== the page =====================================================================================

static AzRow row(AzRowKind kind, const char *id, const char *title, float high) { return (AzRow){.kind = kind, .id = id, .title = title, .value = "", .detail = "", .art = "", .high = high}; }
static float page_wide = 340;
static void rows(const char *p) {
  AzRow all[8];
  int n = 0;
  bool only = strcmp(p, "emoji") != 0;                        // the reactions alone
  if (az_time() - seen > .5 && !only) {                       // it was just opened
    *query = *naming = 0;
    emotes_edit();
  }
  seen = az_time();
  EmotesMine m = emotes_mine();
  made_of = emotes_turn();
  if (!only) all[n++] = row(AZ_ROW_HEAD, "", "Reactions", 0);
  all[n++] = row(AZ_ROW_DRAWN, "reactions", "", CIRCLE + 24);
  if (only) all[n++] = row(AZ_ROW_NOTE, "", "Touch one to change it, or drag it to another place. The first is what a double tap adds.", 0);
  else {
    all[n++] = row(AZ_ROW_HEAD, "", "Your emoji", 0);
    all[n++] = row(AZ_ROW_DRAWN, "mine", "", mine_high(page_wide));
    if (m.room_count) {
      all[n++] = row(AZ_ROW_HEAD, "", "From rooms, in every room", 0);
      all[n++] = row(AZ_ROW_DRAWN, "rooms", "", (float)m.room_count * room_high());
    }
  }
  az_menu_rows(p, all, n);
}
static void drawn(const char *p, const char *id, Rect r, float a, bool live) {
  static float scale;
  if (made_of != emotes_turn() || page_wide != r.w || scale != text_scale) page_wide = r.w, scale = text_scale, made_of = emotes_turn(), menu_again();
  seen = az_time();
  if (!strcmp(id, "reactions")) slots(r, a, live);
  else if (!strcmp(id, "mine")) mine(r, a, live);
  else if (!strcmp(id, "rooms")) room_rows(r, a, live);
}

void emoji_settings_act(AzHot h) {
  const Emote *const *all;
  EmotesMine m = emotes_mine();
  int n = found(&all);
  if (h.what == SE_NAME || h.what == SE_KIND || h.what == SE_DELETE) {
    if (h.n >= n) return;
    if (h.what != SE_NAME) az_type_end();
    if (h.what != SE_NAME && h.n >= found(&all)) return;      // that may have renamed one
    az_copy_text(asked, sizeof asked, all[h.n]->code);
  }
  switch (h.what) {
  case SE_SLOT: return open_emoji(NULL, PICK_EMOJI, slot_picked, (void *)(intptr_t)h.n);
  case SE_ADD:
    az_type_end();
    return host_pick_picture(got, NULL);
  case SE_FIELD:
    az_type_end();                                            // a name that was being written is done
    return az_type_as(FIND, query, false, AZ_FIELD_SEARCH);
  case SE_CLEAR:
    if (az_typing_is(FIND)) az_type_as(FIND, "", false, AZ_FIELD_SEARCH);
    return typed_find("", false);
  case SE_NAME:
    if (az_typing_is(NAME) && !strcmp(naming, asked)) return;
    az_type_end();
    az_copy_text(naming, sizeof naming, asked);
    return az_type_as(NAME, naming, false, AZ_FIELD_CODE);
  case SE_KIND: return open_choices(&(AzChoices){.title = say(":%s:", asked), .detail = "Use as", .count = 3, .at = use_at, .did = use_did});
  case SE_DELETE: return az_ask(&(AzAsk){.title = say("Delete :%s:?", asked), .text = "It stops showing in messages that use it.", .yes = "Delete", .no = "Cancel", .red = true, .did = deletes});
  case SE_LEAVE:
    if (h.n >= m.room_count) return;
    return emotes_drop_room(m.rooms[h.n].room, m.rooms[h.n].key);
  case SE_NEW: return az_type_as(NEW, fresh.name, false, AZ_FIELD_CODE);
  case SE_NEW_ADD: return new_adds();
  case SE_NEW_CANCEL:
    az_type_end();
    return az_sheet_close();
  }
}
uint64_t emoji_settings_which(int what, int n) {
  const Emote *const *all;
  EmotesMine m = emotes_mine();
  if (what == SE_NAME || what == SE_KIND || what == SE_DELETE) return n < found(&all) ? key_of(all[n]->code) : 0;
  if (what == SE_LEAVE && n < m.room_count) return key_of(m.rooms[n].room) ^ key_of(m.rooms[n].key) << 1;
  return 0;
}
void emoji_settings_start(void) {
  menu_pages(&(MenuPages){.page = "emoji", .rows = rows, .drawn = drawn});
  ui_typed(FIND, typed_find);
  ui_typed(NAME, typed_name);
  ui_typed(NEW, typed_new);
}
void open_emoji_settings(void) { az_menu_open("emoji", "Emoji"); }
void open_reactions_settings(void) { az_menu_open("emoji reactions", "Reactions"); }
