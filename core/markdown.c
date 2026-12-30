// Markdown to HTML: GitHub's, with tables, struck-out text and lists of tasks. First every line is put into a tree of blocks, where what
// may turn out to be a link, code or emphasis is only marked; then, as it's written out, each run of marks becomes what it is. Exactly what
// the Rust engine wrote, letter for letter: the same words must look the same whoever sent them.

#include "../.deps/protocol/c/base/unicode.h"
#include "message.h"

#include <stdio.h>
#include <stdlib.h>

#include "markdown.inc"

typedef enum {
  ROOT,
  // Not known yet what they are.
  MAYBE_EMPHASIS, MAYBE_CODE, MAYBE_HTML, MAYBE_OPEN, MAYBE_CLOSE, MAYBE_IMAGE,
  // In a line.
  EMPHASIS, STRONG, STRUCK, CODE, LINK, IMAGE, TASK, SOME_HTML, MADE_TEXT, HTML_LINE, TEXT, SOFT_BREAK, HARD_BREAK,
  // Blocks.
  PARAGRAPH, TIGHT, RULE, HEADING, FENCED, INDENTED, HTML_BLOCK, QUOTE, LIST, ITEM, TABLE, TABLE_HEAD, TABLE_ROW, TABLE_CELL,
} Kind;

enum { IS_TIGHT = 1, LAST_LINE_EMPTY = 2 };
enum { MOST_PARENS = 32, MOST_LABEL = 1000, MOST_MADE_CELLS = 1 << 18, MOST_LINKED = 100000 };

typedef struct {
  uint32_t child, next;  // 0: none
  size_t start, end;     // of the text
  Kind kind;
  uint8_t c;             // a list's marker
  bool a, b;             // emphasis: can open, can close; code: after a \; close: can be a reference; break: by a \; text: after a \; task: done
  uint8_t flags;         // a list's
  uint64_t n;            // how many marks; a heading's level; a list's first number; an item's indent; a quote's kind; a table's columns
  AzaStr s, title;       // code, made text, a link's address (`a`: an email's), a table's columns
} Node;

typedef struct { uint32_t start; size_t count, run; uint8_t c; bool both; } Open;  // emphasis that may yet be closed
typedef struct { uint32_t node; enum { A_LINK, AN_IMAGE, NO_LINK } kind; } Bracket;
typedef struct { size_t count; uint32_t first, last; } Ticks;                       // runs of so many `
typedef struct { uint32_t node, next; } Tick;
typedef struct { AzaStr label, address, title; } Definition;

typedef struct {
  AzaStr text;
  AzaArena *arena;
  AZA_LIST(Node) nodes;
  AZA_LIST(uint32_t) spine;  // the way down to where we are
  uint32_t cur;
  size_t begin_item;         // + 1; 0: none
  bool blank;                // the last line was
  AZA_LIST(Definition) definitions;
  size_t linked;             // how much more may come from definitions
  size_t no_cdata, no_processing, no_declaration, no_comment;  // before here there is no end of one
  AZA_LIST(Open) open;
  size_t bounds[9];
  AZA_LIST(Bracket) brackets;
  size_t disabled;
  AZA_LIST(Ticks) ticks;
  AZA_LIST(Tick) tick;
  bool tick_seen;
} Md;

#define AT(i) (m->nodes.items[i])

static uint8_t byte(AzaStr s, size_t i) { return (uint8_t)s.at[i]; }
static bool is(AzaStr s, size_t i, char c) { return i < s.length && s.at[i] == c; }
static AzaStr part(AzaStr s, size_t from, size_t to) {
  if (to > s.length) to = s.length;
  return from < to ? (AzaStr){s.at + from, to - from} : (AzaStr){s.at + (from < s.length ? from : s.length), 0};
}

// ---- the tree

static uint32_t make(Md *m, Node node) {
  AZA_PUSH(&m->nodes, node);
  return (uint32_t)m->nodes.count - 1;
}

static uint32_t up(Md *m) { return m->spine.count ? m->spine.items[m->spine.count - 1] : 0; }

static uint32_t append(Md *m, Node node) {
  uint32_t i = make(m, node), parent = up(m);
  if (m->cur) AT(m->cur).next = i;
  else if (parent) AT(parent).child = i;
  return m->cur = i;
}

static void down(Md *m) {
  AZA_PUSH(&m->spine, m->cur);
  m->cur = AT(m->cur).child;
}

static uint32_t back(Md *m) { return m->cur = m->spine.items[--m->spine.count]; }

static void append_text(Md *m, size_t start, size_t end, bool escaped) {
  if (end <= start) return;
  if (m->cur && AT(m->cur).kind == TEXT && AT(m->cur).end == start) { AT(m->cur).end = end; return; }
  append(m, (Node){.kind = TEXT, .start = start, .end = end, .a = escaped});
}

static bool in_table(Md *m) {
  for (size_t i = m->spine.count; i-- > 0;) {
    Kind k = AT(m->spine.items[i]).kind;
    if (k == TABLE) return true;
    if (!((k >= MAYBE_EMPHASIS && k <= HARD_BREAK) || (k >= TABLE_HEAD && k <= TABLE_CELL))) return false;
  }
  return false;
}

// ---- characters

static bool is_space(uint8_t c) { return (c >= 9 && c <= 13) || c == ' '; }
static bool is_gap(uint8_t c) { return c == '\t' || c == 0x0b || c == 0x0c || c == ' '; }  // not the end of a line
static bool is_letter(uint8_t c) { return (uint8_t)((c | 0x20) - 'a') < 26; }
static bool is_digit(uint8_t c) { return (uint8_t)(c - '0') < 10; }
static bool is_alnum(uint8_t c) { return is_letter(c) || is_digit(c); }
static bool is_punct(uint8_t c) { return (c >= '!' && c <= '/') || (c >= ':' && c <= '@') || (c >= '[' && c <= '`') || (c >= '{' && c <= '~'); }

static bool is_punctuation(uint32_t c) {
  if (c < 128) return is_punct((uint8_t)c);
  if (c > 0x1fbca) return false;
  size_t low = 0, high = sizeof PUNCTUATION / sizeof *PUNCTUATION;
  while (low < high) {
    size_t mid = (low + high) / 2;
    if (PUNCTUATION[mid].place == c / 16) return PUNCTUATION[mid].mask >> (c & 15) & 1;
    if (PUNCTUATION[mid].place < c / 16) low = mid + 1;
    else high = mid;
  }
  return false;
}

static uint32_t first_char(AzaStr s) { return aza_take_char(&s); }
static uint32_t last_char(AzaStr s) {
  size_t i = s.length - 1;
  while (i > 0 && (byte(s, i) & 0xc0) == 0x80) i--;
  return first_char(aza_from(s, i));
}

static void add_folded(AzaBuf *out, AzaStr s) {
  while (s.length) {
    uint32_t c = aza_take_char(&s), low[3];
    size_t from = 0, to = sizeof FOLDS / sizeof *FOLDS;
    while (from < to) {
      size_t mid = (from + to) / 2;
      if (FOLDS[mid].from < c) from = mid + 1;
      else to = mid;
    }
    if (from < sizeof FOLDS / sizeof *FOLDS && FOLDS[from].from == c) {
      for (int i = 0; i < 3 && FOLDS[from].to[i]; i++) aza_add_char(out, FOLDS[from].to[i]);
      continue;
    }
    size_t n = aza_lower(c, low);
    for (size_t i = 0; i < n; i++) aza_add_char(out, low[i]);
  }
}

static size_t run_of(AzaStr s, size_t from, char c) {
  size_t i = from;
  while (i < s.length && s.at[i] == c) i++;
  return i - from;
}
static size_t gap(AzaStr s, size_t from) {
  size_t i = from;
  while (i < s.length && is_gap(byte(s, i))) i++;
  return i - from;
}
static size_t gap_before(AzaStr s, size_t from, size_t to) {
  size_t i = to;
  while (i > from && is_gap(byte(s, i - 1))) i--;
  return to - i;
}

// The end of a line at `i`, or of everything: how long it is, or below 0.
static int eol(AzaStr s, size_t i) {
  if (i >= s.length) return 0;
  if (s.at[i] == '\n') return 1;
  if (s.at[i] == '\r') return is(s, i + 1, '\n') ? 2 : 1;
  return -1;
}
static ptrdiff_t blank_line(AzaStr s, size_t i) {
  size_t n = gap(s, i);
  int e = eol(s, i + n);
  return e < 0 ? -1 : (ptrdiff_t)n + e;
}
static size_t next_line(AzaStr s, size_t i) {
  const char *at = i < s.length ? memchr(s.at + i, '\n', s.length - i) : NULL;
  return at ? (size_t)(at - s.at) + 1 : s.length;
}

// ---- the start of a line

typedef struct {
  AzaStr s;
  size_t at, tab, spaces, no_rule;
} Line;

static Line line_at(AzaStr text, size_t i) { return (Line){.s = part(text, i, text.length)}; }

static size_t spaces_left(Line *l, size_t n) {
  size_t some = l->spaces < n ? l->spaces : n;
  l->spaces -= some, n -= some;
  while (n > 0 && l->at < l->s.length) {
    if (l->s.at[l->at] == ' ') l->at++, n--;
    else if (l->s.at[l->at] == '\t') {
      size_t wide = 4 - (l->at - l->tab) % 4;
      l->tab = ++l->at;
      size_t used = wide < n ? wide : n;
      n -= used;
      l->spaces = wide - used;
    } else break;
  }
  return n;
}
static bool line_spaces(Line *l, size_t n) { return spaces_left(l, n) == 0; }
static size_t line_upto(Line *l, size_t n) { return n - spaces_left(l, n); }
static void line_all(Line *l) {
  l->spaces = 0;
  while (l->at < l->s.length && (l->s.at[l->at] == ' ' || l->s.at[l->at] == '\t')) l->at++;
}
static bool line_done(const Line *l) { return l->at >= l->s.length || l->s.at[l->at] == '\r' || l->s.at[l->at] == '\n'; }
static bool line_char(Line *l, char c) { return is(l->s, l->at, c) ? (l->at++, true) : false; }

static bool line_quote(Line *l) {
  if (!line_char(l, '>')) return false;
  line_spaces(l, 1);
  return true;
}

static const char *const ALERTS[] = {NULL, "note", "tip", "important", "warning", "caution"};

static bool same_letters(AzaStr s, size_t at, const char *low) {
  size_t n = strlen(low);
  if (s.length < at + n) return false;
  for (size_t i = 0; i < n; i++) if ((is_letter(byte(s, at + i)) ? byte(s, at + i) | 0x20 : byte(s, at + i)) != low[i]) return false;
  return true;
}

static int line_alert(Line *l) {
  size_t save = l->at;
  if (line_char(l, '[') && line_char(l, '!'))
    for (int i = 1; i <= 5; i++) if (same_letters(l->s, l->at, ALERTS[i])) {
      l->at += strlen(ALERTS[i]);
      ptrdiff_t n = line_char(l, ']') ? blank_line(l->s, l->at) : -1;
      if (n < 0) break;
      l->at += (size_t)n;
      return i;
    }
  l->at = save;
  return 0;
}

// Three or more *, - or _ and nothing else: where it ends. Below 0: isn't one, and `stop` is as far as it might have been.
static ptrdiff_t rule(AzaStr s, size_t from, size_t *stop) {
  if (stop) *stop = 0;
  if (from + 3 > s.length) return -1;
  char c = s.at[from];
  if (c != '*' && c != '-' && c != '_') return -1;
  size_t n = 0, i = from;
  for (; i < s.length; i++) {
    if (s.at[i] == '\n' || s.at[i] == '\r') { i += (size_t)eol(s, i); break; }
    if (s.at[i] == c) n++;
    else if (s.at[i] != ' ' && s.at[i] != '\t') { if (stop) *stop = i - from; return -1; }
  }
  if (n >= 3) return (ptrdiff_t)(i - from);
  if (stop) *stop = i - from;
  return -1;
}

static void end_marker(Line *l, size_t *indent) {
  if (blank_line(l->s, l->at) >= 0) return;
  Line save = *l;
  size_t after = line_upto(l, 4);
  if (after < 4) *indent += after;
  else *l = save;
}

static bool line_marker(Line *l, size_t indent, uint8_t *mark, uint64_t *number, size_t *inside) {
  Line save = *l;
  if (l->at < l->s.length) {
    uint8_t c = byte(l->s, l->at);
    if (c == '-' || c == '+' || c == '*') {
      if (l->at >= l->no_rule) {
        size_t stop;
        if (rule(l->s, l->at, &stop) >= 0) { *l = save; return false; }
        l->no_rule = stop;
      }
      l->at++;
      if (line_spaces(l, 1) || line_done(l)) {
        *mark = c, *number = 0, *inside = indent + 2;
        end_marker(l, inside);
        return true;
      }
    } else if (is_digit(c)) {
      size_t start = l->at, i = start + 1;
      uint64_t n = c - '0';
      while (i < l->s.length && i - start < 10) {
        c = byte(l->s, i++);
        if (is_digit(c)) { n = n * 10 + (c - '0'); continue; }
        if (c != ')' && c != '.') break;
        l->at = i;
        if (!line_spaces(l, 1) && !line_done(l)) break;
        *mark = c, *number = n, *inside = indent + 1 + i - start;
        end_marker(l, inside);
        return true;
      }
    }
  }
  *l = save;
  return false;
}

static int line_task(Line *l) {  // below 0: none; 1: done
  Line save = *l;
  line_upto(l, 3);
  if (line_char(l, '[') && l->at < l->s.length) {
    uint8_t c = byte(l->s, l->at);
    if (is_gap(c) || (c | 0x20) == 'x') {
      l->at++;
      if (line_char(l, ']') && l->at < l->s.length && is_space(byte(l->s, l->at))) return !is_gap(c);
    }
  }
  *l = save;
  return -1;
}

// How many of the blocks we're in this line goes on with.
static size_t containers(Md *m, Line *l, bool update) {
  size_t i = 0, count = m->spine.count, seen = 0;
  while (seen < count) {
    Node *n = &AT(m->spine.items[seen++]);
    if (n->kind == LIST && update) {
      if (!line_done(l)) n->flags &= (uint8_t)~LAST_LINE_EMPTY;
      else if (n->flags & LAST_LINE_EMPTY && l->spaces == 0) return count;
      else n->flags |= LAST_LINE_EMPTY;
    } else if (n->kind == QUOTE) {
      Line save = *l;
      line_spaces(l, 3);
      if (!line_quote(l)) { *l = save; break; }
    } else if (n->kind == ITEM) {
      Line save = *l;
      if (!line_spaces(l, n->n) && !line_done(l)) { *l = save; break; }
    }
    i++;
  }
  for (; seen < count; seen++) if (AT(m->spine.items[seen]).kind == LIST) AT(m->spine.items[seen]).flags &= (uint8_t)~LAST_LINE_EMPTY;
  return i;
}

static size_t skip_prefix(Md *m, AzaStr s, size_t at) {
  Line l = line_at(s, at);
  containers(m, &l, false);
  return l.at;
}

// ---- what a line starts with

static size_t indent_of(AzaStr s, size_t from, size_t most, size_t *spaces) {  // how far in the text
  size_t at = 0, n = 0;
  for (size_t i = from; i < s.length; i++) {
    at = i - from;
    if (s.at[i] == ' ') { if (++n == most) break; }
    else if (s.at[i] == '\t') {
      size_t more = n + 4 - (n & 3);
      if (more > most) break;
      n = more;
    } else break;
  }
  *spaces = n;
  return at;
}

static int atx(AzaStr s, size_t at) {
  size_t n = run_of(s, at, '#');
  return n >= 1 && n <= 6 && (at + n >= s.length || is_space(byte(s, at + n))) ? (int)n : 0;
}

static size_t setext(AzaStr s, size_t at, int *level) {  // 0: isn't one
  if (!is(s, at, '=') && !is(s, at, '-')) return 0;
  *level = s.at[at] == '=' ? 1 : 2;
  size_t n = run_of(s, at, s.at[at]);
  ptrdiff_t rest = blank_line(s, at + n);
  return rest < 0 ? 0 : n + (size_t)rest;
}

static size_t fence(AzaStr s, size_t at) {
  if (!is(s, at, '`') && !is(s, at, '~')) return 0;
  size_t n = run_of(s, at, s.at[at]);
  if (n < 3) return 0;
  if (s.at[at] == '`' && memchr(s.at + at + n, '`', next_line(s, at + n) - at - n)) return 0;
  return n;
}

static ptrdiff_t fence_end(AzaStr s, size_t at, char c, size_t count) {
  if (at >= s.length) return 0;
  size_t n = run_of(s, at, c);
  if (n < count) return -1;
  n += run_of(s, at + n, ' ');
  return eol(s, at + n) < 0 ? -1 : (ptrdiff_t)n;
}

static const char *const TAGS[] = {
  "address", "article", "aside", "base", "basefont", "blockquote", "body", "caption", "center", "col", "colgroup", "dd", "details", "dialog", "dir",
  "div", "dl", "dt", "fieldset", "figcaption", "figure", "footer", "form", "frame", "frameset", "h1", "h2", "h3", "h4", "h5", "h6", "head", "header",
  "hr", "html", "iframe", "legend", "li", "link", "main", "menu", "menuitem", "nav", "noframes", "ol", "optgroup", "option", "p", "param", "search",
  "section", "summary", "table", "tbody", "td", "tfoot", "th", "thead", "title", "tr", "track", "ul",
};

static bool block_tag(AzaStr s, size_t at) {
  if (is(s, at, '/')) at++;
  size_t n = 0;
  while (at + n < s.length && is_alnum(byte(s, at + n))) n++;
  bool found = false;
  for (size_t i = 0; i < sizeof TAGS / sizeof *TAGS && !found; i++) {
    found = strlen(TAGS[i]) == n;
    // Digits are taken as they are with the letters' bit, which they have already.
    for (size_t j = 0; j < n && found; j++) found = (byte(s, at + j) | 0x20) == (uint8_t)TAGS[i][j];
  }
  if (!found) return false;
  at += n;
  return at >= s.length || strchr(" \t\r\n>", s.at[at]) ? at >= s.length || s.at[at] : is(s, at, '/') && is(s, at + 1, '>');
}

static const char *html_end(AzaStr s, size_t at) {
  static const char *const tags[][2] = {{"pre", "</pre>"}, {"style", "</style>"}, {"script", "</script>"}, {"textarea", "</textarea>"}};
  static const char *const marks[][2] = {{"!--", "-->"}, {"?", "?>"}, {"![CDATA[", "]]>"}};
  for (int i = 0; i < 4; i++) {
    size_t n = strlen(tags[i][0]);
    if (s.length < at + n) break;
    if (same_letters(s, at, tags[i][0]) && (s.length == at + n || is_space(byte(s, at + n)) || s.at[at + n] == '>')) return tags[i][1];
  }
  for (int i = 0; i < 3; i++) if (aza_starts(aza_from(s, at), aza_str(marks[i][0]))) return marks[i][1];
  return is(s, at, '!') && at + 1 < s.length && is_letter(byte(s, at + 1)) ? ">" : NULL;
}

// "|:--|--:|": how long it is, and its columns.
static size_t table_line(Md *m, AzaStr s, size_t from, AzaStr *columns) {
  size_t spaces, i = indent_of(s, from, 4, &spaces) + from;
  if (spaces > 3 || i >= s.length) return 0;
  AzaBuf cols = {0};
  char side = 0;
  bool start = true, pipe = false, hyphen = false, here = false, bad = false;
  if (s.at[i] == '|') i++, pipe = true;
  for (; i < s.length; i++) {
    int e = eol(s, i);
    if (e >= 0) { i += (size_t)e; break; }
    char c = s.at[i];
    if (c == ':') {
      if (start && !side) side = 'l';
      else if (!start && side == 'l') side = 'c';
      else if (!start && !side) side = 'r';
      start = false;
    } else if (c == '-') start = false, hyphen = here = true;
    else if (c == '|') {
      start = pipe = true;
      aza_add_byte(&cols, (uint8_t)side);
      side = 0;
      if (!here) { bad = true; break; }
      here = false;
    } else if (c != ' ') { bad = true; break; }
  }
  if (!start) aza_add_byte(&cols, (uint8_t)side);
  bad = bad || !pipe || !hyphen;
  if (!bad) *columns = aza_put_str(m->arena, aza_all(&cols));
  aza_free(&cols);
  return bad ? 0 : i - from;
}

static size_t header_columns(AzaStr s, size_t pipes, size_t start, size_t last) {
  start += gap(s, start);
  if (is(s, start, '|')) pipes--;
  return blank_line(s, last + 1) >= 0 ? pipes : pipes + 1;
}

static bool interrupts_but_tables(Md *m, size_t at, bool current) {
  AzaStr s = m->text;
  if (eol(s, at) >= 0 || rule(s, at, NULL) >= 0 || atx(s, at) || fence(s, at) || is(s, at, '>')) return true;
  uint8_t c = byte(s, at);
  size_t w = 0, number = 0;
  if (c == '-' || c == '+' || c == '*') w = 1;
  else if (is_digit(c)) {
    size_t i = 0;
    while (i < 9 && at + i < s.length && is_digit(byte(s, at + i))) number = number * 10 + (byte(s, at + i++) - '0');
    if (is(s, at + i, '.') || is(s, at + i, ')')) w = i + 1;
  }
  if (w) {
    size_t after, n = indent_of(s, at + w, 5, &after);
    bool blank = blank_line(s, at + w) >= 0;
    if (after > 0 || eol(s, at + w) >= 0) {
      if (after > 4) n = 1;
      if (blank) n = 0;
      if (!current || in_table(m) || ((!is_digit(c) || number == 1) && blank_line(s, at + w + n) < 0)) return true;
    }
  }
  return c == '<' && (html_end(s, at + 1) || block_tag(s, at + 1));
}

// Whether what's at `at` ends a paragraph above it.
static bool interrupts(Md *m, size_t at, bool current) {
  if (interrupts_but_tables(m, at, current)) return true;
  AzaStr s = m->text;
  if (!is(s, at, '|')) return false;
  size_t pipes = 0, next = 0, last = 0;
  bool escaped = false;
  for (size_t i = at; i < s.length; i++) {
    char c = s.at[i];
    if (c == '\\') { escaped = true; continue; }
    if (c == '|' && !escaped) pipes++, last = i;
    else if (c == '\r' || c == '\n') { next = i + (size_t)eol(s, i); break; }
    escaped = false;
  }
  if (!next) return false;
  Line l = line_at(s, next);
  if (containers(m, &l, false) != m->spine.count) return false;
  AzaStr columns;
  return table_line(m, s, next + l.at, &columns) && columns.length == header_columns(s, pipes, at, last);
}

// ---- characters by name, and by a \.

static size_t entity(Md *m, AzaStr s, size_t at, AzaStr *out) {  // 0: isn't one
  size_t i = at + 1;
  if (is(s, i, '#')) {
    bool hex = ++i < s.length && (byte(s, i) | 0x20) == 'x';
    i += hex;
    uint32_t c = 0;
    size_t n = 0;
    for (; n < (hex ? 6u : 7u) && i < s.length; i++, n++) {
      uint8_t b = byte(s, i);
      if (is_digit(b)) c = c * (hex ? 16 : 10) + (b - '0');
      else if (hex && (b | 0x20) >= 'a' && (b | 0x20) <= 'f') c = c * 16 + ((b | 0x20) - 'a' + 10u);
      else break;
    }
    if (!n || !is(s, i, ';')) return 0;
    AzaBuf one = {0};
    aza_add_char(&one, !c || c > 0x10ffff || (c >= 0xd800 && c < 0xe000) ? 0xfffd : c);
    *out = aza_put_str(m->arena, aza_all(&one));
    aza_free(&one);
    return i + 1 - at;
  }
  while (i < s.length && is_alnum(byte(s, i))) i++;
  if (!is(s, i, ';')) return 0;
  AzaStr name = part(s, at + 1, i);
  size_t low = 0, high = sizeof ENTITIES / sizeof *ENTITIES;
  while (low < high) {
    size_t mid = (low + high) / 2;
    int d = aza_compare(aza_str(ENTITIES[mid].name), name);
    if (!d) { *out = aza_str(ENTITIES[mid].is); return i + 1 - at; }
    if (d < 0) low = mid + 1;
    else high = mid;
  }
  return 0;
}

static AzaStr done(Md *m, AzaBuf *buf) {
  AzaStr s = aza_put_str(m->arena, aza_all(buf));
  aza_free(buf);
  return s;
}

static AzaStr unescape(Md *m, AzaStr s, bool table) {
  AzaBuf out = {0};
  size_t mark = 0, i = 0, n;
  AzaStr c;
  while (i < s.length) {
    if (s.at[i] == '\\' && table && is(s, i + 1, '\\') && is(s, i + 2, '|')) aza_add(&out, part(s, mark, i)), mark = i + 2, i += 3;
    else if (s.at[i] == '\\' && i + 1 < s.length && is_punct(byte(s, i + 1))) aza_add(&out, part(s, mark, i)), mark = i + 1, i += 2;
    else if (s.at[i] == '&' && (n = entity(m, s, i, &c))) aza_add(&out, part(s, mark, i)), aza_add(&out, c), mark = i += n;
    else if (s.at[i] == '\r') aza_add(&out, part(s, mark, i)), mark = ++i;
    else i++;
  }
  if (!mark) return s;
  aza_add(&out, part(s, mark, s.length));
  return done(m, &out);
}

// ---- links

typedef enum { ONE_LINE_ONLY, IN_LINE, IN_DEFINITION } Breaks;

// What's in [ ], from just after the [: how long it is with its ]; 0: isn't one.
static size_t label(Md *m, AzaStr s, size_t from, Breaks breaks, AzaStr *out) {
  bool table = in_table(m), only_space = true, ok = false;
  size_t i = from, mark = from, chars = 0;
  AzaBuf buf = {0};
  while (chars < MOST_LABEL && i < s.length) {
    uint8_t c = byte(s, i);
    if (c == '[') break;
    if (c == ']') { ok = true; break; }
    if (c == '|' && table && i > from && s.at[i - 1] == '\\') {
      aza_add(&buf, part(s, mark, i - 1)), aza_add_byte(&buf, '|');
      mark = ++i, only_space = false;
    } else if (c == '\\' && table && is(s, i + 1, '|')) {
      aza_add(&buf, part(s, mark, i)), aza_add_byte(&buf, '|');
      mark = i += 2, chars++, only_space = false;
    } else if (c == '\\' && i + 1 >= s.length) break;
    else if (c == '\\' && is_punct(byte(s, i + 1))) i += 2, chars += 2, only_space = false;
    else if (is_space(c)) {
      size_t wide = 0, lines = 0, start = i;
      bool bad = false;
      while (i < s.length && is_space(byte(s, i))) {
        int e = eol(s, i);
        if (e < 0) { wide += s.at[i++] == ' ' ? 1 : 2; continue; }
        if (++lines > 1 || breaks == ONE_LINE_ONLY) { bad = true; break; }
        i += (size_t)e;
        if (breaks == IN_LINE) i += skip_prefix(m, s, i);
        else {
          Line l = line_at(s, i);
          bool current = containers(m, &l, false) == m->spine.count;
          int level;
          if (!line_spaces(&l, 4) && (interrupts(m, i + l.at, current) || (current && setext(s, i + l.at, &level)))) { bad = true; break; }
          i += l.at;
        }
        wide += 2;
      }
      if (bad) break;
      if (wide > 1) {
        aza_add(&buf, part(s, mark, start)), aza_add_byte(&buf, ' ');
        mark = i, chars += i - start;
      } else chars++;
    } else {
      only_space = false;
      i++;
      if (c & 0x80) chars++;
    }
  }
  ok = ok && !only_space && chars < MOST_LABEL;
  if (ok) {
    AzaStr all = part(s, from, i);
    if (mark != from) {
      aza_add(&buf, part(s, mark, i));
      all = aza_put_str(m->arena, aza_all(&buf));
    }
    while (all.length && strchr(" \r\n\t", all.at[0]) && all.at[0]) all = aza_from(all, 1);
    while (all.length && strchr(" \r\n\t", all.at[all.length - 1]) && all.at[all.length - 1]) all.length--;
    *out = all;
  }
  aza_free(&buf);
  return ok ? i + 1 - from : 0;
}

static ptrdiff_t destination(AzaStr s, size_t from, AzaStr *out) {
  size_t i = from, nest = 0;
  if (is(s, i, '<')) {
    for (i++; i < s.length; i++) {
      char c = s.at[i];
      if (c == '\n' || c == '\r' || c == '<') return -1;
      if (c == '>') { *out = part(s, from + 1, i); return (ptrdiff_t)(i + 1 - from); }
      if (c == '\\' && i + 1 < s.length && is_punct(byte(s, i + 1))) i++;
    }
    return -1;
  }
  for (; i < s.length && byte(s, i) > 0x20; i++) {
    char c = s.at[i];
    if (c == '(') { if (nest++ > MOST_PARENS) return -1; }
    else if (c == ')') { if (!nest) break; nest--; }
    else if (c == '\\' && i + 1 < s.length && is_punct(byte(s, i + 1))) i++;
  }
  if (nest) return -1;
  *out = part(s, from, i);
  return (ptrdiff_t)(i - from);
}

static bool definition_space(Md *m, size_t *at, size_t *lines) {
  AzaStr s = m->text;
  size_t i = *at;
  *lines = 0;
  for (;;) {
    i += gap(s, i);
    int e = eol(s, i);
    if (e < 0) break;
    i += (size_t)e;
    if (++*lines > 1) return false;
    Line l = line_at(s, i);
    bool current = containers(m, &l, false) == m->spine.count;
    int level;
    if (!line_spaces(&l, 4) && (interrupts(m, i + l.at, current) || setext(s, i + l.at, &level))) return false;
    i += l.at;
  }
  *at = i;
  return true;
}

static size_t definition_title(Md *m, size_t from, AzaStr *out) {
  AzaStr s = m->text;
  if (from >= s.length) return 0;
  char close = s.at[from] == '(' ? ')' : s.at[from];
  if (close != ')' && close != '"' && close != '\'') return 0;
  if (s.at[from] == ')') return 0;
  size_t i = from + 1, start = i;
  AzaBuf buf = {0};
  bool many = false;
  while (i < s.length) {
    char c = s.at[i];
    if (c == '(' && close == ')') break;
    if (c == '\n' || c == '\r') {
      many = true;
      aza_add(&buf, part(s, start, i)), aza_add_byte(&buf, '\n');
      i++;
      if (c == '\r' && is(s, i, '\n')) i++;
      Line l = line_at(s, i);
      bool current = containers(m, &l, false) == m->spine.count;
      int level;
      if (!line_spaces(&l, 4) && (interrupts(m, i + l.at, current) || setext(s, i + l.at, &level))) break;
      line_all(&l);
      start = i += l.at;
      if (blank_line(s, i) >= 0) break;
    } else if (c == '\\') {
      i++;
      if (i < s.length && s.at[i] != '\r' && s.at[i] != '\n') i++;
    } else if (c == close) {
      if (many) aza_add(&buf, part(s, start, i)), *out = done(m, &buf);
      else *out = part(s, start, i);
      return i + 1 - from;
    } else i++;
  }
  aza_free(&buf);
  return 0;
}

// "[label]: address "title"": how long it is; 0: isn't one.
static size_t definition(Md *m, size_t from, Definition *out) {
  AzaStr s = m->text;
  if (!is(s, from, '[')) return 0;
  size_t n = label(m, s, from + 1, IN_DEFINITION, &out->label);
  if (!n || !is(s, from + 1 + n, ':')) return 0;
  size_t i = from + n + 2, lines;
  if (!definition_space(m, &i, &lines)) return 0;
  AzaStr address, title;
  ptrdiff_t length = destination(s, i, &address);
  if (length <= 0) return 0;
  bool table = in_table(m);
  out->address = unescape(m, address, table);
  out->title = AZA_STR("");
  i += (size_t)length;
  size_t before = i;
  if (!definition_space(m, &i, &lines)) return before - from;
  if (before == s.length) lines++;
  if (i == before && !lines) return 0;
  if (lines > 1) return before - from;
  size_t t = definition_title(m, i, &title);
  if (t && blank_line(s, i + t) >= 0) {
    out->title = unescape(m, title, table);
    return i + t - from;
  }
  return lines ? before - from : 0;
}

static AzaStr folded(Md *m, AzaStr s) {
  AzaBuf buf = {0};
  add_folded(&buf, s);
  return done(m, &buf);
}

static const Definition *defined(Md *m, AzaStr name) {
  if (!m->definitions.count) return NULL;
  name = folded(m, name);
  for (size_t i = 0; i < m->definitions.count; i++) if (aza_same(m->definitions.items[i].label, name)) return &m->definitions.items[i];
  return NULL;
}

// ---- first: blocks

static void pop(Md *m, size_t at) {
  uint32_t i = back(m);
  AT(i).end = at;
  if (AT(i).kind != LIST || !(AT(i).flags & IS_TIGHT)) return;
  for (uint32_t item = AT(i).child; item; item = AT(item).next)
    for (uint32_t n = AT(item).child; n; n = AT(n).next) if (AT(n).kind == PARAGRAPH) AT(n).kind = TIGHT;
  m->begin_item = 0;
}

static void end_empty_item(Md *m) {
  if (m->begin_item && m->blank && AT(up(m)).kind == ITEM) pop(m, m->begin_item - 1);
  m->begin_item = 0;
}

static void end_list(Md *m, size_t at) {
  end_empty_item(m);
  if (AT(up(m)).kind == LIST) pop(m, at);
  if (!m->blank) return;
  uint32_t above = m->spine.count >= 2 ? m->spine.items[m->spine.count - 2] : 0;
  if (AT(above).kind == LIST) AT(above).flags &= (uint8_t)~IS_TIGHT;
  m->blank = false;
}

static void go_on_with_list(Md *m, size_t start, uint8_t c, uint64_t number) {
  end_empty_item(m);
  uint32_t i = up(m);
  if (i) {
    if (AT(i).kind == LIST && AT(i).c == c) {
      if (m->blank) AT(i).flags &= (uint8_t)~IS_TIGHT, m->blank = false;
      return;
    }
    end_list(m, start);
  }
  append(m, (Node){.kind = LIST, .start = start, .flags = IS_TIGHT, .c = c, .n = number});
  down(m);
  m->blank = false;
}

static bool can_open(Md *m, size_t start, size_t at, size_t count, bool table) {
  AzaStr s = m->text;
  if (at + count >= s.length) return false;
  uint32_t next = first_char(aza_from(s, at + count));
  if (aza_is_space(next)) return false;
  if (at == start) return true;
  if (table) {
    if (s.at[at - 1] == '|' && !(at - 1 > start && s.at[at - 2] == '\\')) return true;
    if (next == '|') return false;
  }
  char c = s.at[at];
  if (c == '*' && !is_punctuation(next)) return true;
  if (c == '~' && count > 1) return true;
  uint32_t before = last_char(part(s, start, at));
  if (c == '~' && before == '~' && !is_punctuation(next)) return true;
  return aza_is_space(before) || is_punctuation(before);
}

static bool can_close(Md *m, size_t start, size_t at, size_t count, bool table) {
  AzaStr s = m->text;
  if (at == start) return false;
  uint32_t before = last_char(part(s, start, at));
  if (aza_is_space(before)) return false;
  if (at + count >= s.length) return true;
  uint32_t next = first_char(aza_from(s, at + count));
  if (table) {
    if (s.at[at - 1] == '|' && !(at - 1 > start && s.at[at - 2] == '\\')) return false;
    if (next == '|') return true;
  }
  char c = s.at[at];
  if ((c == '*' || (c == '~' && count > 1)) && !is_punctuation(before)) return true;
  if (c == '~' && before == '~') return true;
  return aza_is_space(next) || is_punctuation(next);
}

typedef enum { MAY_BE_TABLE, IN_CELL, NO_TABLE } Mode;

// The line from `start`, or in a cell what's before its |: where it ended. `ended` is the break it ended with (or the table it turned out to
// be), nothing (ROOT) at the end of a cell or of everything.
static size_t parse_line(Md *m, size_t start, Mode mode, Node *ended) {
  AzaStr s = m->text;
  size_t pipes = 0, last_pipe = start, begin = start, i = start;
  bool escaped = false;
  *ended = (Node){0};
#define SO_FAR() (append_text(m, begin, i, escaped), escaped = false)
  for (; i < s.length; i++) {
    char c = s.at[i];
    switch (c) {
      case '\n': case '\r': {
        if (mode == IN_CELL) goto end;
        size_t after = i + (size_t)eol(s, i), slashes = 0;
        while (slashes < i && s.at[i - 1 - slashes] == '\\') slashes++;
        if (slashes % 2 == 1 && after < s.length) {
          append_text(m, begin, i - 1, escaped);
          *ended = (Node){.kind = HARD_BREAK, .start = i - 1, .end = after, .a = true};
          return after;
        }
        if (mode == MAY_BE_TABLE && pipes) {
          Line l = line_at(s, after);
          AzaStr columns;
          if (containers(m, &l, false) == m->spine.count) {
            size_t n = table_line(m, s, after + l.at, &columns);
            if (n && columns.length == header_columns(s, pipes, start, last_pipe)) {
              *ended = (Node){.kind = TABLE, .start = i, .end = after + l.at + n, .s = columns};
              return after + l.at + n;
            }
          }
        }
        size_t trailing = gap_before(s, 0, i);
        append_text(m, begin, i - trailing, escaped);
        *ended = (Node){.kind = trailing >= 2 ? HARD_BREAK : SOFT_BREAK, .start = trailing >= 2 ? i - trailing : i, .end = after};
        return after;
      }
      case '\\':
        if (i + 1 >= s.length || !is_punct(byte(s, i + 1))) break;
        append_text(m, begin, i, escaped);
        if (s.at[i + 1] == '`') {
          size_t n = run_of(s, i + 1, '`');
          append(m, (Node){.kind = MAYBE_CODE, .start = i + 1, .end = i + 1 + n, .n = n, .a = true});
          begin = i + 1 + n, escaped = false, i += n;
        } else if (s.at[i + 1] == '|' && mode == IN_CELL) begin = i + 1, escaped = false, i++;
        else if (mode == IN_CELL && s.at[i + 1] == '\\' && is(s, i + 2, '|')) begin = i + 2, escaped = true, i += 2;
        else begin = i + 1, escaped = true, i++;
        break;
      case '*': case '_': case '~': {
        size_t n = run_of(s, i, c);
        bool opens = can_open(m, start, i, n, mode == IN_CELL), closes = can_close(m, start, i, n, mode == IN_CELL);
        if ((opens || closes) && (c != '~' || n <= 2)) {
          SO_FAR();
          for (size_t k = 0; k < n; k++) append(m, (Node){.kind = MAYBE_EMPHASIS, .start = i + k, .end = i + k + 1, .n = n - k, .a = opens, .b = closes});
          begin = i + n;
        }
        i += n - 1;
        break;
      }
      case '`': {
        SO_FAR();
        size_t n = run_of(s, i, '`');
        append(m, (Node){.kind = MAYBE_CODE, .start = i, .end = i + n, .n = n});
        begin = i + n, i += n - 1;
        break;
      }
      case '<':
        if (is(s, i + 1, '\\')) break;
        SO_FAR();
        append(m, (Node){.kind = MAYBE_HTML, .start = i, .end = i + 1});
        begin = i + 1;
        break;
      case '!':
        if (!is(s, i + 1, '[')) break;
        SO_FAR();
        append(m, (Node){.kind = MAYBE_IMAGE, .start = i, .end = i + 2});
        begin = i + 2, i++;
        break;
      case '[': case ']':
        SO_FAR();
        append(m, (Node){.kind = c == '[' ? MAYBE_OPEN : MAYBE_CLOSE, .start = i, .end = i + 1, .a = true});
        begin = i + 1;
        break;
      case '&': {
        AzaStr is;
        size_t n = entity(m, s, i, &is);
        if (!n) break;
        SO_FAR();
        append(m, (Node){.kind = MADE_TEXT, .start = i, .end = i + n, .s = is});
        begin = i + n, i += n - 1;
        break;
      }
      case '|':
        if (i && s.at[i - 1] == '\\') break;
        if (mode == IN_CELL) goto end;
        last_pipe = i, pipes++;
        break;
      default: break;
    }
  }
#undef SO_FAR
end:
  if (i > s.length) i = s.length;
  append_text(m, begin, i - gap_before(s, begin < i ? begin : i, i), escaped);
  return i;
}

static bool table_row(Md *m, size_t *at, size_t columns, size_t *made, bool head) {
  AzaStr s = m->text;
  size_t i = *at, cells = 0;
  uint32_t before = m->cur, last = 0, row = append(m, (Node){.kind = head ? TABLE_HEAD : TABLE_ROW, .start = i});
  (void)row;
  down(m);
  for (;;) {
    if (is(s, i, '|')) i++;
    size_t start = i;
    i += gap(s, i);
    int e = eol(s, i);
    if (e >= 0) { i += (size_t)e; break; }
    uint32_t cell = append(m, (Node){.kind = TABLE_CELL, .start = start, .end = i});
    down(m);
    Node none;
    i = parse_line(m, i, IN_CELL, &none);
    AT(cell).end = i;
    back(m);
    if (++cells == columns) last = cell;
  }
  if (before && !cells) {
    pop(m, i);
    AT(before).next = 0;
    return false;
  }
  for (size_t k = cells; k < columns; k++) {
    if ((*made)++ >= MOST_MADE_CELLS) return false;
    append(m, (Node){.kind = TABLE_CELL, .start = i, .end = i});
  }
  if (last) AT(last).next = 0;
  pop(m, i);
  *at = i;
  return true;
}

static bool table_rows(Md *m, size_t columns, size_t head, size_t *body) {
  size_t made = 0, i = head;
  if (!table_row(m, &i, columns, &made, true)) return false;
  i = *body;
  for (;;) {
    Line l = line_at(m->text, i);
    if (containers(m, &l, false) != m->spine.count) break;
    line_all(&l);
    size_t next = i + l.at;
    if (interrupts_but_tables(m, next, true) || !table_row(m, &next, columns, &made, false)) break;
    i = next;
  }
  pop(m, i);
  *body = i;
  return true;
}

static size_t paragraph(Md *m, size_t start, const Node *task) {
  AzaStr s = m->text;
  end_list(m, start);
  uint32_t node = append(m, (Node){.kind = PARAGRAPH, .start = start});
  down(m);
  if (task) append(m, *task);
  size_t i = start;
  for (;;) {
    Node ended;
    size_t next = parse_line(m, i, i == start ? MAY_BE_TABLE : NO_TABLE, &ended);
    if (ended.kind == TABLE) {
      AT(node).kind = TABLE, AT(node).s = ended.s, AT(node).child = 0;
      back(m);
      down(m);
      size_t end = next;
      if (table_rows(m, ended.s.length, i, &end)) return end;
    }
    i = next;
    Line l = line_at(s, i);
    bool current = containers(m, &l, false) == m->spine.count;
    bool slash = ended.kind == HARD_BREAK && ended.a;
    if (!line_spaces(&l, 4)) {
      size_t at = i + l.at;
      int level;
      size_t n = current ? setext(s, at, &level) : 0;
      if (n) {
        if (m->cur) AT(m->cur).end -= slash ? 0 : gap_before(s, AT(up(m)).start, AT(m->cur).end);
        AT(node).kind = HEADING, AT(node).n = (uint64_t)level;
        if (slash) append_text(m, ended.start, ended.start + 1, false);
        pop(m, at + n);
        return at + n;
      }
      if (interrupts(m, at, current)) {
        if (slash) append_text(m, ended.start, ended.start + 1, false);
        break;
      }
    }
    line_all(&l);
    if (line_done(&l)) {
      if (slash) append_text(m, ended.start, ended.start + 1, false);
      break;
    }
    i = next + l.at;
    if (ended.kind) append(m, ended);
  }
  pop(m, i);
  return i;
}

// A line of code, or of HTML: with its spaces, and without the \r before its \n.
static void append_line(Md *m, Kind kind, size_t spaces, size_t start, size_t end) {
  if (spaces) append(m, (Node){.kind = MADE_TEXT, .start = start, .end = start, .s = {"   ", spaces < 3 ? spaces : 3}});
  bool cr = end >= 2 && m->text.at[end - 2] == '\r';
  if (kind == TEXT) {
    append_text(m, start, cr ? end - 2 : end, false);
    if (cr) append_text(m, end - 1, end, false);
  } else {
    append(m, (Node){.kind = kind, .start = start, .end = cr ? end - 2 : end});
    if (cr) append(m, (Node){.kind = kind, .start = end - 1, .end = end});
  }
}

static size_t html_block(Md *m, size_t start, const char *close, size_t spaces, size_t indent) {
  AzaStr s = m->text;
  append(m, (Node){.kind = HTML_BLOCK, .start = start});
  down(m);
  size_t i = start, end;
  for (;;) {
    size_t from = i;
    i = next_line(s, i);
    append_line(m, HTML_LINE, spaces > indent ? spaces : indent, from, i);
    Line l = line_at(s, i);
    size_t n = containers(m, &l, false);
    end = i;
    if (n < m->spine.count || (close ? aza_find(part(s, from, i), aza_str(close)) >= 0 : line_done(&l))) break;
    end = i + l.at;
    if (end >= s.length || (!close && blank_line(s, end) >= 0)) break;
    i = end, spaces = l.spaces, indent = 0;
  }
  pop(m, end);
  return i;
}

static size_t indented(Md *m, size_t start, size_t spaces) {
  AzaStr s = m->text;
  append(m, (Node){.kind = INDENTED, .start = start});
  down(m);
  uint32_t last = 0;
  size_t last_end = 0, end = 0, i = start;
  m->blank = false;
  for (;;) {
    size_t from = i;
    i = next_line(s, i);
    append_line(m, TEXT, spaces, from, i);
    if (!m->blank) last = m->cur, last_end = end = i;
    Line l = line_at(s, i);
    if (containers(m, &l, false) < m->spine.count || !(line_spaces(&l, 4) || line_done(&l))) break;
    if (i + l.at >= s.length) break;
    i += l.at, spaces = l.spaces;
    m->blank = blank_line(s, i) >= 0;
  }
  if (last) AT(last).next = 0, AT(last).end = last_end;
  pop(m, end);
  return i;
}

static size_t fenced(Md *m, size_t start, size_t indent, size_t count) {
  AzaStr s = m->text;
  size_t info = start + count;
  info += gap(s, info);
  size_t i = next_line(s, info), info_end = i;
  while (info_end > info && is_space(byte(s, info_end - 1))) info_end--;
  append(m, (Node){.kind = FENCED, .start = start, .s = unescape(m, part(s, info, info_end), in_table(m))});
  down(m);
  for (;;) {
    Line l = line_at(s, i);
    if (containers(m, &l, false) < m->spine.count) { pop(m, i); return i; }
    line_spaces(&l, indent);
    Line close = l;
    if (!line_spaces(&close, 4 - indent)) {
      ptrdiff_t n = fence_end(s, i + close.at, s.at[start], count);
      if (n >= 0) {
        i += close.at + (size_t)n;
        pop(m, i);
        n = blank_line(s, i);
        return i + (n > 0 ? (size_t)n : 0);
      }
    }
    i += l.at;
    size_t next = next_line(s, i);
    append_line(m, TEXT, l.spaces, i, next);
    i = next;
  }
}

static size_t heading(Md *m, size_t start, int level) {
  AzaStr s = m->text;
  uint32_t node = append(m, (Node){.kind = HEADING, .start = start, .n = (uint64_t)level});
  size_t i = start + (size_t)level;
  int e = eol(s, i);
  if (e >= 0) return AT(node).end = i + (size_t)e;
  i += gap(s, i);
  size_t from = i;
  down(m);
  Node ended;
  i = parse_line(m, i, NO_TABLE, &ended);
  if (ended.kind == HARD_BREAK && ended.a) append_text(m, ended.start, ended.end, false);
  AT(node).end = i;
  bool empty = false;
  if (m->cur) {
    size_t limit = i - from;
    while (limit && strchr("\n\r ", s.at[from + limit - 1]) && s.at[from + limit - 1]) limit--;
    size_t closer = limit;
    while (closer && s.at[from + closer - 1] == '#') closer--;
    if (!closer) limit = 0;
    else {
      size_t spaces = 0;
      while (spaces < closer && s.at[from + closer - 1 - spaces] == ' ') spaces++;
      if (spaces) limit = closer - spaces;
    }
    AT(m->cur).end = limit + from;
    empty = !limit;
  }
  back(m);
  if (empty) m->nodes.count--, AT(node).child = 0;
  return i;
}

static size_t block(Md *m, size_t start) {
  AzaStr s = m->text;
  Line l = line_at(s, start);
  size_t n = containers(m, &l, true), depth = m->spine.count;
  for (; n < depth; n++) pop(m, start);
  for (;;) {
    Line save = l;
    size_t outer = line_upto(&l, 4), at = start + l.at, inside;
    if (outer >= 4) { l = save; break; }
    uint8_t mark;
    uint64_t number;
    if (line_marker(&l, outer, &mark, &number, &inside)) {
      size_t after = start + l.at;
      go_on_with_list(m, at - outer, mark, number);
      append(m, (Node){.kind = ITEM, .start = at - outer, .end = after, .n = inside});
      down(m);
      ptrdiff_t blank = blank_line(s, after);
      if (blank >= 0) { m->begin_item = after + (size_t)blank + 1; return after + (size_t)blank; }
      int task = line_task(&l);
      if (task >= 0) {
        Node item = {.kind = TASK, .start = after, .end = start + l.at, .a = task};
        blank = blank_line(s, item.end);
        if (blank < 0) { line_all(&l); return paragraph(m, start + l.at, &item); }
        append(m, item);
        m->begin_item = item.end + (size_t)blank + 1;
        return item.end + (size_t)blank;
      }
    } else if (line_quote(&l)) {
      int alert = line_alert(&l);
      end_list(m, start);
      append(m, (Node){.kind = QUOTE, .start = at, .n = (uint64_t)alert});
      down(m);
      if (alert) {
        size_t next = start + l.at;
        Line lazy = line_at(s, next);
        bool current = containers(m, &lazy, false) == m->spine.count;
        if (!line_spaces(&lazy, 4) && interrupts(m, next + lazy.at, current)) return next;
        l = lazy;
        line_all(&l);
        start = next;
        break;
      }
    } else { l = save; break; }
  }

  size_t i = start + l.at;
  ptrdiff_t blank = blank_line(s, i);
  if (blank >= 0) {
    uint32_t in = up(m);
    if (AT(in).kind != QUOTE) m->blank = true;
    if (AT(in).kind == ITEM && m->begin_item) AT(in).n = 0;
    return i + (size_t)blank;
  }
  size_t spaces = l.spaces, indent = line_upto(&l, 4);
  i = start + l.at;
  if (indent == 4) { end_list(m, start); return indented(m, i, l.spaces); }
  if (s.at[i] == '<') {
    const char *close = html_end(s, i + 1);
    if (close || block_tag(s, i + 1) || message_html_tag(s, i)) { end_list(m, start); return html_block(m, i, close, spaces, indent); }
  }
  ptrdiff_t ruled = rule(s, i, NULL);
  if (ruled >= 0) {
    end_list(m, start);
    append(m, (Node){.kind = RULE, .start = i, .end = i + (size_t)ruled});
    return i + (size_t)ruled;
  }
  int level = atx(s, i);
  if (level) { end_list(m, start); return heading(m, i, level); }
  size_t count = fence(s, i);
  if (count) { end_list(m, start); return fenced(m, i, indent, count); }
  Definition d;
  while ((n = definition(m, start + l.at, &d))) {
    d.label = folded(m, d.label);
    bool known = false;
    for (size_t k = 0; k < m->definitions.count && !known; k++) known = aza_same(m->definitions.items[k].label, d.label);
    if (!known) AZA_PUSH(&m->definitions, d);
    i = start + l.at + n;
    blank = blank_line(s, i);
    if (blank < 0) { end_list(m, start); return i; }
    i += (size_t)blank;
    Line next = line_at(s, i);
    bool current = containers(m, &next, false) == m->spine.count;
    if ((!line_spaces(&next, 4) && interrupts(m, i + next.at, current)) || blank_line(s, i + next.at) >= 0) { end_list(m, start); return i; }
    line_all(&next);
    l = next, start = i;
  }
  return paragraph(m, start + l.at, NULL);
}

// ---- then: what's in a line

// A tag from its <: where it ends, 0 when it isn't one. In a block of its own (`m` NULL) it's on one line; elsewhere what each new line starts
// with isn't part of it, and `made` is the tag without that.
static bool tag_space(Md *m, AzaStr s, size_t *at, AzaBuf *made, size_t *mark) {
  size_t i = *at;
  while (i < s.length && is_space(byte(s, i))) {
    int e = eol(s, i);
    if (e < 0) { i++; continue; }
    if (!m) return false;
    i += (size_t)e;
    size_t skip = skip_prefix(m, s, i);
    if (skip && made) aza_add(made, part(s, *mark, i)), *mark = i + skip;
    i += skip;
  }
  *at = i;
  return true;
}

static size_t tag(Md *m, AzaStr s, size_t from, AzaBuf *made) {
  size_t mark = from, i = from + 1;
  bool closing = is(s, i, '/');
  i += closing;
  size_t name = i;
  while (i < s.length && is_letter(byte(s, i))) i++;
  if (i == name) return 0;
  while (i < s.length && (is_alnum(byte(s, i)) || s.at[i] == '-')) i++;
  while (!closing) {
    size_t before = i;
    for (;;) {
      i += gap(s, i);
      int e = eol(s, i);
      if (e < 0) break;
      if (!e || !m) return 0;
      i += (size_t)e;
      size_t skip = skip_prefix(m, s, i);
      if (skip) aza_add(made, part(s, mark, i)), mark = i += skip;
    }
    if (is(s, i, '/') || is(s, i, '>')) break;
    if (before == i || i >= s.length) return 0;
    uint8_t c = byte(s, i);
    if (!is_letter(c) && c != '_' && c != ':') return 0;
    for (i++; i < s.length && (is_alnum(byte(s, i)) || strchr("_.:-", s.at[i])) && s.at[i]; i++) {}
    size_t after = i, look = i;
    if (!tag_space(m, s, &look, NULL, NULL)) return 0;
    if (!is(s, look, '=')) { i = after; continue; }
    if (!tag_space(m, s, &i, made, &mark)) return 0;
    i++;
    if (!tag_space(m, s, &i, made, &mark) || i >= s.length) return 0;
    char quote = s.at[i];
    if (quote == '"' || quote == '\'') {
      bool closed = false;
      for (i++; i < s.length && !closed;) {
        if (s.at[i] == quote) { closed = true; i++; break; }
        int e = eol(s, i);
        if (e < 0) { i++; continue; }
        if (!m) return 0;
        i += (size_t)e;
        size_t skip = skip_prefix(m, s, i);
        if (skip) aza_add(made, part(s, mark, i)), mark = i + skip;
        i += skip;
      }
      if (!closed) return 0;
    } else {
      size_t start = i;
      while (i < s.length && !(strchr("'\" =><`\n\r", s.at[i]) && s.at[i])) i++;
      if (i == start && strchr(" =><`\n\r", quote) && quote) return 0;
    }
  }
  i += gap(s, i);
  if (!closing && is(s, i, '/')) i++;
  if (!is(s, i, '>')) return 0;
  i++;
  if (made && made->length) aza_add(made, part(s, mark, i));
  return i;
}

bool message_html_tag(AzaStr s, size_t at) {
  size_t end = tag(NULL, s, at, NULL);
  return end && blank_line(s, end) >= 0;
}

static size_t find_byte(AzaStr s, size_t from, char c) {
  const char *at = from < s.length ? memchr(s.at + from, c, s.length - from) : NULL;
  return at ? (size_t)(at - s.at) : SIZE_MAX;
}

static size_t inline_html(Md *m, AzaStr s, size_t at, AzaBuf *made) {  // from just after the <
  if (is(s, at, '?')) {
    size_t i = at + 1;
    if (i <= m->no_processing) return 0;
    for (size_t f; (f = find_byte(s, i, '?')) != SIZE_MAX;) {
      i = f + 1;
      if (is(s, i, '>')) return i + 1;
    }
    m->no_processing = i;
    return 0;
  }
  if (!is(s, at, '!')) return at < s.length ? tag(m, s, at - 1, made) : 0;
  size_t i = at + 1;
  if (i >= s.length) return 0;
  uint8_t c = byte(s, i++);
  if (c == '-' && i > m->no_comment) {
    if (!is(s, i, '-')) return 0;
    i--;
    for (size_t f; (f = find_byte(s, i, '-')) != SIZE_MAX;) {
      m->no_comment = i = f + 1;
      if (is(s, i, '-') && is(s, i + 1, '>')) return i + 2;
    }
  } else if (c == '[' && aza_starts(aza_from(s, i), AZA_STR("CDATA[")) && i > m->no_cdata) {
    i = find_byte(s, i + 6, ']');
    if (i == SIZE_MAX) i = s.length;
    size_t n = run_of(s, i, ']');
    i += n;
    if (n && is(s, i, '>')) return i + 1;
    m->no_cdata = i;
  } else if (is_letter(c) && i > m->no_declaration) {
    i = find_byte(s, i, '>');
    if (i != SIZE_MAX) return i + 1;
    m->no_declaration = s.length;
  }
  return 0;
}

static size_t autolink(AzaStr s, size_t from, AzaStr *address, bool *email) {  // from just after the <
  size_t i = from;
  if (i < s.length && is_letter(byte(s, i))) {
    for (i++; i < s.length;) {
      uint8_t c = byte(s, i++);
      if (c == ':') break;
      if (!is_alnum(c) && c != '.' && c != '-' && c != '+') { i = 0; break; }
    }
    if (i && i - from >= 3 && i - from <= 33)
      for (; i < s.length && byte(s, i) > ' ' && s.at[i] != '<'; i++)
        if (s.at[i] == '>') { *address = part(s, from, i), *email = false; return i + 1; }
  }
  for (i = from; i < s.length;) {
    uint8_t c = byte(s, i++);
    if (c == '@' && i - from > 1) break;
    if (!is_alnum(c) && !(c && strchr(".!#$%&'*+/=?^_`{|}~-", c))) return 0;
  }
  for (;;) {
    size_t start = i;
    for (; i < s.length && (is_alnum(byte(s, i)) || s.at[i] == '-'); i++) if (s.at[i] == '-' && i == start) return 0;
    if (i == start || i - start > 63 || s.at[i - 1] == '-') return 0;
    if (!is(s, i, '.')) break;
    i++;
  }
  if (!is(s, i, '>')) return 0;
  *address = part(s, from, i), *email = true;
  return i + 1;
}

static uint32_t past(Md *m, uint32_t node, size_t at) {
  while (node && AT(node).end <= at) node = AT(node).next;
  return node;
}

static void from_here(Md *m, uint32_t node, size_t at) {
  if (node && AT(node).start < at) AT(node).start = at;
}

static void separator(Md *m, AzaStr s, size_t *i) {
  *i += gap(s, *i);
  int e = eol(s, *i);
  if (e >= 0) *i += (size_t)e, *i += skip_prefix(m, s, *i);
  *i += gap(s, *i);
}

static size_t link_title(Md *m, AzaStr s, size_t from, uint32_t node, AzaStr *out) {
  if (!is(s, from, '\'') && !is(s, from, '"') && !is(s, from, '(')) return 0;
  char open = s.at[from], close = open == '(' ? ')' : open;
  bool table = in_table(m);
  AzaBuf buf = {0};
  size_t i = from + 1, mark = i, n;
  AzaStr c;
  while (i < s.length) {
    if (s.at[i] == close) {
      aza_add(&buf, part(s, mark, i));
      *out = done(m, &buf);
      return i + 1 - from;
    }
    if (s.at[i] == open) break;
    if (s.at[i] == '\n' || s.at[i] == '\r') {
      uint32_t next = past(m, node, i + 1);
      if (next && AT(next).start > i) {
        aza_add(&buf, part(s, mark, i)), aza_add_byte(&buf, '\n');
        mark = i = AT(next).start;
        continue;
      }
    }
    if (s.at[i] == '&' && (n = entity(m, s, i, &c))) {
      aza_add(&buf, part(s, mark, i)), aza_add(&buf, c);
      mark = i += n;
      continue;
    }
    if (table && s.at[i] == '\\' && is(s, i + 1, '\\') && is(s, i + 2, '|')) aza_add(&buf, part(s, mark, i)), mark = i += 2;
    if (s.at[i] == '\\' && i + 1 < s.length && is_punct(byte(s, i + 1))) aza_add(&buf, part(s, mark, i)), mark = ++i;
    i++;
  }
  aza_free(&buf);
  return 0;
}

static size_t inline_link(Md *m, AzaStr s, size_t at, uint32_t node, AzaStr *address, AzaStr *title) {
  if (!is(s, at, '(')) return 0;
  size_t i = at + 1;
  separator(m, s, &i);
  ptrdiff_t n = destination(s, i, address);
  if (n < 0) return 0;
  *address = unescape(m, *address, in_table(m));
  i += (size_t)n;
  separator(m, s, &i);
  *title = AZA_STR("");
  size_t t = link_title(m, s, i, node, title);
  if (t) i += t, separator(m, s, &i);
  return is(s, i, ')') ? i + 1 : 0;
}

static void code_span(Md *m, uint32_t open, uint32_t close, bool slash) {
  AzaStr s = part(m->text, AT(open).end, AT(close).start);
  AzaBuf buf = {0};
  bool table = in_table(m), made = false;
  size_t start = 0, i = 0;
  while (i < s.length) {
    if (s.at[i] == '\r' || s.at[i] == '\n') {
      made = true;
      aza_add(&buf, part(s, start, i)), aza_add_byte(&buf, ' ');
      i++;
      start = i += skip_prefix(m, s, i);
    } else if (table && s.at[i] == '\\' && is(s, i + 1, '|')) {
      made = true;
      aza_add(&buf, part(s, start, i)), aza_add_byte(&buf, '|');
      start = i += 2;
    } else i++;
  }
  if (made) aza_add(&buf, part(s, start, s.length)), s = aza_put_str(m->arena, aza_all(&buf));
  aza_free(&buf);
  if (s.length && s.at[0] == ' ' && s.at[s.length - 1] == ' ' && run_of(s, 0, ' ') < s.length) s = part(s, 1, s.length - 1);
  if (slash) {
    AT(open).kind = TEXT, AT(open).a = true, AT(open).end = AT(open).start + 1, AT(open).next = close;
    AT(close).kind = CODE, AT(close).s = s, AT(close).start = AT(open).start + 1;
  } else AT(open).kind = CODE, AT(open).s = s, AT(open).end = AT(close).end, AT(open).next = AT(close).next;
}

static void keep_ticks(Md *m, size_t count, uint32_t node) {
  if (!m->tick_seen) { m->tick_seen = true; return; }
  if (!m->tick.count) AZA_PUSH(&m->tick, (Tick){0});
  AZA_PUSH(&m->tick, ((Tick){.node = node}));
  uint32_t at = (uint32_t)m->tick.count - 1;
  for (size_t i = 0; i < m->ticks.count; i++) if (m->ticks.items[i].count == count) {
    Ticks *t = &m->ticks.items[i];
    if (t->first) m->tick.items[t->last].next = at;
    else t->first = at;
    t->last = at;
    return;
  }
  AZA_PUSH(&m->ticks, ((Ticks){count, at, at}));
}
static uint32_t find_ticks(Md *m, uint32_t after, size_t count) {
  for (size_t i = 0; i < m->ticks.count; i++) if (m->ticks.items[i].count == count)
    for (Ticks *t = &m->ticks.items[i]; t->first;) {
      Tick one = m->tick.items[t->first];
      t->first = one.next;
      if (one.node > after) return one.node;
    }
  return 0;
}
static void forget_ticks(Md *m) { m->ticks.count = m->tick.count = 0, m->tick_seen = false; }

static void maybe_code(Md *m, uint32_t cur) {
  size_t count = AT(cur).n;
  bool slash = AT(cur).a;
  uint32_t close = 0;
  if (slash) count--;
  if (count && m->ticks.count) close = find_ticks(m, cur, count);
  else if (count) for (uint32_t i = AT(cur).next; i; i = AT(i).next) if (AT(i).kind == MAYBE_CODE) {
    if (AT(i).n == count) { close = i; forget_ticks(m); break; }
    keep_ticks(m, AT(i).n, i);
  }
  if (close) code_span(m, cur, close, slash);
  else AT(cur).kind = TEXT, AT(cur).a = false;
}

static void no_more_links(Md *m) {  // a link holds no other
  for (; m->disabled < m->brackets.count; m->disabled++) if (m->brackets.items[m->disabled].kind == A_LINK) m->brackets.items[m->disabled].kind = NO_LINK;
}

static uint32_t become_link(Md *m, Bracket open, AzaStr address, AzaStr title, uint32_t next, size_t end) {
  Node *n = &AT(open.node);
  n->kind = open.kind == AN_IMAGE ? IMAGE : LINK, n->a = false, n->s = address, n->title = title, n->next = next, n->end = end;
  if (open.kind == A_LINK) no_more_links(m);
  return open.node;
}

// The ] at `cur`: the node it's part of from now on.
static uint32_t close_bracket(Md *m, AzaStr s, uint32_t cur, uint32_t prev) {
  bool could = AT(cur).a;
  AT(cur).kind = TEXT, AT(cur).a = false;
  if (!m->brackets.count) return cur;
  Bracket open = m->brackets.items[--m->brackets.count];
  if (m->disabled > m->brackets.count) m->disabled = m->brackets.count;
  if (open.kind == NO_LINK || (open.kind == A_LINK && AT(up(m)).kind == LINK)) return cur;
  uint32_t next = AT(cur).next, after = next;
  AzaStr address, title, name;
  size_t end = inline_link(m, s, AT(cur).end, next, &address, &title);
  if (end) {
    after = past(m, next, end);
    if (prev) AT(prev).next = 0;
    AT(open.node).child = AT(open.node).next;
    become_link(m, open, address, title, after, end);
    from_here(m, after, end);
    return open.node;
  }
  size_t n = 0;
  if (next && is(s, AT(next).start, '[') && is(s, AT(next).start + 1, ']')) {
    if (!could) return cur;
    after = AT(next).next ? AT(AT(next).next).next : 0;
  } else if (next && is(s, AT(next).start, '[') && (n = label(m, s, AT(next).start + 1, IN_LINE, &name))) {
    end = AT(next).start + 1 + n;
    uint32_t close = past(m, next, end - 1);
    if (!close) return cur;
    AT(close).kind = MAYBE_CLOSE, AT(close).a = false;
    after = AT(close).next;
  } else if (!could) return cur;
  if (!n) {
    size_t start = AT(open.node).end - 1;
    end = AT(cur).end;
    n = label(m, part(m->text, 0, end), start + 1, IN_LINE, &name);
    if (!n || start + 1 + n != end) return cur;
  }
  const Definition *d = m->linked ? defined(m, name) : NULL;
  if (!d) return cur;
  size_t used = d->address.length + d->title.length;
  m->linked -= used < m->linked ? used : m->linked;
  uint32_t inside = AT(open.node).next;
  if (inside != cur) {
    AT(open.node).child = inside;
    if (prev) AT(prev).next = 0;
  }
  return become_link(m, open, d->address, d->title, after, end);
}

static void links_and_code(Md *m) {
  AzaStr s = part(m->text, 0, AT(up(m)).end);
  uint32_t prev = 0;
  for (uint32_t cur = m->cur; cur; prev = cur, cur = AT(cur).next) switch (AT(cur).kind) {
    case MAYBE_HTML: {
      uint32_t next = AT(cur).next, after;
      AzaStr address;
      bool email;
      size_t end = next ? autolink(s, AT(next).start, &address, &email) : 0;
      if (end) {
        after = past(m, next, end);
        uint32_t text = make(m, (Node){.kind = TEXT, .start = AT(cur).start + 1, .end = end - 1});
        AT(cur).kind = LINK, AT(cur).a = email, AT(cur).s = address, AT(cur).title = AZA_STR(""), AT(cur).child = text;
      } else {
        AzaBuf made = {0};
        end = next ? inline_html(m, s, AT(next).start, &made) : 0;
        if (!end) { aza_free(&made); AT(cur).kind = TEXT, AT(cur).a = false; break; }
        after = past(m, next, end);
        AT(cur).kind = SOME_HTML;
        AT(cur).s = made.length ? aza_put_str(m->arena, aza_all(&made)) : AZA_NONE;
        aza_free(&made);
      }
      AT(cur).end = end, AT(cur).next = after;
      from_here(m, after, end);
      break;
    }
    case MAYBE_CODE: maybe_code(m, cur); break;
    case MAYBE_OPEN: case MAYBE_IMAGE:
      AZA_PUSH(&m->brackets, ((Bracket){cur, AT(cur).kind == MAYBE_IMAGE ? AN_IMAGE : A_LINK}));
      AT(cur).kind = TEXT, AT(cur).a = false;
      break;
    case MAYBE_CLOSE: cur = close_bracket(m, s, cur, prev); break;
    default: break;
  }
  m->brackets.count = m->disabled = 0;
  forget_ticks(m);
}

// Below which nothing on the stack can be closed by such a run.
enum { UNDER_ONE_WAY, STAR_ONE_WAY, STAR, TILDE = 5, UNDER };

static bool find_open(Md *m, uint8_t c, size_t run, bool both, Open *out) {
  size_t *b = m->bounds, count = m->open.count, base = c == '_' ? UNDER + run % 3 : c == '*' ? STAR + run % 3 : TILDE;
  size_t one = c == '_' ? UNDER_ONE_WAY : STAR_ONE_WAY, low = b[base];
  if (c != '~' && !both && b[one] < low) low = b[one];
  for (size_t i = count; i-- > low;) {
    Open o = m->open.items[i];
    if (o.c != c || (c == '~' && o.run != run)) continue;
    if (!((!both && !o.both) || (run + o.run) % 3 || run % 3 == 0)) continue;
    for (size_t k = i + 1; k < count; k++)
      for (size_t j = 0; j < m->open.items[k].count; j++) AT(m->open.items[k].start + j).kind = TEXT, AT(m->open.items[k].start + j).a = false;
    m->open.count = i;
    for (int k = 0; k < 9; k++) if (b[k] > i) b[k] = i;
    *out = o;
    return true;
  }
  b[base] = count;
  if (c != '~' && !both) b[one] = count;
  return false;
}

static void push_open(Md *m, Open o) {
  if (o.c == '~' && m->bounds[TILDE] > m->open.count) m->bounds[TILDE] = m->open.count;
  AZA_PUSH(&m->open, o);
}

static void emphasis(Md *m) {
  uint32_t prev = 0, cur = m->cur;
  while (cur) {
    if (AT(cur).kind != MAYBE_EMPHASIS) {
      if (AT(cur).kind == HARD_BREAK && AT(cur).a && !AT(cur).next) AT(cur).kind = MADE_TEXT, AT(cur).s = AZA_STR("\\");
      prev = cur, cur = AT(cur).next;
      continue;
    }
    size_t count = AT(cur).n, run = count;
    uint8_t c = byte(m->text, AT(cur).start);
    bool opens = AT(cur).a, closes = AT(cur).b, both = opens && closes;
    uint32_t at = cur;
    Open o;
    while (closes && count && find_open(m, c, run, both, &o)) {
      if (prev) AT(prev).next = 0;
      size_t matched = count < o.count ? count : o.count;
      uint32_t end = at - 1, start = o.start + (uint32_t)o.count, stop = start - (uint32_t)matched;
      while (start > stop) {
        uint32_t two = start > stop + 1 ? 2 : 1, root = start - two;
        end += two;
        AT(root).kind = c == '~' ? STRUCK : two == 2 ? STRONG : EMPHASIS;
        AT(root).end = AT(end).end, AT(root).child = start, AT(root).next = 0;
        start = root;
      }
      prev = stop;
      cur = AT(at + matched - 1).next;
      AT(prev).next = cur;
      if (o.count > matched) push_open(m, (Open){o.start, o.count - matched, o.run, o.c, o.both});
      count -= matched;
      if (count) at = cur;
    }
    if (!count) continue;
    if (opens) push_open(m, (Open){at, count, run, c, both});
    else for (size_t i = 0; i < count; i++) AT(at + i).kind = TEXT, AT(at + i).a = false;
    prev = at + (uint32_t)count - 1;
    cur = AT(prev).next;
  }
  for (size_t i = 0; i < m->open.count; i++)
    for (size_t j = 0; j < m->open.items[i].count; j++) AT(m->open.items[i].start + j).kind = TEXT, AT(m->open.items[i].start + j).a = false;
  m->open.count = 0;
  memset(m->bounds, 0, sizeof m->bounds);
}

// ---- and written out

static void add_escaped(AzaBuf *out, AzaStr s, bool attribute) {
  size_t mark = 0;
  for (size_t i = 0; i < s.length; i++) {
    const char *as = s.at[i] == '&' ? "&amp;" : s.at[i] == '<' ? "&lt;" : s.at[i] == '>' ? "&gt;"
      : !attribute ? NULL : s.at[i] == '"' ? "&quot;" : s.at[i] == '\'' ? "&#39;" : NULL;
    if (!as) continue;
    aza_add(out, part(s, mark, i)), aza_add_text(out, as);
    mark = i + 1;
  }
  aza_add(out, part(s, mark, s.length));
}

static void add_address(AzaBuf *out, AzaStr s) {
  for (size_t i = 0; i < s.length; i++) {
    uint8_t c = byte(s, i);
    if (c == '&') aza_add_text(out, "&amp;");
    else if (c == '\'') aza_add_text(out, "&#x27;");
    else if (is_alnum(c) || (c && strchr("!#$%()*+,-./:;=?@^_~", c))) aza_add_byte(out, c);
    else aza_add_format(out, "%%%02X", c);
  }
}

typedef struct {
  AzaBuf *out;
  bool line;             // at the start of one
  bool body;             // of a table
  AzaStr columns;
  size_t cell;
  int links;             // in so many
  int alt;               // in an image's words, so deep; 0: not
  AzaStr title;          // that image's
} Writer;

static void put(Writer *w, const char *s) {
  aza_add_text(w->out, s);
  if (*s) w->line = s[strlen(s) - 1] == '\n';
}
static void put_block(Writer *w, const char *s) {
  if (!w->line) put(w, "\n");
  put(w, s);
}

static bool starts_with(AzaStr s, size_t i, const char *what) { return aza_starts(aza_from(s, i), aza_str(what)); }

// Where a bare address ends: at a space or a <, without what ends a sentence or a bracket it didn't open.
static size_t bare_end(AzaStr s, size_t from) {
  size_t i = from, opens = 0, closes = 0;
  while (i < s.length) {
    AzaStr rest = aza_from(s, i);
    uint32_t c = aza_take_char(&rest);
    if (aza_is_space(c) || c == '<') break;
    opens += c == '(', closes += c == ')';
    i = s.length - rest.length;
  }
  for (; i > from; i--) {
    char c = s.at[i - 1];
    if (!(c && strchr(".,:;!?\"'*_~", c)) && !(c == ')' && closes > opens)) break;
    closes -= c == ')';
  }
  return i;
}

static void put_text(Writer *w, AzaStr s) {
  if (w->alt) { add_escaped(w->out, s, true); w->line = aza_ends(s, AZA_STR("\n")); return; }
  size_t mark = 0;
  if (!w->links) for (size_t i = 0; i < s.length; i++) {
    if (s.at[i] != 'h' && s.at[i] != 'w') continue;
    bool www = starts_with(s, i, "www.");
    size_t scheme = www ? 4 : starts_with(s, i, "https://") ? 8 : starts_with(s, i, "http://") ? 7 : 0;
    if (!scheme) continue;
    if (i) {
      uint32_t before = last_char(part(s, 0, i));
      if (!aza_is_space(before) && !(before < 128 && before && strchr("(<*_~", (int)before))) continue;
    }
    size_t end = bare_end(s, i);
    // "www." alone loses its dot.
    if (www ? !(end > i + 4 && memchr(s.at + i + 4, '.', end - i - 4)) : end <= i + scheme) continue;
    AzaStr shown = part(s, i, end);
    add_escaped(w->out, part(s, mark, i), false);
    aza_add_text(w->out, www ? "<a href=\"http://" : "<a href=\"");
    add_address(w->out, shown);
    aza_add_text(w->out, "\">");
    add_escaped(w->out, shown, false);
    aza_add_text(w->out, "</a>");
    mark = end, i = end - 1;
  }
  add_escaped(w->out, part(s, mark, s.length), false);
  if (!mark || mark < s.length) w->line = aza_ends(s, AZA_STR("\n"));
  else w->line = false;
}

static bool write_start(Md *m, Writer *w, const Node *n) {  // false: nothing is in it
  AzaBuf *out = w->out;
  AzaStr own = part(m->text, n->start, n->end);
  char tag[8];
  switch (n->kind) {
    case TEXT: put_text(w, own); return false;
    case MADE_TEXT: put_text(w, n->s); return false;
    case CODE:
      if (w->alt) { put_text(w, n->s); return false; }
      aza_add_text(out, "<code>");
      add_escaped(out, n->s, false);
      put(w, "</code>");
      return false;
    case SOME_HTML: case HTML_LINE: {
      AzaStr s = n->s.at ? n->s : own;
      if (w->alt) { if (n->kind == SOME_HTML) put_text(w, s); return false; }
      aza_add(out, s);
      if (s.length) w->line = s.at[s.length - 1] == '\n';
      return false;
    }
    case SOFT_BREAK: case HARD_BREAK: put(w, w->alt ? " " : "<br />\n"); return false;
    case RULE: put_block(w, "<hr />\n"); return false;
    case TASK: put(w, w->alt ? n->a ? "[x]" : "[ ]" : n->a ? "<input disabled=\"\" type=\"checkbox\" checked=\"\"/>\n" : "<input disabled=\"\" type=\"checkbox\"/>\n"); return false;
    default: break;
  }
  if (n->kind == LINK) w->links++;
  if (w->alt) { w->alt++; return true; }
  switch (n->kind) {
    case PARAGRAPH: put_block(w, "<p>"); break;
    case HEADING: snprintf(tag, sizeof tag, "<h%d>", (int)n->n); put_block(w, tag); break;
    case TABLE: w->columns = n->s; put(w, "<table>"); break;
    case TABLE_HEAD: w->body = false, w->cell = 0; put(w, "<thead><tr>"); break;
    case TABLE_ROW: w->cell = 0; put(w, "<tr>"); break;
    case TABLE_CELL: {
      char side = w->cell < w->columns.length ? w->columns.at[w->cell] : 0;
      put(w, w->body ? "<td" : "<th");
      put(w, side == 'l' ? " style=\"text-align: left\">" : side == 'c' ? " style=\"text-align: center\">" : side == 'r' ? " style=\"text-align: right\">" : ">");
      break;
    }
    case QUOTE:
      put_block(w, "<blockquote");
      if (n->n) put(w, " class=\"markdown-alert-"), put(w, ALERTS[n->n]), put(w, "\"");
      put(w, ">\n");
      break;
    case FENCED: case INDENTED: {
      AzaStr rest = n->s, lang = n->kind == FENCED ? aza_split(&rest, AZA_STR(" ")) : AZA_NONE;
      put_block(w, "<pre><code");
      if (lang.length) put(w, " class=\"language-"), add_escaped(out, lang, true), put(w, "\"");
      put(w, ">");
      break;
    }
    case LIST:
      if (n->c != '.' && n->c != ')') put_block(w, "<ul>\n");
      else if (n->n == 1) put_block(w, "<ol>\n");
      else put_block(w, "<ol start=\""), aza_add_format(out, "%llu", (unsigned long long)n->n), put(w, "\">\n");
      break;
    case ITEM: put_block(w, "<li>"); break;
    case EMPHASIS: put(w, "<em>"); break;
    case STRONG: put(w, "<strong>"); break;
    case STRUCK: put(w, "<del>"); break;
    case LINK:
      put(w, n->a ? "<a href=\"mailto:" : "<a href=\"");
      add_address(out, n->s);
      if (n->title.length) put(w, "\" title=\""), add_escaped(out, n->title, true);
      put(w, "\">");
      break;
    case IMAGE:
      put(w, "<img src=\"");
      add_address(out, n->s);
      put(w, "\" alt=\"");
      w->title = n->title, w->alt = 1;
      break;
    default: break;
  }
  return true;
}

static void write_end(Writer *w, const Node *n) {
  if (n->kind == LINK) w->links--;
  if (w->alt) {
    if (--w->alt) return;
    if (w->title.length) put(w, "\" title=\""), add_escaped(w->out, w->title, true);
    put(w, "\" />");
    return;
  }
  char tag[8];
  switch (n->kind) {
    case PARAGRAPH: put(w, "</p>\n"); break;
    case HEADING: snprintf(tag, sizeof tag, "</h%d>\n", (int)n->n); put(w, tag); break;
    case TABLE: put(w, "</tbody></table>\n"); break;
    case TABLE_HEAD: put(w, "</tr></thead><tbody>\n"); w->body = true; break;
    case TABLE_ROW: put(w, "</tr>\n"); break;
    case TABLE_CELL: put(w, w->body ? "</td>" : "</th>"); w->cell++; break;
    case QUOTE: put(w, "</blockquote>\n"); break;
    case FENCED: case INDENTED: put(w, "</code></pre>\n"); break;
    case LIST: put(w, n->c == '.' || n->c == ')' ? "</ol>\n" : "</ul>\n"); break;
    case ITEM: put(w, "</li>\n"); break;
    case EMPHASIS: put(w, "</em>"); break;
    case STRONG: put(w, "</strong>"); break;
    case STRUCK: put(w, "</del>"); break;
    case LINK: put(w, "</a>"); break;
    default: break;
  }
}

void message_render(AzaBuf *out, AzaStr text) {
  AzaArena arena = {0};
  Md all = {.text = text, .arena = &arena, .linked = text.length > MOST_LINKED ? text.length : MOST_LINKED}, *m = &all;
  AZA_PUSH(&m->nodes, (Node){0});
  size_t i = 0;
  while (i < text.length) i = block(m, i);
  while (m->spine.count) pop(m, i);

  AzaBuf html = {0};
  Writer w = {.out = &html, .line = true};
  m->cur = m->nodes.count > 1;
  for (;;) {
    if (!m->cur) {
      if (!m->spine.count) break;
      uint32_t n = back(m);
      if (AT(n).kind != TIGHT) write_end(&w, &AT(n));
      m->cur = AT(n).next;
      continue;
    }
    if (AT(m->cur).kind == TIGHT) {
      down(m);
      if (!m->cur) break;
    }
    Kind k = AT(m->cur).kind;
    if (k >= MAYBE_EMPHASIS && k <= MAYBE_IMAGE) links_and_code(m), emphasis(m);
    Node n = AT(m->cur);
    if (write_start(m, &w, &n)) down(m);
    else m->cur = n.next;
  }

  // Every break in a line is <br>, as this app and others write it.
  AzaStr s = aza_all(&html);
  AzaBuf plain = {0};
  for (ptrdiff_t at; (at = aza_find(s, AZA_STR("<br />"))) >= 0;) {
    aza_add(&plain, aza_upto(s, (size_t)at)), aza_add_text(&plain, "<br>");
    s = aza_from(s, (size_t)at + 6);
    if (is(s, 0, '\n')) s = aza_from(s, 1);
  }
  aza_add(&plain, s);
  s = aza_trim(aza_all(&plain));
  if (s.length >= 7 && aza_starts(s, AZA_STR("<p>")) && aza_ends(s, AZA_STR("</p>"))) {
    AzaStr inner = part(s, 3, s.length - 4);
    if (aza_find(inner, AZA_STR("<p>")) < 0) s = inner;
  }
  aza_add(out, s);
  aza_free(&html), aza_free(&plain);
  free(m->nodes.items), free(m->spine.items), free(m->definitions.items), free(m->open.items);
  free(m->brackets.items), free(m->ticks.items), free(m->tick.items);
  aza_arena_free(&arena);
}
