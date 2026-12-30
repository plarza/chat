// Power levels and push rules, against the Rust engine.
#include "../pack.h"
#include "../rules.h"
#include "oracle.h"

#include "../../.deps/protocol/c/base/snap.h"

#define ONE_OF(d, ...) ((const char *const[]){__VA_ARGS__}[below(d, sizeof((const char *const[]){__VA_ARGS__}) / sizeof(char *))])
typedef AzaJsonOut Out;
static void key(Out *o, const char *k) { aza_json_key(o, k); }
static void text(Out *o, const char *s) { aza_json_put_text(o, s); }
static void raw(Out *o, const char *s) { aza_json_put_raw(o, aza_str(s)); }
static const char *a_level(Dice *d) { return ONE_OF(d, "0", "50", "100", "\"50\"", "-1", "25", "49", "null", "9007199254740991"); }
static const char *a_user(Dice *d) { return ONE_OF(d, "@a:x", "@b:x", "@me:x", "@c:y.org"); }

static void a_room(Dice *d, Out *o) {
  AzaBuf b = {0};
  Out in = {.buf = &b};
  aza_json_open(o);
  key(o, "id"), text(o, ONE_OF(d, "!r:x", "!Other:y.org"));
  key(o, "membership"), text(o, "Joined");
  key(o, "joined_count"), aza_json_put_uint(o, below(d, 5));
  key(o, "state"), aza_json_open(o);
  if (chance(d, 2)) {
    key(o, "m.room.create"), aza_json_open(o), key(o, "");
    aza_json_open(&in), key(&in, "sender"), text(&in, a_user(d)), key(&in, "content"), aza_json_open(&in);
    if (chance(d, 2)) key(&in, "room_version"), text(&in, ONE_OF(d, "1", "11", "12", "13", "org.matrix.hydra.11", "x"));
    if (chance(d, 2)) key(&in, "creator"), text(&in, a_user(d));
    if (chance(d, 2)) key(&in, "additional_creators"), aza_json_open_list(&in), text(&in, a_user(d)), raw(&in, "3"), aza_json_close_list(&in);
    aza_json_close(&in), aza_json_close(&in);
    aza_json_put_str(o, aza_all(&b)), aza_json_close(o);
  }
  if (chance(d, 2)) {
    aza_clear(&b), in = (Out){.buf = &b};
    aza_json_open(&in), key(&in, "content"), aza_json_open(&in);
    static const char *const fields[] = {"users_default", "events_default", "state_default", "invite", "kick", "ban", "redact"};
    for (int i = 0; i < 7; i++) if (chance(d, 2)) key(&in, fields[i]), raw(&in, a_level(d));
    if (chance(d, 2)) { key(&in, "users"), aza_json_open(&in); for (int i = 0; i < 4; i++) if (chance(d, 2)) key(&in, (const char *[]){"@a:x", "@b:x", "@me:x", "@c:y.org"}[i]), raw(&in, a_level(d)); aza_json_close(&in); }
    if (chance(d, 2)) key(&in, "events"), aza_json_open(&in), key(&in, ONE_OF(d, "m.room.message", "m.room.name")), raw(&in, a_level(d)), aza_json_close(&in);
    if (chance(d, 2)) key(&in, "notifications"), aza_json_open(&in), key(&in, "room"), raw(&in, a_level(d)), aza_json_close(&in);
    aza_json_close(&in), aza_json_close(&in);
    key(o, "m.room.power_levels"), aza_json_open(o), key(o, ""), aza_json_put_str(o, aza_all(&b)), aza_json_close(o);
  }
  if (chance(d, 2)) key(o, "m.room.member"), aza_json_open(o), key(o, "@me:x"), text(o, ONE_OF(d, "{\"content\":{\"displayname\":\"Jo\"}}", "{\"content\":{\"displayname\":\"M?i*\"}}", "{\"content\":{}}")), aza_json_close(o);
  aza_json_close(o), aza_json_close(o);
  aza_free(&b);
}
static void make_power(Dice *d, AzaBuf *arg) { a_room(d, &(Out){.buf = arg}); }

static void some_words(Dice *d, Out *o, bool pattern) {
  AzaBuf b = {0};
  bool star = true;
  for (size_t n = below(d, pattern ? 4 : 8); n--;) {
    const char *w = pattern && !star && chance(d, 3) ? ONE_OF(d, "*", "?", "*") : ONE_OF(d, "jo", "Jo", "JO", " ", "_", "-", ".", "é", "日本", "mira", "a", "\n", "İ", "1", "m.", "@me:x", " jo ");
    star = strchr("*?", *w) != NULL;
    aza_add_text(&b, w);
  }
  if (pattern && b.length == 0) aza_add_text(&b, "*");
  aza_json_put_str(o, aza_all(&b));
  aza_free(&b);
}

static void some_actions(Dice *d, Out *o) {
  raw(o, ONE_OF(d, "[]", "[\"notify\"]", "[\"dont_notify\"]", "[\"notify\",{\"set_tweak\":\"highlight\"}]", "[\"notify\",{\"set_tweak\":\"highlight\",\"value\":false}]", "[{\"set_tweak\":\"highlight\",\"value\":true}]",
                "[\"coalesce\",{\"set_tweak\":\"sound\",\"value\":\"x\"}]"));
}

static void a_rule(Dice *d, Out *o, int kind) {
  aza_json_open(o);
  key(o, "rule_id"), text(o, kind == 3 ? ONE_OF(d, "!r:x", "!Other:y.org") : kind == 4 ? a_user(d) : ONE_OF(d, "!r:x", "a", "b", ".m.rule.x"));
  key(o, "enabled"), aza_json_put_bool(o, !chance(d, 4));
  key(o, "default"), aza_json_put_bool(o, chance(d, 2));
  key(o, "actions"), some_actions(d, o);
  if (kind == 1) key(o, "pattern"), some_words(d, o, true);
  if (kind == 0 || kind == 2 || kind == 5) {
    key(o, "conditions"), aza_json_open_list(o);
    for (size_t n = below(d, 3); n--;) {
      static const char *const kinds[] = {"event_match", "event_match", "event_match", "contains_display_name", "room_member_count", "sender_notification_permission", "event_property_is", "event_property_contains", "x"};
      size_t k = below(d, 9);
      const char *path = ONE_OF(d, "content.body", "content.body", "type", "room_id", "sender", "state_key", "content.m\\.mentions.room", "content.m\\.mentions.user_ids", "content.m.mentions.room",
                                "content.n", "content.a\\\\b", "content.a\\b", "content", "content.in.deep", "content.in", "content.nil", "origin_server_ts", "");
      aza_json_open(o), key(o, "kind"), text(o, kinds[k]);
      if (k != 3 && k != 4) key(o, "key"), text(o, k == 5 ? ONE_OF(d, "room", "room", "x") : path);
      if (k < 3) { key(o, "pattern"); if (chance(d, 2)) some_words(d, o, true); else text(o, ONE_OF(d, "m.room.*", "@A:x", "!r:?", "m.room.message", "", "*")); }
      if (k == 4) key(o, "is"), text(o, ONE_OF(d, "2", "==2", "<3", "<=2", ">1", ">=3"));
      if (k == 6 || k == 7) key(o, "value"), raw(o, ONE_OF(d, "true", "false", "null", "3", "\"@me:x\"", "\"jo\"", "1"));
      aza_json_close(o);
    }
    aza_json_close_list(o);
  }
  aza_json_close(o);
}

static void make_rules(Dice *d, AzaBuf *arg) {
  Out o = {.buf = arg};
  AzaBuf b = {0};
  Out in = {.buf = &b};
  aza_json_open(&o);
  key(&o, "room"), a_room(d, &o);
  key(&o, "rules");
  if (chance(d, 3)) raw(&o, "null");
  else {
    static const char *const kinds[] = {"override", "content", "postcontent", "room", "sender", "underride"};
    aza_json_open(&o), key(&o, "global"), aza_json_open(&o);
    for (int k = 0; k < 6; k++) if (k != 2 && chance(d, 2)) {
      key(&o, kinds[k]), aza_json_open_list(&o);
      a_rule(d, &o, k);  // two of one id are one to Rust
      aza_json_close_list(&o);
    }
    aza_json_close(&o), aza_json_close(&o);
  }
  aza_json_open(&in);
  key(&in, "type"), text(&in, ONE_OF(d, "m.room.message", "m.room.message", "m.room.message", "m.room.encrypted", "m.reaction", "m.room.member", "m.room.tombstone", "m.call.invite"));
  key(&in, "sender"), text(&in, a_user(d)), key(&in, "event_id"), text(&in, "$1"), key(&in, "origin_server_ts"), aza_json_put_uint(&in, 3);
  if (chance(d, 4)) key(&in, "state_key"), text(&in, ONE_OF(d, "", "@me:x"));
  key(&in, "content"), aza_json_open(&in);
  key(&in, "body"), some_words(d, &in, false);
  if (chance(d, 4)) key(&in, "msgtype"), text(&in, ONE_OF(d, "m.text", "m.notice"));
  if (chance(d, 4)) key(&in, "membership"), text(&in, "invite");
  if (chance(d, 2)) key(&in, "m.mentions"), raw(&in, ONE_OF(d, "{\"room\":true}", "{\"user_ids\":[\"@me:x\",[1],3]}", "{\"user_ids\":[]}", "{}", "{\"room\":true,\"user_ids\":[null]}"));
  if (chance(d, 4)) key(&in, "m.relates_to"), raw(&in, ONE_OF(d, "{\"rel_type\":\"m.replace\"}", "{\"rel_type\":\"m.thread\"}"));
  if (chance(d, 4)) key(&in, "n"), raw(&in, ONE_OF(d, "3", "1", "3.0", "true", "[3,1.5]", "9007199254740993"));
  if (chance(d, 4)) key(&in, "a\\b"), raw(&in, "\"jo\"");
  if (chance(d, 4)) key(&in, "in"), raw(&in, ONE_OF(d, "{\"deep\":\"jo\"}", "{}"));
  if (chance(d, 4)) key(&in, "nil"), raw(&in, "null");
  aza_json_close(&in), aza_json_close(&in);
  key(&o, "event"), aza_json_open(&o), key(&o, "seq"), raw(&o, "1"), key(&o, "raw"), aza_json_put_str(&o, aza_all(&b)), aza_json_close(&o);
  aza_json_close(&o);
  aza_free(&b);
}

static void room_of(const AzaJson *arg, Room *r) {
  AzaBuf b = {0};
  pack_json(&b, arg);
  room_unpack(aza_all(&b), r);
  aza_free(&b);
}

static void ours_power(AzaBuf *out, const AzaJson *arg) {
  Room r = {0};
  room_of(arg, &r);
  AzaArena arena = {0};
  Power p = power_of(&r, &arena);
  Out o = {.buf = out};
  aza_json_open_list(&o);
  for (int i = 0; i < 4; i++) {
    AzaStr u = aza_str((const char *[]){"@a:x", "@b:x", "@me:x", "@c:y.org"}[i]);
    aza_json_open_list(&o), aza_json_put_int(&o, power_user(&p, u));
    for (int k = 0; k < 4; k++) aza_json_put_bool(&o, power_can(&p, u, (const char *[]){"invite", "kick", "ban", "redact"}[k]));
    aza_json_put_bool(&o, power_can_send(&p, u, "m.room.message", false)), aza_json_put_bool(&o, power_can_send(&p, u, "m.room.name", true));
    aza_json_close_list(&o);
  }
  aza_json_close_list(&o);
  power_free(&p), aza_arena_free(&arena), room_free(&r);
}

static void ours_rules(AzaBuf *out, const AzaJson *arg) {
  Room r = {0};
  room_of(aza_json_get(arg, "room"), &r);
  AzaArena arena = {0};
  Power p = power_of(&r, &arena);
  AzaStr me = S("@me:x");
  Record rec = {.raw = aza_json_str_at(arg, "event.raw")};
  const Event *e = event_new(&rec);
  Rules rules = rules_of(&arena, aza_json_get(arg, "rules"), me);
  Asked a = {.me = me, .name = text_or(member_name(room_state(&r, &arena, "m.room.member", me)), me), .room = r.id, .members = r.joined, .power = &p};
  Verdict v = rules_ask(&rules, &a, e);
  Out o = {.buf = out};
  aza_json_open_list(&o), aza_json_put_bool(&o, v.tells), aza_json_put_bool(&o, v.loud), aza_json_put_text(&o, aza_json_get(arg, "rules")->kind == AZA_NULL ? NULL : rules_room(&rules, r.id)), aza_json_close_list(&o);
  aza_snap_drop(e), power_free(&p), aza_arena_free(&arena), room_free(&r);
}

int main(int count, char **args) {
  size_t cases = count > 1 ? strtoull(args[1], NULL, 10) : 1 << 18;
  Match power = {.name = "power", .make = make_power, .ours = ours_power, .cases = cases}, rules = {.name = "rules", .make = make_rules, .ours = ours_rules, .cases = cases};
  bool ok = match(&power);
  return !match(&rules) || !ok;
}
