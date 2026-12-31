// What the screens watch. A feed is one watcher's: it knows what that watcher was given last, and its next update is the difference to how things
// are when it asks. Nothing is worked out in between, so a busy screen gets one update for many changes and a hidden one costs nothing.
//
// | Topic | View 0 | View 1 |
// |---|---|---|
// | `rooms` | the chat list | whether it's all there |
// | `spaces` | the spaces you're in | |
// | `timeline:<room>`, `timeline:<room>|<thread root or pinned>` | its rows, of a room those after its pages | whether it's loading, what was read up to, its first live page, whether all of its history is here |
// | `pages:<room>` | which pages of it changed since the last look; -1 for every one | |
// | `session`, `crypto`, `verification`, `settings`, `history`, `typing:<room>` | one row: the state, as JSON | |
// | `events` | what happened since the last look, each a name and JSON | |

#include <stdlib.h>

#include "../.deps/protocol/c/base/snap.h"
#include "engine.h"

enum { MOST_EVENTS = 4096 };  // kept for a watcher that isn't looking: a call's, and the end of the session
typedef enum { OF_ROOMS, OF_SPACES, OF_TIMELINE, OF_PAGES, OF_STATE, OF_EVENTS } FeedKind;
typedef void (*Told)(void *of, const Problem *p, AzaBuf *update);

struct Feed {
  Engine *e;
  char *topic;
  const char *key;       // after its colon
  FeedKind kind;
  uint64_t opening;      // of a timeline
  RowList shown;
  char *state;           // or what a timeline said of itself
  AZA_LIST(int64_t) pages;
  bool first, ended, new;
  Problem failed;
  Told told;             // whoever waits
  void *of;
};

// ---- told of something new

static void raise(Engine *e, Feed *f) { f->new = true, aza_raise(e->screens); }

void feeds_wake(Engine *e, const char *topic, AzaStr of) {
  size_t length = strlen(topic);
  for (size_t i = 0; i < e->feeds.count; i++) {
    Feed *f = e->feeds.items[i];
    if (!strncmp(f->topic, topic, length) && aza_same(aza_str(f->topic + length), of)) raise(e, f);
  }
}

void feeds_set(Engine *e, const char *topic, AzaStr of, AzaStr json) {
  AzaArena arena = {0};
  AzaStr name = CAT(&arena, aza_str(topic), of);
  char *was = map_get(&e->states, name);
  if (!was || !aza_same(aza_str(was), json)) {
    map_put(&e->states, name, aza_text(json)), free(was);
    feeds_wake(e, topic, of);
  }
  aza_arena_free(&arena);
}

void feeds_event(Engine *e, const char *name, AzaStr of, AzaStr json) {
  AzaArena arena = {0};
  if (e->happened.count >= MOST_EVENTS * 2) {
    free(e->happened.items[0]), free(e->happened.items[1]);
    memmove(e->happened.items, e->happened.items + 2, (e->happened.count -= 2) * sizeof *e->happened.items);
  }
  AZA_PUSH(&e->happened, aza_text(CAT(&arena, aza_str(name), of)));
  AZA_PUSH(&e->happened, aza_text(json));
  aza_arena_free(&arena);
  feeds_wake(e, "events", AZA_NONE);
}

// ---- one of them

Feed *feed_open(Engine *e, const char *topic) {
  Feed *f = AZA_NEW(Feed);
  f->e = e, f->topic = aza_text(aza_str(topic)), f->first = f->new = true;
  const char *colon = strchr(f->topic, ':');
  f->key = colon ? colon + 1 : "";
  f->kind = !strcmp(topic, "rooms") ? OF_ROOMS : !strcmp(topic, "spaces") ? OF_SPACES : !strcmp(topic, "events") ? OF_EVENTS
    : !strncmp(topic, "timeline:", 9) ? OF_TIMELINE : !strncmp(topic, "pages:", 6) ? OF_PAGES : OF_STATE;
  if (f->kind == OF_TIMELINE) view_open(e, f->key, &f->opening, &f->failed);
  if (!strncmp(topic, "typing:", 7)) typing_tell(e, aza_str(f->key));
  AZA_PUSH(&e->feeds, f);
  return f;
}

static void feed_free(Feed *f) {
  row_list_free(&f->shown), problem_free(&f->failed);
  free(f->topic), free(f->state), free(f->pages.items), free(f);
}

void feed_next(Feed *f, Told told, void *of) { f->told = told, f->of = of, aza_raise(f->e->screens); }

void feed_end(Feed *f) {  // whoever waits on it hears so, and then it's gone
  if (f->ended) return;
  f->ended = true;
  if (f->kind == OF_TIMELINE) view_close(f->e, f->key, f->opening);
  aza_raise(f->e->screens);
}

static void show(Feed *f, const RowList *now) {
  RowList copy = {0};
  for (size_t i = 0; i < now->count; i++) AZA_PUSH(&copy, aza_snap_hold(now->items[i]));
  row_list_free(&f->shown);
  f->shown = copy;
}

static bool say_state(Feed *f, Changes *u, uint32_t view, AzaStr state, void (*put)(Cells *c, const void *of), uint32_t columns, const void *of) {  // unless it's what was said
  if (f->state && aza_same(aza_str(f->state), state)) return false;
  free(f->state), f->state = aza_text(state);
  Cells c = {.columns = columns};
  put(&c, of);
  changes_whole(u, view, &c);
  return true;
}
static void put_text(Cells *c, const void *of) { cells_text(c, *(const AzaStr *)of); }
static void put_flag(Cells *c, const void *of) { cells_int(c, *(const bool *)of); }

typedef struct { Paging paging; AzaStr read; int64_t page; bool whole; } Standing;
static void put_about(Cells *c, const void *of) {
  const Standing *a = of;
  cells_int(c, a->paging), cells_text(c, a->read), cells_int(c, a->page > 0 ? a->page : 0), cells_int(c, a->whole);  // JavaScript's numbers end before the lowest: no pages at all
}

static bool timeline_changes(Feed *f, Changes *u, AzaArena *arena) {
  Engine *e = f->e;
  View *v = map_get(&e->views, aza_str(f->key));
  if (f->failed.is) return false;
  if (!v || v->opening != f->opening) return problem(&f->failed, CANCELLED, "Cancelled");
  view_now(e, v);
  if (v->failed.is) { f->failed = problem_copy(&v->failed); return false; }
  if (v->kind == VIEW_OPENING) return false;
  bool any = changes_add(u, 0, ROW_COLUMNS, &f->shown, &v->rows);
  if (any) show(f, &v->rows);
  const Chat *c = chat_of(e, v->room);
  Standing a = {.paging = v->paging, .page = page_of(v->from), .whole = !c || runs_complete(&c->rec)};
  const char *read = c ? map_get(&c->rec.account, S("m.fully_read")) : NULL;  // said even when its message is outside what's shown
  if (read) a.read = str_at(aza_json_read(arena, aza_str(read), NULL), "event_id");
  // Pages are read from the store: they're whole once what's before the live end is in it too.
  for (size_t i = 0; c && a.whole && i < c->unsaved.count; i++) a.whole = c->unsaved.items[i]->rec.seq >= page_start(a.page);
  AzaStr all = aza_put_format(arena, "%d %.*s %lld %d", a.paging, AZA_ARG(a.read), (long long)a.page, a.whole);
  return say_state(f, u, 1, all, put_about, 4, &a) || any;
}

static bool feed_changes(Feed *f, Changes *u, AzaArena *arena) {
  Engine *e = f->e;
  bool any = false;
  switch (f->kind) {
    case OF_ROOMS:
      any = changes_add(u, 0, 21, &f->shown, &e->list);
      if (any) show(f, &e->list);
      any |= say_state(f, u, 1, e->list_loaded ? S("1") : S("0"), put_flag, 1, &e->list_loaded);
      break;
    case OF_SPACES: {
      RowList now = spaces_of(e);
      if (f->first) {
        Cells c = {.columns = 7};
        for (size_t i = 0; i < now.count; i++) cells_more(&c, now.items[i]->cells);
        changes_whole(u, 0, &c), any = true;
      } else any = changes_add(u, 0, 7, &f->shown, &now);
      row_list_free(&f->shown), f->shown = now;
      break;
    }
    case OF_TIMELINE: any = timeline_changes(f, u, arena); break;
    case OF_PAGES:
      if (f->pages.count) {
        Cells c = {.columns = 1};
        for (size_t i = 0; i < f->pages.count; i++) cells_int(&c, f->pages.items[i] < 0 ? -1 : f->pages.items[i]);
        changes_whole(u, 0, &c), f->pages.count = 0, any = true;
      }
      break;
    case OF_STATE: {
      const char *state = map_get(&e->states, aza_str(f->topic));
      AzaStr s = aza_str(state);
      if (state) any = say_state(f, u, 0, s, put_text, 1, &s);
      break;
    }
    case OF_EVENTS:
      if (e->happened.count) {
        Cells c = {.columns = 2};
        for (size_t i = 0; i < e->happened.count; i++) cells_text(&c, aza_str(e->happened.items[i])), free(e->happened.items[i]);
        changes_whole(u, 0, &c), e->happened.count = 0, any = true;
      }
      break;
  }
  return any;
}

static int by_page(const void *a, const void *b) {
  int64_t x = *(const int64_t *)a, y = *(const int64_t *)b;
  return (x > y) - (x < y);
}

void pages_announce(Engine *e, AzaStr room, const int64_t *at, size_t count) {
  for (size_t i = 0; count && i < e->feeds.count; i++) {
    Feed *f = e->feeds.items[i];
    if (f->kind != OF_PAGES || !aza_same(aza_str(f->key), room)) continue;
    for (size_t k = 0; k < count; k++) {
      bool there = false;
      for (size_t n = 0; n < f->pages.count && !there; n++) there = f->pages.items[n] == at[k];
      if (!there) AZA_PUSH(&f->pages, at[k]);
    }
    qsort(f->pages.items, f->pages.count, sizeof *f->pages.items, by_page);
    raise(e, f);
  }
}

// Those that have something new, one after the other.
static void answer(Engine *e) {
  for (size_t i = 0; i < e->feeds.count; i++) {
    Feed *f = e->feeds.items[i];
    if (!f->told && !f->ended) continue;
    if (!f->new && !f->ended && !e->closed) continue;
    f->new = false;
    Changes u = {0};
    AzaArena arena = {0};
    Problem p = {0};
    changes_begin(&u, f->first);
    bool over = f->ended || e->closed, any = !over && feed_changes(f, &u, &arena);
    aza_arena_free(&arena);
    if (over) aza_clear(&u.bytes);
    else if (f->failed.is) p = problem_copy(&f->failed);
    else if (!any) { aza_free(&u.bytes); continue; }
    if (any) f->first = false;
    Told told = f->told;
    void *of = f->of;
    f->told = NULL;
    bool gone = f->ended;
    if (gone) {
      e->feeds.items[i] = e->feeds.items[--e->feeds.count];
      feed_free(f);
    }
    AWAY(e) if (told) told(of, p.is ? &p : NULL, &u.bytes);
    aza_free(&u.bytes), problem_free(&p);
    i = SIZE_MAX;  // what there is may be another by now: from the first on
  }
}

static void tell(void *of) {
  Engine *e = of;
  for (bool over = false; !over;) {
    aza_wait(e->screens, NULL, AZA_FOREVER);
    turn_take(e);
    over = e->closed;
    if (e->orders) e->orders(e, e->orders_of);
    answer(e);
    turn_give(e);
  }
}

void feeds_begin(Engine *e) { e->screens = aza_signal_new(), e->teller = aza_thread_new("screens", AZA_QUICK, tell, e); }

void feeds_end(Engine *e) {
  if (!e->teller) return;
  aza_raise(e->screens), aza_thread_join(e->teller), aza_signal_free(e->screens);
  e->teller = NULL, e->screens = NULL;
  for (size_t i = 0; i < e->feeds.count; i++) feed_free(e->feeds.items[i]);
  free(e->feeds.items), e->feeds.items = NULL, e->feeds.count = 0;
  for (size_t i = 0; i < e->happened.count; i++) free(e->happened.items[i]);
  free(e->happened.items), e->happened.items = NULL, e->happened.count = 0;
}
