// Events, rooms and the rows made of them, against the Rust engine.
#include "made_up.h"

#include "../../.deps/protocol/c/base/snap.h"

static void make_event(Dice *d, AzaBuf *arg) { a_record(d, &(Out){.buf = arg}, (int64_t)roll(d) >> below(d, 64), an_id(d)); }
static void make_room(Dice *d, AzaBuf *arg) { a_room(d, &(Out){.buf = arg}); }
static void make_rows(Dice *d, AzaBuf *arg) {
  Out o = {.buf = arg};
  aza_json_open(&o);
  key(&o, "room"), a_room(d, &o);
  size_t cut = below(d, 9);
  key(&o, "events"), aza_json_open_list(&o);
  for (size_t i = 0; i < 8; i++) {
    if (i == cut) aza_json_close_list(&o), key(&o, "more"), aza_json_open_list(&o);
    char id[8];
    snprintf(id, sizeof id, "$%zu", i);
    a_record(d, &o, (int64_t)i, id);
  }
  aza_json_close_list(&o);
  if (cut >= 8) key(&o, "more"), raw(&o, "[]");
  aza_json_close(&o);
}

// ---- ours

static bool room_of(const AzaJson *arg, Room *r) {
  AzaBuf b = {0};
  pack_json(&b, arg);
  bool ok = room_unpack(aza_all(&b), r);
  aza_free(&b);
  return ok;
}

static void ours_event_pack(AzaBuf *out, const AzaJson *arg) {
  AzaBuf b = {0};
  Record r;
  if (record_of(arg, &b, &r)) record_pack(out, &r);
  aza_free(&b);
}

static void put_nothing_or(Out *o, const char *k, AzaStr s) { key(o, k), aza_json_put_str(o, s); }

static void ours_event(AzaBuf *out, const AzaJson *arg) {
  AzaBuf b = {0};
  Record r;
  const Event *e = record_of(arg, &b, &r) ? event_new(&r) : NULL;
  aza_free(&b);
  Out o = {.buf = out};
  if (!e) { aza_json_put_null(&o); return; }
  AzaArena arena = {0};
  Abouts about = {0};
  event_about(e, &arena, &about);
  aza_json_open(&o);
  key(&o, "about"), aza_json_open_list(&o);
  for (size_t i = 0; i < about.count; i++) aza_json_open_list(&o), aza_json_put_str(&o, about.items[i].id), aza_json_put_bool(&o, about.items[i].changes), aza_json_close_list(&o);
  aza_json_close_list(&o);
  key(&o, "content"), aza_json_put_sorted(&o, e->content);
  key(&o, "encrypted"), aza_json_put_bool(&o, e->encrypted);
  put_nothing_or(&o, "id", e->id), put_nothing_or(&o, "kind", e->kind);
  key(&o, "prev"), aza_json_put_sorted(&o, e->before);
  key(&o, "redacted"), aza_json_put_bool(&o, e->redacted);
  put_nothing_or(&o, "reply", event_replies(e)), put_nothing_or(&o, "sender", e->sender);
  key(&o, "shown"), aza_json_put_bool(&o, event_shown(e));
  put_nothing_or(&o, "state_key", e->state_key), put_nothing_or(&o, "thread", event_thread(e));
  key(&o, "ts"), aza_json_put_uint(&o, e->ts);
  put_nothing_or(&o, "txn", event_txn(e));
  aza_json_close(&o);
  free(about.items);
  aza_arena_free(&arena);
  aza_snap_drop(e);
}

static void ours_room_pack(AzaBuf *out, const AzaJson *arg) {
  Room r = {0};
  if (room_of(arg, &r)) room_pack(out, &r);
  room_free(&r);
}

static void ours_room(AzaBuf *out, const AzaJson *arg) {
  Room r = {0};
  Out o = {.buf = out};
  AzaArena arena = {0};
  AzaStr me = S("@me:x"), who = AZA_NONE, name = AZA_NONE;
  if (!room_of(arg, &r)) { aza_json_put_null(&o); room_free(&r); return; }
  Texts callers = {0};
  room_callers(&r, &arena, &callers);
  Heroes heroes = {0};
  room_heroes(&r, &arena, me, &heroes);
  aza_json_open(&o);
  key(&o, "callers"), aza_json_open_list(&o);
  for (size_t i = 0; i < callers.count; i++) aza_json_put_str(&o, callers.items[i]);
  aza_json_close_list(&o);
  key(&o, "encrypted"), aza_json_put_bool(&o, room_encrypted(&r));
  key(&o, "heroes"), aza_json_open_list(&o);
  for (size_t i = 0; i < heroes.count; i++)
    aza_json_open_list(&o), aza_json_put_str(&o, heroes.items[i].user), aza_json_put_str(&o, heroes.items[i].name), aza_json_put_str(&o, heroes.items[i].picture), aza_json_close_list(&o);
  aza_json_close_list(&o);
  bool invited = room_inviter(&r, &arena, me, &who, &name);
  key(&o, "inviter");
  if (invited) aza_json_open_list(&o), aza_json_put_str(&o, who), aza_json_put_str(&o, name), aza_json_close_list(&o);
  else aza_json_put_null(&o);
  key(&o, "name"), aza_json_put_str(&o, room_name(&r, &arena, me));
  key(&o, "space"), aza_json_put_bool(&o, room_space(&r));
  aza_json_close(&o);
  free(callers.items), free(heroes.items);
  aza_arena_free(&arena), room_free(&r);
}

typedef struct { Room room; Events events, more; Map folds; } Chat;

static Named who_there(const Teller *t, AzaArena *arena, AzaStr user) { return room_who(&((Chat *)t->of)->room, arena, user); }
static bool call_there(const Teller *t, AzaArena *arena) {
  Texts callers = {0};
  room_callers(&((Chat *)t->of)->room, arena, &callers);
  free(callers.items);
  return callers.count;
}
static void quote_there(const Teller *t, AzaArena *arena, AzaStr id, Quote *out) {
  Chat *c = t->of;
  for (size_t i = c->events.count; i-- > 0;) if (aza_same(c->events.items[i]->id, id)) { quote_of(t, arena, c->events.items[i], map_get(&c->folds, id), out); return; }
  if (text_is(id, "$gone")) out->state = QUOTE_MISSING;
}

static void events_of(const AzaJson *list, Events *out) {
  AZA_EACH(e, list) {
    AzaBuf b = {0};
    Record r;
    const Event *one = record_of(e, &b, &r) ? event_new(&r) : NULL;
    if (one) AZA_PUSH(out, one);
    aza_free(&b);
  }
}

static void ours_rows(AzaBuf *out, const AzaJson *arg) {
  Chat c = {0};
  AzaArena arena = {0};
  Map ignored = {0};
  map_put(&ignored, S("@c:y.org"), NULL);
  if (room_of(aza_json_get(arg, "room"), &c.room)) {
    events_of(aza_json_get(arg, "events"), &c.events), events_of(aza_json_get(arg, "more"), &c.more);
    folds_add(&c.folds, &c.events, &c.more);
    Teller t = {.me = S("@me:x"), .ignored = &ignored, .who = who_there, .quote = quote_there, .call = call_there, .of = &c};
    Cells all = {.columns = ROW_COLUMNS};
    Reader readers[] = {{S("@a:x"), 5}, {S("@b:x"), 4}};
    for (size_t i = 0; i < c.events.count; i++) {
      Message m;
      message_event(&t, &arena, c.events.items[i], map_get(&c.folds, c.events.items[i]->id), &m);
      m.readers = readers, m.reader_count = i % 3;
      const Row *row = message_row(&t, &arena, &m);
      cells_more(&all, row->cells);
      aza_snap_drop(row);
    }
    cells_out(out, &all);
    cells_free(&all);
  }
  for (size_t i = 0; i < c.events.count; i++) aza_snap_drop(c.events.items[i]);
  for (size_t i = 0; i < c.more.count; i++) aza_snap_drop(c.more.items[i]);
  free(c.events.items), free(c.more.items);
  map_free(&c.folds, folds_free), map_free(&ignored, NULL), room_free(&c.room), aza_arena_free(&arena);
}

// Which cells aren't the same.
static AzaStr cell(AzaStr r, size_t i, int *kind) {
  size_t n = (size_t)aza_le32(r.at) * aza_le32(r.at + 4), at = 24 + (n + 7) / 8 * 8 + i * 8;
  *kind = i < n ? r.at[24 + i] : -1;
  if (*kind < 3) return *kind < 1 ? AZA_NONE : (AzaStr){r.at + at, 8};
  return (AzaStr){r.at + aza_le32(r.at + (*kind == 3 ? 8 : 12)) + aza_le32(r.at + at), aza_le32(r.at + at + 4)};
}
static void show_rows(AzaStr theirs, AzaStr ours) {
  if (theirs.length < 24 || ours.length < 24) return;
  size_t n = (size_t)aza_le32(theirs.at) * aza_le32(theirs.at + 4);
  for (size_t i = 0; i < n; i++) {
    int a, b;
    AzaStr x = cell(theirs, i, &a), y = cell(ours, i, &b);
    if (a == b && aza_same(x, y)) continue;
    printf(" row %zu, column %zu: rust %d ", i / ROW_COLUMNS, i % ROW_COLUMNS, a), say_bytes(x, 0), printf(" | c %d ", b), say_bytes(y, 0), printf("\n");
  }
}

int main(int count, char **args) {
  size_t cases = count > 1 ? strtoull(args[1], NULL, 10) : 1 << 17;
  Match all[] = {
    {.name = "event_pack", .make = make_event, .ours = ours_event_pack}, {.name = "event", .make = make_event, .ours = ours_event},
    {.name = "room_pack", .make = make_room, .ours = ours_room_pack}, {.name = "room", .make = make_room, .ours = ours_room},
    {.name = "rows", .make = make_rows, .ours = ours_rows, .show = show_rows},
  };
  bool ok = true;
  for (size_t i = 0; i < sizeof all / sizeof *all; i++) all[i].cases = cases, ok = match(&all[i]) && ok;
  return !ok;
}
