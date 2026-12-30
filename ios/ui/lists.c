// What a conversation opens in a sheet: who has read a message, who reacted, what is pinned, and a calendar of its days.
#define Rect AppleRect                                         // Apple has one of its own
#include <CoreFoundation/CoreFoundation.h>
#undef Rect
#include "talk_page.h"
#include "sheet.h"
#include <stdlib.h>
#include <time.h>

static const float FACE = 36, PERSON = 56, NAMES = 16 + 36 + 12;   // names: from a card's edge

// ==== people =======================================================================================

typedef struct {
  char *title, *key;                                          // key: of the reaction they gave
  struct { char *id, *name, *face; int64_t at; } *who;
  int count;
  AzScroll scroll;
} People;
static float line_high(void) { return maxf(PERSON, sized(17) * 1.3f + 30); }
static float people_high(void *of, float w) { return SHEET_HEAD + ((People *)of)->count * line_high() + 24; }
static void people_draw(void *of, float w, float h, Rect safe) {
  People *p = of;
  float top = SHEET_HEAD, bottom = h - safe.y - safe.h, row = line_high(), y = top - p->scroll.at, x = MARGIN, wide = w - 2 * MARGIN;
  sheet_begin(w, h);
  az_fill((Rect){x, y, wide, p->count * row}, CORNER, sheet_card());
  for (int i = 0; i < p->count; i++, y += row) {
    if (y + row < 0 || y > h) continue;
    const typeof(*p->who) *q = p->who + i;
    const char *when = !q->at ? "" : same_day(q->at, aza_now_ms()) ? time_of(q->at) : say("%s %s", list_time(q->at), time_of(q->at));
    TextStyle small = {.size = sized(17), .weight = 400, .color = theme.subtle, .flags = TEXT_RIGHT | TEXT_DIGITS};
    float lit = az_press(HIT_CARD_OF, 1 << 16 | i), mid = y + row / 2;
    if (lit > 0) az_fill((Rect){x + 4, y + 3, wide - 8, row - 6}, CORNER - 4, fade(theme.fg, .08f * lit));
    float taken = *when ? az_text(x + wide - 16, mid + small.size * .355f, when, small) + 12 : 0;
    avatar((Rect){x + 16, mid - FACE / 2, FACE, FACE}, q->face, q->name, q->id, 1);
    kit_text(x + NAMES, mid + sized(17) * .355f, q->name, 17, 400, theme.fg, wide - NAMES - 16 - taken);
    if (i < p->count - 1) az_fill((Rect){x + NAMES, y + row - .5f, wide - NAMES - 16, .5f}, 0, theme.line);
    az_hot((Rect){x, y, wide, row}, HIT_CARD_OF, 1 << 16 | i, *when ? say("%s, %s", q->name, when) : q->name);
  }
  az_scroll_area(&p->scroll, (Rect){0, top, w, h - top}, p->count * row + 24 + bottom - (h - top));
  sheet_bar(w, p->title, 1, 0, p->scroll.at, HIT_CLOSES);
  if (p->key) kit_emoji(p->key, w - MARGIN - 22, SHEET_PAD + 22, 32, 1);
}
static People *shown_people;
static void people_gone(void *of) {
  People *p = of;
  if (shown_people == p) shown_people = NULL;
  az_scroll_forget(p, sizeof *p);
  for (int i = 0; i < p->count; i++) free(p->who[i].id), free(p->who[i].name), free(p->who[i].face);
  free(p->who), free(p->title), free(p->key), free(p);
}
static char *copy(const char *s) { return s ? strdup(s) : NULL; }
static void open_people(People *p, const char *name) {
  shown_people = p;
  az_sheet_open((AzSheetPage){.name = name, .draw = people_draw, .high = people_high, .gone = people_gone, .half = true, .of = p});
}
void open_seen(const char *title, const Reader *who, int n) {
  People *p = calloc(1, sizeof *p);
  p->title = copy(title);
  p->who = calloc((size_t)n + 1, sizeof *p->who);
  for (int i = 0; i < n; i++) p->who[p->count++] = (typeof(*p->who)){copy(who[i].who), copy(who[i].name ? who[i].name : short_name(who[i].who)), copy(who[i].face), who[i].at};
  open_people(p, title);
}
void open_readers(const Reader *who, int n) { open_seen(n == 1 ? "Seen by 1" : say("Seen by %d", n), who, n); }

// Their names and faces come from the chat's members; until those are here, from their addresses.
typedef struct { People *p; } Asked;
static void got_members(void *of, const char *problem, const Member *m, int n) {
  People *p = ((Asked *)of)->p;
  free(of);
  if (problem || p != shown_people) return;
  for (int i = 0; i < p->count; i++)
    for (int k = 0; k < n; k++) {
      if (strcmp(m[k].id, p->who[i].id)) continue;
      if (strcmp(p->who[i].name, "You") && m[k].name) free(p->who[i].name), p->who[i].name = copy(m[k].name);
      free(p->who[i].face), p->who[i].face = copy(m[k].face);
      break;
    }
  az_wake();
}
void open_reactors(const char *room, const Reaction *r) {
  People *p = calloc(1, sizeof *p);
  p->key = copy(r->key);
  p->title = copy(r->count == 1 ? "1 reaction" : say("%d reactions", r->count));
  p->who = calloc((size_t)r->count + 1, sizeof *p->who);
  for (int i = 0; i < r->count && r->who && r->who[i]; i++) {
    bool me = you()->id && !strcmp(r->who[i], you()->id);
    p->who[p->count++] = (typeof(*p->who)){copy(r->who[i]), copy(me ? "You" : short_name(r->who[i])), NULL, 0};
  }
  open_people(p, "Who reacted");
  Asked *a = malloc(sizeof *a);
  a->p = p;
  members(room, got_members, a);
}

// ==== what is pinned ===============================================================================

typedef struct { const Item *item; AzRich *words; float wide, text, high, picture; } Card;
typedef struct {
  Talk *talk;
  char *room;
  Card *cards;
  int count;
  uint64_t turn;
  float wide, text;
  AzScroll scroll;
} Pins;
static Pins *pins;
static const float PAD = 16, SIDE = 36 + 12, BETWEEN = 12;

static float card_words(const Card *c) { return c->words ? az_rich_size(c->words).y : 0; }
static bool is_picture(const Message *m) { return m->said == SAID_IMAGE || m->said == SAID_VIDEO; }
static bool is_file(const Message *m) { return m->said == SAID_FILE || m->said == SAID_AUDIO || m->said == SAID_VOICE; }
static void lay_card(Card *c, float w) {                      // a message as itself: its words styled as in the chat, a photo across the card, a file with its sign
  const Message *m = &c->item->m;
  float room = w - 2 * MARGIN - 2 * PAD - SIDE;
  bool plain = m->said == SAID_TEXT || m->said == SAID_QUIET || m->said == SAID_EMOTE;
  char line[512];
  const char *text = m->text, *html = m->html;
  if (!plain && !is_picture(m) && !is_file(m)) text = m->said == SAID_LOCATION && m->text && *m->text ? m->text : message_words(m, line, sizeof line), html = NULL;
  if (m->said == SAID_STICKER) text = NULL;
  c->words = text && *text ? rich_of(text, html, m->said == SAID_EMOTE ? say("* %s ", m->name) : NULL, (AzSet){.size = sized(15), .weight = 400, .lines = plain ? 6 : 3, .width = room}) : NULL;
  float y = PAD + sized(15) * 1.25f + 3;
  if (is_picture(m)) {                                        // its own shape, but never taller than 3:2: this is for looking through
    float pw = m->media.w ? m->media.w : m->thumb.w ? m->thumb.w : 4, ph = m->media.h ? m->media.h : m->thumb.h ? m->thumb.h : 3;
    c->picture = room / clampf(pw / maxf(ph, 1), 1.5f, 2.2f);
    y += 4 + c->picture + (c->words ? 8 : 0);
  }
  if (m->said == SAID_STICKER) y += 4 + (c->picture = 120);
  if (is_file(m)) y += maxf(40, sized(15) + sized(13) + 12) + (c->words ? 6 : 0);
  if (m->said == SAID_POLL) y += sized(13) * 1.3f + 2;
  c->high = maxf(y + card_words(c) + PAD, 36 + 2 * PAD);
}
static void drop_cards(Pins *p) {
  for (int i = 0; i < p->count; i++) az_rich_drop(p->cards[i].words), aza_snap_drop(p->cards[i].item);
  free(p->cards);
  p->cards = NULL, p->count = 0;
}
static void lay_pins(Pins *p, float w) {
  if (p->turn == talk_turn(p->talk) + 1 && p->wide == w && p->text == text_scale) return;
  p->turn = talk_turn(p->talk) + 1, p->wide = w, p->text = text_scale;
  drop_cards(p);
  int n;
  const Item *const *items = talk_items(p->talk, &n);
  p->cards = calloc((size_t)n + 1, sizeof *p->cards);
  for (int i = n; i--;) {                                     // newest first
    if (items[i]->kind != ITEM_MESSAGE || !items[i]->m.event) continue;
    Card *c = p->cards + p->count++;
    c->item = aza_snap_hold(items[i]);
    lay_card(c, w);
  }
}
static void draw_card(const Card *c, int i, float y, float w) {
  const Message *m = &c->item->m;
  float in = az_sprung(HIT_CARD_OF, i), x = MARGIN + PAD + SIDE, right = w - MARGIN - PAD, at = y + PAD;
  int card = in > .001f ? az_card_begin() : -1;
  az_fill((Rect){MARGIN, y, w - 2 * MARGIN, c->high}, CORNER, sheet_card());
  avatar((Rect){MARGIN + PAD, at, 36, 36}, m->face, m->name, m->who, 1);
  float base = at + sized(15) * .95f, wide = az_text(right, base, list_time(c->item->at), (TextStyle){.size = sized(13), .weight = 400, .color = theme.subtle, .flags = TEXT_RIGHT | TEXT_DIGITS});
  kit_text(x, base, m->name, 15, 600, theme.fg, right - x - wide - 8);
  at += sized(15) * 1.25f + 3;
  if (is_picture(m)) {
    Rect r = {x, at + 4, right - x, c->picture};
    const Media *still = m->thumb.source ? &m->thumb : m->said == SAID_VIDEO ? NULL : &m->media;
    if (still && still->source) az_photo(say("media:%s", still->source), r, &(AzPhoto){.round = AZ_ROUND(12), .alpha = 1, .blur = still->blur, .ground = theme.raised});
    else az_fill(r, 12, theme.raised), az_icon(AZ_FILM, r.x + r.w / 2, r.y + r.h / 2, 22, theme.subtle);
    if (m->said == SAID_VIDEO) kit_play(r.x + r.w / 2, r.y + r.h / 2, 44, 1);
    at += 4 + c->picture + 8;
  } else if (m->said == SAID_STICKER) {
    if (m->media.source) az_photo(say("media:%s", m->media.source), (Rect){x, at + 4, 120, 120}, &(AzPhoto){.fit = AZ_FITS, .alpha = 1});
  } else if (is_file(m)) {
    bool voice = m->said == SAID_VOICE;
    float high = maxf(40, sized(15) + sized(13) + 12), mid = at + high / 2;
    const char *detail = voice && m->lasts ? lasts_of(m->lasts) : m->said == SAID_FILE && m->bytes ? size_of(m->bytes) : NULL;
    az_fill((Rect){x, mid - 18, 36, 36}, 18, fade(theme.fg, .08f));
    az_icon(m->said == SAID_FILE ? file_icon(m->file) : AZ_AUDIO_LINES, x + 18, mid, 17, theme.fg);
    kit_text(x + 46, detail ? mid - 2 : mid + sized(15) * .355f, voice ? "Voice message" : m->file, 15, 500, theme.fg, right - x - 46);
    if (detail) kit_text(x + 46, mid + sized(13) + 2, detail, 13, 400, theme.subtle, right - x - 46);
    at += high + 6;
  }
  if (c->words) {
    AzInk ink = ink_of(false);
    ink.ink = theme.fg;
    az_rich_draw(c->words, x, at, &ink, 1);
    at += card_words(c);
  }
  if (m->said == SAID_POLL) kit_text(x, at + sized(13) + 2, m->answer_count == 1 ? "1 answer" : say("%d answers", m->answer_count), 13, 400, theme.subtle, right - x);
  char line[256];
  az_hot((Rect){MARGIN, y, w - 2 * MARGIN, c->high}, HIT_CARD_OF, i, say("%s: %s", m->name, message_words(m, line, sizeof line)));
  if (card < 0) return;
  float k = 1 - .03f * in, mx = w / 2, my = y + c->high / 2;
  az_card_end(card, (Rect){0, y - 8, w, c->high + 16}, 0, k, (Vec2){mx * (1 - k), my * (1 - k)});
}
static float pins_high(void *of, float w) {
  Pins *p = of;
  lay_pins(p, w);
  float high = SHEET_HEAD + 24;
  for (int i = 0; i < p->count; i++) high += p->cards[i].high + BETWEEN;
  return maxf(high, 320);
}
static void pins_draw(void *of, float w, float h, Rect safe) {
  Pins *p = of;
  lay_pins(p, w);
  float all = 0, bottom = h - safe.y - safe.h, y = SHEET_HEAD - p->scroll.at;
  sheet_begin(w, h);
  for (int i = 0; i < p->count; i++) {
    if (y + p->cards[i].high > 0 && y < h) draw_card(p->cards + i, i, y, w);
    y += p->cards[i].high + BETWEEN, all += p->cards[i].high + BETWEEN;
  }
  if (!p->count && talk_ready(p->talk)) kit_empty(w, SHEET_HEAD + 40, AZ_PIN, "Nothing pinned", NULL);
  az_scroll_area(&p->scroll, (Rect){0, SHEET_HEAD, w, h - SHEET_HEAD}, all + 24 + bottom - (h - SHEET_HEAD));
  sheet_bar(w, p->count > 1 ? say("%d pinned messages", p->count) : "Pinned message", 1, 0, p->scroll.at, HIT_CLOSES);
}
static void pins_gone(void *of) {
  Pins *p = of;
  if (pins == p) pins = NULL;
  az_scroll_forget(p, sizeof *p);
  drop_cards(p);
  talk_close(p->talk);
  free(p->room), free(p);
}
void open_pinned(const char *id) {
  Pins *p = calloc(1, sizeof *p);
  p->room = strdup(id);
  p->talk = talk_open(id, TALK_PINNED, NULL);
  pins = p;
  az_sheet_open((AzSheetPage){.name = "Pinned messages", .draw = pins_draw, .high = pins_high, .gone = pins_gone, .half = true, .of = p});
}

static const Item *about;                                     // the card that is held
static AzChoice of_card(int i) { return i ? (AzChoice){.icon = AZ_PIN_OFF, .title = "Unpin"} : (AzChoice){.icon = AZ_MESSAGE_SQUARE_TEXT, .title = "Show in chat"}; }
static void goes_there(Pins *p, const Item *i) {
  char *id = strdup(p->room), *event = strdup(i->m.event);
  az_sheet_close();
  go_chat(id, event);
  free(id), free(event);
}
static void did_card(int i) {
  if (!pins || !about) return;
  if (i) talk_pin(pins->talk, about, false); else goes_there(pins, about);
}

// ==== days =========================================================================================

typedef struct { int year, month, first, days; int64_t at; uint32_t has; bool known; float y, high; } Month;   // first: the column its first day stands in
typedef struct {
  char *room;
  Talk *talk;
  uint64_t turn;
  Month *months;
  int count;
  int64_t on;
  float cell, tall;
  bool placed;
  AzScroll scroll;
  char letters[7][16];
  void (*went)(void *of, int64_t day);
  void *of;
} Days;
static Days *days;
static const float NAMED = 48;                                // a month's name, and the days' letters over all of them
static const float LETTERS = SHEET_HEAD + 28;

static int64_t ms_of(int year, int month, int day) {
  struct tm t = {.tm_year = year - 1900, .tm_mon = month, .tm_mday = day, .tm_isdst = -1};
  return (int64_t)mktime(&t) * 1000;
}
static struct tm local(int64_t ms) {
  time_t s = (time_t)(ms / 1000);
  struct tm t;
  localtime_r(&s, &t);
  return t;
}
static int week_starts(char letters[7][16]) {                 // 0 is Sunday; the phone's own, and its letters for them
  CFLocaleRef here = CFLocaleCopyCurrent();
  CFCalendarRef c = CFCalendarCopyCurrent();
  int first = (int)CFCalendarGetFirstWeekday(c) - 1;
  CFDateFormatterRef f = CFDateFormatterCreate(NULL, here, kCFDateFormatterNoStyle, kCFDateFormatterNoStyle);
  CFArrayRef all = CFDateFormatterCopyProperty(f, kCFDateFormatterVeryShortStandaloneWeekdaySymbols);
  for (int i = 0; i < 7; i++)
    if (!all || !CFStringGetCString(CFArrayGetValueAtIndex(all, (first + i) % 7), letters[i], 16, kCFStringEncodingUTF8)) letters[i][0] = 0;
  if (all) CFRelease(all);
  CFRelease(f), CFRelease(c), CFRelease(here);
  return first;
}
static void lay_days(Days *d, float w) {
  int pages = talk_pages(d->talk);
  int64_t first = pages ? talk_page_time(d->talk, talk_page(d->talk, 0)) : 0, now = aza_now_ms();
  int live;
  const Item *const *items = talk_items(d->talk, &live);
  for (int i = 0; i < live; i++)
    if (items[i]->at > 0 && (first <= 0 || items[i]->at < first)) first = items[i]->at;
  if (first <= 0 || first > now) first = now;
  struct tm from = local(first), to = local(now);
  int start = week_starts(d->letters), n = (to.tm_year - from.tm_year) * 12 + to.tm_mon - from.tm_mon + 1;
  free(d->months);
  d->months = calloc((size_t)n, sizeof *d->months);
  d->count = n;
  d->cell = maxf(44, (w - 2 * MARGIN) / 7);
  float y = 0, row = maxf(48, sized(16) + 28);
  for (int i = 0; i < n; i++) {
    Month *m = d->months + i;
    m->year = from.tm_year + 1900 + (from.tm_mon + i) / 12, m->month = (from.tm_mon + i) % 12;
    m->at = ms_of(m->year, m->month, 1);
    m->first = (local(m->at).tm_wday - start + 7) % 7;
    m->days = local(ms_of(m->year, m->month + 1, 1) - 43200000).tm_mday;
    m->y = y;
    m->high = NAMED + (float)((m->first + m->days + 6) / 7) * row + 12;
    y += m->high;
  }
  d->tall = y;
}
static void days_draw(void *of, float w, float h, Rect safe) {
  Days *d = of;
  if (d->turn != talk_turn(d->talk) + 1 || !d->months) d->turn = talk_turn(d->talk) + 1, lay_days(d, w);
  float view = h - LETTERS, end = d->tall + (h - safe.y - safe.h) - view, row = maxf(48, sized(16) + 28);
  if (!d->placed) {                                           // at the month one was reading in
    d->placed = true;
    for (int i = 0; i < d->count; i++)
      if (d->months[i].at <= d->on) d->scroll.at = clampf(d->months[i].y - (view * .5f - d->months[i].high) / 2, 0, maxf(end, 0));
  }
  int64_t now = aza_now_ms();
  sheet_begin(w, h);
  for (int i = 0; i < d->count; i++) {
    Month *m = d->months + i;
    float y = LETTERS + m->y - d->scroll.at;
    if (y + m->high < 0 || y > h) continue;
    if (!m->known) m->known = true, m->has = talk_days(d->talk, m->at);
    kit_text(MARGIN + ((w - 2 * MARGIN) / 7 - sized(17) * 1.2f) / 2, y + 32, month_of(m->at), 17, 600, theme.fg, w - 2 * MARGIN);
    az_head((Rect){0, y + 4, w, NAMED - 4}, month_of(m->at));
    for (int k = 0; k < m->days; k++) {
      int place = m->first + k, n = i << 5 | k;
      float x = MARGIN + (w - 2 * MARGIN) / 7 * (place % 7 + .5f), cy = y + NAMED + (place / 7 + .5f) * row, disc = 40 * (1 - .06f * az_press(HIT_CALENDAR, n));
      int64_t at = ms_of(m->year, m->month, k + 1);
      bool has = m->has >> k & 1, on = same_day(at, d->on), today = same_day(at, now);
      if (on) az_fill((Rect){x - disc / 2, cy - disc / 2, disc, disc}, disc / 2, theme.accent);
      else if (has) az_fill((Rect){x - disc / 2, cy - disc / 2, disc, disc}, disc / 2, fade(theme.fg, .10f * az_press(HIT_CALENDAR, n)));
      Color c = on ? theme.accent_fg : today ? theme.accent : has ? theme.fg : fade(theme.subtle, .5f);
      az_text(x, cy + sized(20) * .355f, say("%d", k + 1), (TextStyle){.size = sized(20), .weight = on || today ? 600 : 400, .color = c, .flags = TEXT_CENTER | TEXT_DIGITS});
      if (has) az_hot((Rect){x - (w - 2 * MARGIN) / 14, cy - row / 2, (w - 2 * MARGIN) / 7, row}, HIT_CALENDAR, n, day_of(at));
    }
  }
  az_wash_out((Rect){0, 0, w, LETTERS + 24}, LETTERS - 8, sheet_ground(), 1, false);   // the letters stay, and the days melt under them
  for (int i = 0; i < 7; i++)
    az_text(MARGIN + (w - 2 * MARGIN) / 7 * (i + .5f), LETTERS - 10, d->letters[i], (TextStyle){.size = sized(13), .weight = 600, .color = theme.subtle, .flags = TEXT_CENTER});
  sheet_bar(w, "Go to a day", 1, 0, 0, HIT_CLOSES);
  az_scroll_area(&d->scroll, (Rect){0, LETTERS, w, view}, end);
}
static void days_gone(void *of) {
  Days *d = of;
  if (days == d) days = NULL;
  az_scroll_forget(d, sizeof *d);
  talk_close(d->talk);
  free(d->room), free(d->months), free(d);
}
void open_days(Talk *t, int64_t at, void (*went)(void *of, int64_t day), void *of) {
  Days *d = calloc(1, sizeof *d);
  d->room = strdup(talk_room(t));
  d->talk = talk_open(d->room, TALK_ROOM, NULL);              // its own hold on it
  d->on = at, d->went = went, d->of = of;
  days = d;
  write_focus(false);
  az_sheet_open((AzSheetPage){.name = "Calendar", .draw = days_draw, .gone = days_gone, .half = true, .of = d});
}

// ==== touched ======================================================================================

void lists_act(AzHot h, float x, float y) {
  if (h.what == HIT_CLOSES) return az_sheet_close();
  if (h.what == HIT_CARD_OF && h.n >> 16) {                   // somebody who has read it, or reacted
    int i = h.n & 0xffff;
    if (shown_people && i < shown_people->count && at_chat()) open_member(at_chat(), shown_people->who[i].id);
    return;
  }
  if (h.what == HIT_CARD_OF && !(h.n >> 16) && pins && h.n < pins->count) return goes_there(pins, pins->cards[h.n].item);
  if (h.what != HIT_CALENDAR || !days || h.n >> 5 >= days->count) return;
  int64_t day = ms_of(days->months[h.n >> 5].year, days->months[h.n >> 5].month, (h.n & 31) + 1);
  void (*went)(void *, int64_t) = days->went;
  void *of = days->of;
  az_sheet_close();
  went(of, day);
}
bool lists_hold(AzHot h) {
  if (h.what != HIT_CARD_OF || h.n >> 16 || !pins || h.n >= pins->count) return false;
  aza_snap_drop(about);
  about = aza_snap_hold(pins->cards[h.n].item);
  open_choices(&(AzChoices){.title = about->m.name, .detail = list_time(about->at), .count = 2, .at = of_card, .did = did_card});
  return true;
}
