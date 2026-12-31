#include "event.h"

#include <stdlib.h>

#include "../.deps/protocol/c/base/snap.h"

static bool maybe_str(const AzaJson *v, AzaStr *out) {  // false: something else is there
  *out = aza_json_str(v);
  return out->at || aza_json_is_null(v);
}

// What a redaction leaves of it: the spec's rules, for the types that matter.
static const AzaJson *redact(AzaArena *arena, AzaStr kind, const AzaJson *content) {
  static const struct { const char *kind, *keep[10]; } rules[] = {
    {"m.room.member", {"membership", "join_authorised_via_users_server"}},
    {"m.room.create", {"creator", "room_version", "type", "predecessor", "additional_creators"}},
    {"m.room.join_rules", {"join_rule", "allow"}},
    {"m.room.power_levels", {"ban", "events", "events_default", "kick", "redact", "state_default", "users", "users_default", "invite"}},
    {"m.room.history_visibility", {"history_visibility"}},
  };
  static const char *const none[] = {NULL};
  for (size_t i = 0; i < sizeof rules / sizeof *rules; i++) if (text_is(kind, rules[i].kind)) return json_only(arena, content, rules[i].keep);
  return json_only(arena, content, none);
}

const Event *event_new(const Record *rec) {
  AzaArena *arena;
  Event *e = aza_snap_with_arena(sizeof *e, &arena);
  e->rec = (Record){rec->seq, aza_put_str(arena, rec->raw), aza_put_str(arena, rec->clear), aza_put_str(arena, rec->shield), rec->red,
                    aza_put_str(arena, rec->cause), aza_put_str(arena, rec->session), aza_put_str(arena, rec->txn), aza_put_str(arena, rec->redacted_by)};
  const AzaJson *w = aza_json_read(arena, e->rec.raw, NULL), *ts = aza_json_get(w, "origin_server_ts"), *clear;
  e->kind = str_at(w, "type");
  if (!aza_json_is(w, AZA_OBJECT) || !e->kind.at || !maybe_str(aza_json_get(w, "event_id"), &e->id) || !maybe_str(aza_json_get(w, "sender"), &e->sender) ||
      !maybe_str(aza_json_get(w, "state_key"), &e->state_key) || !(aza_json_is_null(ts) || json_uint(ts, &e->ts))) {
    aza_snap_drop(e);
    return NULL;
  }
  e->id = text_or(e->id, S("")), e->sender = text_or(e->sender, S(""));
  e->content = aza_json_get(w, "content"), e->more = aza_json_get(w, "unsigned"), e->before = aza_json_get(e->more, "prev_content");
  e->encrypted = text_is(e->kind, "m.room.encrypted");
  if (e->rec.clear.at && (clear = aza_json_read(arena, e->rec.clear, NULL)) && str_at(clear, "type").at) {
    e->kind = str_at(clear, "type");
    // The relation travels in the clear, outside the ciphertext.
    const AzaJson *said = aza_json_get(clear, "content"), *relation = aza_json_get(e->content, "m.relates_to");
    e->content = relation && !aza_json_get(said, "m.relates_to") ? json_with(arena, said, "m.relates_to", relation) : said;
  }
  e->redacted = aza_json_get(e->more, "redacted_because") || e->rec.redacted_by.at;
  if (e->redacted) e->content = redact(arena, e->kind, e->content);
  return e;
}

static bool relates(const AzaJson *content, AzaStr *how, AzaStr *to) {
  const AzaJson *r = aza_json_get(content, "m.relates_to");
  *how = str_at(r, "rel_type"), *to = str_at(r, "event_id");
  return how->at && to->at;
}

bool event_relates(const Event *e, AzaStr *how, AzaStr *to) { return relates(e->content, how, to); }

AzaStr event_thread(const Event *e) {
  AzaStr how, to;
  return event_relates(e, &how, &to) && text_is(how, "m.thread") ? to : AZA_NONE;
}

// In a thread each names the one before it for apps without threads (`is_falling_back`): that isn't a reply.
AzaStr content_replies(const AzaJson *content) {
  const AzaJson *r = aza_json_get(content, "m.relates_to");
  if (text_is(str_at(r, "rel_type"), "m.thread") && aza_json_true(aza_json_get(r, "is_falling_back"))) return AZA_NONE;
  return str_at(aza_json_get(r, "m.in_reply_to"), "event_id");
}

AzaStr event_replies(const Event *e) { return content_replies(e->content); }
AzaStr event_txn(const Event *e) { return e->rec.txn.at ? e->rec.txn : str_at(e->more, "transaction_id"); }

bool event_is_edit(const Event *e) {
  AzaStr how, to;
  return event_relates(e, &how, &to) && text_is(how, "m.replace");
}

bool event_shown(const Event *e) {
  static const char *const folded[] = {
    "m.reaction", "m.room.redaction", "m.poll.response", "org.matrix.msc3381.poll.response", "m.poll.end", "org.matrix.msc3381.poll.end",
    "org.matrix.msc3401.call.member", "m.call.member", "m.call.candidates", "m.call.answer", "m.call.hangup", "m.call.select_answer", "m.call.negotiate",
    "m.call.reject", "m.key.verification.ready", "m.key.verification.start", "m.key.verification.accept", "m.key.verification.key",
    "m.key.verification.mac", "m.key.verification.cancel", "m.key.verification.done", "m.room.server_acl", "im.vector.modular.widgets",
    "io.element.widgets.layout", "m.room.third_party_invite", NULL};
  static const char *const rows[] = {
    "m.room.message", "m.sticker", "m.poll.start", "org.matrix.msc3381.poll.start", "m.call.invite", "m.rtc.notification",
    "org.matrix.msc4075.rtc.notification", "m.room.encrypted", NULL};
  if (text_any(e->kind, folded) || event_is_edit(e)) return false;
  return event_unread(e) || e->state_key.at || text_any(e->kind, rows);
}

static int by_about(const void *x, const void *y) {
  const About *a = x, *b = y;
  int d = aza_compare(a->id, b->id);
  return d ? d : a->changes - b->changes;
}

void event_about(const Event *e, AzaArena *arena, Abouts *out) {
  const AzaJson *clear = e->redacted && e->rec.clear.at ? aza_json_read(arena, e->rec.clear, NULL) : NULL;
  bool redaction = text_is(e->kind, "m.room.redaction");
  const AzaJson *raw = e->redacted || redaction ? aza_json_read(arena, e->rec.raw, NULL) : NULL;
  const AzaJson *all[] = {e->content, aza_json_get(clear, "content"), aza_json_get(raw, "content")};
  AzaStr how, id;
  for (int i = 0; i < 3; i++) {
    if (relates(all[i], &how, &id)) AZA_PUSH(out, ((About){id, true}));
    if ((id = content_replies(all[i])).at) AZA_PUSH(out, ((About){id, false}));
    if (redaction && (id = str_at(all[i], "redacts")).at) AZA_PUSH(out, ((About){id, true}));
  }
  if ((id = str_at(raw, "redacts")).at) AZA_PUSH(out, ((About){id, true}));
  if (!out->count) return;
  qsort(out->items, out->count, sizeof *out->items, by_about);
  size_t kept = 1;
  for (size_t i = 1; i < out->count; i++) if (by_about(&out->items[kept - 1], &out->items[i])) out->items[kept++] = out->items[i];
  out->count = kept;
}

AzaStr user_short(AzaStr user) {
  AzaStr rest = aza_starts(user, S("@")) ? aza_from(user, 1) : user, name = aza_split(&rest, S(":"));
  return name.length ? name : user;
}

AzaStr member_name(const AzaJson *content) {
  AzaStr name = str_at(content, "displayname");
  return text_blank(name) ? AZA_NONE : name;
}

void events_free(Events *e) {
  for (size_t i = 0; i < e->count; i++) aza_snap_drop(e->items[i]);
  free(e->items);
  *e = (Events){0};
}
