// The head of a conversation: pieces of glass over it. Back, with how many chats wait; who it is with, and whether they are here; search; what is pinned.
#include "bars.h"
#include <stdio.h>
#include <stdlib.h>

enum { BACK = IN_HEAD, WHO, LOOK_FOR, PINNED };
enum { FEW = 32 };                                            // in a chat of no more it is said how many of them are here now
static const float UNDER = 6, TAIL = 16;                      // room below the glass, and how far the ground fades out past that

// Two are drawn in a frame while one page goes over another.
typedef struct {
  const Talk *of;
  char room[256];
  double seen;
  Spring wide, pins;                                          // of the button back; of the one for pins, 0 away, 1 there
  AzTurning under;
  char **others;                                              // who else is in a small chat
  int other_count, asked;                                     // asked: when it had so many members
} Head;
static Head heads[4];

static void forget_people(Head *h) {
  for (int i = 0; i < h->other_count; i++) free(h->others[i]);
  free(h->others);
  h->others = NULL, h->other_count = h->asked = 0;
}
static Head *head_of(const Talk *t, const char *room) {
  Head *old = heads;
  for (Head *h = heads; h < heads + 4; h++) {
    if (h->of == t && !strcmp(h->room, room)) return h->seen = az_time(), h;
    if (h->seen < old->seen) old = h;
  }
  forget_people(old);
  *old = (Head){.of = t, .seen = az_time()};
  az_copy_text(old->room, sizeof old->room, room);
  return old;
}
static void ended(void) {
  for (Head *h = heads; h < heads + 4; h++) forget_people(h), *h = (Head){};
}

static void got_people(void *of, const char *problem, const Member *m, int n) {
  char *id = of;
  for (Head *h = heads; h < heads + 4 && !problem; h++) {
    if (!h->asked || strcmp(h->room, id)) continue;
    int asked = h->asked;
    forget_people(h);
    h->asked = asked;
    h->others = calloc((size_t)n + 1, sizeof *h->others);
    for (int i = 0; i < n; i++)
      if (!strcmp(m[i].membership, "join") && strcmp(m[i].id, you()->id ? you()->id : "")) h->others[h->other_count++] = strdup(m[i].id);
  }
  free(id);
  az_wake();
}

// Who is asked for with here() is watched for as long as this is drawn.
static const char *under_name(Head *h, const Chat *r, bool thread) {
  if (thread) return r->name;
  if (r->dm) {
    Here is = r->with ? here(r->with) : HERE_UNKNOWN;
    return is == HERE_ONLINE ? "Online" : is == HERE_AWAY ? "Away" : "";
  }
  if (r->members <= FEW && h->asked != r->members) {
    h->asked = r->members;
    members(h->room, got_people, strdup(h->room));
  }
  int now = 0;
  for (int i = 0; i < h->other_count; i++) now += here(h->others[i]) == HERE_ONLINE;
  if (r->members == 1) return "1 member";
  return now ? say("%d of %d here now", now, r->members) : say("%d members", r->members);
}

static void round_button(float x, float y, AzIcon icon, float in, int what, int n, const char *name, float alpha) {
  float size = BAR * mixf(.6f, 1, in), a = clampf(in, 0, 1) * alpha;
  if (a < .01f) return;
  bar_piece((Rect){x + (BAR - size) / 2, y + (BAR - size) / 2, size, size}, what, n, a);
  az_icon(icon, x + BAR / 2, y + BAR / 2, 16 * mixf(.6f, 1, in), fade(theme.muted, a));
  if (in > .5f) az_hot((Rect){x, y, BAR, BAR}, what, n, name);
}

float head_draw(Talk *t, float w, Rect safe, float alpha) {
  const char *id = talk_room(t);
  const Chat *r = room(id);
  Head *h = head_of(t, id);
  int n = (int)(h - heads);
  bool thread = talk_root(t) != NULL, first = h->wide.at <= 0;
  float high = maxf(BAR, sized(16.5f + 12.5f) * 1.2f + 8);     // the pill holds two lines; the round ones stay as they are, at its middle
  float y = safe.y, x = MARGIN, m = y + high / 2, foot = y + high + UNDER;
  // Solid: messages go under it cleanly, none is half read behind the name.
  kit_fade((Rect){0, 0, w, foot + TAIL}, theme.main, false);
  az_behind((Rect){0, y - 8, w, high + 16});

  int waiting = thread ? 0 : rooms_waiting(id);
  char count[8] = "";
  if (waiting > 99) strcpy(count, "99+");
  else if (waiting) snprintf(count, sizeof count, "%d", waiting);
  TextStyle digits = {.size = sized(15), .weight = 600, .flags = TEXT_DIGITS, .color = fade(theme.accent, alpha)};
  h->wide.to = waiting ? 12 + 11 + 6 + az_text_width(count, digits) + 14 : BAR;
  if (first) h->wide.at = h->wide.to;
  Rect back = {x, m - BAR / 2, h->wide.at, BAR};
  bar_piece(back, BACK, n, alpha);
  az_icon(AZ_LEFT, waiting ? x + 12 + 5.5f : x + back.w / 2 - 1, m, 19, fade(theme.fg, alpha));
  if (waiting) {
    az_clip(back);
    az_text(x + 29, m + sized(5.4f), count, digits);
    az_unclip();
  }
  az_hot(back, BACK, n, !waiting ? "Back" : waiting == 1 ? "Back, 1 chat waiting" : say("Back, %d chats waiting", waiting));
  x += back.w + GAP;

  // From the right: what is pinned, then search. What is left is the name's, and where that is too little its face says it.
  h->pins.to = !thread && r && r->pinned_count > 0;
  if (first) h->pins.at = h->pins.to;
  float right = w - MARGIN, pins = clampf(h->pins.at, 0, 1);
  if (pins > .01f) {
    const char *name = r && r->pinned_count > 1 ? say("%d pinned messages", r->pinned_count) : "Pinned message";
    round_button(right - BAR, m - BAR / 2, AZ_PINS, h->pins.at, PINNED, n, name, alpha);
    right -= (BAR + GAP) * pins;
  }
  if (!thread) {
    round_button(right - BAR, m - BAR / 2, AZ_SEARCH, 1, LOOK_FOR, n, "Search", alpha);
    right -= BAR + GAP;
  }
  if (!r) return foot;

  const char *name = thread ? "Thread" : r->name ? r->name : "", *under = under_name(h, r, thread);
  if (!under) under = "";
  TextStyle big = {.size = sized(16.5f), .weight = 600, .track = -.2f, .color = fade(theme.fg, alpha)}, small = {.size = sized(12.5f), .weight = 400, .color = fade(theme.subtle, alpha)};
  bool lock = r->encrypted && !thread;
  float most = right - x, words = most - 4 - 34 - 10 - 16, name_wide = az_text_width(name, big), lock_wide = lock ? 14 : 0;
  float wants = maxf(name_wide + lock_wide, az_text_width(under, small)), has = minf(wants, words);
  bool tight = words < 40;
  Rect pill = {x, y, tight ? BAR : 4 + 34 + 10 + has + 16, high};
  bar_piece(pill, WHO, n, alpha);
  Rect face = {x + (tight ? 5 : 4), m - 17, 34, 34};
  avatar(face, r->face, r->name, r->dm && r->with ? r->with : r->id, alpha);
  if (r->dm && r->with && !thread) avatar_here(face, r->with, theme.floating, alpha);
  if (!tight) {
    float tx = x + 48, off;
    bool was = false;
    // Whether somebody is here changes without a jump, and the name goes up or down with it.
    float turned = az_turns(&h->under, aza_hash(aza_str(under)), under, "");
    if (turned < 1) was = *h->under.was[0], az_more();
    off = mixf(was, *under != 0, turned) * sized(7.5f);
    big.max = has - lock_wide;
    float drawn = minf(az_text(tx, m + sized(5.8f) - off, name, big), big.max);
    if (lock) az_icon(AZ_LOCK, tx + drawn + 4 + 4.5f, m - off, 10, fade(theme.subtle, alpha));
    small.max = has;
    if (turned < 1 && was) small.color = fade(theme.subtle, alpha * (1 - turned)), az_text(tx, m + sized(13), h->under.was[0], small);
    small.color = fade(theme.subtle, alpha * turned);
    if (*under) az_text(tx, m + sized(13), under, small);
  }
  const char *spoken = say("%s%s%s%s", name, lock ? ", encrypted" : "", *under ? ", " : "", under);
  az_hot(pill, WHO, n, spoken);
  return foot;
}

static bool step(float dt, double now) {
  bool moving = false;
  for (Head *h = heads; h < heads + 4; h++) {
    if (!h->of || now - h->seen > 1) continue;
    moving |= az_moves(&h->wide, dt, AZ_FEEL_QUICK);
    moving |= az_moves(&h->pins, dt, AZ_FEEL_QUICK);
  }
  return moving;
}
static void act(AzHot hot, float x, float y) {
  if (hot.n < 0 || hot.n >= 4 || !*heads[hot.n].room) return;
  Head *h = heads + hot.n;
  if (hot.what == BACK) go_back();
  else if (hot.what == WHO && !talk_root(h->of)) open_info(h->room);
  else if (hot.what == LOOK_FOR) open_room_search(h->room);
  else if (hot.what == PINNED) open_pinned(h->room);
}
void head_start(void) {
  ui_part(&(Part){.from = IN_HEAD, .act = act, .step = step});
  when_ended(ended);
}
