// Conversations: one that is open is followed in the engine; the eight last used stay as they were, to be there in the frame they are opened again.
//
// What the engine says is read on its own thread, off the lock; the lock is only taken to put the finished lists in place. Two threads never read for the same chat
// at once (Feed.in): so what a page's table says and which page is the first that is live are always of one piece.
#include "talk.h"
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>

enum {
  STAY = 8,                                                   // so many stay ready
  AWAY = 512,                                                 // ms after it was closed: a page swiped back is still sliding out until then
  READ_AFTER = 256,                                           // ms at the end: several that come at once count as one
  TYPING_ENDS = 4096, TYPING_AGAIN = 8192,                    // ms after the last letter; and how often it is said again
  WARM = 8, WARM_NEXT = 32, WARM_MOST = 1024,                 // chats, ms between them, ms for one
  PARKED = 1024,                                              // messages of one that is only kept
};

struct Feed {
  Talk *t;
  pthread_mutex_t in;                                         // held by whoever reads for it. Taken before the lock, never with it
  _Atomic bool over;
  int holds;
  Follow *live, *pages, *typing;
  RowsShown rows;
  const Folk *folk;
  bool asked;                                                 // the members
  int64_t from;                                               // the first page that is live; -1: not known yet
  bool whole;
  char *read;
};

static AZA_LIST(Talk *) talks;
static uint64_t tick;
static struct { char *rooms[WARM]; int count, next; Talk *now; } warm;

static AzaPool *pool;
static void pool_made(void) { pool = aza_pool_new("talk", 4); }
AzaPool *talk_pool(void) {
  static pthread_once_t once = PTHREAD_ONCE_INIT;
  pthread_once(&once, pool_made);
  return pool;
}

// ==== who holds it =================================================================================

void talk_hold(Talk *t) { t->holds++; }
static void talk_free(Talk *t) {
  pages_clear(t);
  free(t->pages);
  for (int i = 0; i < 256; i++) free(t->looks_of[i]);
  let_go(t->rows), let_go(t->items), let_go(t->lines), let_go(t->told), let_go(t->folk);
  for (int i = 0; i < t->typing_count; i++) free(t->typing[i]);
  free(t->typing), free(t->read_now), free(t->read_to), free(t->measured.items), free(t->highlighted), free(t->revealed), free(t->unfolded.items), free(t->pins), free(t->changed.items);
  free(t->room), free(t->root);
  free(t);
}
void talk_drop(Talk *t) {
  if (--t->holds == 0 && t->over && !t->open) talk_free(t);
}
void talk_moved(Talk *t, bool loud) {
  t->turn++;
  t->loud |= loud;
  az_wake();
}

typedef struct { Talk *t; void (*then)(Talk *t, uint64_t n); uint64_t n; } Later;
static void later_runs(void *of) {
  Later *l = of;
  az_lock();
  if (!l->t->over) l->then(l->t, l->n);
  talk_drop(l->t);
  az_unlock();
  free(l);
}
static void later(Talk *t, uint32_t ms, void (*then)(Talk *t, uint64_t n), uint64_t n) {
  Later *l = AZA_NEW(Later);
  *l = (Later){t, then, n};
  talk_hold(t);
  aza_run_later(talk_pool(), ms, later_runs, l);
}

// ==== what is shown ================================================================================

int64_t item_last(const Items *all) {
  for (int i = all ? all->count : 0; i--;) if (all->of[i]->kind == ITEM_MESSAGE) return i;
  return -1;
}
static const Item *item_before(const Items *all, int i) {
  while (i-- > 0) if (all->of[i]->kind == ITEM_MESSAGE) return all->of[i];
  return NULL;
}

void talk_left_at(Talk *t, uint64_t key, int64_t page) {
  t->left = key, t->left_page = page;
  t->look++, t->stale = true;
}
// The line "New" stands where you left off, and stays there for this visit, though all of it is read by then. What comes while the end is looked at is read as it
// comes: no line for that.
static void leave_off(Talk *t) {
  if (!t->ready || t->left || !t->rows || (t->opened && t->looks)) return;
  for (int i = 0; i < t->rows->count; i++) {
    if (t->rows->of[i]->kind != ITEM_READ) continue;
    const Item *before = item_before(t->rows, i);
    if (before) talk_left_at(t, made(before)->key, LIVE);
    else if (t->page_count && (before = pages_last(t))) talk_left_at(t, made(before)->key, t->pages[t->page_count - 1].at);
    return;
  }
}

static void reads(Talk *t);
void talk_show(Talk *t, bool loud) {
  int more = t->kind == TALK_PINNED ? 0 : locals_of(t->room, t->root), n = t->rows ? t->rows->count : 0;
  const Items *was = t->items;
  if (!more) t->items = aza_snap_hold(t->rows);
  else {
    Items *all = (Items *)items_new(n + more);
    for (int i = 0; i < n; i++) all->of[i] = aza_snap_hold(t->rows->of[i]);
    for (int i = 0; i < more; i++) all->of[n + i] = aza_snap_hold(local_at(t->room, t->root, i));
    t->items = all;
  }
  let_go(was);
  t->stale = true;
  leave_off(t);
  talk_moved(t, loud);
  if (t->looks) reads(t);
}

// ==== what the engine says =========================================================================

static void feed_drop(Feed *f) {                              // with the lock
  if (--f->holds) return;
  Talk *t = f->t;
  rows_clear(&f->rows, aza_snap_drop);
  free(f->rows.items), free(f->read);
  aza_snap_drop(f->folk);
  pthread_mutex_destroy(&f->in);
  free(f);
  talk_drop(t);
}
static void feed_gone(void *of) {
  Feed *f = of;
  unfollow(f->live);                                          // waits for whoever reads: that is why it isn't done with the lock
  if (f->pages) unfollow(f->pages);
  if (f->typing) unfollow(f->typing);
  az_lock();
  feed_drop(f);
  az_unlock();
}
static void feed_end(Talk *t) {
  Feed *f = t->feed;
  if (!f) return;
  t->feed = NULL;
  f->over = true;
  aza_run(talk_pool(), feed_gone, f);
}

static void warm_looks(Talk *t);

static const Items *items_now(const Feed *f) {
  Items *all = (Items *)items_new((int)f->rows.count);
  for (size_t i = 0; i < f->rows.count; i++) all->of[i] = aza_snap_hold(f->rows.items[i]);
  return all;
}

// The members, for the names and faces of those who only read. Once for an opening.
static void folk_came(void *of, const char *problem, const ChatBytes *rows) {
  Feed *f = of;
  const Folk *folk = NULL;
  if (!problem && rows && !f->over) {
    RowsUpdate u = rows_update(rows);
    RowsChange c;
    if (rows_next(&u, &c)) folk = folk_read(&c.rows);
  }
  pthread_mutex_lock(&f->in);
  const Items *now = NULL;
  if (folk) {
    aza_snap_drop(f->folk);
    f->folk = aza_snap_hold(folk);
    for (size_t i = 0; i < f->rows.count; i++) {
      const void *was = f->rows.items[i];
      f->rows.items[i] = item_named(was, folk);
      aza_snap_drop(was);
    }
    now = items_now(f);
  }
  az_lock();
  Talk *t = f->t;
  if (folk && !f->over && t->feed == f) {
    let_go(t->folk);
    t->folk = folk, folk = NULL;
    let_go(t->rows);
    t->rows = now, now = NULL;
    pages_renamed(t);
    talk_show(t, false);
  }
  az_unlock();
  pthread_mutex_unlock(&f->in);
  aza_snap_drop(folk), aza_snap_drop(now);
  az_lock();
  feed_drop(f);
  az_unlock();
}
static void folk_wanted(Feed *f, bool wants) {                // by whoever reads for it
  if (!wants || f->asked || f->over) return;
  f->asked = true;
  char *json = json_text(f->t->room);
  az_lock();
  f->holds++;
  az_unlock();
  ask_list("members", json, folk_came, f);
  free(json);
}

// A chat that is opened again says all of it anew: what is the same stays the same object.
static void settle(Feed *f, const Items *was) {
  if (!was || !was->count) return;
  int at = 0;
  for (size_t i = 0; i < f->rows.count; i++) {
    const Item *now = f->rows.items[i];
    int k = at, tries = 0;
    while (k < was->count && tries < 64 && !same_text(was->of[k]->id, now->id)) k++, tries++;
    if (k == was->count || tries == 64) continue;
    at = k + 1;
    const Item *old = was->of[k];
    if (old->kind != now->kind || old->at != now->at || made(old)->key != made(now)->key || !message_same(&old->m, &now->m, false)) continue;
    f->rows.items[i] = aza_snap_hold(old);
    aza_snap_drop(now);
  }
}

// Where you left off is further up than what is live: the message that was read last, in its page. NULL: all after it is yours, or there is nothing.
static const Content *read_last(ChatEngine *e, Feed *f, Reading *how, const Table *b, const Items *live, uint64_t *key) {
  int64_t page;
  if (!f->read || !chat_find_page(e, f->t->room, f->read, 0, &page) || page < 0 || page >= f->from) return NULL;
  const Content *c;
  if (!contents_read(e, f->t->room, &page, 1, how, &c)) return NULL;
  uint64_t id = hash_of(f->read);
  bool found = false, theirs = b->count && b->pages[b->count - 1].at != page;
  for (int i = 0; i < c->count; i++) {
    if (made(c->of[i])->event == id) found = true, *key = made(c->of[i])->key;
    else theirs |= found && !c->of[i]->m.mine;
  }
  for (int i = 0; i < live->count && !theirs; i++) theirs = live->of[i]->kind == ITEM_MESSAGE && !live->of[i]->m.mine;
  if (found && theirs) return c;
  aza_snap_drop(c);
  return NULL;
}

static void live_changed(void *of, RowsUpdate u, bool first) {
  Feed *f = of;
  if (f->over) return;
  pthread_mutex_lock(&f->in);
  Talk *t = f->t;
  az_lock();
  bool fresh = !t->ready || first;                            // all of it is said anew
  const Items *was = fresh ? aza_snap_hold(t->rows) : NULL;
  az_unlock();

  drafts_read();
  Reading how = {.root = t->root, .folk = f->folk};
  if (first) rows_clear(&f->rows, aza_snap_drop);
  int64_t from = f->from;
  RowsChange c;
  while (rows_next(&u, &c)) {
    if (c.view == 0) {
      how.near = &f->rows;
      rows_apply(&f->rows, &c, item_read, aza_snap_drop, &how);
    } else if (c.view == 1 && c.rows.count) {
      free(f->read);
      f->read = aza_text(rows_str(&c.rows, 0, 1));
      from = rows_int(&c.rows, 0, 2);
      f->whole = rows_int(&c.rows, 0, 3) == 1;
    }
  }
  if (t->kind != TALK_ROOM) from = 0;
  settle(f, was);
  const Items *now = items_now(f);

  // Before the rows: what is live begins where the pages end. And the end of the last page is read, which says how the first live message stands.
  bool pages = t->kind == TALK_ROOM && from >= 0 && (first || from != f->from);
  if (from >= 0) f->from = from;
  Table table = {};
  const Content *last[2] = {}, *left = NULL;
  uint64_t left_key = 0;
  bool marked = false;
  for (int i = 0; i < now->count; i++) marked |= now->of[i]->kind == ITEM_READ;
  if (pages && from > 0) {
    ChatEngine *e = engine_hold();
    if (e) {
      table = table_read(e, t->room, from, NULL, 0);
      int64_t at[2];
      int n = 0;
      for (int i = table.count; i-- && n < 2;) if (table.pages[i].rows != -2) at[n++] = table.pages[i].at;
      contents_read(e, t->room, at, n, &how, last);
      if (!marked) left = read_last(e, f, &how, &table, now, &left_key);
    }
    engine_let_go(e);
  }

  az_lock();
  if (!f->over && t->feed == f) {
    let_go(t->rows);
    t->rows = now, now = NULL;
    t->whole = f->whole, t->live = f->from > 0 ? f->from : 0;
    if (!same_text(t->read_now, f->read)) free(t->read_now), t->read_now = aza_text(aza_str(f->read));
    if (pages) {
      if (from > 0) pages_put(t, &table); else if (t->page_count) pages_clear(t), t->all_changed = true;
      for (int i = 0; i < 2; i++) {
        int at = last[i] ? page_place(t, last[i]->at, false) : -1;
        if (at >= 0) page_keep(t, t->pages + at, last[i]), last[i] = NULL;
      }
    }
    bool begins = !t->ready;
    if (begins) {
      t->ready = true;
      free(t->read_to);
      t->read_to = aza_text(aza_str(t->read_now));
    }
    if (left && !t->left && !t->opened) {
      int at = page_place(t, left->at, false);
      if (at >= 0) {
        talk_left_at(t, left_key, left->at);
        if (!t->pages[at].content) page_keep(t, t->pages + at, left), left = NULL;
      }
    }
    if (t->kind != TALK_PINNED) locals_meet(t, t->rows), drafts_meet(t, t->rows);
    talk_show(t, !begins && !first);
    if (begins) warm_looks(t);
  }
  az_unlock();
  folk_wanted(f, how.wants);
  pthread_mutex_unlock(&f->in);
  table_free(&table);
  aza_snap_drop(now), aza_snap_drop(was), aza_snap_drop(last[0]), aza_snap_drop(last[1]), aza_snap_drop(left);
}

static bool among(const int64_t *all, int n, int64_t one) {
  while (n--) if (all[n] == one) return true;
  return false;
}
// Pages that changed: those that are at hand are read again here, so that no frame has to.
static void pages_changed(void *of, RowsUpdate u, bool first) {
  enum { MOST = 16 };
  Feed *f = of;
  if (f->over) return;
  pthread_mutex_lock(&f->in);
  Talk *t = f->t;
  AZA_LIST(int64_t) ids = {};
  bool all = first, everyone = first;                         // the first time it isn't known since when; -1: who people are, on every page
  RowsChange c;
  while (rows_next(&u, &c))
    for (uint32_t i = 0; i < c.rows.count; i++) {
      int64_t at = rows_int(&c.rows, i, 0);
      if (at < 0) everyone = true;
      else if (at < f->from) AZA_PUSH(&ids, at);
    }
  if (f->from <= 0 || (!ids.count && !everyone)) {
    pthread_mutex_unlock(&f->in);
    free(ids.items);
    return;
  }
  int64_t again[MOST];
  int n = 0;
  az_lock();
  // What is beside a page is part of it.
  int touched = everyone ? t->page_count : (int)ids.count * 3;
  for (int k = 0; k < touched; k++) {
    int i = everyone ? k : page_place(t, ids.items[k / 3], true) + k % 3 - 1;
    if (i < 0 || i >= t->page_count) continue;
    Page *p = t->pages + i;
    p->turn++, p->fetching = false;
    if (!p->content || among(again, n, p->at)) continue;
    if (n < MOST && (page_seen(t, p) || i == t->page_count - 1)) again[n++] = p->at;
    else let_go(p->content), p->content = NULL, t->kept--, p->looked = 0, page_changed(t, p->at);
  }
  const Folk *folk = aza_snap_hold(t->folk);
  az_unlock();

  Reading how = {.root = t->root, .folk = folk};
  const Content *got[MOST] = {};
  ChatEngine *e = engine_hold();
  Table table = {};
  if (e) {
    table = table_read(e, t->room, f->from, all ? NULL : ids.count ? ids.items : &(int64_t){0}, all ? 0 : (int)ids.count);
    contents_read(e, t->room, again, n, &how, got);
  }
  az_lock();
  if (e && !f->over && t->feed == f) {
    if (all) t->coming = table.coming;
    pages_change(t, &table, ids.items, (int)ids.count);
    for (int i = 0; i < n; i++) {
      int at = page_place(t, again[i], false);
      if (at < 0) continue;
      if (got[i]) {
        uint64_t used = t->pages[at].used;
        page_keep(t, t->pages + at, got[i]), got[i] = NULL;
        t->pages[at].used = used;
      } else if (t->pages[at].content) let_go(t->pages[at].content), t->pages[at].content = NULL, t->kept--, t->pages[at].looked = 0;
      page_changed(t, again[i]);
    }
    t->stale = true;                                          // its first message stands after the last page's last
    talk_moved(t, false);
  }
  az_unlock();
  engine_let_go(e);
  pthread_mutex_unlock(&f->in);
  for (int i = 0; i < n; i++) aza_snap_drop(got[i]);
  aza_snap_drop(folk);
  table_free(&table);
  free(ids.items);
}

static void typing_changed(void *of, const AzaJson *state) {  // with the lock
  Feed *f = of;
  Talk *t = f->t;
  if (f->over || t->feed != f) return;
  AZA_LIST(char *) who = {};
  const char *me = you()->id;
  AZA_EACH(one, state) {
    AzaStr s = aza_json_str(one);
    if (s.length && !aza_same(s, aza_str(me))) AZA_PUSH(&who, aza_text(s));
  }
  bool same = (int)who.count == t->typing_count;
  for (int i = 0; same && i < t->typing_count; i++) same = same_text(who.items[i], t->typing[i]);
  char **gone = same ? who.items : t->typing;
  int n = same ? (int)who.count : t->typing_count;
  if (!same) t->typing = who.items, t->typing_count = (int)who.count, t->stale = true, talk_moved(t, true);
  for (int i = 0; i < n; i++) free(gone[i]);
  free(gone);
}

static void feed_begin(Talk *t) {
  Feed *f = AZA_NEW(Feed);
  f->t = t, f->holds = 1, f->from = -1;
  f->folk = aza_snap_hold(t->folk);
  pthread_mutex_init(&f->in, NULL);
  talk_hold(t);
  t->feed = f;
  const char *key = t->kind == TALK_PINNED ? "pinned" : t->root;
  AzaBuf topic = {};
  // Pages first, so that no change to one can be missed between its table and the watch.
  if (t->kind == TALK_ROOM) {
    aza_add_format(&topic, "pages:%s", t->room);
    f->pages = follow(topic.at, pages_changed, f);
    aza_clear(&topic);
  }
  aza_add_format(&topic, "timeline:%s%s%s", t->room, key ? "|" : "", key ? key : "");
  f->live = follow(topic.at, live_changed, f);
  aza_clear(&topic);
  if (t->kind == TALK_ROOM) {
    aza_add_format(&topic, "typing:%s", t->room);
    f->typing = follow_state(topic.at, typing_changed, f);
  }
  aza_free(&topic);
}

// ==== opening, closing =============================================================================

static void talk_over(Talk *t) {                              // nobody finds it any more
  feed_end(t);
  t->over = true;
  for (size_t i = 0; i < talks.count; i++) if (talks.items[i] == t) { memmove(talks.items + i, talks.items + i + 1, (--talks.count - i) * sizeof *talks.items); break; }
  talk_hold(t), talk_drop(t);
}
// Its last messages stay, and where its pages are. It is followed again before anything can be done with it.
static void talk_park(Talk *t) {
  pages_measured(t);
  feed_end(t);
  t->ready = false, t->marking = t->marked = 0;
  for (int i = 0; i < t->typing_count; i++) free(t->typing[i]);
  t->typing_count = 0;
  if (t->rows && t->rows->count > PARKED) {
    Items *few = (Items *)items_new(PARKED);
    for (int i = 0; i < PARKED; i++) few->of[i] = aza_snap_hold(t->rows->of[t->rows->count - PARKED + i]);
    let_go(t->rows);
    t->rows = few;
  }
  for (int i = 0; i + 2 < t->page_count; i++) {
    Page *p = t->pages + i;
    if (p->content) t->kept--;
    let_go(p->content), let_go(p->lines);
    p->content = NULL, p->lines = NULL;
  }
  let_go(t->folk);                                            // somebody may be called something else by then
  t->folk = NULL;
  talk_show(t, false);
  for (;;) {
    Talk *old = NULL;
    int n = 0;
    for (size_t i = 0; i < talks.count; i++) {
      Talk *o = talks.items[i];
      if (o->open || o->feed) continue;
      n++;
      if (!old || o->used < old->used) old = o;
    }
    if (n <= STAY) break;
    talk_over(old);
  }
}
static void left_alone(Talk *t, uint64_t used) {
  if (!t->open && t->used == used && t->feed) talk_park(t);
}

static void ended(void) {                                     // the account did
  while (talks.count) {
    Talk *t = talks.items[talks.count - 1];
    let_go(t->rows);
    t->rows = NULL, t->ready = t->looks = false, t->left = 0;
    pages_clear(t);
    let_go(t->items);
    t->items = NULL, t->stale = t->all_changed = true;
    talk_moved(t, false);
    talk_over(t);
  }
  for (int i = 0; i < warm.count; i++) free(warm.rooms[i]);
  warm.count = warm.next = 0, warm.now = NULL;
  keys_forget();
}
static void account_opened(void) {                            // one that was opened before the account was, by a notification: what was followed then may be nobody's
  for (size_t i = 0; i < talks.count; i++) if (talks.items[i]->feed && !talks.items[i]->ready) feed_end(talks.items[i]), feed_begin(talks.items[i]);
}
static void begun(void) {
  static bool once;
  if (!once) once = true, when_ended(ended), when_open(account_opened);
}

static Talk *talk_new_for(const char *room, TalkKind kind, const char *root) {
  begun();
  for (size_t i = 0; i < talks.count; i++) {
    Talk *t = talks.items[i];
    if (t->kind == kind && !strcmp(t->room, room) && same_text(t->root, kind == TALK_THREAD ? root : NULL)) return t;
  }
  Talk *t = AZA_NEW(Talk);
  t->room = aza_text(aza_str(room)), t->kind = kind, t->root = kind == TALK_THREAD ? aza_text(aza_str(root)) : NULL;
  t->look = 1;
  t->deleted = prefs.deleted, t->updates = prefs.updates;
  AZA_PUSH(&talks, t);
  return t;
}
Talk *talk_of(const char *room, const char *root) {
  for (size_t i = 0; i < talks.count; i++) {
    Talk *t = talks.items[i];
    if (t->kind == (root ? TALK_THREAD : TALK_ROOM) && !strcmp(t->room, room) && same_text(t->root, root)) return t;
  }
  return NULL;
}

Talk *talk_open(const char *room, TalkKind kind, const char *root) {
  Talk *t = talk_new_for(room, kind, root);
  t->used = ++tick;
  if (t->open++) return t;
  // Another visit: where you left off is looked for again.
  t->opened = t->looks = false;
  t->marking = t->marked = 0;
  t->unfolded.count = 0;
  if (t->left) talk_left_at(t, 0, LIVE);
  t->all_changed = true;
  if (t->feed && t->ready && (t->page_count || !t->rows)) t->ready = false, feed_end(t);   // it was only just closed
  if (!t->feed) feed_begin(t);
  else {
    free(t->read_to);
    t->read_to = aza_text(aza_str(t->read_now));
    leave_off(t);
  }
  talk_moved(t, false);
  return t;
}
void talk_close(Talk *t) {
  if (!t || !t->open || --t->open) return;
  talk_look(t, false);
  talk_typing(t, false);
  if (t->over) {
    talk_hold(t), talk_drop(t);
    return;
  }
  pages_measured(t);
  later(t, AWAY, left_alone, t->used);
}

// ---- before anybody opens them

static bool somebody_open(void) {
  for (size_t i = 0; i < talks.count; i++) if (talks.items[i]->open) return true;
  return false;
}
static void warm_goes_on(Talk *t, uint64_t n);
static void warm_next(void *none) {
  az_lock();
  if (!warm.now) {
    while (warm.next < warm.count && talk_of(warm.rooms[warm.next], NULL)) warm.next++;
    if (warm.next == warm.count || somebody_open()) {
      for (int i = 0; i < warm.count; i++) free(warm.rooms[i]);
      warm.count = warm.next = 0;
    } else {
      warm.now = talk_new_for(warm.rooms[warm.next++], TALK_ROOM, NULL);   // `used` stays 0: whatever he opened himself stays longer
      feed_begin(warm.now);
      later(warm.now, WARM_MOST, warm_goes_on, 0);
    }
  }
  az_unlock();
}
static void warm_goes_on(Talk *t, uint64_t n) {
  if (t != warm.now) return;
  warm.now = NULL;
  if (!t->open && t->feed) talk_park(t);
  aza_run_later(talk_pool(), WARM_NEXT, warm_next, NULL);
}
static void warm_looks(Talk *t) { if (t == warm.now) later(t, WARM_NEXT, warm_goes_on, 0); }
void talk_warm(void) {
  if (warm.count || warm.now || !rooms_loaded() || somebody_open()) return;
  begun();
  Section all[4];
  int n = rooms_sections(NULL, all);
  for (int s = 0; s < n; s++)
    for (int i = 0; all[s].group != GROUP_INVITES && i < all[s].count && warm.count < WARM; i++) warm.rooms[warm.count++] = aza_text(aza_str(all[s].rooms[i]->id));
  if (warm.count) aza_run(talk_pool(), warm_next, NULL);
}

// ==== what is known of it ==========================================================================

const char *talk_room(const Talk *t) { return t->room; }
const char *talk_root(const Talk *t) { return t->root; }
bool talk_ready(const Talk *t) { return t->ready; }
bool talk_whole(const Talk *t) { return t->whole; }
const char *talk_read_to(const Talk *t) { return t->read_to; }
uint64_t talk_turn(const Talk *t) { return t->turn; }
const Item *const *talk_items(const Talk *t, int *count) {
  *count = t->items ? t->items->count : 0;
  return t->items ? t->items->of : NULL;
}

static int latest_first(const void *a, const void *b) { int64_t x = ((const Reader *)a)->at, y = ((const Reader *)b)->at; return x > y ? -1 : x < y; }
int items_seen_by(const Items *in, const Item *i, Reader *out, int most, int *all_of_them) {
  int at = in ? in->count : 0, n = 0;
  while (at-- > 0 && in->of[at] != i && made(in->of[at])->key != made(i)->key) {}
  AZA_LIST(Reader) all = {};
  for (; at >= 0 && at < in->count; at++) {
    const Message *m = &in->of[at]->m;
    if (in->of[at]->kind != ITEM_MESSAGE) continue;
    for (int r = 0; r <= m->reader_count; r++) {              // whoever said something later read it too
      bool said = r == m->reader_count;
      if (said && m->mine) break;
      Reader one = said ? (Reader){.who = m->who, .name = m->name, .face = m->face, .at = m->at} : m->readers[r];
      size_t k = 0;
      while (k < all.count && !same_text(all.items[k].who, one.who)) k++;
      if (k == all.count) AZA_PUSH(&all, one);
      else if (!said) all.items[k] = one;
    }
  }
  if (all.count) qsort(all.items, all.count, sizeof *all.items, latest_first);
  for (; n < most && n < (int)all.count; n++) out[n] = all.items[n];
  if (all_of_them) *all_of_them = (int)all.count;
  free(all.items);
  return n;
}
int talk_seen_by(Talk *t, const Item *i, Reader *out, int most) { return items_seen_by(t->items, i, out, most, NULL); }

// ==== read, and typing =============================================================================

static uint64_t newest(const Talk *t) {
  int64_t i = item_last(t->items);
  return i < 0 ? 0 : made(t->items->of[i])->key;
}
static void read_now(Talk *t, uint64_t key) {
  if (t->marking != key) return;
  t->marking = 0;
  if (!t->looks || !t->ready || !t->open || newest(t) != key) return;
  t->marked = key;
  talk_ask(t, "markRead", ",\"fully\":true", false);          // the engine keeps to what others may see
}
static void reads(Talk *t) {
  uint64_t key = t->ready && t->open && t->kind != TALK_PINNED ? newest(t) : 0;   // old history being read isn't the chat read
  if (!key || key == t->marked || key == t->marking) return;
  t->marking = key;
  later(t, READ_AFTER, read_now, key);
}
void talk_look(Talk *t, bool at_end) {
  if (t->looks == at_end) return;
  t->looks = at_end;
  if (at_end) reads(t);
  else {
    t->marking = 0;
    leave_off(t);
  }
}
void talk_mark_read(Talk *t) {
  t->looks = true;
  reads(t);
}

static void typing_tell(Talk *t, bool on) {
  t->typing_said = on;
  AzaBuf b = {};
  AzaJsonOut out = {.buf = &b};
  aza_json_open(&out);
  aza_json_key(&out, "roomId"), aza_json_put_text(&out, t->room);
  aza_json_key(&out, "typing"), aza_json_put_bool(&out, on);
  aza_json_close(&out);
  ask_quietly("typing", b.at);
  aza_free(&b);
}
static void typing_pauses(Talk *t, uint64_t typed) { if (t->typing_said && t->typed == typed) typing_tell(t, false); }
void talk_typing(Talk *t, bool on) {
  if (!on) {
    t->typed++;
    if (t->typing_said && !t->over) typing_tell(t, false);
    return;
  }
  if (t->over || !you()->typing) return;
  uint64_t now = aza_ticks_ms();
  if (!t->typing_said || now - t->typing_at >= TYPING_AGAIN) t->typing_at = now, typing_tell(t, true);
  t->typed++;
  later(t, TYPING_ENDS, typing_pauses, t->typed);
}
