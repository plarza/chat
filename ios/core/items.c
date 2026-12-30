// Messages, read from the engine's rows into memory of their own: one piece each, counted, never changed once it is made.
//
// sdk/src/timeline/item.rs says the columns.
#include "talk.h"
#include <os/lock.h>
#include <stdlib.h>
#include <stdio.h>

// ==== keys =========================================================================================
// A row's id is the engine's: "txn:…" from here on for what was sent from this phone, else the event's. Two things would make another row of the same message: a file
// gets its transaction from the engine, after its line stands here already; and the server's copy may come without the transaction it was sent with.

typedef struct { uint64_t from, to; } Alias;
static struct { os_unfair_lock lock; Alias *of; size_t room, count; } aliases = {.lock = OS_UNFAIR_LOCK_INIT};
static Alias *alias_at(uint64_t from) {
  for (size_t i = from & (aliases.room - 1);; i = (i + 1) & (aliases.room - 1))
    if (!aliases.of[i].from || aliases.of[i].from == from) return aliases.of + i;
}
static uint64_t alias_get(uint64_t from) { return aliases.count ? alias_at(from)->to : 0; }
static void alias_put(uint64_t from, uint64_t to) {
  if ((aliases.count + 1) * 2 > aliases.room) {
    Alias *old = aliases.of;
    size_t n = aliases.room;
    aliases.room = n ? n * 2 : 64;
    aliases.of = AZA_ARRAY(Alias, aliases.room);
    for (size_t i = 0; i < n; i++) if (old[i].from) *alias_at(old[i].from) = old[i];
    free(old);
  }
  Alias *a = alias_at(from);
  aliases.count += !a->from;
  *a = (Alias){from, to};
}
uint64_t key_local(const char *local) { return mixed(hash_of(local), 0x10ca1); }
void key_expect(const char *local) {
  os_unfair_lock_lock(&aliases.lock);
  alias_put(key_local(local), key_local(local));
  os_unfair_lock_unlock(&aliases.lock);
}
void keys_forget(void) {
  os_unfair_lock_lock(&aliases.lock);
  free(aliases.of);
  aliases.of = NULL, aliases.room = aliases.count = 0;
  os_unfair_lock_unlock(&aliases.lock);
}
// `goes`: it is on its way, or was a moment ago.
static uint64_t key_of(uint64_t id, uint64_t event, uint64_t local, bool goes) {
  os_unfair_lock_lock(&aliases.lock);
  uint64_t key = alias_get(id);
  if (!key && local && (key = alias_get(local))) alias_put(id, key);
  if (!key) key = id;
  if (goes && event && event != key) alias_put(event, key);
  os_unfair_lock_unlock(&aliases.lock);
  return key;
}

// ==== memory =======================================================================================
// Everything is walked twice: once to know how much it is, and once to put it there.

typedef struct { char *at; size_t used; } Put;
static void *space(Put *p, size_t size) {
  size_t at = (p->used + 7) & ~(size_t)7;
  p->used = at + size;
  return p->at ? p->at + at : NULL;
}
// Somebody who gave no name is called what their id begins with: "@mira:aza.network" is mira. The engine says so itself for all it knows; this is for the rest.
static AzaStr called_by(AzaStr user) {
  if (aza_starts(user, AZA_STR("@"))) user = aza_from(user, 1);
  ptrdiff_t end = aza_find(user, AZA_STR(":"));
  return end > 0 ? aza_upto(user, (size_t)end) : user;
}
static const char *words(Put *p, AzaStr s) {
  if (!s.at) return NULL;
  size_t at = p->used;
  p->used += s.length + 1;
  return p->at ? memcpy(p->at + at, s.at, s.length) : "";
}
// "[Mira](https://matrix.to/#/@mira:aza.network)" is how a name goes out, for apps that show no links as such. Here it reads "@Mira", as it was written.
static void put_text(Put *p, Message *m, AzaStr s) {
  static const AzaStr LINK = {"](https://matrix.to/#/@", 23};
  m->typed = NULL;
  if (!s.at || aza_find(s, LINK) < 0) return (void)(m->text = words(p, s));
  AzaBuf out = {};
  AzaStr rest = s;
  for (ptrdiff_t at; (at = aza_find(rest, LINK)) >= 0;) {
    ptrdiff_t open = at, end = aza_find(aza_from(rest, (size_t)at + LINK.length), AZA_STR(")"));
    while (open > 0 && rest.at[open] != '[' && rest.at[open] != '\n') open--;
    if (rest.at[open] != '[' || end < 0 || open + 1 >= at) {
      aza_add(&out, aza_upto(rest, (size_t)at + LINK.length));
      rest = aza_from(rest, (size_t)at + LINK.length);
      continue;
    }
    aza_add(&out, aza_upto(rest, (size_t)open));
    if (rest.at[open + 1] != '@') aza_add_byte(&out, '@');
    aza_add(&out, aza_bytes(rest.at + open + 1, (size_t)(at - open - 1)));
    rest = aza_from(rest, (size_t)at + LINK.length + (size_t)end + 1);
  }
  aza_add(&out, rest);
  m->text = words(p, aza_all(&out)), m->typed = words(p, s);
  aza_free(&out);
}
static const char *filled(Put *p, AzaStr s) { return s.length ? words(p, s) : NULL; }
static const char *text(Put *p, const char *s) { return words(p, aza_str(s)); }

static void made_ends(void *snap) {
  Made *m = snap;
  for (int i = 0; i < m->part_count; i++) aza_snap_drop(m->parts[i]);
}

// ==== from a row ===================================================================================

static const char *const *names_in(Put *p, AzaStr all, int *count) {
  int n = 0;
  AzaStr rest = all;
  for (AzaStr one; (one = aza_split(&rest, AZA_STR("\n"))).at;) n += one.length > 0;
  const char **out = n ? space(p, (size_t)n * sizeof *out) : NULL;
  int i = 0;
  rest = all;
  for (AzaStr one; n && (one = aza_split(&rest, AZA_STR("\n"))).at;) {
    if (!one.length) continue;
    const char *s = words(p, one);
    if (out) out[i] = s;
    i++;
  }
  *count = n;
  return out;
}

static const Known *known(const Folk *f, uint64_t user) {
  int lo = 0, hi = f ? f->count : 0;
  while (lo < hi) {
    int m = (lo + hi) / 2;
    if (f->of[m].user < user) lo = m + 1; else hi = m;
  }
  return f && lo < f->count && f->of[lo].user == user ? f->of + lo : NULL;
}

// Somebody's picture, from what else they said here.
static AzaStr face_near(const Reading *how, const Rows *r, AzaStr who) {
  for (uint32_t i = r->count; i--;)
    if (!rows_int(r, i, 1) && !rows_null(r, i, 8) && aza_same(rows_str(r, i, 6), who)) return rows_str(r, i, 8);
  for (size_t i = how->near ? how->near->count : 0; i--;) {
    const Item *o = how->near->items[i];
    if (o->kind == ITEM_MESSAGE && o->m.face && aza_same(aza_str(o->m.who), who)) return aza_str(o->m.face);
  }
  const Known *k = known(how->folk, aza_hash(who) | 1);
  return k ? aza_str(k->face) : AZA_NONE;
}

static const Quote *quote_in(Put *p, const Rows *q, Quote *out) {
  AzaStr who = rows_str(q, 0, 2), name = rows_str(q, 0, 3);
  Quote *at = space(p, sizeof *at);
  *out = (Quote){.event = words(p, rows_str(q, 0, 0)), .who = words(p, who), .text = words(p, rows_str(q, 0, 4)), .still = filled(p, rows_str(q, 0, 5)), .w = (int)rows_int(q, 0, 6), .h = (int)rows_int(q, 0, 7), .ready = !rows_int(q, 0, 1)};
  out->name = words(p, name.length || !who.at ? name : called_by(who));
  if (!out->text) out->text = "";
  if (at) *at = *out;
  return at;
}

// Numbers from 0 to 1024, some say more: as bytes.
static const uint8_t *wave_in(Put *p, AzaStr all, int *count) {
  enum { MOST = 1024 };
  int n = 0;
  int64_t top = 1024, one;
  AzaStr rest = all;
  for (AzaStr s; n < MOST && (s = aza_split(&rest, AZA_STR(" "))).at;)
    if (aza_int(s, &one) && one >= 0) n++, top = one > top ? one : top;
  uint8_t *out = n ? space(p, (size_t)n) : NULL;
  *count = n;
  n = 0;
  rest = all;
  for (AzaStr s; out && n < *count && (s = aza_split(&rest, AZA_STR(" "))).at;)
    if (aza_int(s, &one) && one >= 0) out[n++] = (uint8_t)((double)one * 255 / (double)top + 0.5);
  return out;
}

static void message_in(Put *p, const Rows *r, uint32_t n, Reading *how, Made *o) {
  Message *m = &o->i.m;
  int64_t bits = rows_int(r, n, 3), said = rows_int(r, n, 9);
  AzaStr id = rows_str(r, n, 0), event = rows_str(r, n, 4), txn = rows_str(r, n, 5), who = rows_str(r, n, 6), name = rows_str(r, n, 7);
  m->at = o->i.at;
  // The id is one of the two already.
  m->event = event.at && aza_same(event, id) ? o->i.id : filled(p, event);
  m->txn = txn.length && aza_starts(id, AZA_STR("txn:")) && aza_same(aza_from(id, 4), txn) ? o->i.id + (p->at ? 4 : 0) : filled(p, txn);
  m->who = words(p, who.at ? who : AZA_STR(""));
  m->name = words(p, name.length || !who.at ? name : called_by(who));
  m->face = filled(p, rows_str(r, n, 8));
  m->said = said >= 0 && said < SAID_UNKNOWN ? (Said)said : SAID_UNKNOWN;
  m->mine = bits & 1, m->edited = bits & 2, m->editable = bits & 4, m->can_reply = bits & 8, m->jumbo = bits & 16, m->update = bits & 128;
  m->gone = -1;

  AzaStr body = rows_str(r, n, 10), file = rows_str(r, n, 12);
  AzaStr html = rows_str(r, n, 11);
  if (said >= SAID_IMAGE && said <= SAID_STICKER) {
    if (!body.length || aza_same(body, file)) body = html = AZA_NONE;
    if (said == SAID_STICKER) body = html = AZA_NONE;
    m->file = words(p, file.at ? file : AZA_STR(""));
    m->media = (Media){.source = filled(p, rows_str(r, n, 13)), .w = (int)rows_int(r, n, 17), .h = (int)rows_int(r, n, 18), .moves = bits & 256, .blur = filled(p, rows_str(r, n, 19))};
    AzaStr thumb = rows_str(r, n, 14);
    if (thumb.length) m->thumb = (Media){.source = words(p, thumb), .w = m->media.w, .h = m->media.h};
    m->bytes = rows_int(r, n, 16);
    m->lasts = rows_int(r, n, 20);
    if (said == SAID_VOICE) m->wave = wave_in(p, rows_str(r, n, 21), &m->wave_count);
  } else {
    if (said > SAID_EMOTE) html = AZA_NONE;                   // of others that column says something else
    if (!body.at) body = AZA_STR("");
    if (said <= SAID_EMOTE) m->mentions = names_in(p, rows_str(r, n, 21), &m->mention_count);
  }
  put_text(p, m, body);
  m->html = filled(p, html);
  if (said == SAID_TEXT && p->at) {
    int length = 0;
    const char *at = first_link(m->text, &length);
    if (at) o->link = (int)(at - m->text), o->link_length = length;
  }
  if (said == SAID_POLL) {
    Rows all = rows_list(r, n, 21);
    const char **out = all.count ? space(p, all.count * sizeof *out) : NULL;
    for (uint32_t i = 0; i < all.count; i++) {
      AzaStr s = rows_str(&all, i, 1);
      const char *t = words(p, s.at ? s : AZA_STR(""));
      if (out) out[i] = t;
    }
    m->answers = out, m->answer_count = (int)all.count;
  }

  Rows all = rows_list(r, n, 23);
  if (all.count) {
    Reaction *out = space(p, all.count * sizeof *out);
    for (uint32_t i = 0; i < all.count; i++) {
      Reaction one = {.key = words(p, rows_str(&all, i, 0)), .mine = rows_int(&all, i, 1)};
      one.who = names_in(p, rows_str(&all, i, 2), &one.count);
      if (out) out[i] = one;
    }
    m->reactions = out, m->reaction_count = (int)all.count;
  }
  all = rows_list(r, n, 24);
  if (all.count) {
    Reader *out = space(p, all.count * sizeof *out);
    int count = 0;
    for (uint32_t i = 0; i < all.count; i++) {
      AzaStr user = rows_str(&all, i, 0);
      if (!user.length || aza_same(user, who)) continue;
      const Known *k = known(how->folk, aza_hash(user) | 1);
      how->wants |= !k;
      Reader one = {.who = words(p, user), .at = rows_int(&all, i, 1)};
      one.name = k ? text(p, k->name) : words(p, called_by(user));
      one.face = k ? text(p, k->face) : NULL;
      if (out) out[count] = one;
      count++;
    }
    m->readers = out, m->reader_count = count;
  }
  all = rows_list(r, n, 25);
  if (all.count && !(how->root && aza_same(rows_str(&all, 0, 0), aza_str(how->root)))) {
    Quote q;
    const Quote *at = quote_in(p, &all, &q);
    AzaStr whose = rows_str(&all, 0, 2);
    if (whose.length) {                                       // looked for on both passes: what it takes is counted on the first
      AzaStr face = face_near(how, r, whose);
      how->wants |= !face.at && !how->folk;
      const char *kept = filled(p, face);
      if (at) ((Quote *)at)->face = kept;
    }
    m->reply = at ? at : &(const Quote){};
  }
  m->thread_count = (int)rows_int(r, n, 27);
  all = rows_list(r, n, 28);
  if (all.count) {
    AzaStr user = rows_str(&all, 0, 2), called = rows_str(&all, 0, 3), said_last = rows_str(&all, 0, 4);
    if (!called.length) called = called_by(user);
    if (!rows_int(&all, 0, 1)) {
      char *s = space(p, called.length + 2 + said_last.length + 1);
      if (s) snprintf(s, called.length + said_last.length + 3, "%.*s: %.*s", AZA_ARG(called), AZA_ARG(said_last));
      m->thread_latest = s ? s : "";
    }
    if (user.length) {
      AzaStr face = face_near(how, r, user);
      how->wants |= !face.at && !how->folk;
      m->thread_who = (Reader){.who = words(p, user), .name = words(p, called), .face = filled(p, face)};
    }
  }
  if (!rows_null(r, n, 29)) {
    int64_t state = rows_int(r, n, 29), total = rows_int(r, n, 32);
    m->sending = state == 0;
    m->failed = state == 1 || state == 2;
    if (total > 0) m->gone = (double)rows_int(r, n, 31) / (double)total;
  }
}

static void row_in(Put *p, const Rows *r, uint32_t n, Reading *how, Made *o) {
  *o = (Made){};
  int64_t kind = rows_int(r, n, 1);
  AzaStr id = rows_str(r, n, 0);
  o->i.id = words(p, id.at ? id : AZA_STR(""));
  o->i.at = rows_int(r, n, 2);
  o->i.kind = kind == 1 ? ITEM_DAY : kind == 2 ? ITEM_READ : kind == 3 ? ITEM_START : ITEM_MESSAGE;
  if (o->i.kind == ITEM_MESSAGE) message_in(p, r, n, how, o);
}

// {"local":"<id>"}: the file is still here.
static uint64_t local_in(AzaStr source) {
  if (!aza_starts(source, AZA_STR("{\"local\""))) return 0;
  AzaArena arena = {};
  AzaStr id = aza_json_str(aza_json_get(aza_json_read(&arena, source, NULL), "local"));
  uint64_t out = id.length ? mixed(aza_hash(id) | 1, 0x10ca1) : 0;
  aza_arena_free(&arena);
  return out;
}

const void *item_read(const Rows *r, uint32_t row, void *reading) {
  Made o;
  Put p = {};
  row_in(&p, r, row, reading, &o);
  Made *out = aza_snap_new(sizeof o + p.used, NULL);
  p = (Put){.at = (char *)(out + 1)};
  row_in(&p, r, row, reading, out);
  uint64_t id = hash_of(out->i.id);
  out->key = id;
  if (out->i.kind == ITEM_MESSAGE) {
    bool goes = !rows_null(r, row, 29);
    out->event = hash_of(out->i.m.event);
    out->local = goes ? local_in(rows_str(r, row, 13)) : 0;
    out->key = key_of(id, out->event, out->local, goes);
    out->refused = goes && rows_int(r, row, 29) == 1;
  }
  return out;
}

// ==== from another =================================================================================

static Media media_copy(Put *p, Media m) {
  m.source = text(p, m.source), m.blur = text(p, m.blur);
  return m;
}
static const char *const *texts_copy(Put *p, const char *const *all, int n) {
  const char **out = n ? space(p, (size_t)n * sizeof *out) : NULL;
  for (int i = 0; i < n; i++) {
    const char *s = text(p, all[i]);
    if (out) out[i] = s;
  }
  return out;
}
static Reader reader_copy(Put *p, Reader r) {
  const char *who = text(p, r.who);
  return (Reader){.who = who, .name = r.name == r.who ? who : text(p, r.name), .face = text(p, r.face), .at = r.at};
}
static void copy_in(Put *p, const char *id, ItemKind kind, const Message *f, const Item *const *parts, int part_count, Made *o) {
  *o = (Made){.i = {.id = text(p, id), .kind = kind, .at = f->at, .m = *f}, .part_count = part_count};
  Message *m = &o->i.m;
  m->event = text(p, f->event), m->txn = text(p, f->txn), m->who = text(p, f->who), m->name = f->name == f->who ? m->who : text(p, f->name), m->face = text(p, f->face);
  m->html = text(p, f->html), m->file = text(p, f->file), m->thread_latest = text(p, f->thread_latest);
  put_text(p, m, aza_str(f->typed ? f->typed : f->text));
  m->media = media_copy(p, f->media), m->thumb = media_copy(p, f->thumb);
  Reaction *reactions = f->reaction_count ? space(p, (size_t)f->reaction_count * sizeof *reactions) : NULL;
  for (int i = 0; i < f->reaction_count; i++) {
    Reaction one = f->reactions[i];
    one.key = text(p, one.key), one.who = texts_copy(p, one.who, one.count);
    if (reactions) reactions[i] = one;
  }
  Reader *readers = f->reader_count ? space(p, (size_t)f->reader_count * sizeof *readers) : NULL;
  for (int i = 0; i < f->reader_count; i++) {
    Reader one = reader_copy(p, f->readers[i]);
    if (readers) readers[i] = one;
  }
  m->reactions = reactions, m->readers = readers;
  if (f->reply) {
    Quote *q = space(p, sizeof *q), one = *f->reply;
    one.event = text(p, one.event), one.who = text(p, one.who), one.name = text(p, one.name), one.text = text(p, one.text), one.still = text(p, one.still), one.face = text(p, one.face);
    if (q) *q = one;
    m->reply = q;
  }
  m->mentions = texts_copy(p, f->mentions, f->mention_count), m->answers = texts_copy(p, f->answers, f->answer_count);
  uint8_t *wave = f->wave_count ? space(p, (size_t)f->wave_count) : NULL;
  if (wave) memcpy(wave, f->wave, (size_t)f->wave_count);
  m->wave = wave;
  if (f->thread_who.who) m->thread_who = reader_copy(p, f->thread_who);
  const Item **held = part_count ? space(p, (size_t)part_count * sizeof *held) : NULL;
  for (int i = 0; held && i < part_count; i++) held[i] = aza_snap_hold(parts[i]);
  o->parts = held;
}
const Item *item_new(const char *id, ItemKind kind, const Message *m, const Item *const *parts, int part_count) {
  Made o;
  Put p = {};
  copy_in(&p, id, kind, m, parts, part_count, &o);
  Made *out = aza_snap_new(sizeof o + p.used, part_count ? made_ends : NULL);
  p = (Put){.at = (char *)(out + 1)};
  copy_in(&p, id, kind, m, parts, part_count, out);
  out->key = hash_of(id);
  out->event = hash_of(m->event);
  int length = 0;
  const char *at = m->said == SAID_TEXT && out->i.m.text ? first_link(out->i.m.text, &length) : NULL;
  if (at) out->link = (int)(at - out->i.m.text), out->link_length = length;
  return &out->i;
}

// ==== who read it ==================================================================================

static int by_user(const void *a, const void *b) {
  uint64_t x = ((const Known *)a)->user, y = ((const Known *)b)->user;
  return x < y ? -1 : x > y;
}
const Folk *folk_read(const Rows *r) {
  AzaArena *arena;
  Folk *f = aza_snap_with_arena(sizeof *f, &arena);
  f->of = AZA_PUTS(arena, Known, r->count + 1);
  for (uint32_t i = 0; i < r->count; i++) {
    AzaStr user = rows_str(r, i, 0), name = rows_str(r, i, 1), face = rows_str(r, i, 2);
    f->of[f->count++] = (Known){aza_hash(user) | 1, aza_put_text(arena, name.length ? name : called_by(user)), face.length ? aza_put_text(arena, face) : NULL};
  }
  qsort(f->of, (size_t)f->count, sizeof *f->of, by_user);
  return f;
}
const Item *item_named(const Item *i, const Folk *folk) {
  if (i->kind != ITEM_MESSAGE || !folk || (!i->m.reader_count && !i->m.thread_who.who)) return aza_snap_hold(i);
  Message m = i->m;
  Reader *all = AZA_ARRAY(Reader, (size_t)m.reader_count + 1);
  bool other = false;
  for (int n = 0; n < m.reader_count; n++) {
    all[n] = m.readers[n];
    const Known *k = known(folk, hash_of(all[n].who));
    if (!k) continue;
    other |= !same_text(k->name, all[n].name) || !same_text(k->face, all[n].face);
    all[n].name = k->name, all[n].face = k->face;
  }
  m.readers = all;
  const Known *last = m.thread_who.who && !m.thread_who.face ? known(folk, hash_of(m.thread_who.who)) : NULL;
  if (last && last->face) m.thread_who.face = last->face, other = true;
  Made *out = NULL;
  if (other) {
    out = (Made *)made(item_new(i->id, i->kind, &m, NULL, 0));
    out->key = made(i)->key, out->local = made(i)->local, out->refused = made(i)->refused;
  }
  free(all);
  return out ? &out->i : aza_snap_hold(i);
}

// ==== lists of them ================================================================================

static void items_end(void *snap) {
  Items *all = snap;
  for (int i = 0; i < all->count; i++) aza_snap_drop(all->of[i]);
}
const Items *items_new(int count) {
  Items *all = aza_snap_new(sizeof *all + (size_t)count * sizeof *all->of, items_end);
  all->count = count;
  return all;
}

// ==== the same =====================================================================================

static bool same_media(const Media *a, const Media *b) { return a->w == b->w && a->h == b->h && a->moves == b->moves && same_text(a->source, b->source) && same_text(a->blur, b->blur); }
static bool same_texts(const char *const *a, const char *const *b, int n) {
  for (int i = 0; i < n; i++) if (!same_text(a[i], b[i])) return false;
  return true;
}
static bool same_reader(const Reader *a, const Reader *b, bool look) { return same_text(a->who, b->who) && same_text(a->name, b->name) && same_text(a->face, b->face) && (look || a->at == b->at); }
bool message_same(const Message *a, const Message *b, bool look) {
  if (a == b) return true;
  // The minute is what is written on it: the server's clock is a little off from ours, and nothing should be laid out again for that.
  if (look ? a->at / 60000 != b->at / 60000 : a->at != b->at) return false;
  if (!look && (!same_text(a->event, b->event) || !same_text(a->txn, b->txn) || a->editable != b->editable || a->can_reply != b->can_reply || a->mention_count != b->mention_count
                || !same_texts(a->mentions, b->mentions, a->mention_count))) return false;
  if (a->said != b->said || a->mine != b->mine || a->edited != b->edited || a->jumbo != b->jumbo || a->sending != b->sending || a->failed != b->failed || a->update != b->update
      || a->gone != b->gone || a->bytes != b->bytes || a->lasts != b->lasts || a->reaction_count != b->reaction_count || a->reader_count != b->reader_count || a->answer_count != b->answer_count
      || a->thread_count != b->thread_count || a->wave_count != b->wave_count || !a->reply != !b->reply) return false;
  if (!same_text(a->who, b->who) || !same_text(a->name, b->name) || !same_text(a->face, b->face) || !same_text(a->text, b->text) || !same_text(a->typed, b->typed) || !same_text(a->html, b->html) || !same_text(a->file, b->file)
      || !same_text(a->thread_latest, b->thread_latest) || !same_media(&a->media, &b->media) || !same_media(&a->thumb, &b->thumb) || !same_reader(&a->thread_who, &b->thread_who, look)) return false;
  for (int i = 0; i < a->reaction_count; i++) {
    const Reaction *x = a->reactions + i, *y = b->reactions + i;
    if (x->mine != y->mine || x->count != y->count || !same_text(x->key, y->key) || (!look && !same_texts(x->who, y->who, x->count))) return false;
  }
  for (int i = 0; i < a->reader_count; i++) if (!same_reader(a->readers + i, b->readers + i, look)) return false;
  if (a->reply) {
    const Quote *x = a->reply, *y = b->reply;
    if (x->ready != y->ready || x->w != y->w || x->h != y->h || !same_text(x->event, y->event) || !same_text(x->who, y->who) || !same_text(x->name, y->name) || !same_text(x->text, y->text) || !same_text(x->still, y->still) || !same_text(x->face, y->face)) return false;
  }
  return same_texts(a->answers, b->answers, a->answer_count) && (!a->wave_count || !memcmp(a->wave, b->wave, (size_t)a->wave_count));
}

// ==== in words =====================================================================================

const char *message_words(const Message *m, char *room, size_t size) {
  const char *said = m->text && *m->text ? m->text : NULL, *before = "";
  switch (m->said) {
    case SAID_EMOTE: before = "* "; break;
    case SAID_IMAGE: said = said ? said : "Photo"; break;
    case SAID_VIDEO: said = said ? said : "Video"; break;
    case SAID_AUDIO: said = said ? said : "Audio"; break;
    case SAID_VOICE: said = said ? said : "Voice message"; break;
    case SAID_FILE: said = said ? said : m->file; break;
    case SAID_STICKER: said = "Sticker"; break;
    case SAID_LOCATION: said = "Location"; break;
    case SAID_DELETED: said = "Deleted"; break;
    case SAID_LOCKED: said = "Encrypted message"; break;
    case SAID_UNKNOWN: said = NULL; break;
    default: break;
  }
  if (!size) return room;
  size_t n = strlcpy(room, before, size);
  if (n >= size) n = size - 1;
  for (const char *s = said ? said : ""; *s; s++) {
    bool gap = *s == '\n' || *s == '\r' || *s == '\t';
    if (gap && n && room[n - 1] == ' ') continue;
    if (n + 1 >= size) {
      if (((unsigned char)*s & 0xc0) == 0x80) {               // never half a letter
        while (n && ((unsigned char)room[n - 1] & 0xc0) == 0x80) n--;
        if (n) n--;
      }
      break;
    }
    room[n++] = gap ? ' ' : *s;
  }
  room[n] = 0;
  return room;
}

// As the engine has it (timeline/mod.rs), so that what is on its way is as large as it will be.
bool only_emoji(const char *s) {
  AzaStr rest = aza_trim(aza_str(s));
  if (!rest.length || rest.length > 128) return false;
  bool caps = aza_find(rest, AZA_STR("\u20e3")) >= 0, any = false;
  for (int n = 0; rest.length; n++) {
    if (n == 32) return false;
    const uint8_t *b = (const uint8_t *)rest.at;
    int more = *b < 0x80 ? 0 : *b < 0xe0 ? 1 : *b < 0xf0 ? 2 : 3;
    if ((size_t)more >= rest.length) return false;
    uint32_t c = more == 0 ? *b : more == 1 ? *b & 31u : more == 2 ? *b & 15u : *b & 7u;
    for (int i = 1; i <= more; i++) c = c << 6 | (b[i] & 63u);
    rest = aza_from(rest, (size_t)more + 1);
#define IN(from, to) (c >= from && c <= to)
    if (IN(0x1F000, 0x1FAFF) && !IN(0x1F3FB, 0x1F3FF)) any = true;
    else if (IN(0x1F3FB, 0x1F3FF) || IN(0x2600, 0x27BF) || IN(0x2300, 0x23FF) || IN(0x2B00, 0x2BFF) || IN(0x2194, 0x21AA) || IN(0x25AA, 0x25FE) || IN(0xE0020, 0xE007F) || c == 0x3030 || c == 0x303D
             || c == 0x3297 || c == 0x3299 || c == 0xA9 || c == 0xAE || c == 0x203C || c == 0x2049 || c == 0x2122 || c == 0x2139 || c == 0x24C2 || c == 0x2934 || c == 0x2935) any = true;
    else if (!(c == 0x200D || c == 0xFE0F || c == 0xFE0E || c == 0x20E3 || c == ' ' || (c >= 9 && c <= 13) || c == 0xA0 || ((IN('0', '9') || c == '#' || c == '*') && caps))) return false;
#undef IN
  }
  return any;
}
