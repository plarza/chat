// Markdown and messages, against the Rust engine. `message [CASES]`; `message - < TEXT` shows both for one text.
#include "../message.h"
#include "oracle.h"

// Pieces that mean something to Markdown, and what surrounds them.
static const char *const PIECES[] = {
  "*", "**", "***", "_", "__", "~", "~~", "~~~", "`", "``", "```", "[", "]", "(", ")", "![", "](", "][", "]:", "[]", "<", ">", "</", "/>", "<!--", "-->", "<?", "?>",
  "<![CDATA[", "]]>", "<!A", "\\", "\\\\", "|", "|-|-|", "|:-|-:|", "-|:-:", "---", "***", "===", "=", "-", "+", "1.", "2)", "12.", "#", "##", "######", "- [ ] ", "- [x] ",
  "> ", ">", "> [!NOTE]", "[!tip]", "&amp;", "&copy;", "&#65;", "&#x1F600;", "&nope;", "&", ";", "\n", "\n", "\n", "\n\n", "\r\n", "\r", "  \n", "\\\n", " ", " ", " ", "  ",
  "    ", "\t", "a", "b", "word", "Two words", "é", "ß", "日本", "，", "😀", "“", "”", "\u00a0", "\u2003", ".", ",", "!", "?", ":", "\"", "'", "$", "^", "{", "}", "0", "9",
  "http://", "https://", "www.", "https://a.b/c(d)_e", "www.example.com", "a@b.co", "<a@b.co>", "<https://x.y>", "<br>", "<br />", "<div>", "</div>", "<p>", "<pre>", "</pre>",
  "<a href=\"x\">", "<a b='c", "<i a=b c>", "script", "<script>", "[a]: b", "[a]: <b> 'c'", "[a]", "[É]", "[é]: /u \"t\"", "(/url \"t\")", "(<a b>)", ":a:", ":wave:", "\xf3\xb0\x80\x80",
  "\n- ", "\n1. ", "\n> ", "\n    ", "\n\n- ", "\n# ", "\n```\n", "\n|", "\n---\n", "\n===\n", "K", "\u212a", "ﬀ", "ς", "|a|b|\n|-|-|\n|", "\\|", "`|`",
};

static void some_text(Dice *d, AzaBuf *out) {
  // Often from a few pieces only, so that they meet again.
  const char *few[8];
  size_t kinds = 1 + below(d, 8), count = 1 + below(d, chance(d, 8) ? 64 : 16), all = sizeof PIECES / sizeof *PIECES;
  for (size_t i = 0; i < kinds; i++) few[i] = PIECES[below(d, all)];
  for (size_t i = 0; i < count; i++) aza_add_text(out, chance(d, 3) ? PIECES[below(d, all)] : few[below(d, kinds)]);
}

static void make_render(Dice *d, AzaBuf *arg) {
  AzaBuf text = {0};
  some_text(d, &text);
  aza_json_put_str(&(AzaJsonOut){.buf = arg}, aza_all(&text));
  aza_free(&text);
}
static void ours_render(AzaBuf *out, const AzaJson *arg) { message_render(out, aza_json_str(arg)); }

static void make_message(Dice *d, AzaBuf *arg) {
  AzaBuf text = {0};
  some_text(d, &text);
  AzaJsonOut o = {.buf = arg};
  aza_json_open(&o);
  aza_json_key(&o, "body"), aza_json_put_str(&o, aza_all(&text));
  static const char *const kinds[] = {"notice", "emote", "text", "x"};
  if (chance(d, 2)) aza_json_key(&o, "kind"), aza_json_put_text(&o, kinds[below(d, 4)]);
  if (chance(d, 8)) aza_json_key(&o, "plain"), aza_json_put_bool(&o, chance(d, 2));
  static const char *const mentions[] = {"null", "{}", "3", "[]", "{\"room\":true}", "{\"room\":false,\"userIds\":[\"@a:b\"]}", "{\"room\":true,\"userIds\":[\"@a:b\",\"@c:d\"]}", "{\"room\":1,\"userIds\":null}"};
  if (chance(d, 2)) aza_json_key(&o, "mentions"), aza_json_put_raw(&o, aza_str(mentions[below(d, 8)]));
  static const char *const emotes[] = {"null", "{}", "{\"a\":\"mxc://x/y\"}", "{\"a\":\"mxc://x/\\\"&<>\",\"wave\":\"mxc://a/b\"}", "{\"a\":3,\"wave\":\"mxc://a/b\"}"};
  if (!chance(d, 4)) aza_json_key(&o, "emotes"), aza_json_put_raw(&o, aza_str(emotes[below(d, 5)]));
  aza_json_close(&o);
  aza_free(&text);
}
static void ours_message(AzaBuf *out, const AzaJson *arg) { message_of(&(AzaJsonOut){.buf = out}, arg); }

int main(int count, char **args) {
  Match render = {.name = "render", .make = make_render, .ours = ours_render}, message = {.name = "message", .make = make_message, .ours = ours_message};
  if (count > 1 && !strcmp(args[1], "-")) {
    AzaBuf text = {0}, arg = {0};
    for (int c; (c = getchar()) != EOF;) aza_add_byte(&text, (uint8_t)c);
    aza_json_put_str(&(AzaJsonOut){.buf = &arg}, aza_all(&text));
    if (one_match(&render, &arg, true)) puts("the same");
    return 0;
  }
  render.cases = message.cases = count > 1 ? strtoull(args[1], NULL, 10) : 1 << 18;
  bool ok = match(&render);
  return !match(&message) || !ok;
}
