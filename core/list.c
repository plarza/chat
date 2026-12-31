// The chat list: a row for every room, the one with the latest thing said first; and the spaces, as a tree.

#include <stdlib.h>

#include "../.deps/protocol/c/base/snap.h"
#include "engine.h"

enum { LIST_COLUMNS = 21, PREVIEW_COLUMNS = 7, SPACE_COLUMNS = 7 };

// ---- who knows a chat's people

static Named who_there(const Teller *t, AzaArena *arena, AzaStr user) { return room_who(&((Chat *)t->of)->rec, arena, user); }
static bool call_there(const Teller *t, AzaArena *arena) {
  Texts callers = {0};
  room_callers(&((Chat *)t->of)->rec, arena, &callers);
  free(callers.items);
  return callers.count;
}
static void no_quote(const Teller *t, AzaArena *arena, AzaStr id, Quote *out) { (void)t, (void)arena, (void)id, (void)out; }

Teller chat_teller(Engine *e, Chat *c) {
  return (Teller){.me = e->me, .ignored = &derived_of(e)->ignored, .who = who_there, .quote = no_quote, .call = call_there, .of = c};
}

// ---- the latest thing said

static void preview_json(AzaJsonOut *o, const Preview *v) {
  if (!v->is) { aza_json_put_null(o); return; }
  aza_json_open(o);
  aza_json_key(o, "emotes"), aza_json_open(o);
  for (size_t i = 0; i < v->emotes.count; i++) aza_json_key_str(o, v->emotes.items[i].code), aza_json_put_str(o, v->emotes.items[i].picture);
  aza_json_close(o);
  aza_json_key(o, "failed"), aza_json_put_bool(o, v->failed), aza_json_key(o, "isEvent"), aza_json_put_bool(o, v->event), aza_json_key(o, "isOwn"), aza_json_put_bool(o, v->own);
  aza_json_key(o, "senderId"), aza_json_put_str(o, v->sender), aza_json_key(o, "senderName"), aza_json_put_str(o, v->name), aza_json_key(o, "sending"), aza_json_put_bool(o, v->sending);
  aza_json_key(o, "text"), aza_json_put_str(o, v->text), aza_json_key(o, "thumb"), aza_json_put_str(o, v->thumbnail), aza_json_key(o, "ts"), aza_json_put_uint(o, v->ts);
  aza_json_key(o, "update"), aza_json_put_bool(o, v->update);
  aza_json_close(o);
}

static Preview preview_of_json(AzaArena *arena, const AzaJson *v) {
  if (!aza_json_is(v, AZA_OBJECT)) return (Preview){0};
  Preview p = {.is = true, .own = aza_json_true(aza_json_get(v, "isOwn")), .sending = aza_json_true(aza_json_get(v, "sending")), .failed = aza_json_true(aza_json_get(v, "failed")),
               .event = aza_json_true(aza_json_get(v, "isEvent")), .update = aza_json_true(aza_json_get(v, "update")), .sender = text_or(str_at(v, "senderId"), S("")), .name = str_at(v, "senderName"),
               .text = text_or(str_at(v, "text"), S("")), .thumbnail = str_at(v, "thumb")};
  json_uint(aza_json_get(v, "ts"), &p.ts);
  const AzaJson *all = aza_json_get(v, "emotes");
  if (aza_json_is(all, AZA_OBJECT) && all->count) {
    p.emotes.items = AZA_PUTS(arena, Emote, all->count);
    AZA_EACH(one, all) if (aza_json_str(one).at) p.emotes.items[p.emotes.count++] = (Emote){one->key, one->text};
  }
  return p;
}

static void preview_row(Cells *to, const Preview *v) {
  Cells c = {.columns = PREVIEW_COLUMNS}, emotes = {.columns = 2};
  if (v->is) {
    cells_text(&c, v->sender), cells_text(&c, v->name), cells_text(&c, v->text), cells_int(&c, (int64_t)v->ts);
    cells_int(&c, v->own | v->sending << 1 | v->event << 2 | v->update << 3 | v->failed << 4), cells_text(&c, v->thumbnail);
    for (size_t i = 0; i < v->emotes.count; i++) cells_text(&emotes, v->emotes.items[i].code), cells_text(&emotes, v->emotes.items[i].picture);
    cells_list(&c, &emotes);
  }
  cells_list(to, &c);
}

static Preview preview_of(const Teller *t, AzaArena *arena, const Event *e, const Events *near) {
  // As it says now: with its latest edit.
  Events edits = {0};
  for (size_t i = 0; i < near->count && !e->state_key.at; i++) {
    AzaStr how, to;
    if (event_relates(near->items[i], &how, &to) && text_is(how, "m.replace") && aza_same(to, e->id)) AZA_PUSH(&edits, near->items[i]);
  }
  Map folds = {0};
  if (edits.count) folds_add(&folds, &(Events){.items = &e, .count = 1}, &edits);
  Content c;
  says(t, arena, e, map_get(&folds, e->id), &c);
  Preview p = {.is = true, .own = aza_same(e->sender, t->me), .event = c.kind == SAYS_EVENT || c.kind == SAYS_CALL, .update = c.kind == SAYS_EVENT && c.update, .sender = e->sender,
               .name = t->who(t, arena, e->sender).name, .text = says_line(arena, &c), .thumbnail = says_picture(&c), .ts = e->ts};
  if (c.kind <= SAYS_EMOTE && c.html.at) {
    Emotes all = {0};
    emotes_in(arena, c.html, &all);
    p.emotes.items = AZA_PUTS(arena, Emote, all.count), p.emotes.count = all.count;
    if (all.count) memcpy(p.emotes.items, all.items, all.count * sizeof *all.items);
    free(all.items);
  }
  map_free(&folds, folds_free), free(edits.items);
  return p;
}

// ---- unread
// Worked out here from the push rules: the server can't read encrypted rooms, so it can't tell a mention from any other message in them.

typedef struct { uint64_t messages, notifications, mentions; } Unread;

static Unread unread_of(Engine *e, Chat *c, AzaArena *arena, const Events *events) {
  // Read up to your receipt, or your own newest message, whichever is later.
  const Receipt *mine = map_get(&c->rec.receipts, e->me);
  size_t from = 0;
  bool found = false;
  for (size_t i = events->count; i-- > 0 && !found;) found = aza_same(events->items[i]->sender, e->me) || (mine && aza_same(events->items[i]->id, mine->event)), from = i + 1;
  // Nothing here says where you read up to (no receipt yet, as on a new sign-in): the server's counts do, not every message this device happens
  // to hold.
  if (!found && !mine) return (Unread){c->rec.notifications, c->rec.notifications, c->rec.highlights};
  const Derived *d = derived_of(e);
  Power power = power_of(&c->rec, arena);
  Asked asked = {.me = e->me, .name = text_or(member_name(room_state(&c->rec, arena, "m.room.member", e->me)), e->me), .room = c->rec.id, .members = c->rec.joined, .power = &power};
  Events after = {0};
  for (size_t i = found ? from : 0; i < events->count; i++) {
    const Event *one = events->items[i];
    if ((!found && one->ts <= mine->ts) || aza_same(one->sender, e->me) || map_has(&d->ignored, one->sender) || !event_shown(one) || one->state_key.at || one->redacted) continue;
    AZA_PUSH(&after, one);
  }
  Unread u = {.messages = after.count};
  for (size_t i = 0; i < after.count; i++) {
    Verdict v = rules_ask(&d->rules, &asked, after.items[i]);
    u.notifications += v.tells, u.mentions += v.loud;
  }
  free(after.items), power_free(&power);
  // The server counts all of them, where this device may hold only the last few.
  if (u.notifications < c->rec.notifications) u.notifications = c->rec.notifications;
  if (u.mentions < c->rec.highlights) u.mentions = c->rec.highlights;
  return u;
}

// ---- a row

static Emotes keep_emotes(AzaArena *arena, const Emotes *e) {
  Emotes k = {.items = AZA_PUTS(arena, Emote, e->count), .count = e->count};
  for (size_t i = 0; i < e->count; i++) k.items[i] = (Emote){aza_put_str(arena, e->items[i].code), aza_put_str(arena, e->items[i].picture)};
  return k;
}
static Preview keep_preview(AzaArena *arena, const Preview *v) {
  Preview p = *v;
  p.sender = aza_put_str(arena, v->sender), p.name = aza_put_str(arena, v->name), p.text = aza_put_str(arena, v->text), p.thumbnail = aza_put_str(arena, v->thumbnail);
  p.emotes = keep_emotes(arena, &v->emotes);
  return p;
}

static const char *data_of(const Chat *c, const char *kind) { return map_get(&c->rec.account, aza_str(kind)); }

static const Summary *summary_of(Engine *e, Chat *c) {
  Room *r = &c->rec;
  AzaArena arena = {0};
  Teller t = chat_teller(e, c);
  const Derived *d = derived_of(e);
  Heroes heroes = {0};
  room_heroes(r, &arena, e->me, &heroes);
  bool dm = map_has(&d->direct, r->id) || r->dm;
  AzaStr hero = dm && heroes.count == 1 ? heroes.items[0].picture : AZA_NONE, inviter = AZA_NONE, inviter_name = AZA_NONE;
  if (r->membership == INVITED) room_inviter(r, &arena, e->me, &inviter, &inviter_name);

  // The newest events say what the list shows: no need to look at the whole history.
  Events near = c->events;
  if (near.count > TAIL) near.items += near.count - TAIL, near.count = TAIL;
  Preview latest = {0}, last = {0};
  bool searching = true;
  for (size_t i = near.count; i-- > 0 && searching;) {
    const Event *one = near.items[i];
    if (!event_shown(one) || map_has(&d->ignored, one->sender) || event_thread(one).at) continue;
    Preview p = preview_of(&t, &arena, one, &near);
    if (!latest.is) latest = p, searching = p.update;
    else if (!p.update) last = p, searching = false;
  }
  const Summary *was = c->summary;
  const Echo *echo = NULL;
  for (size_t i = e->sends.count; i-- > 0 && !echo;) {
    const Echo *one = e->sends.items[i];
    if (aza_same(one->room, r->id) && !one->thread.at && echo_is_message(one)) echo = one;
  }
  if (echo && (!latest.is || latest.ts <= echo->ts)) {
    bool failed = echo->state == ECHO_FAILED || echo->state == ECHO_AGAIN;
    latest = (Preview){.is = true, .own = true, .sending = !failed, .failed = failed, .sender = e->me, .text = echo->preview, .ts = echo->ts};
  }
  if (!latest.is && !near.count && was) latest = was->latest;
  if (!latest.update) last = (Preview){0};
  else if (!last.is && was) last = was->last;

  Unread u = unread_of(e, c, &arena, &near);
  if (!c->loaded && was) {  // not looked into since the start: what it said last time stands
    if (u.messages < was->messages) u.messages = was->messages;
    if (u.notifications < was->notifications) u.notifications = was->notifications;
    if (u.mentions < was->mentions) u.mentions = was->mentions;
  }
  static const char *const marks[] = {"m.marked_unread", "com.famedly.marked_unread"};
  bool marked = false;
  for (int i = 0; i < 2; i++) if (data_of(c, marks[i])) marked |= aza_json_true(aza_json_get(aza_json_read(&arena, aza_str(data_of(c, marks[i])), NULL), "unread"));
  const AzaJson *tags = data_of(c, "m.tag") ? aza_json_get(aza_json_read(&arena, aza_str(data_of(c, "m.tag")), NULL), "tags") : NULL;
  bool favourite = aza_json_get(tags, "m.favourite"), low = aza_json_get(tags, "m.lowpriority");
  Texts callers = {0}, pinned = {0}, typing = {0};
  room_callers(r, &arena, &callers);
  const AzaJson *pins = aza_json_get(room_state(r, &arena, "m.room.pinned_events", S("")), "pinned");
  if (aza_json_is(pins, AZA_LISTED)) AZA_EACH(one, pins) {
    if (aza_json_str(one).at) AZA_PUSH(&pinned, one->text);
    else { pinned.count = 0; break; }
  }
  for (size_t i = 0; i < c->typing.count && i < 3; i++) AZA_PUSH(&typing, room_who(r, &arena, c->typing.items[i]).name);
  AzaStr picture = text_or(room_text(r, &arena, "m.room.avatar", "url"), text_or(r->server_picture, hero)), topic = room_text(r, &arena, "m.room.topic", "topic"),
         alias = room_text(r, &arena, "m.room.canonical_alias", "alias"), name = room_name(r, &arena, e->me);
  bool encrypted = room_encrypted(r) || room_stripped(r, &arena, "m.room.encryption", S("")), public = text_is(room_text(r, &arena, "m.room.join_rules", "join_rule"), "public");
  bool empty = !latest.is && !near.count && runs_complete(r), space = room_space(r);
  const char *mode = account_data(e, "m.push_rules") ? rules_room(&d->rules, r->id) : NULL;
  AzaStr successor = str_at(room_state(r, &arena, "m.room.tombstone", S("")), "replacement_room");

  Cells row = {.columns = LIST_COLUMNS}, people = {.columns = 3};
  cells_text(&row, r->id), cells_text(&row, name), cells_text(&row, picture), cells_text(&row, topic), cells_text(&row, alias);
  cells_int(&row, dm | space << 1 | encrypted << 2 | public << 3 | favourite << 4 | low << 5 | empty << 6 | marked << 7 | (callers.count > 0) << 8);
  cells_int(&row, r->membership), cells_text(&row, inviter), cells_text(&row, inviter_name);
  for (size_t i = 0; i < heroes.count; i++) cells_text(&people, heroes.items[i].user), cells_text(&people, heroes.items[i].name), cells_text(&people, heroes.items[i].picture);
  cells_list(&row, &people);
  cells_int(&row, (int64_t)r->joined), cells_int(&row, (int64_t)u.messages), cells_int(&row, (int64_t)u.notifications), cells_int(&row, (int64_t)u.mentions);
  cells_text(&row, aza_str(mode)), cells_text(&row, successor), cells_text(&row, texts_joined(&arena, &pinned)), cells_text(&row, texts_joined(&arena, &callers));
  preview_row(&row, &latest), preview_row(&row, &last), cells_text(&row, texts_joined(&arena, &typing));
  const Row *made = row_new(r->id, &row);

  const Summary *out = was;
  if (was && aza_same(was->row->cells, made->cells)) aza_snap_drop(made);
  else {
    AzaBuf b = {0};
    AzaJsonOut o = {.buf = &b};
    aza_json_open(&o);
#define KEY(name) aza_json_key(&o, name)
#define TEXTS(name, list) (KEY(name), aza_json_open_list(&o)); for (size_t i = 0; i < (list).count; i++) aza_json_put_str(&o, (list).items[i]); aza_json_close_list(&o)
    KEY("alias"), aza_json_put_str(&o, alias), KEY("avatarUrl"), aza_json_put_str(&o, picture);
    KEY("call"), aza_json_open(&o), KEY("active"), aza_json_put_bool(&o, callers.count);
    TEXTS("participants", callers);
    aza_json_close(&o);
    KEY("empty"), aza_json_put_bool(&o, empty);
    KEY("heroes"), aza_json_open_list(&o);
    for (size_t i = 0; i < heroes.count; i++)
      aza_json_open(&o), KEY("avatarUrl"), aza_json_put_str(&o, heroes.items[i].picture), KEY("displayName"), aza_json_put_str(&o, heroes.items[i].name), KEY("userId"), aza_json_put_str(&o, heroes.items[i].user), aza_json_close(&o);
    aza_json_close_list(&o);
    KEY("id"), aza_json_put_str(&o, r->id), KEY("inviterId"), aza_json_put_str(&o, inviter), KEY("inviterName"), aza_json_put_str(&o, inviter_name);
    KEY("isDm"), aza_json_put_bool(&o, dm), KEY("isEncrypted"), aza_json_put_bool(&o, encrypted), KEY("isFavourite"), aza_json_put_bool(&o, favourite), KEY("isLowPriority"), aza_json_put_bool(&o, low);
    KEY("isPublic"), aza_json_put_bool(&o, public), KEY("isSpace"), aza_json_put_bool(&o, space);
    KEY("lastMessage"), preview_json(&o, &last), KEY("latest"), preview_json(&o, &latest);
    KEY("memberCount"), aza_json_put_uint(&o, r->joined), KEY("membership"), aza_json_put_text(&o, MEMBERSHIPS[r->membership]);
    KEY("name"), aza_json_put_str(&o, name), KEY("notificationMode"), aza_json_put_text(&o, mode);
    TEXTS("pinned", pinned);
    KEY("successor"), aza_json_put_str(&o, successor), KEY("topic"), aza_json_put_str(&o, topic);
    KEY("unread"), aza_json_open(&o), KEY("marked"), aza_json_put_bool(&o, marked), KEY("mentions"), aza_json_put_uint(&o, u.mentions), KEY("messages"), aza_json_put_uint(&o, u.messages), KEY("notifications"), aza_json_put_uint(&o, u.notifications), aza_json_close(&o);
    aza_json_close(&o);
#undef KEY
#undef TEXTS
    AzaArena *keep;
    Summary *s = aza_snap_with_arena(sizeof *s, &keep);
    s->row = made, aza_snap_also(s, made), aza_snap_drop(made);
    s->json = (char *)aza_put_text(keep, aza_all(&b));
    s->latest = keep_preview(keep, &latest), s->last = keep_preview(keep, &last);
    s->messages = u.messages, s->notifications = u.notifications, s->mentions = u.mentions;
    aza_free(&b);
    out = s;
  }
  free(callers.items), free(pinned.items), free(typing.items), free(heroes.items), aza_arena_free(&arena);
  return out;
}

void list_read(Chat *c) {
  if (!c->rec.summary) return;
  AzaArena *keep;
  Summary *s = aza_snap_with_arena(sizeof *s, &keep);
  const AzaJson *v = aza_json_read(keep, aza_str(c->rec.summary), NULL), *u = aza_json_get(v, "unread");
  s->json = (char *)aza_put_text(keep, aza_str(c->rec.summary));
  s->latest = preview_of_json(keep, aza_json_get(v, "latest")), s->last = preview_of_json(keep, aza_json_get(v, "lastMessage"));
  json_uint(aza_json_get(u, "messages"), &s->messages), json_uint(aza_json_get(u, "notifications"), &s->notifications), json_uint(aza_json_get(u, "mentions"), &s->mentions);
  Cells none = {.columns = LIST_COLUMNS};
  s->row = row_new(c->rec.id, &none), aza_snap_also(s, s->row), aza_snap_drop(s->row);
  c->summary = s;
}

// ---- the list

// Not left, and not replaced by a room you're in.
static bool listed(Engine *e, const Chat *c) {
  if (c->rec.membership == LEFT || c->rec.membership == BANNED) return false;
  const Chat *next = c->successor.at ? chat_of(e, c->successor) : NULL;
  return !next || next->rec.membership != JOINED;
}

static int by_rank(const void *x, const void *y) {
  const Chat *a = *(const Chat *const *)x, *b = *(const Chat *const *)y;
  for (int i = 0; i < 2; i++) if (a->rank[i] != b->rank[i]) return a->rank[i] > b->rank[i] ? -1 : 1;
  return aza_compare(a->rec.id, b->rec.id);
}

static bool space_joined(Chat *c) { return c->rec.membership == JOINED && room_space(&c->rec); }

void list_refresh(Engine *e, const Texts *changed) {
  bool spaces = false;
  Map affected = {0};
  for (size_t i = 0; i < changed->count; i++) map_put(&affected, changed->items[i], NULL);
  // A room goes from the list once the one that replaces it is joined.
  MAP_EACH(k, &e->chats) if (((Chat *)k->value)->successor.at && texts_have(changed, ((Chat *)k->value)->successor)) map_put(&affected, k->key, NULL);
  MAP_EACH(k, &affected) {
    Chat *c = chat_of(e, k->key);
    if (!c) { spaces = true; continue; }
    AzaArena arena = {0};
    AzaStr next = str_at(room_state(&c->rec, &arena, "m.room.tombstone", S("")), "replacement_room");
    if (!text_same(next, c->successor)) free((char *)c->successor.at), c->successor = (AzaStr){aza_text(next), next.length};
    aza_arena_free(&arena);
    spaces |= room_space(&c->rec);
    const Summary *now = summary_of(e, c);
    if (now != c->summary) {
      if (c->summary) aza_snap_drop(c->summary);
      c->summary = now;
      free(c->rec.summary), c->rec.summary = aza_text(aza_str(now->json));
      c->dirty = true, c->written++;
    }
  }
  map_free(&affected, NULL);
  struct { Chat **items; size_t count, room; } all = {0};
  MAP_EACH(k, &e->chats) {
    Chat *c = k->value;
    c->listed = c->summary && listed(e, c);
    if (!c->listed) continue;
    uint64_t sent = send_newest(e, k->key);
    c->rank[0] = sent > c->rec.activity ? sent : c->rec.activity, c->rank[1] = c->rec.bump;
    AZA_PUSH(&all, c);
  }
  if (all.count) qsort(all.items, all.count, sizeof *all.items, by_rank);
  RowList list = {0};
  for (size_t i = 0; i < all.count; i++) AZA_PUSH(&list, aza_snap_hold(all.items[i]->summary->row));
  free(all.items);
  row_list_free(&e->list);
  e->list = list;
  feeds_wake(e, "rooms", AZA_NONE);
  if (spaces) feeds_wake(e, "spaces", AZA_NONE);
}

// ---- spaces

typedef struct { AzaStr id, order, ts; } Kid;
typedef struct { Kid *items; size_t count, room; } Kids;

static int by_kid(const void *x, const void *y) {
  const Kid *a = x, *b = y;
  int d = aza_compare(a->order, b->order);
  if (!d) d = aza_compare(a->ts, b->ts);
  return d ? d : aza_compare(a->id, b->id);
}

static void kids_of(AzaArena *arena, const Chat *c, Kids *out) {
  const Map *all = map_get(&c->rec.state, S("m.space.child"));
  if (all) MAP_EACH(k, all) {
    const AzaJson *e = aza_json_read(arena, aza_str(k->value), NULL), *v = aza_json_get(e, "content"), *via = aza_json_get(v, "via");
    if (aza_json_is(via, AZA_LISTED) && via->count) AZA_PUSH(out, ((Kid){k->key, text_or(str_at(v, "order"), S("\uffff")), json_text(arena, aza_json_get(e, "origin_server_ts"))}));
  }
  if (out->count) qsort(out->items, out->count, sizeof *out->items, by_kid);
}

typedef struct { Engine *e; AzaArena arena; Map kids; RowList out; Texts path; } Tree;  // `kids`: joined spaces → Kids *

static void all_below(const Tree *t, AzaStr id, Map *seen, Texts *out) {
  const Kids *kids = map_get(&t->kids, id);
  for (size_t i = 0; kids && i < kids->count; i++) {
    AzaStr k = kids->items[i].id;
    if (map_has(seen, k)) continue;
    map_put(seen, k, NULL);
    AZA_PUSH(out, k);
    all_below(t, k, seen, out);
  }
}

static void walk(Tree *t, AzaStr id) {
  if (texts_have(&t->path, id)) return;  // it goes in a circle
  Chat *c = chat_of(t->e, id);
  Map seen = {0};
  Texts below = {0};
  map_put(&seen, id, NULL);
  all_below(t, id, &seen, &below);
  AzaBuf key = {0};  // one space can be in several
  for (size_t i = 0; i < t->path.count; i++) aza_add(&key, t->path.items[i]), aza_add_byte(&key, ' ');
  aza_add(&key, id);
  Cells row = {.columns = SPACE_COLUMNS};
  cells_text(&row, id), cells_text(&row, room_name(&c->rec, &t->arena, t->e->me)), cells_text(&row, room_text(&c->rec, &t->arena, "m.room.avatar", "url")), cells_text(&row, room_text(&c->rec, &t->arena, "m.room.topic", "topic"));
  cells_int(&row, (int64_t)t->path.count), cells_int(&row, (int64_t)c->rec.joined), cells_text(&row, texts_joined(&t->arena, &below));
  AZA_PUSH(&t->out, row_new(aza_all(&key), &row));
  aza_free(&key), map_free(&seen, NULL), free(below.items);
  AZA_PUSH(&t->path, id);
  const Kids *kids = map_get(&t->kids, id);
  for (size_t i = 0; i < kids->count; i++) if (map_has(&t->kids, kids->items[i].id)) walk(t, kids->items[i].id);
  t->path.count--;
}

static void free_kids(void *of) { free(((Kids *)of)->items), free(of); }

RowList spaces_of(Engine *e) {
  Tree t = {.e = e};
  Map inside = {0};
  Kids top = {0};
  MAP_EACH(k, &e->chats) if (space_joined(k->value)) {
    Kids *kids = AZA_NEW(Kids);
    kids_of(&t.arena, k->value, kids);
    map_put(&t.kids, k->key, kids);
  }
  MAP_EACH(k, &t.kids) for (size_t i = 0; i < ((Kids *)k->value)->count; i++) {
    AzaStr kid = ((Kids *)k->value)->items[i].id;
    if (map_has(&t.kids, kid) && !aza_same(kid, k->key)) map_put(&inside, kid, NULL);
  }
  MAP_EACH(k, &t.kids) if (!map_has(&inside, k->key)) {
    const Chat *c = chat_of(e, k->key);
    const char *order = data_of(c, "m.space_order");
    if (!order) order = data_of(c, "org.matrix.msc3230.space_order");
    AZA_PUSH(&top, ((Kid){.id = k->key, .order = text_or(order ? str_at(aza_json_read(&t.arena, aza_str(order), NULL), "order") : AZA_NONE, S("\uffff"))}));
  }
  if (top.count) qsort(top.items, top.count, sizeof *top.items, by_kid);
  for (size_t i = 0; i < top.count; i++) walk(&t, top.items[i].id);
  free(top.items), free(t.path.items), map_free(&inside, NULL), map_free(&t.kids, free_kids), aza_arena_free(&t.arena);
  return t.out;
}
