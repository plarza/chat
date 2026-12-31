// The store against the Rust engine's: the same steps on two files, the same answers and the same file; then each opens what the other left.
#include "../archive.h"
#include "made_up.h"

#include <sys/stat.h>
#include <unistd.h>

#include "../../.deps/protocol/c/base/snap.h"

static const uint8_t KEY[32] = {7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7};
static const char *a_room_id(Dice *d) { return ONE_OF(d, "!a:x", "!a:x", "!a:x", "!b:x", "!none:x"); }
static const char *a_term(Dice *d) { return ONE_OF(d, "", " ", "mira", "hello", "llo th", "é日本", "👍", "the", "a <b>", "http", "x.y", "日", "s o", "m", "zzz", "jo"); }

static void some_ids(Dice *d, Out *o) {
  aza_json_open_list(o);
  for (size_t n = below(d, 5); n--;) text(o, an_id(d));
  aza_json_close_list(o);
}

static void make_store(Dice *d, AzaBuf *arg) {
  Out o = {.buf = arg};
  id_count = 8 + below(d, chance(d, 4) ? 1200 : 60);
  int64_t start = ((int64_t)1 << 32) + (chance(d, 2) ? 0 : 200), low = start, high = start;
  aza_json_open(&o);
  key(&o, "me"), text(&o, "@me:x");
  key(&o, "steps"), aza_json_open_list(&o);
  for (size_t steps = 1 + below(d, 6); steps--;) {
    aza_json_open_list(&o);
    for (size_t parts = 1 + below(d, 3); parts--;) {
      const char *room = ONE_OF(d, "!a:x", "!a:x", "!a:x", "!b:x");
      size_t what = below(d, 16);
      if (what < 10) {
        // A page back from the oldest, or on from the newest; sometimes some that are there already.
        bool back = chance(d, 2), again = chance(d, 5);
        size_t count = 1 + below(d, chance(d, 3) ? id_count : 8);
        for (size_t i = 0; i < count; i++) {
          int64_t seq = again && high > low ? low + (int64_t)below(d, (size_t)(high - low)) : back ? --low : high++;
          char id[24];
          snprintf(id, sizeof id, "$%lld", (long long)(seq - start) + (long long)id_count / 2);  // each place has an id of its own
          aza_json_open_list(&o), text(&o, "event"), text(&o, room), a_record(d, &o, seq, id), aza_json_close_list(&o);
        }
      } else if (what == 10) aza_json_open_list(&o), text(&o, "drop"), text(&o, room), aza_json_put_int(&o, low + (int64_t)below(d, (size_t)(high - low) + 1)), aza_json_close_list(&o);
      else if (what == 11 && chance(d, 4)) aza_json_open_list(&o), text(&o, ONE_OF(d, "clear", "leave")), text(&o, "!b:x"), aza_json_close_list(&o);
      else if (what == 12) aza_json_open_list(&o), text(&o, "meta"), text(&o, ONE_OF(d, "sync", "x")), raw(&o, ONE_OF(d, "{\"pos\":\"1\",\"n\":[1,-2,null]}", "\"é\"")), aza_json_close_list(&o);
      else if (what == 13) aza_json_open_list(&o), text(&o, "file"), text(&o, ONE_OF(d, "f", "g")), text(&o, a_word(d)), aza_json_close_list(&o);
      else if (what == 14) aza_json_open_list(&o), text(&o, "index"), text(&o, room), aza_json_put_bool(&o, chance(d, 2)), aza_json_close_list(&o);
    }
    aza_json_close_list(&o);
  }
  aza_json_close_list(&o);
  key(&o, "people"), aza_json_open(&o);
  if (chance(d, 2)) {
    key(&o, "!a:x"), aza_json_open(&o);
    key(&o, "names"), aza_json_open(&o);
    static const char *const users[] = {"@:x", "@a:x", "@b:x", "@c:y.org", "@me:x", "me"};
    for (int i = 0; i < 6; i++) if (chance(d, 2)) {
      key(&o, users[i]), aza_json_open_list(&o), text(&o, a_word(d));
      if (chance(d, 2)) text(&o, "mxc://p/p"); else aza_json_put_null(&o);
      aza_json_put_bool(&o, chance(d, 4)), aza_json_close_list(&o);
    }
    aza_json_close(&o);
    key(&o, "ignored"), raw(&o, ONE_OF(d, "[]", "[]", "[\"@c:y.org\"]", "[\"@b:x\",\"@:x\"]"));
    key(&o, "receipts"), aza_json_open_list(&o);
    uint64_t ts = 100;
    for (int i = 0; i < 6; i++) if (chance(d, 2)) aza_json_open_list(&o), aza_json_put_int(&o, low + (int64_t)below(d, (size_t)(high - low) + 1)), text(&o, users[i]), aza_json_put_uint(&o, ts--), aza_json_close_list(&o);
    aza_json_close_list(&o);
    key(&o, "whole"), aza_json_put_bool(&o, chance(d, 2));
    key(&o, "pending"), aza_json_open_list(&o);
    for (size_t n = below(d, 3); n--;) a_record(d, &o, 0, "$pending");
    aza_json_close_list(&o);
    key(&o, "gone"), some_ids(d, &o);
    key(&o, "pages"), aza_json_open_list(&o);
    for (int64_t at = low >> 8; at <= high >> 8; at++) if (chance(d, 2)) aza_json_put_int(&o, at);
    aza_json_close_list(&o);
    aza_json_close(&o);
  }
  aza_json_close(&o);
  key(&o, "asks"), aza_json_open_list(&o);
#define PLACE() (low - 4 + (int64_t)below(d, (size_t)(high - low) + 8))
  for (size_t n = 24; n--;) {
    static const char *const kinds[] = {"before", "range", "positions", "edits", "by_id", "waiting", "missing", "about", "meta", "file", "table", "pages", "pages", "pages", "find_page", "unpictured",
                                        "search", "search", "search", "search", "search", "search", "search", "search"};
    const char *kind = kinds[n];
    aza_json_open_list(&o), text(&o, kind);
    if (!strcmp(kind, "search")) {
      aza_json_open(&o);
      key(&o, "term"), raw(&o, ""), arg->length -= 0;
      AzaBuf term = {0};
      aza_add_format(&term, "\"%s\"", a_term(d));
      aza_add(arg, aza_all(&term)), aza_free(&term);
      o.more = true;
      if (chance(d, 2)) key(&o, "rooms"), raw(&o, ONE_OF(d, "[]", "[\"!a:x\"]", "[\"!a:x\"]", "[\"!b:x\",\"!a:x\"]", "[\"!none:x\"]"));
      if (chance(d, 4)) key(&o, "ignored"), raw(&o, "[\"@a:x\",\"@c:y.org\"]");
      if (chance(d, 4)) key(&o, "before"), aza_json_put_int(&o, 1700000000000 / 125 + (int64_t)below(d, 64) - 32);
      key(&o, "limit"), aza_json_put_uint(&o, 1 + below(d, 12));
      if (chance(d, 4)) key(&o, "sender"), text(&o, a_user(d));
      if (chance(d, 4)) key(&o, "from"), aza_json_put_uint(&o, 1700000000000 + below(d, 3));
      if (chance(d, 4)) key(&o, "to"), aza_json_put_uint(&o, 1700000000000 + below(d, 4));
      key(&o, "is"), raw(&o, chance(d, 2) ? "[]" : ONE_OF(d, "[\"photo\"]", "[\"file\"]", "[\"voice\",\"file\"]", "[\"link\"]", "[\"link\",\"photo\"]"));
      aza_json_close(&o);
    } else if (!strcmp(kind, "unpictured")) { if (chance(d, 2)) text(&o, "!b:x"); else aza_json_put_null(&o); }
    else if (!strcmp(kind, "meta") || !strcmp(kind, "file")) text(&o, ONE_OF(d, "sync", "x", "f", "g"));
    else {
      text(&o, a_room_id(d));
      if (!strcmp(kind, "before")) aza_json_put_int(&o, PLACE()), aza_json_put_uint(&o, 1 + below(d, 9));
      else if (!strcmp(kind, "range")) aza_json_put_int(&o, PLACE()), aza_json_put_int(&o, PLACE()), aza_json_put_bool(&o, chance(d, 2));
      else if (!strcmp(kind, "positions") || !strcmp(kind, "edits") || !strcmp(kind, "by_id")) some_ids(d, &o);
      else if (!strcmp(kind, "waiting")) raw(&o, ONE_OF(d, "[\"s\"]", "[]", "[\"none\",\"s\"]"));
      else if (!strcmp(kind, "about")) text(&o, an_id(d));
      else if (!strcmp(kind, "table")) {
        if (chance(d, 2)) aza_json_put_int(&o, (int64_t)1 << 40); else aza_json_put_int(&o, PLACE() >> 8);
        int64_t from = low - (int64_t)below(d, 2000);
        aza_json_put_int(&o, from), aza_json_put_int(&o, chance(d, 2) ? low : from);
        if (chance(d, 2)) aza_json_put_null(&o); else aza_json_open_list(&o), aza_json_put_int(&o, PLACE() >> 8), aza_json_put_int(&o, (PLACE() >> 8) - 1), aza_json_close_list(&o);
      } else if (!strcmp(kind, "pages")) aza_json_open_list(&o), aza_json_put_int(&o, PLACE() >> 8), aza_json_put_int(&o, high >> 8), aza_json_close_list(&o);
      else if (!strcmp(kind, "find_page")) { if (chance(d, 2)) text(&o, an_id(d)); else aza_json_put_null(&o); aza_json_put_uint(&o, 1700000000000 + below(d, 3)); }
    }
    aza_json_close_list(&o);
  }
  aza_json_close_list(&o);
  aza_json_close(&o);
}

// ---- ours

static void put_events(Out *o, Events *all, bool ids) {
  aza_json_open_list(o);
  for (size_t i = 0; i < all->count; i++) {
    const Event *e = all->items[i];
    if (ids) aza_json_put_str(o, e->id);
    else aza_json_open_list(o), aza_json_put_int(o, e->rec.seq), aza_json_put_str(o, e->rec.raw), aza_json_put_str(o, e->rec.clear), aza_json_put_str(o, e->rec.redacted_by), aza_json_close_list(o);
    aza_snap_drop(e);
  }
  aza_json_close_list(o), free(all->items), *all = (Events){0};
}

static Texts texts_of(const AzaJson *list) {
  Texts t = {0};
  if (aza_json_is(list, AZA_LISTED)) AZA_EACH(s, list) if (aza_json_str(s).at) AZA_PUSH(&t, s->text);
  return t;
}

static int by_place(const void *x, const void *y) {
  const Kept *a = x, *b = y;
  int d = aza_compare(a->room, b->room);
  return d ? d : (a->event->rec.seq > b->event->rec.seq) - (a->event->rec.seq < b->event->rec.seq);
}
static int by_room(const void *x, const void *y) {
  const Missing *a = x, *b = y;
  int d = aza_compare(a->room, b->room);
  return d ? d : aza_compare(a->session, b->session);
}

#define MUST(what) do { AzaError error = {0}; if (!(what)) { printf("%s:%d: %s: %s\n", __FILE__, __LINE__, #what, error.message); exit(1); } } while (0)

static void meet(Archive *a, AzaStr room, const AzaJson *p) {
  People *m = people_new();
  AzaArena *arena = &m->arena;
  AZA_EACH(n, aza_json_get(p, "names")) {
    Named *one = AZA_PUT(arena, Named);
    *one = (Named){.name = aza_put_str(arena, aza_json_str(aza_json_at(n, 0))), .picture = aza_put_str(arena, aza_json_str(aza_json_at(n, 1))), .twice = aza_json_true(aza_json_at(n, 2))};
    map_put(&m->names, n->key, one);
  }
  AZA_EACH(u, aza_json_get(p, "ignored")) map_put(&m->ignored, u->text, NULL);
  AZA_EACH(u, aza_json_get(p, "gone")) map_put(&m->gone, u->text, NULL);
  const AzaJson *receipts = aza_json_get(p, "receipts"), *pages = aza_json_get(p, "pages");
  m->receipts.items = AZA_PUTS(arena, Seen, receipts->count), m->pages.items = AZA_PUTS(arena, int64_t, pages->count);
  AZA_EACH(r, receipts) m->receipts.items[m->receipts.count++] = (Seen){aza_json_int(aza_json_at(r, 0), 0), aza_put_str(arena, aza_json_str(aza_json_at(r, 1))), (uint64_t)aza_json_int(aza_json_at(r, 2), 0)};
  AZA_EACH(n, pages) m->pages.items[m->pages.count++] = aza_json_int(n, 0);
  m->whole = aza_json_true(aza_json_get(p, "whole"));
  AZA_EACH(e, aza_json_get(p, "pending")) {
    AzaBuf b = {0};
    Record rec;
    const Event *one = record_of(e, &b, &rec) ? event_new(&rec) : NULL;
    if (one) AZA_PUSH(&m->pending, one);
    aza_free(&b);
  }
  archive_meet(a, room, m);
}

static void run_steps(Archive *a, const AzaJson *arg, AzaStr me) {
  AZA_EACH(step, aza_json_get(arg, "steps")) {
    Batch *b = batch_new();
    AZA_EACH(w, step) {
      AzaStr kind = aza_json_str(w->first), k = aza_json_str(aza_json_at(w, 1));
      const AzaJson *v = aza_json_at(w, 2);
      AzaBuf bytes = {0};
      if (text_is(kind, "event")) {
        Record rec;
        const Event *e = record_of(v, &bytes, &rec) ? event_new(&rec) : NULL;
        if (e) batch_event(b, k, e), aza_snap_drop(e);
      } else if (text_is(kind, "drop")) batch_drop_event(b, k, aza_json_int(v, 0));
      else if (text_is(kind, "clear")) batch_clear_events(b, k);
      else if (text_is(kind, "leave")) batch_drop_room(b, k);
      else if (text_is(kind, "meta")) pack_json(&bytes, v), batch_meta(b, k.at, &bytes);
      else if (text_is(kind, "file")) batch_file(b, k, aza_json_str(v));
      else if (text_is(kind, "index")) {
        MUST(archive_commit(a, b, false, &error));
        b = batch_new();
        AzaArena arena = {0};
        Mades made = {0};
        MUST(archive_index(a, &arena, me, k, 3, aza_json_true(v), &made, &error));
        free(made.items), aza_arena_free(&arena);
      }
      aza_free(&bytes);
    }
    MUST(archive_commit(a, b, false, &error));
  }
}

static void answer(Archive *a, const AzaJson *arg, AzaStr me, AzaBuf *out) {
  AzaArena arena = {0};
  for (Mades made = {0};; made.count = 0) {
    MUST(archive_index(a, &arena, me, AZA_NONE, 8, true, &made, &error));
    if (made.count) continue;
    free(made.items);
    break;
  }
  AZA_EACH(p, aza_json_get(arg, "people")) meet(a, p->key, p);
  Out o = {.buf = out};
  aza_json_open_list(&o);
  AZA_EACH(k, aza_json_get(arg, "asks")) {
    AzaStr kind = aza_json_str(k->first), room = text_or(aza_json_str(aza_json_at(k, 1)), S("")), s;
    const AzaJson *v = aza_json_at(k, 2), *w = aza_json_at(k, 3);
    int64_t x = aza_json_int(v, 0), y = aza_json_int(w, 0);
    Texts ids = texts_of(v);
    Events events = {0};
    Keeps keeps = {0};
    AzaBuf view = {0};
    if (text_is(kind, "before")) { MUST(archive_events_before(a, room, x, (uint32_t)y, &events, &error)); put_events(&o, &events, false); }
    else if (text_is(kind, "range")) { MUST(archive_range(a, room, x, y, aza_json_true(aza_json_at(k, 4)), 5, &events, &error)); put_events(&o, &events, false); }
    else if (text_is(kind, "edits")) { MUST(archive_edits(a, room, &ids, &events, &error)); put_events(&o, &events, true); }
    else if (text_is(kind, "about")) { MUST(archive_about(a, room, aza_json_str(v), &events, &error)); put_events(&o, &events, true); }
    else if (text_is(kind, "positions")) {
      Map at = {0};
      MUST(archive_positions(a, room, &ids, &at, &error));
      texts_sort(&ids);
      aza_json_open(&o);
      for (size_t i = 0; i < ids.count; i++) if (map_has(&at, ids.items[i]) && (!i || !aza_same(ids.items[i], ids.items[i - 1]))) aza_json_key_str(&o, ids.items[i]), aza_json_put_int(&o, *(int64_t *)map_get(&at, ids.items[i]));
      aza_json_close(&o), map_free(&at, free);
    } else if (text_is(kind, "by_id") || text_is(kind, "waiting")) {
      if (text_is(kind, "by_id")) MUST(archive_by_id(a, &arena, &ids, &keeps, &error));
      else { MUST(archive_waiting(a, &arena, &ids, &keeps, &error)); if (keeps.count) qsort(keeps.items, keeps.count, sizeof *keeps.items, by_place); }
      aza_json_open_list(&o);
      for (size_t i = 0; i < keeps.count; i++) aza_json_open_list(&o), aza_json_put_str(&o, keeps.items[i].room), aza_json_put_int(&o, keeps.items[i].event->rec.seq), aza_json_close_list(&o);
      aza_json_close_list(&o), keeps_free(&keeps);
    } else if (text_is(kind, "missing")) {
      Missings all = {0};
      MUST(archive_missing(a, &arena, &all, &error));
      if (all.count) qsort(all.items, all.count, sizeof *all.items, by_room);
      aza_json_open_list(&o);
      for (size_t i = 0; i < all.count; i++) aza_json_open_list(&o), aza_json_put_str(&o, all.items[i].room), aza_json_put_str(&o, all.items[i].session), aza_json_close_list(&o);
      aza_json_close_list(&o), free(all.items);
    } else if (text_is(kind, "meta")) { MUST(archive_meta(a, &arena, room.at, &s, &error)); aza_json_put_sorted(&o, s.at ? unpack_json(&(Unpack){.rest = s}, &arena) : NULL); }
    else if (text_is(kind, "file")) { MUST(archive_file(a, &arena, room, &s, &error)); aza_json_put_str(&o, s); }
    else if (text_is(kind, "table") || text_is(kind, "pages")) {
      int64_t at[8];
      size_t count = 0;
      const AzaJson *only = text_is(kind, "table") ? aza_json_at(k, 5) : v;
      if (aza_json_is(only, AZA_LISTED)) AZA_EACH(n, only) at[count++] = aza_json_int(n, 0);
      if (text_is(kind, "table")) archive_expect(a, room, y, aza_json_int(aza_json_at(k, 4), 0)), ({ MUST(archive_table(a, room, x, aza_json_is(only, AZA_LISTED) ? at : NULL, count, &view, &error)); });
      else MUST(archive_pages(a, me, room, at, count, &view, &error));
      AzaBuf hex = {0};
      aza_add_hex(&hex, aza_all(&view));
      aza_json_put_str(&o, aza_all(&hex));
      aza_free(&hex);
    } else if (text_is(kind, "find_page")) {
      Count at;
      MUST(archive_find_page(a, room, aza_json_str(v), (uint64_t)y, &at, &error));
      if (at.is) aza_json_put_int(&o, (int64_t)at.n); else aza_json_put_null(&o);
    } else if (text_is(kind, "unpictured")) {
      Unpictureds all = {0};
      MUST(archive_unpictured(a, &arena, aza_json_str(aza_json_at(k, 1)), NULL, 8, &all, &error));
      aza_json_open_list(&o);
      for (size_t i = 0; i < all.count; i++) {
        aza_json_open_list(&o), aza_json_put_int(&o, all.items[i].room), aza_json_put_int(&o, all.items[i].at), aza_json_open_list(&o);
        for (size_t n = 0; n < all.items[i].missing.count; n++) aza_json_put_str(&o, all.items[i].missing.items[n]);
        aza_json_close_list(&o), aza_json_close_list(&o), free(all.items[i].missing.items);
      }
      aza_json_close_list(&o), free(all.items);
    } else if (text_is(kind, "search")) {
      const AzaJson *q = aza_json_at(k, 1), *is = aza_json_get(q, "is");
      Texts rooms = texts_of(aza_json_get(q, "rooms"));
      Map ignored = {0};
      if (aza_json_get(q, "ignored")) AZA_EACH(u, aza_json_get(q, "ignored")) map_put(&ignored, u->text, NULL);
      Search ask = {.term = str_at(q, "term"), .sender = str_at(q, "sender"), .rooms = aza_json_get(q, "rooms") ? &rooms : NULL, .ignored = &ignored, .before = json_count(aza_json_get(q, "before")),
                    .from = json_count(aza_json_get(q, "from")), .to = json_count(aza_json_get(q, "to")), .limit = (uint32_t)aza_json_int(aza_json_get(q, "limit"), 0)};
      AZA_EACH(one, is) ask.is |= text_is(one->text, "photo") ? IS_PHOTO : text_is(one->text, "link") ? IS_LINK : text_is(one->text, "file") ? IS_FILE : IS_VOICE;
      Hits hits = {0};
      MUST(archive_search(a, &arena, &ask, true, &hits, &error));
      aza_json_open_list(&o);
      for (size_t i = 0; i < hits.count; i++) {
        const Hit *h = &hits.items[i];
        aza_json_open_list(&o), aza_json_put_int(&o, h->cursor), aza_json_put_str(&o, h->id), aza_json_put_str(&o, h->room), aza_json_put_str(&o, h->sender), aza_json_put_uint(&o, h->ts);
        aza_json_put_str(&o, h->body), aza_json_put_str(&o, h->emotes), aza_json_put_str(&o, h->still), aza_json_close_list(&o);
      }
      aza_json_close_list(&o), free(hits.items), free(rooms.items), map_free(&ignored, NULL);
    }
    free(ids.items), aza_free(&view);
  }
  aza_json_close_list(&o);
  aza_arena_free(&arena);
}

// ---- held against each other

static char folder[256];
static _Atomic size_t next_case, wrong, answered;
static size_t cases;

static AzaBuf rust(const char *what, const char *dir, const AzaJson *arg, bool steps) {
  AzaBuf b = {0}, out = {0};
  AzaJsonOut o = {.buf = &b};
  aza_json_open(&o);
  key(&o, "dir"), text(&o, dir);
  if (arg) AZA_EACH(v, arg) if (steps || !text_is(v->key, "steps")) aza_json_key_str(&o, v->key), aza_json_put(&o, v);
  if (!steps) key(&o, "steps"), raw(&o, "[]");
  aza_json_close(&o);
  char *at;
  size_t length;
  if (oracle(what, strlen(what), b.at, b.length, &at, &length)) aza_add(&out, aza_bytes(at, length)), oracle_free(at, length);
  aza_free(&b);
  return out;
}

static bool agree(const char *what, size_t n, const AzaBuf *theirs, const AzaBuf *ours) {
  if (theirs->length && aza_same(aza_all(theirs), aza_all(ours))) return true;
  flockfile(stdout);
  // The first answer that isn't the same.
  AzaArena arena = {0};
  const AzaJson *a = aza_json_read(&arena, aza_all(theirs), NULL), *b = aza_json_read(&arena, aza_all(ours), NULL);
  const AzaJson *x = a ? a->first : NULL, *y = b ? b->first : NULL;
  size_t i = 0;
  for (; x && y && aza_json_same(x, y); x = x->next, y = y->next) i++;
  AzaStr p = x ? json_text(&arena, x) : AZA_NONE, q = y ? json_text(&arena, y) : AZA_NONE;
  size_t at = 0;
  while (at < p.length && at < q.length && p.at[at] == q.at[at]) at++;
  printf("case %zu, %s, answer %zu %.*s, from byte %zu\n rust: ", n, what, i, x ? (int)x->key.length : 0, x && x->key.at ? x->key.at : "", at);
  say_bytes(p, at), printf("\n    c: "), say_bytes(q, at), printf("\n");
  aza_arena_free(&arena);
  funlockfile(stdout);
  wrong++;
  return false;
}

static void one_case(size_t n) {
  Dice d = {n * 0x2545f4914f6cdd1d + 11};
  AzaBuf arg = {0}, mine = {0}, again = {0};
  make_store(&d, &arg);
  AzaArena arena = {0};
  const AzaJson *a = aza_json_read(&arena, aza_all(&arg), NULL);
  AzaStr me = S("@me:x");
  char theirs[300], ours[300];
  snprintf(theirs, sizeof theirs, "%s/%zu-rust", folder, n), snprintf(ours, sizeof ours, "%s/%zu-c", folder, n);
  AzaBuf rusts = rust("store", theirs, a, true);
  Archive *c;
  MUST(c = archive_open(ours, KEY, &error));
  run_steps(c, a, me), answer(c, a, me, &mine);
  archive_close(c);
  answered += mine.length;
  bool good = agree("the answers", n, &rusts, &mine);
  AzaBuf x = rust("store_dump", theirs, NULL, false), y = rust("store_dump", ours, NULL, false);
  good = good && agree("the file", n, &x, &y);
  // And now the other's.
  AzaBuf back = rust("store", ours, a, false);
  good = good && agree("Rust with ours", n, &back, &mine);
  MUST(c = archive_open(theirs, KEY, &error));
  answer(c, a, me, &again);
  archive_close(c);
  good = good && agree("ours with Rust's", n, &rusts, &again);
  if (good) aza_remove_tree(theirs), aza_remove_tree(ours);
  aza_free(&arg), aza_free(&mine), aza_free(&again), aza_free(&rusts), aza_free(&x), aza_free(&y), aza_free(&back), aza_arena_free(&arena);
}

static void *some_cases(void *of) {
  (void)of;
  for (size_t n; (n = atomic_fetch_add(&next_case, 1)) < cases && wrong < 4;) one_case(n);
  return NULL;
}

static bool steps_are_the_same(void) {
  AzaBuf steps[4] = {0}, all = {0};
  extern void archive_steps(AzaBuf out[static 4]);
  archive_steps(steps);
  AzaJsonOut o = {.buf = &all};
  aza_json_open_list(&o);
  for (int i = 0; i < 4; i++) aza_json_put_str(&o, aza_all(&steps[i])), aza_free(&steps[i]);
  aza_json_close_list(&o);
  char *at;
  size_t length;
  oracle("schema", 6, "0", 1, &at, &length);
  AzaBuf theirs = {0};
  aza_add(&theirs, aza_bytes(at, length));
  bool same = agree("the tables", 0, &theirs, &all);
  oracle_free(at, length), aza_free(&theirs), aza_free(&all);
  return same;
}

int main(int count, char **args) {
  cases = count > 1 ? strtoull(args[1], NULL, 10) : 1 << 7;
  size_t only = count > 2 ? strtoull(args[2], NULL, 10) : 0;
  snprintf(folder, sizeof folder, "%s/chat-archive-%d", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp", getpid());
  mkdir(folder, 0700);
  if (!steps_are_the_same()) return 1;
  if (only) one_case(only);
  else {
    pthread_t t[8];
    pthread_attr_t big;
    pthread_attr_init(&big), pthread_attr_setstacksize(&big, 1 << 23);
    for (int i = 0; i < 8; i++) pthread_create(&t[i], &big, some_cases, NULL);
    for (int i = 0; i < 8; i++) pthread_join(t[i], NULL);
    printf("archive: %zu cases, %zu bytes of answers, %zu wrong\n", cases, (size_t)answered, (size_t)wrong);
  }
  if (!wrong) aza_remove_tree(folder);
  else printf("left in %s\n", folder);
  return wrong != 0;
}
