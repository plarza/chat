#include "pack.h"

#include <stdlib.h>

#include "../.deps/protocol/c/base/unicode.h"

// ---- writing

static void head(AzaBuf *b, uint8_t kind, uint64_t n, int bytes) {
  char *at = aza_add_space(b, 1 + (size_t)bytes);
  at[0] = (char)kind;
  for (int i = 0; i < bytes; i++) at[1 + i] = (char)(n >> 8 * (bytes - 1 - i));
}

void pack_map(AzaBuf *b, size_t n) { if (n < 16) aza_add_byte(b, 0x80 | (uint8_t)n); else if (n <= UINT16_MAX) head(b, 0xde, n, 2); else head(b, 0xdf, n, 4); }
void pack_list(AzaBuf *b, size_t n) { if (n < 16) aza_add_byte(b, 0x90 | (uint8_t)n); else if (n <= UINT16_MAX) head(b, 0xdc, n, 2); else head(b, 0xdd, n, 4); }
void pack_nothing(AzaBuf *b) { aza_add_byte(b, 0xc0); }
void pack_bool(AzaBuf *b, bool is) { aza_add_byte(b, 0xc2 + is); }

void pack_str(AzaBuf *b, AzaStr s) {
  if (!s.at) { pack_nothing(b); return; }
  if (s.length < 32) aza_add_byte(b, 0xa0 | (uint8_t)s.length);
  else if (s.length <= UINT8_MAX) head(b, 0xd9, s.length, 1);
  else if (s.length <= UINT16_MAX) head(b, 0xda, s.length, 2);
  else head(b, 0xdb, s.length, 4);
  aza_add(b, s);
}

void pack_bytes(AzaBuf *b, AzaStr s) {
  if (s.length <= UINT8_MAX) head(b, 0xc4, s.length, 1);
  else if (s.length <= UINT16_MAX) head(b, 0xc5, s.length, 2);
  else head(b, 0xc6, s.length, 4);
  aza_add(b, s);
}

void pack_uint(AzaBuf *b, uint64_t n) {
  if (n < 128) aza_add_byte(b, (uint8_t)n);
  else if (n <= UINT8_MAX) head(b, 0xcc, n, 1);
  else if (n <= UINT16_MAX) head(b, 0xcd, n, 2);
  else if (n <= UINT32_MAX) head(b, 0xce, n, 4);
  else head(b, 0xcf, n, 8);
}

void pack_int(AzaBuf *b, int64_t n) {
  if (n >= 0) pack_uint(b, (uint64_t)n);
  else if (n >= -32) aza_add_byte(b, (uint8_t)n);
  else if (n >= INT8_MIN) head(b, 0xd0, (uint64_t)n, 1);
  else if (n >= INT16_MIN) head(b, 0xd1, (uint64_t)n, 2);
  else if (n >= INT32_MIN) head(b, 0xd2, (uint64_t)n, 4);
  else head(b, 0xd3, (uint64_t)n, 8);
}

void pack_double(AzaBuf *b, double n) {
  uint64_t bits;
  memcpy(&bits, &n, 8);
  head(b, 0xcb, bits, 8);
}

void pack_json(AzaBuf *b, const AzaJson *v) {
  uint64_t u;
  int64_t i;
  switch (v ? v->kind : AZA_NULL) {
    case AZA_NULL: pack_nothing(b); break;
    case AZA_FALSE: case AZA_TRUE: pack_bool(b, v->kind == AZA_TRUE); break;
    case AZA_NUMBER: if (aza_uint(v->text, &u)) pack_uint(b, u); else if (aza_int(v->text, &i) && i) pack_int(b, i); else pack_double(b, aza_json_number(v, 0)); break;
    case AZA_STRING: pack_str(b, text_or(v->text, S(""))); break;
    case AZA_LISTED: pack_list(b, v->count); AZA_EACH(item, v) pack_json(b, item); break;
    case AZA_OBJECT: pack_map(b, v->count); AZA_EACH(item, v) pack_str(b, text_or(item->key, S(""))), pack_json(b, item); break;
  }
}

// ---- reading

static uint64_t broke(Unpack *u) { u->bad = true, u->rest = AZA_NONE; return 0; }

static uint8_t peek(Unpack *u) { return u->rest.length ? (uint8_t)u->rest.at[0] : (broke(u), 0xc1); }

static uint64_t number(Unpack *u, size_t bytes) {  // after its first byte
  if (u->rest.length < 1 + bytes) return broke(u);
  uint64_t n = 0;
  for (size_t i = 1; i <= bytes; i++) n = n << 8 | (uint8_t)u->rest.at[i];
  u->rest = aza_from(u->rest, 1 + bytes);
  return n;
}

bool unpack_nothing(Unpack *u) {
  if (peek(u) != 0xc0) return false;
  u->rest = aza_from(u->rest, 1);
  return true;
}

static size_t holds(Unpack *u, uint8_t few, uint8_t many) {
  uint8_t c = peek(u);
  if (c == 0xc0) { number(u, 0); return 0; }
  uint64_t n = (c & 0xf0) == few ? (number(u, 0), c & 15) : c == many ? number(u, 2) : c == many + 1 ? number(u, 4) : broke(u);
  return n > u->rest.length ? broke(u) : (size_t)n;  // each takes a byte at least
}
size_t unpack_map(Unpack *u) { return holds(u, 0x80, 0xde); }
size_t unpack_list(Unpack *u) { return holds(u, 0x90, 0xdc); }

AzaStr unpack_str(Unpack *u) {
  uint8_t c = peek(u);
  if (c == 0xc0) { number(u, 0); return AZA_NONE; }
  uint64_t n = (c & 0xe0) == 0xa0 ? (number(u, 0), c & 31) : c == 0xd9 || c == 0xc4 ? number(u, 1) : c == 0xda || c == 0xc5 ? number(u, 2)
    : c == 0xdb || c == 0xc6 ? number(u, 4) : broke(u);
  if (u->bad || n > u->rest.length) { broke(u); return AZA_NONE; }
  AzaStr s = {u->rest.at, (size_t)n};
  u->rest = (AzaStr){u->rest.at + n, u->rest.length - n};
  return s;
}

static bool whole(Unpack *u, uint64_t *n, bool *below) {  // false, and nothing read, when it's no number
  uint8_t c = peek(u);
  *below = false;
  if (c < 0x80) *n = (number(u, 0), c);
  else if (c >= 0xe0) *n = (number(u, 0), (uint64_t)(int64_t)(int8_t)c), *below = true;
  else if (c >= 0xcc && c <= 0xcf) *n = number(u, (size_t)1 << (c - 0xcc));
  else if (c >= 0xd0 && c <= 0xd3) {
    int bits = 8 << (c - 0xd0);
    *n = number(u, (size_t)bits / 8);
    if (bits < 64) *n = (uint64_t)((int64_t)(*n << (64 - bits)) >> (64 - bits));
    *below = (int64_t)*n < 0;
  } else return false;
  return !u->bad;
}
int64_t unpack_int(Unpack *u) {
  uint64_t n;
  bool below;
  return whole(u, &n, &below) && (below || n <= INT64_MAX) ? (int64_t)n : (int64_t)broke(u);
}
uint64_t unpack_uint(Unpack *u) {
  uint64_t n;
  bool below;
  return whole(u, &n, &below) && !below ? n : broke(u);
}
bool unpack_bool(Unpack *u) {
  uint8_t c = peek(u);
  if (c != 0xc2 && c != 0xc3) return broke(u);
  number(u, 0);
  return c == 0xc3;
}

static AzaStr c_text(AzaArena *arena, AzaStr s) { return aza_put_str(arena, s); }

const AzaJson *unpack_json(Unpack *u, AzaArena *arena) {
  AzaJson *v = AZA_PUT(arena, AzaJson);
  uint8_t c = peek(u);
  uint64_t n;
  bool below;
  if (++u->deep > 128) broke(u);
  if (u->bad) {}
  else if (c == 0xc0) number(u, 0);
  else if (c == 0xc2 || c == 0xc3) v->kind = unpack_bool(u) ? AZA_TRUE : AZA_FALSE;
  else if (whole(u, &n, &below)) v->kind = AZA_NUMBER, v->text = below ? aza_put_format(arena, "%lld", (long long)n) : text_number(arena, n);
  else if (c == 0xca || c == 0xcb) {
    n = number(u, c == 0xca ? 4 : 8);
    double d;
    float f;
    uint32_t bits = (uint32_t)n;
    if (c == 0xca) memcpy(&f, &bits, 4), d = (double)f;
    else memcpy(&d, &n, 8);
    AzaBuf b = {0};
    aza_json_put_double(&(AzaJsonOut){.buf = &b}, d);
    v->kind = AZA_NUMBER, v->text = c_text(arena, aza_all(&b));
    aza_free(&b);
  } else if ((c & 0xf0) == 0x80 || c == 0xde || c == 0xdf || (c & 0xf0) == 0x90 || c == 0xdc || c == 0xdd) {
    bool map = (c & 0xf0) == 0x80 || c == 0xde || c == 0xdf;
    size_t count = map ? unpack_map(u) : unpack_list(u);
    v->kind = map ? AZA_OBJECT : AZA_LISTED;
    const AzaJson **end = &v->first;
    for (; count && !u->bad; count--) {
      AzaStr key = map ? c_text(arena, unpack_str(u)) : AZA_NONE;
      AzaJson *item = (AzaJson *)unpack_json(u, arena);
      item->key = key;
      *end = item, end = &item->next, v->count++;
    }
  } else {
    AzaStr s = unpack_str(u);
    v->kind = u->bad ? AZA_NULL : AZA_STRING, v->text = c_text(arena, s);
  }
  u->deep--;
  return v;
}

void unpack_skip(Unpack *u) {
  uint8_t c = peek(u);
  uint64_t n;
  bool below;
  bool map = (c & 0xf0) == 0x80 || c == 0xde || c == 0xdf, list = (c & 0xf0) == 0x90 || c == 0xdc || c == 0xdd;
  if (map || list) {
    if (++u->deep > 128) broke(u);
    for (size_t count = map ? unpack_map(u) * 2 : unpack_list(u); count && !u->bad; count--) unpack_skip(u);
    u->deep--;
  } else if (c == 0xc0 || c == 0xc2 || c == 0xc3) number(u, 0);
  else if (c == 0xca || c == 0xcb) number(u, c == 0xca ? 4 : 8);
  else if (!whole(u, &n, &below) && !u->bad) unpack_str(u);
}

// ---- an event

void record_pack(AzaBuf *b, const Record *r) {
  pack_map(b, 2 + (r->clear.at != NULL) + (r->shield.at != NULL) + (r->cause.at != NULL) + (r->txn.at != NULL) + (r->redacted_by.at != NULL));
  pack_str(b, S("seq")), pack_int(b, r->seq);
  pack_str(b, S("raw")), pack_str(b, text_or(r->raw, S("")));
  if (r->clear.at) pack_str(b, S("clear")), pack_str(b, r->clear);
  if (r->shield.at) pack_str(b, S("shield")), pack_list(b, 2), pack_bool(b, r->red), pack_str(b, r->shield);
  if (r->cause.at) pack_str(b, S("utd")), pack_map(b, 2), pack_str(b, S("session_id")), pack_str(b, r->session), pack_str(b, S("cause")), pack_str(b, r->cause);
  if (r->txn.at) pack_str(b, S("txn")), pack_str(b, r->txn);
  if (r->redacted_by.at) pack_str(b, S("redacted_by")), pack_str(b, r->redacted_by);
}

bool record_unpack(AzaStr bytes, Record *r) {
  Unpack u = {.rest = bytes};
  *r = (Record){0};
  bool placed = false;
  for (size_t n = unpack_map(&u); n && !u.bad; n--) {
    AzaStr key = unpack_str(&u);
    if (text_is(key, "seq")) r->seq = unpack_int(&u), placed = true;
    else if (text_is(key, "raw")) r->raw = unpack_str(&u);
    else if (text_is(key, "clear")) r->clear = unpack_str(&u);
    else if (text_is(key, "txn")) r->txn = unpack_str(&u);
    else if (text_is(key, "redacted_by")) r->redacted_by = unpack_str(&u);
    else if (text_is(key, "shield")) {
      size_t parts = unpack_list(&u);
      if (parts == 2) r->red = unpack_bool(&u), r->shield = unpack_str(&u);
      else if (parts) u.bad = true;
    } else if (text_is(key, "utd")) for (size_t k = unpack_map(&u); k && !u.bad; k--) {
      AzaStr field = unpack_str(&u);
      if (text_is(field, "session_id")) r->session = unpack_str(&u);
      else if (text_is(field, "cause")) r->cause = unpack_str(&u);
      else unpack_skip(&u);
    } else unpack_skip(&u);
  }
  return !u.bad && placed && r->raw.at;
}

// ---- a room

static const char *const STORED[] = {"Joined", "Invited", "Left", "Knocked", "Banned", NULL};

static void pack_stored(AzaBuf *b, const char *json) {  // what's kept as JSON
  AzaArena arena = {0};
  pack_json(b, aza_json_read(&arena, aza_str(json), NULL));
  aza_arena_free(&arena);
}

void room_pack(AzaBuf *b, const Room *r) {
  pack_map(b, 19);
#define FIELD(name) pack_str(b, S(name))
  FIELD("id"), pack_str(b, text_or(r->id, S("")));
  FIELD("membership"), pack_str(b, aza_str(STORED[r->membership]));
  FIELD("server_name"), pack_str(b, r->server_name);
  FIELD("server_avatar"), pack_str(b, r->server_picture);
  FIELD("heroes"), pack_list(b, r->heroes.count);
  for (size_t i = 0; i < r->heroes.count; i++) {
    const Hero *h = &r->heroes.items[i];
    pack_map(b, 3), FIELD("user_id"), pack_str(b, h->user), FIELD("displayname"), pack_str(b, h->name), FIELD("avatar_url"), pack_str(b, h->picture);
  }
  FIELD("is_dm"), pack_bool(b, r->dm);
  FIELD("joined_count"), pack_uint(b, r->joined);
  FIELD("invited_count"), pack_uint(b, r->invited);
  FIELD("bump_stamp"), pack_uint(b, r->bump);
  FIELD("notification_count"), pack_uint(b, r->notifications);
  FIELD("highlight_count"), pack_uint(b, r->highlights);
  FIELD("state"), pack_map(b, r->state.count);
  MAP_EACH(kind, &r->state) {
    const Map *keys = kind->value;
    pack_str(b, kind->key), pack_map(b, keys->count);
    MAP_EACH(e, keys) pack_str(b, e->key), pack_str(b, aza_str(e->value));
  }
  FIELD("stripped"), pack_list(b, r->stripped.count);
  for (size_t i = 0; i < r->stripped.count; i++) pack_str(b, r->stripped.items[i]);
  FIELD("account_data"), pack_map(b, r->account.count);
  MAP_EACH(e, &r->account) pack_str(b, e->key), pack_stored(b, e->value);
  FIELD("receipts"), pack_map(b, r->receipts.count);
  MAP_EACH(e, &r->receipts) {
    const Receipt *c = e->value;
    pack_str(b, e->key), pack_map(b, 3), FIELD("event_id"), pack_str(b, c->event), FIELD("ts"), pack_uint(b, c->ts), FIELD("thread"), pack_str(b, c->thread);
  }
  FIELD("chunks"), pack_list(b, r->chunks.count);
  for (size_t i = 0; i < r->chunks.count; i++) {
    const Chunk *c = &r->chunks.items[i];
    pack_map(b, 4), FIELD("id"), pack_int(b, c->id), FIELD("lo"), pack_int(b, c->lo), FIELD("hi"), pack_int(b, c->hi), FIELD("back"), pack_str(b, c->back);
  }
  FIELD("members_synced"), pack_bool(b, r->members_known);
  FIELD("summary");
  if (r->summary) pack_stored(b, r->summary); else pack_nothing(b);
  FIELD("activity"), pack_uint(b, r->activity);
#undef FIELD
}

static AzaStr keep(AzaStr s) { return (AzaStr){aza_text(s), s.length}; }

static char *keep_json(Unpack *u) {
  AzaArena arena = {0};
  AzaBuf b = {0};
  aza_json_put_sorted(&(AzaJsonOut){.buf = &b}, unpack_json(u, &arena));
  char *s = aza_text(aza_all(&b));
  aza_free(&b), aza_arena_free(&arena);
  return s;
}

static void replace(Map *m, AzaStr key, void *value) {
  void *was = map_get(m, key);
  map_put(m, key, value);
  free(was);
}

bool room_unpack(AzaStr bytes, Room *r) {
  Unpack u = {.rest = bytes};
  bool member = false;
  for (size_t n = unpack_map(&u); n && !u.bad; n--) {
    AzaStr key = unpack_str(&u);
    if (text_is(key, "id")) r->id = keep(unpack_str(&u));
    else if (text_is(key, "membership")) {
      AzaStr is = unpack_str(&u);
      for (int i = 0; STORED[i]; i++) if (text_is(is, STORED[i])) r->membership = (Membership)i, member = true;
    } else if (text_is(key, "server_name")) r->server_name = keep(unpack_str(&u));
    else if (text_is(key, "server_avatar")) r->server_picture = keep(unpack_str(&u));
    else if (text_is(key, "heroes")) for (size_t k = unpack_list(&u); k && !u.bad; k--) {
      Hero h = {0};
      for (size_t f = unpack_map(&u); f && !u.bad; f--) {
        AzaStr field = unpack_str(&u);
        AzaStr *to = text_is(field, "user_id") ? &h.user : text_is(field, "displayname") ? &h.name : text_is(field, "avatar_url") ? &h.picture : NULL;
        if (to) *to = unpack_str(&u); else unpack_skip(&u);
      }
      AZA_PUSH(&r->heroes, ((Hero){keep(h.user), keep(h.name), keep(h.picture)}));
    } else if (text_is(key, "is_dm")) r->dm = unpack_bool(&u);
    else if (text_is(key, "joined_count")) r->joined = unpack_uint(&u);
    else if (text_is(key, "invited_count")) r->invited = unpack_uint(&u);
    else if (text_is(key, "bump_stamp")) r->bump = unpack_uint(&u);
    else if (text_is(key, "notification_count")) r->notifications = unpack_uint(&u);
    else if (text_is(key, "highlight_count")) r->highlights = unpack_uint(&u);
    else if (text_is(key, "activity")) r->activity = unpack_uint(&u);
    else if (text_is(key, "members_synced")) r->members_known = unpack_bool(&u);
    else if (text_is(key, "state")) for (size_t k = unpack_map(&u); k && !u.bad; k--) {
      AzaStr kind = unpack_str(&u);
      Map *keys = map_get(&r->state, kind);
      if (!keys) map_put(&r->state, kind, keys = AZA_NEW(Map));
      for (size_t f = unpack_map(&u); f && !u.bad; f--) {
        AzaStr one = unpack_str(&u), json = unpack_str(&u);
        if (json.at) replace(keys, one, aza_text(json));
      }
    } else if (text_is(key, "stripped")) for (size_t k = unpack_list(&u); k && !u.bad; k--) {
      AzaStr s = unpack_str(&u);
      if (s.at) AZA_PUSH(&r->stripped, keep(s));
    } else if (text_is(key, "account_data")) for (size_t k = unpack_map(&u); k && !u.bad; k--) {
      AzaStr kind = unpack_str(&u);
      replace(&r->account, kind, keep_json(&u));
    } else if (text_is(key, "receipts")) for (size_t k = unpack_map(&u); k && !u.bad; k--) {
      AzaStr user = unpack_str(&u), event = AZA_NONE, thread = AZA_NONE;
      Receipt *c = AZA_NEW(Receipt);
      for (size_t f = unpack_map(&u); f && !u.bad; f--) {
        AzaStr field = unpack_str(&u);
        if (text_is(field, "event_id")) event = unpack_str(&u);
        else if (text_is(field, "ts")) c->ts = unpack_uint(&u);
        else if (text_is(field, "thread")) thread = unpack_str(&u);
        else unpack_skip(&u);
      }
      if (map_has(&r->receipts, user)) { free(c); continue; }
      c->event = keep(text_or(event, S(""))), c->thread = keep(thread);
      map_put(&r->receipts, user, c);
    } else if (text_is(key, "chunks")) for (size_t k = unpack_list(&u); k && !u.bad; k--) {
      Chunk c = {0};
      for (size_t f = unpack_map(&u); f && !u.bad; f--) {
        AzaStr field = unpack_str(&u);
        int64_t *to = text_is(field, "id") ? &c.id : text_is(field, "lo") ? &c.lo : text_is(field, "hi") ? &c.hi : NULL;
        if (to) *to = unpack_int(&u);
        else if (text_is(field, "back")) c.back = unpack_str(&u);
        else unpack_skip(&u);
      }
      c.back = keep(c.back);
      AZA_PUSH(&r->chunks, c);
    } else if (text_is(key, "summary")) {
      if (!unpack_nothing(&u)) free(r->summary), r->summary = keep_json(&u);
    } else unpack_skip(&u);
  }
  return !u.bad && member && r->id.at;
}
