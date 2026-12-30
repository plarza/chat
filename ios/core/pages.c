// All of a chat before its live end: the engine's pages of it (sdk/src/store/pages.rs), read from the store in the frame that needs them. Nothing here is loaded,
// asked for or waited on: what is shown is what is on the phone, which is everything. Those that will be wanted soon are read ahead, off the lock.
#include "talk.h"
#include <stdlib.h>
#include <time.h>

enum { KEPT = 64, AT_ONCE = 8, TOLD_AT = 32, KNOWN_NEAR = 64 };

// ==== the table: which pages there are =============================================================
// One read, however long the chat is.

void table_free(Table *b) {
  free(b->pages);
  for (int i = 0; b->looks && i < 256; i++) free(b->looks[i]);
  free(b->looks);
  *b = (Table){};
}
static uint8_t look_in(char **looks, AzaStr name) {           // 0: there is no room for another
  for (int i = 1; i < 256; i++) {
    if (!looks[i]) looks[i] = aza_text(name);
    if (aza_same(aza_str(looks[i]), name)) return (uint8_t)i;
  }
  return 0;
}
Table table_read(ChatEngine *e, const char *room, int64_t live, const int64_t *only, int n) {
  Table out = {.looks = AZA_ARRAY(char *, 256)};
  ChatBytes *bytes = e && live > 0 && (!only || n > 0) ? chat_page_table(e, room, live, only, (size_t)n) : NULL;
  if (!bytes) return out;
  RowsUpdate u = rows_update(bytes);
  RowsChange c;
  if (rows_next(&u, &c) && c.rows.count) {
    const Rows *r = &c.rows;
    out.pages = AZA_ARRAY(Page, r->count);
    for (uint32_t i = 0; i < r->count; i++) {
      Page p = {.at = rows_int(r, i, 0), .rows = rows_null(r, i, 2) ? -1 : (int)rows_int(r, i, 2)};
      if (p.at < 0 || p.at >= live) continue;
      if (rows_int(r, i, 1) == 2) p.rows = -2, out.coming++;  // on its way to this phone, in its first minute
      if (!rows_null(r, i, 3)) p.time = rows_int(r, i, 3), p.timed = true;
      AzaStr shape = rows_str(r, i, 4), look = rows_str(r, i, 6);
      if (shape.length == sizeof p.shape) memcpy(p.shape, shape.at, sizeof p.shape), p.shaped = true;
      if (!rows_null(r, i, 5) && look.length) p.tall = (float)rows_real(r, i, 5), p.look = look_in(out.looks, look);
      out.pages[out.count++] = p;
    }
  }
  chat_bytes_drop(bytes);
  return out;
}

int page_place(const Talk *t, int64_t at, bool insert) {
  int lo = 0, hi = t->page_count;
  while (lo < hi) {
    int m = (lo + hi) / 2;
    if (t->pages[m].at < at) lo = m + 1; else hi = m;
  }
  return insert || (lo < t->page_count && t->pages[lo].at == at) ? lo : -1;
}
static Page *page_of(const Talk *t, int64_t at) {
  int i = page_place(t, at, false);
  return i < 0 ? NULL : t->pages + i;
}
void page_changed(Talk *t, int64_t at) {
  if (t->all_changed) return;
  for (size_t i = 0; i < t->changed.count; i++) if (t->changed.items[i] == at) return;
  if (t->changed.count >= KEPT) { t->all_changed = true; return; }
  AZA_PUSH(&t->changed, at);
}

static void page_empty(Talk *t, Page *p) {
  if (p->content) t->kept--;
  let_go(p->content), let_go(p->lines);
  p->content = NULL, p->lines = NULL;
}
void pages_clear(Talk *t) {
  for (int i = 0; i < t->page_count; i++) page_empty(t, t->pages + i);
  t->page_count = t->coming = 0;
}
static uint8_t look_moved(Talk *t, const Table *b, uint8_t look) { return look ? look_in(t->looks_of, aza_str(b->looks[look])) : 0; }

// What was read of them is asked for again: it may be another. What it looked like stays, to be compared with.
void pages_put(Talk *t, Table *b) {
  uint32_t turn = 1;
  for (int i = 0; i < t->page_count; i++) turn = t->pages[i].turn >= turn ? t->pages[i].turn + 1 : turn;
  Page *all = AZA_ARRAY(Page, (size_t)b->count + 1);
  int n = 0, old = 0;
  bool same = true;                                           // the same pages: as when the app comes back
  for (int i = 0; i < b->count; i++) {
    Page p = b->pages[i];
    if (p.rows == -2) continue;
    p.look = look_moved(t, b, p.look), p.turn = turn;
    same &= n < t->page_count && t->pages[n].at == p.at;
    while (old < t->page_count && t->pages[old].at < p.at) page_empty(t, t->pages + old++);
    if (old < t->page_count && t->pages[old].at == p.at) {
      Page *was = t->pages + old++;
      if (was->content) p.lines = was->lines, t->kept--; else let_go(was->lines);
      let_go(was->content);
      p.used = was->used, p.frame = was->frame;
      if (was->tall != p.tall || was->look != p.look || was->rows != p.rows) page_changed(t, p.at);
    }
    all[n++] = p;
  }
  while (old < t->page_count) page_empty(t, t->pages + old++);
  t->all_changed |= !same || n != t->page_count;
  free(t->pages);
  t->pages = all, t->page_count = n, t->page_room = b->count + 1, t->coming = b->coming;
}

// These are others than they were, or new.
void pages_change(Talk *t, Table *b, const int64_t *ids, int n) {
  for (int i = 0; i < b->count; i++) {
    Page p = b->pages[i];
    if (p.rows == -2) continue;
    p.look = look_moved(t, b, p.look);
    int at = page_place(t, p.at, true);
    if (at < t->page_count && t->pages[at].at == p.at) {
      Page *was = t->pages + at;
      p.turn = was->turn, p.used = was->used, p.frame = was->frame, p.looked = was->looked, p.thin = was->thin, p.content = was->content, p.lines = was->lines, p.fetching = was->fetching;
      *was = p;
      page_changed(t, p.at);
      continue;
    }
    if (t->page_count == t->page_room) t->pages = aza_grow(t->pages, aza_times((size_t)(t->page_room = t->page_room ? t->page_room * 2 : 64), sizeof *t->pages));
    memmove(t->pages + at + 1, t->pages + at, (size_t)(t->page_count - at) * sizeof *t->pages);
    t->pages[at] = p, t->page_count++;
    t->all_changed = true;
  }
}

// ==== what is on one ===============================================================================

static void content_ends(void *snap) {
  Content *c = snap;
  aza_snap_drop(c->before), aza_snap_drop(c->after);
  for (int i = 0; i < c->count; i++) aza_snap_drop(c->of[i]);
}
int contents_read(ChatEngine *e, const char *room, const int64_t *at, int n, Reading *how, const Content **out) {
  for (int i = 0; i < n; i++) out[i] = NULL;
  ChatBytes *bytes = e && n ? chat_pages(e, room, at, (size_t)n) : NULL;
  if (!bytes) return 0;
  // A view for each, and in view 100 which it is, and whether its first and last rows are of the pages beside it.
  RowsUpdate u = rows_update(bytes);
  RowsChange c, about = {};
  bool told = false;
  Rows *views = AZA_ARRAY(Rows, (size_t)n);
  int count = 0, got = 0;
  while (rows_next(&u, &c)) {
    if (c.view == 100) about = c, told = true;
    else if (count < n) views[count++] = c.rows;
  }
  for (int i = 0; told && i < count && i < (int)about.rows.count; i++) {
    const Rows *r = views + i;
    uint32_t from = 0, to = r->count;
    bool after = rows_int(&about.rows, (uint32_t)i, 2) == 1 && to, before = rows_int(&about.rows, (uint32_t)i, 1) == 1 && to > (after ? 1u : 0u);
    from += before, to -= after;
    Content *made = aza_snap_new(sizeof *made + (to - from) * sizeof *made->of, content_ends);
    made->at = rows_int(&about.rows, (uint32_t)i, 0);
    if (before) made->before = item_read(r, 0, how);
    if (after) made->after = item_read(r, to, how);
    for (uint32_t k = from; k < to; k++) made->of[made->count++] = item_read(r, k, how);
    int place = 0;
    while (place < n && at[place] != made->at) place++;
    if (place == n || out[place]) aza_snap_drop(made);
    else out[place] = made, got++;
  }
  free(views);
  chat_bytes_drop(bytes);
  return got;
}

void page_keep(Talk *t, Page *p, const Content *c) {
  if (p->content) let_go(p->content); else t->kept++;
  p->content = c, p->looked = 0, p->used = ++t->tick;
  while (t->kept > KEPT) {                                    // the one that was looked at longest ago
    Page *old = NULL;
    for (int i = 0; i < t->page_count; i++) if (t->pages[i].content && t->pages + i != p && (!old || t->pages[i].used < old->used)) old = t->pages + i;
    if (!old) break;
    page_empty(t, old);
  }
}
const Content *page_content(Talk *t, Page *p) {
  p->used = ++t->tick, p->frame = t->frame;
  if (p->content) return p->content;
  Reading how = {.root = t->root, .folk = t->folk};
  const Content *c;
  if (!contents_read(engine_now(), t->room, &p->at, 1, &how, &c)) return NULL;   // the account is closed at this moment: once it is open again all of it is asked for anew
  page_keep(t, p, c);
  p->turn++;                                                  // what was being read ahead isn't newer
  p->fetching = false;
  return c;
}

const Item *pages_last(Talk *t) {
  for (int i = t->page_count; i-- > 0 && i >= t->page_count - 4;) {
    const Content *c = page_content(t, t->pages + i);
    if (c && c->count) return c->of[c->count - 1];
  }
  return NULL;
}
void pages_renamed(Talk *t) {
  for (int i = 0; i < t->page_count; i++) {
    Page *p = t->pages + i;
    if (!p->content) continue;
    bool any = false;
    for (int k = 0; k < p->content->count && !any; k++) any = p->content->of[k]->m.reader_count || (p->content->of[k]->m.thread_who.who && !p->content->of[k]->m.thread_who.face);
    if (!any) continue;
    const Content *was = p->content;
    Content *c = aza_snap_new(sizeof *c + (size_t)was->count * sizeof *c->of, content_ends);
    c->at = was->at, c->before = aza_snap_hold(was->before), c->after = aza_snap_hold(was->after), c->count = was->count;
    for (int k = 0; k < was->count; k++) c->of[k] = item_named(was->of[k], t->folk);
    let_go(was);
    p->content = c, p->looked = 0;
    page_changed(t, p->at);
  }
}

// ---- ahead

typedef struct { Talk *t; const Folk *folk; bool shown; int count; int64_t at[AT_ONCE]; uint32_t turn[AT_ONCE]; } Ahead;
static void read_ahead(void *of) {
  Ahead *a = of;
  const Content *got[AT_ONCE];
  Reading how = {.root = a->t->root, .folk = a->folk};
  ChatEngine *e = engine_hold();
  contents_read(e, a->t->room, a->at, a->count, &how, got);
  engine_let_go(e);
  az_lock();
  for (int i = 0; i < a->count; i++) {
    Page *p = a->t->over ? NULL : page_of(a->t, a->at[i]);
    if (p && p->turn == a->turn[i]) {
      p->fetching = false;
      if (got[i] && !p->content) {
        uint64_t used = p->used;
        page_keep(a->t, p, got[i]), got[i] = NULL;
        if (used > p->used) p->used = used;
        if (a->folk != a->t->folk) pages_renamed(a->t);
      }
    }
    aza_snap_drop(got[i]);
  }
  if (a->shown && !a->t->over) a->t->turn++, az_wake();
  aza_snap_drop(a->folk);
  talk_drop(a->t);
  az_unlock();
  free(a);
}
static void ahead(Talk *t, int from, int to, bool shown) {    // places, not numbers. `shown`: somebody waits for it to draw
  Ahead *a = NULL;
  for (int i = to; i >= from; i--) {
    Page *p = t->pages + i;
    if (p->content || p->fetching) continue;
    if (!a) {
      a = AZA_NEW(Ahead);
      a->t = t, a->shown = shown, a->folk = aza_snap_hold(t->folk);
      talk_hold(t);
    }
    p->fetching = true;
    a->at[a->count] = p->at, a->turn[a->count++] = p->turn;
    if (a->count == AT_ONCE) aza_run(talk_pool(), read_ahead, a), a = NULL;
  }
  if (a) aza_run(talk_pool(), read_ahead, a);
}
void talk_near(Talk *t, int64_t from, int64_t to) {
  if (!t->page_count || !engine_now()) return;
  int a = page_place(t, from, true), b = page_place(t, to, true);
  if (b == t->page_count || t->pages[b].at > to) b--;
  if (b - a >= KEPT / 2) a = b - KEPT / 2 + 1;                // no more than stay
  ahead(t, a, b, false);
}

// ==== asked by the list ============================================================================

int talk_pages(Talk *t) { return t->page_count + 1; }
int64_t talk_page(Talk *t, int i) { return i >= 0 && i < t->page_count ? t->pages[i].at : LIVE; }
int talk_coming(const Talk *t) { return t->whole ? 0 : t->coming; }

int64_t talk_page_time(Talk *t, int64_t page) {
  int i = page == LIVE ? t->page_count : page_place(t, page, true);
  for (int k = i; k < t->page_count && k < i + KNOWN_NEAR; k++) if (t->pages[k].timed) return t->pages[k].time;
  for (int k = 0; t->items && k < t->items->count; k++) if (t->items->of[k]->kind == ITEM_MESSAGE) return t->items->of[k]->at;
  return 0;
}

PageTall talk_page_tall(Talk *t, int64_t page, const char *look) {
  PageTall out = {.rows = 160};                               // about as many as show of 256 positions
  if (page == LIVE) return out.rows = t->items ? t->items->count : 0, out;
  Page *p = page_of(t, page);
  if (!p) return out;
  if (p->rows >= 0) out.rows = p->rows;
  out.shaped = p->shaped;
  for (int i = 0; i < 18; i++) out.shape[i] = p->shape[i];
  if (p->look && same_text(t->looks_of[p->look], look)) out.known = true, out.tall = p->tall;
  return out;
}
void talk_measured(Talk *t, int64_t page, float tall, const char *look) {
  Page *p = page == LIVE ? NULL : page_of(t, page);
  if (!p) return;
  uint8_t n = look_in(t->looks_of, aza_str(look));
  if (!n || (p->look == n && p->tall == tall)) return;
  p->look = n, p->tall = tall;
  for (size_t i = 0; i < t->measured.count; i++) if (t->measured.items[i] == page) return;
  AZA_PUSH(&t->measured, page);
  if (t->measured.count >= TOLD_AT) pages_measured(t);
}
void pages_measured(Talk *t) {
  ChatEngine *e = t->measured.count ? engine_now() : NULL;
  if (!e) return;                                             // when it is open again
  int64_t *at = AZA_ARRAY(int64_t, t->measured.count);
  double *tall = AZA_ARRAY(double, t->measured.count);
  bool more = true;
  for (int look = 1; look < 256 && more; look++) {
    size_t n = 0;
    more = false;
    for (size_t i = 0; i < t->measured.count; i++) {
      const Page *p = page_of(t, t->measured.items[i]);
      more |= p && p->look > look;
      if (p && p->look == look) at[n] = p->at, tall[n++] = p->tall;
    }
    if (n) chat_measured(e, t->room, t->looks_of[look], at, tall, n);
  }
  free(at), free(tall);
  t->measured.count = 0;
}
int talk_unmeasured(Talk *t, const char *look, int64_t below, int64_t *out, int most) {
  int n = 0;
  for (int i = page_place(t, below, true); i-- > 0 && n < most;)
    if (!t->pages[i].look || !same_text(t->looks_of[t->pages[i].look], look)) out[n++] = t->pages[i].at;
  return n;
}

// ==== going somewhere ==============================================================================

static const Item *item_with(const Item *const *all, int n, uint64_t event) {
  for (int i = 0; i < n; i++) if (all[i]->kind == ITEM_MESSAGE && made(all[i])->event == event) return all[i];
  return NULL;
}
static uint64_t line_or_own(const Lines *all, const Item *i) {
  uint64_t key = line_with(all, i);
  return key ? key : made(i)->key;
}
static const Lines *lines_at(Talk *t, int64_t page) {         // borrowed
  int n;
  talk_lines(t, page, &n);
  Page *p = page == LIVE ? NULL : page_of(t, page);
  return p ? p->lines : page == LIVE ? t->lines : NULL;
}
static bool find_moment(Talk *t, int64_t ms, int64_t *page, uint64_t *key) {
  int first = item_last(t->items) < 0 ? -1 : 0;
  while (first >= 0 && t->items->of[first]->kind != ITEM_MESSAGE) first++;
  int i = t->page_count;
  int64_t at;
  ChatEngine *e = engine_now();
  if (t->page_count && (first < 0 || ms < t->items->of[first]->at)) i = e && chat_find_page(e, t->room, NULL, (uint64_t)(ms < 0 ? 0 : ms), &at) ? page_place(t, at, true) : 0;
  // The page may end before that moment: then it is the first of the next that has one.
  for (int tries = 0; tries < 4 && i <= t->page_count; tries++, i++) {
    const Content *c = i < t->page_count ? page_content(t, t->pages + i) : NULL;
    const Item *const *all = i == t->page_count ? (t->items ? t->items->of : NULL) : c ? c->of : NULL;
    int n = i == t->page_count ? (t->items ? t->items->count : 0) : c ? c->count : 0;
    const Lines *lines = n ? lines_at(t, talk_page(t, i)) : NULL;
    for (int k = 0; lines && k < n; k++) {
      uint64_t line = all[k]->kind == ITEM_MESSAGE && all[k]->at >= ms ? line_with(lines, all[k]) : 0;
      if (!line) continue;
      int row = 0;
      while (lines->of[row]->key != line) row++;
      if (row && lines->of[row - 1]->kind == LINE_DAY) row--; // with its day above it
      *page = talk_page(t, i), *key = lines->of[row]->key;
      return true;
    }
  }
  if (!t->lines || !t->lines->count) return false;            // later than everything
  *page = LIVE, *key = t->lines->of[t->lines->count - 1]->key;
  return true;
}
bool talk_find(Talk *t, const char *event, int64_t ms, int64_t *page, uint64_t *key) {
  if (!event) return find_moment(t, ms, page, key);
  uint64_t id = hash_of(event);
  const Item *i = t->items ? item_with(t->items->of, t->items->count, id) : NULL;
  if (i) {
    *page = LIVE, *key = line_or_own(lines_at(t, LIVE), i);
    return true;
  }
  if (t->kind == TALK_THREAD && same_text(event, t->root)) {  // it stands at the top, from the chat itself
    const Lines *all = lines_at(t, LIVE);
    if (all && all->count && all->of[0]->item && made(all->of[0]->item)->event == id) return *page = LIVE, *key = all->of[0]->key, true;
  }
  int64_t at;
  ChatEngine *e = t->page_count ? engine_now() : NULL;
  Page *p = e && chat_find_page(e, t->room, event, 0, &at) ? page_of(t, at) : NULL;
  const Content *c = p ? page_content(t, p) : NULL;
  i = c ? item_with(c->of, c->count, id) : NULL;
  if (!i) return false;
  i = aza_snap_hold(i);
  *page = at, *key = line_or_own(lines_at(t, at), i);
  aza_snap_drop(i);
  return true;
}

// ==== the pictures near one ========================================================================

int talk_photos(Talk *t, const char *around, const Item ***out, int *at) {
  static const Items *last;                                   // they stay while they are looked at, whatever becomes of the chat: until the next are asked for
  uint64_t id = hash_of(around);
  bool live = !t->page_count || (t->items && item_with(t->items->of, t->items->count, id));
  for (int i = 0; !live && t->items && i < t->items->count; i++) live = t->items->of[i]->kind == ITEM_MESSAGE && same_text(t->items->of[i]->m.txn, around);
  int from = t->page_count, to = t->page_count;
  if (t->page_count) {
    int64_t page;
    ChatEngine *e = live || !around ? NULL : engine_now();
    int i = e && chat_find_page(e, t->room, around, 0, &page) ? page_place(t, page, false) : -1;
    if (i < 0) i = t->page_count;
    from = i > 4 ? i - 4 : 0;
    to = i + 5 < t->page_count ? i + 5 : t->page_count;
    live = i + 5 > t->page_count;
  }
  AZA_LIST(const Item *) all = {};
  *at = 0;
  for (int i = from; i <= to; i++) {
    const Content *c = i < to ? page_content(t, t->pages + i) : NULL;
    if (i == to && !live) break;
    const Item *const *of = i < to ? (c ? c->of : NULL) : t->items ? t->items->of : NULL;
    int n = !of ? 0 : i < to ? c->count : t->items->count;
    for (int k = 0; k < n; k++) {
      const Message *m = &of[k]->m;
      if (of[k]->kind != ITEM_MESSAGE || (m->said != SAID_IMAGE && m->said != SAID_VIDEO)) continue;
      if (around && (made(of[k])->event == id || same_text(m->txn, around) || same_text(of[k]->id, around))) *at = (int)all.count;
      AZA_PUSH(&all, aza_snap_hold(of[k]));
    }
  }
  Items *keep = (Items *)items_new((int)all.count);
  if (all.count) memcpy(keep->of, all.items, all.count * sizeof *all.items);
  let_go(last);
  last = keep;
  *out = all.items;
  return (int)all.count;
}

// ==== the days of a month ==========================================================================

uint32_t talk_days(Talk *t, int64_t month) {
  int64_t starts[33];
  int days = 0;
  // Its first day, by going back from any: a day has from 23 to 25 hours.
  time_t s = (time_t)(month / 1000);
  struct tm m;
  localtime_r(&s, &m);
  int is = m.tm_mon;
  for (int d = 1; d <= 32; d++) {
    struct tm one = {.tm_year = m.tm_year, .tm_mon = is, .tm_mday = d, .tm_isdst = -1};
    starts[days++] = (int64_t)mktime(&one) * 1000;
    if (one.tm_mon != is) break;
  }
  uint32_t out = 0;
  int64_t from = starts[0], to = starts[days - 1];
#define SAY(at) do { for (int d_ = 0; d_ < days - 1; d_++) if ((at) >= starts[d_] && (at) < starts[d_ + 1]) out |= 1u << d_; } while (0)
  int lo = 0, hi = t->page_count;                             // the first page that begins in it. One without a time stands with what is after it
  while (lo < hi) {
    int k = (lo + hi) / 2;
    if (talk_page_time(t, t->pages[k].at) < from) lo = k + 1; else hi = k;
  }
  for (int i = lo ? lo - 1 : 0; i < t->page_count; i++) {
    int64_t begins = talk_page_time(t, t->pages[i].at), ends = i + 1 < t->page_count ? talk_page_time(t, t->pages[i + 1].at) : talk_page_time(t, LIVE);
    if (begins >= to) break;
    SAY(begins);
    const Content *c = t->pages[i].content;
    for (int k = 0; c && k < c->count; k++) SAY(c->of[k]->at);
    // Days between its first and the next one's first are known once it was read. That happens now, aside; the frame after has them.
    if (!c && ends > begins && !same_day(begins, ends) && !same_day(day_starts(begins) + 36 * 3600 * 1000, ends)) ahead(t, i, i, true);
  }
  for (int i = 0; t->items && i < t->items->count; i++) if (t->items->of[i]->kind == ITEM_MESSAGE) SAY(t->items->of[i]->at);
#undef SAY
  return out;
}
