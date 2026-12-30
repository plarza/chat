// A photo or a file in the message that is being written, opened: it itself, how it goes, made small or as it was picked, and what goes with it. What it says about itself, the camera, the
// day and the place, stands under a heading that says whether anybody will get to know it.
#include "sheet.h"
#include "media.h"
#include <stdio.h>
#include <stdlib.h>

enum { CLOSE = IN_VIEWER + 64, ORIGINAL = CLOSE + 4, STRIP, PLACE, ALL };
static const float TALLEST = 360, APART = 20, UNNAMED = 2.048f;

typedef struct {
  Draft *draft;
  char id[40];                                                // it may have been sent, or taken out, since
  AzScroll scroll;
  bool all, placed;                                           // placed: it was stepped once
  float wide;
  Spring open, choice, map, behind;                           // how far all its tags are unfolded; whether what is about the original can be chosen; the map, once it is there; what it says about itself stays here
  double since;
} Info;
static Info *shown;

static Attachment *its(const Info *s) {
  for (int i = 0; i < s->draft->file_count; i++)
    if (!strcmp(s->draft->files[i]->id, s->id)) return s->draft->files[i];
  return NULL;
}
static bool goes_small(const Attachment *a) { return a->small_name && !a->original; }
// A photo that is made small says nothing about itself any more: only an original can keep it.
static bool strips(const Attachment *a) { return a->kind == ATTACH_IMAGE && (goes_small(a) || a->strip); }

static const char *type_of(const char *mime) {                // "image/x-png" is PNG
  const char *s = strrchr(mime, '/');
  s = s ? s + 1 : mime;
  if (!strncmp(s, "x-", 2)) s += 2;
  char up[64];
  size_t n = 0;
  for (; s[n] && n < sizeof up - 1; n++) up[n] = s[n] >= 'a' && s[n] <= 'z' ? (char)(s[n] - 32) : s[n];
  up[n] = 0;
  return say("%s", up);
}

// ---- drawing, or, if it doesn't draw, only measured

typedef struct { float x, w, y, top, foot; bool draws; } Pen;
static bool seen(const Pen *p, float high) { return p->draws && p->y < p->foot && p->y + high > p->top; }
static void rows(Pen *p, KitRow *r, int n) {
  if (!n) return;
  float high = 0;
  for (int i = 0; i < n; i++) high += kit_row_high(p->w, r + i);
  if (seen(p, high)) {
    sheet_ground_of(p->x, p->y, p->w, high, 1);
    float y = p->y;
    for (int i = 0; i < n; i++) r[i].last = i == n - 1, y += kit_row(p->x, y, p->w, r + i, 1);
  }
  p->y += high + APART;
}
static void itself(Pen *p, const Attachment *a) {             // what it is, and in one line what there is to say about the file
  bool pictured = (a->kind == ATTACH_IMAGE || a->kind == ATTACH_VIDEO) && a->w > 0 && a->h > 0;
  float high = 112;
  if (pictured) {
    float k = minf(p->w / a->w, TALLEST / a->h), w = a->w * k;
    high = a->h * k;
    if (seen(p, high)) az_photo(a->preview, (Rect){p->x + (p->w - w) / 2, p->y, w, high}, &(AzPhoto){.round = AZ_ROUND(minf(CORNER, minf(w, high) / 4)), .alpha = 1, .ground = sheet_card()});
  } else if (seen(p, high)) {
    float x = p->x + p->w / 2;
    az_fill((Rect){x - high / 2, p->y, high, high}, high / 2, sheet_card());
    az_icon(a->kind == ATTACH_AUDIO || a->kind == ATTACH_VOICE ? AZ_AUDIO_LINES : file_icon(a->name), x, p->y + high / 2, 48, theme.fg);
  }
  p->y += high + 12;
  char about[256] = "";
  size_t n = 0;
  const char *parts[] = {type_of(a->mime), NULL, NULL, NULL};
  int k = 1;
  if (a->w > 0 && a->h > 0) parts[k++] = say("%d × %d", a->w, a->h);
  if (a->lasts > 0) parts[k++] = lasts_of(a->lasts);
  parts[k++] = size_of(a->bytes);
  for (int i = 0; i < k; i++) n += (size_t)snprintf(about + n, n < sizeof about ? sizeof about - n : 0, "%s%s", i ? " · " : "", parts[i]), n = n < sizeof about ? n : sizeof about - 1;
  p->y += sheet_words(p->x + SHEET_PAD, p->y, p->w - 2 * SHEET_PAD, a->name, 17, 600, p->draws ? theme.fg : (Color){}) + 2;
  p->y += sheet_words(p->x + SHEET_PAD, p->y, p->w - 2 * SHEET_PAD, about, 13, 400, p->draws ? theme.subtle : (Color){}) + APART;
}
// How it goes. What only an original can take along is asked once it goes as one.
static void ways(Pen *p, const Info *s, const Attachment *a) {
  KitRow r[2];
  int n = 0;
  if (a->small_name)
    r[n++] = (KitRow){.icon = AZ_NONE, .title = "Send original", .toggle = true, .on = a->original, .what = ORIGINAL,
                      .detail = a->kind == ATTACH_VIDEO ? say("%s. Otherwise it’s made smaller", size_of(a->bytes)) : a->small_bytes ? say("%s instead of %s", size_of(a->bytes), size_of(a->small_bytes)) : size_of(a->bytes)};
  float k = clampf(s->choice.at, 0, 1);
  if (a->kind == ATTACH_IMAGE && (a->small_name || a->can_strip) && (a->fact_count || a->placed) && k > .01f)
    r[n++] = (KitRow){.icon = AZ_NONE, .title = "Include details", .detail = a->can_strip ? a->placed ? "Place, time and camera" : "Time and camera" : "This kind of file keeps them", .toggle = true, .on = !a->strip || !a->can_strip,
                      .off = !a->can_strip, .what = STRIP};
  if (!n) return;
  bool second = n == 2 || !a->small_name;
  float first = a->small_name ? kit_row_high(p->w, r) : 0, more = second ? kit_row_high(p->w, r + n - 1) * k : 0, high = first + more;
  if (seen(p, high)) {
    sheet_ground_of(p->x, p->y, p->w, high, 1);
    az_clip((Rect){p->x, p->y, p->w, high});
    if (a->small_name) r[0].last = k < .5f, kit_row(p->x, p->y, p->w, r, 1);
    if (second) r[n - 1].last = true, kit_row(p->x, p->y + first, p->w, r + n - 1, clampf(k * 2 - 1, 0, 1));
    az_unclip();
  }
  p->y += high + APART;
}
static const char *map_of(const Attachment *a) { return say(theme.dark ? "map-dark:%.5f,%.5f" : "map:%.5f,%.5f", a->lat, a->lon); }
static float map_high(const Pen *p) { return roundf(p->w / 2); }
// What it says about itself, the place last, on its map.
static void details(Pen *p, const Info *s, Attachment *a) {
  KitRow r[8];
  int n = 0;
  for (int i = 0; i < a->fact_count && n < 7; i++)
    if (strcmp(a->facts[i].label, "Location")) {
      // One that is too long to stand beside its name stands under it.
      bool wide = az_text_width(a->facts[i].value, (TextStyle){.size = sized(17), .weight = 400}) > (p->w - 2 * SHEET_PAD) * .62f;
      r[n++] = (KitRow){.icon = AZ_NONE, .title = a->facts[i].label, .value = wide ? NULL : a->facts[i].value, .detail = wide ? a->facts[i].value : NULL};
    }
  if (!n && !a->placed) return;
  if (a->kind == ATTACH_IMAGE) {
    float from = p->y;
    p->y = sheet_said(p->x, from, p->w, s->behind.at > .5f ? "Not sent" : "Sent with it", p->draws ? clampf(fabsf(s->behind.at * 2 - 1), 0, 1) : 0);
  }
  if (a->placed) {
    const char *name = attach_place(a);
    for (int i = 0; !name && i < a->fact_count && az_time() - s->since > UNNAMED; i++)   // Maps doesn't say: numbers, then
      if (!strcmp(a->facts[i].label, "Location")) name = a->facts[i].value;
    r[n++] = (KitRow){.icon = AZ_NONE, .title = "Place", .value = name, .go = true, .what = PLACE};
  }
  float high = 0, map = a->placed ? map_high(p) * clampf(s->map.at, 0, 1) : 0;
  for (int i = 0; i < n; i++) r[i].last = i == n - 1, high += kit_row_high(p->w, r + i);
  if (seen(p, high + map)) {
    sheet_ground_of(p->x, p->y, p->w, high + map, 1);
    float y = p->y;
    for (int i = 0; i < n; i++) y += kit_row(p->x, y, p->w, r + i, 1);
    if (map > .5f) {                                          // its lower corners are the card's; its upper edge is under the row
      Rect at = {p->x, y, p->w, map};
      az_clip(at);
      float whole = map_high(p), cx = at.x + at.w / 2, cy = y + map - whole / 2;
      az_photo(map_of(a), (Rect){at.x, y + map - whole, at.w, whole}, &(AzPhoto){.round = {0, 0, CORNER, CORNER}, .alpha = 1});
      az_shadow((Rect){cx - 11, cy - 9, 22, 22}, 11, 8, fade(BLACK, .3f));
      az_fill((Rect){cx - 11, cy - 11, 22, 22}, 11, WHITE);
      az_fill((Rect){cx - 8, cy - 8, 16, 16}, 8, theme.accent);
      az_unclip();
      az_hot(at, PLACE, 1, "Map. Opens Maps");
    }
  }
  p->y += high + map + APART;
}
static void tags(Pen *p, const Info *s, const Attachment *a) {
  const Fact *all;
  int n = attach_all(a, &all);
  if (!n) return;
  KitRow head = {.icon = AZ_NONE, .title = "Everything in the file", .what = ALL, .last = true};
  float row = kit_row_high(p->w, &head), each = sized(13) + 16, k = clampf(s->open.at, 0, 1), more = (n * each + 12) * k;
  if (seen(p, row + more)) {
    sheet_ground_of(p->x, p->y, p->w, row + more, 1);
    kit_row(p->x, p->y, p->w, &head, 1);
    az_icon(k > .5f ? AZ_CHEVRON_DOWN : AZ_CHEVRON_RIGHT, p->x + p->w - SHEET_PAD - 6, p->y + row / 2, 13 * mixf(.5f, 1, fabsf(k * 2 - 1)), fade(theme.subtle, .7f));
    if (more > 1) {
      az_clip((Rect){p->x, p->y + row, p->w, more});
      for (int i = 0; i < n; i++) {
        float y = p->y + row + i * each;
        if (y > p->foot || y + each < p->top) continue;
        TextStyle key = {.size = sized(13), .weight = 400, .color = theme.muted, .max = p->w * .5f - SHEET_PAD - 8}, value = {.size = key.size, .weight = 400, .color = theme.subtle, .max = p->w * .5f - SHEET_PAD, .flags = TEXT_RIGHT};
        az_text(p->x + SHEET_PAD, y + each / 2 + key.size * .355f, all[i].label, key);
        az_text(p->x + p->w - SHEET_PAD, y + each / 2 + key.size * .355f, all[i].value, value);
      }
      az_unclip();
    }
  }
  p->y += row + more + APART;
}
static void lays(Pen *p, const Info *s, Attachment *a) {
  itself(p, a);
  ways(p, s, a);
  details(p, s, a);
  tags(p, s, a);
}
static const float HEAD = SHEET_HEAD;
static float high(void *of, float w) {
  Info *s = of;
  Attachment *a = its(s);
  if (!a) return 256;
  Pen p = {.x = MARGIN, .w = w - 2 * MARGIN, .y = HEAD};
  lays(&p, s, a);
  return p.y;
}
static void draw(void *of, float w, float h, Rect safe) {
  Info *s = of;
  Attachment *a = its(s);
  sheet_begin(w, h);
  if (a) {
    Pen p = {.x = MARGIN, .w = w - 2 * MARGIN, .y = HEAD - s->scroll.at, .foot = h, .draws = true};
    s->wide = p.w;
    lays(&p, s, a);
    s->scroll.head = HEAD;
    az_scroll_area(&s->scroll, (Rect){0, 0, w, h}, maxf(p.y + s->scroll.at + maxf(h - safe.y - safe.h, 0) - h, 0));
  }
  sheet_bar(w, NULL, 0, 0, s->scroll.at, CLOSE);
}
static bool step(void *of, float dt) {
  Info *s = of;
  Attachment *a = its(s);
  if (!a && shown == s) shown = NULL, az_sheet_close();       // it has gone
  if (a && a->placed && !s->map.to && s->wide > 0) {          // the map comes when it is there: nothing empty stands in its place
    const char *map = map_of(a);
    az_photo_soon(map, s->wide, roundf(s->wide / 2));
    s->map.to = az_photo_size(map).x > 0;
  }
  s->open.to = s->all;
  s->choice.to = a && (!a->small_name || a->original);
  s->behind.to = a && strips(a);
  if (!s->placed) s->choice.at = s->choice.to, s->behind.at = s->behind.to, s->since = az_time(), s->placed = true;
  if (a && a->placed && az_time() - s->since < UNNAMED) az_wake_in(UNNAMED - (float)(az_time() - s->since) + .01f);
  bool on = az_moves(&s->open, dt, AZ_FEEL_ROW);
  on |= az_moves(&s->choice, dt, AZ_FEEL_ROW);
  on |= az_moves(&s->map, dt, AZ_FEEL_ROW);
  on |= az_moves(&s->behind, dt, AZ_FEEL_ROW);
  return on;
}
static void gone(void *of) {
  if (shown == of) shown = NULL;
  az_scroll_forget(of, sizeof(Info));
  free(of);
}

bool attachment_act(int what) {                               // viewer.c passes on what is ours in the range they share
  if (what < CLOSE || !shown) return false;
  Attachment *a = its(shown);
  if (what == CLOSE) shown = NULL, az_sheet_close();
  else if (!a) return true;
  else if (what == ORIGINAL) a->original = !a->original, az_felt(AZ_TICK);
  else if (what == STRIP) a->strip = !a->strip, az_felt(AZ_TICK);
  else if (what == PLACE) host_open(say("https://maps.apple.com/?ll=%.6f,%.6f", a->lat, a->lon));
  else if (what == ALL) shown->all = !shown->all;
  return true;
}
AzValue attachment_value(int what) {
  Attachment *a = shown ? its(shown) : NULL;
  if (!a) return (AzValue){};
  return what == ORIGINAL ? (AzValue){.kind = AZ_SWITCH, .on = a->original} : what == STRIP ? (AzValue){.kind = AZ_SWITCH, .on = !a->strip || !a->can_strip} : (AzValue){};
}
void open_attachment(Draft *d, int i) {
  if (!d || i < 0 || i >= d->file_count) return;
  az_type_end();
  Info *s = AZA_NEW(Info);
  s->draft = d;
  az_copy_text(s->id, sizeof s->id, d->files[i]->id);
  s->behind.to = s->behind.at = strips(d->files[i]);
  s->since = az_time();
  s->choice.to = s->choice.at = !d->files[i]->small_name || d->files[i]->original;
  attach_make_small(d->files[i]);                             // how large it goes is found out now
  shown = s;
  az_sheet_open((AzSheetPage){.name = "Attachment", .draw = draw, .step = step, .gone = gone, .high = high, .of = s});
}
