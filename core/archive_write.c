// What's written, one transaction for each batch. A run of one room's events goes in together: what they say about each other (edits,
// redactions) is settled first, since writing a message again takes the search index as long as a whole run does.

#include <stdio.h>
#include <stdlib.h>

#include "../.deps/protocol/c/base/snap.h"
#include "archive_inside.h"
#include "pack.h"

enum { TOGETHER = 32 };  // of a page's 256 events, as few as are worth storing in one piece

typedef struct {
  enum { PUT_META, DROP_META, PUT_ROOM, DROP_ROOM, PUT_EVENT, DROP_EVENT, CLEAR_EVENTS, PUT_FILE, DROP_FILE } kind;
  AzaStr key;           // a room's id where it's about one
  AzaBuf value;
  int64_t seq;
  const Event *event;
} Write;
struct Batch { AZA_LIST(Write) writes; AzaArena arena; };

Batch *batch_new(void) { return AZA_NEW(Batch); }
bool batch_empty(const Batch *b) { return !b->writes.count; }
static Write *add(Batch *b, int kind, AzaStr key) {
  AZA_PUSH(&b->writes, ((Write){.kind = kind, .key = aza_put_str(&b->arena, key)}));
  return &b->writes.items[b->writes.count - 1];
}
void batch_meta(Batch *b, const char *key, AzaBuf *value) { add(b, PUT_META, aza_str(key))->value = *value, *value = (AzaBuf){0}; }
void batch_drop_meta(Batch *b, const char *key) { add(b, DROP_META, aza_str(key)); }
void batch_room(Batch *b, const Room *r) { room_pack(&add(b, PUT_ROOM, r->id)->value, r); }
void batch_drop_room(Batch *b, AzaStr room) { add(b, DROP_ROOM, room); }
void batch_event(Batch *b, AzaStr room, const Event *e) { add(b, PUT_EVENT, room)->event = aza_snap_hold(e); }
void batch_drop_event(Batch *b, AzaStr room, int64_t seq) { add(b, DROP_EVENT, room)->seq = seq; }
void batch_clear_events(Batch *b, AzaStr room) { add(b, CLEAR_EVENTS, room); }
void batch_file(Batch *b, AzaStr key, AzaStr bytes) { aza_add(&add(b, PUT_FILE, key)->value, bytes); }
void batch_drop_file(Batch *b, AzaStr key) { add(b, DROP_FILE, key); }

static void batch_free(Batch *b) {
  for (size_t i = 0; i < b->writes.count; i++) {
    aza_free(&b->writes.items[i].value);
    if (b->writes.items[i].event) aza_snap_drop(b->writes.items[i].event);
  }
  free(b->writes.items), aza_arena_free(&b->arena);
  free(b);
}

// ---- what a message says, to search in

static AzaStr said_words(AzaStr kind, const AzaJson *c) {
  if (text_is(kind, "m.room.message")) {
    AzaStr body = str_at(c, "body"), type = str_at(c, "msgtype"), name = str_at(c, "filename");
    // A file's body is its name, unless it has a caption.
    bool file = text_is(type, "m.image") || text_is(type, "m.video") || text_is(type, "m.audio") || text_is(type, "m.file");
    return file && (!name.at || aza_same(name, body)) ? AZA_NONE : body;
  }
  if (!text_is(kind, "m.poll.start") && !text_is(kind, "org.matrix.msc3381.poll.start")) return AZA_NONE;
  const AzaJson *p = aza_json_get(c, "m.poll"), *q = aza_json_get(p ? p : aza_json_get(c, "org.matrix.msc3381.poll.start"), "question"), *t = aza_json_get(q, "m.text");
  return text_or(aza_json_is(t, AZA_LISTED) ? str_at(aza_json_at(t, 0), "body") : AZA_NONE, text_or(str_at(q, "org.matrix.msc1767.text"), str_at(q, "body")));
}

static AzaStr attribute(AzaArena *arena, AzaStr tag, AzaStr name) {
  ptrdiff_t at = aza_find(tag, name);
  if (at < 0) return AZA_NONE;
  AzaStr rest = aza_from(tag, (size_t)at + name.length);
  ptrdiff_t end = aza_find(rest, S("\""));
  if (end < 0) return AZA_NONE;
  AzaBuf b = {0};
  aza_add(&b, aza_upto(rest, (size_t)end));
  static const char *const as[][2] = {{"&quot;", "\""}, {"&amp;", "&"}, {"&lt;", "<"}, {"&gt;", ">"}};  // one after the other, as they were written
  for (int i = 0; i < 4; i++) {
    AzaBuf next = {0};
    AzaStr s = aza_all(&b);
    for (ptrdiff_t k; (k = aza_find(s, aza_str(as[i][0]))) >= 0; s = aza_from(s, (size_t)k + strlen(as[i][0]))) aza_add(&next, aza_upto(s, (size_t)k)), aza_add_text(&next, as[i][1]);
    aza_add(&next, s);
    aza_free(&b);
    b = next;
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

bool words_of(AzaArena *arena, AzaStr kind, const AzaJson *c, AzaStr *body, AzaStr *emotes) {
  *body = aza_trim(said_words(kind, c)), *emotes = AZA_NONE;
  if (!body->length) return false;
  AzaStr html = text_is(str_at(c, "format"), "org.matrix.custom.html") ? str_at(c, "formatted_body") : AZA_NONE;
  if (aza_find(html, S("data-mx-emoticon")) < 0) return true;
  Emotes all = {0};
  emotes_in(arena, html, &all);
  if (all.count) {
    AzaBuf b = {0};
    AzaJsonOut o = {.buf = &b};
    aza_json_open(&o);
    for (size_t i = 0; i < all.count; i++) aza_json_key_str(&o, all.items[i].code), aza_json_put_str(&o, all.items[i].picture);
    aza_json_close(&o);
    *emotes = aza_put_str(arena, aza_all(&b));
    aza_free(&b);
  }
  free(all.items);
  return true;
}

// ---- one event of a run

typedef struct {
  const Event *event;            // held, with what's known about it by now
  int64_t key, seq, id;
  bool changed;                  // it isn't as it came
  enum { SAYS_NOTHING, SAYS_WORDS, SAYS_ABOUT } text;  // SAYS_ABOUT: an edit or a redaction, of `target`
  AzaStr body, emotes, target;
} Line;
typedef AZA_LIST(Line) Lines;

typedef struct { Archive *a; AzaDb *db; Codec *codec; AzaArena arena; int64_t room; bool older; Lines lines; Map packed; } Run;

static void line_words(Run *r, Line *l, const AzaJson *content) {
  l->text = words_of(&r->arena, l->event->kind, content, &l->body, &l->emotes) ? SAYS_WORDS : SAYS_NOTHING;
}

static void line_text(Run *r, Line *l) {  // what storing it does to the search index
  const Event *e = l->event;
  AzaStr how;
  if (!e->id.length || e->redacted) return;
  if (text_is(e->kind, "m.room.redaction")) {
    l->target = text_or(str_at(e->content, "redacts"), str_at(e->more, "redacts"));
    if (!l->target.at) l->target = str_at(aza_json_read(&r->arena, e->rec.raw, NULL), "redacts");
    if (l->target.at) l->text = SAYS_ABOUT;
  } else if (event_relates(e, &how, &l->target) && text_is(how, "m.replace")) l->text = SAYS_ABOUT;
  else line_words(r, l, e->content);
}

static const Event *redaction_in(const Events *related) {
  for (size_t i = 0; i < related->count; i++) if (text_is(related->items[i]->kind, "m.room.redaction") && !related->items[i]->redacted) return related->items[i];
  return NULL;
}

static const Event *redacted_by(const Event *e, const Event *by) {
  Record rec = e->rec;
  rec.redacted_by = by->id, rec.clear = rec.cause = rec.session = AZA_NONE;
  return event_new(&rec);
}

// Its latest valid edit's content, or its own: the timeline's rules.
static const AzaJson *latest(const Event *e, const Events *related, Map *folds) {
  folds_add(folds, &(Events){.items = &e, .count = 1}, related);
  const Folds *f = map_get(folds, e->id);
  return f && f->edit ? f->edit : e->content;
}

static void free_events(void *of) { events_free(of), free(of); }
static Events *related_to(Map *all, AzaStr id) {
  Events *e = map_get(all, id);
  if (!e) map_put(all, id, e = AZA_NEW(Events));
  return e;
}

// Settles what the run's events say now, with edits and redactions that are in it or were stored before. `elsewhere`: messages not in it that say
// something else now.
static void settle(Run *r, Texts *elsewhere) {
  Map at = {0}, related = {0}, gone = {0};  // `at`: id → its line + 1
  for (size_t i = 0; i < r->lines.count; i++) map_put(&at, r->lines.items[i].event->id, (void *)(i + 1));
  for (size_t i = 0; i < r->lines.count; i++) {
    const Line *l = &r->lines.items[i];
    if (l->text == SAYS_ABOUT) AZA_PUSH(related_to(&related, l->target), aza_snap_hold(l->event));
  }
  MAP_EACH(e, &related) if (!map_has(&at, e->key)) AZA_PUSH(elsewhere, aza_put_str(&r->arena, e->key));
  // An edit that comes deleted already: its message says what it said before.
  for (size_t i = 0; i < r->lines.count; i++) {
    const Event *e = r->lines.items[i].event;
    if (r->lines.items[i].text != SAYS_NOTHING || !e->redacted || aza_find(e->rec.raw, S("m.replace")) < 0) continue;
    const AzaJson *to = aza_json_get(aza_json_get(aza_json_read(&r->arena, e->rec.raw, NULL), "content"), "m.relates_to");
    AzaStr id = str_at(to, "event_id");
    if (text_is(str_at(to, "rel_type"), "m.replace") && id.at && !map_has(&at, id)) AZA_PUSH(elsewhere, id);
  }
  if (aza_one_int(r->db, 0, "SELECT 1 FROM message_links WHERE room = ?1 LIMIT 1", "i", r->room)) {
    Reads reads = reads_from(r->a, r->db);
    for (size_t i = 0; i < r->lines.count; i++) {
      AzaStr id = r->lines.items[i].event->id;
      if (!aza_one_int(r->db, 0, "SELECT 1 FROM message_links WHERE room = ?1 AND target = ?2 LIMIT 1", "is", r->room, id)) continue;
      // One that's stored again counts as it comes now.
      Events stored = {0}, *to = related_to(&related, id);
      linked(&reads, r->room, id, &stored);
      for (size_t k = 0; k < stored.count; k++) {
        if (map_has(&at, stored.items[k]->id)) aza_snap_drop(stored.items[k]);
        else AZA_PUSH(to, stored.items[k]);
      }
      free(stored.items);
    }
    reads_done(&reads);
  }
  // Redactions first: an edit that's gone doesn't count for its message.
  MAP_EACH(e, &related) {
    size_t i = (size_t)map_get(&at, e->key);
    Line *l = i ? &r->lines.items[i - 1] : NULL;
    const Event *by = l && !l->event->redacted ? redaction_in(e->value) : NULL;
    if (!by) continue;
    const Event *now = redacted_by(l->event, by);
    aza_snap_drop(l->event);
    l->event = now, l->changed = true;
    if (l->text == SAYS_WORDS) l->text = SAYS_NOTHING;
    map_put(&gone, e->key, (void *)now);
  }
  MAP_EACH(e, &related) {
    size_t i = (size_t)map_get(&at, e->key);
    Line *l = i ? &r->lines.items[i - 1] : NULL;
    if (!l || l->event->redacted || event_is_edit(l->event)) continue;
    Events *about = e->value;
    for (size_t k = 0; k < about->count; k++) {
      const Event *now = map_get(&gone, about->items[k]->id);
      if (now) aza_snap_drop(about->items[k]), about->items[k] = aza_snap_hold(now);
    }
    Map folds = {0};
    line_words(r, l, latest(l->event, about, &folds));
    l->body = aza_put_str(&r->arena, l->body);  // an edit's goes with the edit
    map_free(&folds, folds_free);
  }
  map_free(&at, NULL), map_free(&gone, NULL), map_free(&related, free_events);
}

// ---- into the tables

static int64_t free_key(AzaDb *db, int64_t key, bool below) {  // the nearest row number nobody has
  if (!aza_one_int(db, 0, "SELECT 1 FROM events WHERE n = ?1", "i", key)) return key;
  return aza_one_int(db, key, below ? "SELECT e.n - 1 FROM events e WHERE e.n <= ?1 AND NOT EXISTS (SELECT 1 FROM events x WHERE x.n = e.n - 1) ORDER BY e.n DESC LIMIT 1"
                                    : "SELECT e.n + 1 FROM events e WHERE e.n >= ?1 AND NOT EXISTS (SELECT 1 FROM events x WHERE x.n = e.n + 1) ORDER BY e.n LIMIT 1", "i", key);
}

static int by_time(const void *x, const void *y) {
  const Line *a = x, *b = y;
  if (a->event->ts != b->event->ts) return a->event->ts < b->event->ts ? -1 : 1;
  return (a->seq > b->seq) - (a->seq < b->seq);
}

static AzaStr session_of(const Event *e) { return e->rec.cause.at ? e->rec.session : AZA_NONE; }

static bool put_lines(AzaDb *db, AzaIds *came, void *of) {
  static const char put[] =
    "INSERT INTO events (n, room, seq, h, utd, body, sender, ts, emotes, v) VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10) "
    "ON CONFLICT (room, seq) DO UPDATE SET h = excluded.h, utd = excluded.utd, body = excluded.body, sender = excluded.sender, ts = excluded.ts, "
    "emotes = excluded.emotes, v = excluded.v ON CONFLICT (n) DO NOTHING";
  // One that's here already and says the same: what's new of it and no more. Naming the text at all has the index take it out and put it in again.
  static const char again[] = "UPDATE events SET h = ?3, utd = ?4, sender = ?6, ts = ?7, emotes = ?8, v = ?9 WHERE room = ?1 AND seq = ?2 AND body IS ?5";
  Run *r = of;
  AzaBuf plain = {0}, bytes = {0};
  int64_t last = INT64_MIN;
  for (size_t i = 0; i < r->lines.count; i++) {
    const Line *l = &r->lines.items[i];
    const Event *e = l->event;
    char seq[24];
    int length = snprintf(seq, sizeof seq, "%lld", (long long)l->seq);
    aza_clear(&plain), aza_clear(&bytes);
    if (map_has(&r->packed, (AzaStr){seq, (size_t)length})) aza_add_byte(&bytes, 2);
    else record_pack(&plain, &e->rec), event_put(r->codec, &bytes, aza_all(&plain));
    bool says = l->text == SAYS_WORDS, here = aza_one_int(db, 0, "SELECT 1 FROM events WHERE room = ?1 AND seq = ?2", "ii", r->room, l->seq);
    AzaValue v[] = {{0}, aza_value_int(r->room), aza_value_int(l->seq), aza_value_int(l->id), aza_value_str(session_of(e)), aza_value_str(says ? l->body : AZA_NONE),
                    aza_value_str(says ? e->sender : AZA_NONE), says ? aza_value_int((int64_t)e->ts) : (AzaValue){0}, aza_value_str(says ? l->emotes : AZA_NONE), aza_value_blob(aza_all(&bytes))};
    if (here && aza_sql_values(db, again, v + 1, 9) == 1) continue;
    int64_t key = l->key > last ? l->key : last + 1;
    // What's replaced keeps its row number.
    while (v[0] = aza_value_int(key), aza_db_good(db) && !aza_sql_values(db, put, v, 10)) key = free_key(db, key, r->older);
    last = key;
    if (!here) AZA_PUSH(came, key);
  }
  aza_free(&plain), aza_free(&bytes);
  return aza_db_good(db);
}

// Pages that come whole, or nearly, are stored in one piece.
static void pack_pages(Run *r) {
  Map pages = {0};  // page → its lines, by place
  char name[24];
  for (size_t i = 0; i < r->lines.count; i++) {
    int n = snprintf(name, sizeof name, "%lld", (long long)page_of(r->lines.items[i].seq));
    AZA_LIST(size_t) *of = map_get(&pages, (AzaStr){name, (size_t)n});
    if (!of) map_put(&pages, (AzaStr){name, (size_t)n}, of = aza_alloc(sizeof *of));
    AZA_PUSH(of, i);
  }
  MAP_EACH(p, &pages) {
    AZA_LIST(size_t) *of = p->value;
    int64_t at = page_of(r->lines.items[of->items[0]].seq);
    if (of->count >= TOGETHER && !aza_one_int(r->db, 0, "SELECT 1 FROM packs WHERE room = ?1 AND at = ?2", "ii", r->room, at)) {
      for (size_t i = 1; i < of->count; i++)  // nearly in order already
        for (size_t k = i; k && r->lines.items[of->items[k]].seq < r->lines.items[of->items[k - 1]].seq; k--) {
          size_t one = of->items[k];
          of->items[k] = of->items[k - 1], of->items[k - 1] = one;
        }
      AzaBuf plain = {0}, one = {0}, v = {0};
      pack_list(&plain, of->count);
      for (size_t i = 0; i < of->count; i++) {
        const Line *l = &r->lines.items[of->items[i]];
        aza_clear(&one);
        record_pack(&one, &l->event->rec);
        pack_list(&plain, 2), pack_int(&plain, l->seq), pack_bytes(&plain, aza_all(&one));
        int n = snprintf(name, sizeof name, "%lld", (long long)l->seq);
        map_put(&r->packed, (AzaStr){name, (size_t)n}, NULL);
      }
      squeeze(&v, aza_all(&plain));
      aza_sql(r->db, "INSERT OR REPLACE INTO packs (room, at, v) VALUES (?1, ?2, ?3)", "iib", r->room, at, aza_all(&v));
      aza_free(&plain), aza_free(&one), aza_free(&v);
    }
    free(of->items);
  }
  map_free(&pages, free);
}

// A message's edits or redactions changed after it was stored.
static void refresh(Archive *a, AzaDb *db, const Codec *codec, int64_t room, AzaStr id) {
  Reads reads = reads_from(a, db);
  Events related = {0};
  AzaArena arena = {0};
  linked(&reads, room, id, &related);
  const Event *e = NULL;
  int64_t key = 0;
  AzaQuery *q = related.count ? aza_query(db, "SELECT n, room, seq, v FROM events WHERE room = ?1 AND h = ?2", "ii", room, id_hash(id)) : NULL;
  if (q && aza_next(q)) key = aza_col_int(q, 0), e = read_event(&reads, q, 1), aza_done(q);
  AzaStr how, original = AZA_NONE;
  if (e && aza_same(e->id, id) && !e->redacted) {
    const Event *by = redaction_in(&related);
    if (by) {
      const Event *now = redacted_by(e, by);
      AzaBuf plain = {0}, bytes = {0};
      record_pack(&plain, &now->rec), event_put(codec, &bytes, aza_all(&plain));
      aza_sql(db, "UPDATE events SET body = NULL, sender = NULL, ts = NULL, emotes = NULL, utd = NULL, v = ?2 WHERE n = ?1", "ib", key, aza_all(&bytes));
      aza_free(&plain), aza_free(&bytes), aza_snap_drop(now);
      pages_changed(db, room, e);
      if (!event_relates(e, &how, &original) || !text_is(how, "m.replace")) original = AZA_NONE;
    } else if (!event_is_edit(e)) {
      Map folds = {0};
      AzaStr body = AZA_NONE, emotes = AZA_NONE;
      if (!words_of(&arena, e->kind, latest(e, &related, &folds), &body, &emotes)) body = AZA_NONE;
      aza_sql(db, "UPDATE events SET body = ?2, emotes = ?3, sender = ?4, ts = ?5 WHERE n = ?1", "isssi", key, body, emotes, e->sender, (int64_t)e->ts);
      map_free(&folds, folds_free);
    }
  }
  events_free(&related), reads_done(&reads);
  if (original.at) refresh(a, db, codec, room, original);  // its edit is gone
  if (e) aza_snap_drop(e);
  aza_arena_free(&arena);
}

// They're written in the order of their row numbers, whatever order they came in: the index takes rows that ascend into one piece, and starts
// another for each that doesn't.
static void write_events(Archive *a, AzaDb *db, Codec *codec, const Write *w, size_t count) {
  Run r = {.a = a, .db = db, .codec = codec, .room = room_number(db, w->key)};
  Map last_of = {0};
  int64_t newest = INT64_MIN, *seqs = AZA_ARRAY(int64_t, count), *ids = AZA_ARRAY(int64_t, count);
  Abouts *about = AZA_ARRAY(Abouts, count);
  char name[24];
  for (size_t i = 0; i < count; i++) {
    const Event *e = w[i].event;
    int n = snprintf(name, sizeof name, "%lld", (long long)e->rec.seq);
    map_put(&last_of, (AzaStr){name, (size_t)n}, (void *)(i + 1));
    if (e->rec.seq > newest) newest = e->rec.seq;
    seqs[i] = e->rec.seq, ids[i] = id_hash(e->id);
    event_about(e, &r.arena, &about[i]);
  }
  for (size_t i = 0; i < count; i++) {
    // Stored twice in one run, the later version of it counts.
    int n = snprintf(name, sizeof name, "%lld", (long long)seqs[i]);
    if (map_get(&last_of, (AzaStr){name, (size_t)n}) != (void *)(i + 1)) continue;
    Line l = {.event = aza_snap_hold(w[i].event), .key = order_key(w[i].event->ts), .seq = seqs[i], .id = ids[i]};
    line_text(&r, &l);
    AZA_PUSH(&r.lines, l);
  }
  map_free(&last_of, NULL);
  mergesort(r.lines.items, r.lines.count, sizeof *r.lines.items, by_time);
  // Many can be sent in one eighth of a second, a bridge's history above all. What's older than what is here goes below it then, and what's newer
  // above: in the order it was said.
  r.older = aza_one_int(db, 0, "SELECT 1 FROM events WHERE room = ?1 AND seq > ?2 LIMIT 1", "ii", r.room, newest);
  if (r.older) for (size_t i = r.lines.count, above = 0; i-- > 0; above = 1) {
    Line *l = &r.lines.items[i];
    if (above && l->key >= l[1].key) l->key = l[1].key - 1;
    l->key = free_key(db, l->key, true);
  }
  Texts elsewhere = {0};
  settle(&r, &elsewhere);
  pack_pages(&r);
  // Those that aren't here yet go into the search index together, and not each by itself.
  if (count > 1) aza_index_fill(db, &WORDS, put_lines, &r);
  else {
    AzaIds came = {0};
    put_lines(db, &came, &r);
    free(came.items);
  }
  for (size_t i = 0; i < r.lines.count; i++) if (r.lines.items[i].text == SAYS_ABOUT)
    aza_sql(db, "INSERT OR IGNORE INTO message_links (room, target, seq) VALUES (?1, ?2, ?3)", "isi", r.room, r.lines.items[i].target, r.lines.items[i].seq);
  for (size_t i = 0; i < elsewhere.count; i++) refresh(a, db, codec, r.room, elsewhere.items[i]);
  pages_stored(db, r.room, seqs, ids, about, count);
  for (size_t i = 0; i < r.lines.count; i++) aza_snap_drop(r.lines.items[i].event);
  for (size_t i = 0; i < count; i++) free(about[i].items);
  free(elsewhere.items), free(r.lines.items), free(about), free(seqs), free(ids);
  map_free(&r.packed, NULL), aza_arena_free(&r.arena);
}

static void clear_events(AzaDb *db, AzaStr room) {
  pages_cleared(db, room);
  aza_sql(db, "DELETE FROM message_links WHERE room = (SELECT n FROM rooms WHERE id = ?1)", "s", room);
  aza_sql(db, "DELETE FROM packs WHERE room = (SELECT n FROM rooms WHERE id = ?1)", "s", room);
  aza_sql(db, "DELETE FROM events WHERE room = (SELECT n FROM rooms WHERE id = ?1)", "s", room);
}

typedef struct { Archive *a; Batch *b; Codec *codec; } Commit;

static void name_room(AzaDb *db, AzaStr room) {  // its number is made the first time it's needed
  if (!room_number(db, room)) aza_sql(db, "INSERT INTO rooms (id, n, v) VALUES (?1, (SELECT coalesce(max(n), 0) + 1 FROM rooms), NULL)", "s", room);
}

static bool commit(AzaDb *db, void *of) {
  Commit *c = of;
  const Write *all = c->b->writes.items;
  for (size_t i = 0; i < c->b->writes.count && aza_db_good(db); i++) {
    const Write *w = &all[i];
    AzaStr value = aza_all(&w->value);
    switch (w->kind) {
      case PUT_META: aza_sql(db, "INSERT OR REPLACE INTO meta (k, v) VALUES (?1, ?2)", "sb", w->key, value); break;
      case DROP_META: aza_sql(db, "DELETE FROM meta WHERE k = ?1", "s", w->key); break;
      case PUT_ROOM: name_room(db, w->key), aza_sql(db, "UPDATE rooms SET v = ?2 WHERE id = ?1", "sb", w->key, value); break;
      case DROP_ROOM:
        clear_events(db, w->key);
        aza_sql(db, "DELETE FROM import WHERE k = ?1", "s", w->key), aza_sql(db, "DELETE FROM rooms WHERE id = ?1", "s", w->key);
        break;
      case PUT_EVENT: {
        size_t count = 1;
        while (i + count < c->b->writes.count && all[i + count].kind == PUT_EVENT && aza_same(all[i + count].key, w->key)) count++;
        name_room(db, w->key);
        write_events(c->a, db, c->codec, w, count);
        i += count - 1;
        break;
      }
      case DROP_EVENT:
        aza_sql(db, "UPDATE pages SET fresh = 0 WHERE room = (SELECT n FROM rooms WHERE id = ?1) AND at = ?2 >> 8", "si", w->key, w->seq);
        aza_sql(db, "DELETE FROM events WHERE room = (SELECT n FROM rooms WHERE id = ?1) AND seq = ?2", "si", w->key, w->seq);
        break;
      case CLEAR_EVENTS: clear_events(db, w->key); break;
      case PUT_FILE: aza_sql(db, "INSERT OR REPLACE INTO files (k, v) VALUES (?1, ?2)", "sb", w->key, value); break;
      case DROP_FILE: aza_sql(db, "DELETE FROM files WHERE k = ?1", "s", w->key); break;
    }
  }
  return aza_db_good(db);
}

bool archive_commit(Archive *a, Batch *b, bool durable, AzaError *error) {
  Commit c = {a, b, codec_hold(a)};
  bool good = batch_empty(b) || (durable ? aza_write_durable(a->db, commit, &c, error) : aza_write(a->db, commit, &c, error));
  codec_drop(c.codec), batch_free(b);
  return good;
}
