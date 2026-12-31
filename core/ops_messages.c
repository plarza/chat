// Requests about messages: sending, editing, reacting to, deleting and passing them on.

#include <stdlib.h>

#include "../.deps/protocol/c/base/snap.h"
#include "media.h"
#include "message.h"
#include "ops.h"

static AzaStr written(AzaArena *arena, void (*put)(AzaJsonOut *o, const AzaJson *a), const AzaJson *a) {
  AzaBuf b = {0};
  put(&(AzaJsonOut){.buf = &b}, a);
  AzaStr s = aza_put_str(arena, aza_all(&b));
  aza_free(&b);
  return s;
}
static const AzaJson *message_as(AzaArena *arena, const AzaJson *a) { return aza_json_read(arena, written(arena, message_of, a), NULL); }

// A row's id (an event's, or "txn:…" for one sent here) as an event's; waits for one that's still going out.
static bool event_id(Op *o, AzaStr room, AzaStr item, AzaStr *out) {
  *out = item;
  if (!aza_starts(item, S("txn:"))) return true;
  const Chat *c = chat_of(o->e, room);
  AzaStr txn = aza_from(item, 4);
  for (size_t i = c ? c->events.count : 0; i-- > 0;) if (text_same(event_txn(c->events.items[i]), txn)) { *out = aza_put_str(o->arena, c->events.items[i]->id); return true; }
  return send_event_id(o->e, room, item, o->arena, out, o->p);
}

// What it's in and what it quotes.
static const AzaJson *related(Op *o, const AzaJson *content, AzaStr room) {
  AzaStr thread = maybe(o, "threadRoot"), reply = maybe(o, "replyTo");
  AzaStr rel = AZA_NONE;
  if (thread.at) {
    AzaStr to = reply.at ? reply : text_or(newest_event(o->e, room, thread), thread);
    rel = json_of(o->arena, "{\"event_id\":%s,\"is_falling_back\":%b,\"m.in_reply_to\":{\"event_id\":%s},\"rel_type\":\"m.thread\"}", thread, !reply.at, to);
  } else if (reply.at) rel = json_of(o->arena, "{\"m.in_reply_to\":{\"event_id\":%s}}", reply);
  if (rel.at) content = json_with(o->arena, content, "m.relates_to", aza_json_read(o->arena, rel, NULL));
  if (!reply.at) return content;
  // Whoever is quoted is mentioned.
  const Event *quoted = chat_find(chat_of(o->e, room), reply);
  if (!quoted) quoted = map_get(&o->e->fetched, reply);
  if (!quoted || aza_same(quoted->sender, o->e->me)) return content;
  const AzaJson *mentions = aza_json_get(content, "m.mentions"), *ids = aza_json_get(mentions, "user_ids");
  AzaBuf b = {0};
  AzaJsonOut j = {.buf = &b};
  bool there = false;
  aza_json_open_list(&j);
  if (aza_json_is(ids, AZA_LISTED)) AZA_EACH(u, ids) aza_json_put(&j, u), there |= text_same(aza_json_str(u), quoted->sender);
  if (!there) aza_json_put_str(&j, quoted->sender);
  aza_json_close_list(&j);
  content = json_with(o->arena, content, "m.mentions", json_with(o->arena, aza_json_is(mentions, AZA_OBJECT) ? mentions : NULL, "user_ids", aza_json_read(o->arena, aza_put_str(o->arena, aza_all(&b)), NULL)));
  aza_free(&b);
  return content;
}

static bool enqueue(Op *o, AzaStr room, AzaStr kind, const AzaJson *content, AzaStr thread, Upload *upload, AzaStr txn) {
  AzaStr out;
  if (!send_message(o->e, room, kind, content, thread, upload, txn, o->arena, &out, o->p)) return false;
  return say(o, out);
}

static bool send(Op *o) {
  NEED(room, "roomId");
  return enqueue(o, room, S("m.room.message"), related(o, message_as(o->arena, o->a), room), maybe(o, "threadRoot"), NULL, maybe(o, "transactionId"));
}

static bool sticker(Op *o) {
  NEED(room, "roomId");
  NEED(body, "body");
  NEED(url, "url");
  const AzaJson *info = aza_json_get(o->a, "info");
  const AzaJson *content = aza_json_read(o->arena, json_of(o->arena, "{\"body\":%s,\"info\":%r,\"url\":%s}", body, info ? json_text(o->arena, info) : S("{}"), url), NULL);
  return enqueue(o, room, S("m.sticker"), related(o, content, room), maybe(o, "threadRoot"), NULL, maybe(o, "transactionId"));
}

static bool delete(Op *o) {
  NEED(room, "roomId");
  NEED(item, "itemId");
  bool was;
  AzaStr id;
  if (!send_cancel(o->e, room, item, &was, o->p)) return false;
  return was || (event_id(o, room, item, &id) && redact(o->e, room, id, maybe(o, "reason"), o->p));
}

static const AzaJson *first_recent(AzaArena *arena, const AzaJson *now, void *of) {  // what was used most lately, for the picker of every app
  AzaStr key = aza_str(of);
  const AzaJson *all = aza_json_get(now, "recent_emoji");
  uint64_t count = 0;
  if (aza_json_is(all, AZA_LISTED)) AZA_EACH(e, all) if (text_same(aza_json_str(aza_json_at(e, 0)), key)) json_uint(aza_json_at(e, 1), &count);
  AzaBuf b = {0};
  AzaJsonOut o = {.buf = &b};
  aza_json_open_list(&o), aza_json_put_raw(&o, json_of(arena, "[%s,%u]", key, count + 1));
  int left = 127;
  if (aza_json_is(all, AZA_LISTED)) AZA_EACH(e, all) if (left && !text_same(aza_json_str(aza_json_at(e, 0)), key)) left--, aza_json_put(&o, e);
  aza_json_close_list(&o);
  const AzaJson *out = json_with(arena, aza_json_is(now, AZA_OBJECT) ? now : NULL, "recent_emoji", aza_json_read(arena, aza_put_str(arena, aza_all(&b)), NULL));
  aza_free(&b);
  return out;
}
static void used_lately(Engine *e, void *of) { account_edit(e, "io.element.recent_emoji", first_recent, of, NULL); }

static bool react(Op *o) {
  NEED(room, "roomId");
  NEED(item, "itemId");
  NEED(key, "key");
  Engine *e = o->e;
  AzaStr target;
  if (!event_id(o, room, item, &target)) return false;
  Texts mine = {0};
  const Chat *c = chat_of(e, room);
  for (size_t i = 0; c && i < c->events.count; i++) {
    const Event *one = c->events.items[i];
    AzaStr how, to;
    if (!text_is(one->kind, "m.reaction") || !aza_same(one->sender, e->me) || one->redacted || !event_relates(one, &how, &to) || !text_is(how, "m.annotation") || !aza_same(to, target)) continue;
    if (text_same(str_at(aza_json_get(one->content, "m.relates_to"), "key"), key)) AZA_PUSH(&mine, aza_put_str(o->arena, one->id));
  }
  // Still on its way: taken back where it is, not sent at all if it can be.
  AzaStr pending = AZA_NONE;
  for (size_t i = 0; i < e->sends.count && !pending.at; i++) {
    const Echo *one = e->sends.items[i];
    const AzaJson *rel = aza_json_get(one->content, "m.relates_to");
    if (aza_same(one->room, room) && text_is(one->kind, "m.reaction") && (one->state == ECHO_SENDING || one->state == ECHO_SENT) && text_same(str_at(rel, "event_id"), target) && text_same(str_at(rel, "key"), key)) pending = aza_put_str(o->arena, one->id);
  }
  bool good = true;
  if (pending.at) {
    bool was;
    AzaStr sent;
    good = send_cancel(e, room, pending, &was, o->p) && (was || (send_event_id(e, room, pending, o->arena, &sent, o->p) && redact(e, room, sent, AZA_NONE, o->p)));
    if (good) chat_changed(e, room);
  } else if (!mine.count) {
    const AzaJson *content = aza_json_read(o->arena, json_of(o->arena, "{\"m.relates_to\":{\"event_id\":%s,\"key\":%s,\"rel_type\":\"m.annotation\"}}", target, key), NULL);
    good = send_message(e, room, S("m.reaction"), content, AZA_NONE, NULL, AZA_NONE, o->arena, NULL, o->p);
    if (good) engine_go(e, used_lately, aza_text(key), free);
  } else for (size_t i = 0; i < mine.count && good; i++) good = redact(e, room, mine.items[i], AZA_NONE, o->p);
  free(mine.items);
  return good;
}

static bool retry(Op *o) { NEED(room, "roomId"); NEED(item, "itemId"); return send_retry(o->e, room, item, o->p); }

static const Event *newest_edit(Engine *e, AzaStr room, AzaStr id, AzaStr sender) {  // `sender` none: whoever's
  const Chat *c = chat_of(e, room);
  for (size_t i = c ? c->events.count : 0; i-- > 0;) {
    const Event *one = c->events.items[i];
    AzaStr how, to;
    if (event_relates(one, &how, &to) && text_is(how, "m.replace") && aza_same(to, id) && (!sender.at || aza_same(sender, one->sender))) return one;
  }
  return NULL;
}

static const AzaJson *without(AzaArena *arena, const AzaJson *v, const char *const *keys) {
  AzaBuf b = {0};
  AzaJsonOut o = {.buf = &b};
  aza_json_open(&o);
  if (aza_json_is(v, AZA_OBJECT)) AZA_EACH(one, v) if (!text_any(one->key, keys)) aza_json_key_str(&o, one->key), aza_json_put(&o, one);
  aza_json_close(&o);
  const AzaJson *out = aza_json_read(arena, aza_put_str(arena, aza_all(&b)), NULL);
  aza_free(&b);
  return out;
}

static const AzaJson *with_caption(Op *o, const AzaJson *content) {
  AzaStr name = text_or(str_at(content, "filename"), str_at(content, "body")), body = str_at(o->a, "body");
  content = without(o->arena, content, (const char *const[]){"m.relates_to", "format", "formatted_body", NULL});
  content = json_with(o->arena, content, "body", json_str(o->arena, body));
  if (name.at) content = json_with(o->arena, content, "filename", json_str(o->arena, name));
  AzaBuf html = {0};
  if (message_html(&html, body, false, aza_json_get(o->a, "emotes"))) content = json_with(o->arena, json_with(o->arena, content, "format", json_str(o->arena, S("org.matrix.custom.html"))), "formatted_body", json_str(o->arena, aza_put_str(o->arena, aza_all(&html))));
  aza_free(&html);
  const AzaJson *mentions = aza_json_get(o->a, "mentions");
  if (!aza_json_is_null(mentions)) content = json_with(o->arena, content, "m.mentions", aza_json_read(o->arena, written(o->arena, message_mentions, mentions), NULL));
  return content;
}

static bool edit(Op *o) {
  NEED(room, "roomId");
  NEED(item, "itemId");
  bool caption = on(o, "caption");
  Echo *echo = send_find(o->e, room, item);
  if (echo && echo->state == ECHO_SENDING && !echo->taken && !caption) {  // still waiting: what goes is changed
    const AzaJson *now = message_as(o->arena, o->a), *rel = aza_json_get(echo->content, "m.relates_to");
    if (!aza_json_is_null(rel)) now = json_with(o->arena, now, "m.relates_to", rel);
    echo->content = aza_json_read(&echo->arena, aza_put_str(&echo->arena, json_text(o->arena, now)), NULL);
    chat_changed(o->e, room), send_save(o->e);
    return true;
  }
  AzaStr target;
  const Event *original;
  if (!event_id(o, room, item, &target) || !fetch_event(o->e, room, target, &original, o->p)) return false;
  const AzaJson *now;
  if (caption) {
    NEED(body, "body");
    (void)body;
    const Event *last = newest_edit(o->e, room, target, AZA_NONE);
    const AzaJson *latest = last ? aza_json_get(last->content, "m.new_content") : NULL;
    now = with_caption(o, aza_json_is(latest, AZA_OBJECT) ? latest : original->content);
  } else now = message_as(o->arena, o->a);
  // Apps that don't know edits show it as another message, with a star.
  AzaStr html = str_at(now, "formatted_body");
  const AzaJson *whole = json_with(o->arena, now, "body", json_str(o->arena, CAT(o->arena, S("* "), text_or(str_at(now, "body"), S("")))));
  if (html.at) whole = json_with(o->arena, whole, "formatted_body", json_str(o->arena, CAT(o->arena, S("* "), html)));
  whole = json_with(o->arena, whole, "m.new_content", now);
  whole = json_with(o->arena, whole, "m.relates_to", aza_json_read(o->arena, json_of(o->arena, "{\"event_id\":%s,\"rel_type\":\"m.replace\"}", target), NULL));
  whole = json_with(o->arena, whole, "m.mentions", aza_json_read(o->arena, S("{}"), NULL));
  bool good = send_message(o->e, room, original->kind, whole, AZA_NONE, NULL, AZA_NONE, o->arena, NULL, o->p);
  aza_snap_drop(original);
  return good;
}

static bool typing(Op *o) {
  NEED(room, "roomId");
  bool is = on(o, "typing");
  if (is && privately(o->e, "typing")) return true;
  return send_json(o, "PUT", net_path(o->arena, "/_matrix/client/v3/rooms/%s/typing/%s", room, o->e->me), is ? S("{\"timeout\":30000,\"typing\":true}") : S("{\"typing\":false}"));
}

static bool vote(Op *o) {
  NEED(room, "roomId");
  NEED(poll, "pollId");
  AzaStr answers = json_text(o->arena, aza_json_get(o->a, "answers"));
  return enqueue(o, room, S("org.matrix.msc3381.poll.response"),
                 aza_json_read(o->arena, json_of(o->arena, "{\"m.relates_to\":{\"event_id\":%s,\"rel_type\":\"m.reference\"},\"m.selections\":%r,\"org.matrix.msc3381.poll.response\":{\"answers\":%r}}", poll, answers, answers), NULL), AZA_NONE, NULL, AZA_NONE);
}

static bool pin(Op *o) {
  NEED(room, "roomId");
  NEED(event, "eventId");
  const Chat *c = chat_of(o->e, room);
  const AzaJson *all = c ? aza_json_get(room_state(&c->rec, o->arena, "m.room.pinned_events", S("")), "pinned") : NULL;
  AzaBuf b = {0};
  AzaJsonOut j = {.buf = &b};
  aza_json_open(&j), aza_json_key(&j, "pinned"), aza_json_open_list(&j);
  if (aza_json_is(all, AZA_LISTED)) AZA_EACH(p, all) if (!text_same(aza_json_str(p), event)) aza_json_put(&j, p);
  if (!aza_json_is(aza_json_get(o->a, "pinned"), AZA_FALSE)) aza_json_put_str(&j, event);
  aza_json_close_list(&j), aza_json_close(&j);
  bool good = set_state(o->e, room, "m.room.pinned_events", S(""), aza_put_str(o->arena, aza_all(&b)), o->p);
  aza_free(&b);
  return good;
}

// ---- what an event is made of

static void pretty(AzaBuf *b, const AzaJson *v, int deep) {
  bool list = aza_json_is(v, AZA_LISTED);
  if ((!list && !aza_json_is(v, AZA_OBJECT)) || !v->count) { aza_json_put_sorted(&(AzaJsonOut){.buf = b}, v); return; }
  aza_add_byte(b, list ? '[' : '{');
  bool more = false;
  AZA_EACH(one, v) {
    aza_add_text(b, more ? ",\n" : "\n"), more = true;
    for (int i = 0; i <= deep; i++) aza_add_text(b, "  ");
    if (!list) aza_json_put_str(&(AzaJsonOut){.buf = b}, one->key), aza_add_text(b, ": ");
    pretty(b, one, deep + 1);
  }
  aza_add_byte(b, '\n');
  for (int i = 0; i < deep; i++) aza_add_text(b, "  ");
  aza_add_byte(b, list ? ']' : '}');
}
static AzaStr source_of(AzaArena *arena, const Event *e) {
  const AzaJson *raw = aza_json_read(arena, e->rec.raw, NULL), *clear = e->rec.clear.at ? aza_json_read(arena, e->rec.clear, NULL) : NULL;
  if (!raw) return aza_put_str(arena, e->rec.raw);
  if (clear) raw = json_with(arena, json_with(arena, raw, "type", aza_json_get(clear, "type")), "content", aza_json_get(clear, "content"));
  AzaBuf b = {0};
  pretty(&b, aza_json_read(arena, json_text(arena, raw), NULL), 0);  // with its keys in order
  AzaStr s = aza_put_str(arena, aza_all(&b));
  aza_free(&b);
  return s;
}

static bool source(Op *o) {
  NEED(room, "roomId");
  NEED(id, "eventId");
  const Event *one;
  if (!fetch_event(o->e, room, id, &one, o->p)) return false;
  const Event *last = newest_edit(o->e, room, id, one->sender);
  *o->out = json_of(o->arena, "{\"latest\":%s,\"original\":%s}", last ? source_of(o->arena, last) : AZA_NONE, source_of(o->arena, one));
  aza_snap_drop(one);
  return true;
}

static bool forward(Op *o) {
  NEED(room, "roomId");
  NEED(id, "eventId");
  NEED(to, "to");
  const Event *one;
  if (!fetch_event(o->e, room, id, &one, o->p)) return false;
  bool good;
  if (event_unread(one)) good = problem(o->p, INVALID, "That message can't be read, so it can't be forwarded");
  else {
    const Event *last = newest_edit(o->e, room, id, one->sender);
    const AzaJson *content = last ? aza_json_get(last->content, "m.new_content") : one->content;
    good = enqueue(o, to, one->kind, without(o->arena, content, (const char *const[]){"m.relates_to", "m.new_content", "m.mentions", NULL}), AZA_NONE, NULL, AZA_NONE);
  }
  aza_snap_drop(one);
  return good;
}

static bool report(Op *o) {
  NEED(room, "roomId");
  NEED(id, "eventId");
  AzaStr reason = maybe(o, "reason");
  return send_json(o, "POST", net_path(o->arena, "/_matrix/client/v3/rooms/%s/report/%s", room, id), reason.at ? json_of(o->arena, "{\"reason\":%s}", reason) : S("{}"));
}

// ---- pages

static bool find_page(Op *o) {
  NEED(room, "roomId");
  uint64_t ts = 0;
  json_uint(aza_json_get(o->a, "ts"), &ts);
  Count at = {0};
  AzaError error = {0};
  bool good;
  AWAY(o->e) good = archive_find_page(o->e->store, room, maybe(o, "eventId"), ts, &at, &error);
  if (!good) return problem_of(o->p, &error);
  if (at.is) *o->out = json_of(o->arena, "%d", (int64_t)at.n);
  return true;
}
static bool measured(Op *o) {
  NEED(room, "roomId");
  NEED(look, "look");
  const AzaJson *all = aza_json_get(o->a, "pages");
  size_t n = 0;
  if (!aza_json_is(all, AZA_LISTED) || !all->count) return true;
  int64_t *at = AZA_PUTS(o->arena, int64_t, all->count);
  double *heights = AZA_PUTS(o->arena, double, all->count);
  AZA_EACH(p, all) if (aza_json_is(aza_json_at(p, 1), AZA_NUMBER)) at[n] = aza_json_int(aza_json_at(p, 0), 0), heights[n++] = aza_json_number(aza_json_at(p, 1), 0);
  AWAY(o->e) archive_measured(o->e->store, room, look, at, heights, n);
  return true;
}
// A page back in a thread whose chat isn't all here yet. A chat itself has no pages to ask for.
static bool paginate(Op *o) {
  NEED(room, "roomId");
  AzaStr thread = maybe(o, "threadRoot");
  bool done = true;
  if (thread.at && !text_is(thread, "pinned") && !thread_back(o->e, room, thread, &done, o->p)) return false;
  *o->out = done ? S("true") : S("false");
  return true;
}

const OpNamed OPS_MESSAGES[] = {
  {"paginate", paginate}, {"findPage", find_page}, {"measured", measured}, {"pin", pin}, {"send", send}, {"edit", edit}, {"sendSticker", sticker}, {"redact", delete}, {"react", react}, {"retrySend", retry},
  {"typing", typing}, {"pollVote", vote}, {"eventSource", source}, {"forward", forward}, {"report", report}, {0},
};

// ---- a file

bool ops_file(Engine *e, AzaStr argument, Upload *upload, Problem *p) {
  AzaArena arena = {0};
  Op op = {.e = e, .arena = &arena, .p = p}, *o = &op;
  o->a = aza_json_read(&arena, argument, NULL);
  const AzaJson *a = o->a, *small = aza_json_get(a, "thumbnail");
  AzaStr room = str_at(a, "roomId"), kind = str_at(a, "kind"), type = str_at(a, "mimetype"), name = str_at(a, "filename"), local = str_at(a, "localId"), out;
  Upload u = *upload;
  bool good = room.at && kind.at && type.at && name.at && local.at, voice = text_is(kind, "voice");
  if (!good) problem(p, INVALID, "The file's details are missing");
  uint64_t n, length = 0;
  AzaBuf b = {0};
  AzaJsonOut j = {.buf = &b};
  aza_json_open(&j), aza_json_key(&j, "mimetype"), aza_json_put_str(&j, type), aza_json_key(&j, "size"), aza_json_put_uint(&j, u.bytes.length);
  if (json_uint(aza_json_get(a, "width"), &n)) aza_json_key(&j, "w"), aza_json_put_uint(&j, n);
  if (json_uint(aza_json_get(a, "height"), &n)) aza_json_key(&j, "h"), aza_json_put_uint(&j, n);
  if (json_uint(aza_json_get(a, "durationMs"), &length)) aza_json_key(&j, "duration"), aza_json_put_uint(&j, length);
  if (maybe(o, "blurhash").at) aza_json_key(&j, "xyz.amorgan.blurhash"), aza_json_put_str(&j, maybe(o, "blurhash"));
  // A GIF always moves; another format only when whoever made it says so.
  if (text_is(type, "image/gif") || on(o, "animated")) aza_json_key(&j, "is_animated"), aza_json_put_bool(&j, true);
  if (u.small.at && aza_json_is(small, AZA_OBJECT)) {
    u.small_type = text_or(str_at(small, "mimetype"), S("image/jpeg"));
    aza_json_key(&j, "thumbnail_info");
    aza_json_put_raw(&j, json_of(&arena, "{\"h\":%r,\"mimetype\":%s,\"size\":%u,\"w\":%r}", json_text(&arena, aza_json_get(small, "height")), str_at(small, "mimetype"), (uint64_t)u.small.length, json_text(&arena, aza_json_get(small, "width"))));
  } else if (u.small.at) {
    if (u.free_small) u.free_small(u.of_small);
    u.small = AZA_NONE, u.free_small = NULL;
  }
  aza_json_close(&j);
  AzaStr says = text_is(kind, "image") ? S("m.image") : text_is(kind, "video") ? S("m.video") : voice || text_is(kind, "audio") ? S("m.audio") : S("m.file");
  const AzaJson *content = aza_json_read(&arena, json_of(&arena, "{\"body\":%s,\"filename\":%s,\"info\":%r,\"msgtype\":%s}", name, name, aza_all(&b), says), NULL);
  if (voice) {  // MSC3245, as every app that records them has it: loudness from 0 to 1024
    aza_clear(&b), j.more = false;
    aza_json_open_list(&j);
    const AzaJson *wave = aza_json_get(a, "waveform");
    if (aza_json_is(wave, AZA_LISTED)) AZA_EACH(w, wave) if (json_uint(w, &n)) aza_json_put_uint(&j, n < 1024 ? n : 1024);
    aza_json_close_list(&j);
    content = json_with(&arena, content, "org.matrix.msc1767.audio", aza_json_read(&arena, json_of(&arena, "{\"duration\":%u,\"waveform\":%r}", length, aza_all(&b)), NULL));
    content = json_with(&arena, content, "org.matrix.msc3245.voice", aza_json_read(&arena, S("{}"), NULL));
  }
  AzaStr caption = maybe(o, "caption");
  if (caption.at) {  // it's the body; the file's name stays its own
    aza_clear(&b), j.more = false;
    message_content(&j, caption, AZA_NONE, aza_json_get(a, "mentions"), false, aza_json_get(a, "emotes"));
    const AzaJson *c = aza_json_read(&arena, aza_put_str(&arena, aza_all(&b)), NULL);
    static const char *const keys[] = {"body", "format", "formatted_body", "m.mentions"};
    for (int i = 0; i < 4; i++) if (aza_json_get(c, keys[i])) content = json_with(&arena, content, keys[i], aza_json_get(c, keys[i]));
  }
  aza_free(&b);
  u.local = text_or(local, S("")), u.type = text_or(type, S("")), u.name = text_or(name, S(""));
  Upload *going = upload_new(&u);
  if (good) good = chat_of(e, room) || problem(p, INVALID, "Unknown room %.*s", AZA_ARG(room));
  if (good) good = send_message(e, room, S("m.room.message"), related(o, content, room), maybe(o, "threadRoot"), going, AZA_NONE, &arena, &out, p);
  else upload_drop(going);
  aza_arena_free(&arena);
  return good;
}
