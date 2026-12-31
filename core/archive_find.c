// Search on this device. What's looked in are the pages as they're shown (archive_pages.c), the latest first, until no older one can have a later
// message. Few are opened at all: each has a signature, which says of every three letters in a row whether they're anywhere in it.

#include <stdlib.h>

#include "../.deps/protocol/c/base/fold.h"
#include "../.deps/protocol/c/base/snap.h"
#include "../.deps/protocol/c/base/unicode.h"
#include "archive_inside.h"

// ---- words

void words_add(AzaBuf *needles, AzaStr typed) {
  while (typed.length) {
    AzaStr rest = typed, after = rest;
    while (rest.length && !aza_is_space(aza_take_char(&after))) rest = after;
    AzaStr word = aza_upto(typed, typed.length - rest.length);
    size_t before = needles->length;
    aza_add_folded(needles, word);
    if (needles->length > before) aza_add_byte(needles, 0);
    typed = after.length < rest.length ? after : rest;
  }
}
bool words_in(AzaStr needles, AzaStr text, AzaBuf *room) {    // each of them, anywhere
  if (!needles.length) return true;
  aza_clear(room), aza_add_folded(room, text);
  while (needles.length) {
    AzaStr word = aza_str(needles.at);
    if (aza_find(aza_all(room), word) < 0) return false;
    needles = aza_from(needles, word.length + 1);
  }
  return true;
}

static inline bool parts(uint8_t c) { return c <= ' '; }
static inline uint32_t three(const uint8_t *p) { return ((uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2]) * 0x9e3779b1u >> 19; }  // 13 bits
void sign_add(Sign *s, AzaStr text, AzaBuf *room) {
  if (text.length < 3) return;
  aza_clear(room), aza_add_folded(room, text);
  const uint8_t *p = (const uint8_t *)room->at;
  for (size_t i = 0; i + 3 <= room->length; i++) {
    if (parts(p[i + 2])) { i += 2; continue; }
    if (parts(p[i]) || parts(p[i + 1])) continue;
    uint32_t h = three(p + i);
    s->bits[h >> 3] |= (uint8_t)(1 << (h & 7));
  }
}
// Folded in half as long as few enough of it is set: a page with little in it takes little room.
AzaStr sign_done(Sign *s) {
  for (s->length = sizeof s->bits; s->length > 64; s->length /= 2) {
    size_t set = 0, half = s->length / 2;
    for (size_t i = 0; i < half; i++) set += (size_t)__builtin_popcount(s->bits[i] | s->bits[i + half]);
    if (set * 4 > half * 8) break;
    for (size_t i = 0; i < half; i++) s->bits[i] |= s->bits[i + half];
  }
  return aza_bytes(s->bits, s->length);
}
static bool sign_has(AzaStr sign, AzaStr needles) {
  if (sign.length < 64 || sign.length & (sign.length - 1)) return true;
  while (needles.length) {
    AzaStr word = aza_str(needles.at);
    for (size_t i = 0; i + 3 <= word.length; i++) {
      uint32_t h = three((const uint8_t *)word.at + i) & (uint32_t)(sign.length * 8 - 1);
      if (!((uint8_t)sign.at[h >> 3] >> (h & 7) & 1)) return false;
    }
    needles = aza_from(needles, word.length + 1);
  }
  return true;
}

AzaStr words_of(AzaStr kind, const AzaJson *c) {
  if (text_is(kind, "m.room.message") || text_is(kind, "m.sticker")) return str_at(c, "body");
  if (!text_is(kind, "m.poll.start") && !text_is(kind, "org.matrix.msc3381.poll.start")) return AZA_NONE;
  const AzaJson *p = aza_json_get(c, "m.poll"), *q = aza_json_get(p ? p : aza_json_get(c, "org.matrix.msc3381.poll.start"), "question"), *t = aza_json_get(q, "m.text");
  return text_or(aza_json_is(t, AZA_LISTED) ? str_at(aza_json_at(t, 0), "body") : AZA_NONE, text_or(str_at(q, "org.matrix.msc1767.text"), str_at(q, "body")));
}

// ---- what was said, as it's looked in: a row for each message that has words, in no other order than its page

enum { C_KIND = 1, C_TS, C_EVENT = 4, C_SENDER = 6, C_SAYS = 9, C_TEXT, C_HTML, C_FILE, C_SOURCE, C_THUMBNAIL };

static AzaStr emotes_json(AzaArena *arena, AzaStr html);
static void add_u32(AzaBuf *b, uint32_t n) { char at[4]; aza_put_le32(at, n), aza_add(b, aza_bytes(at, 4)); }
static void add_u64(AzaBuf *b, uint64_t n) { char at[8]; aza_put_le64(at, n), aza_add(b, aza_bytes(at, 8)); }
void said_add(Said *s, AzaArena *arena, AzaStr rows, const int64_t *seqs) {
  for (uint32_t i = 0, n = rows_count(rows); i < n; i++) {
    int64_t says = cell_at(rows, i, C_SAYS).n;
    AzaStr text = aza_trim(cell_at(rows, i, C_TEXT).s), id = cell_at(rows, i, C_EVENT).s, sender = cell_at(rows, i, C_SENDER).s;
    if (cell_at(rows, i, C_KIND).n || says > SAYS_POLL || !text.length || !id.length) continue;
    size_t by = (size_t)map_get(&s->senders, sender);
    if (!by) by = s->senders.count + 1, map_put(&s->senders, sender, (void *)by);
    add_u64(&s->ts, (uint64_t)cell_at(rows, i, C_TS).n), aza_add_byte(&s->places, (uint8_t)seqs[i]), add_u32(&s->by, (uint32_t)by - 1);
    aza_add(&s->text, text), add_u32(&s->ends, (uint32_t)s->text.length);
    aza_add(&s->names, id), add_u32(&s->others, (uint32_t)s->names.length);
    aza_add(&s->names, says <= SAYS_EMOTE ? emotes_json(arena, cell_at(rows, i, C_HTML).s) : AZA_NONE), add_u32(&s->others, (uint32_t)s->names.length);
    s->count++;
  }
}
// How many, how many senders; of each when, in the page's which place, the sender's number, where its text ends; where the senders' names end; those, and the texts.
void said_done(Said *s, AzaBuf *said, AzaBuf *names) {
  AzaBuf all = {0};
  add_u32(said, s->count), add_u32(said, (uint32_t)s->senders.count);
  aza_add(said, aza_all(&s->ts)), aza_add(said, aza_all(&s->by)), aza_add(said, aza_all(&s->ends));
  MAP_EACH(e, &s->senders) aza_add(&all, e->key), add_u32(said, (uint32_t)all.length);
  aza_add(said, aza_all(&s->places)), aza_add(said, aza_all(&all)), aza_add(said, aza_all(&s->text)), aza_free(&all);
  add_u32(names, s->count), aza_add(names, aza_all(&s->others)), aza_add(names, aza_all(&s->names));
  AzaBuf *each[] = {&s->ts, &s->places, &s->by, &s->ends, &s->text, &s->names, &s->others};
  for (int i = 0; i < 7; i++) aza_free(each[i]);
  map_free(&s->senders, NULL);
}
typedef struct { uint32_t count, senders; const char *ts, *by, *ends, *names_end; const uint8_t *places; AzaStr names, text; } Read1;
static bool said_read(AzaStr v, Read1 *r) {
  if (v.length < 8) return false;
  uint64_t n = r->count = aza_le32(v.at), m = r->senders = aza_le32(v.at + 4), head = 8 + n * 17 + m * 4;
  if (head > v.length) return false;
  r->ts = v.at + 8, r->by = r->ts + n * 8, r->ends = r->by + n * 4, r->names_end = r->ends + n * 4, r->places = (const uint8_t *)r->names_end + m * 4;
  AzaStr rest = aza_from(v, head);
  size_t names = m ? aza_le32(r->names_end + (m - 1) * 4) : 0;
  r->names = aza_upto(rest, names), r->text = aza_from(rest, names);
  return true;
}
static AzaStr part(AzaStr all, const char *ends, uint32_t i) {
  uint32_t from = i ? aza_le32(ends + (i - 1) * 4) : 0, to = aza_le32(ends + i * 4);
  return from <= to && to <= all.length ? aza_bytes(all.at + from, to - from) : AZA_STR("");
}
void sign_said(Sign *s, AzaStr said, AzaBuf *room) {
  Read1 r;
  if (said_read(said, &r)) for (uint32_t i = 0; i < r.count; i++) sign_add(s, part(r.text, r.ends, i), room);
}

static AzaStr attribute(AzaArena *arena, AzaStr tag, AzaStr name) {
  ptrdiff_t at = aza_find(tag, name);
  if (at < 0) return AZA_NONE;
  AzaStr rest = aza_from(tag, (size_t)at + name.length);
  ptrdiff_t end = aza_find(rest, S("\""));
  if (end < 0) return AZA_NONE;
  rest = aza_upto(rest, (size_t)end);
  AzaBuf b = {0};
  static const char *const as[][2] = {{"&quot;", "\""}, {"&amp;", "&"}, {"&lt;", "<"}, {"&gt;", ">"}};
  while (rest.length) {
    int i = 0;
    while (i < 4 && !aza_starts(rest, aza_str(as[i][0]))) i++;
    if (i < 4) aza_add_text(&b, as[i][1]), rest = aza_from(rest, strlen(as[i][0]));
    else aza_add_byte(&b, (uint8_t)rest.at[0]), rest = aza_from(rest, 1);
  }
  AzaStr s = aza_put_str(arena, aza_all(&b));
  aza_free(&b);
  return s;
}
static int by_code(const void *a, const void *b) { return aza_compare(((const Emote *)a)->code, ((const Emote *)b)->code); }
void emotes_in(AzaArena *arena, AzaStr html, Emotes *out) {
  for (ptrdiff_t at; html.length && (at = aza_find(html, S("<img"))) >= 0;) {
    html = aza_from(html, (size_t)at);
    ptrdiff_t end = aza_find(html, S(">"));
    AzaStr tag = aza_upto(html, end < 0 ? html.length : (size_t)end);
    html = aza_from(html, tag.length);
    if (aza_find(tag, S("data-mx-emoticon")) < 0) continue;
    AzaStr picture = attribute(arena, tag, S("src=\"")), code = text_or(attribute(arena, tag, S("alt=\"")), attribute(arena, tag, S("title=\"")));
    if (!picture.at || !code.at) continue;
    size_t i = 0;
    while (i < out->count && !aza_same(out->items[i].code, code)) i++;
    if (i < out->count) out->items[i].picture = picture;
    else AZA_PUSH(out, ((Emote){code, picture}));
  }
  if (out->count) qsort(out->items, out->count, sizeof *out->items, by_code);
}
static AzaStr emotes_json(AzaArena *arena, AzaStr html) {
  Emotes all = {0};
  if (aza_find(html, S("data-mx-emoticon")) >= 0) emotes_in(arena, html, &all);
  if (!all.count) return AZA_NONE;
  AzaBuf b = {0};
  AzaJsonOut o = {.buf = &b};
  aza_json_open(&o);
  for (size_t i = 0; i < all.count; i++) aza_json_key_str(&o, all.items[i].code), aza_json_put_str(&o, all.items[i].picture);
  aza_json_close(&o);
  AzaStr s = aza_put_str(arena, aza_all(&b));
  aza_free(&b), free(all.items);
  return s;
}

// ---- finding

typedef struct { int64_t room, at, hi; bool fresh; AzaBuf names; } Looked;
typedef struct { Hit hit; size_t page; int64_t said; } Found;  // said: which of what was said there; below 0: it's all known
typedef struct { Archive *a; AzaArena *arena; const Search *s; AZA_LIST(Found) found; AzaBuf needles, room, page; int64_t floor; } Finding;   // floor: nothing before that is wanted any more

static bool blank(AzaStr s) { return text_blank(s); }
bool search_narrow(const Search *s) { return s->sender.at || s->from.is || s->to.is || s->is; }

// Where a message is among all others, the latest highest: when it was sent, and in one moment by its place.
enum { WITHIN = 21 };
static int64_t cursor_of(uint64_t ts, int64_t seq, int64_t room) {
  uint64_t most = (1ull << (63 - WITHIN)) - 1;
  return (int64_t)((ts < most ? ts : most) << WITHIN | ((uint64_t)seq & 0xff) << 13 | ((uint64_t)room & 0x1fff));
}
static int newest_first(const void *a, const void *b) {
  int64_t x = ((const Found *)a)->hit.cursor, y = ((const Found *)b)->hit.cursor;
  return (x < y) - (x > y);
}
static void settle(Finding *f) {
  if (f->found.count) qsort(f->found.items, f->found.count, sizeof *f->found.items, newest_first);
  if (f->found.count < f->s->limit) return;
  f->found.count = f->s->limit, f->floor = f->found.items[f->found.count - 1].hit.cursor;
}
static int latest_page(const void *a, const void *b) {
  int64_t x = ((const Looked *)a)->hi, y = ((const Looked *)b)->hi;
  return (x < y) - (x > y);
}

// A page that has to be made again was made for a search: what came of it is kept until something is written to it.
typedef struct { int64_t lo, hi; Sign sign; AzaBuf said, names; } Glance;
static void glance_end(void *of) { Glance *g = of; aza_free(&g->said), aza_free(&g->names); }
static AzaStr glance_name(char out[static 16], int64_t room, int64_t at) { aza_put_le64(out, (uint64_t)room), aza_put_le64(out + 8, (uint64_t)at); return aza_bytes(out, 16); }
void looked_forget(Archive *a, int64_t room, int64_t at) {
  char name[16];
  pthread_mutex_lock(&a->lock);
  Glance *g = a->looked.count ? map_take(&a->looked, glance_name(name, room, at)) : NULL;
  pthread_mutex_unlock(&a->lock);
  if (g) aza_snap_drop(g);
}
void looked_free(Archive *a) { MAP_EACH(e, &a->looked) aza_snap_drop(e->value); map_free(&a->looked, NULL); }
static const Glance *glance(const Finding *f, Reads *r, int64_t room, int64_t at) {   // held for you
  Archive *a = f->a;
  char name[16];
  pthread_mutex_lock(&a->lock);
  const Glance *there = map_get(&a->looked, glance_name(name, room, at));
  if (there) aza_snap_hold(there);
  pthread_mutex_unlock(&a->lock);
  if (there) return there;
  Glance *g = aza_snap_new(sizeof *g, glance_end);
  PageMade m;
  AzaBuf b = {0};
  page_make(r, room, at, &m);
  g->lo = m.lo, g->hi = m.hi, g->said = m.said, g->names = m.names, aza_free(&m.rows);
  sign_said(&g->sign, aza_all(&g->said), &b), sign_done(&g->sign), aza_free(&b);
  pthread_mutex_lock(&a->lock);
  // Not if it was written to meanwhile: whoever wrote forgot what wasn't there yet.
  if (aza_keep_newest(r->t) && !map_has(&a->looked, glance_name(name, room, at))) map_put(&a->looked, glance_name(name, room, at), (void *)aza_snap_hold(g));
  pthread_mutex_unlock(&a->lock);
  return g;
}

static bool wanted(const Finding *f, int64_t cursor, uint64_t ts, AzaStr sender) {
  const Search *s = f->s;
  return cursor > f->floor && !(s->before.is && cursor >= (int64_t)s->before.n) && !(s->from.is && ts < s->from.n) && !(s->to.is && ts >= s->to.n) && !(s->ignored && map_has(s->ignored, sender)) &&
         !(s->sender.at && !aza_same(s->sender, sender));
}
static void look_one(Finding *f, size_t page, const Looked *p, const Read1 *r, uint32_t n, bool links) {
  uint64_t ts = aza_le64(r->ts + n * 8);
  int64_t cursor = cursor_of(ts, r->places[n], p->room);
  AzaStr sender = part(r->names, r->names_end, aza_le32(r->by + n * 4) % r->senders), text = part(r->text, r->ends, n);
  if (cursor <= f->floor || !wanted(f, cursor, ts, sender) || !words_in(aza_all(&f->needles), text, &f->room) || (links && aza_find(text, S("http://")) < 0 && aza_find(text, S("https://")) < 0)) return;
  AZA_PUSH(&f->found, ((Found){{.cursor = cursor, .sender = aza_put_str(f->arena, sender), .ts = ts, .body = aza_put_str(f->arena, text)}, page, n}));
  if (f->found.count >= 2 * (size_t)f->s->limit) settle(f);
}
static void look_said(Finding *f, size_t page, const Looked *p, AzaStr said) {
  bool links = f->s->is;
  Read1 r;
  if (!said_read(said, &r)) return;
  // Plain letters are as long folded as they were: all of the page's are looked through at once for the longest word, and then only where that is.
  AzaStr longest = AZA_NONE;
  for (AzaStr rest = aza_all(&f->needles); rest.length;) { AzaStr w = aza_str(rest.at); if (w.length > longest.length) longest = w; rest = aza_from(rest, w.length + 1); }
  aza_clear(&f->page);
  if (longest.length) aza_add_folded(&f->page, r.text);
  bool at_once = longest.length && f->page.length == r.text.length && aza_is_ascii(r.text);
  if (at_once) {
    AzaStr all = aza_all(&f->page);
    uint32_t n = 0;
    for (size_t from = 0;;) {
      ptrdiff_t at = aza_find(aza_from(all, from), longest);
      if (at < 0) return;
      from += (size_t)at;
      uint32_t lo = n, hi = r.count;                          // whose text that is
      while (lo < hi) { uint32_t mid = (lo + hi) / 2; if (aza_le32(r.ends + mid * 4) <= from) lo = mid + 1; else hi = mid; }
      if (lo >= r.count) return;
      n = lo;
      if (from + longest.length <= aza_le32(r.ends + n * 4)) { look_one(f, page, p, &r, n, links); from = aza_le32(r.ends + n * 4), n++; }
      else from++;
    }
  }
  for (uint32_t n = r.count; n--;) look_one(f, page, p, &r, n, links);
}
static void look_sent(Finding *f, Reads *r, size_t page, const Looked *p, AzaStr all) {
  const Search *s = f->s;
  for (uint32_t n = rows_count(all); n--;) {
    Says says = (Says)cell_at(all, n, C_SAYS).n;
    int kind = says == SAYS_IMAGE || says == SAYS_VIDEO ? IS_PHOTO : says == SAYS_FILE || says == SAYS_AUDIO ? IS_FILE : says == SAYS_VOICE ? IS_VOICE : 0;
    AzaStr id = cell_at(all, n, C_EVENT).s, text = cell_at(all, n, C_TEXT).s, sender = cell_at(all, n, C_SENDER).s, name = cell_at(all, n, C_FILE).s;
    if (cell_at(all, n, C_KIND).n || !(kind & s->is) || !id.length) continue;
    if (s->is & IS_LINK && (aza_find(text, S("http://")) >= 0 || aza_find(text, S("https://")) >= 0)) continue;   // a photo with a link under it is both: as it was said
    uint64_t ts = (uint64_t)cell_at(all, n, C_TS).n;
    int64_t seq;
    if (!place_of(r->t, p->room, id_hash(id), &seq)) continue;
    int64_t cursor = cursor_of(ts, seq, p->room);
    if (!wanted(f, cursor, ts, sender) || (!blank(s->term) && !words_in(aza_all(&f->needles), CAT(f->arena, text, S(" "), name), &f->room))) continue;
    Content c = {.kind = says, .text = text, .name = name, .thumbnail = cell_at(all, n, C_THUMBNAIL).s, .source = cell_at(all, n, C_SOURCE).s};
    AZA_PUSH(&f->found, ((Found){{.cursor = cursor, .id = aza_put_str(f->arena, id), .sender = aza_put_str(f->arena, sender), .ts = ts, .body = aza_put_str(f->arena, says_line(f->arena, &c)), .still = aza_put_str(f->arena, says_picture(&c))}, page, -1}));
  }
}

static bool find(AzaTxn *t, void *of) {
  Finding *f = of;
  const Search *s = f->s;
  if ((blank(s->term) && !search_narrow(s)) || !s->limit) return true;
  bool said = !s->is || s->is & IS_LINK, sent = s->is & ~IS_LINK;
  AZA_LIST(Looked) pages = {0};
  Reads r = {.t = t};
  int64_t before = s->before.is ? (int64_t)(s->before.n >> WITHIN) : INT64_MAX;
  // Every link has this in it. Asked for with other things, a page may have only those.
  AzaBuf must = {0};
  if (!sent || !(s->is & IS_LINK)) aza_add(&must, aza_all(&f->needles));
  if (s->is == IS_LINK) aza_add(&must, AZA_STR("http\0"));
  for (size_t i = 0; i < (s->rooms ? s->rooms->count : 1); i++) {
    AzaKey under = {0};
    if (s->rooms) {
      int64_t n = room_number(t, s->rooms->items[i]);
      if (!n) continue;
      aza_key_u32(&under, (uint32_t)n);
    }
    AzaWalk w = {0}, ws = {0};
    bool signs = must.length && !sent && aza_walk_from(&ws, t, T_SIGNS, aza_key(&under));
    for (bool on = aza_walk_from(&w, t, T_PAGES, aza_key(&under)); on && aza_starts(aza_walk_key(&w), aza_key(&under)); on = aza_walk_on(&w)) {
      Page p;
      AzaStr key = aza_walk_key(&w);
      memcpy(&p, aza_walk_value(&w).at, sizeof p);
      Looked one = {aza_be32(key.at), aza_key_i64_at(key, 4), p.hi, p.flags & PAGE_FRESH, {0}};
      bool is = true;
      if (p.flags & (PAGE_FRESH | PAGE_SIGNED)) {
        int order = 1;
        while (signs && (order = aza_compare(aza_walk_key(&ws), key)) < 0) signs = aza_walk_on(&ws);
        if (signs && !order) is = sign_has(aza_walk_value(&ws), aza_all(&must));
        if (!said && one.fresh) is = (s->is & IS_PHOTO && p.shape[7]) || (s->is & (IS_FILE | IS_VOICE) && p.shape[9]);
      } else {
        const Glance *g = glance(f, &r, one.room, one.at);
        is = sent || sign_has(aza_bytes(g->sign.bits, g->sign.length), aza_all(&must)), p.lo = g->lo, p.hi = one.hi = g->hi;
        aza_snap_drop(g);
      }
      if (!is || p.lo > before || (s->to.is && p.lo >= (int64_t)s->to.n) || (s->from.is && p.hi < (int64_t)s->from.n)) continue;
      AZA_PUSH(&pages, one);
    }
    aza_walk_done(&w), aza_walk_done(&ws);
  }
  if (pages.count) qsort(pages.items, pages.count, sizeof *pages.items, latest_page);
  for (size_t i = 0; i < pages.count; i++) {
    const Looked *p = &pages.items[i];
    if (p->hi < f->floor >> WITHIN) break;                    // nor has any after it
    AzaKey k;
    key_page(&k, p->room, p->at);
    if (said && p->fresh) look_said(f, i, p, aza_get(t, T_SAID, aza_key(&k)));
    else if (said) {
      const Glance *g = glance(f, &r, p->room, p->at);
      look_said(f, i, p, aza_all(&g->said)), aza_snap_drop(g);
    }
    if (sent) {
      AzaBuf rows = {0};
      page_rows(&r, p->room, p->at, &rows), look_sent(f, &r, i, p, aza_all(&rows)), aza_free(&rows);
    }
    if (f->found.count >= s->limit) settle(f);
  }
  settle(f);
  // Only of what is shown is the rest looked up.
  for (size_t i = 0; i < f->found.count; i++) {
    Found *one = &f->found.items[i];
    Looked *p = &pages.items[one->page];
    one->hit.room = room_id(t, f->arena, p->room);
    if (one->said < 0) continue;
    if (!p->names.at && p->fresh) { AzaKey k; key_page(&k, p->room, p->at), aza_add(&p->names, aza_get(t, T_SAID_BY, aza_key(&k))); }
    else if (!p->names.at) { const Glance *g = glance(f, &r, p->room, p->at); aza_add(&p->names, aza_all(&g->names)), aza_snap_drop(g); }
    AzaStr all = aza_all(&p->names), emotes;
    size_t head = all.length < 4 ? 0 : 4 + (size_t)aza_le32(all.at) * 8;                 // how many, and of each where its id and its emotes end
    if (head > all.length || 4 + (size_t)one->said * 8 + 8 > head) continue;
    one->hit.id = aza_put_str(f->arena, part(aza_from(all, head), all.at + 4, (uint32_t)one->said * 2)), emotes = part(aza_from(all, head), all.at + 4, (uint32_t)one->said * 2 + 1);
    if (emotes.length) one->hit.emotes = aza_put_str(f->arena, emotes);
  }
  for (size_t i = 0; i < pages.count; i++) aza_free(&pages.items[i].names);
  aza_free(&must), free(pages.items), reads_done(&r);
  return aza_txn_good(t);
}

bool archive_search(Archive *a, AzaArena *arena, const Search *s, bool settled, Hits *out, AzaError *error) {
  // What's on screen is found, though its write may still be on its way. Not while history comes in: writes are many then, and it's asked again.
  if (!s->before.is && settled && !aza_keep_write(a->db, NULL, NULL, error)) return false;
  Finding f = {.a = a, .arena = arena, .s = s, .floor = INT64_MIN};
  words_add(&f.needles, s->term);
  bool good = aza_keep_read(a->db, find, &f, error);
  for (size_t i = 0; good && i < f.found.count; i++) AZA_PUSH(out, f.found.items[i].hit);
  aza_free(&f.needles), aza_free(&f.room), aza_free(&f.page), free(f.found.items);
  return good;
}
