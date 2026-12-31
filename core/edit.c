// Every change you make shows at once: made here first, as if the server had taken it already, then sent; put back as it was, and the error told, only
// if the server refuses. Sync later brings the server's own copy, which takes the place of the local one with the same thing.

#include <stdlib.h>

#include "../.deps/protocol/c/base/snap.h"
#include "engine.h"

bool set_state(Engine *e, AzaStr room, const char *kind, AzaStr key, AzaStr content, Problem *p) {
  AzaArena arena = {0};
  Chat *c = chat_change(e, room);
  if (!c) return problem(p, INVALID, "Unknown room %.*s", AZA_ARG(room));
  AzaStr type = aza_str(kind), local = json_of(&arena, "{\"content\":%r,\"event_id\":%s,\"origin_server_ts\":%u,\"sender\":%s,\"state_key\":%s,\"type\":%s}", content, S("$local"), (uint64_t)aza_now_ms(), e->me, key, type);
  const Map *keys = map_get(&c->rec.state, type);
  AzaStr was = aza_put_str(&arena, aza_str(keys ? map_get(keys, key) : NULL));
  room_set_state(&c->rec, type, key, local);
  chat_changed(e, room);
  bool good = ask(e, &arena, "PUT", net_path(&arena, "/_matrix/client/v3/rooms/%s/state/%s/%s", room, type, key), content, NULL, p);
  if (!good && !e->closed && (c = chat_change(e, room))) {
    Map *now = map_get(&c->rec.state, type);
    if (now && text_same(aza_str(map_get(now, key)), local)) {
      if (was.at) room_set_state(&c->rec, type, key, was);
      else free(map_take(now, key)), c->rec.state_version++, c->rec.members_version += text_is(type, "m.room.member");
      chat_changed(e, room);
    }
  }
  aza_arena_free(&arena);
  return good;
}

static AzaStr swap_data(Chat *c, AzaArena *arena, const char *kind, AzaStr json) {  // answers what was there
  char *was = map_get(&c->rec.account, aza_str(kind));
  AzaStr old = aza_put_str(arena, aza_str(was));
  if (json.at) map_put(&c->rec.account, aza_str(kind), aza_text(json));
  else map_take(&c->rec.account, aza_str(kind));
  free(was);
  return old;
}

// The first of the kinds is the one that counts; the rest are other apps' names for it.
bool set_room_data(Engine *e, AzaStr room, const char *const *kinds, AzaStr content, Problem *p) {
  AzaArena arena = {0};
  AzaStr was[4] = {0};
  Chat *c = chat_change(e, room);
  if (!c) return problem(p, INVALID, "Unknown room %.*s", AZA_ARG(room));
  for (int i = 0; kinds[i] && i < 4; i++) was[i] = swap_data(c, &arena, kinds[i], content);
  chat_changed(e, room);
  bool good = true;
  for (int i = 0; kinds[i] && i < 4; i++) {
    bool one = ask(e, &arena, "PUT", net_path(&arena, "/_matrix/client/v3/user/%s/rooms/%s/account_data/%s", e->me, room, aza_str(kinds[i])), content, NULL, i ? NULL : p);
    if (!i) good = one;
  }
  if (!good && !e->closed && (c = chat_change(e, room))) {
    for (int i = 0; kinds[i] && i < 4; i++) if (text_same(aza_str(map_get(&c->rec.account, aza_str(kinds[i]))), content)) swap_data(c, &arena, kinds[i], was[i]);
    chat_changed(e, room);
  }
  aza_arena_free(&arena);
  return good;
}

bool set_tags(Engine *e, AzaStr room, const char *add, const char *const *drop, Problem *p) {
  AzaArena arena = {0};
  Chat *c = chat_change(e, room);
  if (!c) return problem(p, INVALID, "Unknown room %.*s", AZA_ARG(room));
  const char *had = map_get(&c->rec.account, S("m.tag"));
  const AzaJson *all = had ? aza_json_read(&arena, aza_str(had), NULL) : NULL, *tags = aza_json_get(all, "tags"), *one = aza_json_read(&arena, S("{\"order\":0.5}"), NULL);
  AzaBuf b = {0};
  AzaJsonOut o = {.buf = &b};
  aza_json_open(&o);
  if (add) aza_json_key(&o, add), aza_json_put(&o, one);
  if (aza_json_is(tags, AZA_OBJECT)) AZA_EACH(t, tags) if (!(add && text_is(t->key, add)) && !text_any(t->key, drop)) aza_json_key_str(&o, t->key), aza_json_put(&o, t);
  aza_json_close(&o);
  AzaStr now = json_text(&arena, json_with(&arena, all, "tags", aza_json_read(&arena, aza_all(&b), NULL))), was = swap_data(c, &arena, "m.tag", now);
  aza_free(&b);
  chat_changed(e, room);
  bool good = !add || ask(e, &arena, "PUT", net_path(&arena, "/_matrix/client/v3/user/%s/rooms/%s/tags/%s", e->me, room, aza_str(add)), S("{\"order\":0.5}"), NULL, p);
  for (; *drop; drop++) {
    // That a tag wasn't there is no failure where another is set.
    bool gone = ask(e, &arena, "DELETE", net_path(&arena, "/_matrix/client/v3/user/%s/rooms/%s/tags/%s", e->me, room, aza_str(*drop)), AZA_NONE, NULL, add ? NULL : p);
    if (!add) good = good && gone;
  }
  if (!good && !e->closed && (c = chat_change(e, room)) && text_same(aza_str(map_get(&c->rec.account, S("m.tag"))), now)) swap_data(c, &arena, "m.tag", was), chat_changed(e, room);
  aza_arena_free(&arena);
  return good;
}

void redacted_there(Engine *e, AzaStr room, AzaStr target, AzaStr by) {
  Chat *c = chat_of(e, room);
  const Event *it = chat_find(c, target);
  if (!it || it->redacted) return;
  Record rec = it->rec;
  rec.redacted_by = by, rec.clear = AZA_NONE;
  it = aza_snap_hold(it);  // what it's made of is its own
  chat_replace(c, &rec, true);
  aza_snap_drop(it);
}

// A message deleted, a reaction taken back.
bool redact(Engine *e, AzaStr room, AzaStr id, AzaStr reason, Problem *p) {
  AzaArena arena = {0};
  const Event *was = chat_find(chat_of(e, room), id);  // as it was, to put back: what it said goes with the redaction
  if (was) aza_snap_hold(was);
  map_put(&e->taken_back, id, NULL);
  // One the server took but sync hasn't brought: its echo goes now.
  for (size_t i = e->sends.count; i-- > 0;) {
    const Echo *one = e->sends.items[i];
    if (aza_same(one->room, room) && one->state == ECHO_SENT && aza_same(one->event, id)) send_drop(e, i);
  }
  redacted_there(e, room, id, S("local"));
  chat_changed(e, room);
  uint8_t random[12];
  aza_random(random, sizeof random);
  AzaBuf txn = {0};
  aza_add_byte(&txn, 'r'), aza_add_hex(&txn, aza_bytes(random, sizeof random));
  bool good = ask(e, &arena, "PUT", net_path(&arena, "/_matrix/client/v3/rooms/%s/redact/%s/%s", room, id, aza_all(&txn)), reason.at ? json_of(&arena, "{\"reason\":%s}", reason) : S("{}"), NULL, p);
  aza_free(&txn);
  if (!good && !e->closed) {
    map_take(&e->taken_back, id);
    Chat *c = chat_of(e, room);
    const Event *now = chat_find(c, id);
    if (was && now && text_is(now->rec.redacted_by, "local")) chat_replace(c, &was->rec, true);
    chat_changed(e, room);
  }
  if (good) engine_save(e, NULL, false, NULL);
  if (was) aza_snap_drop(was);
  aza_arena_free(&arena);
  return good;
}
