// A chat as it's shown, ready made and on disk: a page for every 256 places of its history.
//
// - Page `at` holds the events from `at << 8` up to the next, so any page is made without the ones before it, a message is found in its page by
//   its place alone, and history that comes later fills its own pages.
// - A page's rows (says.h, ROW_COLUMNS) are the events there that show, with what is folded onto them from anywhere in the chat and what they
//   quote. Who people are, and whose receipts lie there, is added as it's read (`People`): names change, pages don't.
// - T_PAGES says which there are, how many rows each has, when it begins and what it takes to guess its height at any width (`shape`), then its
//   real height once it was laid out. Reading that table is all it takes to open a chat of any length.
// - T_LINKS is where everything about an event is: what's folded onto it, and what quotes it.
// - Storing an event marks the pages it shows in as stale, in the same transaction. A stale page is made again in the background
//   (`archive_index`), or by whoever reads it first.

#include <math.h>
#include <stdlib.h>

#include "../.deps/protocol/c/base/snap.h"
#include "../.deps/protocol/c/base/unicode.h"
#include "../.deps/protocol/c/press/press.h"
#include "archive_inside.h"
#include "pack.h"

enum {
  FORM = 1,           // changes with what a stored row looks like: pages made before are made again
  COMING = 2,         // what the table says for `fresh` of a page none of whose events are here yet
  MOST_ROWS = 1 << 26,
};
#define WHO "\uE000"  // stands for the sender's name in what a stored row says
// The columns of a row that are looked into here.
enum { C_KIND = 1, C_TS, C_FLAGS, C_EVENT, C_SENDER = 6, C_NAME, C_PICTURE, C_SAYS, C_TEXT, C_FILE = 12, C_SOURCE, C_THUMBNAIL, C_WIDTH = 17, C_HEIGHT, C_REACTIONS = 23, C_READERS, C_REPLY, C_LATEST = 28 };
enum { Q_STATE = 1, Q_SENDER, Q_NAME, Q_TEXT };

// ---- the table of pages

bool page_get(AzaTxn *t, int64_t room, int64_t at, Page *out) {
  AzaKey k;
  key_page(&k, room, at);
  AzaStr v = aza_get(t, T_PAGES, aza_key(&k));
  if (v.length < sizeof *out) return false;
  memcpy(out, v.at, sizeof *out);
  return true;
}
void page_put(AzaTxn *t, int64_t room, int64_t at, const Page *p, AzaStr look) {
  AzaKey k;
  AzaBuf b = {0};
  key_page(&k, room, at), aza_add(&b, aza_bytes(p, sizeof *p)), aza_add(&b, look);
  aza_set(t, T_PAGES, aza_key(&k), aza_all(&b)), aza_free(&b);
}
static void key_stale(AzaKey *k, int64_t room, int64_t at) { k->length = 0, aza_key_i64(k, at), aza_key_u32(k, (uint32_t)room); }
static const Page UNMADE = {.height = -1};
enum { WHOLE = 32 };                                          // so many of its events at once are a page of history

void page_stale(AzaTxn *t, int64_t room, int64_t at, bool says) {
  Page p;
  AzaKey key;
  key_page(&key, room, at);
  AzaStr v = aza_get(t, T_PAGES, aza_key(&key));
  if (v.length < sizeof p) return;
  memcpy(&p, v.at, sizeof p);
  uint32_t flags = p.flags & ~(PAGE_FRESH | (says ? PAGE_SIGNED : 0u));
  if (flags == p.flags) return;
  AzaBuf look = {0};                                          // about as high as it was, until it's known better
  aza_add(&look, aza_from(v, sizeof p));
  if (p.flags & PAGE_FRESH) { AzaKey k; key_stale(&k, room, at), aza_set(t, T_STALE, aza_key(&k), S("")); }
  p.flags = flags, page_put(t, room, at, &p, aza_all(&look)), aza_free(&look);
}
static void page_new(AzaTxn *t, int64_t room, int64_t at) {
  AzaKey k;
  page_put(t, room, at, &UNMADE, AZA_NONE), key_stale(&k, room, at), aza_set(t, T_STALE, aza_key(&k), S(""));
}

// ---- made from its events

typedef struct {
  Reads *reads;
  int64_t room;
  const People *over;  // what was done here that isn't there yet; may be NULL
  Events events;       // of the page
  Events about;        // what's folded onto those that show
  Map ids;             // of `events`
} Making;

static const Event *as_shown(const Making *m, int64_t seq) {
  const Event *e = event_at(m->reads, m->room, seq);
  if (!e || e->rec.redacted_by.at || !m->over || !map_has(&m->over->gone, e->id)) return e;
  Record rec = e->rec;
  rec.redacted_by = S("local");
  const Event *gone = event_new(&rec);
  aza_snap_drop(e);
  return gone;
}

static void folded_onto(const Making *m, AzaStr id, Events *out) {
  Places at = {0};
  linked(m->reads->t, m->room, id_hash(id), LINK_FOLDS, &at);
  for (size_t i = 0; i < at.count; i++) {
    const Event *e = as_shown(m, at.items[i]);
    if (e) AZA_PUSH(out, e);
  }
  free(at.items);
  if (m->over) for (size_t i = 0; i < m->over->pending.count; i++) {
    AzaStr how, to;
    if (event_relates(m->over->pending.items[i], &how, &to) && aza_same(to, id)) AZA_PUSH(out, aza_snap_hold(m->over->pending.items[i]));
  }
}

static const Event *find_event(const Making *m, AzaStr id) {
  const Event *e = map_get(&m->ids, id);
  for (size_t i = 0; i < m->about.count && !e; i++) if (aza_same(m->about.items[i]->id, id)) e = m->about.items[i];
  if (e) return aza_snap_hold(e);
  int64_t seq;
  if (!place_of(m->reads->t, m->room, id_hash(id), &seq)) return NULL;
  if ((e = as_shown(m, seq)) && !aza_same(e->id, id)) aza_snap_drop(e), e = NULL;
  return e;
}

static Named nobody(const Teller *t, AzaArena *arena, AzaStr user) { (void)t, (void)arena, (void)user; return (Named){.name = S(WHO)}; }
static bool no_call(const Teller *t, AzaArena *arena) { (void)t, (void)arena; return false; }

static void quote_there(const Teller *t, AzaArena *arena, AzaStr id, Quote *out) {
  const Making *m = t->of;
  const Event *e = find_event(m, id);
  if (!e) return;
  Events related = {0};
  folded_onto(m, id, &related);
  Map folds = {0};
  folds_add(&folds, &(Events){.items = &e, .count = 1}, &related);
  quote_of(t, arena, e, map_get(&folds, id), out);
  // It outlives the event.
  out->sender = aza_put_str(arena, out->sender), out->text = aza_put_str(arena, out->text), out->thumbnail = aza_put_str(arena, out->thumbnail);
  map_free(&folds, folds_free), events_free(&related), aza_snap_drop(e);
}

void page_made_free(PageMade *m) { aza_free(&m->rows), aza_free(&m->said), aza_free(&m->names); }

static void rows_of(const Teller *t, const Events *shown, const Events *about, Said *said, AzaBuf *out) {
  Map folds = {0};
  folds_add(&folds, shown, about);
  Cells all = {.columns = ROW_COLUMNS};
  int64_t *seqs = AZA_ARRAY(int64_t, shown->count + 1);
  for (size_t i = 0; i < shown->count; i++) {
    AzaArena arena = {0};
    Message one;
    message_event(t, &arena, shown->items[i], map_get(&folds, shown->items[i]->id), &one);
    const Row *row = message_row(t, &arena, &one);
    cells_more(&all, row->cells), seqs[i] = shown->items[i]->rec.seq;
    aza_snap_drop(row), aza_arena_free(&arena);
  }
  cells_out(out, &all), cells_free(&all), map_free(&folds, folds_free);
  AzaArena arena = {0};
  if (said) said_add(said, &arena, aza_all(out), seqs);
  aza_arena_free(&arena), free(seqs);
}

static void make(Reads *reads, AzaStr me, int64_t room, int64_t at, const People *over, PageMade *out) {
  Making m = {.reads = reads, .room = room, .over = over};
  *out = (PageMade){.lo = INT64_MAX, .hi = INT64_MIN};
  events_between(reads, room, page_start(at), page_start(at + 1), &m.events);
  for (size_t i = 0; over && i < m.events.count; i++) {       // as it is, but for what was done here
    const Event *e = map_has(&over->gone, m.events.items[i]->id) ? as_shown(&m, m.events.items[i]->rec.seq) : NULL;
    if (e) aza_snap_drop(m.events.items[i]), m.events.items[i] = e;
  }
  if (m.events.count) out->first = (Count){true, m.events.items[0]->ts};
  Events shown = {0}, aside = {0};
  for (size_t i = 0; i < m.events.count; i++) {
    const Event *e = m.events.items[i];
    map_put(&m.ids, e->id, (void *)e);
    if ((int64_t)e->ts < out->lo) out->lo = (int64_t)e->ts;
    if ((int64_t)e->ts > out->hi) out->hi = (int64_t)e->ts;
    if (!event_shown(e)) continue;
    if (event_thread(e).at) AZA_PUSH(&aside, e); else AZA_PUSH(&shown, e);
  }
  Teller t = {.me = me, .who = nobody, .quote = quote_there, .call = no_call, .of = &m};
  Said said = {0};
  for (size_t i = 0; i < shown.count; i++) folded_onto(&m, shown.items[i]->id, &m.about);
  rows_of(&t, &shown, &m.about, over ? NULL : &said, &out->rows);
  if (aside.count && !over) {                                 // replies in threads aren't shown there, but are found
    Events about = {0};
    AzaBuf rows = {0};
    for (size_t i = 0; i < aside.count; i++) folded_onto(&m, aside.items[i]->id, &about);
    rows_of(&t, &aside, &about, &said, &rows), events_free(&about), aza_free(&rows);
  }
  said_done(&said, &out->said, &out->names);
  free(shown.items), free(aside.items), map_free(&m.ids, NULL);
  events_free(&m.events), events_free(&m.about);
}
void page_make(Reads *r, int64_t room, int64_t at, PageMade *out) { make(r, S(""), room, at, NULL, out); }   // whose it is says nothing about what it is

static void copy_row(Cells *to, AzaStr rows, uint32_t row) {
  for (uint32_t c = 0; c < ROW_COLUMNS; c++) cells_put(to, cell_at(rows, row, c));
}

// ---- how much room it takes, whatever the width: little-endian u16s

enum { MESSAGES, GROUPS, NOTICES, DAYS, TEXTS, QUOTES, REACTIONS, PICTURES, TALL, CARDS, LINES };
static_assert(SHAPE == LINES + 8);
static const float EMS[] = {8, 12, 16, 24, 32, 48, 64, 96};  // a line may hold so many

static float em(uint32_t c) {  // about how wide a letter is, in ems of a text face
  if (c < 0x80 && c && strchr("ilj.,:;'!| ()", (int)c)) return 0.27f;
  if (c < 0x80 && c && strchr("tfr-\"", (int)c)) return 0.36f;
  if (c < 0x80 && c && strchr("mwMW@%", (int)c)) return 0.86f;
  if (c >= 'A' && c <= 'Z') return 0.67f;
  if (c >= '0' && c <= '9') return 0.61f;
  if (c <= 0x2ff) return 0.54f;
  if ((c >= 0x300 && c <= 0x36f) || (c >= 0x200b && c <= 0x200f) || (c >= 0xfe00 && c <= 0xfe0f)) return 0;
  return c >= 0x370 && c <= 0x10ff ? 0.58f : 1.05f;
}

static uint16_t more(uint16_t n, float by) {
  uint32_t all = (uint32_t)n + (by >= 65535 ? 65535 : by > 0 ? (uint32_t)by : 0);
  return all > UINT16_MAX ? UINT16_MAX : (uint16_t)all;
}

static void shape_text(uint16_t *s, AzaStr text) {
  s[TEXTS]++;
  AzaStr line;
  while (text_line(&text, &line)) {
    float wide = 0;
    for (int n = 0; line.length && n < 1 << 16; n++) wide += em(aza_take_char(&line));  // one message can't outweigh the page
    for (int i = 0; i < 8; i++) s[LINES + i] = more(s[LINES + i], fmaxf(ceilf(wide / (EMS[i] * 0.95f)), 1));  // a line ends at a word, some way before its end
  }
}

static void shape_of(AzaStr rows, uint16_t s[static SHAPE]) {
  memset(s, 0, SHAPE * sizeof *s);
  uint64_t day = 0, before = 0;
  AzaStr who = AZA_NONE;
  for (uint32_t i = 0, n = rows_count(rows); i < n; i++) {
    if (cell_at(rows, i, C_KIND).n) continue;
    uint64_t ts = (uint64_t)cell_at(rows, i, C_TS).n;
    Says says = (Says)cell_at(rows, i, C_SAYS).n;
    AzaStr text = cell_at(rows, i, C_TEXT).s, sender = cell_at(rows, i, C_SENDER).s;
    if (ts / 86400000 != day) day = ts / 86400000, s[DAYS]++, who = AZA_NONE;
    if (says == SAYS_EVENT) { s[NOTICES]++, who = AZA_NONE; continue; }
    s[MESSAGES]++;
    s[GROUPS] += !who.at || !aza_same(who, sender) || (ts > before && ts - before >= 300000);
    who = sender, before = ts;
    s[QUOTES] += cell_at(rows, i, C_REPLY).kind != CELL_NONE, s[REACTIONS] += cell_at(rows, i, C_REACTIONS).kind != CELL_NONE;
    if (says <= SAYS_EMOTE) shape_text(s, text);
    else if (says == SAYS_DELETED || says == SAYS_UNREAD) shape_text(s, S(""));
    else if (says == SAYS_IMAGE || says == SAYS_VIDEO || says == SAYS_STICKER) {
      Cell w = cell_at(rows, i, C_WIDTH), h = cell_at(rows, i, C_HEIGHT);
      float aspect = w.n && h.n ? (float)(uint64_t)h.n / (float)(uint64_t)w.n : 0.75f;
      s[PICTURES]++;
      s[TALL] = more(s[TALL], fminf(fmaxf(aspect, 0.25f), 1.5f) * 64);
      if (text.at) shape_text(s, text);
    } else {
      s[CARDS]++;
      if (says <= SAYS_FILE && text.at) shape_text(s, text);
    }
  }
}

// ---- kept

static void row_out(AzaBuf *out, AzaStr rows, uint32_t row) {
  Cells c = {.columns = ROW_COLUMNS};
  copy_row(&c, rows, row), cells_out(out, &c), cells_free(&c);
}

static void keep(AzaTxn *t, int64_t room, int64_t at, const PageMade *m) {
  AzaKey k, stale;
  key_page(&k, room, at), key_stale(&stale, room, at);
  AzaStr rows = aza_all(&m->rows);
  uint32_t n = rows_count(rows);
  AzaBuf ends = {0}, b = {0};
  if (n) {                                                    // the first, how long it is, the last
    AzaBuf plain = {0};
    char length[4];
    row_out(&plain, rows, 0), aza_put_le32(length, (uint32_t)plain.length), row_out(&plain, rows, n - 1);
    aza_add(&ends, aza_bytes(length, 4)), aza_press(&ends, aza_all(&plain)), aza_free(&plain);
  }
  aza_set(t, T_EDGES, aza_key(&k), aza_all(&ends)), aza_free(&ends);
  aza_press(&b, rows), aza_set(t, T_ROWS, aza_key(&k), aza_all(&b)), aza_clear(&b);
  aza_set(t, T_SAID, aza_key(&k), aza_all(&m->said));
  aza_set(t, T_SAID_BY, aza_key(&k), aza_all(&m->names));
  Sign s = {0};
  sign_said(&s, aza_all(&m->said), &b);
  aza_set(t, T_SIGNS, aza_key(&k), sign_done(&s)), aza_free(&b);
  Page p = {.flags = PAGE_FRESH | PAGE_SIGNED, .rows = n, .first = m->first.is ? (int64_t)m->first.n : INT64_MIN, .lo = m->lo, .hi = m->hi, .height = -1, .shaped = 1};
  shape_of(rows, p.shape);
  page_put(t, room, at, &p, AZA_NONE);                        // what it was measured to be holds only for what it was
  aza_unset(t, T_STALE, aza_key(&stale));
}

static void stale_quotes(AzaTxn *t, int64_t room, int64_t id) {  // what quoted it before it was here
  AzaKey under = {0};
  aza_key_u32(&under, (uint32_t)room), aza_key_u64(&under, (uint64_t)id), under.at[under.length++] = LINK_QUOTES;
  Places at = {0};
  AzaWalk w = {0};
  for (bool on = aza_walk_from(&w, t, T_LINKS, aza_key(&under)); on && aza_starts(aza_walk_key(&w), aza_key(&under)); on = aza_walk_on(&w)) AZA_PUSH(&at, aza_key_i64_at(aza_walk_key(&w), 13));
  aza_walk_done(&w);
  for (size_t i = 0; i < at.count; i++) page_stale(t, room, page_of(at.items[i]), false);
  free(at.items);
}
static void stale(AzaTxn *t, int64_t room, int64_t id, bool says) {  // the pages where an event shows, or is quoted
  int64_t seq;
  if (place_of(t, room, id, &seq)) page_stale(t, room, page_of(seq), says);
  stale_quotes(t, room, id);
}

static bool changes_it(const Event *e) { return text_is(e->kind, "m.room.redaction") || event_is_edit(e); }
void pages_link(AzaTxn *t, int64_t room, int64_t seq, const Event *e, const Abouts *about) {
  for (size_t i = 0; i < about->count; i++) {
    int64_t target = id_hash(about->items[i].id);
    Link how = !about->items[i].changes ? LINK_QUOTES : changes_it(e) ? LINK_CHANGES : LINK_FOLDS;
    AzaKey k = {0};
    aza_key_u32(&k, (uint32_t)room), aza_key_u64(&k, (uint64_t)target), k.at[k.length++] = (uint8_t)how, aza_key_i64(&k, seq);
    bool new = !aza_has(t, T_LINKS, aza_key(&k));
    if (new) aza_set(t, T_LINKS, aza_key(&k), S(""));
    if (new || how != LINK_QUOTES) stale(t, room, target, how == LINK_CHANGES);
  }
}

// History that comes a page at a time is signed at once, so that it can be searched long before its pages are made. What an edit says goes with the
// edit's own page as well as with its message's, which isn't signed until it's made again: `stale` saw to that.
static void sign_events(AzaTxn *t, int64_t room, int64_t at) {
  Reads r = {.t = t};
  Events all = {0};
  events_between(&r, room, page_start(at), page_start(at + 1), &all);
  const Event *const *events = all.items;
  size_t count = all.count;
  if (!count) return;
  Sign s = {0};
  AzaBuf b = {0};
  Page p = UNMADE;
  p.lo = INT64_MAX, p.hi = INT64_MIN, p.first = (int64_t)events[0]->ts, p.flags = PAGE_SIGNED;
  Places by = {0};
  for (size_t i = 0; i < count; i++) {
    const Event *e = events[i];
    if ((int64_t)e->ts < p.lo) p.lo = (int64_t)e->ts;
    if ((int64_t)e->ts > p.hi) p.hi = (int64_t)e->ts;
    linked(t, room, id_hash(e->id), LINK_CHANGES, &by);
    if (!e->redacted && event_shown(e)) sign_add(&s, words_of(e->kind, e->content), &b);
  }
  if (!by.count) {              // edited or deleted: only the page made says what's there
    AzaKey k;
    key_page(&k, room, at), aza_set(t, T_SIGNS, aza_key(&k), sign_done(&s));
    page_put(t, room, at, &p, AZA_NONE);
  }
  free(by.items), aza_free(&b), events_free(&all), reads_done(&r);
}

void pages_stored(AzaTxn *t, int64_t room, const int64_t *seqs, const int64_t *ids, const Event *const *events, const Abouts *about, size_t count) {
  for (size_t i = 0, end; i < count; i = end) {               // by page: they're in order
    int64_t at = page_of(seqs[i]);
    for (end = i; end < count && page_of(seqs[end]) == at; end++);
    Page p;
    bool new = !page_get(t, room, at, &p), whole = end - i >= WHOLE && (new || (p.flags & PAGE_SIGNED && !(p.flags & PAGE_FRESH)));
    if (new) page_new(t, room, at); else page_stale(t, room, at, true);
    for (size_t x = i; x < end; x++) {
      pages_link(t, room, seqs[x], events[x], &about[x]);
      stale_quotes(t, room, ids[x]);
    }
    if (whole) sign_events(t, room, at);
  }
}

void pages_changed(AzaTxn *t, int64_t room, const Event *e) {
  AzaArena arena = {0};
  Abouts about = {0};
  event_about(e, &arena, &about);
  stale(t, room, id_hash(e->id), true);
  for (size_t i = 0; i < about.count; i++) stale(t, room, id_hash(about.items[i].id), true);
  free(about.items), aza_arena_free(&arena);
}

static bool new_form(AzaTxn *t, void *of) {
  (void)of;
  AzaStr was = aza_get(t, T_META, S("pages"));
  if (was.length == 1 && was.at[0] == FORM) return true;
  AZA_LIST(Expected) all = {0};                               // room and page
  AzaWalk w = {0};
  for (bool on = aza_walk_from(&w, t, T_PAGES, AZA_NONE); on; on = aza_walk_on(&w)) AZA_PUSH(&all, ((Expected){aza_be32(aza_walk_key(&w).at), aza_key_i64_at(aza_walk_key(&w), 4)}));
  aza_walk_done(&w);
  for (size_t i = 0; i < all.count; i++) page_stale(t, all.items[i].lo, all.items[i].hi, true);
  free(all.items);
  aza_set(t, T_META, S("pages"), (AzaStr){(char[]){FORM}, 1});
  return aza_txn_good(t);
}
bool pages_form(Archive *a, AzaError *error) { return aza_keep_write(a->db, new_form, NULL, error); }

static bool stored_rows(AzaTxn *t, int64_t room, int64_t at, AzaBuf *out) {
  Page p;
  if (!page_get(t, room, at, &p) || !(p.flags & PAGE_FRESH)) return false;
  AzaKey k;
  key_page(&k, room, at);
  AzaStr v = aza_get(t, T_ROWS, aza_key(&k));
  return v.at && unpress(out, v, MOST_ROWS);
}

void page_rows(Reads *r, int64_t room, int64_t at, AzaBuf *out) {
  if (stored_rows(r->t, room, at, out)) return;
  PageMade m;
  page_make(r, room, at, &m);
  aza_free(out), *out = m.rows, m.rows = (AzaBuf){0}, page_made_free(&m);
}

// ---- as they're shown now

static void people_end(void *of) {
  People *p = of;
  map_free(&p->names, NULL), map_free(&p->ignored, NULL), map_free(&p->gone, NULL), events_free(&p->pending);
  aza_arena_free(&p->arena);
}
People *people_new(void) { return aza_snap_new(sizeof(People), people_end); }

void archive_meet(Archive *a, AzaStr room, const People *people) {
  pthread_mutex_lock(&a->lock);
  const People *was = people ? map_get(&a->people, room) : map_take(&a->people, room);
  if (people) map_put(&a->people, room, (void *)people);
  pthread_mutex_unlock(&a->lock);
  if (was) aza_snap_drop(was);
}

static const People *people_of(Archive *a, AzaStr room) {
  pthread_mutex_lock(&a->lock);
  const People *p = map_get(&a->people, room);
  if (p) aza_snap_hold(p);
  pthread_mutex_unlock(&a->lock);
  return p;
}

void people_free(Archive *a) {
  MAP_EACH(e, &a->people) aza_snap_drop(e->value);
  map_free(&a->people, NULL), map_free(&a->expected, free), looked_free(a);
}

void archive_expect(Archive *a, AzaStr room, int64_t lo, int64_t hi) {
  Expected *e = AZA_NEW(Expected);
  *e = (Expected){lo, hi};
  pthread_mutex_lock(&a->lock);
  Expected *was = map_get(&a->expected, room);
  map_put(&a->expected, room, e);
  pthread_mutex_unlock(&a->lock);
  free(was);
}

static AzaStr with_name(AzaArena *arena, AzaStr text, AzaStr name) {
  AzaBuf b = {0};
  if (aza_find(text, S(WHO)) < 0) return text;
  for (ptrdiff_t at; (at = aza_find(text, S(WHO))) >= 0; text = aza_from(text, (size_t)at + 3)) aza_add(&b, aza_upto(text, (size_t)at)), aza_add(&b, name);
  aza_add(&b, text);
  text = aza_put_str(arena, aza_all(&b));
  aza_free(&b);
  return text;
}

static Named who_is(const People *p, AzaStr user) {
  const Named *n = p ? map_get(&p->names, user) : NULL;
  return n ? *n : (Named){.name = user_short(user)};
}

static void fill_quote(Cells *to, AzaArena *arena, const People *p, Cell cell) {
  if (cell.kind != CELL_BLOB) { cells_put(to, cell); return; }
  Cells q = {.columns = QUOTE_COLUMNS};
  AzaStr sender = cell_at(cell.s, 0, Q_SENDER).s, name = sender.at ? who_is(p, sender).name : AZA_NONE;
  for (uint32_t c = 0; c < QUOTE_COLUMNS; c++) {
    Cell one = cell_at(cell.s, 0, c);
    if (c == Q_NAME) cells_text(&q, name);
    else if (c == Q_TEXT) cells_text(&q, with_name(arena, one.s, text_or(name, S(""))));
    else if (c == Q_STATE && one.n == QUOTE_PENDING && p && p->whole) cells_int(&q, QUOTE_MISSING);
    else cells_put(&q, one);
  }
  cells_list(to, &q);
}

// A stored row as it's shown now; nothing if it's from someone ignored.
static bool fill(Cells *to, const People *p, AzaStr rows, uint32_t row, AzaStr readers) {
  if (cell_at(rows, row, C_KIND).n) { copy_row(to, rows, row); return true; }
  AzaStr sender = cell_at(rows, row, C_SENDER).s;
  if (p && map_has(&p->ignored, sender)) return false;
  AzaArena arena = {0};
  Named n = who_is(p, sender);
  Says says = (Says)cell_at(rows, row, C_SAYS).n;
  for (uint32_t c = 0; c < ROW_COLUMNS; c++) {
    Cell one = cell_at(rows, row, c);
    if (c == C_FLAGS) cells_int(to, (one.n & ~64) | n.twice << 6);
    else if (c == C_NAME) cells_text(to, n.name);
    else if (c == C_PICTURE) cells_text(to, n.picture);
    else if (c == C_TEXT && (says == SAYS_EVENT || says == SAYS_CALL)) cells_text(to, with_name(&arena, one.s, n.name));
    else if (c == C_REACTIONS && one.kind == CELL_BLOB && p && p->ignored.count) {
      Cells r = {.columns = 3};
      for (uint32_t i = 0; i < rows_count(one.s); i++) {
        Texts who = {0};
        AzaStr all = cell_at(one.s, i, 2).s, user;
        while (text_line(&all, &user)) if (!map_has(&p->ignored, user)) AZA_PUSH(&who, user);
        if (who.count) cells_put(&r, cell_at(one.s, i, 0)), cells_put(&r, cell_at(one.s, i, 1)), cells_text(&r, texts_joined(&arena, &who));
        free(who.items);
      }
      cells_list(to, &r);
    } else if (c == C_READERS && readers.at) cells_blob(to, readers);
    else if (c == C_REPLY || c == C_LATEST) fill_quote(to, &arena, p, one);
    else cells_put(to, one);
  }
  aza_arena_free(&arena);
  return true;
}

// The nearest row beyond a page, for what it says about the page's first or last: a finished buffer, none when there is none.
static bool beside(Reads *r, AzaStr me, int64_t room, int64_t at, bool after, AzaBuf *out) {
  AzaTxn *t = r->t;
  AzaKey under = {0};
  aza_key_u32(&under, (uint32_t)room);
  for (int tries = 0; tries < 16; tries++) {  // pages without a row are rare, and hardly ever follow one another
    AzaKey k;
    AzaWalk w = {0};
    key_page(&k, room, after ? at + 1 : at);
    bool is = after ? aza_walk_from(&w, t, T_PAGES, aza_key(&k)) : aza_walk_before(&w, t, T_PAGES, aza_key(&k));
    is = is && aza_starts(aza_walk_key(&w), aza_key(&under));
    Page p;
    if (is) at = aza_key_i64_at(aza_walk_key(&w), 4), memcpy(&p, aza_walk_value(&w).at, sizeof p);
    aza_walk_done(&w);
    if (!is) return false;
    if (p.flags & PAGE_FRESH) {
      if (!p.rows) continue;
      key_page(&k, room, at);
      AzaStr v = aza_get(t, T_EDGES, aza_key(&k));
      AzaBuf two = {0};
      bool found = v.length > 4 && unpress(&two, aza_from(v, 4), MOST_ROWS) && aza_le32(v.at) <= two.length;
      if (found) aza_add(out, after ? aza_upto(aza_all(&two), aza_le32(v.at)) : aza_from(aza_all(&two), aza_le32(v.at)));
      aza_free(&two);
      if (found) return true;
    }
    PageMade m;
    make(r, me, room, at, NULL, &m);
    uint32_t n = rows_count(aza_all(&m.rows));
    if (n) row_out(out, aza_all(&m.rows), after ? 0 : n - 1);
    page_made_free(&m);
    if (n) return true;
  }
  return false;
}

// Whose receipt is on which row: at the event's own, or the nearest shown before it, but not on what they said themselves.
static void readers_of(Reads *r, int64_t room, int64_t at, const People *p, AzaStr rows, Cells *out) {
  AZA_LIST(int64_t) places = {0};                             // of each row, once somebody's receipt lies in here
  for (size_t i = 0; p && i < p->receipts.count; i++) {
    const Seen *s = &p->receipts.items[i];  // the latest first
    if (page_of(s->seq) != at) continue;
    if (!places.count) for (uint32_t k = 0; k < rows_count(rows); k++) {
      int64_t seq = INT64_MAX;
      if (map_has(&p->ignored, cell_at(rows, k, C_SENDER).s) || !place_of(r->t, room, id_hash(cell_at(rows, k, C_EVENT).s), &seq)) seq = INT64_MAX;
      AZA_PUSH(&places, seq);
    }
    for (size_t k = places.count; k--;) {
      if (places.items[k] > s->seq) continue;
      if (!aza_same(cell_at(rows, (uint32_t)k, C_SENDER).s, s->user)) out[k].columns = 2, cells_text(&out[k], s->user), cells_int(&out[k], (int64_t)s->ts);
      break;
    }
  }
  free(places.items);
}

// ---- asked by the screens

typedef struct {
  Archive *a;
  AzaStr room, me, look, event;
  const int64_t *at;
  const double *heights;
  size_t count;
  int64_t below;
  Expected coming;
  AzaBuf *out;
  const People *people;
  uint64_t ts;
  Count *found;
} View;

static void table_blank(Cells *c, int64_t at) {
  cells_int(c, at), cells_int(c, COMING);
  for (int i = 2; i < 7; i++) cells_null(c);
}

static bool view_table(AzaTxn *t, void *of) {
  View *v = of;
  Cells c = {.columns = 7};
  int64_t room = room_number(t, v->room);
  AzaKey under = {0};
  aza_key_u32(&under, (uint32_t)room);
  AzaWalk w = {0};
  for (size_t i = 0; room && i < (v->at ? v->count : 1); i++) {  // all of them, or each by itself
    if (v->at && v->at[i] >= v->below) continue;
    int64_t from = v->at ? v->at[i] : INT64_MIN, to = v->at ? v->at[i] + 1 : v->below;
    int64_t next = v->coming.lo > from ? v->coming.lo : from, end = v->coming.hi < to ? v->coming.hi : to;
    AzaKey k;
    key_page(&k, room, from);
    for (bool on = aza_walk_from(&w, t, T_PAGES, aza_key(&k)); on && aza_starts(aza_walk_key(&w), aza_key(&under)); on = aza_walk_on(&w)) {
      int64_t at = aza_key_i64_at(aza_walk_key(&w), 4);
      if (at >= to) break;
      for (; next < at && next < end; next++) table_blank(&c, next);
      if (next <= at) next = at + 1;
      AzaStr value = aza_walk_value(&w), look = aza_from(value, sizeof(Page));
      Page p;
      memcpy(&p, value.at, sizeof p);
      cells_int(&c, at), cells_int(&c, p.flags & PAGE_FRESH);
      if (p.shaped) cells_int(&c, p.rows); else cells_null(&c);
      if ((p.shaped || p.flags & PAGE_SIGNED) && p.first != INT64_MIN) cells_int(&c, p.first); else cells_null(&c);
      if (p.shaped) cells_blob(&c, aza_bytes(p.shape, sizeof p.shape)); else cells_null(&c);
      if (p.height >= 0 && look.length) cells_real(&c, p.height), cells_text(&c, look); else cells_null(&c), cells_null(&c);
    }
    for (; next < end; next++) table_blank(&c, next);
  }
  aza_walk_done(&w);
  Changes u = {.bytes = *v->out};
  changes_begin(&u, true), changes_whole(&u, 0, &c);
  *v->out = u.bytes;
  return aza_txn_good(t);
}

bool archive_table(Archive *a, AzaStr room, int64_t below, const int64_t *only, size_t count, AzaBuf *out, AzaError *error) {
  View v = {.a = a, .room = room, .below = below, .at = only, .count = count, .out = out};
  // What's still to come has its place already, as long as it isn't here.
  pthread_mutex_lock(&a->lock);
  const People *p = map_get(&a->people, room);
  const Expected *e = map_get(&a->expected, room);
  if (e && e->lo < e->hi && !(p && p->whole)) v.coming = (Expected){page_of(e->lo), page_of(e->hi - 1) + 1};
  pthread_mutex_unlock(&a->lock);
  return aza_keep_read(a->db, view_table, &v, error);
}

static bool view_pages(AzaTxn *t, void *of) {
  View *v = of;
  Changes u = {.bytes = *v->out};
  changes_begin(&u, true);
  int64_t room = room_number(t, v->room);
  Cells about = {.columns = 3};
  Reads r = {.t = t};
  const People *p = v->people;
  for (size_t i = 0; room && i < v->count; i++) {
    int64_t at = v->at[i];
    AzaBuf rows = {0}, side[2] = {0};
    bool over = false;
    for (size_t k = 0; p && k < p->pages.count; k++) over |= p->pages.items[k] == at;
    if (over || !stored_rows(t, room, at, &rows)) {
      PageMade m;
      make(&r, v->me, room, at, over ? p : NULL, &m);
      aza_free(&rows), rows = m.rows, m.rows = (AzaBuf){0}, page_made_free(&m);
    }
    Cells all = {.columns = ROW_COLUMNS};
    uint32_t n = rows_count(aza_all(&rows));
    // Receipts can lie on the rows beside it too, as those are shown.
    bool before = beside(&r, v->me, room, at, false, &side[0]) && fill(&all, p, aza_all(&side[0]), 0, AZA_NONE);
    Cells *readers = AZA_ARRAY(Cells, n + 1);
    readers_of(&r, room, at, p, aza_all(&rows), readers);
    for (uint32_t k = 0; k < n; k++) {
      AzaBuf who = {0};
      if (readers[k].kinds.length) cells_out(&who, &readers[k]);
      fill(&all, p, aza_all(&rows), k, who.length ? aza_all(&who) : AZA_NONE);
      cells_free(&readers[k]), aza_free(&who);
    }
    free(readers);
    bool after = beside(&r, v->me, room, at, true, &side[1]) && fill(&all, p, aza_all(&side[1]), 0, AZA_NONE);
    cells_int(&about, at), cells_int(&about, before), cells_int(&about, after);
    changes_whole(&u, (uint32_t)i, &all);
    aza_free(&rows), aza_free(&side[0]), aza_free(&side[1]);
  }
  if (room) changes_whole(&u, 100, &about);
  cells_free(&about), reads_done(&r);
  *v->out = u.bytes;
  return aza_txn_good(t);
}

bool archive_pages(Archive *a, AzaStr me, AzaStr room, const int64_t *at, size_t count, AzaBuf *out, AzaError *error) {
  const People *p = people_of(a, room);
  bool good = aza_keep_read(a->db, view_pages, &(View){.a = a, .me = me, .room = room, .at = at, .count = count, .out = out, .people = p}, error);
  if (p) aza_snap_drop(p);
  return good;
}

static int64_t page_first(Reads *r, int64_t room, int64_t at) {
  Events one = {0};
  events_between(r, room, page_start(at), page_start(at + 1), &one);
  int64_t ts = one.count ? (int64_t)one.items[0]->ts : INT64_MIN;
  events_free(&one);
  return ts;
}
static bool view_find(AzaTxn *t, void *of) {
  View *v = of;
  int64_t room = room_number(t, v->room), seq;
  if (!room) return aza_txn_good(t);
  if (v->event.at) {
    if (place_of(t, room, id_hash(v->event), &seq)) *v->found = (Count){true, (uint64_t)page_of(seq)};
    return aza_txn_good(t);
  }
  AzaKey k = {0}, under = {0};
  aza_key_u32(&under, (uint32_t)room), aza_key_u32(&k, (uint32_t)room), aza_key_u64(&k, UINT64_MAX), aza_key_u32(&k, 0);
  AzaWalk w = {0};
  Reads r = {.t = t};
  for (bool on = aza_walk_before(&w, t, T_PAGES, aza_key(&k)); on && aza_starts(aza_walk_key(&w), aza_key(&under)); on = aza_walk_back(&w)) {
    Page p;
    int64_t at = aza_key_i64_at(aza_walk_key(&w), 4);
    memcpy(&p, aza_walk_value(&w).at, sizeof p);
    if (!p.shaped && !(p.flags & PAGE_SIGNED)) p.first = page_first(&r, room, at);
    if (p.first == INT64_MIN || p.first > (int64_t)v->ts) continue;
    *v->found = (Count){true, (uint64_t)at};
    break;
  }
  aza_walk_done(&w), reads_done(&r);
  return aza_txn_good(t);
}
bool archive_find_page(Archive *a, AzaStr room, AzaStr event, uint64_t ts, Count *out, AzaError *error) {
  *out = (Count){0};
  return aza_keep_read(a->db, view_find, &(View){.room = room, .event = event, .ts = ts, .found = out}, error);
}

typedef struct { size_t count; int64_t *at; double *heights; AzaStr room, look; AzaArena arena; } Measured;
static bool write_measured(AzaTxn *t, void *of) {
  Measured *m = of;
  int64_t room = room_number(t, m->room);
  Page p;
  for (size_t i = 0; room && i < m->count; i++) if (page_get(t, room, m->at[i], &p) && p.flags & PAGE_FRESH) p.height = m->heights[i], page_put(t, room, m->at[i], &p, m->look);
  return aza_txn_good(t);
}
static void free_measured(void *of) {
  AzaArena arena = ((Measured *)of)->arena;
  aza_arena_free(&arena), free(of);
}
void archive_measured(Archive *a, AzaStr room, AzaStr look, const int64_t *at, const double *heights, size_t count) {
  Measured *m = AZA_NEW(Measured);
  m->count = count, m->room = aza_put_str(&m->arena, room), m->look = aza_put_str(&m->arena, look);
  m->at = AZA_PUTS(&m->arena, int64_t, count), m->heights = AZA_PUTS(&m->arena, double, count);
  memcpy(m->at, at, count * sizeof *at), memcpy(m->heights, heights, count * sizeof *heights);
  aza_keep_write_lazy(a->db, write_measured, m, free_measured);
}

typedef struct { AzaStr room, id; Events *out; } OneEvent;
static bool view_about(AzaTxn *t, void *of) {
  OneEvent *k = of;
  int64_t room = room_number(t, k->room);
  Reads r = {.t = t};
  if (room) folded_onto(&(Making){.reads = &r, .room = room}, k->id, k->out);
  reads_done(&r);
  return aza_txn_good(t);
}
bool archive_about(Archive *a, AzaStr room, AzaStr id, Events *out, AzaError *error) { return aza_keep_read(a->db, view_about, &(OneEvent){room, id, out}, error); }

// ---- made in the background

typedef struct { Archive *a; AzaArena *arena; AzaStr me, first; uint32_t count; bool ends; Mades *out; } Index;

static int64_t newest_page(AzaTxn *t, int64_t room) {
  AzaKey k = {0};
  aza_key_u32(&k, (uint32_t)room), aza_key_u64(&k, UINT64_MAX), aza_key_u32(&k, 0);
  AzaWalk w = {0};
  int64_t at = aza_walk_before(&w, t, T_PAGES, aza_key(&k)) ? aza_key_i64_at(aza_walk_key(&w), 4) : 0;
  aza_walk_done(&w);
  return at;
}
static bool index_some(AzaTxn *t, void *of) {
  Index *k = of;
  int64_t first = k->first.at ? room_number(t, k->first) : 0;
  for (int look = first ? 0 : 1; look < 2 && !k->out->count; look++) {  // the chat that is open before the others, the latest of each first
    AZA_LIST(Expected) wanted = {0};                          // room and page
    AzaWalk w = {0};
    AzaKey end = {0};
    aza_key_u64(&end, UINT64_MAX), aza_key_u64(&end, UINT64_MAX);
    for (bool on = aza_walk_before(&w, t, T_STALE, aza_key(&end)); on && wanted.count < k->count; on = aza_walk_back(&w)) {
      AzaStr key = aza_walk_key(&w);
      int64_t at = aza_key_i64_at(key, 0), room = aza_be32(key.at + 8);
      if ((!look && room != first) || (!k->ends && at >= newest_page(t, room) - 1)) continue;
      AZA_PUSH(&wanted, ((Expected){room, at}));
    }
    aza_walk_done(&w);
    for (size_t i = 0; i < wanted.count && aza_txn_good(t); i++) {
      int64_t room = wanted.items[i].lo, at = wanted.items[i].hi;
      Reads r = {.t = t};
      PageMade m;
      if (at < newest_page(t, room) - 1) archive_pack(t, room, at);
      make(&r, k->me, room, at, NULL, &m), keep(t, room, at, &m);
      page_made_free(&m), reads_done(&r), looked_forget(k->a, room, at);
      AZA_PUSH(k->out, ((Made){room_id(t, k->arena, room), at}));
    }
    free(wanted.items);
  }
  return aza_txn_good(t);
}
bool archive_index(Archive *a, AzaArena *arena, AzaStr me, AzaStr first, uint32_t count, bool ends, Mades *out, AzaError *error) {
  return aza_keep_write(a->db, index_some, &(Index){a, arena, me, first, count, ends, out}, error);
}

// ---- small pictures

typedef struct { AzaArena *arena; AzaStr open; const Unpictureds *but; size_t most; Unpictureds *out; } Wanting;
typedef struct { int64_t room, at, first; AzaStr shape; bool open; } Pictureless;
static int open_first(const void *a, const void *b) {
  const Pictureless *x = a, *y = b;
  return x->open != y->open ? y->open - x->open : (x->first < y->first) - (x->first > y->first);
}
static void key_small(AzaKey *k, AzaStr source) { k->length = 0, aza_key_u64(k, (uint64_t)id_hash(source)); }

static bool view_unpictured(AzaTxn *t, void *of) {
  Wanting *k = of;
  int64_t open = k->open.at ? room_number(t, k->open) : 0;
  AZA_LIST(Pictureless) all = {0};
  AzaWalk w = {0};
  for (bool on = aza_walk_from(&w, t, T_PAGES, AZA_NONE); on; on = aza_walk_on(&w)) {
    Page p;
    memcpy(&p, aza_walk_value(&w).at, sizeof p);
    if (!(p.flags & PAGE_FRESH) || !p.shape[PICTURES]) continue;
    AzaStr shape = aza_bytes(p.shape, sizeof p.shape), key = aza_walk_key(&w);
    if (aza_same(aza_get(t, T_SMALL_FOR, key), shape)) continue;
    Pictureless one = {aza_be32(key.at), aza_key_i64_at(key, 4), p.first, shape, aza_be32(key.at) == open};
    bool known = false;
    for (size_t i = 0; k->but && i < k->but->count && !known; i++) known = k->but->items[i].room == one.room && k->but->items[i].at == one.at && aza_same(k->but->items[i].shape, shape);
    if (known) continue;
    one.shape = aza_put_str(k->arena, shape);
    AZA_PUSH(&all, one);
  }
  aza_walk_done(&w);
  if (all.count) qsort(all.items, all.count, sizeof *all.items, open_first);
  for (size_t i = 0; i < all.count && i < k->most; i++) {
    Unpictured u = {.room = all.items[i].room, .at = all.items[i].at, .shape = all.items[i].shape};
    AzaBuf rows = {0};
    stored_rows(t, u.room, u.at, &rows);
    for (uint32_t n = 0; n < rows_count(aza_all(&rows)); n++) {
      Says says = (Says)cell_at(aza_all(&rows), n, C_SAYS).n;
      AzaStr thumbnail = cell_at(aza_all(&rows), n, C_THUMBNAIL).s;
      AzaStr source = says == SAYS_VIDEO ? thumbnail : says == SAYS_IMAGE || says == SAYS_STICKER ? text_or(thumbnail, cell_at(aza_all(&rows), n, C_SOURCE).s) : AZA_NONE;
      if (cell_at(aza_all(&rows), n, C_KIND).n || !source.at || texts_have(&u.missing, source)) continue;
      AzaKey key;
      key_small(&key, source);
      if (!aza_has(t, T_SMALL, aza_key(&key))) AZA_PUSH(&u.missing, aza_put_str(k->arena, source));
    }
    texts_sort(&u.missing);
    AZA_PUSH(k->out, u);
    aza_free(&rows);
  }
  free(all.items);
  return aza_txn_good(t);
}
bool archive_unpictured(Archive *a, AzaArena *arena, AzaStr open, const Unpictureds *but, size_t most, Unpictureds *out, AzaError *error) {
  return aza_keep_read(a->db, view_unpictured, &(Wanting){arena, open, but, most, out}, error);
}

typedef struct { const Unpictured *page; const Small *pictures; size_t count; bool all; } Pictured;
static bool write_pictured(AzaTxn *t, void *of) {
  Pictured *k = of;
  AzaKey key;
  for (size_t i = 0; i < k->count; i++) key_small(&key, k->pictures[i].source), aza_set(t, T_SMALL, aza_key(&key), k->pictures[i].bytes);
  if (k->all) key_page(&key, k->page->room, k->page->at), aza_set(t, T_SMALL_FOR, aza_key(&key), k->page->shape);
  return aza_txn_good(t);
}
bool archive_pictured(Archive *a, const Unpictured *page, const Small *pictures, size_t count, bool all, AzaError *error) {
  return aza_keep_write(a->db, write_pictured, &(Pictured){page, pictures, count, all}, error);
}

typedef struct { AzaArena *arena; AzaStr source, *out; } OneSmall;
static bool view_small(AzaTxn *t, void *of) {
  OneSmall *k = of;
  AzaKey key;
  key_small(&key, k->source);
  AzaStr v = aza_get(t, T_SMALL, aza_key(&key));
  if (v.length) *k->out = aza_put_str(k->arena, v);
  return aza_txn_good(t);
}
bool archive_small(Archive *a, AzaArena *arena, AzaStr source, AzaStr *out, AzaError *error) {
  *out = AZA_NONE;
  return aza_keep_read(a->db, view_small, &(OneSmall){arena, source, out}, error);
}
