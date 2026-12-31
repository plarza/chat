// Requests about rooms: joining, leaving, making and tagging them; who's in them, their spaces, and what you've read.

#include <stdlib.h>

#include "../.deps/protocol/c/base/snap.h"
#include "ops.h"

static AzaStr server_of(AzaStr id) { aza_split(&id, S(":")); return text_or(id, S("")); }

// ---- coming and going

// Who asked for a chat of two, if that's what the invitation is: it says so in my own membership.
static AzaStr asked_to_talk(Op *o, AzaStr room) {
  const Chat *c = chat_of(o->e, room);
  if (!c) return AZA_NONE;
  const AzaJson *mine = NULL;
  for (size_t i = 0; i < c->rec.stripped.count && !mine; i++) {
    const AzaJson *s = aza_json_read(o->arena, c->rec.stripped.items[i], NULL);
    if (text_is(str_at(s, "type"), "m.room.member") && text_same(str_at(s, "state_key"), o->e->me)) mine = s;
  }
  if (!mine) mine = room_state_event(&c->rec, o->arena, "m.room.member", o->e->me);
  return aza_json_true(aza_json_get(aza_json_get(mine, "content"), "is_direct")) ? aza_put_str(o->arena, str_at(mine, "sender")) : AZA_NONE;
}

typedef struct { AzaStr user, room; } Direct;
static const AzaJson *edit_direct(AzaArena *arena, const AzaJson *now, void *of) {
  const Direct *d = of;
  const AzaJson *rooms = aza_json_is(now, AZA_OBJECT) ? aza_json_get(now, d->user.at) : NULL;
  AzaBuf b = {0};
  AzaJsonOut o = {.buf = &b};
  bool there = false;
  aza_json_open_list(&o);
  if (aza_json_is(rooms, AZA_LISTED)) AZA_EACH(r, rooms) aza_json_put(&o, r), there |= text_same(aza_json_str(r), d->room);
  if (!there) aza_json_put_str(&o, d->room);
  aza_json_close_list(&o);
  const AzaJson *out = json_with(arena, aza_json_is(now, AZA_OBJECT) ? now : NULL, d->user.at, aza_json_read(arena, aza_put_str(arena, aza_all(&b)), NULL));
  aza_free(&b);
  return out;
}
// It's a chat of two with them, for every app of mine.
static bool add_direct(Op *o, AzaStr user, AzaStr room, Problem *p) { return account_edit(o->e, "m.direct", edit_direct, &(Direct){user, room}, p); }

static bool here(Engine *e, AzaStr room) { const Chat *c = chat_of(e, room); return c && c->rec.membership == JOINED && c->rec.state.count; }
static void arrive(Op *o, AzaStr room, uint32_t ms) {
  sync_wake(o->e);
  UNTIL(o->e, ms, here(o->e, room));
}

static bool join(Op *o) {
  NEED(target, "idOrAlias");
  AzaStr path = net_path(o->arena, "/_matrix/client/v3/join/%s", target);
  const AzaJson *via = aza_json_get(o->a, "via"), *v;
  bool first = true;
  if (aza_json_is(via, AZA_LISTED)) AZA_EACH(s, via) if (aza_json_str(s).at) path = CAT(o->arena, path, first ? S("?via=") : S("&via="), net_path(o->arena, "%s", s->text)), first = false;
  AzaStr with = asked_to_talk(o, target);
  if (!ask(o->e, o->arena, "POST", path, S("{}"), &v, o->p)) return false;
  AzaStr id = str_at(v, "room_id");
  if (!id.at) return problem(o->p, INVALID, "No room came back");
  chat_make(o->e, id, JOINED);
  if (with.at) add_direct(o, with, id, NULL);
  arrive(o, id, 5000);
  return say(o, id);
}

static bool leave(Op *o) {
  if (!send_json(o, "POST", net_path(o->arena, "/_matrix/client/v3/rooms/%s/leave", o->one), S("{}"))) return false;
  Chat *c = chat_change(o->e, o->one);
  if (c) c->rec.membership = LEFT;
  chat_changed(o->e, o->one);
  engine_save(o->e, NULL, false, NULL);
  return true;
}

static bool forget(Op *o) {
  if (!send_json(o, "POST", net_path(o->arena, "/_matrix/client/v3/rooms/%s/forget", o->one), S("{}"))) return false;
  Chat *c = map_take(&o->e->chats, o->one);
  if (c) chat_free(c);
  Batch *b = batch_new();
  batch_drop_room(b, o->one);
  bool good = engine_save(o->e, b, false, o->p);
  if (good) chat_changed(o->e, o->one);
  return good;
}

// ---- spaces

static bool can_send(Op *o, const Chat *c, const char *kind) {
  Power power = power_of(&c->rec, o->arena);
  bool can = power_can_send(&power, o->e->me, kind, true);
  power_free(&power);
  return can;
}
static bool has_child(Op *o, const Chat *space, AzaStr room) {
  const AzaJson *via = aza_json_get(room_state(&space->rec, o->arena, "m.space.child", room), "via");
  return aza_json_is(via, AZA_LISTED) && via->count;
}

static bool out_of(Op *o, AzaStr room, AzaStr space) {
  if (!set_state(o->e, space, "m.space.child", room, S("{}"), o->p)) return false;
  const Chat *c = chat_of(o->e, room);
  const AzaJson *parent = c ? room_state(&c->rec, o->arena, "m.space.parent", space) : NULL;
  if (aza_json_is(parent, AZA_OBJECT) && parent->count) ask(o->e, o->arena, "PUT", net_path(o->arena, "/_matrix/client/v3/rooms/%s/state/m.space.parent/%s", room, space), S("{}"), NULL, NULL);
  return true;
}

static bool into(Op *o, AzaStr room, AzaStr space, bool move, Problem *p) {
  if (move) {
    Texts parents = {0};
    MAP_EACH(k, &o->e->chats) {
      Chat *c = k->value;
      if (c->rec.membership == JOINED && !aza_same(k->key, space) && room_space(&c->rec) && has_child(o, c, room)) AZA_PUSH(&parents, aza_put_str(o->arena, k->key));
    }
    bool good = true;
    for (size_t i = 0; i < parents.count && good; i++) good = out_of(o, room, parents.items[i]);
    free(parents.items);
    if (!good) return false;
  }
  if (!set_state(o->e, space, "m.space.child", room, json_of(o->arena, "{\"via\":[%s]}", server_of(room)), p)) return false;
  // The room names the space back, where we may say so.
  const Chat *c = chat_of(o->e, room);
  if (c && can_send(o, c, "m.space.parent")) ask(o->e, o->arena, "PUT", net_path(o->arena, "/_matrix/client/v3/rooms/%s/state/m.space.parent/%s", room, space), json_of(o->arena, "{\"via\":[%s]}", server_of(space)), NULL, NULL);
  return true;
}
static bool add_to_space(Op *o) { NEED(room, "roomId"); NEED(space, "spaceId"); return into(o, room, space, on(o, "move"), o->p); }
static bool remove_from_space(Op *o) { NEED(room, "roomId"); NEED(space, "spaceId"); return out_of(o, room, space); }

static bool editable_spaces(Op *o) {
  AzaBuf b = {0};
  AzaJsonOut j = {.buf = &b};
  aza_json_open_list(&j);
  MAP_EACH(k, &o->e->chats) {
    Chat *c = k->value;
    if (c->rec.membership == JOINED && room_space(&c->rec) && can_send(o, c, "m.space.child")) aza_json_put_str(&j, k->key);
  }
  aza_json_close_list(&j);
  *o->out = aza_put_str(o->arena, aza_all(&b));
  aza_free(&b);
  return true;
}

bool hierarchy_rows(Op *o, Cells *rows) {
  AzaStr from = AZA_NONE;
  for (int page = 0; page < 8; page++) {
    AzaStr path = net_path(o->arena, "/_matrix/client/v1/rooms/%s/hierarchy?max_depth=1&limit=128", o->one);
    if (from.at) path = CAT(o->arena, path, S("&from="), net_path(o->arena, "%s", from));
    const AzaJson *v;
    if (!ask(o->e, o->arena, "GET", path, AZA_NONE, &v, o->p)) return false;
    const AzaJson *rooms = aza_json_get(v, "rooms");
    Map vias = {0};
    if (aza_json_is(rooms, AZA_LISTED)) AZA_EACH(r, rooms) {
      const AzaJson *kids = aza_json_get(r, "children_state");
      if (text_same(str_at(r, "room_id"), o->one) && aza_json_is(kids, AZA_LISTED)) AZA_EACH(k, kids) if (str_at(k, "state_key").at) map_put(&vias, str_at(k, "state_key"), (void *)aza_json_get(aza_json_get(k, "content"), "via"));
    }
    if (aza_json_is(rooms, AZA_LISTED)) AZA_EACH(r, rooms) {
      AzaStr id = str_at(r, "room_id");
      if (!id.at || aza_same(id, o->one)) continue;
      const Chat *c = chat_of(o->e, id);
      uint64_t members = 0;
      json_uint(aza_json_get(r, "num_joined_members"), &members);
      cells_text(rows, id), cells_text(rows, text_or(str_at(r, "name"), text_or(str_at(r, "canonical_alias"), id))), cells_text(rows, str_at(r, "avatar_url")), cells_text(rows, str_at(r, "topic"));
      cells_int(rows, text_is(str_at(r, "room_type"), "m.space")), cells_int(rows, (int64_t)members), cells_int(rows, c && c->rec.membership == JOINED);
      Texts via = {0};
      const AzaJson *list = map_get(&vias, id);
      if (aza_json_is(list, AZA_LISTED)) AZA_EACH(s, list) if (aza_json_str(s).at) AZA_PUSH(&via, s->text);
      cells_text(rows, texts_joined(o->arena, &via));
      free(via.items);
    }
    map_free(&vias, NULL);
    if (!(from = str_at(v, "next_batch")).at) break;
  }
  return true;
}

// ---- making one

static bool create(Op *o) {
  bool public = on(o, "isPublic"), dm = on(o, "isDm"), space = on(o, "isSpace");
  AzaStr in = maybe(o, "spaceId"), first = AZA_NONE;
  AzaBuf b = {0};
  AzaJsonOut j = {.buf = &b};
  aza_json_open(&j);
  aza_json_key(&j, "preset"), aza_json_put_text(&j, public ? "public_chat" : dm ? "trusted_private_chat" : "private_chat"), aza_json_key(&j, "visibility"), aza_json_put_text(&j, public ? "public" : "private");
  aza_json_key(&j, "invite"), aza_json_open_list(&j);
  const AzaJson *invite = aza_json_get(o->a, "invite");
  if (aza_json_is(invite, AZA_LISTED)) AZA_EACH(u, invite) if (aza_json_str(u).at) aza_json_put_str(&j, u->text), first = text_or(first, u->text);
  aza_json_close_list(&j), aza_json_key(&j, "is_direct"), aza_json_put_bool(&j, dm);
  if (maybe(o, "name").at) aza_json_key(&j, "name"), aza_json_put_str(&j, maybe(o, "name"));
  if (maybe(o, "topic").at) aza_json_key(&j, "topic"), aza_json_put_str(&j, maybe(o, "topic"));
  aza_json_key(&j, "initial_state"), aza_json_open_list(&j);
  if (on(o, "encrypted") && !space) aza_json_put_raw(&j, S("{\"content\":{\"algorithm\":\"m.megolm.v1.aes-sha2\"},\"state_key\":\"\",\"type\":\"m.room.encryption\"}"));
  if (in.at) aza_json_put_raw(&j, json_of(o->arena, "{\"content\":{\"canonical\":true,\"via\":[%s]},\"state_key\":%s,\"type\":\"m.space.parent\"}", server_of(in), in));
  aza_json_close_list(&j);
  if (space) aza_json_key(&j, "creation_content"), aza_json_put_raw(&j, S("{\"type\":\"m.space\"}")), aza_json_key(&j, "power_level_content_override"), aza_json_put_raw(&j, S("{\"events_default\":100,\"invite\":0}"));
  aza_json_close(&j);
  AzaStr body = aza_put_str(o->arena, aza_all(&b));
  aza_free(&b);
  const AzaJson *v;
  if (!ask(o->e, o->arena, "POST", S("/_matrix/client/v3/createRoom"), body, &v, o->p)) return false;
  AzaStr id = str_at(v, "room_id");
  if (!id.at) return problem(o->p, INVALID, "No room came back");
  chat_make(o->e, id, JOINED);
  if (dm && first.at && !add_direct(o, first, id, o->p)) return false;
  if (in.at) into(o, id, in, false, NULL);
  arrive(o, id, 10000);
  return say(o, id);
}

static bool dm_room(Op *o) {
  const Chat *best = NULL;
  MAP_EACH(k, &derived_of(o->e)->direct) {
    const Chat *c = aza_same(aza_str(k->value), o->one) ? chat_of(o->e, k->key) : NULL;
    if (c && (c->rec.membership == JOINED || c->rec.membership == INVITED) && (!best || c->rec.activity >= best->rec.activity)) best = c;
  }
  return say(o, best ? best->rec.id : AZA_NONE);
}

static bool is_bridged(Op *o) {
  const Chat *c = chat_of(o->e, o->one);
  *o->out = c && (map_has(&c->rec.state, S("m.bridge")) || map_has(&c->rec.state, S("uk.half-shot.bridge"))) ? S("true") : S("false");
  return true;
}

// ---- what you've read

static const char *const MARKS[] = {"m.marked_unread", "com.famedly.marked_unread", NULL};
static bool mark_unread(Op *o, AzaStr room, bool unread) { return set_room_data(o->e, room, MARKS, unread ? S("{\"unread\":true}") : S("{\"unread\":false}"), o->p); }
static bool set_marked(Op *o) { NEED(room, "roomId"); return mark_unread(o, room, on(o, "unread")); }

static void put_receipt(Room *r, AzaStr user, AzaStr event, uint64_t ts) {
  Receipt *old = map_get(&r->receipts, user);
  if (!old) map_put(&r->receipts, user, old = AZA_NEW(Receipt));
  free((char *)old->event.at), free((char *)old->thread.at);
  *old = (Receipt){.event = {aza_text(event), event.length}, .ts = ts};
}
static bool receipt_is(Engine *e, AzaStr room, AzaStr event, uint64_t ts) {
  const Chat *c = chat_of(e, room);
  const Receipt *r = c ? map_get(&c->rec.receipts, e->me) : NULL;
  return r && r->ts == ts && aza_same(r->event, event);
}

static bool mark_read(Op *o) {
  NEED(room, "roomId");
  Engine *e = o->e;
  AzaStr thread = maybe(o, "threadRoot");
  if (!chat_load(e, room, o->p)) return false;
  AzaStr newest = aza_put_str(o->arena, newest_event(e, room, thread));
  chat_let_go(e, room);
  if (!newest.at) return true;
  AzaStr url = net_path(o->arena, "/_matrix/client/v3/rooms/%s/receipt/%s/%s", room, privately(e, "readReceipts") ? S("m.read.private") : S("m.read"), newest);
  if (thread.at) return send_json(o, "POST", url, json_of(o->arena, "{\"thread_id\":%s}", thread));

  // A receipt shows at once. One the server refuses must never move the mark back over a later one.
  Chat *c = chat_change(e, room);
  if (!c) return true;
  Room *r = &c->rec;
  const Receipt *old = map_get(&r->receipts, e->me);
  bool same = old && aza_same(old->event, newest), marked = false;
  AzaStr was = old ? aza_put_str(o->arena, old->event) : AZA_NONE, marker = AZA_NONE;
  uint64_t was_ts = old ? old->ts : 0, ts = same ? old->ts : (uint64_t)aza_now_ms(), counts[2] = {r->notifications, r->highlights};
  const char *fully = map_get(&r->account, S("m.fully_read"));
  if (fully) marker = str_at(aza_json_read(o->arena, aza_put_str(o->arena, aza_str(fully)), NULL), "event_id");
  for (int i = 0; MARKS[i]; i++) {
    const char *mark = map_get(&r->account, aza_str(MARKS[i]));
    marked |= mark && aza_json_true(aza_json_get(aza_json_read(o->arena, aza_str(mark), NULL), "unread"));
  }
  if (!same) put_receipt(r, e->me, newest, ts);
  r->notifications = r->highlights = 0;
  chat_changed(e, room);
  if (!same && !send_json(o, "POST", url, S("{}"))) {
    if (receipt_is(e, room, newest, ts) && (c = chat_change(e, room))) {
      if (was.at) put_receipt(&c->rec, e->me, was, was_ts);
      else {
        Receipt *mine = map_take(&c->rec.receipts, e->me);
        if (mine) free((char *)mine->event.at), free((char *)mine->thread.at), free(mine);
      }
      if (c->rec.notifications < counts[0]) c->rec.notifications = counts[0];
      if (c->rec.highlights < counts[1]) c->rec.highlights = counts[1];
      chat_changed(e, room);
    }
    return false;
  }
  if (!receipt_is(e, room, newest, ts)) return true;
  if (on(o, "fully") && !(marker.at && aza_same(marker, newest))) {
    if (!send_json(o, "POST", net_path(o->arena, "/_matrix/client/v3/rooms/%s/read_markers", room), json_of(o->arena, "{\"m.fully_read\":%s}", newest))) return false;
    if (receipt_is(e, room, newest, ts) && (c = chat_change(e, room))) {
      void *before = map_get(&c->rec.account, S("m.fully_read"));
      map_put(&c->rec.account, S("m.fully_read"), aza_text(json_of(o->arena, "{\"event_id\":%s}", newest)));
      free(before);
      chat_changed(e, room);
    }
  }
  if (marked && !mark_unread(o, room, false)) return false;
  engine_save(e, NULL, false, NULL);
  return true;
}

// ---- its settings

static bool tag(Op *o) {
  NEED(room, "roomId");
  bool favourite = text_is(o->name, "setFavourite");
  static const char *const tags[] = {"m.lowpriority", "m.favourite"};
  if (on(o, favourite ? "favourite" : "lowPriority")) return set_tags(o->e, room, tags[favourite], (const char *const[]){tags[!favourite], NULL}, o->p);
  return set_tags(o->e, room, NULL, (const char *const[]){tags[favourite], NULL}, o->p);
}
static bool set_mode(Op *o) { NEED(room, "roomId"); NEED(mode, "mode"); return room_mode(o, room, mode); }
static bool set_name(Op *o) { NEED(room, "roomId"); NEED(name, "name"); return set_state(o->e, room, "m.room.name", S(""), json_of(o->arena, "{\"name\":%s}", name), o->p); }
static bool set_topic(Op *o) { NEED(room, "roomId"); NEED(topic, "topic"); return set_state(o->e, room, "m.room.topic", S(""), json_of(o->arena, "{\"topic\":%s}", topic), o->p); }
static bool to_member(Op *o) {
  NEED(user, "userId");
  NEED(room, "roomId");
  AzaStr reason = maybe(o, "reason");
  return send_json(o, "POST", CAT(o->arena, net_path(o->arena, "/_matrix/client/v3/rooms/%s/", room), o->name), reason.at ? json_of(o->arena, "{\"reason\":%s,\"user_id\":%s}", reason, user) : json_of(o->arena, "{\"user_id\":%s}", user));
}

static bool permissions(Op *o) {
  const Chat *c = chat_of(o->e, o->one);
  if (!c) return true;
  Power w = power_of(&c->rec, o->arena);
  AzaStr me = o->e->me;
  *o->out = json_of(o->arena, "{\"canBan\":%b,\"canChangeName\":%b,\"canChangeTopic\":%b,\"canInvite\":%b,\"canKick\":%b,\"canPin\":%b,\"canRedactOther\":%b,\"canSend\":%b,\"canStartCall\":%b}", power_can(&w, me, "ban"),
                    power_can_send(&w, me, "m.room.name", true), power_can_send(&w, me, "m.room.topic", true), power_can(&w, me, "invite"), power_can(&w, me, "kick"), power_can_send(&w, me, "m.room.pinned_events", true),
                    power_can(&w, me, "redact"), power_can_send(&w, me, "m.room.message", false), power_can_send(&w, me, "org.matrix.msc3401.call.member", true) || power_can_send(&w, me, "m.call.member", true));
  power_free(&w);
  return true;
}

static bool profile(Op *o) {
  const AzaJson *v;
  if (!ask(o->e, o->arena, "GET", net_path(o->arena, "/_matrix/client/v3/profile/%s", o->one), AZA_NONE, &v, o->p)) return false;
  *o->out = json_of(o->arena, "{\"avatarUrl\":%s,\"displayName\":%s,\"userId\":%s}", str_at(v, "avatar_url"), str_at(v, "displayname"), o->one);
  return true;
}

static bool permalink(Op *o) {
  NEED(room, "roomId");
  AzaStr event = maybe(o, "eventId"), server = server_of(room);
  const Chat *c = chat_of(o->e, room);
  AzaStr alias = c ? str_at(room_state(&c->rec, o->arena, "m.room.canonical_alias", S("")), "alias") : AZA_NONE;
  if (event.at) return say(o, net_path(o->arena, "https://matrix.to/#/%s/%s?via=%s", room, event, server));
  return say(o, alias.at ? net_path(o->arena, "https://matrix.to/#/%s", alias) : net_path(o->arena, "https://matrix.to/#/%s?via=%s", room, server));
}

const OpNamed OPS_ROOMS[] = {
  {"joinRoom", join}, {"leaveRoom", leave}, {"rejectInvite", leave}, {"forgetRoom", forget}, {"createRoom", create}, {"dmRoom", dm_room}, {"isBridged", is_bridged}, {"markRead", mark_read},
  {"setFavourite", tag}, {"setLowPriority", tag}, {"setMarkedUnread", set_marked}, {"setNotificationMode", set_mode}, {"setRoomName", set_name}, {"setRoomTopic", set_topic},
  {"invite", to_member}, {"kick", to_member}, {"ban", to_member}, {"permissions", permissions}, {"profile", profile}, {"addToSpace", add_to_space}, {"removeFromSpace", remove_from_space},
  {"editableSpaces", editable_spaces}, {"permalink", permalink}, {0},
};

// ---- lists

bool members_known(Engine *e, AzaStr room, Problem *p) {
  const Chat *c = chat_of(e, room);
  if (!c || c->rec.members_known) return true;
  // One fetch for everyone who asks meanwhile.
  AzaArena arena = {0};
  AzaStr key = CAT(&arena, S("members "), room);
  bool good = true;
  if (map_has(&e->fetching, key)) {
    UNTIL(e, 1 << 16, !map_has(&e->fetching, key));
    good = !engine_over(e, p) && (!(c = chat_of(e, room)) || c->rec.members_known || problem(p, NO_NETWORK, "The members couldn't be fetched"));
  } else {
    const AzaJson *v;
    map_put(&e->fetching, key, NULL);
    good = ask(e, &arena, "GET", net_path(&arena, "/_matrix/client/v3/rooms/%s/members?not_membership=leave", room), AZA_NONE, &v, p);
    Chat *now = good ? chat_change(e, room) : NULL;
    const AzaJson *all = aza_json_get(v, "chunk");
    if (now && aza_json_is(all, AZA_LISTED)) AZA_EACH(one, all) if (str_at(one, "state_key").at) room_set_state(&now->rec, S("m.room.member"), str_at(one, "state_key"), json_text(&arena, one));
    if (now) now->rec.members_known = true;
    map_take(&e->fetching, key), engine_news(e);
    good = good && engine_save(e, NULL, false, p);
  }
  aza_arena_free(&arena);
  return good;
}

bool members_rows(Op *o, Cells *rows) {
  if (!members_known(o->e, o->one, o->p)) return false;
  Chat *c = chat_of(o->e, o->one);
  if (!c) return true;
  Power power = power_of(&c->rec, o->arena);
  const Names *names = room_names(&c->rec);
  Texts all = {0};
  MAP_EACH(k, &names->by_user) if (!text_is(((Named *)k->value)->membership, "leave")) AZA_PUSH(&all, k->key);
  texts_sort(&all);
  for (size_t i = 0; i < all.count; i++) {
    const Named *n = map_get(&names->by_user, all.items[i]);
    int64_t level = power_user(&power, all.items[i]);
    if (level > 100) level = 100;
    cells_text(rows, all.items[i]), cells_text(rows, n->name), cells_text(rows, n->picture), cells_text(rows, n->membership), cells_int(rows, level);
    cells_text(rows, level >= 100 ? S("admin") : level >= 50 ? S("moderator") : S("user")), cells_int(rows, n->twice);
  }
  free(all.items), power_free(&power);
  return true;
}

bool users_rows(Op *o, Cells *rows) {
  NEED(term, "term");
  const AzaJson *v, *all;
  uint64_t limit = 32;
  json_uint(aza_json_get(o->a, "limit"), &limit);
  if (!ask(o->e, o->arena, "POST", S("/_matrix/client/v3/user_directory/search"), json_of(o->arena, "{\"limit\":%u,\"search_term\":%s}", limit, term), &v, o->p)) return false;
  if (aza_json_is(all = aza_json_get(v, "results"), AZA_LISTED)) AZA_EACH(u, all) if (str_at(u, "user_id").at) cells_text(rows, str_at(u, "user_id")), cells_text(rows, str_at(u, "display_name")), cells_text(rows, str_at(u, "avatar_url"));
  return true;
}

typedef struct { AzaStr name; Chat *c; } Past;
static int by_name(const void *x, const void *y) {
  const Past *a = x, *b = y;
  int d = aza_compare(a->name, b->name);
  return d ? d : aza_compare(a->c->rec.id, b->c->rec.id);
}
bool left_rows(Op *o, Cells *rows) {
  AZA_LIST(Past) all = {0};
  MAP_EACH(k, &o->e->chats) {
    Chat *c = k->value;
    if (c->rec.membership == LEFT || c->rec.membership == BANNED) AZA_PUSH(&all, ((Past){aza_put_str(o->arena, room_name(&c->rec, o->arena, o->e->me)), c}));
  }
  if (all.count) qsort(all.items, all.count, sizeof *all.items, by_name);
  for (size_t i = 0; i < all.count; i++) {
    Room *r = &all.items[i].c->rec;
    cells_text(rows, r->id), cells_text(rows, all.items[i].name), cells_text(rows, room_text(r, o->arena, "m.room.avatar", "url")), cells_int(rows, room_space(r)), cells_int(rows, r->membership == BANNED);
  }
  free(all.items);
  return true;
}

// A page of what was found, the newest first. The first page never waits for history: a search on screen asks for another step, which reads at most
// one missing page, so none goes on once it's closed. View 1 says whether there are more, and whether history is still arriving; view 2, where a kind
// was asked for, their pictures.
bool search_rows(Op *o, Changes *u) {
  Engine *e = o->e;
  const AzaJson *a = o->a, *ids = aza_json_get(a, "roomIds"), *kinds = aza_json_get(a, "kinds");
  Search s = {.term = text_or(str_at(a, "term"), S("")), .sender = str_at(a, "sender")};
  AzaStr before = str_at(a, "before");
  uint64_t limit = 128, showing = 0;
  int64_t cursor = 0;
  if (before.at && !aza_int(before, &cursor)) return problem(o->p, INVALID, "Invalid search cursor");
  if (before.at) s.before = (Count){true, (uint64_t)cursor};
  s.from.is = json_uint(aza_json_get(a, "from"), &s.from.n), s.to.is = json_uint(aza_json_get(a, "to"), &s.to.n);
  json_uint(aza_json_get(a, "limit"), &limit);
  if (!before.at) json_uint(aza_json_get(a, "showing"), &showing);
  static const struct { const char *name; Is is; } names[] = {{"photo", IS_PHOTO}, {"link", IS_LINK}, {"file", IS_FILE}, {"voice", IS_VOICE}};
  if (aza_json_is(kinds, AZA_LISTED)) AZA_EACH(k, kinds) for (int i = 0; i < 4; i++) if (text_is(aza_json_str(k), names[i].name)) s.is |= names[i].is;
  Texts rooms = {0};
  bool some = aza_json_is(ids, AZA_LISTED), reading = false, more = false, good = true;
  if (some) AZA_EACH(id, ids) { if (aza_json_str(id).at) AZA_PUSH(&rooms, id->text); }
  else if (e->list.count != e->chats.count) {
    some = true;
    for (size_t i = 0; i < e->list.count; i++) AZA_PUSH(&rooms, aza_put_str(o->arena, e->list.items[i]->id));
  }
  s.rooms = some ? &rooms : NULL;
  Cells found = {.columns = 9}, about = {.columns = 2}, stills = {.columns = 1};
  if ((!text_blank(s.term) || search_narrow(&s)) && limit) {
    size_t count = limit + showing;
    if (on(o, "advance") && !before.at) {  // reads a page of history that isn't here first
      MAP_EACH(k, &e->chats) if (!some || texts_have(&rooms, k->key)) {
        if (!history_pending(e, &(Texts){.items = &k->key, .count = 1})) continue;
        good = history_more(e, aza_put_str(o->arena, k->key), o->p);
        break;
      }
    }
    // While history still arrives, what's found can come in between what's shown: it's looked at again until all is here.
    reading = !before.at && history_pending(e, s.rooms);
    const Derived *d = aza_snap_hold(derived_of(e));
    s.ignored = &d->ignored, s.limit = (uint32_t)(count + 1);
    Hits hits = {0};
    AzaError error = {0};
    if (good) {
      AWAY(e) good = archive_search(e->store, o->arena, &s, !reading, &hits, &error);
      if (!good) problem_of(o->p, &error);
    }
    aza_snap_drop(d);
    more = reading || hits.count > count;
    if (hits.count > count) hits.count = count;
    // Row numbers go by eighths of a second, and a burst runs past its own: within a page, when it was sent decides, and the next page starts below
    // all of it.
    int64_t next = hits.count ? hits.items[hits.count - 1].cursor : 0;
    for (size_t i = 1; i < hits.count; i++) for (size_t k = i; k && hits.items[k - 1].ts < hits.items[k].ts; k--) { Hit h = hits.items[k]; hits.items[k] = hits.items[k - 1], hits.items[k - 1] = h; }
    if (hits.count) hits.items[hits.count - 1].cursor = next;
    for (size_t i = 0; i < hits.count; i++) {
      const Hit *h = &hits.items[i];
      Chat *c = chat_of(e, h->room);
      Named who = c ? room_who(&c->rec, o->arena, h->sender) : (Named){0};
      cells_text(&found, h->id), cells_text(&found, h->room), cells_text(&found, h->sender), cells_text(&found, who.name), cells_text(&found, who.picture), cells_int(&found, (int64_t)h->ts), cells_text(&found, h->body);
      Cells emotes = {.columns = 2};
      const AzaJson *all = h->emotes.at ? aza_json_read(o->arena, h->emotes, NULL) : NULL;
      if (aza_json_is(all, AZA_OBJECT)) AZA_EACH(one, all) cells_text(&emotes, one->key), cells_text(&emotes, aza_json_str(one));
      cells_list(&found, &emotes);
      cells_text(&found, reading ? AZA_NONE : aza_put_format(o->arena, "%lld", (long long)h->cursor));
      cells_text(&stills, h->still);
    }
    free(hits.items);
  }
  cells_int(&about, more), cells_int(&about, reading);
  changes_whole(u, 0, &found), changes_whole(u, 1, &about);
  if (s.is) changes_whole(u, 2, &stills);
  else cells_free(&stills);
  free(rooms.items);
  return good;
}
