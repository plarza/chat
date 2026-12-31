// What html.c makes of a message, with nothing of the engine: runs are written down as text and compared.
//   clang -std=gnu23 -g -fsanitize=address,undefined -DTEST_HTML -Icore -Iui -Ihost -I../core/include -I$BASE -I$ENGINE/src tests/html_test.c $BASE/base.c $BASE/unicode.c -licucore
//   ./html_test [seconds to fuzz [seed]]
#ifdef TEST_HTML
#include "../ui/html.c"
#include <assert.h>
#include <stdio.h>
#include <time.h>

static char got[1 << 20];
static size_t got_n, letters;
static int run_n;
static bool wrote = true;
struct AzRich { int none; };
static void w(const char *s) {
  size_t k = strlen(s);
  if (got_n + k + 1 < sizeof got) memcpy(got + got_n, s, k + 1), got_n += k;
}
AzRich *az_rich(const AzRun *r, int n, AzSet s) {
  got_n = letters = 0, got[0] = 0, run_n = n;
  for (int i = 0; i < n; i++) {
    letters += strlen(r[i].text) + (r[i].link ? strlen(r[i].link) : 0) + (r[i].picture ? strlen(r[i].picture) : 0);
    if (!wrote) continue;
    static const char *const names[] = {"b", "i", "c", "s", "u", "link", "name", "hide", "block", "quote", "item", "head"};
    w("[");
    for (int k = 0; k < 12; k++)
      if (r[i].how >> k & 1) w(names[k]), w(" ");
    char level[8];
    if (r[i].level) snprintf(level, sizeof level, "%d ", r[i].level), w(level);
    if (r[i].link) w("<"), w(r[i].link), w("> ");
    if (r[i].picture) w("{"), w(r[i].picture), w("} ");
    if (got[got_n - 1] == ' ') got[--got_n] = 0, w("|");
    w(r[i].text), w("]");
  }
  return NULL;
}
static int bad;
static void is(const char *text, const char *html, const char *prefix, const char *want) {
  rich_of(text, html, prefix, (AzSet){});
  if (strcmp(got, want)) bad++, printf("%s\n  is     %s\n  wanted %s\n", html ? html : text, got, want);
}
static void html(const char *h, const char *want) { is(NULL, h, NULL, want); }
static void plain(const char *t, const char *want) { is(t, NULL, NULL, want); }

#if __has_feature(address_sanitizer) || __has_feature(undefined_behavior_sanitizer)
enum { LIMIT = 50 };                                          // watched, everything takes several times as long
#else
enum { LIMIT = 5 };                                           // milliseconds
#endif
static double own(void) { struct timespec t; clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t); return (double)t.tv_sec + (double)t.tv_nsec / 1e9; }
static uint64_t seed = 1;
static uint32_t any(uint32_t below) { return seed ^= seed << 13, seed ^= seed >> 7, seed ^= seed << 17, (uint32_t)(seed >> 20) % below; }

int main(int argc, char **argv) {
  plain("Hello", "[Hello]");
  plain("", "[]");
  plain("a\nb\n\n", "[a\nb]");
  plain("see https://aza.network/a_(b).", "[see ][link <https://aza.network/a_(b)>|https://aza.network/a_(b)][.]");
  plain("(www.abc.net.au/news), ok", "[(][link <https://www.abc.net.au/news>|www.abc.net.au/news][), ok]");
  plain("mail mira@aza.network now", "[mail ][link <mailto:mira@aza.network>|mira@aza.network][ now]");
  plain("README.md, main.rs, 1.2.3, e.g. this.So @mira:aza.network", "[README.md, main.rs, 1.2.3, e.g. this.So @mira:aza.network]");
  plain("look:https://a.io?x=1&y=2!", "[look:][link <https://a.io?x=1&y=2>|https://a.io?x=1&y=2][!]");
  plain("\u770bexample.com\u3002", "[\u770b][link <https://example.com>|example.com][\u3002]");
  plain("b\u00fccher.de", "[link <https://b\u00fccher.de>|b\u00fccher.de]");
  plain("javascript://x data:text/html,1", "[javascript://x data:text/html,1]");
  plain("https://matrix.to/#/@mira:aza.network", "[name <@mira:aza.network>|@mira]");
  plain("at 10.30 or 3.5", "[at 10.30 or 3.5]");
  is("waves", NULL, "* mira ", "[b i|* mira][i| waves]");
  is(NULL, "<p>waves</p>", "* mira ", "[b i|* mira][i| waves]");
  is(NULL, "<ul><li>a</li></ul>", "* mira ", "[b i|* mira][i| ][\n][item 1|\u2022 ][i|a]");
  html("<b>bold</b> and <i>slanted <b>both</b></i>", "[b|bold ][and ][i|slanted ][b i|both]");
  html("<p>one</p>\n<p>two</p>\n", "[one\ntwo]");
  html("a<br>b<br/><br />c<br>", "[a\nb\n\nc]");
  html("a < b &amp;&amp; c > d", "[a < b && c > d]");
  html("a &lt;b&gt; &#x1F600; &copy; &nope; &", "[a <b> \U0001F600 \u00a9 &nope; &]");
  html("<ol start=\"3\"><li>a</li><li><p>b</p><ul><li>c</li></ul></li></ol>d", "[item 1|3. ][a\n][item 1|4. ][b\n][item 2|\u2022 ][c\nd]");
  html("<blockquote>a<blockquote>b</blockquote></blockquote>c", "[quote 1|a\n][quote 2|b\n][c]");
  html("<pre><code class=\"language-c\">int a;\n\tb.c;\n</code></pre>after", "[c block|int a;\n    b.c;\n][after]");
  html("use <code>a.com  b</code> now", "[use ][c|a.com b][ now]");
  html("<h2>Head</h2>text", "[head 2|Head\n][text]");
  html("<a href=\"https://matrix.to/#/%40mira%3Aaza.network?via=x\">Mira</a>: hi", "[name <@mira:aza.network>|Mira][: hi]");
  html("<a href='https://matrix.to/#/@mira:aza.network'>@mira:aza.network</a>", "[name <@mira:aza.network>|@mira]");
  html("<a href=\"https://matrix.to/#/#room:aza.network\">room</a>", "[link <https://matrix.to/#/#room:aza.network>|room]");
  html("<a href=\"javascript:alert(1)\">x</a><a href=\"JaVa&#9;Script:alert(1)\">y</a>", "[x (javascript:alert(1))y (JaVa Script:alert(1))]");
  html("<a href=\"ftp://example.org/a\">a <b>file</b></a>, <a href=\"tel:+4930\">call</a>", "[a ][b|file ][(ftp://example.org/a), ][link <tel:+4930>|call]");
  html("<a href=\"app://x\">app://x</a> <a href=\"app://y\"></a><a href=\"app://z\">z", "[app://x z (app://z)]");
  html("see <a href=\"app://x\"> app://x</a>", "[see app://x]");
  html("<a href=\"HTTPS://x.org\">x</a> <a href=\"mailto:a@b.org\">y</a> <a href=\"matrix:u/a:b\">z</a>", "[link <HTTPS://x.org>|x][ ][link <mailto:a@b.org>|y][ z (matrix:u/a:b)]");
  plain("ftp://example.org/a magnet:?x=1 app://open.com mailto:a@b.org tel:+4930, http://x", "[ftp://example.org/a magnet:?x=1 app://open.com ][link <mailto:a@b.org>|mailto:a@b.org][ ][link <tel:+4930>|tel:+4930][, ][link <http://x>|http://x]");
  html("&Alpha;&alpha;&amp;&zwnj;|&yuml;&sup;&sup1;&sup2;&AElig;&ampx;", "[\u0391\u03b1&\u200c|\u00ff\u2283\u00b9\u00b2\u00c6&ampx;]");
  html("<ol start=\"1203\"><li>a", "[item 1|1203. ][a]");
  html("<img data-mx-emoticon src=\"mxc://a/b\" alt=\":cat:\" title=\":cat:\" height=\"32\" /> ok", "[{emote:mxc://a/b}|:cat:][ ok]");
  html("<img src=\"https://evil/x.png\" alt=\"pic\">", "[pic]");
  html("<span data-mx-spoiler=\"the end\">he <b>dies</b></span>.", "[(the end) ][hide|he][b hide| dies][.]");
  html("<span data-mx-spoiler>x</span><span>y</span>", "[hide|x][y]");
  html("<mx-reply><blockquote>old</blockquote></mx-reply>new", "[new]");
  html("x<sup>2</sup> H<sub>2</sub>O", "[x\u00b2 H\u2082O]");
  html("<table><tr><th>a</th><th>b</th></tr><tr><td>1</td><td>2</td></tr></table>", "[b|a][ | ][b|b][\n1 | 2]");
  html("<!-- no --><p title=\"a>b\">yes</p>", "[yes]");
  html("half <a href=\"https://x.org", "[half <a href=\"][link <https://x.org>|https://x.org]");
  html("a<hr>b", "[a\n\u2014\u2014\u2014\nb]");
  html("</b></i></li></ul></span></a></pre>fine", "[fine]");
  html("<del>gone</del><u>under</u>", "[s|gone][u|under]");
  is("words", "<p> </p>", NULL, "[words]");
  html("visit <b>aza.network</b>", "[visit ][b link <https://aza.network>|aza.network]");
  // A long one is cut behind a word, and says whether there was more to be seen.
  struct { const char *text, *html; size_t most; const char *want; bool more; } cut[] = {{"one two three", NULL, 9, "[one two \u2026]", true}, {"one two", NULL, 64, "[one two]", false}, {NULL, "<p>one</p><b>two</b> three", 9, NULL, true},
    {NULL, "<b>one two</b> <i> </i><br>", 9, "[b|one two]", false}, {"\u660e\u65e5\u660e\u65e5", NULL, 7, "[\u660e\u65e5\u2026]", true}};
  for (int i = 0; i < 5; i++) {
    bool more = !cut[i].more;
    rich_most(cut[i].text, cut[i].html, NULL, (AzSet){}, cut[i].most, &more);
    if (more != cut[i].more || (cut[i].want && strcmp(got, cut[i].want))) bad++, printf("cut %d: %s, %s\n", i, got, more ? "more" : "all");
  }
  assert(rich_only_emotes("<img src=\"mxc://a/b\" alt=\"x\"> <img src=\"mxc://a/c\" alt=\"y\">"));
  assert(!rich_only_emotes("<img src=\"mxc://a/b\" alt=\"x\"> hi") && !rich_only_emotes("hi") && !rich_only_emotes("<img src='https://a/b' alt='x'>"));

  static const char *const bits[] = {"<", ">", "/", "\"", "'", "=", " ", "\n", "\t", "&", ";", "#", "x", "&lt;", "&#x", "&#55296;", "<b>", "</b>", "<p>", "</p>", "<br>", "<ul>", "<ol start=", "</ol>", "<li>", "</li>", "<pre>", "</pre>", "<code>", "</code>",
    "<blockquote>", "</blockquote>", "<a href=\"", "https://", "matrix.to/#/@", "a:b", "</a>", "<img src=\"mxc://", "\" alt=\"", "<span data-mx-spoiler=\"", "</span>", "<!--", "-->", "<sup>", "<sub>", "</sub>", "<h1>", "</h1>", "<table>", "<td>", "<mx-reply>",
    "</mx-reply>", "www.", ".com", "a@b.org", "%40", "(", ")", "\xe2\x80\xa6", "\xf0\x9f\x98\x80", "\xe2", "\xff", "mailto:", "word", "\u00a0", "\ufffc", "<hr>"};
  // Nothing takes long, however it was meant: 64 KB is the most a message can have. First what did once, or might; then anything repeated, with anything before it.
  wrote = false;
  static const char *const worst[] = {"<", "<a href=\"", "&", "a.", "a@", "https://", "file://", "data://", "javascript://", "<b ", "<!--", "<!-- >", "<!-- ", "<!>", "<li>", "<li>a", "<ol><li>a", "<blockquote>", "<blockquote>a", "<span data-mx-spoiler>",
    "<span data-mx-spoiler=x>a", "(", "a:", "<br>", "<pre>\t", "a.com", "a.zz ", "a.io ", "a@b.c ", "a@b.io ", "&#", "&a;", "&yuml;", "&zwnj;", "=\"", "mxc://a.b@c.d/", "a b='c' ", "<b>a</b>b", "<x>", "<x y=\"z\">", "</a", "<a href=x>a", "<a href=https://x.io>a",
    "<img src=mxc://a/b>", "<img alt=x>", "<td>a", "<sup>1</sup>a", "https://matrix.to/#/@a:b ", "@a:b.c", "a/b.c:d_", "\xe2\x80\xa6", "\xff", "www.", "http://)", "tel:", "mailto:.", "a_.b", "<pre>a</pre>", "\n", " \t"};
  static char big[65537];
  double most = 0;
  int slow = 0, patterns = 0;
  char slowest[256] = "";
  const double limit = LIMIT;
  for (int k = 0; k < (int)(sizeof worst / sizeof *worst) + 1024; k++) {
    char head[128] = "", one[256] = "";
    if (k < (int)(sizeof worst / sizeof *worst)) snprintf(one, sizeof one, "%s", worst[k]);
    else {
      if (any(2)) snprintf(head, sizeof head, "%s%s", bits[any(sizeof bits / sizeof *bits)], bits[any(sizeof bits / sizeof *bits)]);
      for (int j = 1 + (int)any(4); j--;) strcat(one, bits[any(sizeof bits / sizeof *bits)]);
    }
    size_t h = strlen(head), n = strlen(one);
    memcpy(big, head, h);
    for (size_t i = h; i < 65536; i++) big[i] = one[(i - h) % n];
    for (int how = 0; how < 2; how++) {
      double ms = 1e9;
      for (int j = 0; j < 4 && ms > limit; j++) {             // held up by others, it is tried again
        double from = own();
        rich_of(how ? NULL : big, how ? big : NULL, how ? "* x " : NULL, (AzSet){}), rich_only_emotes(big);
        ms = fmin(ms, (own() - from) * 1000);
      }
      if (ms > most) most = ms, snprintf(slowest, sizeof slowest, "%s then %s, as %s", head, one, how ? "HTML" : "text");
      if (ms > limit && slow++ < 16) bad++, printf("64 KB of “%s” after “%s” take %.1f ms as %s\n", one, head, ms, how ? "HTML" : "text");
      patterns++;
    }
  }
  for (char *c = slowest; *c; c++) if (*c == '\n' || *c == '\t') *c = ' ';
  printf("%d kinds of 64 KB: the slowest %.2f ms (%s)\n", patterns, most, slowest);
  double seconds = argc > 1 ? atof(argv[1]) : 1;
  if (argc > 2) seed = strtoull(argv[2], NULL, 10) * 2654435761u + 1;   // several at once, each its own
  time_t end = time(NULL) + (time_t)seconds;
  long rounds = 0;
  while (seconds > 0 && time(NULL) <= end)
    for (int k = 0; k < 256; k++, rounds++) {
      size_t room = any(8) ? 512 : 8192, n = 0;
      char *s = malloc(room);                                 // from malloc and no longer than it is, so that one byte too far is seen
      for (int parts = (int)any(any(8) ? 48 : 1024); parts--;) {
        const char *b = bits[any(sizeof bits / sizeof *bits)];
        size_t l = strlen(b);
        if (n + l + 1 < room) memcpy(s + n, b, l), n += l;
        if (!any(16) && n + 2 < room) s[n++] = (char)(1 + any(255));
      }
      s = realloc(s, n + 1), s[n] = 0;
      rich_most(any(2) ? s : NULL, any(4) ? s : NULL, any(4) ? NULL : "* mira ", (AzSet){}, any(2) ? SIZE_MAX : 1 + any(4096), NULL);
      if (letters > n * 24 + 1024) bad++, printf("%zu bytes became %zu\n", n, letters);
      rich_only_emotes(s);
      free(s);
    }
  static const char *const speed[][2] = {{"Are you coming tonight? We could take the train at 7.", NULL}, {"look at https://aza.network/spaces/12 when you can", NULL},
    {"x", "<p><strong>Friday</strong>: train at 7, lunch at the <a href=\"https://example.org/lake\">lake</a> with <a href=\"https://matrix.to/#/@mira:aza.network\">Mira</a></p>"}};
  for (int k = 0; k < 3; k++) {
    clock_t t = clock();
    for (int i = 0; i < 100000; i++) rich_of(speed[k][0], speed[k][1], NULL, (AzSet){});
    printf("%.2f us  %s\n", (double)(clock() - t) * 10 / CLOCKS_PER_SEC, speed[k][1] ? "HTML" : speed[k][0]);
  }
  printf("%ld made-up messages; %d wrong\n", rounds, bad);
  return bad != 0;
}
#endif
