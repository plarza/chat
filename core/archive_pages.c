// A chat as it's shown, ready made and on disk: a page for every 256 places of its history.
//
// - Page `at` holds the events from `at << 8` up to the next, so any page is made without the ones before it, a message is found in its page by
//   its place alone, and history that comes later fills its own pages.
// - A page's rows (says.h, ROW_COLUMNS) are the events there that show, with what is folded onto them from anywhere in the chat and what they
//   quote. Who people are, and whose receipts lie there, is added as it's read (`People`): names change, pages don't.
// - `pages` says which there are, how many rows each has, when it begins and what it takes to guess its height at any width (`shape`), then its
//   real height once it was laid out. Reading that table is all it takes to open a chat of any length.
// - `links` is where everything about an event is: what's folded onto it, and what quotes it.
// - Storing an event marks the pages it shows in as stale, in the same transaction. A stale page is made again in the background
//   (`archive_index`), or by whoever reads it first.

#include <math.h>
#include <stdlib.h>

#include "../.deps/protocol/c/base/snap.h"
#include "../.deps/protocol/c/base/unicode.h"
#include "archive_inside.h"
#include "pack.h"

enum {
  FORM = 3,           // changes with what a stored row looks like: pages made before are made again
  COMING = 2,         // what the table says for `fresh` of a page none of whose events are here yet
  MOST_ROWS = 1 << 26,
};
#define WHO "\uE000"  // stands for the sender's name in what a stored row says
// The columns of a row that are looked into here.
enum { C_KIND = 1, C_TS, C_FLAGS, C_EVENT, C_SENDER = 6, C_NAME, C_PICTURE, C_SAYS, C_TEXT, C_FILE = 12, C_SOURCE, C_THUMBNAIL, C_WIDTH = 17, C_HEIGHT, C_REACTIONS = 23, C_READERS, C_REPLY, C_LATEST = 28 };
enum { Q_STATE = 1, Q_SENDER, Q_NAME, Q_TEXT };

// ---- made from its events

typedef struct {
  Reads *reads;
  AzaDb *db;
  int64_t room;
  const People *over;  // what was done here that isn't there yet; may be NULL
  Events events;       // of the page
  Events about;        // what's folded onto those that show
  Map ids;             // of `events`
} Making;

static const Event *as_shown(const Making *m, AzaQuery *q, int column) {
  const Event *e = read_event(m->reads, q, column);
  if (!e || e->rec.redacted_by.at || !m->over || !map_has(&m->over->gone, e->id)) return e;
  Record rec = e->rec;
  rec.redacted_by = S("local");
  const Event *gone = event_new(&rec);
  aza_snap_drop(e);
  return gone;
}

static void folded_onto(const Making *m, AzaStr id, Events *out) {
  AzaQuery *q = aza_query(m->db, "SELECT e.room, e.seq, e.v FROM links l JOIN events e ON e.room = l.room AND e.seq = l.seq WHERE l.room = ?1 AND l.target = ?2 AND l.folds = 1 ORDER BY l.seq", "ii", m->room, id_hash(id));
  while (aza_next(q)) {
    const Event *e = as_shown(m, q, 0);
    if (e) AZA_PUSH(out, e);
  }
  if (m->over) for (size_t i = 0; i < m->over->pending.count; i++) {
    AzaStr how, to;
    if (event_relates(m->over->pending.items[i], &how, &to) && aza_same(to, id)) AZA_PUSH(out, aza_snap_hold(m->over->pending.items[i]));
  }
}

static const Event *find_event(const Making *m, AzaStr id) {
  const Event *e = map_get(&m->ids, id);
  for (size_t i = 0; i < m->about.count && !e; i++) if (aza_same(m->about.items[i]->id, id)) e = m->about.items[i];
  if (e) return aza_snap_hold(e);
  AzaQuery *q = aza_query(m->db, "SELECT room, seq, v FROM events WHERE h = ?1 AND room = ?2", "ii", id_hash(id), m->room);
  while (aza_next(q)) {
    const Event *one = e ? NULL : as_shown(m, q, 0);
    if (one && aza_same(one->id, id)) e = one;
    else if (one) aza_snap_drop(one);
  }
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

static void make(AzaDb *db, Reads *reads, AzaStr me, int64_t room, int64_t at, const People *over, AzaBuf *out, Count *ts) {
  Making m = {.reads = reads, .db = db, .room = room, .over = over};
  AzaQuery *q = aza_query(db, "SELECT room, seq, v FROM events WHERE room = ?1 AND seq >= ?2 AND seq < ?3 ORDER BY seq", "iii", room, page_start(at), page_start(at + 1));
  while (aza_next(q)) {
    const Event *e = as_shown(&m, q, 0);
    if (e) AZA_PUSH(&m.events, e);
  }
  *ts = m.events.count ? (Count){true, m.events.items[0]->ts} : (Count){0};
  Events shown = {0};
  for (size_t i = 0; i < m.events.count; i++) {
    const Event *e = m.events.items[i];
    map_put(&m.ids, e->id, (void *)e);
    if (event_shown(e) && !event_thread(e).at) AZA_PUSH(&shown, e);
  }
  for (size_t i = 0; i < shown.count; i++) folded_onto(&m, shown.items[i]->id, &m.about);
  Map folds = {0};
  folds_add(&folds, &shown, &m.about);
  Teller t = {.me = me, .who = nobody, .quote = quote_there, .call = no_call, .of = &m};
  Cells all = {.columns = ROW_COLUMNS};
  for (size_t i = 0; i < shown.count; i++) {
    AzaArena arena = {0};
    Message one;
    message_event(&t, &arena, shown.items[i], map_get(&folds, shown.items[i]->id), &one);
    const Row *row = message_row(&t, &arena, &one);
    cells_more(&all, row->cells);
    aza_snap_drop(row), aza_arena_free(&arena);
  }
  cells_out(out, &all), cells_free(&all);
  free(shown.items), map_free(&folds, folds_free), map_free(&m.ids, NULL);
  events_free(&m.events), events_free(&m.about);
}

static void copy_row(Cells *to, AzaStr rows, uint32_t row) {
  for (uint32_t c = 0; c < ROW_COLUMNS; c++) cells_put(to, cell_at(rows, row, c));
}

// ---- how much room it takes, whatever the width: little-endian u16s

enum { MESSAGES, GROUPS, NOTICES, DAYS, TEXTS, QUOTES, REACTIONS, PICTURES, TALL, CARDS, LINES, SHAPE = LINES + 8 };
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

static void pressed_row(AzaBuf *out, AzaStr rows, uint32_t row) {
  Cells c = {.columns = ROW_COLUMNS};
  AzaBuf one = {0};
  copy_row(&c, rows, row);
  cells_out(&one, &c), squeeze(out, aza_all(&one));
  cells_free(&c), aza_free(&one);
}

static void keep(AzaDb *db, int64_t room, int64_t at, AzaStr rows, Count ts) {
  AzaBuf first = {0}, last = {0}, all = {0};
  uint32_t n = rows_count(rows);
  if (n) pressed_row(&first, rows, 0), pressed_row(&last, rows, n - 1);
  squeeze(&all, rows);
  uint16_t shape[SHAPE];
  shape_of(rows, shape);
  AzaValue v[] = {aza_value_int(room), aza_value_int(at), n ? aza_value_blob(aza_all(&first)) : (AzaValue){0}, n ? aza_value_blob(aza_all(&last)) : (AzaValue){0}, aza_value_blob(aza_all(&all))};
  aza_sql_values(db, "INSERT OR REPLACE INTO page_rows (room, at, first, last, v) VALUES (?1, ?2, ?3, ?4, ?5)", v, 5);
  // What it was measured to be holds only for what it was.
  AzaValue p[] = {v[0], v[1], aza_value_int(n), ts.is ? aza_value_int((int64_t)ts.n) : (AzaValue){0}, aza_value_blob(aza_bytes(shape, sizeof shape))};
  aza_sql_values(db, "UPDATE pages SET fresh = 1, linked = 1, rows = ?3, ts = ?4, shape = ?5, height = NULL WHERE room = ?1 AND at = ?2", p, 5);
  aza_free(&first), aza_free(&last), aza_free(&all);
}

static void stale(AzaDb *db, int64_t room, int64_t id) {  // the pages where an event shows, or is quoted
  aza_sql(db, "UPDATE pages SET fresh = 0 WHERE room = ?1 AND fresh = 1 AND at IN (SELECT seq >> 8 FROM events WHERE h = ?2 AND room = ?1)", "ii", room, id);
  aza_sql(db, "UPDATE pages SET fresh = 0 WHERE room = ?1 AND fresh = 1 AND at IN (SELECT seq >> 8 FROM links WHERE room = ?1 AND target = ?2 AND folds = 0)", "ii", room, id);
}

void pages_link(AzaDb *db, int64_t room, int64_t seq, const Abouts *about) {
  for (size_t i = 0; i < about->count; i++) {
    int64_t target = id_hash(about->items[i].id), folds = about->items[i].changes;
    bool new = aza_sql(db, "INSERT OR IGNORE INTO links (room, target, folds, seq) VALUES (?1, ?2, ?3, ?4)", "iiii", room, target, folds, seq);
    if (new || folds) stale(db, room, target);
  }
}

void pages_stored(AzaDb *db, int64_t room, const int64_t *seqs, const int64_t *ids, const Abouts *about, size_t count) {
  int64_t last = INT64_MIN;
  for (size_t i = 0; i < count; i++) {
    if (!i || page_of(seqs[i]) != last) aza_sql(db, "INSERT INTO pages (room, at) VALUES (?1, ?2) ON CONFLICT DO UPDATE SET fresh = 0", "ii", room, last = page_of(seqs[i]));
    pages_link(db, room, seqs[i], &about[i]);
    if (aza_one_int(db, 0, "SELECT 1 FROM links WHERE room = ?1 AND target = ?2 LIMIT 1", "ii", room, ids[i]))
      aza_sql(db, "UPDATE pages SET fresh = 0 WHERE room = ?1 AND fresh = 1 AND at IN (SELECT seq >> 8 FROM links WHERE room = ?1 AND target = ?2 AND folds = 0)", "ii", room, ids[i]);
  }
}

void pages_changed(AzaDb *db, int64_t room, const Event *e) {
  AzaArena arena = {0};
  Abouts about = {0};
  event_about(e, &arena, &about);
  stale(db, room, id_hash(e->id));
  for (size_t i = 0; i < about.count; i++) stale(db, room, id_hash(about.items[i].id));
  free(about.items), aza_arena_free(&arena);
}

void pages_cleared(AzaDb *db, AzaStr room) {
  aza_sql(db, "DELETE FROM pages WHERE room = (SELECT n FROM rooms WHERE id = ?1)", "s", room);
  aza_sql(db, "DELETE FROM page_rows WHERE room = (SELECT n FROM rooms WHERE id = ?1)", "s", room);
  aza_sql(db, "DELETE FROM links WHERE room = (SELECT n FROM rooms WHERE id = ?1)", "s", room);
}

static bool new_form(AzaDb *db, void *of) {
  AzaArena arena = {0};
  AzaStr was = aza_one_str(db, &arena, "SELECT v FROM meta WHERE k = 'pages'", "");
  if (!was.at || unpack_int(&(Unpack){.rest = was}) != FORM) {
    aza_sql(db, "UPDATE pages SET fresh = 0 WHERE fresh = 1", "");
    aza_sql(db, "INSERT OR REPLACE INTO meta (k, v) VALUES ('pages', ?1)", "b", ((AzaStr){(char[]){FORM}, 1}));
  }
  aza_arena_free(&arena);
  (void)of;
  return aza_db_good(db);
}
bool pages_form(Archive *a, AzaError *error) { return aza_write(a->db, new_form, NULL, error); }

static bool stored_rows(AzaDb *db, int64_t room, int64_t at, AzaBuf *out) {
  AzaQuery *q = aza_query(db, "SELECT r.v FROM page_rows r JOIN pages p USING (room, at) WHERE r.room = ?1 AND r.at = ?2 AND p.fresh = 1", "ii", room, at);
  if (!aza_next(q)) return false;
  bool good = unsqueeze(out, aza_col_str(q, 0), MOST_ROWS);
  aza_done(q);
  return good;
}

void page_rows(Archive *a, AzaDb *db, Reads *r, int64_t room, int64_t at, AzaBuf *out) {
  (void)a;
  Count ts;
  if (!stored_rows(db, room, at, out)) make(db, r, S(""), room, at, NULL, out, &ts);  // whose it is says nothing about what it is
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
  map_free(&a->people, NULL), map_free(&a->expected, free);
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
static bool beside(AzaDb *db, Reads *r, AzaStr me, int64_t room, int64_t at, bool after, AzaBuf *out) {
  static const char *const sql[] = {
    "SELECT p.at, p.fresh, r.last FROM pages p LEFT JOIN page_rows r USING (room, at) WHERE p.room = ?1 AND p.at < ?2 ORDER BY p.at DESC LIMIT 1",
    "SELECT p.at, p.fresh, r.first FROM pages p LEFT JOIN page_rows r USING (room, at) WHERE p.room = ?1 AND p.at > ?2 ORDER BY p.at LIMIT 1"};
  for (int tries = 0; tries < 16; tries++) {  // pages without a row are rare, and hardly ever follow one another
    AzaQuery *q = aza_query(db, sql[after], "ii", room, at);
    if (!aza_next(q)) return false;
    at = aza_col_int(q, 0);
    bool fresh = aza_col_int(q, 1) == 1, found = fresh && !aza_col_null(q, 2) && unsqueeze(out, aza_col_str(q, 2), MOST_ROWS);
    aza_done(q);
    if (found) return true;
    if (fresh) continue;
    AzaBuf rows = {0};
    Count ts;
    make(db, r, me, room, at, NULL, &rows, &ts);
    uint32_t n = rows_count(aza_all(&rows));
    if (n) {
      Cells c = {.columns = ROW_COLUMNS};
      copy_row(&c, aza_all(&rows), after ? 0 : n - 1);
      cells_out(out, &c), cells_free(&c);
    }
    aza_free(&rows);
    if (n) return true;
  }
  return false;
}

// Whose receipt is on which row: at the event's own, or the nearest shown before it, but not on what they said themselves.
static void readers_of(AzaDb *db, Reads *r, int64_t room, int64_t at, const People *p, AzaStr rows, Cells *out) {
  Map index = {0};  // event → its row + 1
  for (size_t i = 0; p && i < p->receipts.count; i++) {
    const Seen *s = &p->receipts.items[i];  // the latest first
    if (page_of(s->seq) != at) continue;
    if (!index.count) for (uint32_t k = 0; k < rows_count(rows); k++) if (!map_has(&p->ignored, cell_at(rows, k, C_SENDER).s)) map_put(&index, cell_at(rows, k, C_EVENT).s, (void *)(uintptr_t)(k + 1));
    AzaQuery *q = aza_query(db, "SELECT room, seq, v FROM events WHERE room = ?1 AND seq <= ?2 AND seq >= ?3 ORDER BY seq DESC", "iii", room, s->seq, page_start(at));
    while (aza_next(q)) {
      const Event *e = read_event(r, q, 0);
      size_t row = e && e->id.length ? (size_t)map_get(&index, e->id) : 0;
      if (e) aza_snap_drop(e);
      if (!row) continue;
      if (!aza_same(cell_at(rows, (uint32_t)row - 1, C_SENDER).s, s->user)) out[row - 1].columns = 2, cells_text(&out[row - 1], s->user), cells_int(&out[row - 1], (int64_t)s->ts);
      aza_done(q);
      break;
    }
  }
  map_free(&index, NULL);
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

static bool view_table(AzaDb *db, void *of) {
  View *v = of;
  Cells c = {.columns = 7};
  int64_t room = room_number(db, v->room);
  for (size_t i = 0; room && i < (v->at ? v->count : 1); i++) {  // all of them, or each by itself
    if (v->at && v->at[i] >= v->below) continue;
    int64_t from = v->at ? v->at[i] : INT64_MIN, to = v->at ? v->at[i] + 1 : v->below;
    int64_t next = v->coming.lo > from ? v->coming.lo : from, end = v->coming.hi < to ? v->coming.hi : to;
    AzaQuery *q = aza_query(db, "SELECT at, fresh, rows, ts, shape, height, look FROM pages WHERE room = ?1 AND at < ?2 AND at >= ?3 ORDER BY at", "iii", room, to, from);
    while (aza_next(q)) {
      int64_t at = aza_col_int(q, 0);
      for (; next < at && next < end; next++) table_blank(&c, next);
      if (next <= at) next = at + 1;
      for (int k = 0; k < 7; k++) {
        AzaValue one = aza_col(q, k);
        if (one.kind == AZA_VALUE_INT) cells_int(&c, one.integer);
        else if (one.kind == AZA_VALUE_REAL) cells_real(&c, one.real);
        else if (one.kind == AZA_VALUE_TEXT) cells_text(&c, one.bytes);
        else if (one.kind == AZA_VALUE_BLOB) cells_blob(&c, one.bytes);
        else cells_null(&c);
      }
    }
    for (; next < end; next++) table_blank(&c, next);
  }
  Changes u = {.bytes = *v->out};
  changes_begin(&u, true), changes_whole(&u, 0, &c);
  *v->out = u.bytes;
  return aza_db_good(db);
}

bool archive_table(Archive *a, AzaStr room, int64_t below, const int64_t *only, size_t count, AzaBuf *out, AzaError *error) {
  View v = {.a = a, .room = room, .below = below, .at = only, .count = count, .out = out};
  // What's still to come has its place already, as long as it isn't here.
  pthread_mutex_lock(&a->lock);
  const People *p = map_get(&a->people, room);
  const Expected *e = map_get(&a->expected, room);
  if (e && e->lo < e->hi && !(p && p->whole)) v.coming = (Expected){page_of(e->lo), page_of(e->hi - 1) + 1};
  pthread_mutex_unlock(&a->lock);
  return aza_read(a->db, NULL, view_table, &v, error);
}

static bool view_pages(AzaDb *db, void *of) {
  View *v = of;
  Changes u = {.bytes = *v->out};
  changes_begin(&u, true);
  int64_t room = room_number(db, v->room);
  Cells about = {.columns = 3};
  Reads r = reads_from(v->a, db);
  const People *p = v->people;
  for (size_t i = 0; room && i < v->count; i++) {
    int64_t at = v->at[i];
    AzaBuf rows = {0}, side[2] = {0};
    Count ts;
    bool over = false;
    for (size_t k = 0; p && k < p->pages.count; k++) over |= p->pages.items[k] == at;
    if (over || !stored_rows(db, room, at, &rows)) aza_clear(&rows), make(db, &r, v->me, room, at, over ? p : NULL, &rows, &ts);
    Cells all = {.columns = ROW_COLUMNS};
    uint32_t n = rows_count(aza_all(&rows));
    // Receipts can lie on the rows beside it too, as those are shown.
    bool before = beside(db, &r, v->me, room, at, false, &side[0]) && fill(&all, p, aza_all(&side[0]), 0, AZA_NONE);
    Cells *readers = AZA_ARRAY(Cells, n + 1);
    readers_of(db, &r, room, at, p, aza_all(&rows), readers);
    for (uint32_t k = 0; k < n; k++) {
      AzaBuf who = {0};
      if (readers[k].kinds.length) cells_out(&who, &readers[k]);
      fill(&all, p, aza_all(&rows), k, who.length ? aza_all(&who) : AZA_NONE);
      cells_free(&readers[k]), aza_free(&who);
    }
    free(readers);
    bool after = beside(db, &r, v->me, room, at, true, &side[1]) && fill(&all, p, aza_all(&side[1]), 0, AZA_NONE);
    cells_int(&about, at), cells_int(&about, before), cells_int(&about, after);
    changes_whole(&u, (uint32_t)i, &all);
    aza_free(&rows), aza_free(&side[0]), aza_free(&side[1]);
  }
  if (room) changes_whole(&u, 100, &about);
  cells_free(&about), reads_done(&r);
  *v->out = u.bytes;
  return aza_db_good(db);
}

bool archive_pages(Archive *a, AzaStr me, AzaStr room, const int64_t *at, size_t count, AzaBuf *out, AzaError *error) {
  const People *p = people_of(a, room);
  bool good = aza_read(a->db, NULL, view_pages, &(View){.a = a, .me = me, .room = room, .at = at, .count = count, .out = out, .people = p}, error);
  if (p) aza_snap_drop(p);
  return good;
}

static bool view_find(AzaDb *db, void *of) {
  View *v = of;
  int64_t room = room_number(db, v->room);
  if (!room) return aza_db_good(db);
  AzaQuery *q = v->event.at ? aza_query(db, "SELECT seq >> 8 FROM events WHERE h = ?1 AND room = ?2", "ii", id_hash(v->event), room)
    : aza_query(db, "SELECT at FROM pages WHERE room = ?1 AND ts <= ?2 ORDER BY at DESC LIMIT 1", "ii", room, (int64_t)v->ts);
  if (aza_next(q)) *v->found = (Count){true, (uint64_t)aza_col_int(q, 0)}, aza_done(q);
  return aza_db_good(db);
}
bool archive_find_page(Archive *a, AzaStr room, AzaStr event, uint64_t ts, Count *out, AzaError *error) {
  *out = (Count){0};
  return aza_read(a->db, NULL, view_find, &(View){.room = room, .event = event, .ts = ts, .found = out}, error);
}

typedef struct { size_t count; int64_t *at; double *heights; AzaStr room, look; AzaArena arena; } Measured;
static bool write_measured(AzaDb *db, void *of) {
  Measured *m = of;
  int64_t room = room_number(db, m->room);
  for (size_t i = 0; room && i < m->count; i++)
    aza_sql(db, "UPDATE pages SET height = ?3, look = ?4 WHERE room = ?1 AND at = ?2 AND fresh = 1", "iids", room, m->at[i], m->heights[i], m->look);
  return aza_db_good(db);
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
  aza_write_lazy(a->db, write_measured, m, free_measured);
}

typedef struct { Archive *a; AzaStr room, id; Events *out; } OneEvent;
static bool view_about(AzaDb *db, void *of) {
  OneEvent *k = of;
  int64_t room = room_number(db, k->room);
  Reads r = reads_from(k->a, db);
  if (room) folded_onto(&(Making){.reads = &r, .db = db, .room = room}, k->id, k->out);
  reads_done(&r);
  return aza_db_good(db);
}
bool archive_about(Archive *a, AzaStr room, AzaStr id, Events *out, AzaError *error) { return aza_read(a->db, NULL, view_about, &(OneEvent){a, room, id, out}, error); }

// ---- made in the background

typedef struct { Archive *a; AzaArena *arena; AzaStr me, first; uint32_t count; bool ends; Mades *out; } Index;

static bool index_some(AzaDb *db, void *of) {
  Index *k = of;
  typedef struct { int64_t room, at; bool linked; } Wanted;
  AZA_LIST(Wanted) wanted = {0};
  int64_t room = k->first.at ? room_number(db, k->first) : 0, ends = k->ends;
  for (int look = room ? 0 : 1; look < 2 && !wanted.count; look++) {
    AzaQuery *q = look ? aza_query(db, "SELECT room, at, linked FROM pages p WHERE fresh = 0 AND (?2 OR at < (SELECT max(at) FROM pages q WHERE q.room = p.room) - 1) ORDER BY at DESC LIMIT ?1", "ii", (int64_t)k->count, ends)
      : aza_query(db, "SELECT room, at, linked FROM pages WHERE room = ?1 AND fresh = 0 AND (?3 OR at < (SELECT max(at) FROM pages WHERE room = ?1) - 1) ORDER BY at DESC LIMIT ?2", "iii", room, (int64_t)k->count, ends);
    while (aza_next(q)) AZA_PUSH(&wanted, ((Wanted){aza_col_int(q, 0), aza_col_int(q, 1), aza_col_int(q, 2) == 1}));
  }
  for (size_t i = 0; i < wanted.count; i++) {
    Wanted w = wanted.items[i];
    Reads r = reads_from(k->a, db);
    if (!w.linked) {
      Events all = {0};
      add_events(&r, aza_query(db, "SELECT room, seq, v FROM events WHERE room = ?1 AND seq >= ?2 AND seq < ?3", "iii", w.room, page_start(w.at), page_start(w.at + 1)), 0, &all);
      for (size_t n = 0; n < all.count; n++) {
        AzaArena arena = {0};
        Abouts about = {0};
        event_about(all.items[n], &arena, &about);
        pages_link(db, w.room, all.items[n]->rec.seq, &about);
        free(about.items), aza_arena_free(&arena);
      }
      events_free(&all);
    }
    AzaBuf rows = {0};
    Count ts;
    make(db, &r, k->me, w.room, w.at, NULL, &rows, &ts);
    keep(db, w.room, w.at, aza_all(&rows), ts);
    aza_free(&rows), reads_done(&r);
    AZA_PUSH(k->out, ((Made){aza_one_str(db, k->arena, "SELECT id FROM rooms WHERE n = ?1", "i", w.room), w.at}));
  }
  free(wanted.items);
  return aza_db_good(db);
}
bool archive_index(Archive *a, AzaArena *arena, AzaStr me, AzaStr first, uint32_t count, bool ends, Mades *out, AzaError *error) {
  return aza_write(a->db, index_some, &(Index){a, arena, me, first, count, ends, out}, error);
}

// ---- small pictures

typedef struct { AzaArena *arena; AzaStr open; const Unpictureds *but; size_t most; Unpictureds *out; } Wanting;

static bool view_unpictured(AzaDb *db, void *of) {
  Wanting *k = of;
  int64_t open = k->open.at ? room_number(db, k->open) : 0;
  // Bytes 14 and 15 of a shape say how many pictures there are.
  AzaQuery *q = aza_query(db, "SELECT p.room, p.at, p.shape FROM pages p LEFT JOIN previewed d ON d.room = p.room AND d.at = p.at AND d.shape = p.shape "
                              "WHERE p.fresh = 1 AND substr(p.shape, 15, 2) <> x'0000' AND d.at IS NULL ORDER BY p.room IS ?1 DESC, p.ts DESC", "i", open);
  size_t first = k->out->count;
  while (aza_next(q)) {
    Unpictured u = {.room = aza_col_int(q, 0), .at = aza_col_int(q, 1), .shape = aza_col_str(q, 2)};
    bool known = false;
    for (size_t i = 0; k->but && i < k->but->count && !known; i++) known = k->but->items[i].room == u.room && k->but->items[i].at == u.at && aza_same(k->but->items[i].shape, u.shape);
    if (known) continue;
    u.shape = aza_put_str(k->arena, u.shape);
    AZA_PUSH(k->out, u);
    if (k->out->count - first == k->most) { aza_done(q); break; }
  }
  for (size_t i = first; i < k->out->count; i++) {
    Unpictured *u = &k->out->items[i];
    AzaBuf rows = {0};
    stored_rows(db, u->room, u->at, &rows);
    for (uint32_t n = 0; n < rows_count(aza_all(&rows)); n++) {
      Says says = (Says)cell_at(aza_all(&rows), n, C_SAYS).n;
      AzaStr thumbnail = cell_at(aza_all(&rows), n, C_THUMBNAIL).s;
      AzaStr source = says == SAYS_VIDEO ? thumbnail : says == SAYS_IMAGE || says == SAYS_STICKER ? text_or(thumbnail, cell_at(aza_all(&rows), n, C_SOURCE).s) : AZA_NONE;
      if (cell_at(aza_all(&rows), n, C_KIND).n || !source.at || texts_have(&u->missing, source)) continue;
      if (!aza_one_int(db, 0, "SELECT 1 FROM previews WHERE k = ?1", "i", id_hash(source))) AZA_PUSH(&u->missing, aza_put_str(k->arena, source));
    }
    texts_sort(&u->missing);
    aza_free(&rows);
  }
  return aza_db_good(db);
}
bool archive_unpictured(Archive *a, AzaArena *arena, AzaStr open, const Unpictureds *but, size_t most, Unpictureds *out, AzaError *error) {
  return aza_read(a->db, NULL, view_unpictured, &(Wanting){arena, open, but, most, out}, error);
}

typedef struct { const Unpictured *page; const Small *pictures; size_t count; bool all; } Pictured;
static bool write_pictured(AzaDb *db, void *of) {
  Pictured *k = of;
  for (size_t i = 0; i < k->count; i++) aza_sql(db, "INSERT OR REPLACE INTO previews (k, v) VALUES (?1, ?2)", "ib", id_hash(k->pictures[i].source), k->pictures[i].bytes);
  if (k->all) aza_sql(db, "INSERT OR REPLACE INTO previewed (room, at, shape) VALUES (?1, ?2, ?3)", "iib", k->page->room, k->page->at, k->page->shape);
  return aza_db_good(db);
}
bool archive_pictured(Archive *a, const Unpictured *page, const Small *pictures, size_t count, bool all, AzaError *error) {
  return aza_write(a->db, write_pictured, &(Pictured){page, pictures, count, all}, error);
}

typedef struct { AzaArena *arena; AzaStr source, *out; } OneSmall;
static bool view_small(AzaDb *db, void *of) {
  OneSmall *k = of;
  AzaQuery *q = aza_query(db, "SELECT v FROM previews WHERE k = ?1 AND v <> x''", "i", id_hash(k->source));
  if (aza_next(q)) *k->out = aza_put_str(k->arena, aza_col_str(q, 0)), aza_done(q);
  return aza_db_good(db);
}
bool archive_small(Archive *a, AzaArena *arena, AzaStr source, AzaStr *out, AzaError *error) {
  *out = AZA_NONE;
  return aza_read(a->db, NULL, view_small, &(OneSmall){arena, source, out}, error);
}
