// Events and rooms nobody ever sent: mostly as they should be, now and then with something else where a text or a number belongs.
#pragma once

#include "../pack.h"
#include "../says.h"
#include "oracle.h"

#define ONE_OF(d, ...) ((const char *const[]){__VA_ARGS__}[below(d, sizeof((const char *const[]){__VA_ARGS__}) / sizeof(char *))])

static const char *a_user(Dice *d) { return ONE_OF(d, "@a:x", "@b:x", "@mira:aza.network", "@:x", "me", "@me:x", "@me:x", "@c:y.org"); }
static _Thread_local size_t id_count = 8;
static const char *an_id(Dice *d) {
  static _Thread_local char id[8][24];
  static _Thread_local int next;
  char *at = id[next++ % 8];
  size_t n = below(d, id_count + 2);
  snprintf(at, 24, n == id_count ? "$gone" : n > id_count ? "$far" : "$%zu", n);
  return at;
}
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

[[maybe_unused]] static void a_room(Dice *d, Out *o) {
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


static bool record_of(const AzaJson *arg, AzaBuf *b, Record *r) { return pack_json(b, arg), record_unpack(aza_all(b), r); }
