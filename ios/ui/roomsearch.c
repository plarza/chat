// One chat's messages, searched where they are kept; and the filters every search has: who, when and what.
#include "chats.h"
#include "info.h"
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

// ==== who, when and what ===========================================================================

typedef enum { CHIP_WHO, CHIP_DAY, CHIP_KIND, CHIP_SAYS_WHO, CHIP_SAYS_DAY, CHIP_PICK_WHO, CHIP_PICK_DAY } ChipKind;
typedef struct { ChipKind kind; char label[160]; AzIcon icon; const char *face, *name, *id; unsigned bit; int64_t from, to; bool on; } Chip;
static const struct { unsigned bit; const char *name; AzIcon icon; } kinds[] = {{FIND_PHOTOS, "Photos", AZ_IMAGE}, {FIND_LINKS, "Links", AZ_LINK}, {FIND_FILES, "Files", AZ_FILE}, {FIND_VOICE, "Voice", AZ_MIC}};
static Chip chips[16];
static int chip_count;
static Sifter *drawn;                                         // whose they are

// ---- people: those you have a chat with, or those of the one chat; and you

typedef struct { char *id, *name, *face; } Person;
static struct { Person *items; size_t count, room; } known;
static char known_of[256];                                    // the chat; empty: everywhere
static uint64_t known_turn;
static void forget_known(void) {
  for (size_t i = 0; i < known.count; i++) free(known.items[i].id), free(known.items[i].name), free(known.items[i].face);
  known.count = 0;
  known_turn = 0;
}
static char *copy(const char *s) { return s ? strdup(s) : NULL; }
static void knows(const char *id, const char *name, const char *face) {
  for (size_t i = 0; i < known.count; i++)
    if (!strcmp(known.items[i].id, id)) return;
  AZA_PUSH(&known, ((Person){strdup(id), strdup(name && *name ? name : short_name(id)), copy(face)}));
}
static void knows_you(void) {
  if (you()->id) knows(you()->id, you()->name, you()->face);
}
static void members_came(void *of, const char *problem, const Member *m, int n) {
  char *room_ = of;
  if (!problem && !strcmp(room_, known_of)) {
    for (int i = 0; i < n; i++)
      if (!m[i].membership || !strcmp(m[i].membership, "join")) knows(m[i].id, m[i].name, m[i].face);
    az_wake();
  }
  free(room_);
}
static void know(const Sifter *s) {
  const char *of = s->room ? s->room : "";
  if (known_turn && !strcmp(known_of, of) && (*of || known_turn == rooms_turn())) return;
  forget_known();
  known_turn = rooms_turn() | 1;
  az_copy_text(known_of, sizeof known_of, of);
  if (*of) {
    knows_you();
    return members(of, members_came, strdup(of));
  }
  known_turn = rooms_turn();
  Section all[4];
  for (int i = 0, n = rooms_sections(NULL, all); i < n; i++)
    for (int k = 0; k < all[i].count; k++)
      if (all[i].group != GROUP_INVITES && all[i].rooms[k]->dm && all[i].rooms[k]->with) knows(all[i].rooms[k]->with, all[i].rooms[k]->name, all[i].rooms[k]->face);
  knows_you();
}

// ---- days, as they are typed: "yesterday", "friday", "3 march", "mar 3 2024", "march", "2024"

static int64_t at_day(int year, int month, int day) {         // its midnight here
  struct tm t = {.tm_year = year - 1900, .tm_mon = month, .tm_mday = day, .tm_isdst = -1};
  return (int64_t)mktime(&t) * 1000;
}
static int names_one(const char *word, const char *const *names, int n) {   // by at least three letters
  size_t length = strlen(word);
  for (int i = 0; i < n; i++)
    if (length >= 3 && !strncasecmp(word, names[i], length)) return i;
  return -1;
}
static bool day_typed(const char *typed, int64_t *from, int64_t *to, char *label, size_t size) {
  static const char *const months[] = {"january", "february", "march", "april", "may", "june", "july", "august", "september", "october", "november", "december"};
  static const char *const days[] = {"sunday", "monday", "tuesday", "wednesday", "thursday", "friday", "saturday"};
  char words[64], *rest = words, *word;
  if (strlen(typed) >= sizeof words) return false;
  az_copy_text(words, sizeof words, typed);
  struct tm now;
  time_t t = (time_t)(aza_now_ms() / 1000);
  localtime_r(&t, &now);
  int day = 0, month = -1, year = 0, ago = -1, n = 0;
  while ((word = strsep(&rest, " ,."))) {
    if (!*word) continue;
    if (++n > 3) return false;
    char *end;
    long number = strtol(word, &end, 10);
    if (end != word && (!*end || (number <= 31 && strlen(end) == 2 && strspn(end, "sthndr") == 2))) {
      if (number >= 1 && number <= 31 && !day) day = (int)number;
      else if (number >= 1990 && number <= now.tm_year + 1900 && !year) year = (int)number;
      else return false;
      continue;
    }
    int m = names_one(word, months, 12), d = names_one(word, days, 7);
    if (strlen(word) >= 3 && !strncasecmp(word, "today", strlen(word)) && strlen(word) > 3) ago = 0;
    else if (strlen(word) >= 4 && !strncasecmp(word, "yesterday", strlen(word))) ago = 1;
    else if (m >= 0 && month < 0) month = m;
    else if (d >= 0) ago = (now.tm_wday - d + 6) % 7 + 1;
    else return false;
  }
  if (ago >= 0) {
    if (day || year || month >= 0) return false;
    *from = at_day(now.tm_year + 1900, now.tm_mon, now.tm_mday - ago), *to = at_day(now.tm_year + 1900, now.tm_mon, now.tm_mday - ago + 1);
  } else if (month >= 0) {
    bool none = !year;
    if (none) year = now.tm_year + 1900 - (month > now.tm_mon || (month == now.tm_mon && day > now.tm_mday));   // the last one there was
    *from = at_day(year, month, day ? day : 1), *to = day ? at_day(year, month, day + 1) : at_day(year, month + 1, 1);
  } else if (year && !day) {
    *from = at_day(year, 0, 1), *to = at_day(year + 1, 0, 1);
    return snprintf(label, size, "%d", year), true;
  } else return false;
  az_copy_text(label, size, month >= 0 && !day ? month_of(*from) : day_of(*from));
  return true;
}

// ---- the chips

float sifter_high(void) { return maxf(44, sized(14) + 26); }
bool sifter_on(const Sifter *s) { return *s->who || s->from || s->to || s->kinds; }
void sifter_clear(Sifter *s) { *s->who = *s->name = *s->face = *s->day = 0, s->from = s->to = 0, s->kinds = 0, az_scroll_reset(&s->scroll); }
Sift sifter_sift(const Sifter *s) { return (Sift){.who = *s->who ? s->who : NULL, .from = s->from, .to = s->to, .kinds = s->kinds}; }

static Chip *add(ChipKind kind, const char *label, AzIcon icon) {
  static Chip none;
  Chip *c = chip_count < 16 ? chips + chip_count++ : &none;
  *c = (Chip){.kind = kind, .icon = icon};
  az_copy_text(c->label, sizeof c->label, label);
  return c;
}
static void gather(Sifter *s, const char *typed) {
  know(s);
  chip_count = 0;
  drawn = s;
  if (*s->who) {
    Chip *c = add(CHIP_WHO, say("From %s", s->name), AZ_USER);
    c->on = true, c->face = *s->face ? s->face : NULL, c->name = s->name, c->id = s->who;
  }
  if (*s->day) add(CHIP_DAY, s->day, AZ_CLOCK)->on = true;
  if (*typed && !*s->who && aza_trim(aza_str(typed)).length >= 2) {
    int n = 0;
    for (size_t i = 0; i < known.count && n < 3; i++) {
      Person *p = known.items + i;
      if (!words_find(p->name, typed) && !words_find(short_name(p->id), typed)) continue;
      Chip *c = add(CHIP_SAYS_WHO, say("From %s", p->name), AZ_USER);
      c->face = p->face, c->name = p->name, c->id = p->id;
      n++;
    }
  }
  char label[48];
  int64_t from, to;
  if (*typed && !*s->day && day_typed(typed, &from, &to, label, sizeof label)) {
    Chip *c = add(CHIP_SAYS_DAY, label, AZ_CLOCK);
    c->from = from, c->to = to;
  }
  for (int on = 1; on >= 0; on--)
    for (int i = 0; i < 4; i++)
      if (!!(s->kinds & kinds[i].bit) == on) {
        Chip *c = add(CHIP_KIND, kinds[i].name, kinds[i].icon);
        c->bit = kinds[i].bit, c->on = on;
      }
  if (!*s->who) add(CHIP_PICK_WHO, "Person", AZ_USER);
  if (!*s->day) add(CHIP_PICK_DAY, "Day", AZ_CLOCK);
}
void sifter_draw(Sifter *s, const char *typed, float y, float w, float a, int what) {
  gather(s, typed);
  s->scroll.across = true;
  az_clip((Rect){0, y, w, sifter_high()});
  float high = maxf(34, sized(14) + 16), all = sifter_high(), m = y + all / 2, x = MARGIN - gone_by(&s->scroll), from = x;
  for (int i = 0; i < chip_count; i++) {
    Chip *c = chips + i;
    TextStyle t = set(14, 560, fade(c->on ? theme.accent_fg : theme.fg, a));
    bool face = c->id, cross = c->on;
    float text = minf(az_text_width(c->label, t), 220), wide = 12 + 22 + text + (cross ? 20 : 0) + 12;
    Rect r = {x, m - high / 2, wide, high};
    if (x < w && x + wide > 0) {
      if (c->on) {
        float in = az_sprung(what, i);
        put_fill((Rect){r.x + in, r.y + in, r.w - 2 * in, r.h - 2 * in}, r.h / 2 - in, fade(theme.accent, a));
      } else put_piece(r, what, i, a);
      if (face) put_face((Rect){x + 6, m - 12, 24, 24}, c->face, c->name, c->id, false, a);
      else put_icon(c->icon, x + 20, m, 13, fade(c->on ? theme.accent_fg : theme.muted, a));
      t.max = 220;
      put_text(x + 34, m + t.size * .352f, c->label, t);
      if (cross) put_icon(AZ_X, x + wide - 17, m, 9.5f, t.color);
      if (a > .5f) put_hot((Rect){x - 3, y, wide + 6, all}, what, i, say("%s%s", c->label, c->on ? ", On" : ""));
    }
    x += wide + 6;
  }
  az_unclip();
  if (a > .5f) across_area(&s->scroll, (Rect){0, y, w, all}, x - from + 2 * MARGIN - 6 - w);
}

// ---- picking them from a list

static AzChoice person_choice(int i) { return (AzChoice){.icon = drawn && !strcmp(drawn->who, known.items[i].id) ? AZ_CHECK : AZ_USER, .title = known.items[i].name}; }
static void now_from(Sifter *s, const char *id, const char *name, const char *face, bool typed) {
  az_copy_text(s->who, sizeof s->who, id);
  az_copy_text(s->name, sizeof s->name, name);
  az_copy_text(s->face, sizeof s->face, face ? face : "");
  az_scroll_reset(&s->scroll);
  az_felt(AZ_TICK);
  if (s->changed) s->changed(typed);
}
static void person_did(int i) {
  if (drawn && i < (int)known.count) now_from(drawn, known.items[i].id, known.items[i].name, known.items[i].face, false);
}
static void now_when(Sifter *s, const char *label, int64_t from, int64_t to, bool typed) {
  az_copy_text(s->day, sizeof s->day, label);
  s->from = from, s->to = to;
  az_scroll_reset(&s->scroll);
  az_felt(AZ_TICK);
  if (s->changed) s->changed(typed);
}
static const char *const whens[] = {"Today", "Yesterday", "Last 7 days", "Last 30 days", "Pick a day"};
static AzChoice when_choice(int i) { return (AzChoice){.icon = AZ_CLOCK, .title = whens[i]}; }
static void went(void *of, int64_t day) {
  Sifter *s = of;
  struct tm t;
  time_t at = (time_t)(day / 1000);
  localtime_r(&at, &t);
  now_when(s, day_of(day), at_day(t.tm_year + 1900, t.tm_mon, t.tm_mday), at_day(t.tm_year + 1900, t.tm_mon, t.tm_mday + 1), false);
}
static void when_did(int i) {
  if (!drawn) return;
  if (i == 4) {
    Talk *t = drawn->room ? talk_open(drawn->room, TALK_ROOM, NULL) : NULL;
    if (t) open_days(t, aza_now_ms(), went, drawn), talk_close(t);
    return;
  }
  struct tm now;
  time_t t = (time_t)(aza_now_ms() / 1000);
  localtime_r(&t, &now);
  int y = now.tm_year + 1900, back = i == 0 ? 0 : i == 1 ? 1 : i == 2 ? 6 : 29;
  now_when(drawn, whens[i], at_day(y, now.tm_mon, now.tm_mday - back), i == 1 ? at_day(y, now.tm_mon, now.tm_mday) : 0, false);
}
void sifter_act(Sifter *s, int n) {
  if (s != drawn || n < 0 || n >= chip_count) return;
  Chip c = chips[n];
  switch (c.kind) {
  case CHIP_WHO: *s->who = *s->name = *s->face = 0; break;
  case CHIP_DAY: *s->day = 0, s->from = s->to = 0; break;
  case CHIP_KIND: s->kinds ^= c.bit; break;
  case CHIP_SAYS_WHO: return now_from(s, c.id, c.name, c.face, true);
  case CHIP_SAYS_DAY: return now_when(s, c.label, c.from, c.to, true);
  case CHIP_PICK_WHO: return known.count ? open_choices(&(AzChoices){.title = "From", .count = (int)known.count, .at = person_choice, .did = person_did}) : (void)0;
  case CHIP_PICK_DAY: return open_choices(&(AzChoices){.title = "When", .count = s->room ? 5 : 4, .at = when_choice, .did = when_did});
  }
  az_scroll_reset(&s->scroll);
  az_felt(AZ_TICK);
  if (s->changed) s->changed(false);
}

// ==== one chat =====================================================================================

static const char *const FIELD = "roomsearch";
static struct {
  char *room;                                                 // NULL: it isn't open
  char query[256];
  uint64_t is;                                                // another number for each time it is opened
  Search *search;
  Found left;                                                 // what is still seen as the sheet goes, once the chat has taken the search over
  Sifter sifter;
  AzScroll scroll;
} at;

static bool finds(void) { return aza_trim(aza_str(at.query)).length || sifter_on(&at.sifter); }
static void ask_for(void) {
  Sift w = sifter_sift(&at.sifter);
  az_scroll_reset(&at.scroll);
  if (at.search) search_sift(at.search, at.query, (const char *const[]){at.room}, 1, &w);
  az_wake();
}
static void sifted(bool typed) {
  if (typed) {
    *at.query = 0;
    if (az_typing_is(FIELD)) az_type_as(FIELD, "", false, AZ_FIELD_SEARCH);
  }
  ask_for();
}
static void typed(const char *text, bool done) {
  if (!at.room || !strcmp(text, at.query)) return;
  az_copy_text(at.query, sizeof at.query, text);
  ask_for();
}
static void gone(void *of) {
  if ((uint64_t)(uintptr_t)of != at.is) return;
  if (az_typing_is(FIELD)) az_type_end();
  if (drawn == &at.sifter) drawn = NULL, chip_count = 0;
  search_free(at.search);
  for (int i = 0; i < at.left.count; i++) aza_snap_drop(at.left.hits[i]);
  free((void *)at.left.hits);
  free(at.room);
  az_scroll_forget(&at, sizeof at);
  at = (typeof(at)){};
}

static void draw(void *of, float w, float h, Rect safe) {
  Color ground = detail_ground();
  put_fill((Rect){0, 0, w, h}, 0, ground);
  if (!at.room || (uint64_t)(uintptr_t)of != at.is) return;
  mirror_wide = w;
  float foot = h - safe.y - safe.h, edge = maxf(foot, az_keyboard()), field = maxf(BAR, sized(16) + 26), top = safe.y + DETAIL_BAR, high = hit_high() + 12;
  Stands stands = kit_stands(edge, foot);
  float field_y = h - edge - stands.over - field, chips_at = field_y - 4 - sifter_high(), below = h - chips_at;
  const Found *f = at.search ? search_found(at.search) : &at.left;
  float y0 = top - at.scroll.at, all = f->count * high, x = MARGIN, wide = w - 2 * MARGIN;
  if (f->count) put_fill((Rect){x, y0, wide, all}, CORNER, az_menu_group);
  for (int i = (int)maxf(-y0 / high, 0); i < f->count; i++) {
    Rect r = {x, y0 + i * high, wide, high};
    if (r.y > h) break;
    hit_draw(f->hits[i], at.query, false, (Rect){r.x + 8, r.y + 2, r.w - 16, r.h - 4}, 1, RS_HIT, i);
    if (i < f->count - 1) put_fill((Rect){x + 80, r.y + high - .5f, wide - 96, .5f}, 0, theme.line);
  }
  float end = y0 + all, middle = safe.y + safe.h * .2f;
  if (f->failed) {
    TextStyle t = set(17, 400, theme.accent);
    t.flags = TEXT_CENTER;
    const char *s = "Search failed. Try again";
    float broad = az_text_width(s, t) + 36, tall = maxf(50, sized(17) + 28);
    Rect r = {w / 2 - broad / 2, end + 12, broad, tall};
    put_fill(r, tall / 2, mix(az_menu_group, az_press(RS_AGAIN, 0), theme.active));
    put_text(w / 2, r.y + tall / 2 + t.size * .352f, s, t);
    put_hot(r, RS_AGAIN, 0, s);
    all += tall + 24;
  } else if (finds() && !f->count && f->arriving) kit_empty(w, middle, AZ_SEARCH, "Nothing yet", "Older messages are still arriving.");
  else if (finds() && !f->count && !f->looking) kit_empty(w, middle, AZ_SEARCH, aza_trim(aza_str(at.query)).length ? say("No “%s” here", at.query) : "Nothing here", NULL);
  az_scroll_area(&at.scroll, (Rect){0, 0, w, h}, top + all + 20 + below - h);
  az_keyboard_follows((Rect){0, top, w, chips_at - top});
  if (at.search && f->more && at.scroll.at > all - 3 * h) search_more(at.search);
  az_wash_out((Rect){0, chips_at - 40, w, h - chips_at + 40}, h - chips_at - sifter_high() / 2, ground, 1, true);
  detail_bar("Search", &at.scroll, 1, 0, w, safe);
  az_behind((Rect){0, chips_at - 4, w, h - chips_at + 4});
  sifter_draw(&at.sifter, at.query, chips_at, w, 1, RS_SIFT);
  look_field((Rect){stands.side, field_y, w - 2 * stands.side, field}, FIELD, at.query, "Search messages", 1, RS_FIELD, RS_CLEAR);
}

void open_room_search(const char *id) {
  static uint64_t times;
  char *own = strdup(id);
  if (at.room) gone((void *)(uintptr_t)at.is);                // one that is still on its way out
  at.room = own;
  at.is = ++times;
  at.search = search_new();
  at.sifter.room = at.room;
  at.sifter.changed = sifted;
  AzPage page = {"Search", draw, NULL, gone, (void *)(uintptr_t)at.is};
  if (detail_is_open()) detail_push(page);
  else detail_open(page, false, id, NULL);                    // from the chat's own head
  az_type_as(FIELD, "", false, AZ_FIELD_SEARCH);
}
void roomsearch_act(AzHot h) {
  if (!at.room) return;
  switch (h.what) {
  case RS_FIELD: az_type_as(FIELD, at.query, false, AZ_FIELD_SEARCH); break;
  case RS_CLEAR:
    *at.query = 0;
    if (az_typing_is(FIELD)) az_type_as(FIELD, "", false, AZ_FIELD_SEARCH);
    ask_for();
    break;
  case RS_AGAIN:
    if (at.search) search_more(at.search);
    break;
  case RS_SIFT: sifter_act(&at.sifter, h.n); break;
  case RS_HIT: {                                              // the chat goes on with it: to the next one, and the one before
    if (!at.search || h.n >= search_found(at.search)->count) break;
    Search *s = at.search;
    const Found *f = search_found(s);
    const Hit **hits = aza_alloc_many((size_t)f->count, sizeof *hits);
    for (int i = 0; i < f->count; i++) hits[i] = aza_snap_hold(f->hits[i]);
    at.left = (Found){.hits = hits, .count = f->count};
    char *room_ = strdup(at.room);
    at.search = NULL;
    az_type_end();
    chat_results(room_, s, h.n);
    free(room_);
    break;
  }
  }
}
uint64_t roomsearch_which(int what, int n) {
  if (what != RS_HIT || !at.search || n >= search_found(at.search)->count) return 0;
  return key_of(search_found(at.search)->hits[n]->event);
}
static void account_ended(void) {
  forget_known();
  
}
void roomsearch_start(void) {
  ui_typed(FIELD, typed);
  when_ended(account_ended);
}
