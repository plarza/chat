// A line of the conversation: in bubbles, yours on the right in your colour, or in rows as on the desktop.
//
// bubble_new lays it out, on any thread and without az_lock: where everything stands, as a short list of parts, and nothing of how it is coloured. A part says what
// kind of colour it has, and which that is is asked as it is drawn: another theme lays nothing out again. Names, pictures and faces are the line's own, which is held
// for as long as this is, so a bubble is its places and its words set in letters.
//
// Everything is laid out from the left. A phone whose language runs from the right has all of it on the other side: that is done once, at the end (mirrored).
#include "app.h"
#include "media.h"
#include "voice.h"
#include <stdio.h>
#include <stdlib.h>

#define COUNT(a) (int)(sizeof(a) / sizeof *(a))
enum {
  PARTS = 32,                                                 // most lines have fewer: then nothing is asked of malloc but the bubble itself
  FACE = 30, ROW_FACE = 38, PAD = 13, EDGE = 3, ROWS_LEFT = MARGIN + ROW_FACE + 12,
  BIG = 19, SMALL = 6, SET_IN = 16, INNER = 4,                     // corners: a bubble's, where two of one person meet, and a picture's within a bubble
  WIDEST = 280, TALLEST = 340, READS = 520,                   // a picture's most; and how wide a row of words may be to be read with ease
  READERS = 5, FINGER = 36, LAID = 2,                         // LAID: another number when heights are: those that were kept are measured again
};

// ---- parts

typedef enum { P_WORDS, P_BOX, P_ICON, P_FACE, P_PHOTO, P_STILL, P_CARD, P_PILL, P_VOICE, P_RING, P_HOT } Kind;
typedef enum {                                                // what colour: asked of the theme as it is drawn
  C_INK, C_FG, C_MUTED, C_SUBTLE, C_ACCENT, C_DANGER, C_DELETED, C_SENDER, C_QUOTED,
  C_BUBBLE, C_SUNKEN, C_LINE, C_MAIN, C_STRIPE,
} Role;
typedef struct {
  uint8_t kind, role, part, n;                                // part: how much of the colour, of 255; n: which photo, reaction, face or icon
  uint8_t round[4];                                           // from the upper left on, as the clock goes
  float x, y, w, h;
  AzRich *words;
} Bit;
enum { FACE_SENDER = 255, FACE_THREAD = 254 };                // else one of the readers, or of those who type

struct Bubble {
  _Atomic int holds;
  const Line *line;
  float wide, high;
  Rect lift;
  AzCorners round;
  uint16_t count, lift_from, lift_to;
  int16_t said;                                               // the part whose words can be chosen among, or -1
  bool rows, mine, you, right;
  Bit parts[];
};

// ---- colours

static Color shade(Color c, float part) { return fade(c, part); }
static struct { uint64_t turn; Color you, pill, name; } mixed;   // mixing is slow, and the same for every line
static void mixes(void) {
  if (mixed.turn == theme_turn) return;
  mixed.turn = theme_turn;
  mixed.you = theme.dark ? mix(theme.accent, .7f, theme.theirs) : mix(theme.accent, .84f, theme.main);
  mixed.pill = mix(theme.accent, .84f, theme.main);
  mixed.name = mix(theme.mention, .55f, theme.fg);
}
// Somebody's own colour, or the one their picture has without a picture, dark or light enough to be read.
static Color named(const char *who, Color otherwise) {
  static struct { uint64_t turn, who; Color is; } all[64];
  if (!who) return otherwise;
  uint64_t id = aza_hash(aza_str(who));
  auto a = all + (id & 63);
  if (a->turn != theme_turn || a->who != id) a->turn = theme_turn, a->who = id, a->is = theme.dark ? mix(face_tint(who), .25f, WHITE) : mix(face_tint(who), .35f, BLACK);
  return name_color(who, theme.dark, a->is);
}
static Color ink_on(const Bubble *b) { return b->rows ? theme.fg : b->mine ? theme.mine_fg : theme.theirs_fg; }
static Color color(const Bubble *b, Role role, uint8_t part) {
  const Message *m = b->line->item ? &b->line->item->m : NULL;
  Color c = theme.fg;
  switch (role) {
    case C_INK: c = ink_on(b); break;
    case C_FG: c = theme.fg; break;
    case C_MUTED: c = theme.muted; break;
    case C_SUBTLE: c = theme.subtle; break;
    case C_ACCENT: c = theme.accent; break;
    case C_DANGER: c = theme.danger; break;
    case C_DELETED: c = b->mine ? shade(theme.mine_fg, .7f) : theme.muted; break;
    case C_SENDER: c = m->mine ? theme.fg : named(m->who, theme.fg); break;
    case C_QUOTED: c = b->mine ? theme.mine_fg : named(m->reply->who, ink_on(b)); break;
    case C_BUBBLE: c = b->mine ? theme.mine : b->you ? mixed.you : theme.theirs; break;
    case C_SUNKEN: c = theme.sunken; break;
    case C_LINE: c = theme.line; break;
    case C_MAIN: c = theme.main; break;
    case C_STRIPE: c = b->mine ? theme.mine_fg : theme.accent; break;
  }
  return shade(c, part / 255.f);
}

// ---- laying out

typedef struct {
  const Line *l;
  const Message *m;
  BubbleLook k;
  bool mine;
  int n, room, said;
  Bit *at, *own, first[PARTS];
} Make;
typedef struct { float w, h; bool bleeds; int from, to; } Piece;   // laid out at 0, 0; bleeds: it runs to the bubble's sides, without its padding

static Bit *put(Make *b, Kind kind, Role role, float x, float y, float w, float h) {
  if (b->n == b->room) {
    Bit *to = aza_grow(b->own, aza_times((size_t)b->room * 2, sizeof *to));
    if (!b->own) memcpy(to, b->first, sizeof b->first);
    b->at = b->own = to;
    b->room *= 2;
  }
  Bit *p = b->at + b->n++;
  *p = (Bit){.kind = kind, .role = role, .part = 255, .x = x, .y = y, .w = w, .h = h};
  return p;
}
static void shift(Make *b, int from, int to, float dx, float dy) {
  for (Bit *p = b->at + from; p < b->at + to; p++) p->x += dx, p->y += dy;
}
static uint8_t part_of(float a) { return (uint8_t)lroundf(a * 255); }
static void rounds(Bit *p, AzCorners c) { p->round[0] = (uint8_t)c.tl, p->round[1] = (uint8_t)c.tr, p->round[2] = (uint8_t)c.br, p->round[3] = (uint8_t)c.bl; }
static float grown(const Make *b, float points) { return points * b->k.text; }

// Words in one style; what they take is in the part. `lines` 0: all.
typedef struct { float size, weight; Role role; float part; int lines; uint32_t how; int align; } Style;   // part 0: all of the colour
static Bit *text(Make *b, float x, float y, const char *s, Style t, float width) {
  char flat[512];
  if (t.lines && s) {                                         // of what is cut anyway no more than is seen, and on one line what was on several
    size_t n = strlen(s);
    if (n >= sizeof flat) for (n = sizeof flat - 1; n && (s[n] & 0xc0) == 0x80;) n--;
    for (size_t i = 0; i < n; i++) flat[i] = s[i] == '\n' || s[i] == '\r' || s[i] == '\t' ? ' ' : s[i];
    flat[n] = 0;
    s = flat;
  }
  AzRich *r = az_rich(&(AzRun){.text = s ? s : "", .how = t.how}, 1, (AzSet){.size = grown(b, t.size), .weight = t.weight, .lines = t.lines, .width = maxf(width, 24), .align = t.align});
  Vec2 size = az_rich_size(r);
  Bit *p = put(b, P_WORDS, t.role, x, y, size.x, size.y);
  p->words = r;
  if (t.part > 0) p->part = part_of(t.part);
  return p;
}
static Bit *icon(Make *b, AzIcon i, float x, float y, float size, Role role) {
  Bit *p = put(b, P_ICON, role, x, y, size, size);
  p->n = (uint8_t)i;
  return p;
}
static_assert(AZ_ICONS <= 256);
// What can be touched is never smaller than a finger, whatever it looks like.
static void hot(Make *b, int what, float x, float y, float w, float h) {
  float dx = maxf(44 - w, 0) / 2, dy = maxf(FINGER - h, 0) / 2;
  put(b, P_HOT, 0, x - dx, y - dy, w + dx * 2, h + dy * 2)->n = (uint8_t)(what - HIT_ROW);
}

static const char *name_of(const Message *m) { return m->name && *m->name ? m->name : m->who; }
static bool is_video(const Message *m) { return m->said == SAID_VIDEO; }
static bool is_picture(const Message *m) { return m->said == SAID_IMAGE || m->said == SAID_VIDEO; }
static bool uploads(const Message *m) { return m->sending && m->gone >= 0 && m->gone < 1; }
// Stickers and large emoji have no bubble.
static bool is_bare(const Message *m) { return m->said == SAID_STICKER || (m->said == SAID_TEXT && ((m->jumbo && m->text && *m->text) || rich_only_emotes(m->html))); }

// ---- what a message holds

static Piece piece(Make *b, int from, float w, float h) { return (Piece){w, h, false, from, b->n}; }

// One that is longer than anybody reads in a list is cut, and says so: laying all of it out would take more than a frame, and scrolling past it a minute.
static Piece words(Make *b, const char *s, const char *html, const char *prefix, float size, float width) {
  int from = b->n;
  bool more = false;
  AzRich *r = rich_most(s, html, prefix, (AzSet){.size = grown(b, size), .weight = 400, .width = width}, WORDS_SHOWN, &more);
  Vec2 at = az_rich_size(r);
  b->said = b->n;
  put(b, P_WORDS, C_INK, 0, 0, at.x, at.y)->words = r;
  if (more) {
    Bit *all = text(b, 0, at.y + 8, "Show all", (Style){.size = 15, .weight = 600, .role = b->mine ? C_INK : C_ACCENT, .lines = 1}, width);
    float w = all->w, h = all->h;
    hot(b, HIT_ALL, 0, at.y + 8, w, h);
    at.x = maxf(at.x, w), at.y += 8 + h + 2;
  }
  return piece(b, from, at.x, at.y);
}
static Piece labelled(Make *b, AzIcon i, const char *s, Style t, Role tint, float width) {
  int from = b->n;
  Bit *p = text(b, 22, 0, s, t, width - 22);
  float w = p->w, h = p->h;
  icon(b, i, 0, (minf(h, grown(b, 20)) - 15) / 2, 15, tint);
  return piece(b, from, w + 22, h);
}
static Piece attachment(Make *b, AzIcon i, const char *name, const char *detail, float width) {
  int from = b->n;
  Bit *disc = put(b, P_BOX, C_INK, 0, 0, 36, 36);
  disc->part = part_of(.1f);
  memset(disc->round, 18, 4);
  if (uploads(b->m)) put(b, P_RING, 0, 0, 0, 36, 36);
  else icon(b, i, 9, 9, 18, C_INK);
  Bit *a = text(b, 46, 0, name, (Style){15, 500, C_INK, .lines = 1}, width - 46);
  float w = a->w, h = a->h;
  int title = b->n - 1, sub = -1;
  if (detail) {
    Bit *d = text(b, 46, 0, detail, (Style){13, 400, C_INK, .part = .65f, .lines = 1}, width - 46);
    w = maxf(w, d->w), h += 1 + d->h, sub = b->n - 1;
  }
  float all = maxf(40, h);
  b->at[title].y = (all - h) / 2;
  if (sub >= 0) b->at[sub].y = (all + h) / 2 - b->at[sub].h;
  for (int k = from; k < title; k++) b->at[k].y += (all - 36) / 2;
  hot(b, HIT_FILE, 0, 0, maxf(46 + w, 160), all);
  return piece(b, from, 46 + w, all);
}
// Play, what was said as it swells, and how long it is. Which of it is in colour hangs on what is heard just now, so it is worked out as it is drawn.
static Piece voice(Make *b, float width) {
  int from = b->n;
  float w = minf(width, 232), side = maxf(44, grown(b, b->m->lasts >= 3600000 ? 52 : 38));
  put(b, P_VOICE, C_INK, 0, 0, w, 44);
  hot(b, HIT_WAVE, 46, 0, w - 46 - side, 44);
  hot(b, HIT_VOICE, -4, 0, 44, 44);
  hot(b, HIT_SPEED, w - side, 0, side, 44);
  return piece(b, from, w, 44);
}

static Piece quote(Make *b, float width) {
  const Quote *q = b->m->reply;
  int from = b->n;
  float picture = q->still ? 34 + 8 : 0, room = width - 11 - picture;
  Bit *bar = put(b, P_BOX, C_STRIPE, 0, 2, 3, 0);
  bar->part = part_of(.6f);
  memset(bar->round, 1, 4);
  if (q->still) memset(put(b, P_STILL, C_INK, 11, 0, 34, 34)->round, 7, 4);
  Bit *who = text(b, 11 + picture, 0, q->name && *q->name ? q->name : "Reply", (Style){13, 600, C_QUOTED, .lines = 1}, room);
  float w = who->w, first = who->h;
  Bit *what = text(b, 11 + picture, 0, q->ready || (q->text && *q->text) ? q->text : "An earlier message", (Style){13, 400, C_INK, .part = .75f, .lines = 2}, room);
  float words = first + 1 + what->h, h = maxf(words, q->still ? 34 : 0) + 4, top = (h - words) / 2;
  w = maxf(w, what->w);
  what->y = top + first + 1, what[-1].y = top;
  b->at[from].h = h - 4;
  if (q->still) b->at[from + 1].y = (h - 34) / 2;
  hot(b, HIT_QUOTE, 0, 0, 11 + picture + w, h);
  return piece(b, from, 11 + picture + w, h);
}

static Piece card(Make *b, float width) {
  const LinkInfo *l = b->l->link;
  int from = b->n;
  width = minf(width, 260);
  float room = width - 20, picture = l->image ? 130 : 0;
  Bit *box = put(b, P_CARD, C_INK, 0, 2, width, 0);
  memset(box->round, 12, 4);
  box->part = part_of(.08f);
  box->n = (uint8_t)picture;
  float y = 2 + picture + 8;
  bool any = false;
  const struct { const char *s; Style t; } lines[] = {{l->site, {13, 400, C_INK, .part = .7f, .lines = 1}}, {l->title, {15, 600, C_INK, .lines = 2}}, {l->detail, {13, 400, C_INK, .part = .7f, .lines = 3}}};
  for (int i = 0; i < 3; i++)
    if (lines[i].s && *lines[i].s) y += text(b, 10, y, lines[i].s, lines[i].t, room)->h + 2, any = true;
  float h = any ? y - 2 + 8 - 2 : picture;
  b->at[from].h = h;
  hot(b, HIT_CARD, 0, 2, width, h);
  return piece(b, from, width, h + 4);
}

// As large as it is shown, and never so narrow that it can't be touched.
static Vec2 media_size(const Message *m, float width) {
  float w = m->media.w > 0 ? m->media.w : m->thumb.w > 0 ? m->thumb.w : 300, h = m->media.h > 0 ? m->media.h : m->thumb.h > 0 ? m->thumb.h : 200;
  float by = minf(minf(minf(width, WIDEST) / w, TALLEST / h), 1.6f);
  return (Vec2){maxf(120, roundf(w * by)), maxf(90, roundf(h * by))};
}
static Piece picture(Make *b, Vec2 size, float round) {
  int from = b->n;
  memset(put(b, P_PHOTO, 0, 0, 0, size.x, size.y)->round, (int)round, 4);
  Piece p = piece(b, from, size.x, size.y);
  p.bleeds = true;
  return p;
}
// Where photos that were sent together go: rows of two, or of three when there are many; what is over is the first row, and wider.
static Piece grid(Make *b, float width, float round) {
  int from = b->n, n = b->l->photo_count < 255 ? b->l->photo_count : 255, columns = n > 6 ? 3 : 2, over = n % columns;
  const float gap = 3, side = (width - gap * (columns - 1)) / columns;
  float y = 0, foot = 0;
  for (int i = 0; i < n; i++) {
    bool first = i < over;
    int at = first ? i : (i - over) % columns;
    float w = first ? (width - gap * (over - 1)) / over : side, h = first && over == 1 ? roundf(width * 9 / 16) : side;
    if (!first && !at) y = foot ? foot + gap : 0;
    Bit *p = put(b, P_PHOTO, 0, at * (w + gap), y, w, h);
    // Round where the whole of them is, and nearly straight where they meet.
    bool left = !at, right = at == (first ? over : columns) - 1, up = !y, down = i >= n - (n > over ? columns : over);
    rounds(p, (AzCorners){up && left ? round : INNER, up && right ? round : INNER, down && right ? round : INNER, down && left ? round : INNER});
    p->n = (uint8_t)i;
    foot = y + h;
  }
  Piece p = piece(b, from, width, foot);
  p.bleeds = true;
  return p;
}

enum { PIECES = 24 };
static int pieces(Make *b, Piece out[PIECES], float width) {
  const Message *m = b->m;
  int n = 0;
  float beside = width;                                       // a quote and what is written under a picture wrap to it: the three make one bubble, the picture set into it
  bool several = is_picture(m) && b->l->photo_count > 1;
  Vec2 size = {};
  if (is_picture(m)) {
    float room = b->k.rows ? width : width + 24;              // in a bubble it goes out to its sides
    size = several ? (Vec2){minf(room, WIDEST), 0} : media_size(m, room);
    beside = size.x - 20;
  }
  if (m->reply) out[n++] = quote(b, beside);
  bool written = m->text && *m->text;
  switch (m->said) {
    case SAID_TEXT: out[n++] = words(b, m->text, m->html, NULL, 16.5f, width); break;
    case SAID_QUIET: out[n++] = words(b, m->text, m->html, NULL, 15, width); break;
    case SAID_EMOTE: out[n++] = words(b, m->text, m->html, say("* %s ", name_of(m)), 16.5f, width); break;
    case SAID_IMAGE: case SAID_VIDEO: {
      float round = m->reply || written ? SET_IN : BIG;
      out[n++] = several ? grid(b, size.x, round) : picture(b, size, round);
      break;
    }
    case SAID_FILE: out[n++] = attachment(b, file_icon(m->file ? m->file : ""), m->file && *m->file ? m->file : "File", m->bytes > 0 ? size_of(m->bytes) : NULL, width); break;
    case SAID_AUDIO: out[n++] = attachment(b, AZ_WAVE, m->file && *m->file ? m->file : "Audio", m->lasts > 0 ? lasts_of(m->lasts) : m->bytes > 0 ? size_of(m->bytes) : NULL, width); break;
    case SAID_VOICE: out[n++] = voice(b, width); break;
    case SAID_DELETED: out[n++] = labelled(b, AZ_TRASH, "Message deleted", (Style){15, 400, C_DELETED, .how = AZ_RUN_SLANTED}, C_DELETED, width); break;
    case SAID_LOCKED: out[n++] = labelled(b, AZ_LOCK, written ? m->text : "Encrypted message", (Style){15, 400, C_DELETED, .how = AZ_RUN_SLANTED}, C_DELETED, width); break;
    case SAID_POLL:
      out[n++] = labelled(b, AZ_CHART_BAR, m->text, (Style){.size = 15, .weight = 500, .role = C_INK}, C_INK, width);
      for (int i = 0; i < m->answer_count && n < PIECES - 2; i++) {
        int from = b->n;
        Bit *p = text(b, 0, 0, say("\u2022 %s", m->answers[i]), (Style){.size = 15, .weight = 400, .role = C_INK}, width);
        out[n++] = piece(b, from, p->w, p->h);
      }
      break;
    case SAID_LOCATION: out[n++] = labelled(b, AZ_MAP_PIN, written ? m->text : "Location", (Style){.size = 16.5f, .weight = 400, .role = C_INK}, C_INK, width); break;
    default: {
      char line[512];
      int from = b->n;
      const char *s = message_words(m, line, sizeof line);
      Bit *p = text(b, 0, 0, s && *s ? s : "Unsupported message", (Style){15, 400, C_DELETED, .how = AZ_RUN_SLANTED}, width);
      out[n++] = piece(b, from, p->w, p->h);
    }
  }
  if (written && (is_picture(m) || m->said == SAID_FILE || m->said == SAID_AUDIO || m->said == SAID_VOICE)) out[n++] = words(b, m->text, m->html, NULL, 16.5f, beside);
  if (b->l->link) out[n++] = card(b, width);
  return n;
}

// ---- the bubble round it

static AzCorners corners(bool mine, const Line *l) {
  float up = l->grouped ? SMALL : BIG, down = l->tail ? BIG : SMALL;
  return mine ? (AzCorners){BIG, up, down, BIG} : (AzCorners){up, BIG, BIG, down};
}
// Gives back where it stands. `most`: how wide it may be; `left`: where it begins, unless it is yours.
static Rect frame(Make *b, float most, float left, float top, AzCorners *round) {
  const Message *m = b->m;
  float right = b->k.width - MARGIN;
  if (is_bare(m)) {
    float y = top;
    if (m->reply) {
      int box = b->n;
      put(b, P_BOX, C_BUBBLE, 0, y, 0, 0);
      Piece q = quote(b, most - 24);
      float w = q.w + 24, x = b->mine ? right - w : left;
      b->at[box].x = x, b->at[box].w = w, b->at[box].h = q.h + 12;
      memset(b->at[box].round, 14, 4);
      shift(b, q.from, q.to, x + 12, y + 6);
      y += q.h + 12 + 4;
    }
    *round = AZ_ROUND(8);
    if (m->said == SAID_STICKER) {
      float w = m->media.w > 0 ? m->media.w : 160, h = m->media.h > 0 ? m->media.h : 160, by = 160 / maxf(maxf(w, h), 1);
      w *= by, h *= by;
      Rect r = {b->mine ? right - w : left, y, w, h};
      put(b, P_PHOTO, 0, r.x, r.y, w, h);
      return r;
    }
    AzRich *r = rich_of(m->text, m->html, NULL, (AzSet){.size = grown(b, 44), .weight = 400, .width = most, .picture = 1.2f});
    Vec2 size = az_rich_size(r);
    float x = b->mine ? right - size.x : left;
    b->said = b->n;
    put(b, P_WORDS, C_FG, x, y + 2, size.x, size.y)->words = r;
    return (Rect){x, y, size.x, size.y + 4};
  }
  int box = b->n;
  put(b, P_BOX, C_BUBBLE, 0, top, 0, 0);
  Piece all[PIECES];
  int n = pieces(b, all, most - PAD * 2);
  bool alone = n == 1;
  float edge = alone ? 0 : EDGE, w = 0, x, y = top;
  for (int i = 0; i < n; i++) w = maxf(w, all[i].w + (all[i].bleeds ? edge : PAD) * 2);
  x = b->mine ? right - w : left;
  for (int i = 0; i < n; i++) {
    const Piece *p = all + i;
    if (p->bleeds) {
      if (!i) y += edge;
      shift(b, p->from, p->to, x + (w - p->w) / 2, y);
      y += p->h;
      if (i == n - 1) y += edge;
    } else {
      y += i ? 5 : 8;
      shift(b, p->from, p->to, x + PAD, y);
      y += p->h;
      if (i == n - 1 || all[i + 1].bleeds) y += 8;
    }
  }
  *round = alone && all[0].bleeds ? AZ_ROUND(BIG) : corners(b->mine, b->l);
  Bit *p = b->at + box;
  p->x = x, p->w = w, p->h = y - top;
  rounds(p, *round);
  if (alone && all[0].bleeds) p->part = 0;                    // pictures alone are their own ground, and between them is the page's
  if (m->sending && !is_picture(m)) p = put(b, P_BOX, C_MAIN, x, top, w, y - top), p->part = part_of(.35f), rounds(p, *round);   // it isn't there yet; a picture says so itself
  return (Rect){x, top, w, y - top};
}

// ---- under it

// When it was said, that it was changed, where it stands and who has read it: beside the bubble's foot, where the screen is empty anyway. So nothing moves when another
// line follows, or when it is seen. Only what finds no room there goes under it.
static float foot(Make *b, Rect r, float y, float left) {
  const Message *m = b->m;
  const Line *l = b->l;
  char s[256];
  size_t n = 0;
  s[0] = 0;
#define SAY(...) (n += (size_t)snprintf(s + n, sizeof s - n, "%s", n ? " \u00b7 " : ""), n += (size_t)snprintf(s + n, sizeof s - n, __VA_ARGS__), n = n < sizeof s ? n : sizeof s - 1)
  AzIcon state = AZ_ICONS;
  bool sent = m->mine && l->latest_mine;
  if (m->mine && m->sending) {
    state = AZ_CLOCK;
    if (m->gone >= 0) SAY("Sending %d%%", (int)lround(m->gone * 100));
    else SAY("Sending");
  } else {
    if ((l->tail || l->pinned) && !b->k.rows) SAY("%s", time_of(m->at));
    if (m->edited) SAY("Edited");
    if (sent && !l->seen) state = AZ_CHECK, SAY("Sent");
    else if (sent && l->dm) SAY("Seen");
    else if (sent) SAY("Seen by %d", l->seen);
  }
#undef SAY
  int readers = l->latest_mine ? 0 : m->reader_count < READERS ? m->reader_count : READERS, from = b->n;
  if (!n && !readers) return y;
  float x = 0, high = 17, sign = 10 * maxf(b->k.text, 1);
  if (l->pinned && !b->k.rows) icon(b, AZ_PINS, 0, 0, sign, C_SUBTLE), x += sign + 3;
  if (state != AZ_ICONS) icon(b, state, x, 0, sign, C_SUBTLE), x += sign + 3;
  if (n) {
    Bit *p = text(b, x, 0, s, (Style){11, 500, C_SUBTLE, .lines = 1}, b->k.width);
    x += p->w + (readers ? 5 : 0), high = maxf(high, p->h + 4);
  }
  for (int i = 0; i < readers; i++) put(b, P_FACE, 0, x, 0, 14, 14)->n = (uint8_t)i, x += i < readers - 1 ? 17 : 14;
  for (int i = from; i < b->n; i++) b->at[i].y = (high - b->at[i].h) / 2;
  if (m->reader_count || (sent && l->seen)) hot(b, HIT_READERS, 0, 0, x, high);
  float room = b->mine ? r.x - 8 - 6 : b->k.width - (r.x + r.w) - 6 - 8;
  if (x <= room) return shift(b, from, b->n, b->mine ? r.x - 6 - x : r.x + r.w + 6, r.y + r.h - high - (b->k.rows ? 0 : m->reaction_count > 0 ? 9 : 2)), y;   // clear of the reactions that hang there
  shift(b, from, b->n, b->mine ? r.x + r.w - 6 - x : left + PAD, y);
  return y + high;
}

// A reaction and how many gave it, from x on. Where its emoji and its number stand in it is kept in the corners, which it has no need of: from its left, in points.
typedef struct { AzRich *count, *said; float face, w; } Pill;
static Pill pill(Make *b, const Reaction *e) {
  const char *key = e->key ? e->key : "";
  Pill p = {.face = 18 * maxf(b->k.text, 1)};
  p.count = text(b, 0, 0, say("%d", e->count), (Style){13, 600, C_MUTED, .lines = 1}, 80)->words, b->n--;
  // Somebody may react with a word. "1\ufe0f\u20e3" is none, though it begins like one.
  if (strncmp(key, "mxc://", 6) && (uint8_t)key[0] < 0x80 && !(key[0] && (uint8_t)key[1] >= 0x80)) p.said = text(b, 0, 0, key, (Style){15, 400, C_FG, .lines = 1}, 120)->words, p.face = az_rich_size(p.said).x, b->n--;
  p.w = maxf(44, 18 + p.face + 4 + az_rich_size(p.count).x);
  return p;
}
static void put_pill(Make *b, const Pill *p, int i, float x, float y, float h) {
  float wide = az_rich_size(p->count).x, in = (p->w - p->face - 4 - wide) / 2;
  Bit *q = put(b, P_PILL, b->m->reactions[i].mine ? C_ACCENT : C_MUTED, x, y, p->w, h);
  q->n = (uint8_t)i, q->words = p->count;
  q->round[0] = p->said != NULL, q->round[1] = (uint8_t)minf(in, 255), q->round[2] = (uint8_t)minf(in + p->face + 4, 255), q->round[3] = (uint8_t)minf(p->face, 255);
  if (!p->said) return;
  Vec2 size = az_rich_size(p->said);
  put(b, P_WORDS, C_FG, x + in, y + (h - size.y) / 2, size.x, size.y)->words = p->said;
}

// Reactions on the bubble's edge, the thread that began with it, and under those what is said about it, if that found no room beside it.
static float under(Make *b, Rect r, float left, float most) {
  const Message *m = b->m;
  bool mine = b->mine, rows = b->k.rows;
  float right = b->k.width - MARGIN, y = r.y + r.h;
  if (m->reaction_count > 0) {
    y += rows ? 4 : -6;                                       // they hang on the bubble's edge
    float h = maxf(28, grown(b, 15.5f) + 10), used = 0;
    int from = b->n;
    for (int i = 0; i < m->reaction_count && i < 256; i++) {
      Pill p = pill(b, m->reactions + i);
      if (used > 0 && used + p.w > most - 8) {
        shift(b, from, b->n, mine ? right - 8 - (used - 4) : left + (rows ? PAD : 8), 0);
        from = b->n, used = 0, y += h + 4;
      }
      put_pill(b, &p, i, used, y, h);
      used += p.w + 4;
    }
    shift(b, from, b->n, mine ? right - 8 - (used - 4) : left + (rows ? PAD : 8), 0);
    y += h + 4;
  }
  if (m->thread_count > 0 && !b->l->in_thread) {
    y += 2;
    int from = b->n;
    float x = 0, h = maxf(30, grown(b, 15.5f) + 8);
    if (m->thread_who.who) put(b, P_FACE, 0, 0, (h - 20) / 2, 20, 20)->n = FACE_THREAD, x = 26;
    Bit *p = text(b, x, 0, m->thread_count == 1 ? "1 reply" : say("%d replies", m->thread_count), (Style){13, 600, C_ACCENT, .lines = 1}, 200);
    float count = p->w;
    p->y = (h - p->h) / 2, x += count + 6;
    if (m->thread_latest && *m->thread_latest) {
      p = text(b, x, 0, m->thread_latest, (Style){13, 400, C_MUTED, .lines = 1}, maxf(40, most - count - 60));
      p->y = (h - p->h) / 2, x += p->w + 5;
    }
    icon(b, AZ_RIGHT, x, h / 2 - 4, 8, C_SUBTLE), x += 9;
    hot(b, HIT_THREAD, 0, 0, x, h);
    shift(b, from, b->n, mine ? right - 8 - x : left + PAD, y);
    y += h;
  }
  if (m->failed) {
    int from = b->n;
    AzRich *words = az_rich((AzRun[]){{.text = "Not sent \u00b7 "}, {.text = "Try again", .how = AZ_RUN_BOLD}}, 2, (AzSet){.size = grown(b, 13), .weight = 400, .width = most, .lines = 1});
    Vec2 size = az_rich_size(words);
    float h = maxf(31, size.y + 12), w = size.x + 18;
    icon(b, AZ_CIRCLE_ALERT, 0, (h - 13) / 2, 13, C_DANGER);
    put(b, P_WORDS, C_DANGER, 18, (h - size.y) / 2, size.x, size.y)->words = words;
    hot(b, HIT_RETRY, 0, 0, w, h);
    shift(b, from, b->n, mine ? right - 6 - w : left + PAD, y);
    return y + h;
  }
  return foot(b, r, y, left);
}

// ---- lines

typedef struct { float high; Rect lift; AzCorners round; int from, to; } Laid;

static Laid bubbled(Make *b) {
  const Line *l = b->l;
  float width = b->k.width;
  bool faces = !b->mine && !l->dm;
  float left = MARGIN + (faces ? FACE + 8 : 0), most = b->mine ? width - MARGIN - 56 - MARGIN : width - left - MARGIN - 40, y = l->grouped ? 2 : 10;
  if (l->highlighted) put(b, P_BOX, C_ACCENT, 0, l->grouped ? 0 : 4, width, 0)->part = part_of(.14f);
  if (faces && !l->grouped) y += text(b, left + PAD, y, name_of(b->m), (Style){12.5f, 600, C_SENDER, .lines = 1}, most)->h + 3;
  Laid out = {.from = b->n};
  out.lift = frame(b, most, left, y, &out.round);
  out.to = b->n;
  if (faces && l->tail) {
    float at = out.lift.y + out.lift.h - FACE;
    put(b, P_FACE, 0, MARGIN, at, FACE, FACE)->n = FACE_SENDER;
    hot(b, HIT_FACE, MARGIN, at, FACE, FACE);
  }
  out.high = under(b, out.lift, left, most);
  if (l->highlighted) b->at[0].h = out.high - b->at[0].y + (l->tail ? 6 : 0);   // into the room the next one leaves above itself
  return out;
}

static Laid rowed(Make *b) {
  const Line *l = b->l;
  const Message *m = b->m;
  const float left = ROWS_LEFT, most = b->k.width - left - MARGIN;
  bool lit = l->highlighted || l->for_you;
  float y = l->grouped ? 3 : 12, right = left;
  if (lit) put(b, P_BOX, C_ACCENT, 0, l->grouped ? 0 : 6, b->k.width, 0)->part = part_of(.12f);
  if (!l->grouped) {
    put(b, P_FACE, 0, MARGIN, y, ROW_FACE, ROW_FACE)->n = FACE_SENDER;
    hot(b, HIT_FACE, MARGIN, y, ROW_FACE, ROW_FACE);
    Bit *name = text(b, left, y, name_of(m), (Style){15, 700, C_SENDER, .lines = 1}, most - grown(b, 60));
    float first = az_rich_first(name->words), h = name->h, x = left + name->w + 8;
    Bit *time = text(b, x, y, time_of(m->at), (Style){11, 500, C_SUBTLE, .lines = 1}, grown(b, 80));
    time->y = y + first - az_rich_first(time->words);
    if (l->pinned) icon(b, AZ_PINS, x + time->w + 6, y + (h - 10) / 2, 10, C_SUBTLE);
    y += h + 3;
  }
  Laid out = {.from = b->n};
  float top = y;
  if (is_bare(m)) {
    Rect r = frame(b, most, left, y, &out.round);
    y = r.y + r.h, right = r.x + r.w;
  } else {
    Piece all[PIECES];
    int n = pieces(b, all, minf(most, READS));
    for (int i = 0; i < n; i++) shift(b, all[i].from, all[i].to, left, y), y += all[i].h + 4, right = maxf(right, left + all[i].w);
    y -= 4;
  }
  out.to = b->n;
  out.lift = (Rect){left - 6, top - 3, maxf(44, right - left) + 12, y - top + 6};
  out.round = AZ_ROUND(12);
  out.high = under(b, (Rect){left, top, right - left, y - top}, left - PAD, most);
  if (lit) b->at[0].h = out.high - b->at[0].y + (l->tail ? 4 : 0);
  return out;
}

// A name between two lines from side to side.
static float divider(Make *b, const char *s, Role role, Role line, float part, float weight, float size, float above, float below, float gap) {
  float width = b->k.width;
  Bit *p = text(b, 0, above, s, (Style){size, weight, role, .lines = 1}, width - 80);
  float w = p->w, h = p->h, y = above + h / 2 - .5f;
  p->x = (width - w) / 2;
  float side = width / 2 - w / 2 - gap - MARGIN;
  put(b, P_BOX, line, MARGIN, y, side, 1)->part = part_of(part);
  put(b, P_BOX, line, width - MARGIN - side, y, side, 1)->part = part_of(part);
  return above + h + below;
}
static float between(Make *b) {
  const Line *l = b->l;
  const float width = b->k.width;
  const bool rows = b->k.rows;
  const Style notice = {.size = 12.5f, .weight = 400, .role = C_SUBTLE, .align = rows ? TEXT_LEFT : TEXT_CENTER};
  switch (l->kind) {
    case LINE_DAY: {
      int box = b->n;
      put(b, P_BOX, C_SUNKEN, 0, 18, 0, 0);
      Bit *p = text(b, 0, 0, l->text, (Style){12, 600, C_SUBTLE, .lines = 1}, width - 80);
      float w = p->w + 20, h = maxf(24, p->h + 8);
      p->x = (width - p->w) / 2, p->y = 18 + (h - p->h) / 2;
      b->at[box].x = (width - w) / 2, b->at[box].w = w, b->at[box].h = h;
      memset(b->at[box].round, 255, 4);
      return 18 + h + 6;
    }
    case LINE_NEW: return divider(b, "New", C_ACCENT, C_ACCENT, .5f, 600, 12.5f, 8, 8, 8);
    case LINE_REPLIES: return divider(b, !l->more ? "No replies yet" : l->more == 1 ? "1 reply" : say("%d replies", l->more), C_SUBTLE, C_LINE, 1, 600, 12, 14, 6, 10);
    case LINE_TYPING: {
      const Reader *who = l->typing;
      int faces = l->typing_count < 3 ? l->typing_count : 3;
      const char *a = l->typing_count > 0 ? (who[0].name ? who[0].name : who[0].who) : "Somebody", *c = l->typing_count > 1 ? (who[1].name ? who[1].name : who[1].who) : NULL;
      const char *s = l->typing_count > 2 ? "Several people are typing" : c ? say("%s and %s are typing", a, c) : say("%s is typing", a);
      float start = rows ? 16 + 9 : MARGIN + 5, wide = 20 + (faces > 1 ? faces - 1 : 0) * 14, x = maxf(rows ? ROWS_LEFT : MARGIN + FACE + 8 + PAD, start + wide + 8);
      Style t = notice;
      t.lines = 1, t.align = TEXT_LEFT;
      Bit *p = text(b, x, 0, s, t, width - x - 16);
      float h = maxf(20, p->h);
      p->y = 10 + (h - p->h) / 2;
      for (int i = 0; i < faces; i++) put(b, P_FACE, 0, start + i * 14, 10 + (h - 20) / 2, 20, 20)->n = (uint8_t)i;
      return h + 14;
    }
    case LINE_RUN: {
      float inset = rows ? ROWS_LEFT : 40, room = width - inset - (rows ? 16 : 40);
      Style t = notice;
      t.lines = 2;
      Bit *p = text(b, 0, 0, l->text, t, room - 16);
      float w = p->w, h = maxf(FINGER, p->h + 10), x = rows ? inset : (width - w - 14) / 2, y = 2 + h;
      p->x = x, p->y = 2 + (h - p->h) / 2;
      icon(b, l->each ? AZ_DOWN : AZ_RIGHT, x + w + 5, 2 + h / 2 - 4, 8, C_SUBTLE);
      for (int i = 0; l->each && i < l->each_count; i++) {
        p = text(b, 0, y, l->each[i], notice, room);
        p->x = rows ? inset : (width - p->w) / 2;
        y += p->h + 6;
      }
      hot(b, HIT_RUN, 0, 0, width, 2 + h);
      return y + 2;
    }
    case LINE_CALL: case LINE_NOTICE: default: {
      float in = l->kind == LINE_CALL ? 18 : 0;
      Bit *p = text(b, 0, 6, l->text, notice, width - (rows ? ROWS_LEFT + 16 : 80) - in);
      float w = p->w, h = p->h, x = rows ? ROWS_LEFT : (width - w - in) / 2;
      p->x = x + in;
      if (in > 0) icon(b, AZ_PHONE, x, 6 + (h - 12) / 2, 12, C_SUBTLE);
      return h + 12;
    }
  }
}

static void swap(uint8_t *a, uint8_t *b) { uint8_t c = *a; *a = *b, *b = c; }
static AzCorners turned(AzCorners c) { return (AzCorners){c.tr, c.tl, c.bl, c.br}; }

Bubble *bubble_new(const Line *l, BubbleLook k) {
  if (k.text <= 0) k.text = 1;
  Make b;
  b.l = l, b.m = l->item ? &l->item->m : NULL, b.k = k;
  b.mine = b.m && b.m->mine && !k.rows;
  b.n = 0, b.room = PARTS, b.at = b.first, b.own = NULL, b.said = -1;
  Laid laid = {};
  if (l->kind == LINE_MESSAGE && b.m) laid = k.rows ? rowed(&b) : bubbled(&b);
  else laid.high = between(&b);
  Bubble *out = aza_alloc(sizeof *out + (size_t)b.n * sizeof(Bit));
  *out = (Bubble){.holds = 1, .line = aza_snap_hold(l), .wide = k.width, .high = ceilf(laid.high), .lift = laid.lift, .round = laid.round, .count = (uint16_t)b.n, .lift_from = (uint16_t)laid.from, .lift_to = (uint16_t)laid.to,
                  .said = (int16_t)b.said, .rows = k.rows, .mine = b.mine, .you = l->for_you && !b.mine, .right = k.right};
  memcpy(out->parts, b.at, (size_t)b.n * sizeof(Bit));
  free(b.own);
  if (!k.right) return out;
  for (Bit *p = out->parts; p < out->parts + out->count; p++) {
    p->x = k.width - p->x - p->w;
    if (p->kind == P_ICON && p->n == AZ_RIGHT) p->n = AZ_LEFT;   // it points onwards
    if (p->kind == P_PILL) p->round[1] = (uint8_t)(p->w - p->round[1] - p->round[3]), p->round[2] = (uint8_t)maxf(p->w - p->round[2] - az_rich_size(p->words).x, 0);
    else swap(p->round, p->round + 1), swap(p->round + 2, p->round + 3);
  }
  out->lift.x = k.width - out->lift.x - out->lift.w;
  out->round = turned(out->round);
  return out;
}
Bubble *bubble_hold(Bubble *b) {
  b->holds++;
  return b;
}
void bubble_drop(Bubble *b) {
  if (!b || --b->holds) return;
  for (int i = 0; i < b->count; i++) az_rich_drop(b->parts[i].words);
  aza_snap_drop(b->line);
  free(b);
}
float bubble_high(const Bubble *b) { return b->high; }
size_t bubble_bytes(const Bubble *b) {
  size_t n = sizeof *b + b->count * sizeof(Bit);
  for (int i = 0; i < b->count; i++) n += b->parts[i].words ? az_rich_bytes(b->parts[i].words) : 0;
  return n;
}

// ---- about how high a page is, from what is known without reading it. Only where the list's thumb stands hangs on this.

void bubble_look_name(BubbleLook k, char out[32]) {
  snprintf(out, 32, "c%d %s%s %d %d", LAID, k.rows ? "rows" : "bubbles", k.right ? " right" : "", (int)lroundf(k.width), (int)lroundf((k.text > 0 ? k.text : 1) * 100));
}
static double lines_at(const double lines[8], double ems) {   // lines the words take where one holds so many ems: between two that are known, by how much wider they are
  static const double e[8] = {8, 12, 16, 24, 32, 48, 64, 96};
  if (ems <= e[0]) return lines[0] * e[0] / fmax(ems, 1);
  int k = 1;
  while (k < 8 && e[k] < ems) k++;
  if (k == 8) return lines[7];
  double t = (1 / ems - 1 / e[k]) / (1 / e[k - 1] - 1 / e[k]);
  return lines[k] + (lines[k - 1] - lines[k]) * t;
}
float bubble_guess(const PageTall *p, BubbleLook k, bool dm) {
  double t = k.text > 0 ? k.text : 1;
  if (!p->shaped) return (float)fmax(1, p->rows * 44 * t);
  enum { MESSAGES, GROUPS, NOTICES, DAYS, TEXTS, QUOTES, REACTIONS, PICTURES, TALL, CARDS, LINES };
  const double *s = p->shape;
  double line = 20 * t, em = 16.5 * t;
  double h = s[DAYS] * (24 + fmax(24, 14.5 * t + 8)) + s[NOTICES] * (15 * t + 12) + s[QUOTES] * (2.2 * 16 * t + 14) + s[REACTIONS] * (fmax(28, 15.5 * t + 10) - 2) + s[CARDS] * 58;
  h += s[TALL] / 64 * fmin(270, k.width - 130);
  if (k.rows) h += lines_at(s + LINES, fmax(80, fmin(k.width - ROWS_LEFT - 16, READS)) / em) * line + s[MESSAGES] * 3 + s[GROUPS] * (9 + 19 * t + 3);
  else h += lines_at(s + LINES, fmax(80, k.width - (dm ? 106 : 125)) / em) * line + s[TEXTS] * 16 + s[MESSAGES] * 2 + s[GROUPS] * (8 + (dm ? 0 : 1.5 + 7.5 * t));   // yours leave more room beside them than theirs do
  return (float)fmax(1, h);
}

// ---- drawing

static Rect rect_of(const Bit *p, float x, float y) { return (Rect){x + p->x, y + p->y, p->w, p->h}; }
static AzCorners round_of(const Bit *p) { return (AzCorners){p->round[0], p->round[1], p->round[2], p->round[3]}; }
static bool inside(Rect r, float x, float y) { return x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h; }

// How far a thing is pressed in. Several of a kind have one number, the row's: which it is, the finger says.
static Vec2 finger;
static float pressed(int what, int n, Rect r) { return n >= 0 && inside((Rect){r.x - 12, r.y - 12, r.w + 24, r.h + 24}, finger.x, finger.y) ? az_press(what, n) : 0; }

static const Message *photo_of(const Bubble *b, int i) {
  const Line *l = b->line;
  return l->photo_count > 1 && i < l->photo_count ? &l->photos[i]->m : &l->item->m;
}
// What is shown of it. A video without a still has none to fetch: the film is, once it is played. What moves is itself.
static const Media *shown_of(const Message *m) { return is_video(m) ? &m->thumb : m->media.moves || !m->thumb.source ? &m->media : &m->thumb; }
static void draw_photo(const Bubble *b, const Bit *p, Rect r, float alpha, int n) {
  const Message *m = photo_of(b, p->n);
  bool video = is_video(m), sticker = m->said == SAID_STICKER;
  const Media *still = shown_of(m);
  const char *small = m->thumb.source ? m->thumb.source : video ? NULL : m->media.source, *blur = m->thumb.blur ? m->thumb.blur : m->media.blur;
  AzPhoto how = {.round = round_of(p), .fit = sticker ? AZ_FITS : AZ_FILLS, .alpha = alpha, .blur = blur, .ground = sticker ? (Color){} : theme.raised, .small = small && !sticker ? say("still:%s", small) : NULL};
  if (viewer_out(m)) return az_fill_corners(r, how.round, sticker ? (Color){} : fade(theme.raised, alpha));   // it is over the whole screen, or on its way
  if (still->source) az_photo(say(still->moves && !video ? "whole:%s" : "media:%s", still->source), r, &how);
  else if (small || blur) az_photo(small ? say("still:%s", small) : "none", r, &how);
  else az_fill_corners(r, how.round, fade(theme.raised, alpha));
  if (sticker) return;
  float in = pressed(HIT_MEDIA, n, r), x = r.x + r.w / 2, y = r.y + r.h / 2;
  if (in > 0) az_fill_corners(r, how.round, fade(theme.dark ? theme.fg : theme.main, .16f * in * alpha));
  if (uploads(m)) kit_ring(x, y, 44, (float)m->gone, alpha);
  else if (video) kit_play(x, y, b->line->photo_count > 1 ? 40 : 52, alpha);
  if (n < 0) return;
  int all = b->line->photo_count;
  az_hot(r, HIT_MEDIA, n, all > 1 ? say("Open %s %d of %d", video ? "video" : "photo", p->n + 1, all) : video ? "Open the video" : "Open the photo");
}

static void draw_voice(const Bubble *b, const Bit *p, Rect r, float alpha, int n) {
  const Message *m = &b->line->item->m;
  VoiceNow v = voice_now();
  bool on = v.source && m->media.source && !strcmp(v.source, m->media.source);
  double length = on && v.length > 0 ? v.length : (double)m->lasts / 1000, part = on && length > 0 ? clampf((float)(v.at / length), 0, 1) : 0;
  Color ink = fade(color(b, C_INK, 255), alpha), faint = fade(ink, .3f);
  float side = maxf(44, sized(m->lasts >= 3600000 ? 52 : 38)), y = r.y + r.h / 2;
  Rect disc = b->right ? (Rect){r.x + r.w - 36, y - 18, 36, 36} : (Rect){r.x, y - 18, 36, 36};
  Rect wave = b->right ? (Rect){r.x + side, y - 13, r.w - 46 - side, 26} : (Rect){r.x + 46, y - 13, r.w - 46 - side, 26};
  float mid = b->right ? r.x + (side - 8) / 2 : r.x + r.w - (side - 8) / 2, in = pressed(HIT_VOICE, n, disc);
  if (uploads(m)) kit_ring(disc.x + 18, y, 36, (float)m->gone, alpha);
  else {
    az_fill(disc, 18, fade(ink, .1f + .12f * in));
    az_icon(on && v.playing ? AZ_PAUSE : AZ_PLAY, disc.x + 18, y, 16 * (1 - .08f * in), ink);
  }
  if (m->wave && m->wave_count > 0) {
    int bars = (int)((wave.w + 2) / 4);
    bars = bars < 1 ? 1 : bars;
    for (int i = 0; i < bars; i++) {                          // the loudest of what a bar stands for
      int from = (int)((int64_t)i * m->wave_count / bars), to = (int)((int64_t)(i + 1) * m->wave_count / bars), most = 0;
      for (int k = from; k <= from || k < to; k++) most = m->wave[k] > most ? m->wave[k] : most;
      float h = maxf(2.5f, most / 255.f * wave.h), done = clampf((float)part * bars - i, 0, 1);
      az_fill((Rect){wave.x + i * 4, y - h / 2, 2.5f, h}, 1.25f, fade(ink, mixf(.3f, 1, done)));
    }
  } else {
    az_fill((Rect){wave.x, y - 1.5f, wave.w, 3}, 1.5f, faint);
    if (part > 0) az_fill((Rect){wave.x, y - 1.5f, maxf((float)part * wave.w, 3), 3}, 1.5f, ink);
  }
  if (on) az_fill((Rect){wave.x + (float)part * wave.w - 4, y - 4, 8, 8}, 4, m->wave && m->wave_count > 0 ? (Color){} : ink);
  char s[32];
  az_copy_text(s, sizeof s, lasts_of((int64_t)((on ? v.at : length) * 1000)));
  TextStyle t = {.size = sized(12), .weight = 500, .color = fade(ink, .8f), .flags = TEXT_CENTER | TEXT_DIGITS};
  if (!on) az_text(mid, y + t.size * .36f, s, t);
  else {
    float press = pressed(HIT_SPEED, n, (Rect){mid - 22, y - 22, 44, 44});
    az_text(mid, y - 6, s, t);
    Rect pill = {mid - sized(17), y - 1, sized(34), sized(18)};
    az_fill(pill, pill.h / 2, fade(ink, .14f + .12f * press));
    t.weight = 600;
    az_text(mid, pill.y + pill.h / 2 + t.size * .36f, v.speed > 1.9f ? "2\u00d7" : v.speed > 1.4f ? "1.5\u00d7" : "1\u00d7", t);
    if (v.playing) az_wake_in(1 / 16.f);
  }
}

static void draw_face(const Bubble *b, const Bit *p, Rect r, float alpha, int n) {
  const Line *l = b->line;
  const char *face, *name, *who;
  if (p->n == FACE_SENDER) face = l->item->m.face, name = l->item->m.name, who = l->item->m.who, alpha *= 1 - .3f * pressed(HIT_FACE, n, r);
  else {
    const Reader *one = p->n == FACE_THREAD ? &l->item->m.thread_who : l->kind == LINE_TYPING ? l->typing + p->n : l->item->m.readers + p->n;
    face = one->face, name = one->name, who = one->who;
  }
  if (l->kind == LINE_TYPING && p->n) az_fill((Rect){r.x - 1.5f, r.y - 1.5f, r.w + 3, r.h + 3}, r.w, fade(theme.main, alpha));   // they lie over each other, and are seen through
  avatar(r, face, name && *name ? name : who, who, alpha);
}

static void draw_pill(const Bubble *b, const Bit *p, Rect r, float alpha, int n) {
  const Reaction *e = b->line->item->m.reactions + p->n;
  Rect touch = {r.x, r.y - 4, r.w, maxf(r.h + 8, FINGER)};
  float in = pressed(HIT_REACTION, n, r), by = 1 - .06f * in;
  Rect at = {r.x + r.w * (1 - by) / 2, r.y + r.h * (1 - by) / 2, r.w * by, r.h * by};
  az_fill(at, at.h / 2, fade(e->mine ? mixed.pill : theme.main, alpha));
  az_stroke(at, at.h / 2, 1, fade(e->mine ? fade(theme.accent, .5f) : theme.line_strong, alpha));
  Vec2 size = az_rich_size(p->words);
  AzInk ink = {.ink = color(b, p->role, 255)};
  az_rich_draw(p->words, r.x + p->round[2], r.y + (r.h - size.y) / 2, &ink, alpha);
  if (!p->round[0]) kit_emoji(e->key, r.x + p->round[1] + p->round[3] / 2.f, r.y + r.h / 2, p->round[3], alpha);
  if (n >= 0) az_hot(touch, HIT_REACTION, n, say("%s %d%s", !strncmp(e->key, "mxc://", 6) ? "Custom emoji" : e->key, e->count, e->mine ? ", including you" : ""));
}

static const char *hot_name(const Bubble *b, int what) {
  const Line *l = b->line;
  const Message *m = l->item ? &l->item->m : NULL;
  switch (what) {
    case HIT_QUOTE: return "Show the message this replies to";
    case HIT_FILE: return say("Open %s", m->file && *m->file ? m->file : "the file");
    case HIT_CARD: return say("Open %s", l->link->title && *l->link->title ? l->link->title : l->link->site && *l->link->site ? l->link->site : "the link");
    case HIT_THREAD: return m->thread_count == 1 ? "1 reply, open the thread" : say("%d replies, open the thread", m->thread_count);
    case HIT_RETRY: return "Not sent. Try again";
    case HIT_READERS: return say("Seen by %d", l->seen > m->reader_count ? l->seen : m->reader_count);
    case HIT_RUN: return say("%s, %s", l->text ? l->text : "", l->each ? "hide them" : "list each one");
    case HIT_FACE: return say("%s, profile", name_of(m));
    case HIT_VOICE: {
      VoiceNow v = voice_now();
      return v.playing && v.source && m->media.source && !strcmp(v.source, m->media.source) ? "Pause" : "Play the voice message";
    }
    case HIT_WAVE: return "Where in it";
    case HIT_SPEED: return "Speed";
    case HIT_ALL: return "Show all of the message";
    default: return "";
  }
}

static void draw_parts(const Bubble *b, int from, int to, float x, float y, float alpha, int n) {
  mixes();
  AzInk ink = ink_of(b->mine);
  if (b->rows) ink.ink = ink.code = theme.fg, ink.code_ground = shade(theme.fg, .12f);
  if (b->you && theme.dark) ink.name = mixed.name;
  for (const Bit *p = b->parts + from; p < b->parts + to; p++) {
    Rect r = rect_of(p, x, y);
    switch ((Kind)p->kind) {
      case P_WORDS: {
        AzInk own = ink;
        if (p->role != C_INK || p->part != 255) own.ink = own.link = color(b, p->role, p->part);
        az_rich_draw(p->words, r.x, r.y, &own, alpha);
        if (n >= 0 && p - b->parts == b->said) {
          int all, was;
          az_hots(&was);
          az_rich_hots(p->words, r.x, r.y, HIT_LINK);
          AzHot *h = (AzHot *)az_hots(&all);                  // they are numbered as they come; a touch asks for the row, and then for what was there (bubble_part)
          for (int i = was; i < all; i++) h[i].n = n;
        }
        break;
      }
      case P_BOX:
        if (p->round[0] == 255) az_fill(r, r.h / 2, fade(color(b, p->role, p->part), alpha));
        else az_fill_corners(r, round_of(p), fade(color(b, p->role, p->part), alpha));
        break;
      case P_ICON: az_icon((AzIcon)p->n, r.x + r.w / 2, r.y + r.h / 2, r.h * .92f, fade(color(b, p->role, p->part), alpha)); break;
      case P_FACE: draw_face(b, p, r, alpha, n); break;
      case P_PHOTO: draw_photo(b, p, r, alpha, n); break;
      case P_STILL:
        az_photo(say("still:%s", b->line->item->m.reply->still), r, &(AzPhoto){.round = round_of(p), .alpha = alpha, .ground = shade(color(b, C_INK, 255), .1f)});
        break;
      case P_CARD: {
        const LinkInfo *l = b->line->link;
        az_fill_corners(r, round_of(p), fade(color(b, p->role, p->part), alpha));
        if (p->n) {
          bool only = p->h <= p->n + 1;
          az_photo(say("face:%s", l->image), (Rect){r.x, r.y, r.w, p->n}, &(AzPhoto){.round = {12, 12, only ? 12 : 0, only ? 12 : 0}, .alpha = alpha, .ground = shade(color(b, C_INK, 255), .08f)});
        }
        break;
      }
      case P_PILL: draw_pill(b, p, r, alpha, n); break;
      case P_VOICE: draw_voice(b, p, r, alpha, n); break;
      case P_RING: kit_ring(r.x + r.w / 2, r.y + r.h / 2, r.w, (float)b->line->item->m.gone, alpha); break;
      case P_HOT: {
        int what = HIT_ROW + p->n;
        if (n < 0) break;
        if (what == HIT_SPEED) {                              // there is one while it is heard
          VoiceNow v = voice_now();
          const char *own = b->line->item->m.media.source;
          if (!v.source || !own || strcmp(v.source, own)) break;
        }
        float in = what == HIT_FACE || what == HIT_VOICE || what == HIT_WAVE || what == HIT_SPEED ? 0 : pressed(what, n, r);
        if (in > 0) {                                         // it answers the finger: a breath of ink over it
          Rect lit = what == HIT_CARD ? r : (Rect){r.x - 6, r.y - 2, r.w + 12, r.h + 4};
          Color c = what == HIT_QUOTE || what == HIT_CARD || what == HIT_FILE ? color(b, C_INK, 255) : theme.fg;
          az_fill_corners(lit, AZ_ROUND(12), fade(c, .08f * in * alpha));
        }
        az_hot(r, what, n, hot_name(b, what));
        break;
      }
    }
  }
}
void bubble_draw(const Bubble *b, float x, float y, float alpha, int n) {
  if (alpha <= 0) return;
  Vec2 at;
  if (az_finger(&at)) finger = at;
  if (n >= 0) az_hot((Rect){x, y, b->wide, b->high}, HIT_ROW, n, b->line->kind == LINE_RUN ? NULL : bubble_spoken(b));
  draw_parts(b, 0, b->count, x, y, alpha, n);
}

void bubble_soon(const Bubble *b) {
  for (const Bit *p = b->parts; p < b->parts + b->count; p++) {
    if (p->words) az_rich_soon(p->words);
    if (p->kind == P_PHOTO && shown_of(photo_of(b, p->n))->source) az_photo_soon(say("media:%s", shown_of(photo_of(b, p->n))->source), p->w, p->h);
    else if (p->kind == P_CARD && p->n) az_photo_soon(say("face:%s", b->line->link->image), p->w, p->n);
  }
}

// ---- what is asked of it

int bubble_part(const Bubble *b, int what, float x, float y) {
  int kind = what == HIT_MEDIA ? P_PHOTO : what == HIT_REACTION ? P_PILL : -1, best = -1;
  if (what == HIT_LINK && b->said >= 0) {
    const Bit *p = b->parts + b->said;
    return az_rich_link_at(p->words, x - p->x, y - p->y);
  }
  float near = 24;                                            // a touch counts a little beside it too, as az_hot_at has it
  for (const Bit *p = b->parts; p < b->parts + b->count; p++) {
    if (what == HIT_WAVE && p->kind == P_HOT && p->n == HIT_WAVE - HIT_ROW) return (int)lroundf(clampf((x - p->x) / maxf(p->w, 1), 0, 1) * 1000);
    if ((int)p->kind != kind) continue;
    float dx = maxf(maxf(p->x - x, x - p->x - p->w), 0), dy = maxf(maxf(p->y - y, y - p->y - p->h), 0), d = maxf(dx, dy);
    if (d < near) near = d, best = p->n;
  }
  return best;
}
Rect bubble_lift(const Bubble *b, AzCorners *round) {
  if (round) *round = b->round;
  return b->lift;
}
void bubble_draw_lifted(const Bubble *b, Rect r, float alpha) {
  Rect l = b->lift;
  if (l.w <= 0 || l.h <= 0 || r.w <= 0) return;
  if (fabsf(r.w - l.w) < .01f && r.h >= l.h - .01f) return draw_parts(b, b->lift_from, b->lift_to, r.x - l.x, r.y - l.y, alpha, -1);
  float by = r.w / l.w;                                       // larger or smaller, and no more of it than there is room for
  int card = az_card_begin();
  draw_parts(b, b->lift_from, b->lift_to, -l.x, -l.y, alpha, -1);
  az_card_end(card, r, r.h < l.h * by - .5f ? 12 : 0, by, (Vec2){r.x, r.y});
}
Rect bubble_photo(const Bubble *b, int i, AzCorners *round) {
  for (const Bit *p = b->parts; p < b->parts + b->count; p++)
    if (p->kind == P_PHOTO && p->n == i) {
      if (round) *round = round_of(p);
      return rect_of(p, 0, 0);
    }
  if (round) *round = b->round;
  return b->lift;
}
AzRich *bubble_words(const Bubble *b, Vec2 *at) {
  if (b->said < 0) return NULL;
  if (at) *at = (Vec2){b->parts[b->said].x, b->parts[b->said].y};
  return b->parts[b->said].words;
}
const char *bubble_link(const Bubble *b, int part) {
  if (b->said < 0 || part < 0) return NULL;
  AzRich *words = b->parts[b->said].words;
  const char *to = az_rich_link(words, part);
  if (!to) az_rich_show(words, part), az_wake();              // what was touched is a cover: off with it
  return to;
}

// Who, what, when and where it stands, for a screen reader.
const char *bubble_spoken(const Bubble *b) {
  const Line *l = b->line;
  if (l->kind == LINE_NEW) return "New messages";
  if (l->kind == LINE_REPLIES) return !l->more ? "No replies yet" : l->more == 1 ? "1 reply" : say("%d replies", l->more);
  if (l->kind == LINE_RUN) return say("%s, %s", l->text ? l->text : "", l->each ? "expanded" : "collapsed");
  if (l->kind != LINE_MESSAGE || !l->item) {
    if (l->kind != LINE_TYPING) return l->text ? l->text : "";
    const char *a = l->typing_count > 0 ? (l->typing[0].name ? l->typing[0].name : l->typing[0].who) : "Somebody";
    return l->typing_count > 2 ? "Several people are typing" : l->typing_count == 2 ? say("%s and %s are typing", a, l->typing[1].name ? l->typing[1].name : l->typing[1].who) : say("%s is typing", a);
  }
  const Message *m = &l->item->m;
  char line[2048], more[256];
  const char *what, *colon = m->text && *m->text ? ": " : "", *words = m->text ? m->text : "";
  if (is_picture(m) && l->photo_count > 1) what = say("%d photos%s%s", l->photo_count, colon, words);
  else if (is_picture(m)) what = say("%s%s%s", is_video(m) ? "Video" : "Photo", colon, words);
  else if (m->said == SAID_STICKER) what = say("Sticker%s%s", colon, words);
  else if (m->said == SAID_TEXT) what = words;
  else if (m->said == SAID_VOICE) what = say("Voice message, %s%s%s", lasts_of(m->lasts), colon, words);
  else what = message_words(m, line, sizeof line);
  int n = snprintf(more, sizeof more, "%s%s%s%s", time_of(m->at), m->edited ? ", edited" : "", l->pinned ? ", pinned" : "", l->for_you ? ", mentions you" : "");
  if (m->mine && n > 0 && n < (int)sizeof more) {
    const char *state = m->failed ? "not sent" : m->sending ? "sending" : l->seen > 0 ? NULL : "sent";
    if (state) snprintf(more + n, sizeof more - (size_t)n, ", %s", state);
    else snprintf(more + n, sizeof more - (size_t)n, ", seen by %d", l->seen);
  }
  return say("%s: %s, %s", m->mine ? "You" : name_of(m), what ? what : "", more);
}
