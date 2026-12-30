// Events, rooms and the rows made of them, against the Rust engine.
#include "../pack.h"
#include "../says.h"
#include "oracle.h"

#include "../../.deps/protocol/c/base/snap.h"

// ---- made up

#define ONE_OF(d, ...) ((const char *const[]){__VA_ARGS__}[below(d, sizeof((const char *const[]){__VA_ARGS__}) / sizeof(char *))])

static const char *a_user(Dice *d) { return ONE_OF(d, "@a:x", "@b:x", "@mira:aza.network", "@:x", "me", "@me:x", "@me:x", "@c:y.org"); }
static const char *an_id(Dice *d) { return ONE_OF(d, "$0", "$1", "$2", "$3", "$4", "$5", "$6", "$7", "$gone", "$far"); }
static const char *a_word(Dice *d) {
  return ONE_OF(d, "", " ", "Mira", "Mira", "Jo", "a <b> & \"c\"", "👍", "🎉🎉", "1️⃣", "é日本", "hello there", "> quoted\n> more\n\nthe answer\nand on", "> only",
                ">no\nyes\r\n", "[Mira](https://matrix.to/#/@mira:x) hi", "x [@Jo](https://matrix.to/#/@jo:x) and [](https://matrix.to/#/@no:x)", "a\\u0000b", "mxc://a/b",
                "<mx-reply>old</mx-reply>new", "</mx-reply>x<mx-reply>", "www.x.y", "\u2003");
}
static const char *odd(Dice *d) { return ONE_OF(d, "null", "3", "-4", "2.5", "123456.75", "true", "[]", "{}", "\"s\"", "[1,\"a\",null]", "{\"b\":1,\"a\":[2]}", "18446744073709551615", "-0.0"); }

typedef AzaJsonOut Out;
static void key(Out *o, const char *k) { aza_json_key(o, k); }
static void text(Out *o, const char *s) { aza_json_put_text(o, s); }
static void raw(Out *o, const char *s) { aza_json_put_raw(o, aza_str(s)); }
// Mostly there and what it should be, sometimes not there, now and then something else.
static bool maybe(Dice *d, Out *o, const char *k, size_t in) {
  if (!chance(d, in)) return false;
  key(o, k);
  if (!chance(d, 16)) return true;
  raw(o, odd(d));
  return false;
}
static void words(Dice *d, Out *o, const char *k, size_t in, const char *is) { if (maybe(d, o, k, in)) text(o, is); }
static void number(Dice *d, Out *o, const char *k, size_t in) { if (maybe(d, o, k, in)) raw(o, ONE_OF(d, "0", "1", "3", "640", "480.5", "100000", "5000000000", "3e19")); }
static void truth(Dice *d, Out *o, const char *k, size_t in) { if (maybe(d, o, k, in)) aza_json_put_bool(o, chance(d, 2)); }

static void relation(Dice *d, Out *o) {
  if (!maybe(d, o, "m.relates_to", 2)) return;
  aza_json_open(o);
  words(d, o, "rel_type", 1, ONE_OF(d, "m.replace", "m.annotation", "m.reference", "m.thread", "m.thread", "x"));
  words(d, o, "event_id", 1, an_id(d));
  words(d, o, "key", 1, ONE_OF(d, "👍", "❤️", "", "x"));
  truth(d, o, "is_falling_back", 4);
  if (maybe(d, o, "m.in_reply_to", 3)) aza_json_open(o), words(d, o, "event_id", 1, an_id(d)), aza_json_close(o);
  aza_json_close(o);
}

static void poll_words(Dice *d, Out *o) {
  aza_json_open(o);
  if (maybe(d, o, "m.text", 2)) {
    if (chance(d, 2)) text(o, a_word(d));
    else aza_json_open_list(o), aza_json_open(o), words(d, o, "body", 1, a_word(d)), aza_json_close(o), aza_json_close_list(o);
  }
  words(d, o, "org.matrix.msc1767.text", 2, a_word(d)), words(d, o, "body", 2, a_word(d));
  words(d, o, "id", 2, ONE_OF(d, "1", "2", "3")), words(d, o, "m.id", 2, ONE_OF(d, "1", "2", "3"));
  aza_json_close(o);
}

static void said(Dice *d, Out *o, const char *kind, bool edit) {  // a content
  aza_json_open(o);
  if (!edit) relation(d, o);
  if (strstr(kind, "poll")) {
    bool start = strstr(kind, "start");
    if (start && maybe(d, o, ONE_OF(d, "m.poll", "org.matrix.msc3381.poll.start"), 1)) {
      aza_json_open(o);
      if (maybe(d, o, "question", 1)) poll_words(d, o);
      number(d, o, "max_selections", 2);
      if (maybe(d, o, "answers", 1)) { aza_json_open_list(o); for (size_t n = below(d, 4); n--;) poll_words(d, o); aza_json_close_list(o); }
      aza_json_close(o);
    }
    if (!start) {
      bool new = chance(d, 2);
      if (maybe(d, o, new ? "m.selections" : "org.matrix.msc3381.poll.response", 1)) {
        if (!new) aza_json_open(o), key(o, "answers");
        aza_json_open_list(o);
        for (size_t n = below(d, 4); n--;) text(o, ONE_OF(d, "1", "2", "3", "4"));
        aza_json_close_list(o);
        if (!new) aza_json_close(o);
      }
    }
  } else if (!strcmp(kind, "m.room.member")) {
    words(d, o, "membership", 1, ONE_OF(d, "join", "join", "join", "leave", "invite", "ban", "knock", "x"));
    words(d, o, "displayname", 2, a_word(d)), words(d, o, "avatar_url", 2, "mxc://a/b"), words(d, o, "reason", 4, a_word(d));
  } else if (!strncmp(kind, "m.room.", 7) && strcmp(kind, "m.room.message")) {
    words(d, o, "name", 2, a_word(d)), words(d, o, "topic", 2, a_word(d)), words(d, o, "alias", 2, "#a:x"), words(d, o, "url", 2, "mxc://r/r");
    words(d, o, "creator", 2, "@a:x"), words(d, o, "type", 2, "m.space"), words(d, o, "redacts", 2, an_id(d)), words(d, o, "algorithm", 2, "m.megolm");
  } else {
    words(d, o, "msgtype", 1, ONE_OF(d, "m.text", "m.text", "m.notice", "m.emote", "m.image", "m.video", "m.audio", "m.file", "m.location", "x"));
    words(d, o, "body", 1, a_word(d)), words(d, o, "filename", 3, a_word(d)), words(d, o, "geo_uri", 3, "geo:1,2");
    words(d, o, "format", 2, "org.matrix.custom.html"), words(d, o, "formatted_body", 2, a_word(d));
    words(d, o, "url", 2, "mxc://a/\\\"b");
    if (maybe(d, o, "file", 4)) raw(o, "{\"url\":\"mxc://a/b\",\"key\":{\"k\":\"s\",\"alg\":\"A256CTR\"},\"n\":1.0}");
    if (maybe(d, o, "info", 2)) {
      aza_json_open(o);
      words(d, o, "mimetype", 2, "image/png"), number(d, o, "size", 2), number(d, o, "w", 2), number(d, o, "h", 2), number(d, o, "duration", 2);
      words(d, o, "xyz.amorgan.blurhash", 3, "LE"), words(d, o, "blurhash", 3, "LF"), truth(d, o, "is_animated", 3);
      words(d, o, "thumbnail_url", 3, "mxc://t/t");
      if (maybe(d, o, "thumbnail_file", 4)) raw(o, "{\"url\":\"mxc://t/f\"}");
      aza_json_close(o);
    }
    if (maybe(d, o, "org.matrix.msc1767.audio", 4)) raw(o, "{\"duration\":77,\"waveform\":[1,2,-3,4.5,\"x\",1024]}");
    if (maybe(d, o, "m.audio_details", 4)) raw(o, "{\"waveform\":[9]}");
    if (maybe(d, o, ONE_OF(d, "org.matrix.msc3245.voice", "m.voice"), 4)) raw(o, "{}");
    if (maybe(d, o, "m.mentions", 3)) aza_json_open(o), key(o, "user_ids"), aza_json_open_list(o), text(o, a_user(d)), raw(o, "3"), text(o, a_user(d)), aza_json_close_list(o), aza_json_close(o);
    if (!edit && maybe(d, o, "m.new_content", 2)) said(d, o, kind, true);
  }
  aza_json_close(o);
}

static const char *a_kind(Dice *d) {
  return ONE_OF(d, "m.room.message", "m.room.message", "m.room.message", "m.room.message", "m.sticker", "m.reaction", "m.reaction", "m.room.redaction", "m.room.member", "m.room.name",
                "m.room.topic", "m.room.create", "m.room.power_levels", "im.ponies.room_emotes", "m.poll.start", "org.matrix.msc3381.poll.start", "m.poll.response",
                "org.matrix.msc3381.poll.response", "m.poll.end", "m.call.invite", "m.rtc.notification", "m.room.encrypted", "x.other", "m.space.child");
}

static void an_event(Dice *d, Out *o, const char *kind, const char *state_key, const char *id) {
  aza_json_open(o);
  key(o, "type"), text(o, kind);
  words(d, o, "event_id", 1, id), words(d, o, "sender", 1, a_user(d));
  if (!chance(d, 64)) key(o, "origin_server_ts"), aza_json_put_uint(o, 1700000000000 + below(d, 3));
  if (state_key) key(o, "state_key"), text(o, state_key);
  if (maybe(d, o, "content", 1)) said(d, o, kind, false);
  words(d, o, "redacts", 16, an_id(d));
  if (maybe(d, o, "unsigned", 3)) {
    aza_json_open(o);
    words(d, o, "transaction_id", 2, "t1");
    if (maybe(d, o, "prev_content", 2)) said(d, o, kind, false);
    if (maybe(d, o, "redacted_because", 8)) aza_json_open(o), key(o, "content"), said(d, o, "x.reason", true), aza_json_close(o);
    aza_json_close(o);
  }
  aza_json_close(o);
}

static bool states(const char *kind) { return (!strncmp(kind, "m.room.", 7) && strcmp(kind, "m.room.message") && strcmp(kind, "m.room.redaction") && strcmp(kind, "m.room.encrypted")) || strstr(kind, "ponies") || strstr(kind, "space"); }

static void a_record(Dice *d, Out *o, int64_t seq, const char *id) {
  AzaBuf b = {0}, c = {0};
  const char *kind = a_kind(d);
  bool state = states(kind);
  an_event(d, &(Out){.buf = &b}, kind, state && !chance(d, 16) ? strcmp(kind, "m.room.member") ? "" : a_user(d) : NULL, id);
  aza_json_open(o);
  key(o, "seq"), aza_json_put_int(o, seq);
  key(o, "raw"), aza_json_put_str(o, chance(d, 64) ? S("{\"type\":3}") : aza_all(&b));
  if (!strcmp(kind, "m.room.encrypted") && !chance(d, 4)) {
    Out in = {.buf = &c};
    kind = ONE_OF(d, "m.room.message", "m.room.message", "m.reaction", "m.poll.start", "m.poll.response");
    aza_json_open(&in), key(&in, "type"), text(&in, kind);
    if (maybe(d, &in, "content", 1)) said(d, &in, kind, false);
    aza_json_close(&in);
    key(o, "clear"), aza_json_put_str(o, chance(d, 32) ? S("nonsense") : aza_all(&c));
  }
  if (chance(d, 8)) key(o, "shield"), raw(o, ONE_OF(d, "[true,\"Bad\"]", "[false,\"Hm\"]", "null"));
  if (chance(d, 8)) key(o, "utd"), raw(o, ONE_OF(d, "{\"session_id\":\"s\",\"cause\":\"No key\"}", "{\"session_id\":null,\"cause\":\"\"}", "{\"cause\":\"c\"}"));
  if (chance(d, 8)) key(o, "txn"), text(o, "t2");
  if (chance(d, 16)) key(o, "redacted_by"), text(o, "$r");
  aza_json_close(o);
  aza_free(&b), aza_free(&c);
}

static void state_json(Dice *d, Out *o, const char *kind, const char *state_key) {
  AzaBuf b = {0};
  an_event(d, &(Out){.buf = &b}, kind, state_key, "$s");
  if (chance(d, 64)) text(o, "nonsense"); else aza_json_put_str(o, aza_all(&b));
  aza_free(&b);
}

static void a_room(Dice *d, Out *o) {
  aza_json_open(o);
  key(o, "id"), text(o, "!r:x");
  key(o, "membership"), text(o, ONE_OF(d, "Joined", "Joined", "Invited", "Left", "Knocked", "Banned"));
  if (chance(d, 4)) key(o, "server_name"), text(o, a_word(d));
  if (chance(d, 4)) key(o, "server_avatar"), text(o, "mxc://s/s");
  if (chance(d, 2)) {
    key(o, "heroes"), aza_json_open_list(o);
    for (size_t n = below(d, 5); n--;) {
      aza_json_open(o), key(o, "user_id"), text(o, a_user(d));
      if (chance(d, 2)) key(o, "displayname"), text(o, a_word(d));
      if (chance(d, 2)) key(o, "avatar_url"), text(o, "mxc://h/h");
      aza_json_close(o);
    }
    aza_json_close_list(o);
  }
  key(o, "joined_count"), aza_json_put_uint(o, below(d, chance(d, 2) ? 5 : 100000));
  key(o, "highlight_count"), aza_json_put_uint(o, roll(d) >> below(d, 64));
  key(o, "state"), aza_json_open(o);
  static const char *const kinds[] = {"im.ponies.room_emotes", "m.call.member", "m.room.canonical_alias", "m.room.create", "m.room.encryption", "m.room.member", "m.room.name", "org.matrix.msc3401.call.member"};
  static const char *const users[] = {"@:x", "@a:x", "@b:x", "@c:y.org", "@me:x", "@mira:aza.network", "@z:x", "me"};  // in order
  for (int k = 0; k < 8; k++) {
    if (!chance(d, k == 5 ? 1 : 3)) continue;
    key(o, kinds[k]), aza_json_open(o);
    if (k == 1 || k == 7) for (int i = 0; i < 3; i++) {
      if (chance(d, 2)) key(o, users[i]), text(o, ONE_OF(d, "{\"sender\":\"@a:x\",\"content\":{}}", "{\"sender\":\"@a:x\",\"content\":{\"x\":1}}", "{\"sender\":\"@b:x\",\"content\":{\"memberships\":[]}}", "{\"sender\":\"@b:x\",\"content\":{\"memberships\":[1]}}"));
    } else if (k == 5) { for (int i = 0; i < 8; i++) if (chance(d, 2)) key(o, users[i]), state_json(d, o, kinds[k], users[i]); }
    else key(o, ""), state_json(d, o, kinds[k], "");
    aza_json_close(o);
  }
  aza_json_close(o);
  if (chance(d, 3)) {
    key(o, "stripped"), aza_json_open_list(o);
    for (size_t n = below(d, 6); n--;) {
      const char *kind = ONE_OF(d, "m.room.member", "m.room.member", "m.room.name", "m.room.create", "m.room.canonical_alias");
      state_json(d, o, kind, strcmp(kind, "m.room.member") ? "" : a_user(d));
    }
    aza_json_close_list(o);
  }
  if (chance(d, 4)) key(o, "account_data"), raw(o, "{\"m.fully_read\":{\"event_id\":\"$1\"},\"m.tag\":{\"tags\":{\"m.favourite\":{\"order\":0.5}}},\"x\":[null,-129,70000,-3000000000]}");
  if (chance(d, 4)) key(o, "receipts"), raw(o, "{\"@a:x\":{\"event_id\":\"$1\",\"ts\":5,\"thread\":null},\"@b:x\":{\"event_id\":\"$2\",\"ts\":1700000000000,\"thread\":\"main\"}}");
  if (chance(d, 4)) key(o, "chunks"), raw(o, "[{\"id\":1,\"lo\":6442450944,\"hi\":6442450999,\"back\":\"t\"},{\"id\":2,\"lo\":-5,\"hi\":7,\"back\":null}]");
  aza_json_close(o);
}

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

static bool record_of(const AzaJson *arg, AzaBuf *b, Record *r) { return pack_json(b, arg), record_unpack(aza_all(b), r); }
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
