#include "says.h"

#include <stdlib.h>

#include "../.deps/protocol/c/base/snap.h"
#include "../.deps/protocol/c/base/unicode.h"

// ---- folding

static Folds *folds_on(Map *out, AzaStr id) {
  Folds *f = map_get(out, id);
  if (!f) map_put(out, id, f = AZA_NEW(Folds));
  return f;
}

void folds_free(void *of) {
  Folds *f = of;
  for (size_t i = 0; i < f->reactions.count; i++) free(f->reactions.items[i].who.items);
  free(f->reactions.items), free(f->thread.items), map_free(&f->votes, NULL);
  free(f);
}

static void fold_reaction(Folds *f, const Event *e) {
  AzaStr key = str_at(aza_json_get(e->content, "m.relates_to"), "key");
  if (!key.at) return;
  Reaction *r = NULL;
  for (size_t i = 0; i < f->reactions.count && !r; i++) if (aza_same(f->reactions.items[i].key, key)) r = &f->reactions.items[i];
  if (!r) {
    AZA_PUSH(&f->reactions, (Reaction){.key = key});
    r = &f->reactions.items[f->reactions.count - 1];
  }
  if (!texts_have(&r->who, e->sender)) AZA_PUSH(&r->who, e->sender);
}

void folds_add(Map *out, const Events *events, const Events *more) {
  typedef struct { const Event *event, *latest; } Edited;
  Map edited = {0};
  bool known = false;
  size_t first = events ? events->count : 0, count = first + (more ? more->count : 0);
#define EVENT(i) ((i) < first ? events->items[i] : more->items[(i) - first])
  for (size_t i = 0; i < count; i++) {
    const Event *e = EVENT(i);
    AzaStr how, to;
    if (e->redacted || !event_relates(e, &how, &to)) continue;
    Folds *f = folds_on(out, to);
    if (text_is(how, "m.replace")) {
      for (size_t k = 0; k < count && !known; k++) {
        Edited *one = map_get(&edited, EVENT(k)->id);
        if (!one) map_put(&edited, EVENT(k)->id, one = AZA_NEW(Edited));
        one->event = EVENT(k);
      }
      known = true;
      Edited *of = map_get(&edited, to);
      if (!of || !aza_same(of->event->sender, e->sender) || !aza_same(of->event->kind, e->kind) || of->event->state_key.at || e->state_key.at ||
          event_is_edit(of->event)) continue;
      // Matrix orders them by the server's time, then by event ID.
      const AzaJson *new = aza_json_get(e->content, "m.new_content");
      const Event *was = of->latest;
      if (!aza_json_is(new, AZA_OBJECT) || (was && !(e->ts > was->ts || (e->ts == was->ts && aza_compare(e->id, was->id) > 0)))) continue;
      of->latest = e, f->edit = new;
    } else if (text_is(how, "m.annotation") && text_is(e->kind, "m.reaction")) fold_reaction(f, e);
    else if (text_is(how, "m.reference") && aza_ends(e->kind, S("poll.response"))) {
      const AzaJson *picks = aza_json_get(e->content, "m.selections");
      if (!picks) picks = aza_json_get(aza_json_get(e->content, "org.matrix.msc3381.poll.response"), "answers");
      if (!f->ended) map_put(&f->votes, e->sender, (void *)picks);
    } else if (text_is(how, "m.reference") && aza_ends(e->kind, S("poll.end"))) f->ended = true;
    else if (text_is(how, "m.thread")) AZA_PUSH(&f->thread, e);
  }
#undef EVENT
  map_free(&edited, free);
}

// ---- what it says

static AzaStr html_of(const AzaJson *c) { return text_is(str_at(c, "format"), "org.matrix.custom.html") ? str_at(c, "formatted_body") : AZA_NONE; }

// A reply without the quote that older apps put before it.
static AzaStr without_quote(AzaArena *arena, AzaStr s) {
  if (!aza_starts(s, S("> "))) return s;
  AzaBuf b = {0};
  AzaStr line;
  bool quote = true, any = false;
  while (text_line(&s, &line)) {
    if (quote && aza_starts(line, S(">"))) continue;
    bool first = quote;
    quote = false;
    if (first && !line.length) continue;
    if (any) aza_add_byte(&b, '\n');
    aza_add(&b, line);
    any = true;
  }
  AzaStr out = aza_put_str(arena, aza_all(&b));
  aza_free(&b);
  return out;
}

static AzaStr without_mx_reply(AzaArena *arena, AzaStr s) {
  ptrdiff_t a = aza_find(s, S("<mx-reply>")), b = aza_find(s, S("</mx-reply>"));
  return a >= 0 && b > a ? CAT(arena, aza_upto(s, (size_t)a), aza_from(s, (size_t)b + 11)) : s;
}

static AzaStr source_of(AzaArena *arena, const AzaJson *file, AzaStr url) {
  if (file) return CAT(arena, S("{\"file\":"), json_text(arena, file), S("}"));
  return url.at ? CAT(arena, S("{\"url\":"), json_text(arena, json_str(arena, url)), S("}")) : AZA_NONE;
}

static void file_of(AzaArena *arena, const AzaJson *c, Content *out) {
  const AzaJson *info = aza_json_get(c, "info"), *duration = aza_json_get(info, "duration");
  out->source = text_or(source_of(arena, aza_json_get(c, "file"), str_at(c, "url")), S(""));
  out->thumbnail = source_of(arena, aza_json_get(info, "thumbnail_file"), str_at(info, "thumbnail_url"));
  out->type = str_at(info, "mimetype");
  out->size = json_count(aza_json_get(info, "size")), out->width = json_count(aza_json_get(info, "w")), out->height = json_count(aza_json_get(info, "h"));
  out->blurhash = text_or(str_at(info, "xyz.amorgan.blurhash"), str_at(info, "blurhash"));
  out->length_ms = json_count(duration);
  if (!out->length_ms.is) out->length_ms = json_count(aza_json_get(aza_json_get(c, "org.matrix.msc1767.audio"), "duration"));
  out->animated = aza_json_true(aza_json_get(info, "is_animated"));
}

static void message_says(AzaArena *arena, const AzaJson *c, bool reply, Content *out) {
  AzaStr type = text_or(str_at(c, "msgtype"), S("m.text")), body = text_or(str_at(c, "body"), S(""));
  bool audio = text_is(type, "m.audio");
  if (audio || text_is(type, "m.image") || text_is(type, "m.video") || text_is(type, "m.file")) {
    bool voice = aza_json_get(c, "org.matrix.msc3245.voice") || aza_json_get(c, "m.voice");
    out->kind = audio ? voice ? SAYS_VOICE : SAYS_AUDIO : text_is(type, "m.image") ? SAYS_IMAGE : text_is(type, "m.video") ? SAYS_VIDEO : SAYS_FILE;
    // A body that isn't the file's name is its caption.
    AzaStr name = str_at(c, "filename");
    if (name.at && !aza_same(name, body)) out->name = name, out->text = body, out->html = html_of(c);
    else out->name = body;
    file_of(arena, c, out);
    const AzaJson *a = aza_json_get(c, "org.matrix.msc1767.audio");
    a = aza_json_get(a ? a : aza_json_get(c, "m.audio_details"), "waveform");
    AzaBuf b = {0};
    uint64_t n;
    if (aza_json_is(a, AZA_LISTED)) AZA_EACH(one, a) if (json_uint(one, &n)) aza_add_format(&b, b.length ? " %llu" : "%llu", (unsigned long long)n);
    if (b.length) out->waveform = aza_put_str(arena, aza_all(&b));
    aza_free(&b);
  } else if (text_is(type, "m.location")) out->kind = SAYS_LOCATION, out->text = body, out->html = text_or(str_at(c, "geo_uri"), S(""));
  else {
    out->kind = text_is(type, "m.notice") ? SAYS_NOTICE : text_is(type, "m.emote") ? SAYS_EMOTE : SAYS_TEXT;
    out->text = reply ? without_quote(arena, body) : body;
    out->html = html_of(c);
    if (reply && out->html.at) out->html = without_mx_reply(arena, out->html);
    const AzaJson *users = aza_json_get(aza_json_get(c, "m.mentions"), "user_ids");
    Texts t = {0};
    if (aza_json_is(users, AZA_LISTED)) AZA_EACH(u, users) if (aza_json_str(u).at) AZA_PUSH(&t, u->text);
    out->mentions = texts_joined(arena, &t);
    free(t.items);
  }
}

static AzaStr poll_text(const AzaJson *v) {
  const AzaJson *t = aza_json_get(v, "m.text"), *in = aza_json_is(t, AZA_LISTED) ? aza_json_get(aza_json_at(t, 0), "body") : NULL;
  return text_or(aza_json_str(in ? in : t), text_or(str_at(v, "org.matrix.msc1767.text"), text_or(str_at(v, "body"), S(""))));
}

static AzaStr answer_id(const AzaJson *a) {
  const AzaJson *id = aza_json_get(a, "id");
  return aza_json_str(id ? id : aza_json_get(a, "m.id"));
}

static void poll_says(AzaArena *arena, const AzaJson *c, const Folds *folds, AzaStr me, Content *out) {
  const AzaJson *p = aza_json_get(c, "m.poll"), *question, *answers;
  if (!p) p = aza_json_get(c, "org.matrix.msc3381.poll.start");
  question = aza_json_get(p, "question"), answers = aza_json_get(p, "answers");
  out->kind = SAYS_POLL, out->text = question ? poll_text(question) : S("");
  Count most = json_count(aza_json_get(p, "max_selections"));
  out->most = most.is && most.n ? most.n : 1;
  out->ended = folds && folds->ended;
  if (!aza_json_is(answers, AZA_LISTED)) return;
  out->answers.items = AZA_PUTS(arena, Answer, answers->count);
  AZA_EACH(a, answers) {
    AzaStr id = answer_id(a);
    if (id.at) out->answers.items[out->answers.count++] = (Answer){.id = id, .text = poll_text(a)};
  }
  if (folds) MAP_EACH(e, &folds->votes) {
    const AzaJson *picks = e->value;
    uint64_t taken = 0;
    if (aza_json_is(picks, AZA_LISTED)) AZA_EACH(pick, picks) {
      AzaStr id = aza_json_str(pick);
      bool counted = false;
      if (id.at && taken < out->most) for (size_t i = 0; i < out->answers.count; i++) {
        Answer *a = &out->answers.items[i];
        if (!aza_same(a->id, id)) continue;
        a->votes++, a->mine |= aza_same(e->key, me), counted = true;
      }
      taken += counted;
    }
  }
}

static AzaStr joined_says(AzaArena *arena, const Event *e) {
  AzaStr target = text_or(e->state_key, S("")), now = text_or(str_at(e->content, "membership"), S("leave"));
  AzaStr was = text_or(str_at(e->before, "membership"), S("leave"));
  // As they were called then.
  AzaStr given = member_name(e->content), before = member_name(e->before), name = text_or(given, text_or(before, user_short(target)));
  AzaStr reason = str_at(e->content, "reason");
  bool self = aza_same(e->sender, target), join = text_is(now, "join"), leave = text_is(now, "leave"), ban = text_is(now, "ban");
  if (join && text_is(was, "join")) {
    if (text_same(given, before)) return CAT(arena, name, S(" changed their avatar"));
    if (!given.at) return CAT(arena, before, S(" removed their display name"));
    if (!before.at) return CAT(arena, user_short(target), S(" set their name to "), given);
    return CAT(arena, before, S(" is now "), given);
  }
  const char *verb = "changed their membership";
  if (join) verb = text_is(was, "invite") ? "accepted an invite" : "joined";
  else if (leave && text_is(was, "invite")) verb = self ? "declined an invite" : "had their invite withdrawn";
  else if (leave && text_is(was, "ban")) verb = "was unbanned";
  else if (leave && text_is(was, "knock")) verb = self ? "stopped asking to join" : "was turned away";
  else if (leave) verb = self ? "left" : "was removed";
  else if (ban) verb = text_is(was, "join") ? "was removed and banned" : "was banned";
  else if (text_is(now, "invite")) verb = text_is(was, "knock") ? "was let in" : "was invited";
  else if (text_is(now, "knock")) verb = "asked to join";
  return CAT(arena, name, S(" "), aza_str(verb), reason.at ? S(": ") : S(""), reason);
}

static AzaStr state_says(AzaArena *arena, const Event *e, AzaStr who) {
  static const struct { const char *kind, *did; } all[] = {
    {"m.room.avatar", " changed the room avatar"}, {"m.room.create", " created the room"}, {"m.room.encryption", " turned on end-to-end encryption"},
    {"m.room.join_rules", " changed who can join"}, {"m.room.history_visibility", " changed who can read history"},
    {"m.room.power_levels", " changed permissions"}, {"m.room.pinned_events", " changed the pinned messages"},
    {"m.room.canonical_alias", " changed the room address"}, {"m.room.tombstone", " upgraded this room"}, {"m.room.guest_access", " changed guest access"},
    {"m.space.child", " changed the space's rooms"}, {"m.space.parent", " changed which spaces this room is in"},
    {"im.ponies.room_emotes", " changed the chat’s emoji"}};
  if (text_is(e->kind, "m.room.name")) {
    AzaStr name = str_at(e->content, "name");
    return name.length ? CAT(arena, who, S(" renamed the room to “"), name, S("”")) : CAT(arena, who, S(" removed the room name"));
  }
  if (text_is(e->kind, "m.room.topic")) {
    AzaStr topic = str_at(e->content, "topic");
    return topic.length ? CAT(arena, who, S(" changed the topic to “"), topic, S("”")) : CAT(arena, who, S(" removed the topic"));
  }
  for (size_t i = 0; i < sizeof all / sizeof *all; i++) if (text_is(e->kind, all[i].kind)) return CAT(arena, who, aza_str(all[i].did));
  return CAT(arena, who, S(" changed the room settings"));
}

void says(const Teller *t, AzaArena *arena, const Event *e, const Folds *folds, Content *out) {
  *out = (Content){0};
  if (e->redacted) {
    out->kind = SAYS_DELETED, out->text = str_at(aza_json_get(aza_json_get(e->more, "redacted_because"), "content"), "reason");
    return;
  }
  if (event_unread(e)) {
    out->kind = SAYS_UNREAD, out->text = text_or(e->rec.cause, S("Unable to decrypt"));
    return;
  }
  const AzaJson *c = folds && folds->edit ? folds->edit : e->content;
  bool rings = text_is(e->kind, "m.rtc.notification") || text_is(e->kind, "org.matrix.msc4075.rtc.notification");
  if (text_is(e->kind, "m.room.message")) message_says(arena, c, event_replies(e).at, out);
  else if (text_is(e->kind, "m.sticker")) {
    file_of(arena, c, out);
    out->kind = SAYS_STICKER, out->name = text_or(str_at(c, "body"), S("Sticker"));
  } else if (text_is(e->kind, "m.poll.start") || text_is(e->kind, "org.matrix.msc3381.poll.start")) poll_says(arena, c, folds, t->me, out);
  else if (rings || text_is(e->kind, "m.call.invite")) {
    out->kind = SAYS_CALL, out->text = CAT(arena, t->who(t, arena, e->sender).name, S(" started a call"));
    out->active = rings && t->call(t, arena);
  } else if (text_is(e->kind, "m.room.member")) out->kind = SAYS_EVENT, out->text = joined_says(arena, e), out->html = e->state_key, out->update = true;
  else if (e->state_key.at) out->kind = SAYS_EVENT, out->text = state_says(arena, e, t->who(t, arena, e->sender).name), out->update = true;
  else out->kind = SAYS_UNKNOWN, out->text = e->kind;
}

// Whom a text names is a link in it, "[Mira](https://matrix.to/#/@mira:aza.network)": in one line of it that's "@Mira", as it was written.
static AzaStr with_names(AzaArena *arena, AzaStr s) {
  AzaStr link = S("](https://matrix.to/#/@");
  if (aza_find(s, link) < 0) return s;
  AzaBuf b = {0};
  for (ptrdiff_t at; (at = aza_find(s, link)) >= 0;) {
    size_t open = (size_t)at, middle = (size_t)at;
    while (open && s.at[open - 1] != '[' && s.at[open - 1] != '\n') open--;
    AzaStr after = aza_from(s, middle + link.length);
    ptrdiff_t end = aza_find(after, S(")"));
    if (open && s.at[open - 1] == '[' && open < middle && end >= 0) {
      aza_add(&b, aza_upto(s, open - 1));
      if (s.at[open] != '@') aza_add_byte(&b, '@');
      aza_add(&b, (AzaStr){s.at + open, middle - open});
      s = aza_from(after, (size_t)end + 1);
    } else aza_add(&b, aza_upto(s, middle + link.length)), s = after;
  }
  aza_add(&b, s);
  s = aza_put_str(arena, aza_all(&b));
  aza_free(&b);
  return s;
}

AzaStr says_line(AzaArena *arena, const Content *c) {
  switch (c->kind) {
    case SAYS_EMOTE: return CAT(arena, S("* "), with_names(arena, c->text));
    case SAYS_TEXT: case SAYS_NOTICE: return with_names(arena, c->text);
    case SAYS_IMAGE: case SAYS_VIDEO: case SAYS_AUDIO: case SAYS_VOICE: case SAYS_FILE: case SAYS_STICKER:
      if (c->text.length) return with_names(arena, c->text);
      return c->kind == SAYS_IMAGE ? S("Photo") : c->kind == SAYS_VIDEO ? S("Video") : c->kind == SAYS_AUDIO ? S("Audio")
        : c->kind == SAYS_VOICE ? S("Voice message") : c->kind == SAYS_STICKER ? S("Sticker") : c->name;
    case SAYS_LOCATION: return S("Location");
    case SAYS_DELETED: return S("Deleted");
    case SAYS_UNREAD: return S("Encrypted message");
    case SAYS_UNKNOWN: return S("");
    case SAYS_POLL: case SAYS_EVENT: case SAYS_CALL: break;
  }
  return c->text;
}

AzaStr says_picture(const Content *c) {
  return c->kind == SAYS_VIDEO ? c->thumbnail : c->kind == SAYS_IMAGE || c->kind == SAYS_STICKER ? text_or(c->thumbnail, c->source) : AZA_NONE;
}

bool says_only_emoji(AzaStr s) {
  static const struct { uint32_t from, to; } emoji[] = {
    {0xa9, 0xa9}, {0xae, 0xae}, {0x203c, 0x203c}, {0x2049, 0x2049}, {0x2122, 0x2122}, {0x2139, 0x2139}, {0x2194, 0x21aa}, {0x2300, 0x23ff},
    {0x24c2, 0x24c2}, {0x25aa, 0x25fe}, {0x2600, 0x27bf}, {0x2934, 0x2935}, {0x2b00, 0x2bff}, {0x3030, 0x3030}, {0x303d, 0x303d}, {0x3297, 0x3297},
    {0x3299, 0x3299}, {0x1f000, 0x1faff}, {0xe0020, 0xe007f}};
  s = aza_trim(s);
  if (!s.length || s.length > 32 * 4 || aza_count_chars(s) > 32) return false;
  bool any = false, key = aza_find(s, S("\u20e3")) >= 0;
  while (s.length) {
    uint32_t c = aza_take_char(&s);
    bool is = false;
    for (size_t i = 0; i < sizeof emoji / sizeof *emoji && !is; i++) is = c >= emoji[i].from && c <= emoji[i].to;
    any |= is;
    bool joins = c == 0x200d || c == 0xfe0f || c == 0xfe0e || c == 0x20e3 || (key && ((c >= '0' && c <= '9') || c == '#' || c == '*'));
    if (!is && !joins && !aza_is_space(c)) return false;
  }
  return any;
}

void quote_of(const Teller *t, AzaArena *arena, const Event *e, const Folds *folds, Quote *out) {
  Content c;
  says(t, arena, e, folds, &c);
  out->sender = e->sender, out->name = t->who(t, arena, e->sender).name;
  out->text = says_line(arena, &c), out->thumbnail = says_picture(&c), out->state = QUOTE_READY;
  bool picture = c.kind == SAYS_IMAGE || c.kind == SAYS_VIDEO || c.kind == SAYS_STICKER;
  if (picture && c.width.is && c.height.is && c.width.n <= UINT32_MAX && c.height.n <= UINT32_MAX) out->width = (uint32_t)c.width.n, out->height = (uint32_t)c.height.n;
}

// ---- its row

void message_event(const Teller *t, AzaArena *arena, const Event *e, const Folds *folds, Message *out) {
  AzaStr txn = event_txn(e);
  *out = (Message){.event = e->id, .txn = txn, .sender = e->sender, .ts = e->ts, .folds = folds, .thread = event_thread(e), .shield = e->rec.shield, .red = e->rec.red};
  says(t, arena, e, folds, &out->says);
  out->who = t->who(t, arena, e->sender);
  out->own = aza_same(e->sender, t->me);
  out->row = txn.at && out->own ? CAT(arena, S("txn:"), txn) : e->id;
  out->editable = out->own && out->says.kind <= SAYS_FILE;
  out->can_reply = !e->state_key.at && !e->redacted;
  out->edited = !e->redacted && folds && folds->edit;
  out->jumbo = out->says.kind <= SAYS_EMOTE && !out->says.html.at && says_only_emoji(out->says.text);
  AzaStr to = event_replies(e);
  if (to.at) out->reply = (Quote){.id = to, .state = QUOTE_PENDING}, t->quote(t, arena, to, &out->reply);
  if (folds && folds->thread.count) {
    out->replies = folds->thread.count;
    AzaStr last = folds->thread.items[folds->thread.count - 1]->id;
    out->latest = (Quote){.id = last, .state = QUOTE_PENDING}, t->quote(t, arena, last, &out->latest);
  }
}

static void put_count(Cells *r, Count n) { if (n.is) cells_int(r, (int64_t)n.n); else cells_null(r); }

static void put_quote(Cells *r, const Quote *q) {
  Cells c = {.columns = QUOTE_COLUMNS};
  if (q->id.at) {
    cells_text(&c, q->id), cells_int(&c, q->state), cells_text(&c, q->sender), cells_text(&c, q->name), cells_text(&c, text_or(q->text, S("")));
    cells_text(&c, q->thumbnail), cells_int(&c, q->width), cells_int(&c, q->height);
  }
  cells_list(r, &c);
}

const Row *message_row(const Teller *t, AzaArena *arena, const Message *m) {
  Cells r = {.columns = ROW_COLUMNS}, in;
  const Content *c = &m->says;
  bool file = c->kind >= SAYS_IMAGE && c->kind <= SAYS_STICKER, going = m->sending.state != SEND_NOT;
  cells_text(&r, m->row), cells_int(&r, 0), cells_int(&r, (int64_t)m->ts);
  cells_int(&r, m->own | m->edited << 1 | m->editable << 2 | m->can_reply << 3 | m->jumbo << 4 | going << 5 | m->who.twice << 6 |
            (c->kind == SAYS_EVENT && c->update) << 7 | (file && c->animated) << 8 | c->ended << 9 | c->active << 10 | (m->shield.at && m->red) << 11);
  cells_text(&r, m->event), cells_text(&r, m->txn), cells_text(&r, m->sender), cells_text(&r, m->who.name), cells_text(&r, m->who.picture);
  cells_int(&r, c->kind), cells_text(&r, c->text), cells_text(&r, c->html);
  if (file) {
    cells_text(&r, c->name), cells_text(&r, c->source), cells_text(&r, c->thumbnail), cells_text(&r, c->type);
    put_count(&r, c->size), put_count(&r, c->width), put_count(&r, c->height), cells_text(&r, c->blurhash), put_count(&r, c->length_ms);
  } else for (int i = 0; i < 9; i++) cells_null(&r);
  if (c->kind == SAYS_POLL) {
    in = (Cells){.columns = 4};
    for (size_t i = 0; i < c->answers.count; i++) {
      const Answer *a = &c->answers.items[i];
      cells_text(&in, a->id), cells_text(&in, a->text), cells_int(&in, (int64_t)a->votes), cells_int(&in, a->mine);
    }
    cells_list(&r, &in);
  } else cells_text(&r, file ? c->waveform : c->mentions);
  put_count(&r, (Count){c->kind == SAYS_POLL, c->most});
  in = (Cells){.columns = 3};
  if (m->folds) for (size_t i = 0; i < m->folds->reactions.count; i++) {
    const Reaction *one = &m->folds->reactions.items[i];
    Texts who = {0};
    for (size_t k = 0; k < one->who.count; k++) if (!t->ignored || !map_has(t->ignored, one->who.items[k])) AZA_PUSH(&who, one->who.items[k]);
    if (who.count) cells_text(&in, one->key), cells_int(&in, texts_have(&one->who, t->me)), cells_text(&in, texts_joined(arena, &who));
    free(who.items);
  }
  cells_list(&r, &in);
  in = (Cells){.columns = 2};
  for (size_t i = 0; i < m->reader_count; i++) cells_text(&in, m->readers[i].user), cells_int(&in, (int64_t)m->readers[i].ts);
  cells_list(&r, &in);
  put_quote(&r, &m->reply), cells_text(&r, m->thread), put_count(&r, (Count){m->replies > 0, m->replies}), put_quote(&r, &m->latest);
  put_count(&r, (Count){going, (uint64_t)m->sending.state - 1});
  cells_text(&r, m->sending.state == SEND_FAILED || m->sending.state == SEND_AGAIN ? m->sending.error : AZA_NONE);
  put_count(&r, (Count){m->sending.counted, m->sending.done}), put_count(&r, (Count){m->sending.counted, m->sending.all});
  cells_text(&r, m->shield);
  return row_new(m->row, &r);
}

const Row *mark_row(AzaStr id, int kind, uint64_t ts) {
  Cells r = {.columns = ROW_COLUMNS};
  cells_text(&r, id), cells_int(&r, kind), cells_int(&r, (int64_t)ts);
  for (int i = 3; i < ROW_COLUMNS; i++) cells_null(&r);
  return row_new(id, &r);
}
