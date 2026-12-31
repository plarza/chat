// Every chat's whole history, read in while nobody waits: in one go where the server can (`network.aza.history` in our own), and page by page where it
// can't, the chat on screen first and then those last written in. And with it small pictures of all that's in them.

#include <stdlib.h>
#include <zstd.h>

#include "../.deps/protocol/c/base/snap.h"
#include "engine.h"
#include "media.h"
#include "pack.h"

#define PATH "/_matrix/client/unstable/network.aza.history"
enum {
  FIRST = 1 << 10, MOST = 1 << 14,  // events stored as one: few at first, so that the newest of every chat are there at once, then twice as many each time
  AGAIN_MS = 1 << 16,               // until a stream is asked for again that the server wouldn't begin
  RETRY_MS = 1 << 18,               // until a page is that failed
  PAGE = 512,
};

struct History {
  char *open, *active;
  Map retry;                        // room → when it's asked for again, uint64_t *
  Map asked;                        // sessions the key backup was asked for
  uint64_t came;                    // one more each time more of it is stored
  uint64_t stream_at;
  bool wanted, streaming, woken;    // `wanted`: somebody waits for more
  // Pictures that can't be had now, and the connection that was on.
  Unpictureds left;
  AzaArena left_arena;
  int left_on;
};

static History *history(Engine *e) {
  if (!e->history) e->history = AZA_NEW(History), e->history->left_on = -1;
  return e->history;
}

void history_free(Engine *e) {
  History *h = e->history;
  if (!h) return;
  map_free(&h->retry, free), map_free(&h->asked, NULL), free(h->open), free(h->active);
  for (size_t i = 0; i < h->left.count; i++) free(h->left.items[i].missing.items);
  free(h->left.items), aza_arena_free(&h->left_arena), free(h);
  e->history = NULL;
}

static bool needed(Chat *c) { return c->rec.membership == JOINED && !room_space(&c->rec) && !runs_complete(&c->rec); }

void history_notify(Engine *e, const Texts *changed) { (void)changed, history(e)->woken = true, engine_news(e); }
void history_prefer(Engine *e, AzaStr room) { History *h = history(e); free(h->open), h->open = aza_text(room), h->woken = true, engine_news(e); }

bool history_pending(Engine *e, const Texts *of) {
  if (!of && !e->list_loaded) return true;
  MAP_EACH(k, &e->chats) if ((!of || texts_have(of, k->key)) && needed(k->value)) return true;
  return false;
}

bool history_more(Engine *e, AzaStr room, Problem *p) {
  History *h = history(e);
  uint64_t came = h->came;
  free(map_take(&h->retry, room));
  if (!h->streaming) free(h->open), h->open = aza_text(room);
  h->wanted = h->woken = true, engine_news(e);
  UNTIL(e, 30000, h->came != came || !history_pending(e, &(Texts){.items = &room, .count = 1}));
  return !engine_over(e, p);
}

// ---- in one go

typedef struct {
  pthread_mutex_t lock;
  pthread_cond_t changed;
  AzaBuf bytes;             // came and not looked at yet
  bool over, good;
  Problem why;
  Engine *e;
  AzaStr body;
} Flow;

static bool flow_piece(void *of, AzaStr piece) {
  Flow *f = of;
  pthread_mutex_lock(&f->lock);
  aza_add(&f->bytes, piece);
  pthread_cond_signal(&f->changed);
  pthread_mutex_unlock(&f->lock);
  return true;
}
static void flow_run(void *of) {
  Flow *f = of;
  AzaAnswer answer;
  bool good = net_send(f->e->net, &(Call){.method = "POST", .path = S(PATH), .body = f->body, .timeout_ms = 1 << 16, .piece = flow_piece, .context = f, .once = true}, &answer, &f->why);
  aza_answer_free(&answer);
  pthread_mutex_lock(&f->lock);
  f->over = true, f->good = good;
  pthread_cond_signal(&f->changed);
  pthread_mutex_unlock(&f->lock);
}

typedef struct { AzaStr id, at; bool known; } Asked1;  // `at`: where it goes on by what's kept; `known`: it's still there

static bool store_some(Engine *e, Map *touched, Problem *p) {
  if (!touched->count) return true;
  Texts rooms = {0};
  MAP_EACH(k, touched) {
    AZA_PUSH(&rooms, k->key);
    Chat *c = chat_of(e, k->key);
    if (c) c->leases++, chat_let_go(e, k->key);
  }
  Batch *b = batch_new();
  send_put(b, e);
  bool good = engine_save(e, b, false, p);
  if (good) chats_changed(e, &rooms), history(e)->came++, engine_news(e);
  free(rooms.items), map_free(touched, NULL);
  return good;
}

void absorb_members(Engine *e, AzaStr room, const AzaJson *state);
bool place_back(Engine *e, AzaStr room, AzaStr token, AzaStr next, Record *recs, size_t count, const Map *known, AzaArena *arena);

static size_t keep_line(Engine *e, Asked1 *rooms, size_t count, AzaArena *all, AzaStr json, Map *touched) {
  AzaArena arena = {0};
  const AzaJson *line = aza_json_read(&arena, json, NULL), *events = aza_json_get(line, "events");
  size_t which = (size_t)aza_json_int(aza_json_get(line, "room"), -1), n = 0;
  AzaStr from = str_at(line, "from"), next = str_at(line, "next");
  uint64_t held;
  if (which < count && !from.at) {
    if (json_uint(aza_json_get(line, "count"), &held)) pages_expect(e, rooms[which].id, held);
  } else if (which < count) {
    Asked1 *r = &rooms[which];
    // A chat that was never read has no token: its first part starts at its newest. A part that doesn't go on from what's kept isn't.
    if (r->known && (!r->at.at || aza_same(r->at, from))) {
      Record *recs = AZA_PUTS(&arena, Record, aza_json_is(events, AZA_LISTED) ? events->count + 1 : 1);
      Texts ids = {0};
      if (aza_json_is(events, AZA_LISTED)) AZA_EACH(one, events) {
        recs[n].raw = json_text(&arena, one);
        crypto_decrypt(e, r->id, &recs[n++], &arena);
        if (str_at(one, "event_id").at) AZA_PUSH(&ids, str_at(one, "event_id"));
      }
      // Only where there's something older can a part overlap what's stored.
      const Chat *c = chat_of(e, r->id);
      Map known = {0};
      if (c && runs_gap(&c->rec) > 0) known_places(e, r->id, &ids, &known, NULL);
      absorb_members(e, r->id, aza_json_get(line, "members"));
      r->known = !e->closed && place_back(e, r->id, r->at, next, recs, n, &known, &arena) && next.at;
      r->at = aza_put_str(all, next);
      map_put(touched, r->id, NULL);
      map_free(&known, free), free(ids.items);
    } else r->known = false;
  }
  aza_arena_free(&arena);
  return n;
}

static int newest_first(const void *a, const void *b) {
  uint64_t x = (*(Chat *const *)a)->rec.activity, y = (*(Chat *const *)b)->rec.activity;
  return (x < y) - (x > y);
}

// Those whose history isn't all here, the one on screen first.
static Texts wanting(Engine *e, AzaArena *arena) {
  struct { Chat **items; size_t count, room; } all = {0};
  Texts out = {0};
  History *h = history(e);
  uint64_t now = aza_ticks_ms();
  MAP_EACH(k, &e->chats) {
    const uint64_t *at = map_get(&h->retry, k->key);
    if (needed(k->value) && (!at || *at <= now)) AZA_PUSH(&all, k->value);
  }
  if (all.count) qsort(all.items, all.count, sizeof *all.items, newest_first);
  for (int first = 1; first >= 0; first--) for (size_t i = 0; i < all.count; i++)
    if ((h->open && aza_same(all.items[i]->rec.id, aza_str(h->open))) == first) AZA_PUSH(&out, aza_put_str(arena, all.items[i]->rec.id));
  free(all.items);
  return out;
}

typedef enum { STREAM_ALL, STREAM_NONE, STREAM_CUT, STREAM_NOT_NOW } Streamed;

static Streamed stream_once(Engine *e, size_t *got) {
  AzaArena arena = {0};
  Texts ids = wanting(e, &arena);
  if (!ids.count) { aza_arena_free(&arena); return STREAM_ALL; }
  Asked1 *rooms = AZA_PUTS(&arena, Asked1, ids.count);
  AzaBuf b = {0};
  AzaJsonOut o = {.buf = &b};
  aza_json_open(&o), aza_json_key(&o, "rooms"), aza_json_open_list(&o);
  for (size_t i = 0; i < ids.count; i++) {
    const Room *r = &chat_of(e, ids.items[i])->rec;
    int gap = runs_gap(r);
    rooms[i] = (Asked1){ids.items[i], gap < 0 ? AZA_NONE : aza_put_str(&arena, r->chunks.items[gap].back), true};
    aza_json_open(&o), aza_json_key(&o, "id"), aza_json_put_str(&o, rooms[i].id);
    if (rooms[i].at.at) aza_json_key(&o, "from"), aza_json_put_str(&o, rooms[i].at);
    aza_json_close(&o);
  }
  aza_json_close_list(&o), aza_json_close(&o);
  Flow f = {.e = e, .body = aza_put_str(&arena, aza_all(&b))};
  pthread_mutex_init(&f.lock, NULL), pthread_cond_init(&f.changed, NULL);
  aza_free(&b);
  AzaThread *thread = aza_thread_new("history", AZA_BACKGROUND, flow_run, &f);
  ZSTD_DStream *z = ZSTD_createDStream();
  char *out = aza_alloc(1 << 18);
  AzaBuf text = {0};
  Map touched = {0};
  size_t kept = 0, together = FIRST;
  bool whole = false, bad = false, over = false;
  while (!over && !bad && !e->closed) {
    AzaBuf in;
    AWAY(e) {
      pthread_mutex_lock(&f.lock);
      while (!f.bytes.length && !f.over) pthread_cond_wait(&f.changed, &f.lock);
      in = f.bytes, f.bytes = (AzaBuf){0}, over = f.over;
      pthread_mutex_unlock(&f.lock);
      ZSTD_inBuffer from = {in.at, in.length, 0};
      while (from.pos < from.size || (in.length && from.size)) {
        ZSTD_outBuffer to = {out, 1 << 18, 0};
        size_t left = ZSTD_decompressStream(z, &to, &from);
        if (ZSTD_isError(left)) { bad = true; break; }
        aza_add(&text, (AzaStr){out, to.pos}), whole = !left;
        if (from.pos == from.size && to.pos < to.size) break;  // a full buffer may have more behind it
      }
    }
    aza_free(&in);
    AzaStr rest = aza_all(&text);
    for (const char *end; !e->closed && (end = memchr(rest.at, '\n', rest.length));) {
      AzaStr line = aza_upto(rest, (size_t)(end - rest.at));
      rest = aza_from(rest, line.length + 1);
      size_t n = line.length ? keep_line(e, rooms, ids.count, &arena, line, &touched) : 0;
      kept += n, *got += n;
      if (kept < together) continue;
      together = together < MOST ? together * 2 : MOST, kept = 0;
      if (!store_some(e, &touched, NULL)) { bad = true; break; }
    }
    size_t left = rest.length;
    if (left && rest.at != text.at) memmove(text.at, rest.at, left);
    text.length = left;
  }
  if (!e->closed) store_some(e, &touched, NULL);
  AWAY(e) aza_thread_join(thread);
  // Cut off, it looks like any end; only a whole one closes what it's packed in.
  Streamed is = f.good && !bad ? whole ? STREAM_ALL : STREAM_CUT : f.why.status == 404 || f.why.status == 405 ? STREAM_NONE : *got ? STREAM_CUT : STREAM_NOT_NOW;
  problem_free(&f.why), pthread_mutex_destroy(&f.lock), pthread_cond_destroy(&f.changed);
  ZSTD_freeDStream(z), free(out), aza_free(&text), aza_free(&f.bytes), map_free(&touched, NULL), free(ids.items), aza_arena_free(&arena);
  return is;
}

static void stream(Engine *e) {
  History *h = history(e);
  h->streaming = true;
  for (;;) {
    size_t got = 0;
    Streamed is = stream_once(e, &got);
    if (e->closed) break;
    // Cut on the way, it goes on from the last part that came whole.
    if (is == STREAM_CUT && got && engine_rest(e, 256)) continue;
    h->stream_at = is == STREAM_ALL ? aza_ticks_ms() : is == STREAM_NONE ? UINT64_MAX : aza_ticks_ms() + AGAIN_MS;
    break;
  }
  h->streaming = false, h->came++, engine_news(e);
}

// ---- page by page

// Asks the key backup for the sessions stored events wait for, each once.
static void find_keys(Engine *e) {
  AzaArena arena = {0};
  Missings all = {0}, new = {0};
  AWAY(e) archive_missing(e->store, &arena, &all, NULL);
  for (size_t i = 0; i < all.count && !e->closed; i++) if (!map_has(&history(e)->asked, all.items[i].session)) {
    map_put(&history(e)->asked, all.items[i].session, NULL);
    AZA_PUSH(&new, all.items[i]);
  }
  if (new.count && !e->closed) backup_fetch(e, new.items, new.count);
  free(all.items), free(new.items), aza_arena_free(&arena);
}

static void tidy(Engine *e) {
  for (bool more = true; more && !e->closed && !history(e)->wanted;) AWAY(e) if (!archive_compact(e->store, &more, NULL) || !more) archive_mend(e->store, &more, NULL);
}

void history_run(Engine *e, void *of) {
  (void)of;
  History *h = history(e);
  UNTIL(e, 1ull << 40, e->list_loaded && e->sync.pos);
  UNTIL(e, 1500, h->wanted);
  if (!e->closed) backup_fetch(e, NULL, 0);
  if (!e->closed) stream(e);
  size_t pages = 0;
  while (!e->closed) {
    AzaArena arena = {0};
    Texts ids = wanting(e, &arena);
    if (!ids.count) {
      free(ids.items), aza_arena_free(&arena);
      find_keys(e), tidy(e);
      feeds_set(e, "history", AZA_NONE, S("{\"reading\":false}"));
      uint64_t next = aza_ticks_ms() + (1ull << 40), now = aza_ticks_ms();
      MAP_EACH(k, &h->retry) if (*(uint64_t *)k->value < next) next = *(uint64_t *)k->value;
      h->woken = false;
      UNTIL(e, next > now ? next - now : 0, h->woken && history_pending(e, NULL) && ({ AzaArena a = {0}; Texts t = wanting(e, &a); bool any = t.count; free(t.items), aza_arena_free(&a); h->woken = false; any; }));
      feeds_set(e, "history", AZA_NONE, S("{\"reading\":true}"));
      continue;
    }
    AzaStr id = ids.items[0];
    free(h->active), h->active = aza_text(id), h->wanted = false;
    Problem p = {0};
    bool good = page_back(e, id, PAGE, &p);
    if (e->closed) { problem_free(&p), free(ids.items), aza_arena_free(&arena); break; }
    if (!good) {
      aza_log("a page of history failed: %d %s", p.status, p.code);
      uint64_t *at = AZA_NEW(uint64_t);
      *at = aza_ticks_ms() + RETRY_MS;
      free(map_take(&h->retry, id)), map_put(&h->retry, id, at);
    } else free(map_take(&h->retry, id));
    problem_free(&p);
    h->came++, engine_news(e);
    Chat *c = chat_of(e, id);
    if (good && (++pages % 16 == 0 || (c && room_encrypted(&c->rec) && runs_complete(&c->rec)))) find_keys(e);
    // A page past where the stream had to end (events only other servers have): what's below comes in one go again.
    if (good && c && needed(c) && aza_ticks_ms() >= h->stream_at) stream(e);
    free(ids.items), aza_arena_free(&arena);
  }
}

// ---- small pictures
// A small one of every picture, made once its page is: the server makes them where it can, and what's encrypted is fetched whole and made small here.

enum { SIDE = 240, LARGEST = 1 << 16, PAGES = 4 };
static Shrink shrinks;
static _Atomic int allowed = PICTURES_ALL;
void pictures_shrink(Shrink with) { shrinks = with; }
void pictures_allow(int what) { allowed = what; }

// The picture that's being made small, in the store: one that takes the app with it is found there at the next start, and nobody tries it again.
static void mark(Engine *e, AzaStr source) {
  Batch *b = batch_new();
  AzaBuf v = {0};
  if (source.at) pack_str(&v, source), batch_meta(b, "shrinking", &v);
  else batch_drop_meta(b, "shrinking");
  AWAY(e) archive_commit(e->store, b, false, NULL);
}

static AzaStr ended_list(Engine *e, AzaArena *arena, Texts *out) {
  AzaStr all, now;
  AWAY(e) archive_meta(e->store, arena, "unshrinkable", &all, NULL), archive_meta(e->store, arena, "shrinking", &now, NULL);
  const AzaJson *list = all.at ? unpack_json(&(Unpack){.rest = all}, arena) : NULL;
  if (aza_json_is(list, AZA_LISTED)) AZA_EACH(s, list) if (aza_json_str(s).at) AZA_PUSH(out, s->text);
  return now.at ? unpack_str(&(Unpack){.rest = now}) : AZA_NONE;
}

void pictures_load(Engine *e) {
  AzaArena arena = {0};
  Texts ended = {0};
  AzaStr now = ended_list(e, &arena, &ended);
  if (now.at) {
    aza_log("a picture ended the app as it was made small");
    if (!texts_have(&ended, now)) AZA_PUSH(&ended, now);
    size_t from = ended.count > 64 ? ended.count - 64 : 0;
    AzaBuf v = {0};
    pack_list(&v, ended.count - from);
    for (size_t i = from; i < ended.count; i++) pack_str(&v, ended.items[i]);
    Batch *b = batch_new();
    batch_meta(b, "unshrinkable", &v), batch_drop_meta(b, "shrinking");
    AWAY(e) archive_commit(e->store, b, true, NULL);
  }
  free(ended.items), aza_arena_free(&arena);
}

// Kept by our own server? One of another's would have ours fetch the original and keep it for good: that's for pictures someone looks at.
static bool ours(Engine *e, AzaStr source) {
  ptrdiff_t at = aza_find(source, S("mxc://"));
  if (at < 0) return true;
  AzaStr rest = aza_from(source, (size_t)at + 6), me = e->me;
  aza_split(&me, S(":"));
  return aza_same(aza_split(&rest, S("/")), me);
}

// Its bytes, or none when there is none to be had, which isn't asked again; false: another time.
static bool shrink_one(Engine *e, AzaStr source, const Texts *ended, AzaBuf *out, bool *skip) {
  if (texts_have(ended, source)) return true;
  Media m = {0};
  Problem p = {0};
  bool good = media_small(e, source, SIDE, NULL, &m, &p);
  if (!good) {
    bool none = p.is == INVALID || p.is == CRYPTO || (p.is == SERVER && ((p.status >= 400 && p.status <= 404) || p.status == 410 || p.status == 413 || p.status == 415 || p.status == 501));
    *skip = p.is == SERVER && p.status == 500;  // it fails at this one: the others don't wait for it
    problem_free(&p);
    return none;
  }
  if (!shrinks) { if (m.bytes.length <= LARGEST) aza_add(out, aza_all(&m.bytes)); }
  else {
    mark(e, source);
    uint8_t *small = NULL;
    size_t length = 0;
    AWAY(e) small = shrinks((const uint8_t *)m.bytes.at, m.bytes.length, &length);
    if (small) aza_add(out, aza_bytes(small, length));
    free(small);
    if (!e->closed) mark(e, AZA_NONE);
  }
  media_free(&m);
  return !e->closed;
}

int pictures_some(Engine *e, AzaStr open) {
  History *h = history(e);
  int on = allowed;
  if (h->left_on != on) {
    for (size_t i = 0; i < h->left.count; i++) free(h->left.items[i].missing.items);
    h->left.count = 0, aza_arena_free(&h->left_arena), h->left_on = on;
  }
  if (on == PICTURES_NONE) return 0;
  AzaArena arena = {0};
  Unpictureds pages = {0};
  Texts ended = {0};
  ended_list(e, &arena, &ended);
  bool good;
  AWAY(e) good = archive_unpictured(e->store, &arena, open, &h->left, PAGES, &pages, NULL);
  int more = good && pages.count == PAGES;
  for (size_t i = 0; i < pages.count && good && !e->closed; i++) {
    Unpictured *u = &pages.items[i];
    AZA_LIST(Small) got = {0};
    bool all = true;
    for (size_t k = 0; k < u->missing.count && good; k++) {
      AzaStr source = u->missing.items[k];
      if ((on != PICTURES_ALL && aza_find(source, S("\"file\"")) >= 0) || !ours(e, source)) { all = false; continue; }
      AzaBuf b = {0};
      bool skip = false;
      if (shrink_one(e, source, &ended, &b, &skip)) AZA_PUSH(&got, ((Small){source, aza_put_str(&arena, aza_all(&b))}));
      else if (skip) all = false;
      else good = false;
      aza_free(&b);
    }
    if (good && !all) AZA_PUSH(&h->left, ((Unpictured){.room = u->room, .at = u->at, .shape = aza_put_str(&h->left_arena, u->shape)}));
    if (good && (all || got.count)) AWAY(e) archive_pictured(e->store, u, got.items, got.count, all, NULL);
    free(got.items);
  }
  for (size_t i = 0; i < pages.count; i++) free(pages.items[i].missing.items);
  free(pages.items), free(ended.items), aza_arena_free(&arena);
  return e->closed ? 0 : good ? more : -1;
}
