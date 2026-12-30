#include "rules.h"

#include <stdio.h>
#include <stdlib.h>

#include "../.deps/protocol/c/base/unicode.h"

// ---- power

static bool level(const AzaJson *v, int64_t *out) { return (aza_json_is(v, AZA_NUMBER) || aza_json_is(v, AZA_STRING)) && aza_int(v->text, out); }

Power power_of(const Room *r, AzaArena *arena) {
  Power p = {.levels = room_state(r, arena, "m.room.power_levels", S(""))};
  if (aza_json_is_null(p.levels)) p.levels = NULL;
  const AzaJson *create = room_state_event(r, arena, "m.room.create", S("")), *c = aza_json_get(create, "content");
  if (!create) return p;
  AzaStr version = text_or(str_at(c, "room_version"), S("1")), sender = str_at(create, "sender"), creator = str_at(c, "creator");
  uint64_t n;
  p.founded = aza_uint(version, &n) ? n >= 12 && n <= UINT32_MAX : text_is(version, "org.matrix.hydra.11");
  if (p.founded) {
    if (sender.at) AZA_PUSH(&p.creators, sender);
    const AzaJson *more = aza_json_get(c, "additional_creators");
    if (aza_json_is(more, AZA_LISTED)) AZA_EACH(one, more) if (aza_json_str(one).at) AZA_PUSH(&p.creators, one->text);
  } else if (!p.levels && (creator.at || sender.at)) AZA_PUSH(&p.creators, creator.at ? creator : sender);
  return p;
}

void power_free(Power *p) { free(p->creators.items), *p = (Power){0}; }

static const AzaJson *member(const AzaJson *object, AzaStr key) {  // for a key that isn't a C string
  const AzaJson *found = NULL;
  if (aza_json_is(object, AZA_OBJECT)) AZA_EACH(item, object) if (aza_same(item->key, key)) found = item;
  return found;
}

int64_t power_user(const Power *p, AzaStr user) {
  if (texts_have(&p->creators, user)) return p->levels ? INT64_MAX : 100;
  int64_t n = 0;
  if (!level(member(aza_json_get(p->levels, "users"), user), &n)) level(aza_json_get(p->levels, "users_default"), &n);
  return n;
}

static int64_t needs(const Power *p, const char *field, int64_t otherwise) {
  if (!p->levels && !strcmp(field, "state_default")) otherwise = 0;
  level(aza_json_get(p->levels, field), &otherwise);
  return otherwise;
}

bool power_can(const Power *p, AzaStr user, const char *action) { return power_user(p, user) >= needs(p, action, strcmp(action, "invite") ? 50 : 0); }

bool power_can_send(const Power *p, AzaStr user, const char *kind, bool state) {
  int64_t n;
  if (!level(aza_json_get(aza_json_get(p->levels, "events"), kind), &n)) n = state ? needs(p, "state_default", 50) : needs(p, "events_default", 0);
  return power_user(p, user) >= n;
}

bool power_can_call_all(const Power *p, AzaStr user) {
  int64_t n = 50;
  level(aza_json_get(aza_json_get(p->levels, "notifications"), "room"), &n);
  return power_user(p, user) >= n;
}

// ---- the server's rules, for an account that has none yet

#define RULE(id, on, conditions, actions) "{\"rule_id\":\"" id "\",\"default\":true,\"enabled\":" on ",\"conditions\":[" conditions "],\"actions\":[" actions "]}"
#define IS(key, pattern) "{\"kind\":\"event_match\",\"key\":\"" key "\",\"pattern\":\"" pattern "\"}"
#define TWO "{\"kind\":\"room_member_count\",\"is\":\"2\"}"
#define TELL "\"notify\""
#define SOUND ",{\"set_tweak\":\"sound\",\"value\":\"default\"}"
#define LOUD ",{\"set_tweak\":\"highlight\"}"
static const char DEFAULTS[] =
  "{\"override\":["
  RULE(".m.rule.master", "false", "", "") ","
  RULE(".m.rule.suppress_notices", "true", IS("content.msgtype", "m.notice"), "") ","
  RULE(".m.rule.invite_for_me", "true", IS("type", "m.room.member") "," IS("content.membership", "invite") "," IS("state_key", "@ME@"), TELL SOUND) ","
  RULE(".m.rule.member_event", "true", IS("type", "m.room.member"), "") ","
  RULE(".m.rule.is_user_mention", "true", "{\"kind\":\"event_property_contains\",\"key\":\"content.m\\\\.mentions.user_ids\",\"value\":\"@ME@\"}", TELL SOUND LOUD) ","
  RULE(".m.rule.is_room_mention", "true", "{\"kind\":\"event_property_is\",\"key\":\"content.m\\\\.mentions.room\",\"value\":true},{\"kind\":\"sender_notification_permission\",\"key\":\"room\"}", TELL LOUD) ","
  RULE(".m.rule.tombstone", "true", IS("type", "m.room.tombstone") "," IS("state_key", ""), TELL LOUD) ","
  RULE(".m.rule.reaction", "true", IS("type", "m.reaction"), "") ","
  RULE(".m.rule.room.server_acl", "true", IS("type", "m.room.server_acl") "," IS("state_key", ""), "") ","
  RULE(".m.rule.suppress_edits", "true", "{\"kind\":\"event_property_is\",\"key\":\"content.m\\\\.relates_to.rel_type\",\"value\":\"m.replace\"}", "")
  "],\"underride\":["
  RULE(".m.rule.call", "true", IS("type", "m.call.invite"), TELL SOUND) ","
  RULE(".m.rule.encrypted_room_one_to_one", "true", TWO "," IS("type", "m.room.encrypted"), TELL SOUND) ","
  RULE(".m.rule.room_one_to_one", "true", TWO "," IS("type", "m.room.message"), TELL SOUND) ","
  RULE(".m.rule.message", "true", IS("type", "m.room.message"), TELL) ","
  RULE(".m.rule.encrypted", "true", IS("type", "m.room.encrypted"), TELL)
  "]}";

Rules rules_of(AzaArena *arena, const AzaJson *push_rules, AzaStr me) {
  const AzaJson *global = aza_json_get(push_rules, "global");
  if (aza_json_is(global, AZA_OBJECT)) return (Rules){global};
  AzaBuf b = {0}, name = {0};
  aza_json_put_str(&(AzaJsonOut){.buf = &name}, me);
  AzaStr rest = {DEFAULTS, sizeof DEFAULTS - 1}, part = aza_split(&rest, S("@ME@")), inside = {name.at + 1, name.length - 2};
  for (; part.at; part = aza_split(&rest, S("@ME@"))) {
    if (b.length) aza_add(&b, inside);
    aza_add(&b, part);
  }
  global = aza_json_read(arena, aza_all(&b), NULL);
  aza_free(&b), aza_free(&name);
  return (Rules){global};
}

// ---- asking

static bool word(AzaStr s, size_t i) {  // ASCII's idea of a word
  if (i >= s.length) return false;
  char c = s.at[i];
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}
static bool wild(char c) { return c == '*' || c == '?'; }

// A pattern with * and ? in it, over all of a text.
static bool glob(AzaStr p, AzaStr s) {
  AzaStr star = AZA_NONE, from = AZA_NONE;
  while (s.length) {
    if (p.length && p.at[0] == '*') { p = aza_from(p, 1), star = p, from = s; continue; }
    AzaStr next = s, after = p;
    uint32_t c = aza_take_char(&next);
    if (p.length && (p.at[0] == '?' ? (after = aza_from(p, 1), true) : aza_take_char(&after) == c)) { p = after, s = next; continue; }
    if (!star.at) return false;
    aza_take_char(&from);
    p = star, s = from;
  }
  while (p.length && p.at[0] == '*') p = aza_from(p, 1);
  return !p.length;
}

// The same as words somewhere in it; neither * nor ? is the end of a line.
static bool glob_words(AzaStr p, AzaStr s) {
  size_t n = s.length;
  bool *at = AZA_ARRAY(bool, n + 1), found = false;
  for (size_t i = 0; i <= n; i++) at[i] = !i || !word(s, i - 1) || !word(s, i);
  while (p.length) {
    size_t length = 0, least = 0;
    bool any = false;
    if (wild(p.at[0])) {
      for (; length < p.length && wild(p.at[length]); length++) if (p.at[length] == '*') any = true; else least++;
      for (; least; least--) {  // one character on
        size_t from = n + 1;
        for (size_t i = 0; i <= n; i++) {
          bool starts = i == n || ((uint8_t)s.at[i] & 0xc0) != 0x80, was = at[i];
          at[i] = starts && from <= n;
          if (starts) from = was && i < n && s.at[i] != '\n' ? i : n + 1;
        }
      }
      if (any) for (size_t i = 0, on = 0; i <= n; i++) {
        bool starts = i == n || ((uint8_t)s.at[i] & 0xc0) != 0x80;
        if (starts && on) at[i] = true;
        if (starts) on = at[i] && i < n && s.at[i] != '\n';
      }
    } else {
      while (length < p.length && !wild(p.at[length])) length++;
      for (size_t i = n + 1; i-- > 0;) at[i] = i >= length && at[i - length] && !memcmp(s.at + i - length, p.at, length);
    }
    p = aza_from(p, length);
  }
  for (size_t i = 0; i <= n && !found; i++) found = at[i] && (i == n || !word(s, i) || !i || !word(s, i - 1));
  free(at);
  return found;
}

static bool as_words(AzaStr p, AzaStr s) {
  if (aza_same(s, p)) return true;
  if (!p.length) return false;
  for (size_t i = 0; i < p.length; i++) if (wild(p.at[i])) return glob_words(p, s);
  for (ptrdiff_t found; (found = aza_find(s, p)) >= 0;) {
    size_t start = (size_t)found, end = start + p.length;
    if ((!word(s, start) || !start || !word(s, start - 1)) && (end == s.length || !word(s, end - 1) || !word(s, end))) return true;
    while (start < s.length && word(s, start)) start++;
    while (start < s.length && !word(s, start)) start++;
    s = aza_from(s, start);
    if (!s.length) return false;
    if (aza_same(s, p)) return true;
  }
  return false;
}

static bool like(AzaStr s, AzaStr pattern, bool words) {
  AzaBuf a = {0}, b = {0};
  aza_add_lower(&a, s), aza_add_lower(&b, pattern);
  bool is = words ? as_words(aza_all(&b), aza_all(&a)) : glob(aza_all(&b), aza_all(&a));
  aza_free(&a), aza_free(&b);
  return is;
}

// "content.m\.mentions.room": a \ before a dot or a \ that belongs to a name. NULL when nothing is there.
static const AzaJson *at_path(const AzaJson *v, AzaStr path) {
  AzaBuf name = {0};
  for (size_t i = 0; v; i++) {
    if (i < path.length && path.at[i] == '\\') {
      if (++i < path.length && (path.at[i] == '.' || path.at[i] == '\\')) aza_add_byte(&name, (uint8_t)path.at[i]);
      else v = NULL;
    } else if (i < path.length && path.at[i] != '.') aza_add_byte(&name, (uint8_t)path.at[i]);
    else {
      v = member(v, aza_all(&name));
      aza_clear(&name);
      if (i >= path.length) break;
    }
  }
  aza_free(&name);
  return v;
}

static bool same_scalar(const AzaJson *a, const AzaJson *b) {
  int64_t x, y;
  if (!a || !b || a->kind != b->kind) return false;
  if (a->kind == AZA_STRING) return aza_same(a->text, b->text);
  if (a->kind == AZA_NUMBER) return aza_int(a->text, &x) && aza_int(b->text, &y) && x == y;
  return a->kind <= AZA_TRUE;
}

static bool counted(AzaStr is, uint64_t members) {
  bool less = aza_starts(is, S("<")), more = aza_starts(is, S(">")), equal = false;
  uint64_t n;
  if (less || more) is = aza_from(is, 1), equal = aza_starts(is, S("=")), is = aza_from(is, equal);
  else if (aza_starts(is, S("=="))) is = aza_from(is, 2);
  if (!aza_uint(is, &n)) return false;
  return less ? members < n || (equal && members == n) : more ? members > n || (equal && members == n) : members == n;
}

static bool holds_for(const AzaJson *c, const Asked *a, const AzaJson *event) {
  AzaStr kind = str_at(c, "kind"), key = str_at(c, "key"), body = str_at(aza_json_get(event, "content"), "body");
  if (text_is(kind, "event_match")) {
    AzaStr s = text_is(key, "room_id") ? a->room : aza_json_str(key.at ? at_path(event, key) : NULL), pattern = str_at(c, "pattern");
    return s.at && pattern.at && like(s, pattern, text_is(key, "content.body"));
  }
  if (text_is(kind, "contains_display_name")) return body.at && like(body, a->name, true);
  if (text_is(kind, "room_member_count")) return counted(text_or(str_at(c, "is"), S("")), a->members ? a->members : 1);
  if (text_is(kind, "sender_notification_permission")) return text_is(key, "room") && a->power && power_can_call_all(a->power, str_at(event, "sender"));
  const AzaJson *v = key.at ? at_path(event, key) : NULL, *value = aza_json_get(c, "value");
  if (text_is(kind, "event_property_is")) return same_scalar(v, value);
  if (text_is(kind, "event_property_contains") && aza_json_is(v, AZA_LISTED)) AZA_EACH(item, v) if (same_scalar(item, value)) return true;
  return false;
}

typedef enum { CONDITIONS, PATTERN, ROOM, SENDER } By;

static bool rule_fits(const AzaJson *rule, By by, const Asked *a, const AzaJson *event) {
  if (!aza_json_true(aza_json_get(rule, "enabled"))) return false;
  AzaStr id = str_at(rule, "rule_id"), body = str_at(aza_json_get(event, "content"), "body"), pattern = str_at(rule, "pattern");
  if (by == ROOM) return id.at && like(a->room, id, false);
  if (by == SENDER) return id.at && like(str_at(event, "sender"), id, false);
  if (by == PATTERN) return pattern.at && body.at && like(body, pattern, true);
  const AzaJson *all = aza_json_get(rule, "conditions");
  if (aza_json_is(all, AZA_LISTED)) AZA_EACH(c, all) if (!holds_for(c, a, event)) return false;
  return true;
}

Verdict rules_ask(const Rules *r, const Asked *a, const Event *e) {
  Verdict v = {0};
  if (aza_same(e->sender, a->me)) return v;
  AzaJson fields[4] = {{.kind = AZA_NULL}, {.kind = AZA_STRING, .key = S("type"), .text = e->kind}, {.kind = AZA_STRING, .key = S("sender"), .text = e->sender},
                       {.kind = e->state_key.at ? AZA_STRING : AZA_NULL, .key = S("state_key"), .text = e->state_key}};
  AzaJson id = {.kind = AZA_STRING, .key = S("event_id"), .text = e->id};
  if (e->content) fields[0] = *e->content;
  fields[0].key = S("content");
  for (int i = 0; i < 4; i++) fields[i].next = i < 3 ? &fields[i + 1] : &id;
  char when[24];
  int length = snprintf(when, sizeof when, "%llu", (unsigned long long)e->ts);
  AzaJson ts = {.kind = AZA_NUMBER, .key = S("origin_server_ts"), .text = {when, (size_t)length}};
  id.next = &ts;
  AzaJson event = {.kind = AZA_OBJECT, .count = 6, .first = fields};
  static const struct { const char *name; By by; } order[] = {
    {"override", CONDITIONS}, {"content", PATTERN}, {"postcontent", CONDITIONS}, {"room", ROOM}, {"sender", SENDER}, {"underride", CONDITIONS}};
  for (int i = 0; i < 6; i++) {
    const AzaJson *rules = aza_json_get(r->global, order[i].name);
    if (!aza_json_is(rules, AZA_LISTED)) continue;
    AZA_EACH(rule, rules) {
      if (!rule_fits(rule, order[i].by, a, &event)) continue;
      const AzaJson *actions = aza_json_get(rule, "actions");
      if (aza_json_is(actions, AZA_LISTED)) AZA_EACH(action, actions) {
        const AzaJson *value = aza_json_get(action, "value");
        if (text_is(aza_json_str(action), "notify")) v.tells = true;
        if (text_is(str_at(action, "set_tweak"), "highlight") && (!value || aza_json_true(value))) v.loud = true;
      }
      return v;
    }
  }
  return v;
}

static const AzaJson *rule_of(const Rules *r, const char *kind, AzaStr id) {
  const AzaJson *rules = aza_json_get(r->global, kind);
  if (aza_json_is(rules, AZA_LISTED)) AZA_EACH(rule, rules)
    if (aza_same(str_at(rule, "rule_id"), id) && !aza_json_is(aza_json_get(rule, "enabled"), AZA_FALSE)) return rule;
  return NULL;
}

static bool silent(const AzaJson *rule) {
  const AzaJson *actions = aza_json_get(rule, "actions");
  if (aza_json_is(actions, AZA_LISTED)) AZA_EACH(a, actions) if (!text_is(aza_json_str(a), "dont_notify")) return false;
  return true;
}

const char *rules_room(const Rules *r, AzaStr room) {
  const AzaJson *over = rule_of(r, "override", room), *own = rule_of(r, "room", room);
  if (over && silent(over)) return "mute";
  return own ? silent(own) ? "mentions" : "all" : NULL;
}
