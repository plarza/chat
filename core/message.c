#include "message.h"

#include <stdio.h>
#include <stdlib.h>

#include "../.deps/protocol/c/base/unicode.h"

static void add_escaped(AzaBuf *out, AzaStr s) {
  for (size_t i = 0; i < s.length; i++) switch (s.at[i]) {
    case '&': aza_add_text(out, "&amp;"); break;
    case '<': aza_add_text(out, "&lt;"); break;
    case '>': aza_add_text(out, "&gt;"); break;
    case '"': aza_add_text(out, "&quot;"); break;
    default: aza_add_byte(out, (uint8_t)s.at[i]);
  }
}

// ---- custom emoji
// While the Markdown is read each is one character of no use in a message, so that it's left alone.

enum { STAND_IN = 0xf0000, STAND_INS = 0xfffe };

typedef struct { AzaStr code, picture; } Emote;
typedef AZA_LIST(Emote) Emotes;

static const Emote *stood_in(const Emotes *used, uint32_t c) {
  return c >= STAND_IN && c < STAND_IN + STAND_INS && c - STAND_IN < used->count ? &used->items[c - STAND_IN] : NULL;
}

// "%F3%B0%80%80", which is one of them in an address.
static bool encoded(AzaStr s, uint32_t *out) {
  if (s.length < 12 || !aza_starts(s, AZA_STR("%F3%B"))) return false;
  uint8_t bytes[4];
  for (int i = 0; i < 4; i++) if (s.at[i * 3] != '%' || !aza_from_hex((AzaStr){s.at + i * 3 + 1, 2}, &bytes[i], 1)) return false;
  AzaStr one = aza_bytes(bytes, 4);
  if (!aza_is_utf8(one)) return false;
  *out = aza_take_char(&one);
  return *out >= STAND_IN && *out < STAND_IN + STAND_INS;
}

// In a tag and in code each is what was typed; elsewhere its picture.
static void put_back(AzaBuf *out, AzaStr html, const Emotes *used) {
  size_t typed = 0;  // so many bytes are in a tag or in code
  while (html.length) {
    if (!typed && html.at[0] == '<') {
      bool code = aza_starts(html, AZA_STR("<code"));
      ptrdiff_t end = aza_find(html, code ? AZA_STR("</code>") : AZA_STR(">"));
      typed = end < 0 ? html.length : (size_t)end + (code ? 7 : 1);
    }
    AzaStr rest = html;
    uint32_t c = aza_take_char(&rest);
    if (typed && c == '%' && typed >= 12 && encoded(html, &c)) rest = aza_from(html, 12);
    size_t length = html.length - rest.length;
    const Emote *e = stood_in(used, c);
    if (!e) aza_add_char(out, c);
    else if (typed) aza_add_byte(out, ':'), aza_add(out, e->code), aza_add_byte(out, ':');
    else {
      aza_add_text(out, "<img data-mx-emoticon src=\"");
      add_escaped(out, e->picture);
      aza_add_text(out, "\" alt=\":");
      aza_add(out, e->code);
      aza_add_text(out, ":\" title=\":");
      aza_add(out, e->code);
      aza_add_text(out, ":\" height=\"32\" />");
    }
    typed -= typed ? length : 0;
    html = rest;
  }
}

static bool in_code(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-'; }

static bool with_emotes(AzaBuf *out, AzaStr body, const AzaJson *emotes) {
  AzaBuf text = {0}, html = {0};
  AzaArena arena = {0};
  Emotes used = {0};
  for (size_t i = 0; i < body.length; i++) {
    if (body.at[i] == ':') {
      size_t end = i + 1;
      while (end < body.length && in_code(body.at[end])) end++;
      AzaStr code = {body.at + i + 1, end - i - 1};
      if (code.length && end < body.length && body.at[end] == ':') {
        code = aza_put_str(&arena, code);
        AzaStr picture = aza_json_str(aza_json_get(emotes, code.at));
        if (picture.at) {
          aza_add_char(&text, STAND_IN + (uint32_t)used.count);
          AZA_PUSH(&used, ((Emote){code, picture}));
          i = end;
          continue;
        }
      }
    }
    aza_add_byte(&text, (uint8_t)body.at[i]);
  }
  bool any = used.count;
  if (any) message_render(&html, aza_all(&text)), put_back(out, aza_all(&html), &used);
  aza_free(&text), aza_free(&html), free(used.items);
  aza_arena_free(&arena);
  return any;
}

// ---- a message

bool message_html(AzaBuf *out, AzaStr body, bool plain, const AzaJson *emotes) {
  if (plain) return false;
  if (emotes && emotes->count && with_emotes(out, body, emotes)) return true;
  size_t start = out->length;
  message_render(out, body);
  AzaBuf same = {0};
  add_escaped(&same, body);
  // The same, but for its breaks?
  AzaStr a = aza_from(aza_all(out), start), b = aza_all(&same);
  size_t i = 0, j = 0;
  while (j < b.length) {
    if (b.at[j] == '\n') {
      if (!aza_starts(aza_from(a, i), AZA_STR("<br>"))) break;
      i += 4, j++;
    } else if (i < a.length && a.at[i] == b.at[j]) i++, j++;
    else break;
  }
  bool changed = i != a.length || j != b.length;
  aza_free(&same);
  if (!changed) out->length = start;
  return changed;
}

void message_mentions(AzaJsonOut *out, const AzaJson *of) {
  aza_json_open(out);
  if (aza_json_is(of, AZA_OBJECT)) {
    if (aza_json_true(aza_json_get(of, "room"))) aza_json_key(out, "room"), aza_json_put_bool(out, true);
    aza_json_key(out, "user_ids");
    const AzaJson *ids = aza_json_get(of, "userIds");
    if (ids) aza_json_put_sorted(out, ids);
    else aza_json_open_list(out), aza_json_close_list(out);
  }
  aza_json_close(out);
}

void message_content(AzaJsonOut *out, AzaStr body, AzaStr kind, const AzaJson *mentions, bool plain, const AzaJson *emotes) {
  AzaBuf html = {0};
  aza_json_open(out);
  aza_json_key(out, "body"), aza_json_put_str(out, body.at ? body : AZA_STR(""));
  if (message_html(&html, body, plain, emotes)) {
    aza_json_key(out, "format"), aza_json_put_text(out, "org.matrix.custom.html");
    aza_json_key(out, "formatted_body"), aza_json_put_str(out, aza_all(&html));
  }
  if (!mentions || mentions->kind != AZA_NULL) aza_json_key(out, "m.mentions"), message_mentions(out, mentions);
  aza_json_key(out, "msgtype");
  aza_json_put_text(out, aza_same(kind, AZA_STR("emote")) ? "m.emote" : aza_same(kind, AZA_STR("notice")) ? "m.notice" : "m.text");
  aza_json_close(out);
  aza_free(&html);
}

void message_of(AzaJsonOut *out, const AzaJson *message) {
  const AzaJson *emotes = aza_json_get(message, "emotes");
  message_content(out, aza_json_str(aza_json_get(message, "body")), aza_json_str(aza_json_get(message, "kind")), aza_json_get(message, "mentions"),
                  aza_json_true(aza_json_get(message, "plain")), aza_json_is(emotes, AZA_OBJECT) ? emotes : NULL);
}
