// Search on this device. Every restriction, and exactly where the page before ended, comes before the page's limit, and only the rows of the page
// have their events read.

#include <stdlib.h>

#include "../.deps/protocol/c/base/snap.h"
#include "archive_inside.h"

enum { BURST = 1 << 12 };  // row numbers go by the time, but many at once run on past their own

typedef struct { Archive *a; AzaArena *arena; const Search *s; Hits *out; } Finding;

static int newest_first(const void *a, const void *b) {
  int64_t x = ((const Hit *)a)->cursor, y = ((const Hit *)b)->cursor;
  return (x < y) - (x > y);
}
static void settle(Hits *h, uint32_t limit) {
  if (h->count) qsort(h->items, h->count, sizeof *h->items, newest_first);
  if (h->count > limit) h->count = limit;
}

static bool blank(AzaStr s) { return text_blank(s); }
bool search_narrow(const Search *s) { return s->sender.at || s->from.is || s->to.is || s->is; }

static AzaStr list_json(AzaArena *arena, const Texts *t, const Map *m) {
  AzaBuf b = {0};
  AzaJsonOut o = {.buf = &b};
  aza_json_open_list(&o);
  if (t) for (size_t i = 0; i < t->count; i++) aza_json_put_str(&o, t->items[i]);
  if (m) MAP_EACH(e, m) aza_json_put_str(&o, e->key);
  aza_json_close_list(&o);
  AzaStr s = aza_put_str(arena, aza_all(&b));
  aza_free(&b);
  return s;
}

static AzaStr event_name(const Record *rec, AzaArena *arena) { return str_at(aza_json_read(arena, rec->raw, NULL), "event_id"); }

// Among what messages say.
static void find_said(AzaDb *db, const Finding *f, Hits *out) {
  const Search *s = f->s;
  // Every link has this in it, and the index knows where.
  AzaStr term = s->is && blank(s->term) ? S("http") : s->term;
  AzaBuf match = {0}, sql = {0}, more = {0};
  AzaValue v[16], values[16];
  size_t count = 0, all = 0;
  int64_t room = 0;
  if (s->rooms && !s->rooms->count) return;
  if (s->rooms && s->rooms->count == 1 && !(room = room_number(db, s->rooms->items[0]))) return;
  AzaScope scope = {"room", room ? text_number(f->arena, (uint64_t)room) : AZA_NONE};  // the room is part of the index
  bool words = aza_add_search_inside(&match, term, &scope, room != 0);
  const char *key = words ? "f.rowid" : "e.n";
#define ALSO(value, ...) (aza_add_format(&more, __VA_ARGS__), v[count++] = (value))
  if (room && !words) ALSO(aza_value_int(room), " AND e.room = ?");
  if (s->rooms && s->rooms->count > 1) ALSO(aza_value_str(list_json(f->arena, s->rooms, NULL)), " AND e.room IN (SELECT n FROM rooms WHERE id IN (SELECT value FROM json_each(?)))");
  if (s->ignored && s->ignored->count) ALSO(aza_value_str(list_json(f->arena, NULL, s->ignored)), " AND e.sender NOT IN (SELECT value FROM json_each(?))");
  if (s->sender.at) ALSO(aza_value_str(s->sender), " AND e.sender = ?");
  if (s->is) aza_add_text(&more, " AND (e.body LIKE '%http://%' OR e.body LIKE '%https://%')");
  int64_t most = 1ll << 52;
  if (s->from.is) {
    ALSO(aza_value_int(s->from.n < (uint64_t)most ? (int64_t)s->from.n : most), " AND e.ts >= ?");
    ALSO(aza_value_int(order_key(s->from.n) - BURST), " AND %s >= ?", key);
  }
  if (s->to.is) {
    ALSO(aza_value_int(s->to.n < (uint64_t)most ? (int64_t)s->to.n : most), " AND e.ts < ?");
    ALSO(aza_value_int(order_key(s->to.n) + BURST), " AND %s < ?", key);
  }
  if (s->before.is) ALSO(aza_value_int((int64_t)s->before.n), " AND %s < ?", key);
#undef ALSO
  if (words || search_narrow(s)) {
    if (words) values[all++] = aza_value_str(aza_all(&match)), values[all++] = aza_value_str(term);
    for (size_t i = 0; i < count; i++) values[all++] = v[i];
    values[all++] = aza_value_int(s->limit);
    aza_add_text(&sql, "SELECT r.id, e.sender, e.ts, e.body, e.emotes, e.n, e.room, e.seq, e.v FROM ");
    aza_add_text(&sql, words ? "words f CROSS JOIN events e ON e.n = f.rowid JOIN rooms r ON r.n = e.room WHERE f.words MATCH ? AND holds(?, e.body)"
                             : "events e JOIN rooms r ON r.n = e.room WHERE e.body IS NOT NULL");  // nothing to look for but who and when
    aza_add_format(&sql, "%s ORDER BY %s DESC LIMIT ?", more.at ? more.at : "", key);
    Reads r = reads_from(f->a, db);
    AzaQuery *q = aza_query_values(db, sql.at, values, all);
    while (aza_next(q)) {
      Record rec;
      AzaArena once = {0};
      AzaStr id = read_record(&r, q, 6, &rec) ? event_name(&rec, &once) : AZA_NONE;
      if (id.at) AZA_PUSH(out, ((Hit){.room = aza_put_str(f->arena, aza_col_str(q, 0)), .sender = aza_put_str(f->arena, aza_col_str(q, 1)), .ts = (uint64_t)aza_col_int(q, 2),
                                      .body = aza_put_str(f->arena, aza_col_str(q, 3)), .emotes = aza_put_str(f->arena, aza_col_str(q, 4)), .cursor = aza_col_int(q, 5), .id = aza_put_str(f->arena, id)}));
      aza_arena_free(&once);
    }
    reads_done(&r);
  }
  aza_free(&match), aza_free(&sql), aza_free(&more);
}

typedef struct { int64_t room, at, first, last; } Page;
static int latest_page(const void *a, const void *b) {
  int64_t x = ((const Page *)a)->last, y = ((const Page *)b)->last;
  return (x < y) - (x > y);
}

// Among what was sent beside words. Pages say whether they have any (one that was never made says nothing of it, and counts), so only those that do
// are opened, the latest first, until no older one can have a later message.
static void find_sent(AzaDb *db, const Finding *f, Hits *out) {
  const Search *s = f->s;
  AZA_LIST(Page) pages = {0};
  AZA_LIST(int64_t) only = {0};
  for (size_t i = 0; s->rooms && i < s->rooms->count; i++) {
    int64_t n = room_number(db, s->rooms->items[i]);
    if (n) AZA_PUSH(&only, n);
  }
  AzaQuery *q = aza_query(db, "SELECT room, at, shape FROM pages ORDER BY room, at", "");
  while (aza_next(q)) {
    Page p = {.room = aza_col_int(q, 0), .at = aza_col_int(q, 1)};
    bool in = !s->rooms;
    for (size_t i = 0; i < only.count && !in; i++) in = only.items[i] == p.room;
    AzaStr shape = aza_col_str(q, 2);
    // Pictures are its eighth number, other files among the cards, its tenth.
    if (!in || (shape.at && !(s->is & IS_PHOTO && shape.length >= 16 && aza_le16(shape.at + 14)) && !(s->is & (IS_FILE | IS_VOICE) && shape.length >= 20 && aza_le16(shape.at + 18)))) continue;
    int64_t lo = page_start(p.at), hi = page_start(p.at + 1), none = INT64_MIN;
    int64_t a = aza_one_int(db, none, "SELECT n FROM events WHERE room = ?1 AND seq >= ?2 AND seq < ?3 ORDER BY seq LIMIT 1", "iii", p.room, lo, hi);
    int64_t b = aza_one_int(db, none, "SELECT n FROM events WHERE room = ?1 AND seq >= ?2 AND seq < ?3 ORDER BY seq DESC LIMIT 1", "iii", p.room, lo, hi);
    if (a == none) continue;
    p.first = a < b ? a : b, p.last = a < b ? b : a;
    if (s->before.is && p.first - BURST >= (int64_t)s->before.n) continue;
    if ((s->to.is && p.first - BURST >= order_key(s->to.n)) || (s->from.is && p.last + BURST < order_key(s->from.n))) continue;
    AZA_PUSH(&pages, p);
  }
  if (pages.count) qsort(pages.items, pages.count, sizeof *pages.items, latest_page);
  Reads r = reads_from(f->a, db);
  Hits hits = {0};
  for (size_t i = 0; i < pages.count; i++) {
    const Page *p = &pages.items[i];
    if (hits.count >= s->limit) {
      settle(&hits, s->limit);
      if (!hits.count || hits.items[hits.count - 1].cursor > p->last + BURST) break;
    }
    AzaBuf rows = {0};
    page_rows(f->a, db, &r, p->room, p->at, &rows);
    AzaStr all = aza_all(&rows);
    for (uint32_t n = 0; n < rows_count(all); n++) {
      Says says = (Says)cell_at(all, n, 9).n;
      int asked = says == SAYS_IMAGE || says == SAYS_VIDEO ? IS_PHOTO : says == SAYS_FILE || says == SAYS_AUDIO ? IS_FILE : says == SAYS_VOICE ? IS_VOICE : 0;
      AzaStr id = cell_at(all, n, 4).s, sender = cell_at(all, n, 6).s, name = cell_at(all, n, 12).s, thumbnail = cell_at(all, n, 14).s;
      uint64_t ts = (uint64_t)cell_at(all, n, 2).n;
      if (cell_at(all, n, 1).n || !(asked & s->is) || !id.at || (s->ignored && map_has(s->ignored, sender)) || (s->sender.at && !aza_same(s->sender, sender)) ||
          (s->from.is && ts < s->from.n) || (s->to.is && ts >= s->to.n)) continue;
      Content c = {.kind = says, .text = cell_at(all, n, 10).s, .name = name, .thumbnail = thumbnail, .source = cell_at(all, n, 13).s};
      if (!blank(s->term) && !aza_one_int(db, 0, "SELECT holds(?1, ?2)", "ss", s->term, CAT(f->arena, text_or(c.text, S("")), S(" "), name))) continue;
      int64_t none = INT64_MIN, cursor = aza_one_int(db, none, "SELECT n FROM events WHERE h = ?1 AND room = ?2", "ii", id_hash(id), p->room);
      if (cursor == none || (s->before.is && cursor >= (int64_t)s->before.n)) continue;
      AZA_PUSH(&hits, ((Hit){.cursor = cursor, .id = aza_put_str(f->arena, id), .room = aza_one_str(db, f->arena, "SELECT id FROM rooms WHERE n = ?1", "i", p->room),
                             .sender = aza_put_str(f->arena, sender), .ts = ts, .body = aza_put_str(f->arena, says_line(f->arena, &c)), .still = aza_put_str(f->arena, says_picture(&c))}));
    }
    aza_free(&rows);
  }
  settle(&hits, s->limit);
  for (size_t i = 0; i < hits.count; i++) AZA_PUSH(out, hits.items[i]);
  free(hits.items), free(pages.items), free(only.items), reads_done(&r);
}

static bool find(AzaDb *db, void *of) {
  const Finding *f = of;
  int is = f->s->is;
  if (!is || is & IS_LINK) find_said(db, f, f->out);
  if (is & ~IS_LINK) {
    size_t said = f->out->count, kept = 0;
    find_sent(db, f, f->out);
    // A photo with a link under it is both: as it was said.
    for (size_t i = said; i < f->out->count; i++) {
      bool both = false;
      for (size_t k = 0; k < said && !both; k++) both = f->out->items[k].cursor == f->out->items[i].cursor;
      if (!both) f->out->items[said + kept++] = f->out->items[i];
    }
    f->out->count = said + kept;
    settle(f->out, f->s->limit);
  }
  return aza_db_good(db);
}

static bool nothing(AzaDb *db, void *of) { (void)of; return aza_db_good(db); }

bool archive_search(Archive *a, AzaArena *arena, const Search *s, bool settled, Hits *out, AzaError *error) {
  // What's on screen is found, though its write may still be on its way. Not while history comes in: writes are many then, and it's asked again.
  if (!s->before.is && settled && !aza_write(a->db, nothing, NULL, error)) return false;
  return aza_read(a->db, NULL, find, &(Finding){a, arena, s, out}, error);
}
