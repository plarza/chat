#include "room.h"

#include <stdlib.h>

const char *const MEMBERSHIPS[] = {"joined", "invited", "left", "knocked", "banned", NULL};

Membership membership_from(AzaStr s) {
  return text_is(s, "invite") ? INVITED : text_is(s, "leave") ? LEFT : text_is(s, "knock") ? KNOCKED : text_is(s, "ban") ? BANNED : JOINED;
}

static void free_names(Names *n) { map_free(&n->by_user, NULL), aza_arena_free(&n->arena); }
static void free_kind(void *of) { map_free(of, free), free(of); }

void room_free(Room *r) {
  free((char *)r->id.at), free((char *)r->server_name.at), free((char *)r->server_picture.at);
  for (size_t i = 0; i < r->heroes.count; i++)
    free((char *)r->heroes.items[i].user.at), free((char *)r->heroes.items[i].name.at), free((char *)r->heroes.items[i].picture.at);
  for (size_t i = 0; i < r->stripped.count; i++) free((char *)r->stripped.items[i].at);
  free(r->heroes.items), free(r->stripped.items);
  map_free(&r->state, free_kind), map_free(&r->account, free);
  MAP_EACH(e, &r->receipts) { Receipt *c = e->value; free((char *)c->event.at), free((char *)c->thread.at); }
  map_free(&r->receipts, free);
  for (size_t i = 0; i < r->chunks.count; i++) free((char *)r->chunks.items[i].back.at);
  free(r->chunks.items), free(r->summary);
  free_names(&r->names);
  *r = (Room){0};
}

// ---- state

bool room_set_state(Room *r, AzaStr kind, AzaStr key, AzaStr json) {
  Map *keys = map_get(&r->state, kind);
  if (!keys) map_put(&r->state, kind, keys = AZA_NEW(Map));
  char *was = map_get(keys, key);
  if (was && aza_same(aza_str(was), json)) return false;
  map_put(keys, key, aza_text(json));
  free(was);
  r->state_version++;
  if (text_is(kind, "m.room.member")) r->members_version++;
  return true;
}

const AzaJson *room_state_event(const Room *r, AzaArena *arena, const char *kind, AzaStr key) {
  const Map *keys = map_get(&r->state, aza_str(kind));
  const char *json = keys ? map_get(keys, key) : NULL;
  return json ? aza_json_read(arena, aza_str(json), NULL) : NULL;
}

static const AzaJson NOTHING = {0};

const AzaJson *room_state(const Room *r, AzaArena *arena, const char *kind, AzaStr key) {
  const AzaJson *e = room_state_event(r, arena, kind, key), *c = aza_json_get(e, "content");
  return e && !c ? &NOTHING : c;  // it's there, though it says nothing
}

static const AzaJson *stripped_event(const Room *r, AzaArena *arena, const char *kind, AzaStr key) {
  for (size_t i = 0; i < r->stripped.count; i++) {
    const AzaJson *e = aza_json_read(arena, r->stripped.items[i], NULL);
    if (text_is(str_at(e, "type"), kind) && aza_same(str_at(e, "state_key"), key)) return e;
  }
  return NULL;
}
const AzaJson *room_stripped(const Room *r, AzaArena *arena, const char *kind, AzaStr key) {
  return aza_json_get(stripped_event(r, arena, kind, key), "content");
}

const AzaJson *room_any(const Room *r, AzaArena *arena, const char *kind, AzaStr key) {
  const AzaJson *c = room_state(r, arena, kind, key);
  return c ? c : room_stripped(r, arena, kind, key);
}

AzaStr room_text(const Room *r, AzaArena *arena, const char *kind, const char *field) { return str_at(room_any(r, arena, kind, S("")), field); }
bool room_encrypted(const Room *r) {
  AzaArena arena = {0};
  bool is = room_state(r, &arena, "m.room.encryption", S(""));
  aza_arena_free(&arena);
  return is;
}

bool room_space(Room *r) {
  if (r->space_version == r->state_version + 1) return r->space;
  AzaArena arena = {0};
  r->space = text_is(room_text(r, &arena, "m.room.create", "type"), "m.space");
  r->space_version = r->state_version + 1;
  aza_arena_free(&arena);
  return r->space;
}

// ---- people

const Names *room_names(Room *r) {
  if (r->names_version == r->members_version + 1) return &r->names;
  free_names(&r->names);
  r->names = (Names){0}, r->names_version = r->members_version + 1;
  Map counts = {0};
  const Map *members = map_get(&r->state, S("m.room.member"));
  if (members) MAP_EACH(e, members) {
    AzaArena one = {0};
    AzaArena *arena = &r->names.arena;
    const AzaJson *event = aza_json_read(&one, aza_str(e->value), NULL), *c = aza_json_get(event, "content");
    if (event) {
      Named *n = AZA_PUT(arena, Named);
      n->name = aza_put_str(arena, text_or(member_name(c), user_short(e->key)));
      n->picture = aza_put_str(arena, str_at(c, "avatar_url"));
      n->membership = aza_put_str(arena, text_or(str_at(c, "membership"), S("leave")));
      map_put(&r->names.by_user, e->key, n);
      if (text_is(n->membership, "join")) map_put(&counts, n->name, (void *)((uintptr_t)map_get(&counts, n->name) + 1));
    }
    aza_arena_free(&one);
  }
  MAP_EACH(e, &r->names.by_user) {
    Named *n = e->value;
    if ((uintptr_t)map_get(&counts, n->name) <= text_is(n->membership, "join")) continue;
    n->name = CAT(&r->names.arena, n->name, S(" ("), e->key, S(")"));
    n->twice = true;
  }
  map_free(&counts, NULL);
  return &r->names;
}

Named room_who(Room *r, AzaArena *arena, AzaStr user) {
  const Named *known = map_get(&room_names(r)->by_user, user);
  if (known) return *known;
  const AzaJson *m = room_stripped(r, arena, "m.room.member", user);
  return (Named){.name = text_or(member_name(m), user_short(user)), .picture = str_at(m, "avatar_url")};
}

static void sorted_keys(const Map *m, Texts *out) {
  if (m) MAP_EACH(e, m) AZA_PUSH(out, e->key);
  texts_sort(out);
}

void room_heroes(Room *r, AzaArena *arena, AzaStr me, Heroes *out) {
  for (size_t i = 0; i < r->heroes.count; i++) {
    Hero h = r->heroes.items[i];
    if (aza_same(h.user, me)) continue;
    bool known = map_has(&room_names(r)->by_user, h.user);
    Named n = room_who(r, arena, h.user);
    if (known || text_blank(h.name)) h.name = n.name;
    h.picture = text_or(h.picture, n.picture);
    AZA_PUSH(out, h);
  }
  if (out->count) return;
  Texts users = {0};
  sorted_keys(map_get(&r->state, S("m.room.member")), &users);
  for (size_t i = 0; i < users.count && out->count < 5; i++) {
    AzaStr user = users.items[i];
    const AzaJson *c = aza_same(user, me) ? NULL : room_state(r, arena, "m.room.member", user);
    AzaStr is = str_at(c, "membership");
    if (text_is(is, "join") || text_is(is, "invite")) AZA_PUSH(out, ((Hero){user, room_who(r, arena, user).name, str_at(c, "avatar_url")}));
  }
  free(users.items);
}

bool room_inviter(const Room *r, AzaArena *arena, AzaStr me, AzaStr *who, AzaStr *name) {
  *who = AZA_NONE;
  for (size_t i = 0; i < r->stripped.count && !who->at; i++) {
    const AzaJson *e = aza_json_read(arena, r->stripped.items[i], NULL);
    AzaStr key = str_at(e, "state_key");
    if (!text_is(str_at(e, "type"), "m.room.member") || !key.at || !aza_same(key, me)) continue;
    *who = str_at(e, "sender");
    if (!who->at) return false;
  }
  if (!who->at) return false;
  *name = text_or(member_name(room_stripped(r, arena, "m.room.member", *who)), user_short(*who));
  return true;
}

AzaStr room_name(Room *r, AzaArena *arena, AzaStr me) {
  AzaStr s = room_text(r, arena, "m.room.name", "name"), who;
  if (!text_blank(s)) return s;
  if (!text_blank(r->server_name)) return r->server_name;
  s = room_text(r, arena, "m.room.canonical_alias", "alias");
  if (s.at) return s;
  Heroes all = {0};
  room_heroes(r, arena, me, &all);
  AzaStr names[3] = {0};
  for (size_t i = 0; i < all.count && i < 3; i++) {
    names[i] = all.items[i].name;
    // Two of one name that the chat's members didn't tell apart: they aren't all here yet.
    bool twice = false;
    for (size_t k = 0; k < all.count; k++) twice |= !aza_same(all.items[k].user, all.items[i].user) && aza_same(all.items[k].name, names[i]);
    if (twice) names[i] = CAT(arena, names[i], S(" ("), all.items[i].user, S(")"));
  }
  size_t count = all.count;
  free(all.items);
  if (!count) return r->membership == INVITED && room_inviter(r, arena, me, &who, &s) ? s : S("Empty room");
  if (count == 1) return names[0];
  if (count == 2) return CAT(arena, names[0], S(" and "), names[1]);
  uint64_t others = r->joined ? r->joined - 1 : 0;
  if (others < count) others = count;
  others -= 2;
  if (others <= 1) return CAT(arena, names[0], S(", "), names[1], S(" and "), names[2]);
  return CAT(arena, names[0], S(", "), names[1], S(" and "), text_number(arena, others), S(" others"));
}

void room_callers(const Room *r, AzaArena *arena, Texts *out) {
  static const char *const kinds[] = {"org.matrix.msc3401.call.member", "m.call.member"};
  for (int k = 0; k < 2; k++) {
    Texts keys = {0};
    sorted_keys(map_get(&r->state, aza_str(kinds[k])), &keys);
    for (size_t i = 0; i < keys.count; i++) {
      const AzaJson *e = room_state_event(r, arena, kinds[k], keys.items[i]), *c = aza_json_get(e, "content"), *in = aza_json_get(c, "memberships");
      AzaStr who = str_at(e, "sender");
      bool live = aza_json_is(c, AZA_OBJECT) && c->count && (!in || (aza_json_is(in, AZA_LISTED) && in->count));
      // One whose app was cut off never said that it left: what it said last runs out.
      uint64_t from = 0, lasts = 0;
      if (live && json_uint(aza_json_get(c, "expires"), &lasts) && (json_uint(aza_json_get(c, "created_ts"), &from) || json_uint(aza_json_get(e, "origin_server_ts"), &from))) live = from + lasts > (uint64_t)aza_now_ms();
      if (live && who.at && !texts_have(out, who)) AZA_PUSH(out, who);
    }
    free(keys.items);
  }
}
