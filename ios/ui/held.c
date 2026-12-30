// A message that is held: it stays where it is and the rest goes out of focus, your reactions above it, what else can be done beside it (lift.h).
#include "talk_page.h"
#include <stdlib.h>

static const float CELL = 50, ROW = 52, SIDES = 6, WIDE = 256;
enum { QUICK = (int)(sizeof reactions / sizeof *reactions) };
static struct {
  Held h;
  Bubble *bubble;                                             // held: the conversation may lay it out anew meanwhile
  Do choices[16];
  int count;
  bool on, reacts;
  double since;
  Spring over[QUICK + 1];                                     // how far each has grown under the finger
} up;

uint64_t held_key(void) { return up.on ? up.h.line->key : 0; }

const char *do_title(Do what) {
  static const char *const all[] = {[DO_REPLY] = "Reply", [DO_THREAD] = "Thread", [DO_COPY] = "Copy", [DO_FORWARD] = "Forward", [DO_EDIT] = "Edit", [DO_SELECT] = "Select text",
                                    [DO_COPY_PHOTO] = "Copy photo", [DO_SAVE] = "Save to Photos", [DO_PIN] = "Pin", [DO_UNPIN] = "Unpin", [DO_LINK] = "Copy link",
                                    [DO_SEVERAL] = "Select", [DO_RETRY] = "Try again", [DO_DELETE] = "Delete", [DO_REACT] = "React", [DO_MORE] = "More reactions", [DO_OTHERS] = "More…"};
  return all[what];
}
static AzIcon icon_of(Do what) {
  static const AzIcon all[] = {[DO_REPLY] = AZ_REPLY, [DO_THREAD] = AZ_MESSAGES_SQUARE, [DO_COPY] = AZ_COPY, [DO_FORWARD] = AZ_FORWARD, [DO_EDIT] = AZ_PENCIL, [DO_SELECT] = AZ_TEXT_CURSOR,
                               [DO_COPY_PHOTO] = AZ_IMAGE, [DO_SAVE] = AZ_DOWNLOAD, [DO_PIN] = AZ_PINS, [DO_UNPIN] = AZ_PIN_OFF, [DO_LINK] = AZ_LINK, [DO_SEVERAL] = AZ_CHECK,
                               [DO_RETRY] = AZ_ROTATE_CW, [DO_DELETE] = AZ_TRASH, [DO_REACT] = AZ_SMILE, [DO_MORE] = AZ_SMILE_PLUS, [DO_OTHERS] = AZ_ELLIPSIS};
  return all[what];
}
static bool can_forward(const Message *m) {                   // what can be said again elsewhere: a poll's votes and a call stay where they are
  switch (m->said) {
  case SAID_TEXT: case SAID_QUIET: case SAID_EMOTE: case SAID_IMAGE: case SAID_VIDEO: case SAID_FILE: case SAID_AUDIO: case SAID_VOICE: case SAID_STICKER: case SAID_LOCATION: return true;
  default: return false;
  }
}
int held_choices(const Held *h, Do out[16]) {
  const Message *m = &h->item->m;
  bool sent = m->event, words = m->text && *m->text && m->said != SAID_DELETED && m->said != SAID_LOCKED, gone = m->said == SAID_DELETED;
  int n = 0;
  if (m->can_reply) out[n++] = DO_REPLY;
  if (!h->in_thread && sent && !gone) out[n++] = DO_THREAD;
  if (words) out[n++] = DO_COPY;
  if (sent && !gone && can_forward(m)) out[n++] = DO_FORWARD;
  if (m->editable && words) out[n++] = DO_EDIT;
  if (words) out[n++] = DO_SELECT;
  if (m->said == SAID_IMAGE) out[n++] = DO_COPY_PHOTO;
  if (m->said == SAID_IMAGE || m->said == SAID_VIDEO) out[n++] = DO_SAVE;
  if (h->can_pin && sent && !h->in_thread && !gone) out[n++] = h->line->pinned ? DO_UNPIN : DO_PIN;
  if (sent && !gone) out[n++] = DO_LINK, out[n++] = DO_SEVERAL;
  if (m->failed) out[n++] = DO_RETRY;
  if (m->mine && !gone) out[n++] = DO_DELETE;
  return n;
}

// ---- what lift.h asks for

static AzChoice choice(void *of, int i) { return (AzChoice){.icon = icon_of(up.choices[i]), .title = do_title(up.choices[i]), .red = up.choices[i] == DO_DELETE}; }
static int group(void *of, int i) {
  Do d = up.choices[i];
  return d == DO_RETRY || d == DO_DELETE;
}
// What is done seldom has a list of its own: the first one is read at a glance.
static bool seldom(Do d) { return d == DO_SELECT || d == DO_PIN || d == DO_UNPIN || d == DO_LINK || d == DO_SEVERAL || d == DO_COPY_PHOTO; }
static struct { Held h; Do choices[16]; int count; } others;
static AzChoice other(int i) { return (AzChoice){.icon = icon_of(others.choices[i]), .title = do_title(others.choices[i])}; }
static void other_did(int i) {
  if (i >= 0 && i < others.count && others.h.item) others.h.did(others.h.of, others.h.line->key, others.h.item, others.choices[i], NULL);
}
static void open_others(void) {
  if (others.h.line) aza_snap_drop(others.h.line), aza_snap_drop(others.h.item);
  Do all[16];
  others = (typeof(others)){.h = up.h};
  aza_snap_hold(others.h.line), aza_snap_hold(others.h.item);
  for (int i = 0, n = held_choices(&up.h, all); i < n; i++) if (seldom(all[i])) others.choices[others.count++] = all[i];
  open_choices(&(AzChoices){.title = "Message", .count = others.count, .at = other, .did = other_did});
}
static void thing(void *of, Rect r, float alpha) {
  if (up.h.photo < 0) return bubble_draw_lifted(up.bubble, r, alpha);
  const Message *m = &up.h.item->m;
  const Media *still = m->said == SAID_VIDEO && m->thumb.source ? &m->thumb : &m->media;
  if (still->source) az_photo(say("media:%s", still->source), r, &(AzPhoto){.round = up.h.round, .alpha = alpha, .blur = still->blur, .ground = theme.raised});
  else az_fill(r, up.h.round.tl, fade(theme.raised, alpha));
  if (m->said == SAID_VIDEO) kit_play(r.x + r.w / 2, r.y + r.h / 2, 40, alpha);
}
static bool has(const char *key) {
  const Message *m = &up.h.item->m;
  for (int i = 0; i < m->reaction_count; i++)
    if (m->reactions[i].mine && !strcmp(m->reactions[i].key, key)) return true;
  return false;
}
static float cell_wide(Rect r) { return (r.w - 2 * SIDES) / (QUICK + 1); }
static int cell_at(Rect r, float x, float y) {
  if (y < r.y - 12 || y > r.y + r.h + 12 || x < r.x || x >= r.x + r.w) return -1;
  return (int)clampf((x - r.x - SIDES) / cell_wide(r), 0, QUICK);
}
static Rect faces_at;                                         // where they were drawn
static void faces(void *of, Rect r, float in) {
  faces_at = r;
  float wide = cell_wide(r), y = r.y + r.h / 2, round = r.h / 2;
  az_shadow((Rect){r.x, r.y + 8, r.w, r.h}, round, 24, fade(BLACK, (theme.dark ? .5f : .14f) * in));
  az_fill(r, round, fade(theme.floating, in));                // solid: what is behind must not read through what is on it
  az_stroke(r, round, 1, fade(theme.dark ? theme.line : theme.line_strong, in));
  for (int i = 0; i <= QUICK; i++) {
    float x = r.x + SIDES + wide * (i + .5f), grown = up.over[i].at, born = az_still ? 1 : ease(in, .05f * i, .6f + .05f * i);   // one after the other
    up.over[i].to = az_pressed(HIT_LISTED, i);
    if (i == QUICK) {
      az_fill((Rect){x - 20, y - 20, 40, 40}, 20, fade(mix(theme.hover, grown, theme.accent), in));
      az_icon(AZ_SMILE_PLUS, x, y, 20, fade(mix(theme.muted, grown, theme.accent_fg), born * in));
      az_hot((Rect){x - wide / 2, r.y, wide, r.h}, HIT_LISTED, i, do_title(DO_MORE));
      continue;
    }
    const char *key = reactions[i];
    if (has(key)) az_fill((Rect){x - 22, y - 22, 44, 44}, 22, fade(theme.accent, .2f * in));
    float scale = born * mixf(1, 1.5f, grown) / 1.5f;         // 1.5 times as large under the finger, and above it
    if (scale > .01f) {
      int card = az_card_begin();
      kit_emoji(key, 0, 0, 29 * 1.5f, in);
      az_card_end(card, (Rect){x - 64, y - 96, 128, 160}, 0, scale, (Vec2){x, y - 24 * grown});
    }
    az_hot((Rect){x - wide / 2, r.y, wide, r.h}, HIT_LISTED, i, say(has(key) ? "Remove %s" : "React %s", strncmp(key, "mxc://", 6) ? key : "with an emoji of yours"));
  }
}
static bool where(void *of, Rect *r) { return up.on && up.h.where(up.h.of, up.h.line->key, up.h.photo, r); }
static void did(void *of, int i) {
  if (i >= 0 && i < up.count && up.choices[i] == DO_OTHERS) return open_others();
  if (i >= 0 && i < up.count) up.h.did(up.h.of, up.h.line->key, up.h.item, up.choices[i], NULL);
}
static void reacted(void *of, float x, float y) {
  int i = cell_at(faces_at, x, y);
  if (i < 0) return;
  az_lift_back();
  if (i == QUICK) up.h.did(up.h.of, up.h.line->key, up.h.item, DO_MORE, NULL);
  else up.h.did(up.h.of, up.h.line->key, up.h.item, DO_REACT, reactions[i]);
}
static void gone(void *of) {
  if (!up.on) return;
  bubble_drop(up.bubble);
  aza_snap_drop(up.h.line);
  aza_snap_drop(up.h.item);
  up = (typeof(up)){};
}

void held_open(const Held *h, const AzHand *hand) {
  gone(NULL);
  up.h = *h;
  up.h.line = aza_snap_hold(h->line);
  up.h.item = aza_snap_hold(h->item);
  up.bubble = bubble_hold(h->bubble);
  Do all[16];
  int n = held_choices(&up.h, all), rare = 0;
  for (int i = 0; i < n; i++) rare += seldom(all[i]);
  for (int i = 0; i < n; i++) {
    if (rare > 1 && (all[i] == DO_RETRY || all[i] == DO_DELETE) && !(up.count && up.choices[up.count - 1] >= DO_RETRY)) up.choices[up.count++] = DO_OTHERS;
    if (rare < 2 || !seldom(all[i])) up.choices[up.count++] = all[i];
  }
  if (rare > 1 && !(n && (all[n - 1] == DO_RETRY || all[n - 1] == DO_DELETE))) up.choices[up.count++] = DO_OTHERS;
  up.reacts = h->item->m.event && h->item->m.said != SAID_DELETED;
  up.on = true;
  up.since = az_time();
  az_lift(&(AzLift){.from = h->at, .round = h->round, .draw = thing, .over = up.reacts ? faces : NULL, .over_size = {maxf(WIDE, (QUICK + 1) * CELL + 2 * SIDES), ROW}, .at = choice, .count = up.count,
                    .group = group, .where = up.h.where ? where : NULL, .did = did, .over_did = reacted, .gone = gone, .right = (h->item->m.mine && !h->look.rows) != text_right}, hand);
}
bool held_step(float dt) {
  bool moving = false;
  for (int i = 0; up.on && i <= QUICK; i++) moving |= az_moves(up.over + i, dt, AZ_FEEL_TOUCH);
  return moving;
}
void held_act(int i) {                                        // one of the faces, by a screen reader
  if (i >= 0 && i <= QUICK) reacted(NULL, faces_at.x + SIDES + cell_wide(faces_at) * (i + .5f), faces_at.y + faces_at.h / 2);
}
