// What is opened about a chat or about somebody lies over the conversation as a page of its own, and further ones come in on it from the side.
//
// It comes out of what was touched and goes back into that, under the finger all the way (AzCard, feel.h). Out of a conversation's head it is the name's own glass that grows
// into the page, with the name on it; and the picture over it travels by itself, uncut, from one place to the other. There is one of each, always: while it is out, the head
// has neither (detail_out). What lies behind goes out of focus, and comes back into it as the page is pulled away.
#include "info.h"

enum { DEEP = 32 };
typedef enum { FROM_FOOT, FROM_HEAD, FROM_FACE, FROM_WORD } From;
static struct {
  bool on, leaves, flies;                                     // flies: its picture is drawn over the page, on its way
  AzPage root;
  AzCard card;
  From from;
  HeadAt head;
  Touched thing;
  char room[256];
  void (*picture)(void *of, Rect r, float alpha);
  Rect face, name;                                            // where they stand on the first page, as it was last drawn
  float small;                                                // how much of the small title is there instead of the large name
  const char *names[DEEP];
  int settled;                                                // so many pages lay there when they last rested
} d;
static AzStack *stack;                                        // its first page is whatever `root` is
static float W, H;

Color detail_ground(void) { return az_menu_ground; }
static float in_(void) { return clampf(d.card.in.at, 0, 1); }

static void root_draws(void *of, float w, float h, Rect safe) { if (d.root.draw) d.root.draw(d.root.of, w, h, safe); }
static bool root_steps(void *of, float dt) { return d.root.step && d.root.step(d.root.of, dt); }

static bool finds(void) {                                     // where it came from, as that stands now
  switch (d.from) {
  case FROM_HEAD: return at_chat() && !strcmp(at_chat(), d.room) && head_at(d.room, &d.head);
  case FROM_FACE:
  case FROM_WORD: return ui_finds(&d.thing);
  case FROM_FOOT: break;
  }
  return true;
}
static const float BESIDE = 344;
static bool over;                                             // there is no room beside the conversation: it lies over that
static void writing_ends(void) { az_typing_ends(), az_editor_focus(NULL, false); }

bool detail_is_open(void) { return d.on && !d.leaves; }
bool detail_beside(void) { return detail_is_open() && ui_beside(); }
float detail_takes(float room) {
  over = room < BESIDE;
  return d.on && !over ? roundf(BESIDE * in_()) : 0;
}
void detail_quiet(void) { if (d.on) d.card.in = d.card.tall = (Spring){1, 1, 0}; }
bool detail_out(const char *room) { return d.on && !ui_beside() && d.from == FROM_HEAD && !az_still && !strcmp(room, d.room); }
bool detail_turns(const char *room) {                         // caught on its way out: it turns round there
  if (!d.on || d.from != FROM_HEAD || strcmp(room, d.room)) return false;
  d.leaves = false, az_card_open(&d.card), az_wake();
  return true;
}
void detail_shut(void) {
  if (!d.on) return;
  if (stack) az_stack_pop(stack, 1, true), az_stack_step(stack, 0);
  AzPage was = d.root;
  memset(&d, 0, sizeof d);
  if (was.gone) was.gone(was.of);
  az_wake();
}
void detail_open(AzPage first, bool head, const char *room, void (*picture)(void *, Rect, float)) {
  detail_shut();
  writing_ends();
  if (!stack) stack = az_stack_new((AzPage){"", root_draws, root_steps, NULL, NULL});
  d.on = true, d.root = first, d.picture = picture, d.settled = 1;
  az_copy_text(d.room, sizeof d.room, room);
  d.thing = ui_touched;
  d.from = head ? FROM_HEAD : d.thing.what == HIT_FACE ? FROM_FACE : d.thing.what == HIT_LINK ? FROM_WORD : FROM_FOOT;
  if (!picture || !finds()) d.from = FROM_FOOT;               // with nobody's picture to travel, it comes from below
  d.names[0] = first.name;
  az_card_open(&d.card);
  az_wake();
}
void detail_close(void) {
  if (!detail_is_open()) return;
  writing_ends();
  if (!finds()) d.from = FROM_FOOT;
  d.leaves = true;
  az_card_back(&d.card);
  az_wake();
}
void detail_push(AzPage p) {
  if (!detail_is_open()) { if (p.gone) p.gone(p.of); return; }
  az_stack_push(stack, p, false);
  int n = az_stack_count(stack);
  if (n <= DEEP) d.names[n - 1] = p.name;
}
void detail_back(void) {
  if (!detail_is_open()) return;
  int n = az_stack_count(stack);
  if (n > 1) az_stack_pop(stack, n - 1, false);
  else detail_close();
}
const void *detail_top(void) { return !detail_is_open() ? NULL : az_stack_count(stack) > 1 ? az_stack_top(stack) : d.root.of; }

// ==== what its pages have in common ================================================================

// Words in the middle, in lines about as long as each other: the last one isn't a word alone.
float detail_words(float mid, float y, float w, const char *text, float size, float weight, Color c, bool draw) {
  if (!text || !*text) return 0;
  float high = kit_words(0, 0, w, text, size, weight, (Color){}, true), narrow = w * .5f, wide = w;
  for (int i = 0; i < 5; i++) {
    float half = (narrow + wide) / 2;
    if (kit_words(0, 0, half, text, size, weight, (Color){}, true) > high + 1) narrow = half; else wide = half;
  }
  return draw ? kit_words(mid - wide / 2, y, wide, text, size, weight, c, true) : high;
}

// Who or what it is: the picture where the head of a conversation has it, larger, and the name under it.
float detail_face(const DetailFace *f, const AzScroll *s, float w, Rect safe) {
  float y = safe.y - s->at, in = in_(), by = f->what ? 1.5f * az_sprung(f->what, 0) : 0;
  Rect face = {w / 2 - 40, y, 80, 80};
  bool first = f->first;
  if (first) d.face = face;
  if (!first || !d.flies) f->picture(f->of, (Rect){face.x + by, face.y + by, face.w - 2 * by, face.h - 2 * by}, 1);
  if (f->what) az_hot(face, f->what, 0, f->label);
  y += 80 + 8;
  const char *name = f->name && *f->name ? f->name : "";
  TextStyle t = {.size = sized(26), .weight = 700, .color = theme.fg, .flags = TEXT_CENTER};
  float room = w - 2 * MARGIN - 16, wide = az_text_width(name, t);
  while (wide > room && t.size > sized(20)) t.size -= .5f, wide = az_text_width(name, t);
  float line = roundf(t.size * 1.25f), all = line;
  if (wide <= room) az_text(w / 2, y + line / 2 + t.size * .355f, name, t);
  else {                                                      // in the head there was one line of it, with …: that goes as all of it comes
    float whole = first && d.from == FROM_HEAD ? ease(in, .4f, .8f) : 1;
    all = detail_words(w / 2, y, room, name, t.size / text_scale, 700, fade(theme.fg, whole), true);
    wide = room;
    if (whole < 1) t.color = fade(theme.fg, 1 - ease(in, 0, .4f)), t.max = d.head.wide * t.size / sized(17), az_text(w / 2, y + line / 2 + t.size * .355f, name, t);
  }
  az_head((Rect){w / 2 - wide / 2, y, wide, all}, name);
  if (first) {
    d.name = (Rect){w / 2 - wide / 2, y, wide, line};
    // The arrow that stood beside it in the head stays behind.
    float left = d.from == FROM_HEAD ? 1 - ease(in, 0, .25f) : 0, k = t.size / sized(17);
    if (left > .01f) az_icon(AZ_RIGHT, w / 2 + (minf(wide, d.head.wide * k) / 2 + 11) * k, y + line / 2, 10.5f * k, fade(theme.subtle, .7f * left));
  }
  y += all;
  if (f->under && *f->under) y += 2 + detail_words(w / 2, y + 2, minf(room, 320), f->under, 13, 400, theme.muted, true);
  return y;
}
// Once the large name is under the bar.
float detail_gone(const AzScroll *s, float under) { return ease((s->at - under + 12) / 16, 0, 1); }

// What scrolls under the bar melts into the page; the title in it, where the page has no larger one.
void detail_bar(const char *title, const AzScroll *s, float shown, float side, float w, Rect safe) {
  float down = ease(s ? s->at / 24 : 0, 0, 1);
  if (down > .004f) az_wash_out((Rect){0, 0, w, safe.y + 98}, safe.y + 34, detail_ground(), down, false);
  if (shown <= .004f || !title) return;
  TextStyle t = {.size = sized(17), .weight = 600, .color = fade(theme.fg, shown), .flags = TEXT_CENTER, .max = w - 2 * (MARGIN + (side > 0 ? side + 12 : 0))};
  while (t.size > 13 && az_text_width(title, t) > t.max) t.size -= .5f;
  az_text(w / 2, safe.y + 26 + t.size * .355f, title, t);
  if (shown > .5f) az_head((Rect){(w - t.max) / 2, safe.y + 4, t.max, BAR}, title);
}
void detail_name_gone(float shown) { d.small = shown; }

// ==== a frame ======================================================================================

// The picture on its way: where the head has it, or where the page has it wherever the finger has that.
static void picture_flies(void) {
  float far = az_card_away(&d.card, H), k = 1 - .40f * far, x = d.card.fx + d.card.x.at - k * d.card.fx, y = d.card.fy + d.card.y.at - k * d.card.fy, in = d.card.in.at, tall = d.card.tall.at;
  Rect to = d.face, from = d.head.face;
  bool seen = az_stack_count(stack) == 1 && to.y + to.h > 0;
  if (!seen) to = (Rect){W / 2 - 40, -88, 80, 80};            // it was scrolled away, or lies under another page: from over the edge
  float side = mixf(from.w, to.w * k, in), cx = mixf(from.x + from.w / 2, x + k * (to.x + to.w / 2), in), cy = mixf(from.y + from.h / 2, y + k * (to.y + to.h / 2), tall), a = seen ? 1 : 1 - ease(in, .5f, 1);
  Rect r = {cx - side / 2, cy - side / 2, side, side};
  if (a <= .004f) return;
  az_shadow((Rect){r.x, r.y + 2, side, side}, side / 2, 4, fade(BLACK, .12f * (1 - clampf(in, 0, 1)) * a));
  d.picture(d.root.of, r, a);
}
static void pages_draw(float w, float h, Rect safe) {
  az_stack_draw(stack, w, h, safe);
}
void detail_draw(float w, float h, Rect safe) {
  if (!d.on) return;
  if (ui_beside()) {                                          // in from the window's side
    float x = roundf(w - BESIDE * in_());
    W = BESIDE, H = h, d.flies = false;
    AzMark before = az_mark();
    if (over && !d.leaves) az_cover(true);
    if (over) az_shadow((Rect){x, 0, BESIDE, h}, 0, 32, fade(BLACK, .24f * in_()));
    az_pane_begin((Rect){x, 0, BESIDE, h});
    az_fill((Rect){0, 0, BESIDE, h}, 0, detail_ground());
    az_hot((Rect){0, 0, BESIDE, h}, IN_KIT, 0, "");
    pages_draw(BESIDE, h, safe);
    az_pane_end();
    az_fill((Rect){x - .5f, 0, .5f, h}, 0, theme.line_strong);
    if (d.leaves) az_unmark(before);
    return;
  }
  if (W != w || H != h) W = w, H = h;
  Rect all = {0, 0, w, h};
  Color ground = detail_ground();
  float in = in_();
  AzMark before = az_mark();
  if (az_still && fabsf(d.card.x.at) + fabsf(d.card.y.at) < 1) {   // through the page's ground, where it stands
    if (in < .5f) return az_fill(all, 0, fade(ground, in * 2));
    if (!d.leaves) az_cover(false);
    d.flies = false;
    az_fill(all, 0, ground), pages_draw(w, h, safe), az_fill(all, 0, fade(ground, (1 - in) * 2));
    if (d.leaves) az_unmark(before);
    return;
  }
  if (in < 1 || d.leaves) finds();
  float t = az_stack_count(stack) > 1 ? 1 : d.small;
  Vec2 on = {w / 2, mixf(d.name.h ? d.name.y + d.name.h / 2 : safe.y + 80 + 8 + sized(16), safe.y + 26, t)}, there = {0, h};
  Rect from = {0, h, w, h};
  float round = 38, scale = 1;
  AzCard how = d.card;
  if (d.from == FROM_FOOT) on = (Vec2){}, how.tall = how.in;  // it has nothing to hide under its foot
  else if (d.from == FROM_HEAD) from = d.head.pill, there = (Vec2){d.head.mid, from.y + from.h / 2}, scale = 17 / mixf(26, 17, t);
  else {
    Rect r = d.thing.r;
    float side = minf(r.w, r.h) - 4;                          // a face, and the room round it that can be touched as well
    from = d.from == FROM_FACE ? (Rect){r.x + (r.w - side) / 2, r.y + (r.h - side) / 2, side, side} : r;
    there = (Vec2){r.x + r.w / 2, r.y + r.h / 2};
    scale = d.from == FROM_FACE ? side / 80 : 17 / mixf(26, 17, t);
    if (d.from == FROM_FACE && t < .5f) on.y = d.face.w ? d.face.y + d.face.h / 2 : safe.y + 40;
  }
  if (d.from != FROM_FOOT) round = from.h / 2;
  AzCut cut = az_card_cut(&how, w, h, from, round, on, there, scale);
  bool moves = cut.off > .01f || in < .9995f;
  d.flies = moves && d.from == FROM_HEAD;
  if (moves) {
    float deep = in * (1 - .7f * az_card_away(&d.card, h));
    az_behind(all);
    az_edge((Rect){0, -h, w, 2 * h}, 12 * deep, fade(BLACK, .32f * deep), 0, 1);
    az_cut_shade(&cut, clampf(in * 3, 0, 1));
  }
  int begun = az_card_begin();
  if (!d.leaves) az_cover(false);
  az_fill(all, 0, d.from == FROM_HEAD ? mix(theme.floating, ease(in, 0, .5f), ground) : ground);   // it begins as the glass it was
  pages_draw(w, h, safe);
  float waits = d.from == FROM_FOOT ? 0 : 1 - ease(in, .3f, .8f);
  if (waits > .004f) {                                        // while there is no room for a whole row there is none: only what came along
    Rect with = d.from == FROM_FACE && t < .5f ? d.face : t < .5f ? d.name : (Rect){MARGIN + BAR + 12, safe.y + 4, w - 2 * (MARGIN + BAR + 12), BAR};
    Color c = fade(d.from == FROM_HEAD ? mix(theme.floating, ease(in, 0, .5f), ground) : ground, waits);
    if (d.from != FROM_FACE) with.x -= 32, with.w += 64;      // and the arrow beside the name
    az_fill((Rect){0, 0, w, with.y}, 0, c), az_fill((Rect){0, with.y + with.h, w, h - with.y - with.h}, 0, c);
    az_fill((Rect){0, with.y, with.x, with.h}, 0, c), az_fill((Rect){with.x + with.w, with.y, w - with.x - with.w, with.h}, 0, c);
    // From a page further in, or from far down the first, what goes back is still what came: the name, or the picture.
    bool deeper = t >= .5f;
    if (d.from == FROM_FACE && t >= .5f) az_fill(with, 0, c), d.picture(d.root.of, (Rect){on.x - 40, on.y - 40, 80, 80}, waits);
    else if (d.from == FROM_HEAD && deeper) {
      TextStyle name = {.size = sized(17), .weight = 640, .color = fade(theme.fg, waits), .flags = TEXT_CENTER, .max = d.head.wide};
      az_fill(with, 0, c), az_text(on.x, on.y + name.size * .355f, room(d.room) && room(d.room)->name ? room(d.room)->name : "", name);
    } else if (d.from == FROM_WORD && deeper) az_fill(with, 0, c);
  }
  az_cut_end(begun, &cut, 1);
  if (d.flies) picture_flies();
  if (d.leaves) az_unmark(before);                            // what it uncovers can be touched already
}
bool detail_step(float dt) {
  if (!d.on) return false;
  if (!room(d.room) && !d.leaves && *d.room) detail_close();
  bool moving = az_stack_step(stack, dt);
  moving |= az_card_step(&d.card, dt);
  if (d.leaves && d.card.in.at <= .002f) return detail_shut(), true;
  return moving;
}

// ==== a hand =======================================================================================

int detail_layers(AzLayer *out, int most) {
  int n = 0;
  for (int i = 0; detail_is_open() && i < az_stack_count(stack) && n < most; i++) out[n++] = (AzLayer){i < DEEP ? d.names[i] : "", detail_back, NULL, false};
  return n;
}
static void takes(const AzHand *h) {                          // it comes along wherever the finger goes, and leaves if that is what it meant
  if (!detail_is_open()) return;
  if (h->phase == AZ_TOUCH) writing_ends();
  if (!az_card_hand(&d.card, h, W, H)) return;
  d.leaves = true;
  if (!finds()) d.from = FROM_FOOT;
  az_felt(AZ_TICK);
}
AzGrab detail_grab(const AzHand *h) {
  if (!detail_is_open() || az_sheets()) return NULL;
  if (az_stack_count(stack) > 1) {
    AzGrab g = az_stack_grab(stack, h, true);
    if (g) return g;
  }
  if (h->way == AZ_PULLED) return takes;
  return h->way == AZ_RIGHTWARD && az_stack_count(stack) == 1 ? takes : NULL;
}
