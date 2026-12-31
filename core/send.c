// Sending: each message shows at once, as a local echo, and goes out in order, room by room.
//
// A room's sends go one at a time, oldest first. One that can't go yet (offline, a server that stumbles) is tried again with growing waits and stays
// "sending"; one the server refuses has failed, and the next one goes. The echo stays until the server's copy is here, or the room's history has moved
// past it. Waiting sends are stored, a file's bytes too, so that they still go after the app was closed.

#include <stdio.h>
#include <stdlib.h>

#include "../.deps/protocol/c/base/snap.h"
#include "../.deps/protocol/c/film/flow.h"
#include "engine.h"
#include "media.h"
#include "pack.h"

enum { STORED_FILE = 1 << 27, MOST_TRIES = 6 };  // a larger file goes only if the app stays open that long

// ---- one of them

static void upload_end(void *of) {
  Upload *u = of;
  if (u->free) u->free(u->of);
  if (u->free_small) u->free_small(u->of_small);
  film_flow_drop(u->flow);
  aza_cancel_drop(u->cancel);
}
Upload *upload_new(const Upload *of) {
  AzaArena *arena;
  Upload *u = aza_snap_with_arena(sizeof *u, &arena);
  *u = *of;
  u->local = aza_put_str(arena, of->local), u->type = aza_put_str(arena, of->type), u->name = aza_put_str(arena, of->name), u->small_type = aza_put_str(arena, of->small_type);
  if (!u->free && !u->flow) u->bytes = aza_put_str(arena, of->bytes);
  if (!u->free_small) u->small = aza_put_str(arena, of->small);
  u->cancel = aza_cancel_new(NULL);
  return u;
}
// (An arena snap has no end of its own: what's beside the arena goes here.)
void upload_drop(const Upload *u) {
  if (!u) return;
  if (aza_snap_alone(u)) upload_end((void *)u);
  aza_snap_drop(u);
}
static uint64_t upload_size(const Upload *u) { return (u->flow ? film_flow_so_far(u->flow) : u->bytes.length) + u->small.length; }
// What is still being made is stored once all of it is there, if it didn't get out by then.
static bool grown(const Upload *u, AzaStr *all) { return u->flow ? film_flow_whole(u->flow, all) : (*all = u->bytes, true); }

void echo_free(Echo *e) {
  upload_drop(e->upload);
  aza_arena_free(&e->arena);
  free(e);
}

static const char *const FOLDED[] = {"m.reaction", "m.room.redaction", "m.poll.response", "org.matrix.msc3381.poll.response", "m.poll.end", "org.matrix.msc3381.poll.end", NULL};
bool echo_is_message(const Echo *e) {  // a row of its own, not something folded onto one
  return !text_any(e->kind, FOLDED) && !text_is(str_at(aza_json_get(e->content, "m.relates_to"), "rel_type"), "m.replace");
}

Echo *send_find(Engine *e, AzaStr room, AzaStr id) {
  for (size_t i = 0; i < e->sends.count; i++) {
    Echo *one = e->sends.items[i];
    if (aza_same(one->room, room) && (aza_same(one->id, id) || aza_same(one->txn, id))) return one;
  }
  return NULL;
}
static Echo *by_txn(Engine *e, AzaStr txn) {
  for (size_t i = 0; i < e->sends.count; i++) if (aza_same(e->sends.items[i]->txn, txn)) return e->sends.items[i];
  return NULL;
}

void send_drop(Engine *e, size_t i) {
  echo_free(e->sends.items[i]);
  memmove(e->sends.items + i, e->sends.items + i + 1, (--e->sends.count - i) * sizeof *e->sends.items);
}
static void drop(Engine *e, const Echo *echo) {
  for (size_t i = 0; i < e->sends.count; i++) if (e->sends.items[i] == echo) { send_drop(e, i); return; }
}

uint64_t send_newest(Engine *e, AzaStr room) {  // a reaction on its way doesn't move the chat up
  uint64_t ts = 0;
  for (size_t i = 0; i < e->sends.count; i++) {
    const Echo *one = e->sends.items[i];
    if (aza_same(one->room, room) && !one->thread.at && echo_is_message(one) && one->ts > ts) ts = one->ts;
  }
  return ts;
}

static const Event *echo_event(Engine *e, const Echo *echo, AzaStr id) {
  AzaArena arena = {0};
  Record rec = {.txn = echo->txn, .raw = json_of(&arena, "{\"type\":%s,\"content\":%r,\"sender\":%s,\"origin_server_ts\":%u,\"event_id\":%s}", echo->kind, json_text(&arena, echo->content), e->me, echo->ts, id)};
  const Event *made = event_new(&rec);
  aza_arena_free(&arena);
  return made;
}

// What's on its way that folds onto another message, as events: from the tap until sync brings the server's copy, so that it never blinks out in
// between.
void send_folds(Engine *e, AzaStr room, Events *out) {
  for (size_t i = 0; i < e->sends.count; i++) {
    const Echo *one = e->sends.items[i];
    if (!aza_same(one->room, room) || echo_is_message(one) || (one->state != ECHO_SENDING && one->state != ECHO_SENT)) continue;
    const Event *made = echo_event(e, one, one->state == ECHO_SENT ? one->event : one->id);
    if (made) AZA_PUSH(out, made);
  }
}

static bool uploaded(const Echo *e) { return aza_json_get(e->content, "url") || aza_json_get(e->content, "file"); }

void echo_message(Engine *e, const Teller *t, AzaArena *arena, const Echo *echo, Message *out) {
  const Event *event = echo_event(e, echo, S(""));
  *out = (Message){.row = echo->id, .txn = echo->txn, .sender = e->me, .own = true, .ts = echo->ts, .thread = echo->thread};
  if (event) says(t, arena, event, NULL, &out->says);
  else out->says = (Content){.kind = SAYS_UNKNOWN, .text = echo->kind};
  Content *c = &out->says;
  // It outlives the event.
  AzaStr *all[] = {&c->text, &c->html, &c->name, &c->source, &c->thumbnail, &c->type, &c->blurhash, &c->waveform, &c->mentions};
  for (size_t i = 0; i < sizeof all / sizeof *all; i++) *all[i] = aza_put_str(arena, *all[i]);
  for (size_t i = 0; i < c->answers.count; i++) c->answers.items[i].id = aza_put_str(arena, c->answers.items[i].id), c->answers.items[i].text = aza_put_str(arena, c->answers.items[i].text);
  if (event) aza_snap_drop(event);
  // Until it's uploaded the file shows from here. One whose bytes are gone still says which it was.
  AzaStr local = echo->upload ? echo->upload->local : echo->file && !uploaded(echo) ? echo->local : AZA_NONE;
  bool small = echo->upload ? echo->upload->small.at : echo->small_type.at;
  if (local.at && c->kind >= SAYS_IMAGE && c->kind <= SAYS_STICKER) {
    c->source = json_of(arena, "{\"local\":%s}", local);
    if (small) c->thumbnail = json_of(arena, "{\"local\":%s}", CAT(arena, local, S("#thumb")));
  }
  out->who = t->who(t, arena, e->me);
  out->who.twice = false;
  if (!out->who.name.at) out->who.name = e->name;
  bool sent = echo->state == ECHO_SENT;
  out->event = sent ? echo->event : AZA_NONE, out->can_reply = sent, out->editable = c->kind <= SAYS_EMOTE;
  out->sending.state = sent ? SEND_SENT : echo->state == ECHO_FAILED ? SEND_FAILED : echo->state == ECHO_AGAIN ? SEND_AGAIN : SEND_GOING;
  out->sending.error = echo->error, out->sending.counted = echo->counted && echo->state == ECHO_SENDING, out->sending.done = echo->done, out->sending.all = echo->all;
  AzaStr to = content_replies(echo->content);
  if (to.at) out->reply = (Quote){.id = to, .state = QUOTE_PENDING}, t->quote(t, arena, to, &out->reply);
}

static void set_content(Echo *e, const AzaJson *content) {
  AzaArena arena = {0};
  AzaStr json = json_text(&arena, content);
  e->content = aza_json_read(&e->arena, aza_put_str(&e->arena, json), NULL);
  aza_arena_free(&arena);
}

// ---- stored with whatever changed it

static AzaStr file_key(AzaArena *arena, AzaStr local, bool small) { return CAT(arena, S("upload:"), local, small ? S("#thumb") : S("")); }

static void pack_echo(AzaBuf *b, const Echo *e) {
#define FIELD(name, value) (pack_str(b, S(name)), pack_str(b, value))
  pack_map(b, 11);
  FIELD("id", e->id), FIELD("txn", e->txn), FIELD("room", e->room), FIELD("thread", e->thread), FIELD("kind", e->kind), pack_str(b, S("content")), pack_json(b, e->content);
  pack_str(b, S("ts")), pack_uint(b, e->ts);
  pack_str(b, S("state"));
  if (e->state == ECHO_SENDING) pack_str(b, S("Sending"));
  else if (e->state == ECHO_SENT) pack_map(b, 1), pack_str(b, S("Sent")), pack_map(b, 1), FIELD("event_id", e->event);
  else pack_map(b, 1), pack_str(b, S("Failed")), pack_map(b, 2), FIELD("error", text_or(e->error, S(""))), pack_str(b, S("recoverable")), pack_bool(b, e->state == ECHO_AGAIN);
  FIELD("preview", e->preview);
  pack_str(b, S("file"));
  if (e->file) pack_map(b, 4), FIELD("local_id", e->local), FIELD("mimetype", e->type), FIELD("filename", e->name), FIELD("thumb_mime", e->small_type);
  else pack_nothing(b);
  pack_str(b, S("attempts")), pack_uint(b, e->attempts);
#undef FIELD
}

static Echo *echo_of(const AzaJson *v) {
  Echo *e = AZA_NEW(Echo);
  AzaArena *a = &e->arena;
  const AzaJson *state = aza_json_get(v, "state"), *sent = aza_json_get(state, "Sent"), *failed = aza_json_get(state, "Failed"), *f = aza_json_get(v, "file");
#define KEEP(value) aza_put_str(a, value)
  e->id = KEEP(str_at(v, "id")), e->txn = KEEP(str_at(v, "txn")), e->room = KEEP(str_at(v, "room")), e->thread = KEEP(str_at(v, "thread")), e->kind = KEEP(str_at(v, "kind"));
  e->preview = KEEP(text_or(str_at(v, "preview"), S(""))), e->event = KEEP(str_at(sent, "event_id")), e->error = KEEP(str_at(failed, "error"));
  e->state = sent ? ECHO_SENT : failed ? aza_json_true(aza_json_get(failed, "recoverable")) ? ECHO_AGAIN : ECHO_FAILED : ECHO_SENDING;
  json_uint(aza_json_get(v, "ts"), &e->ts), e->attempts = (uint32_t)aza_json_int(aza_json_get(v, "attempts"), 0);
  set_content(e, aza_json_get(v, "content"));
  if (aza_json_is(f, AZA_OBJECT)) e->file = true, e->local = KEEP(text_or(str_at(f, "local_id"), S(""))), e->type = KEEP(str_at(f, "mimetype")), e->name = KEEP(str_at(f, "filename")), e->small_type = KEEP(str_at(f, "thumb_mime"));
#undef KEEP
  if (e->id.at && e->txn.at && e->room.at && e->kind.at) return e;
  echo_free(e);
  return NULL;
}

void send_put(Batch *b, Engine *e) {
  AzaArena arena = {0};
  AzaBuf all = {0}, files = {0};
  Map now = {0};
  size_t count = 0;
  for (size_t i = 0; i < e->sends.count; i++) {
    const Echo *one = e->sends.items[i];
    if (one->upload && !one->file && one->state != ECHO_SENT) continue;
    count++, pack_echo(&files, one);
    if (one->file) map_put(&now, one->local, NULL);
  }
  pack_list(&all, count), aza_add(&all, aza_all(&files));
  batch_meta(b, "sends", &all);
  aza_clear(&files), pack_list(&files, now.count);
  MAP_EACH(k, &now) pack_str(&files, k->key);
  batch_meta(b, "send_files", &files);
  MAP_EACH(k, &e->stored_files) if (!map_has(&now, k->key)) batch_drop_file(b, file_key(&arena, k->key, false)), batch_drop_file(b, file_key(&arena, k->key, true));
  map_free(&e->stored_files, NULL);
  e->stored_files = now;
  aza_arena_free(&arena);
}

static bool save_with(Engine *e, Batch *b, Problem *p) {
  send_put(b, e);
  AzaError error = {0};
  bool good;
  AWAY(e) good = archive_commit(e->store, b, true, &error);
  return good || problem_of(p, &error);
}
void send_save(Engine *e) {
  Problem p = {0};
  if (!save_with(e, batch_new(), &p)) aza_log("couldn't store the queue of sends: %s", p.message);
  problem_free(&p);
}

// ---- in line

static void new_txn(AzaArena *arena, AzaStr *out) {
  uint8_t random[12];
  aza_random(random, sizeof random);
  AzaBuf b = {0};
  aza_add_format(&b, "c%lld", (long long)aza_now_ms()), aza_add_hex(&b, aza_bytes(random, sizeof random));
  *out = aza_put_str(arena, aza_all(&b));
  aza_free(&b);
}

static bool good_txn(AzaStr s) {
  if (s.length < 16 || s.length > 96) return false;
  for (size_t i = 0; i < s.length; i++) if (!((s.at[i] | 32) >= 'a' && (s.at[i] | 32) <= 'z') && !(s.at[i] >= '0' && s.at[i] <= '9') && s.at[i] != '-') return false;
  return true;
}

bool send_message(Engine *e, AzaStr room, AzaStr kind, const AzaJson *content, AzaStr thread, Upload *upload, AzaStr txn, AzaArena *arena, AzaStr *out, Problem *p) {
  Chat *c = chat_of(e, room);
  if (!c) return problem(p, INVALID, "Unknown room %.*s", AZA_ARG(room));
  if (!txn.at) new_txn(arena, &txn);
  else if (!good_txn(txn)) return problem(p, INVALID, "Invalid transaction ID");
  if (out) *out = txn;
  // Asked for twice, it goes once.
  if (by_txn(e, txn)) return true;
  for (size_t i = c->events.count; i-- > 0;) if (aza_same(c->events.items[i]->sender, e->me) && text_same(event_txn(c->events.items[i]), txn)) return true;
  Echo *echo = AZA_NEW(Echo);
  AzaArena *a = &echo->arena;
  echo->id = CAT(a, S("txn:"), txn), echo->txn = aza_put_str(a, txn), echo->room = aza_put_str(a, room), echo->thread = aza_put_str(a, thread), echo->kind = aza_put_str(a, kind);
  echo->ts = (uint64_t)aza_now_ms(), echo->upload = upload;
  set_content(echo, content);
  Batch *b = batch_new();
  if (upload) {
    AzaStr bytes;
    bool whole = grown(upload, &bytes);
    echo->counted = true, echo->all = upload_size(upload), echo->file = whole;
    echo->local = upload->local, echo->type = upload->type, echo->name = upload->name, echo->small_type = upload->small_type;
    if (whole && echo->all <= STORED_FILE) {
      batch_file(b, file_key(a, upload->local, false), bytes);
      if (upload->small.at) batch_file(b, file_key(a, upload->local, true), upload->small);
    }
  }
  Teller t = chat_teller(e, c);
  Message m;
  echo_message(e, &t, a, echo, &m);
  echo->preview = says_line(a, &m.says);
  AZA_PUSH(&e->sends, echo);
  chat_changed(e, room);
  Problem why = {0};
  if (!save_with(e, b, &why)) {
    aza_log("couldn't store the queue of sends: %s", why.message);
    // Whoever wrote it keeps it, and hears why: here it would be gone with the memory. Unless it's out already, behind another of this chat's.
    echo = by_txn(e, txn);
    if (echo && echo->state == ECHO_SENDING && !echo->submitting) {
      drop(e, echo), chat_changed(e, room);
      if (p && !p->is) *p = why;
      else problem_free(&why);
      return false;
    }
  }
  problem_free(&why);
  send_drive(e, room);
  return !engine_over(e, p);
}

// A film that was made meanwhile but didn't get out goes later, after the app was closed too.
static void keep_grown(Engine *e, Echo *echo) {
  AzaStr bytes;
  const Upload *u = echo->upload;
  if (echo->file || !u || !u->flow || !grown(u, &bytes) || bytes.length + u->small.length > STORED_FILE) return;
  Batch *b = batch_new();
  batch_file(b, file_key(&echo->arena, u->local, false), bytes);
  if (u->small.at) batch_file(b, file_key(&echo->arena, u->local, true), u->small);
  echo->file = true;
  Problem why = {0};
  if (!save_with(e, b, &why)) aza_log("couldn't store a film that waits: %s", why.message);
  problem_free(&why);
}

static bool send_one(Engine *e, AzaStr txn, AzaArena *arena, AzaStr *event, Problem *p) {
#define ECHO() ((echo = by_txn(e, txn)) || problem(p, CANCELLED, "Cancelled"))
  Echo *echo;
  if (!ECHO()) return false;
  AzaStr room = aza_put_str(arena, echo->room), kind = aza_put_str(arena, echo->kind);
  // A chat whose settings haven't come yet (just joined, or being read in again) may be encrypted.
#define KNOWN() (chat_of(e, room) && map_has(&chat_of(e, room)->rec.state, S("m.room.create")))
  UNTIL(e, 30000, KNOWN());
  if (engine_over(e, p) || !ECHO()) return false;
  if (!KNOWN()) return problem(p, NO_NETWORK, "Waiting for the chat");
#undef KNOWN
  bool encrypted = room_encrypted(&chat_of(e, room)->rec);
  if (echo->upload && !uploaded(echo)) {  // uploaded before a failed send, or before the app closed, it isn't again
    const AzaJson *content;
    if (!media_send(e, arena, echo, encrypted, &content, p)) {
      if ((echo = by_txn(e, txn))) keep_grown(e, echo);
      return false;
    }
    if (!ECHO()) return false;
    set_content(echo, content), echo->counted = false;
    send_save(e);
    if (engine_over(e, p) || !ECHO()) return false;
  }
  AzaStr body = json_text(arena, echo->content);
  if (encrypted) {
    AzaStr sealed;
    if (!crypto_encrypt(e, arena, room, kind, body, &sealed, p)) return false;
    body = sealed, kind = S("m.room.encrypted");
  }
  if (!ECHO()) return false;  // whoever wrote it may have taken it back meanwhile
  // Only this request can make the message. While it's under way neither dropping the echo nor stopping an upload that is through can undo it.
  echo->submitting = true;
  const AzaJson *v;
  bool good = ask(e, arena, "PUT", net_path(arena, "/_matrix/client/v3/rooms/%s/send/%s/%s", room, kind, txn), body, &v, p);
  if ((echo = by_txn(e, txn))) echo->submitting = false;
  if (!good) return false;
  *event = str_at(v, "event_id");
  return event->at || problem(p, INVALID, "The server's answer had no event id");
#undef ECHO
}

static Echo *next_of(Engine *e, AzaStr room) {
  for (size_t i = 0; i < e->sends.count; i++) if (aza_same(e->sends.items[i]->room, room) && e->sends.items[i]->state == ECHO_SENDING) return e->sends.items[i];
  return NULL;
}

static void drive(Engine *e, void *of) {
  AzaStr room = aza_str(of);
  for (Echo *echo; !e->stopped && (echo = next_of(e, room));) {
    AzaArena arena = {0};
    AzaStr txn = aza_put_str(&arena, echo->txn), event = AZA_NONE;
    Problem p = {0};
    echo->taken = true;
    bool good = send_one(e, txn, &arena, &event, &p);
    // Sync, or taking it back, may have retired it already.
    echo = by_txn(e, txn);
    if (echo) echo->taken = false;
    if (e->closed || (!good && (p.is == SIGNED_OUT || p.is == NOT_SIGNED_IN))) {  // it waits as it is, for the same person to sign in again
      problem_free(&p), aza_arena_free(&arena);
      break;
    }
    if (echo) {
      if (good) echo->state = ECHO_SENT, echo->event = aza_put_str(&echo->arena, event), echo->counted = false;
      else if (p.is == CANCELLED) drop(e, echo);
      else if (problem_passes(&p) && echo->attempts < MOST_TRIES) {
        uint64_t wait = p.retry_ms.is ? p.retry_ms.n : 1000ull << echo->attempts;
        echo->attempts++;
        // Taking it back must free the next one now.
        UNTIL(e, wait < 30000 || p.retry_ms.is ? wait : 30000, !by_txn(e, txn) || e->poke);
      } else {
        aza_log("a send failed: %d %s", p.status, p.code);
        echo->state = problem_passes(&p) ? ECHO_AGAIN : ECHO_FAILED, echo->error = aza_put_str(&echo->arena, aza_str(p.message)), echo->counted = false;
      }
      if (!e->closed) send_save(e), chat_changed(e, room);
    }
    problem_free(&p), aza_arena_free(&arena);
  }
  map_take(&e->sending, room);
}

void send_drive(Engine *e, AzaStr room) {
  if (map_has(&e->sending, room) || e->stopped) return;
  map_put(&e->sending, room, NULL);
  engine_go(e, drive, aza_text(room), free);
}

// Behind those already on their way, in the order of those that wait.
static void again(Engine *e, size_t i) {
  Echo *echo = e->sends.items[i];
  size_t last = i;
  bool active = false;
  for (size_t k = 0; k < e->sends.count; k++) {
    const Echo *one = e->sends.items[k];
    if (!aza_same(one->room, echo->room)) continue;
    if (one->state == ECHO_SENT && k > last) last = k;
    if (one->state == ECHO_SENDING && !active && map_has(&e->sending, echo->room)) {
      active = true;
      if (k > last) last = k;
    }
  }
  echo->state = ECHO_SENDING, echo->attempts = 0;
  memmove(e->sends.items + i, e->sends.items + i + 1, (last - i) * sizeof *e->sends.items);
  e->sends.items[last] = echo;
}
static void recover(Engine *e) {
  for (bool any = true; any;) {
    any = false;
    for (size_t i = e->sends.count; i-- > 0 && !any;) if (e->sends.items[i]->state == ECHO_AGAIN) again(e, i), any = true;
  }
}

bool send_retry(Engine *e, AzaStr room, AzaStr id, Problem *p) {
  size_t i = 0;
  while (i < e->sends.count && !(aza_same(e->sends.items[i]->room, room) && (aza_same(e->sends.items[i]->id, id) || aza_same(e->sends.items[i]->txn, id)) &&
                                 (e->sends.items[i]->state == ECHO_FAILED || e->sends.items[i]->state == ECHO_AGAIN))) i++;
  if (i == e->sends.count) return problem(p, INVALID, "Nothing to send again");
  if (e->sends.items[i]->file && !e->sends.items[i]->upload) return problem(p, INVALID, "The file has gone. Attach it again.");
  again(e, i);
  chat_changed(e, room), send_save(e), send_drive(e, room);
  return true;
}

// Drops one that hasn't gone yet; `was` false when it has, or is going.
bool send_cancel(Engine *e, AzaStr room, AzaStr id, bool *was, Problem *p) {
  Echo *echo = send_find(e, room, id);
  *was = echo && echo->state != ECHO_SENT && !echo->submitting;
  if (!*was) return true;
  if (echo->upload) aza_cancel(echo->upload->cancel);
  drop(e, echo);
  chat_changed(e, room);
  // This can be the last thing done before the app is suspended: that it's gone, and its file, is stored as one.
  return save_with(e, batch_new(), p);
}

void send_resume(Engine *e) {
  recover(e);
  Map rooms = {0};
  for (size_t i = 0; i < e->sends.count; i++) if (e->sends.items[i]->state == ECHO_SENDING) map_put(&rooms, e->sends.items[i]->room, NULL);
  MAP_EACH(r, &rooms) chat_changed(e, r->key), send_drive(e, r->key);
  map_free(&rooms, NULL);
}

bool send_event_id(Engine *e, AzaStr room, AzaStr id, AzaArena *arena, AzaStr *out, Problem *p) {
#define WAITING() (send_find(e, room, id) && send_find(e, room, id)->state == ECHO_SENDING)
  UNTIL(e, 30000, !WAITING());
#undef WAITING
  if (engine_over(e, p)) return false;
  const Echo *echo = send_find(e, room, id);
  if (echo && echo->state == ECHO_SENT) { *out = aza_put_str(arena, echo->event); return true; }
  if (echo) return problem(p, INVALID, "%.*s", AZA_ARG(echo->state == ECHO_SENDING ? S("The message is still sending") : echo->error));
  // Gone from the queue: it has arrived, and the timeline has it under its transaction.
  AzaStr txn = aza_starts(id, S("txn:")) ? aza_from(id, 4) : id;
  const Chat *c = chat_of(e, room);
  for (size_t i = c ? c->events.count : 0; i-- > 0;) if (text_same(event_txn(c->events.items[i]), txn)) { *out = aza_put_str(arena, c->events.items[i]->id); return true; }
  return problem(p, INVALID, "That message isn't there");
}

// ---- arrived

// A room sends one at a time: if sync skipped messages confirmed before this one, they belong in the gap before it, and their echoes mustn't follow it
// at the bottom.
static void arrived(Engine *e, AzaStr room, AzaStr txn) {
  const Echo *found = by_txn(e, txn);
  if (!found || !aza_same(found->room, room)) return;
  bool before = echo_is_message(found) && found->state != ECHO_FAILED && found->state != ECHO_AGAIN;
  AzaArena arena = {0};
  AzaStr thread = aza_put_str(&arena, found->thread);
  txn = aza_put_str(&arena, txn);
  for (size_t i = 0; i < e->sends.count;) {
    const Echo *one = e->sends.items[i];
    bool same = aza_same(one->room, room) && text_same(one->thread, thread), it = same && aza_same(one->txn, txn);
    if (it || (same && before && one->state == ECHO_SENT && echo_is_message(one))) send_drop(e, i);
    else i++;
    if (it) before = false;
  }
  aza_arena_free(&arena);
}

// Those this device sent take over their echoes, so that each shows once, in the row its echo had. Sync matches its own by the transaction; this also
// finds one that came another way, with a page that fills a gap.
void send_claim(Engine *e, AzaStr room, Record *recs, size_t count, AzaArena *arena) {
  size_t before = e->sends.count;
  if (!count || !before) return;
  for (size_t i = 0; i < count; i++) {
    if (recs[i].txn.at) continue;
    AzaStr id = str_at(aza_json_read(arena, recs[i].raw, NULL), "event_id");
    for (size_t k = 0; k < e->sends.count && id.at && !recs[i].txn.at; k++) {
      const Echo *one = e->sends.items[k];
      if (aza_same(one->room, room) && one->state == ECHO_SENT && aza_same(one->event, id)) recs[i].txn = aza_put_str(arena, one->txn);
    }
  }
  for (size_t i = 0; i < count; i++) if (recs[i].txn.at) arrived(e, room, recs[i].txn);
  if (e->sends.count != before) e->claimed++;
}

bool send_restore(Engine *e, Problem *p) {
  AzaArena arena = {0};
  AzaStr all, files;
  AzaError error = {0};
  bool good;
  AWAY(e) good = archive_meta(e->store, &arena, "sends", &all, &error) && archive_meta(e->store, &arena, "send_files", &files, &error);
  if (!good) { aza_arena_free(&arena); return problem_of(p, &error); }  // an error isn't an empty queue, to be written back as one
  Unpack u = {.rest = all}, f = {.rest = files};
  const AzaJson *echoes = all.at ? unpack_json(&u, &arena) : NULL, *names = files.at ? unpack_json(&f, &arena) : NULL;
  if (aza_json_is(names, AZA_LISTED)) AZA_EACH(n, names) if (aza_json_str(n).at) map_put(&e->stored_files, n->text, NULL);
  if (aza_json_is(echoes, AZA_LISTED)) AZA_EACH(v, echoes) {
    Echo *echo = echo_of(v);
    if (echo) AZA_PUSH(&e->sends, echo);
  }
  if (!e->sends.count && !e->stored_files.count) { aza_arena_free(&arena); return true; }
  recover(e);
  // Sync may have stored the server's copy since the queue was last saved.
  for (size_t i = 0; good && i < e->sends.count; i++) {
    const Echo *echo = e->sends.items[i];
    if (echo->state != ECHO_SENT) continue;
    AzaStr room = aza_put_str(&arena, echo->room), id = aza_put_str(&arena, echo->event), txn = aza_put_str(&arena, echo->txn);
    Map at = {0};
    if (chat_of(e, room)) AWAY(e) good = archive_positions(e->store, room, &(Texts){.items = &id, .count = 1}, &at, &error);
    if (good && (!chat_of(e, room) || at.count)) arrived(e, room, txn), i = SIZE_MAX;
    map_free(&at, free);
  }
  for (size_t i = 0; good && i < e->sends.count; i++) {
    Echo *echo = e->sends.items[i];
    if (!echo->file) continue;
    AzaStr bytes, small = AZA_NONE;
    AWAY(e) good = archive_file(e->store, &arena, file_key(&arena, echo->local, false), &bytes, &error) &&
                   (!echo->small_type.at || archive_file(e->store, &arena, file_key(&arena, echo->local, true), &small, &error));
    if (!good) break;
    if (!bytes.at) {
      if (uploaded(echo)) echo->file = false;
      else if (echo->state == ECHO_SENDING) echo->state = ECHO_FAILED, echo->error = S("The file has gone. Attach it again.");
      continue;
    }
    echo->upload = upload_new(&(Upload){.local = echo->local, .type = echo->type, .name = echo->name, .small_type = echo->small_type, .bytes = bytes, .small = small});
    if (!uploaded(echo) && echo->state == ECHO_SENDING) echo->counted = true, echo->all = upload_size(echo->upload);
  }
  aza_arena_free(&arena);
  if (!good) return problem_of(p, &error);
  send_save(e);
  send_resume(e);
  return true;
}
