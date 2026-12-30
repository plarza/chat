// A photo or a file in the message that is being written, opened: what it is, what it says about itself, where it was taken, and how it goes: made small, or as it was
// picked, with that or without.
#include "app.h"
#include "media.h"
#include <stdlib.h>

enum { CLOSE = IN_VIEWER + 64, ORIGINAL = CLOSE + 4, STRIP, PLACE, ALL };
static const float ROUND = 22, TALLEST = 320, APART = 16;

typedef struct {
  Draft *draft;
  char id[40];                                                // it may have been sent, or taken out, since
  AzScroll scroll;
  bool all;
  Spring open;                                                // how far all its tags are unfolded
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

// ---- drawing: `h` below 0 only measures

typedef struct { float x, w, y, top, foot, alpha; bool draws; } Pen;
static void rows(Pen *p, KitRow *r, int n, float a) {
  if (!n) return;
  float high = 0;
  for (int i = 0; i < n; i++) high += kit_row_high(p->w, r + i);
  if (p->draws && p->y < p->foot && p->y + high > p->top) {
    kit_group(p->x, p->y, p->w, NULL, high, p->alpha);
    float y = p->y;
    for (int i = 0; i < n; i++) r[i].last = i == n - 1, y += kit_row(p->x, y, p->w, r + i, p->alpha * a);
  }
  p->y += high + APART;
}
static void picture(Pen *p, const Attachment *a) {
  if (a->kind != ATTACH_IMAGE && a->kind != ATTACH_VIDEO) return;
  Vec2 s = {a->w, a->h};
  if (s.x < 1 || s.y < 1) return;
  float k = minf(p->w / s.x, TALLEST / s.y), w = s.x * k, h = s.y * k;
  Rect r = {p->x + (p->w - w) / 2, p->y, w, h};
  if (p->draws && r.y < p->foot && r.y + h > p->top) {
    az_photo(a->preview, r, &(AzPhoto){.round = AZ_ROUND(ROUND), .alpha = p->alpha, .ground = theme.sunken});
    if (a->kind == ATTACH_VIDEO) kit_play(r.x + w / 2, r.y + h / 2, 52, p->alpha);
  }
  p->y += h + APART;
}
static void place(Pen *p, Attachment *a, float dim) {
  if (!a->placed) return;
  float row = maxf(52, sized(16) * 1.3f + 26), high = roundf(p->w / 2), all = high + row;
  if (p->draws && p->y < p->foot && p->y + all > p->top) {
    const char *name = attach_place(a);
    for (int i = 0; !name && i < a->fact_count; i++)
      if (!strcmp(a->facts[i].label, "Location")) name = a->facts[i].value;
    Rect map = {p->x, p->y, p->w, high};
    float al = p->alpha * dim;
    kit_group(p->x, p->y, p->w, NULL, all, p->alpha);
    az_photo(say(theme.dark ? "map-dark:%.5f,%.5f" : "map:%.5f,%.5f", a->lat, a->lon), map, &(AzPhoto){.round = {CORNER, CORNER, 0, 0}, .alpha = al, .ground = theme.active});
    az_icon(AZ_MAP_PIN, map.x + map.w / 2, map.y + high / 2 - 13, 28, fade(theme.accent, al));   // its point is on the place
    kit_row(p->x, p->y + high, p->w, &(KitRow){.icon = AZ_NONE, .title = "Location", .value = name, .last = true}, al);
    az_hot((Rect){p->x, p->y, p->w, all}, PLACE, 0, say("Location, %s. Opens Maps", name ? name : ""));
  }
  p->y += all + APART;
}
static void tags(Pen *p, const Info *s, const Attachment *a) {
  const Fact *all;
  int n = attach_all(a, &all);
  if (!n) return;
  KitRow head = {.icon = AZ_NONE, .title = "All metadata", .what = ALL, .last = true};
  float row = kit_row_high(p->w, &head), each = sized(12.5f) + 15, more = (n * each + 12) * clampf(s->open.at, 0, 1);
  if (p->draws && p->y < p->foot && p->y + row + more > p->top) {
    kit_group(p->x, p->y, p->w, NULL, row + more, p->alpha);
    kit_row(p->x, p->y, p->w, &head, p->alpha);
    az_icon(s->all ? AZ_CHEVRON_DOWN : AZ_CHEVRON_RIGHT, p->x + p->w - 26, p->y + row / 2, 13, fade(theme.subtle, .7f * p->alpha));
    if (more > 1) {
      az_clip((Rect){p->x, p->y + row, p->w, more});
      for (int i = 0; i < n; i++) {
        float y = p->y + row + i * each;
        if (y > p->foot || y + each < p->top) continue;
        TextStyle key = {.size = sized(12.5f), .weight = 450, .color = fade(theme.muted, p->alpha), .max = p->w * .5f - 28}, value = {.size = sized(12.5f), .weight = 400, .color = fade(theme.subtle, p->alpha), .max = p->w * .5f - 20, .flags = TEXT_RIGHT};
        az_text(p->x + 20, y + each / 2 + key.size * .355f, all[i].label, key);
        az_text(p->x + p->w - 20, y + each / 2 + key.size * .355f, all[i].value, value);
      }
      az_unclip();
    }
  }
  p->y += row + more + APART;
}

static void lays(Pen *p, const Info *s, Attachment *a) {
  picture(p, a);
  KitRow r[8];
  int n = 0;
  if (a->small_name)
    r[n++] = (KitRow){.icon = AZ_NONE, .title = "Original file", .toggle = true, .on = a->original, .what = ORIGINAL,
                      .detail = a->kind == ATTACH_VIDEO ? "Else it is made smaller for sending, where it gets smaller"
                                : a->small_bytes        ? say("%s as it is, %s made small", size_of(a->bytes), size_of(a->small_bytes)) : say("%s as it is", size_of(a->bytes))};
  if (a->kind == ATTACH_IMAGE && (a->small_name || a->can_strip))
    r[n++] = (KitRow){.icon = AZ_NONE, .title = "Remove metadata", .toggle = true, .on = strips(a), .off = !a->can_strip || goes_small(a), .what = STRIP};
  rows(p, r, n, 1);

  n = 0;
  r[n++] = (KitRow){.icon = AZ_NONE, .title = "Type", .value = type_of(a->mime)};
  r[n++] = (KitRow){.icon = AZ_NONE, .title = "Size", .value = size_of(a->bytes)};
  if (goes_small(a) && a->small_bytes) r[n++] = (KitRow){.icon = AZ_NONE, .title = "Sent as", .value = say("%s AVIF, %d × %d", size_of(a->small_bytes), a->small_w, a->small_h)};
  if (a->w > 0 && a->h > 0) r[n++] = (KitRow){.icon = AZ_NONE, .title = "Dimensions", .value = say("%d × %d", a->w, a->h)};
  if (a->lasts >= 0) r[n++] = (KitRow){.icon = AZ_NONE, .title = "Length", .value = lasts_of(a->lasts)};
  rows(p, r, n, 1);

  // What it says about itself, apart: faint once it stays behind.
  float dim = strips(a) ? .45f : 1;
  n = 0;
  for (int i = 0; i < a->fact_count && n < 8; i++)
    if (strcmp(a->facts[i].label, "Location")) {
      // One that is too long to stand beside its name stands under it.
      bool wide = az_text_width(a->facts[i].value, (TextStyle){.size = sized(15), .weight = 400}) > (p->w - 40) * .62f;
      r[n++] = (KitRow){.icon = AZ_NONE, .title = a->facts[i].label, .value = wide ? NULL : a->facts[i].value, .detail = wide ? a->facts[i].value : NULL};
    }
  rows(p, r, n, dim);
  place(p, a, dim);
  tags(p, s, a);
}
static float bar_high(void) { return kit_bar(0, &(KitBar){}, 0); }
static float high(void *of, float w) {
  Info *s = of;
  Attachment *a = its(s);
  if (!a) return 256;
  Pen p = {.x = MARGIN, .w = w - 2 * MARGIN, .y = bar_high()};
  lays(&p, s, a);
  return p.y + APART;
}
static void draw(void *of, float w, float h, Rect safe) {
  Info *s = of;
  Attachment *a = its(s);
  float head = bar_high();
  if (!a) return (void)kit_bar(w, &(KitBar){.close = true, .what = CLOSE}, 1);
  Pen p = {.x = MARGIN, .w = w - 2 * MARGIN, .y = head - s->scroll.at, .foot = h, .alpha = 1, .draws = true};
  lays(&p, s, a);
  s->scroll.head = head;
  float end = p.y + s->scroll.at + maxf(h - safe.y - safe.h, 0) - h;
  kit_bar(w, &(KitBar){.title = a->name, .close = true, .what = CLOSE}, 1);
  az_scroll_area(&s->scroll, (Rect){0, 0, w, h}, maxf(end, 0));
}
static bool step(void *of, float dt) {
  Info *s = of;
  if (!its(s) && shown == s) shown = NULL, az_sheet_close();  // it has gone
  s->open.to = s->all;
  return az_moves(&s->open, dt, AZ_FEEL_ROW);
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
  return what == ORIGINAL ? (AzValue){.kind = AZ_SWITCH, .on = a->original} : what == STRIP ? (AzValue){.kind = AZ_SWITCH, .on = strips(a)} : (AzValue){};
}
void open_attachment(Draft *d, int i) {
  if (!d || i < 0 || i >= d->file_count) return;
  az_type_end();
  Info *s = AZA_NEW(Info);
  s->draft = d;
  az_copy_text(s->id, sizeof s->id, d->files[i]->id);
  attach_make_small(d->files[i]);                             // how large it goes is found out now
  shown = s;
  az_sheet_open((AzSheetPage){.name = "Attachment", .draw = draw, .step = step, .gone = gone, .high = high, .of = s});
}
