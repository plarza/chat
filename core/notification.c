// A push's message in words, for the iPhone's notification extension: who sent what, where. The push names the event; this fetches and opens it. A
// key the device doesn't have yet (the app was in the background) is fetched first, with all that was sent to it since.

#include "../.deps/protocol/c/base/snap.h"
#include "engine.h"

static void take_it(void *of, Room *r) {
  Chat *c = AZA_NEW(Chat);
  c->rec = *r, *r = (Room){0}, c->floor = INT64_MAX;
  map_put(&((Engine *)of)->chats, c->rec.id, c);
}

static const Event *read_again(Engine *e, AzaStr room, const Event *was) {  // taken over
  AzaArena arena = {0};
  Record rec = was->rec;
  crypto_decrypt(e, room, &rec, &arena);
  const Event *now = event_new(&rec);
  if (now) aza_snap_drop(was);
  aza_arena_free(&arena);
  return now ? now : was;
}

bool notification_say(Engine *e, AzaArena *arena, AzaStr room, AzaStr id, AzaStr *out, Problem *p) {
  if (!chat_of(e, room)) {  // only this one, from the store: an extension has little memory
    AzaError error = {0};
    if (!archive_room(e->store, room, take_it, e, &error)) return problem_of(p, &error);
  }
  const Event *one;
  if (!fetch_event(e, room, id, &one, p)) return false;
  // While another process has the keys (the app, or a notification beside this one) they are its to change: the one this message needs is about to be
  // in the store. It may also leave before it got that far, or be ended: then they are this one's, to go and fetch it.
  bool fetched = false;
  for (int tries = 0; tries < 16 && event_unread(one); tries++) {
    if (tries && !engine_rest(e, 256)) break;
    one = read_again(e, room, one);
    if (!event_unread(one)) break;
    Problem why = {0};
    bool ours = account_take_keys(e, &why);
    if (why.is) aza_log("the keys couldn't be taken over: %s", why.message);
    problem_free(&why);
    if (!ours) continue;
    if (fetched) break;  // all that was sent to this device is here, and the key isn't among it
    fetched = true;
    if (!crypto_catch_up(e, &why)) aza_log("no new keys for a notification: %d %s", why.status, why.code);
    problem_free(&why);
    one = read_again(e, room, one);
  }
  bool mention = false, read = !event_unread(one);
  const AzaJson *users = aza_json_get(aza_json_get(one->content, "m.mentions"), "user_ids");
  if (aza_json_is(users, AZA_LISTED)) AZA_EACH(u, users) mention |= text_same(aza_json_str(u), e->me);
  Chat *c = chat_of(e, room);
  if (c) {
    list_refresh(e, &(Texts){.items = &room, .count = 1});
    c = chat_of(e, room);
    AzaStr row = c->summary ? c->summary->row->cells : AZA_NONE;
    Teller t = chat_teller(e, c);
    Content content;
    says(&t, arena, one, NULL, &content);
    Named who = room_who(&c->rec, arena, one->sender);
    *out = json_of(arena, "{\"decrypted\":%b,\"isDm\":%b,\"mention\":%b,\"roomAvatar\":%s,\"roomName\":%s,\"senderAvatar\":%s,\"senderId\":%s,\"senderName\":%s,\"text\":%s}", read, (int)(cell_at(row, 0, 5).n & 1), mention,
                   cell_at(row, 0, 2).s, cell_at(row, 0, 1).s, who.picture, one->sender, who.name, says_line(arena, &content));
  } else  // a room this device hasn't synced (an invite on a new one): what the event says
    *out = json_of(arena, "{\"decrypted\":%b,\"isDm\":false,\"mention\":%b,\"senderId\":%s,\"text\":%s}", read, mention, one->sender, text_or(str_at(one->content, "body"), S("")));
  aza_snap_drop(one);
  return true;
}
