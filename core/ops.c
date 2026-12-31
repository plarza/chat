// Every request of the screens, by its name: the account's own, what tells you of messages, and what a call asks. Rooms are in ops_rooms.c and messages
// in ops_messages.c.
//
// An argument is JSON, and so is an answer. A list's is rows (lists.h).

#include "ops.h"

#include <stdlib.h>

#include "../.deps/protocol/c/base/snap.h"

bool everything_changed(Engine *e) {
  Texts all = {0};
  MAP_EACH(k, &e->chats) AZA_PUSH(&all, k->key);
  chats_changed(e, &all);
  free(all.items);
  return true;
}

bool privately(Engine *e, const char *what) {
  AzaArena arena = {0};
  const char *privacy = account_data(e, "network.aza.chat.privacy");
  bool is = privacy && aza_json_is(aza_json_get(aza_json_read(&arena, aza_str(privacy), NULL), what), AZA_FALSE);
  aza_arena_free(&arena);
  return is;
}

// ---- the account

static bool held(Op *o) {
  int64_t events = 0, bytes = 0;
  AzaError error = {0};
  bool good;
  AWAY(o->e) good = archive_held(o->e->store, &events, &bytes, &error);
  if (!good) return problem_of(o->p, &error);
  *o->out = json_of(o->arena, "{\"bytes\":%d,\"events\":%d,\"whole\":%b}", bytes, events, !history_pending(o->e, NULL));
  return true;
}

static bool account_url(Op *o) {
  const Session *s = net_session(o->e->net);
  say(o, s->manage_at);
  aza_snap_drop(s);
  return true;
}

// Shown at once; put back if the server refuses.
static bool set_mine(Op *o, AzaStr *mine, const char *path, const char *key, AzaStr to) {
  Engine *e = o->e;
  AzaStr was = *mine, at = CAT(o->arena, net_path(o->arena, "/_matrix/client/v3/profile/%s/", e->me), aza_str(path));
  char *now = aza_text(to);
  *mine = (AzaStr){now, to.length};
  engine_session(e);
  bool good = send_json(o, to.at ? "PUT" : "DELETE", at, to.at ? CAT(o->arena, S("{\""), aza_str(key), S("\":"), json_of(o->arena, "%s", to), S("}")) : AZA_NONE);
  if (!good && !e->closed && mine->at == now) *mine = was, free(now), engine_session(e);
  else free((char *)was.at);
  return good;
}
static bool set_name(Op *o) { return set_mine(o, &o->e->name, "displayname", "displayname", o->one); }
static bool set_picture(Op *o) { NEED(url, "url"); return set_mine(o, &o->e->picture, "avatar_url", "avatar_url", url); }
static bool drop_picture(Op *o) { return set_mine(o, &o->e->picture, "avatar_url", "avatar_url", AZA_NONE); }
static bool set_active(Op *o) { presence_active(o->e, !aza_json_is(o->a, AZA_FALSE)); return true; }

static bool get_data(Op *o) { *o->out = aza_put_str(o->arena, aza_str(account_data(o->e, o->one.at))); return true; }
static const AzaJson *just(AzaArena *arena, const AzaJson *now, void *of) { (void)arena, (void)now; return of; }
static bool set_data(Op *o) {
  NEED(type, "type");
  if (!account_edit(o->e, type.at, just, (void *)aza_json_get(o->a, "content"), o->p)) return false;
  presence_follow(o->e);
  return true;
}

typedef struct { AzaStr user; bool ignore; } Ignore;
static const AzaJson *edit_ignored(AzaArena *arena, const AzaJson *now, void *of) {
  const Ignore *i = of;
  const AzaJson *users = aza_json_get(now, "ignored_users"), *empty = aza_json_read(arena, S("{}"), NULL);
  AzaBuf b = {0};
  AzaJsonOut o = {.buf = &b};
  aza_json_open(&o);
  if (aza_json_is(users, AZA_OBJECT)) AZA_EACH(u, users) if (!aza_same(u->key, i->user)) aza_json_key_str(&o, u->key), aza_json_put(&o, u);
  if (i->ignore) aza_json_key_str(&o, i->user), aza_json_put(&o, empty);
  aza_json_close(&o);
  const AzaJson *out = json_with(arena, aza_json_is(now, AZA_OBJECT) ? now : NULL, "ignored_users", aza_json_read(arena, aza_put_str(arena, aza_all(&b)), NULL));
  aza_free(&b);
  return out;
}
static bool ignore(Op *o) {
  Ignore i = {o->one, text_is(o->name, "ignoreUser")};
  return account_edit(o->e, "m.ignored_user_list", edit_ignored, &i, o->p) && everything_changed(o->e);
}
static bool ignored(Op *o) {
  Texts all = {0};
  MAP_EACH(k, &derived_of(o->e)->ignored) AZA_PUSH(&all, k->key);
  texts_sort(&all);
  AzaBuf b = {0};
  AzaJsonOut j = {.buf = &b};
  aza_json_open_list(&j);
  for (size_t i = 0; i < all.count; i++) aza_json_put_str(&j, all.items[i]);
  aza_json_close_list(&j);
  *o->out = aza_put_str(o->arena, aza_all(&b));
  free(all.items), aza_free(&b);
  return true;
}

static bool raw_api(Op *o) {
  NEED(method, "method");
  NEED(path, "path");
  if (!aza_starts(path, S("/_matrix/"))) return problem(o->p, INVALID, "Only Matrix API paths");
  const AzaJson *body = aza_json_get(o->a, "body"), *v;
  if (!ask(o->e, o->arena, method.at, path, aza_json_is_null(body) ? AZA_NONE : json_text(o->arena, body), &v, o->p)) return false;
  *o->out = json_text(o->arena, v);
  return true;
}

const OpNamed OPS_ACCOUNT[] = {
  {"held", held}, {"accountUrl", account_url}, {"setDisplayName", set_name}, {"setAvatarUrl", set_picture}, {"removeAvatar", drop_picture}, {"setActive", set_active},
  {"getAccountData", get_data}, {"setAccountData", set_data}, {"ignoreUser", ignore}, {"unignoreUser", ignore}, {"ignoredUsers", ignored}, {"api", raw_api}, {0},
};

// ---- what tells you of messages: Matrix's push rules, for every room, for one, and for words

#define RULES "/_matrix/client/v3/pushrules/"
#define TELL "[\"notify\",{\"set_tweak\":\"sound\",\"value\":\"default\"}]"

static bool refresh_rules(Op *o) {
  const AzaJson *v;
  if (ask(o->e, o->arena, "GET", S(RULES), AZA_NONE, &v, NULL)) account_set(o->e, S("m.push_rules"), json_text(o->arena, v)), everything_changed(o->e);
  return true;
}

static const AzaJson *rule_of(const AzaJson *rules, const char *kind, const char *id) {
  const AzaJson *all = aza_json_get(aza_json_get(rules, "global"), kind);
  if (aza_json_is(all, AZA_LISTED)) AZA_EACH(r, all) if (text_is(str_at(r, "rule_id"), id)) return r;
  return NULL;
}
static bool tells(const AzaJson *rules, const char *kind, const char *id) {
  const AzaJson *r = rule_of(rules, kind, id), *actions = aza_json_get(r, "actions");
  if (!r || aza_json_is(aza_json_get(r, "enabled"), AZA_FALSE)) return false;
  if (aza_json_is(actions, AZA_LISTED)) AZA_EACH(a, actions) if (text_is(aza_json_str(a), "notify")) return true;
  return false;
}

static bool settings(Op *o) {
  // The rules that sync brought, at once; fetched only while there are none.
  const char *had = account_data(o->e, "m.push_rules");
  const AzaJson *rules = had ? aza_json_read(o->arena, aza_put_str(o->arena, aza_str(had)), NULL) : NULL;
  if (!aza_json_is(aza_json_get(rules, "global"), AZA_OBJECT)) {
    if (!ask(o->e, o->arena, "GET", S(RULES), AZA_NONE, &rules, o->p)) return false;
    account_set(o->e, S("m.push_rules"), json_text(o->arena, rules));
  }
  AzaBuf b = {0};
  AzaJsonOut j = {.buf = &b};
  aza_json_open_list(&j);
  const AzaJson *words = aza_json_get(aza_json_get(rules, "global"), "content");
  if (aza_json_is(words, AZA_LISTED)) AZA_EACH(r, words) if (!aza_json_true(aza_json_get(r, "default")) && str_at(r, "pattern").at) aza_json_put_str(&j, str_at(r, "pattern"));
  aza_json_close_list(&j);
  AzaStr all = S("all"), mentions = S("mentions");
  *o->out = json_of(o->arena, "{\"calls\":%b,\"dms\":%s,\"groups\":%s,\"invites\":%b,\"keywords\":%r,\"roomMention\":%b,\"userMention\":%b}", tells(rules, "underride", ".m.rule.call"),
                    tells(rules, "underride", ".m.rule.room_one_to_one") ? all : mentions, tells(rules, "underride", ".m.rule.message") ? all : mentions, tells(rules, "override", ".m.rule.invite_for_me"),
                    aza_all(&b), tells(rules, "override", ".m.rule.is_room_mention"), tells(rules, "override", ".m.rule.is_user_mention"));
  aza_free(&b);
  return true;
}

static bool turn(Op *o, const char *rule, bool enabled, Problem *p) {  // "override/.m.rule.…"
  return ask(o->e, o->arena, "PUT", CAT(o->arena, S(RULES "global/"), aza_str(rule), S("/enabled")), enabled ? S("{\"enabled\":true}") : S("{\"enabled\":false}"), NULL, p);
}
static bool set_setting(Op *o) {
  NEED(key, "key");
  const AzaJson *value = aza_json_get(o->a, "value");
  bool enabled = !aza_json_is(value, AZA_FALSE), good = true, dms = text_is(key, "dms");
  if (dms || text_is(key, "groups")) {
    static const char *const rules[2][2] = {{".m.rule.message", ".m.rule.encrypted"}, {".m.rule.room_one_to_one", ".m.rule.encrypted_room_one_to_one"}};
    AzaStr mode = text_or(aza_json_str(value), S("all"));
    for (int i = 0; i < 2 && good; i++) {
      AzaStr path = CAT(o->arena, S(RULES "global/underride/"), aza_str(rules[dms][i]));
      good = send_json(o, "PUT", CAT(o->arena, path, S("/actions")), text_is(mode, "all") ? S("{\"actions\":" TELL "}") : S("{\"actions\":[]}")) && send_json(o, "PUT", CAT(o->arena, path, S("/enabled")), S("{\"enabled\":true}"));
    }
  } else if (text_is(key, "userMention")) {
    good = turn(o, "override/.m.rule.is_user_mention", enabled, o->p);
    if (good) turn(o, "override/.m.rule.contains_display_name", enabled, NULL), turn(o, "content/.m.rule.contains_user_name", enabled, NULL);  // the older ones, where there are any
  } else if (text_is(key, "roomMention")) {
    good = turn(o, "override/.m.rule.is_room_mention", enabled, o->p);
    if (good) turn(o, "override/.m.rule.roomnotif", enabled, NULL);
  } else if (text_is(key, "invites")) good = turn(o, "override/.m.rule.invite_for_me", enabled, o->p);
  else if (text_is(key, "calls")) good = turn(o, "underride/.m.rule.call", enabled, o->p);
  else return problem(o->p, INVALID, "Unknown setting %.*s", AZA_ARG(key));
  return good && refresh_rules(o);
}

static bool set_keyword(Op *o) {
  NEED(word, "keyword");
  AzaStr path = net_path(o->arena, RULES "global/content/%s", word);
  bool good = on(o, "on") ? send_json(o, "PUT", path, json_of(o->arena, "{\"actions\":[\"notify\",{\"set_tweak\":\"sound\",\"value\":\"default\"},{\"set_tweak\":\"highlight\"}],\"pattern\":%s}", word)) : send_json(o, "DELETE", path, AZA_NONE);
  return good && refresh_rules(o);
}

// A room's own rules as the server will have them, set here first, so that the mode shows at once.
static void mode_here(Op *o, AzaStr room, AzaStr mode) {
  const char *had = account_data(o->e, "m.push_rules");
  if (!had) return;
  const AzaJson *rules = aza_json_read(o->arena, aza_put_str(o->arena, aza_str(had)), NULL), *global = aza_json_get(rules, "global");
  static const char *const kinds[] = {"override", "room"};
  for (int i = 0; i < 2; i++) {
    AzaBuf b = {0};
    AzaJsonOut j = {.buf = &b};
    aza_json_open_list(&j);
    if (!i && text_is(mode, "mute")) aza_json_put_raw(&j, json_of(o->arena, "{\"actions\":[],\"conditions\":[{\"key\":\"room_id\",\"kind\":\"event_match\",\"pattern\":%s}],\"default\":false,\"enabled\":true,\"rule_id\":%s}", room, room));
    if (i && (text_is(mode, "mentions") || text_is(mode, "all"))) aza_json_put_raw(&j, json_of(o->arena, "{\"actions\":%r,\"default\":false,\"enabled\":true,\"rule_id\":%s}", text_is(mode, "all") ? S(TELL) : S("[]"), room));
    const AzaJson *all = aza_json_get(global, kinds[i]);
    if (aza_json_is(all, AZA_LISTED)) AZA_EACH(r, all) if (!text_same(str_at(r, "rule_id"), room)) aza_json_put(&j, r);
    aza_json_close_list(&j);
    global = json_with(o->arena, global, kinds[i], aza_json_read(o->arena, aza_put_str(o->arena, aza_all(&b)), NULL));
    aza_free(&b);
  }
  account_set(o->e, S("m.push_rules"), json_text(o->arena, json_with(o->arena, rules, "global", global)));
  chat_changed(o->e, room);
}

bool room_mode(Op *o, AzaStr room, AzaStr mode) {
  mode_here(o, room, mode);
  AzaStr over = net_path(o->arena, RULES "global/override/%s", room), own = net_path(o->arena, RULES "global/room/%s", room);
  ask(o->e, o->arena, "DELETE", over, AZA_NONE, NULL, NULL), ask(o->e, o->arena, "DELETE", own, AZA_NONE, NULL, NULL);
  bool good = true;
  if (text_is(mode, "mute")) good = send_json(o, "PUT", over, json_of(o->arena, "{\"actions\":[],\"conditions\":[{\"key\":\"room_id\",\"kind\":\"event_match\",\"pattern\":%s}]}", room));
  else if (text_is(mode, "mentions")) good = send_json(o, "PUT", own, S("{\"actions\":[]}"));
  else if (text_is(mode, "all")) good = send_json(o, "PUT", own, S("{\"actions\":" TELL "}"));
  // The server's rules after, whatever happened: what it holds is what shows.
  if (!o->e->closed) refresh_rules(o);
  return good;
}

const OpNamed OPS_NOTIFICATIONS[] = {{"notificationSettings", settings}, {"setNotificationSetting", set_setting}, {"setKeyword", set_keyword}, {0}};

// ---- what a call asks: a room's state and events as they are, and sending at once

static bool watch_room(Op *o) {
  Texts *all = &o->e->watched;
  bool in = text_is(o->name, "watchRoom");
  for (size_t i = all->count; i-- > 0;) if (aza_same(all->items[i], o->one)) {
    if (in) return true;
    free((char *)all->items[i].at), all->items[i] = all->items[--all->count];
  }
  if (in) AZA_PUSH(all, ((AzaStr){aza_text(o->one), o->one.length}));
  return true;
}

static const AzaJson *widget_event(AzaArena *arena, AzaStr room, AzaStr raw, AzaStr clear) {
  const AzaJson *v = aza_json_read(arena, raw, NULL), *c = clear.at ? aza_json_read(arena, clear, NULL) : NULL;
  if (aza_json_is(c, AZA_OBJECT)) v = json_with(arena, json_with(arena, v, "type", aza_json_get(c, "type")), "content", aza_json_get(c, "content"));
  return json_with(arena, v, "room_id", json_str(arena, room));
}

static bool room_states(Op *o) {
  NEED(room, "roomId");
  NEED(type, "type");
  AzaStr key = maybe(o, "stateKey");
  const Chat *c = chat_of(o->e, room);
  const Map *all = c ? map_get(&c->rec.state, type) : NULL;
  AzaBuf b = {0};
  AzaJsonOut j = {.buf = &b};
  aza_json_open_list(&j);
  if (all) MAP_EACH(k, all) if (!key.at || aza_same(key, k->key)) aza_json_put_sorted(&j, widget_event(o->arena, room, aza_str(k->value), AZA_NONE));
  aza_json_close_list(&j);
  *o->out = aza_put_str(o->arena, aza_all(&b));
  aza_free(&b);
  return true;
}

static bool room_events(Op *o) {
  NEED(room, "roomId");
  NEED(type, "type");
  int64_t limit = aza_json_int(aza_json_get(o->a, "limit"), 50);
  if (!chat_load(o->e, room, o->p)) return false;
  const Chat *c = chat_of(o->e, room);
  AzaBuf b = {0};
  AzaJsonOut j = {.buf = &b};
  aza_json_open_list(&j);
  for (size_t i = c ? c->events.count : 0; i-- > 0 && limit > 0;) {
    const Event *one = c->events.items[i];
    if (!aza_same(one->kind, type) || one->state_key.at) continue;
    limit--, aza_json_put_sorted(&j, widget_event(o->arena, room, one->rec.raw, one->rec.clear));
  }
  aza_json_close_list(&j);
  *o->out = aza_put_str(o->arena, aza_all(&b));
  aza_free(&b);
  chat_let_go(o->e, room);
  return true;
}

static AzaStr some_txn(AzaArena *arena) {
  uint8_t random[12];
  aza_random(random, sizeof random);
  AzaBuf b = {0};
  aza_add_byte(&b, 'w'), aza_add_hex(&b, aza_bytes(random, sizeof random));
  AzaStr s = aza_put_str(arena, aza_all(&b));
  aza_free(&b);
  return s;
}

// Sent at once, not in line: whoever calls wants its id. Delayed (MSC4140) or for a while (MSC4354) if asked.
static bool send_raw(Op *o) {
  NEED(room, "roomId");
  NEED(type, "type");
  AzaStr content = json_text(o->arena, aza_json_get(o->a, "content")), key = str_at(o->a, "stateKey"), query = S("");
  uint64_t delay, sticky;
  bool delayed = json_uint(aza_json_get(o->a, "delayMs"), &delay), sticks = json_uint(aza_json_get(o->a, "stickyMs"), &sticky);
  if (delayed) query = aza_put_format(o->arena, "?org.matrix.msc4140.delay=%llu", (unsigned long long)delay);
  if (sticks) query = aza_put_format(o->arena, "%s%corg.matrix.msc4354.sticky_duration_ms=%llu", query.at, delayed ? '&' : '?', (unsigned long long)sticky);
  AzaStr path;
  if (key.at) path = net_path(o->arena, "/_matrix/client/v3/rooms/%s/state/%s/%s", room, type, key);
  else {
    const Chat *c = chat_of(o->e, room);
    if (!c || !map_has(&c->rec.state, S("m.room.create"))) return problem(o->p, NO_NETWORK, "Waiting for the chat");
    if (room_encrypted(&c->rec)) {
      if (!crypto_encrypt(o->e, o->arena, room, type, content, &content, o->p)) return false;
      type = S("m.room.encrypted");
    }
    path = net_path(o->arena, "/_matrix/client/v3/rooms/%s/send/%s/%s", room, type, some_txn(o->arena));
  }
  const AzaJson *v;
  if (!ask(o->e, o->arena, "PUT", CAT(o->arena, path, query), content, &v, o->p)) return false;
  *o->out = json_text(o->arena, v);
  return true;
}

static bool to_device(Op *o) {
  NEED(type, "type");
  const AzaJson *messages = aza_json_get(o->a, "messages");
  if (!aza_json_is(messages, AZA_OBJECT)) return problem(o->p, INVALID, "No messages");
  if (on(o, "encrypted")) return crypto_to_device(o->e, type, messages, o->p);
  return send_json(o, "PUT", net_path(o->arena, "/_matrix/client/v3/sendToDevice/%s/%s", type, some_txn(o->arena)), json_of(o->arena, "{\"messages\":%r}", json_text(o->arena, messages)));
}

const OpNamed OPS_WIDGET[] = {{"watchRoom", watch_room}, {"unwatchRoom", watch_room}, {"roomState", room_states}, {"roomEvents", room_events}, {"sendRaw", send_raw}, {"sendToDevice", to_device}, {0}};

// ---- by name

static bool describe(Op *o) {
  NEED(room, "roomId");
  NEED(id, "eventId");
  return notification_say(o->e, o->arena, room, id, o->out, o->p);
}

static bool read_argument(Op *o, AzaStr argument) {
  AzaError error = {0};
  o->a = argument.length ? aza_json_read(o->arena, argument, &error) : NULL;
  o->one = text_or(aza_json_str(o->a), S(""));
  return !argument.length || o->a || problem(o->p, INVALID, "Malformed data: %s", error.message);
}

bool ops_call(Engine *e, AzaArena *arena, AzaStr method, AzaStr argument, AzaStr *out, Problem *p) {
  Op o = {.e = e, .arena = arena, .name = method, .out = out, .p = p};
  *out = AZA_NONE;
  if (!read_argument(&o, argument)) return false;
  if (text_is(method, "notification")) return describe(&o);
  static const OpNamed *const all[] = {OPS_ACCOUNT, OPS_ROOMS, OPS_MESSAGES, OPS_NOTIFICATIONS, OPS_WIDGET};
  for (size_t i = 0; i < sizeof all / sizeof *all; i++) for (const OpNamed *one = all[i]; one->name; one++) if (text_is(method, one->name)) {
    bool good = one->run(&o);
    if (text_is(*out, "null")) *out = AZA_NONE;
    return good;
  }
  bool mine = false, good = crypto_ask(e, arena, method, o.a, out, &mine, p);
  if (mine) return good;
  return problem(p, INVALID, "Unknown method %.*s", AZA_ARG(method));
}

typedef struct { int64_t *items; size_t count, room; } Places;
static Places places_at(const AzaJson *list) {
  Places p = {0};
  if (aza_json_is(list, AZA_LISTED)) AZA_EACH(n, list) if (aza_json_is(n, AZA_NUMBER)) AZA_PUSH(&p, aza_json_int(n, 0));
  return p;
}

static bool preview_list(Op *o, Cells *rows) {
  RowList all = preview_rows(o->e, o->one, o->p);
  for (size_t i = 0; i < all.count; i++) cells_more(rows, all.items[i]->cells);
  row_list_free(&all);
  return !o->p->is;
}

bool ops_list(Engine *e, AzaStr method, AzaStr argument, AzaBuf *out, Problem *p) {
  AzaArena arena = {0};
  Problem own = {0};
  AzaError error = {0};
  Op o = {.e = e, .arena = &arena, .name = method, .p = p ? p : &own};
  bool good = read_argument(&o, argument), table = text_is(method, "pageTable");
  if (good && (table || text_is(method, "pages"))) {
    AzaStr room = str_at(o.a, "roomId");
    const AzaJson *only = aza_json_get(o.a, table ? "only" : "at");
    Places at = places_at(only);
    int64_t *some = at.items ? at.items : &(int64_t){0};
    if (!(good = room.at != NULL)) problem(o.p, INVALID, "Missing roomId");
    else {
      int64_t below = aza_json_int(aza_json_get(o.a, "below"), 0);
      AWAY(e) good = table ? archive_table(e->store, room, below, aza_json_is(only, AZA_LISTED) ? some : NULL, at.count, out, &error) : archive_pages(e->store, e->me, room, some, at.count, out, &error);
      if (!good) problem_of(o.p, &error);
    }
    free(at.items);
  } else if (good) {
    static const struct { const char *name; uint32_t columns; bool (*rows)(Op *o, Cells *rows); bool chat; } lists[] = {
      {"members", 7, members_rows, true}, {"roomPreview", ROW_COLUMNS, preview_list, true}, {"spaceChildren", 8, hierarchy_rows, true}, {"leftRooms", 5, left_rows, false}, {"searchUsers", 3, users_rows, false}};
    Changes u = {0};
    changes_begin(&u, true);
    good = text_is(method, "searchPage") && search_rows(&o, &u);
    bool known = text_is(method, "searchPage");
    for (size_t i = 0; i < sizeof lists / sizeof *lists && !known; i++) if (text_is(method, lists[i].name)) {
      known = true;
      if (lists[i].chat && !o.one.length) { good = problem(o.p, INVALID, "Missing the chat"); break; }
      Cells rows = {.columns = lists[i].columns};
      good = lists[i].rows(&o, &rows);
      changes_whole(&u, 0, &rows);
    }
    if (!known) problem(o.p, INVALID, "Unknown list %.*s", AZA_ARG(method));
    if (good) *out = u.bytes;
    else aza_free(&u.bytes);
  }
  problem_free(&own), aza_arena_free(&arena);
  return good;
}
