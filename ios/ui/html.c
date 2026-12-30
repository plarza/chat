// A message's words: its Matrix HTML, or its plain text with the addresses in it found, as rich.h's runs.
//
// HTML comes from whoever writes to you, so nothing in it is believed. It is gone through once, from its first byte to its last: no recursion, nothing that is looked
// for twice, and what is open is counted, never kept in a tree. What isn't known is left out and its words stay; what isn't a tag at all is words too.
#include "app.h"
#include <stdio.h>
#include <stdlib.h>

enum {
  TEXT_ROOM = 2048, RUN_ROOM = 32,                            // most messages need no memory but this, on the stack
  DEEP = 8,                                                   // lists and quotes are set in no further than this
  SPANS = 64, LISTS = 32,                                     // what is nested deeper is counted and not told apart
  ADDRESS_MOST = 128,                                         // so much is shown of an address that is no link
  RUNS_MOST = 1 << 12,                                        // of a message that is cut: so many changes of style take as long as a great many letters
  EMOTES_MOST = 1 << 13,                                      // HTML longer than this is never only those
  LARGE_MOST = 12,                                            // so many custom emoji, alone, are shown large
};

// ---- bytes that grow, beginning on the stack
typedef struct { char *at; size_t n, room; char *own; } Bytes;
static void more(Bytes *b, size_t by) {
  if (by <= b->room - b->n) return;
  size_t room = b->room * 2;
  while (room - b->n < by) room *= 2;
  char *to = aza_grow(b->own, room);
  if (!b->own) memcpy(to, b->at, b->n);
  b->at = b->own = to;
  b->room = room;
}
static void add(Bytes *b, const char *s, size_t n) {
  if (!n) return;
  more(b, n);
  memcpy(b->at + b->n, s, n);
  b->n += n;
}

typedef struct { size_t text, link, picture; uint32_t how; uint8_t level; } Run;   // places in the two buffers; NOWHERE: none
#define NOWHERE SIZE_MAX
typedef struct {
  Bytes text, links, word;                                    // of the runs, each ended by a 0; where they go; and what is being read just now
  Run *runs, *own;
  int n, room;
  int kept;                                                   // so many runs, and so much of the last, end with words and not with empty lines
  size_t kept_text;
  bool any, fresh, space;                                     // there are words; none yet on this line; and a space is owed
  // ---- what is open
  int bold, slanted, code, struck, under, hidden, quote, skip, pre, head, column;
  int raised;                                                 // 1 up, -1 down
  bool item;                                                  // the next words begin one
  int number;                                                 // of it; 0: a dot
  struct { bool ordered; int n; } lists[LISTS];
  int list_n, span_n, cell;
  uint64_t spoilers;                                          // which of the spans
  size_t link;                                                // NOWHERE: none
  size_t shut, shut_from;                                     // an address that is no link: it is said behind its words, that began here
  bool person;
  size_t most;                                                // so many bytes of words, and no more; SIZE_MAX: all
  bool more;                                                  // there would have been
  bool always_slanted, led;                                   // somebody does something: "* mira waves", and only the "* mira " is there yet
  char text_first[TEXT_ROOM], links_first[TEXT_ROOM / 4], word_first[TEXT_ROOM / 4];
  Run runs_first[RUN_ROOM];
} Made;

static void made_start(Made *m) {
  memset(m, 0, offsetof(Made, text_first));
  m->text = (Bytes){.at = m->text_first, .room = sizeof m->text_first};
  m->links = (Bytes){.at = m->links_first, .room = sizeof m->links_first};
  m->word = (Bytes){.at = m->word_first, .room = sizeof m->word_first};
  m->runs = m->runs_first, m->room = RUN_ROOM;
  m->fresh = true;
  m->link = m->shut = NOWHERE;
  m->most = SIZE_MAX;
}
static void made_end(Made *m) { free(m->text.own), free(m->links.own), free(m->word.own), free(m->own); }

// Appends to the last run where nothing about it is another. Texts lie behind each other, so that is only taking back the 0 between them.
static void put(Made *m, const char *s, size_t n, uint32_t how, int level, size_t link, size_t picture) {
  Run *l = m->n ? m->runs + m->n - 1 : NULL;
  if (l && l->how == how && l->level == level && l->link == link && l->picture == NOWHERE && picture == NOWHERE && !(how & AZ_RUN_ITEM)) m->text.n--;
  else {
    if (m->n == m->room) {
      Run *to = aza_grow(m->own, aza_times((size_t)m->room * 2, sizeof(Run)));
      if (!m->own) memcpy(to, m->runs, (size_t)m->n * sizeof(Run));
      m->runs = m->own = to;
      m->room *= 2;
    }
    m->runs[m->n++] = (Run){m->text.n, link, picture, how, (uint8_t)level};
  }
  add(&m->text, s, n);
  add(&m->text, "", 1);
}
static size_t link_add(Made *m, const char *before, const char *s, size_t n) {
  size_t at = m->links.n;
  add(&m->links, before, strlen(before));
  add(&m->links, s, n);
  add(&m->links, "", 1);
  return at;
}

static uint32_t block(const Made *m, int *level) {
  *level = m->head ? m->head : m->quote < DEEP ? m->quote : DEEP;
  return (m->pre ? AZ_RUN_CODE | AZ_RUN_BLOCK : 0) | (m->quote ? AZ_RUN_QUOTE : 0) | (m->head ? AZ_RUN_HEAD : 0);
}
static uint32_t inlined(const Made *m) {
  return (m->bold ? AZ_RUN_BOLD : 0) | (m->slanted || m->always_slanted ? AZ_RUN_SLANTED : 0) | (m->code ? AZ_RUN_CODE : 0) | (m->struck ? AZ_RUN_STRUCK : 0) | (m->under ? AZ_RUN_UNDER : 0) |
         (m->hidden ? AZ_RUN_HIDDEN : 0);
}

// The line ends here. An empty one is only kept with `blank`, and those after the last words go again.
static void end_line(Made *m, bool blank) {
  m->space = false;
  m->column = 0;
  if (!m->any || (m->fresh && !blank)) return;
  int level;
  uint32_t how = block(m, &level);
  put(m, "\n", 1, how, level, NOWHERE, NOWHERE);
  m->fresh = true;
}

// Words, a picture or a link, where the line has come to: before them goes what was owed.
static void say_run(Made *m, const char *s, size_t n, uint32_t how, size_t link, size_t picture) {
  int level;
  how |= block(m, &level);
  if (m->pre) m->space = false;
  if (m->led && (m->item || how & (AZ_RUN_BLOCK | AZ_RUN_QUOTE | AZ_RUN_HEAD))) put(m, "\n", 1, 0, 0, NOWHERE, NOWHERE);
  m->led = false;
  if (m->fresh && m->item) {
    char mark[16] = "\u2022 ", *to = mark + sizeof mark - 2, *from = mark;
    int k = 4;
    if (m->number > 0) {
      to[0] = '.', to[1] = ' ', from = to;
      for (int v = m->number; v; v /= 10) *--from = (char)('0' + v % 10);
      k = (int)(to + 2 - from);
    }
    int deep = m->list_n < 1 ? 1 : m->list_n < DEEP ? m->list_n : DEEP;
    put(m, from, (size_t)k, AZ_RUN_ITEM | (m->quote ? AZ_RUN_QUOTE : 0), deep, NOWHERE, NOWHERE);
    m->item = false;
  } else if (m->space && !m->fresh) {                         // it goes where it isn't seen: not under a link, nor on the ground of code
    enum { SEEN = AZ_RUN_LINK | AZ_RUN_NAME | AZ_RUN_CODE | AZ_RUN_STRUCK | AZ_RUN_UNDER | AZ_RUN_HIDDEN };
    Run *l = m->runs + m->n - 1;
    if (l->picture == NOWHERE && !(l->how & SEEN)) put(m, " ", 1, l->how & ~(uint32_t)AZ_RUN_ITEM, l->level, NOWHERE, NOWHERE);
    else {                                                    // unless it is between two that are both so
      bool on = l->link == link && l->picture == NOWHERE && picture == NOWHERE;
      uint32_t both = on ? l->how & how & SEEN : l->how & how & AZ_RUN_HIDDEN;
      put(m, " ", 1, (how & ~(uint32_t)SEEN) | both, level, on ? link : NOWHERE, NOWHERE);
    }
  }
  m->space = false;
  put(m, s, n, how, level, link, picture);
  m->any = true, m->fresh = false;
  m->kept = m->n, m->kept_text = m->text.n;
}

// ---- where a link goes

static bool is_letter(char c) { return (uint8_t)((c | 32) - 'a') < 26; }
static bool is_digit(char c) { return (uint8_t)(c - '0') < 10; }
static bool is_blank(char c) { return c == ' ' || (c >= '\t' && c <= '\r'); }
static bool same_letters(const char *s, size_t n, const char *lower) {   // whatever their size; `lower` as long as n
  for (size_t i = 0; i < n; i++)
    if (!lower[i] || (is_letter(s[i]) ? s[i] | 32 : s[i]) != lower[i]) return false;
  return !lower[n];
}
static bool begins(const char *s, size_t n, const char *lower) {
  size_t k = strlen(lower);
  return n >= k && same_letters(s, k, lower);
}
static int hex_of(char c) { return is_digit(c) ? c - '0' : (uint8_t)((c | 32) - 'a') < 6 ? (c | 32) - 'a' + 10 : -1; }

// Whom an address names, if it's a person: matrix.to/#/@mira:aza.network. As many bytes as it put into `who`, or 0.
static size_t person(const char *s, size_t n, char who[256]) {
  size_t at = begins(s, n, "https://") ? 8 : begins(s, n, "http://") ? 7 : 0, k = 0;
  if (begins(s + at, n - at, "www.")) at += 4;
  if (!begins(s + at, n - at, "matrix.to/#/")) return 0;
  at += 12;
  for (; at < n && s[at] != '?' && s[at] != '/'; at++) {
    char c = s[at];
    if (c == '%' && at + 2 < n && hex_of(s[at + 1]) >= 0 && hex_of(s[at + 2]) >= 0) c = (char)(hex_of(s[at + 1]) << 4 | hex_of(s[at + 2])), at += 2;
    if (k == 255 || (uint8_t)c <= ' ' || c == 0x7f) return 0;
    who[k++] = c;
  }
  if (k < 4 || who[0] != '@' || !memchr(who, ':', k) || !aza_is_utf8((AzaStr){who, k})) return 0;
  who[k] = 0;
  return k;
}
// Only these are links; whatever else an address begins with stays words. As many bytes as what it begins with takes, or 0.
static size_t may_open(const char *s, size_t n) {
  size_t k = begins(s, n, "https://") ? 8 : begins(s, n, "http://") ? 7 : begins(s, n, "mailto:") ? 7 : begins(s, n, "tel:") ? 4 : 0;
  return k < n ? k : 0;
}

// ---- addresses in plain words

// By their first letter. Every country but those whose letters end a file's name: nobody who writes README.md, main.rs or a.py means Moldova, Serbia or Paraguay.
static const char *const countries[26] = {
    "cdefgilmoqrstuwxz", "abdefghijmnorstwyz", "adfghiklmnoruvwxyz", "ejkmoz", "cegrstu", "ijkmor", "adefghilmnpqrstuwy", "kmnrtu", "delmnoqrst", "emop",
    "eghimnprwyz", "abcikrstuvy", "aceghklmnopqrstuvwxyz", "acefgilopruz", "m", "aefghkmnrtw", "a", "eouw", "abcdegiklmnorstuvxyz", "cdfghjklmnortvwz", "agksyz",
    "aceginu", "fs", "", "et", "amw",
};
static const char *const kinds[26] = {
    "academy aero agency app art asia audio auto ", "band bank bar berlin bike biz blog ",
    "cafe camp capital care cars center charity chat church city click clinic cloud club codes coffee com community company computer cool coop cruises ",
    "date dating day design dev digital ", "earth eco edu education email energy engineering estate events expert ",
    "farm film finance fitness flights foo football foundation fun fund ", "gallery game games garden gay gifts gmbh golf google gov green group guide guru ",
    "health help holiday homes hotel house how ", "inc info int ", "jobs ", "kitchen ", "land law legal lgbt life link live llc lol london love ltd ",
    "media melbourne mil mobi moe money music ", "name net network new news ninja nyc ", "online org ",
    "page paris party photo photos pizza place press pro properties ", "", "report restaurant review reviews rocks run ",
    "school science services shop show site ski social software solutions space store stream studio support surf sydney systems ",
    "taxi team tech technology tel tennis tickets tips today tokyo tools top toys travel ", "university ", "ventures video vip ", "website wedding wiki works world ",
    "xyz ", "", "zone ",
};
static bool top_level(const char *s, size_t n) {
  bool small = s[n - 1] >= 'a';
  for (size_t i = 0; i < n; i++)
    if (!is_letter(s[i]) || (s[i] >= 'a') != small) return false;   // "that's it.So" is two sentences
  const char *of = n == 2 ? countries[(s[0] | 32) - 'a'] : n < 16 ? kinds[(s[0] | 32) - 'a'] : "";
  if (n == 2) return strchr(of, s[1] | 32) != NULL;
  for (size_t k; *of; of += k + 1) {
    k = (size_t)(strchr(of, ' ') - of);
    bool same = k == n;
    for (size_t i = 0; i < n && same; i++) same = (s[i] | 32) == of[i];
    if (same) return true;
  }
  return false;
}

// One letter from s, never past n. Bytes that are none are a letter each.
static uint32_t letter(const char *s, size_t n, size_t *size) {
  uint8_t c = (uint8_t)s[0];
  size_t k = c < 0x80 ? 1 : c >= 0xf0 ? 4 : c >= 0xe0 ? 3 : c >= 0xc0 ? 2 : 1;
  *size = 1;
  if (c < 0x80) return c;
  if (k == 1 || k > n) return 0xfffd;
  uint32_t v = c & (0x7f >> k);
  for (size_t i = 1; i < k; i++) {
    if ((s[i] & 0xc0) != 0x80) return 0xfffd;
    v = v << 6 | (s[i] & 0x3f);
  }
  *size = k;
  return v;
}
// Of a name in an address: letters of alphabets, not of writing without spaces, where a word before it would be taken for a part of it.
static size_t host_letter(const char *s, size_t n) {
  size_t k;
  uint32_t c = letter(s, n, &k);
  if (c < 0x80) return is_letter((char)c) || is_digit((char)c) || c == '-';
  return (c >= 0xc0 && c < 0x2000 && c != 0xd7 && c != 0xf7) ? k : 0;
}
// How much of s is a host: labels and dots, the last a top level domain that there is. 0: it isn't one.
static size_t host(const char *s, size_t n) {
  size_t at = 0, label = 0, dot = 0;
  while (at < n) {
    size_t k = host_letter(s + at, n - at);
    if (k) at += k;
    else if (s[at] == '.' && at > label) {
      size_t next = at + 1 < n ? host_letter(s + at + 1, n - at - 1) : 0;
      if (!next) break;
      dot = at++, label = at;
    } else break;
  }
  return dot && s[0] != '-' && at - label >= 2 && top_level(s + label, at - label) ? at : 0;
}
// The end of an address that begins at s: before white space, a quote, or a full stop as they are written in Asia.
static size_t address_end(const char *s, size_t n) {
  size_t at = 0;
  int round = 0, square = 0, curly = 0;
  while (at < n) {
    size_t k;
    uint32_t c = letter(s + at, n - at, &k);
    if (c <= ' ' || c == '<' || c == '>' || c == '"' || c == '`' || c == 0x7f || c == 0xa0 || c == 0xab || c == 0xbb || (c >= 0x2000 && c < 0x2070) || (c >= 0x3000 && c < 0x3020) ||
        (c >= 0xff00 && c < 0xff10) || (c >= 0xff1a && c < 0xff21) || c == 0xfffc || c == 0xfffd) break;
    round += (c == '(') - (c == ')'), square += (c == '[') - (c == ']'), curly += (c == '{') - (c == '}');
    at += k;
  }
  while (at) {                                                // what ends the sentence isn't the address's, nor a bracket that was opened before it
    char c = s[at - 1];
    if (c == ')' && round < 0) round++;
    else if (c == ']' && square < 0) square++;
    else if (c == '}' && curly < 0) curly++;
    else if (!strchr(".,;:!?'*_~|\\", c)) break;
    at--;
  }
  return at;
}
static bool mail_letter(char c) { return is_letter(c) || is_digit(c) || c == '.' || c == '_' || c == '%' || c == '+' || c == '-'; }

// The next address in s from `at`: where it begins and ends, and what has to stand before it. Whatever was looked through and is none is gone past: nothing is looked
// through twice, or 64 KB of "file://" take seconds.
static bool next_address(const char *s, size_t n, size_t at, size_t *from, size_t *to, const char **before) {
  while (at < n) {
    size_t k = host_letter(s + at, n - at);
    if (!k && !mail_letter(s[at])) {
      letter(s + at, n - at, &k);
      at += k;
      continue;
    }
    // A word begins. Is it a scheme?
    size_t w = at;
    while (w < n && w - at < 16 && (is_letter(s[w]) || is_digit(s[w]) || s[w] == '+' || s[w] == '-')) w++;
    bool slashes = w > at && w + 3 < n && s[w] == ':' && s[w + 1] == '/' && s[w + 2] == '/', plain = w < n && s[w] == ':' && (begins(s + at, w - at, "mailto") || begins(s + at, w - at, "tel"));
    if ((slashes || plain) && is_letter(s[at])) {
      size_t head = w - at + (slashes ? 3 : 1), end = address_end(s + at + head, n - at - head);
      if (end && may_open(s + at, head + end)) return *from = at, *to = at + head + end, *before = "", true;
      at += head + end;                                       // ftp://example.org is no way to example.org
      continue;
    }
    size_t h = host(s + at, n - at);
    if (h && !(at + h < n && (s[at + h] == '@' || s[at + h] == '_'))) {
      size_t end = at + h;
      if (end + 1 < n && s[end] == ':' && is_digit(s[end + 1])) {
        end++;
        while (end < n && is_digit(s[end])) end++;
      }
      if (end < n && (s[end] == '/' || s[end] == '?' || s[end] == '#')) {
        size_t rest = address_end(s + end, n - end);
        end += rest;
      }
      return *from = at, *to = end, *before = "https://", true;
    }
    size_t e = at;
    while (e < n && mail_letter(s[e])) e++;
    if (e > at && e < n && s[e] == '@' && s[at] != '.') {
      size_t d = host(s + e + 1, n - e - 1);
      if (d) return *from = at, *to = e + 1 + d, *before = "mailto:", true;
    }
    // Neither: past the whole word, and past what hangs on it. "@mira:aza.network" is a person and not a site.
    size_t past = e;
    while (past < n && (k = host_letter(s + past, n - past))) past += k;
    if (past == at) past++;
    while (past + 1 < n && (s[past] == '@' || s[past] == ':' || s[past] == '_' || s[past] == '.' || s[past] == '/') && host_letter(s + past + 1, n - past - 1)) {
      if (s[past] == ':' && begins(s + past + 1, n - past - 1, "http")) break;
      past++;
      while (past < n && (k = host_letter(s + past, n - past))) past += k;
    }
    at = past;
  }
  return false;
}

// Words that were read whole. Where they aren't a link or code already, the addresses in them are found.
static bool is_full(const Made *m) { return m->most != SIZE_MAX && (m->more || m->text.n >= m->most || m->n >= RUNS_MOST); }
static void words(Made *m, const char *s, size_t n, uint32_t how) {
  if (is_full(m)) m->more = true;
  if (!n || m->more) return;
  if (n > m->most - m->text.n) {                              // it ends behind a word, if one ends near there
    n = m->most - m->text.n, m->more = true;
    while (n && (s[n] & 0xc0) == 0x80) n--;
    for (size_t k = n; k && n - k < 128; k--)
      if (is_blank(s[k - 1])) {
        n = k;
        break;
      }
    if (!n) return;
  }
  if (m->link != NOWHERE) {
    const char *id = m->links.at + m->link;
    char who[256];
    size_t k = m->person ? strlen(id) : 0;
    if (k && ((n == k && !memcmp(s, id, k)) || (person(s, n, who) == k && !memcmp(who, id, k)))) s = id, n = strcspn(id, ":");   // written as an address or an id, it is read as a name
    return say_run(m, s, n, how | (m->person ? AZ_RUN_NAME : AZ_RUN_LINK), m->link, NOWHERE);
  }
  if (how & AZ_RUN_CODE || m->pre || !(memchr(s, '.', n) || memchr(s, ':', n))) return say_run(m, s, n, how, NOWHERE, NOWHERE);
  size_t at = 0, from, to;
  const char *before;
  while (next_address(s, n, at, &from, &to, &before)) {
    if (m->most != SIZE_MAX && m->n >= RUNS_MOST) return (void)(m->more = true);
    if (from > at) say_run(m, s + at, from - at, how, NOWHERE, NOWHERE);
    char who[256];
    size_t k = person(s + from, to - from, who);
    if (k) say_run(m, who, strcspn(who, ":"), how | AZ_RUN_NAME, link_add(m, "", who, k), NOWHERE);
    else say_run(m, s + from, to - from, how | AZ_RUN_LINK, link_add(m, before, s + from, to - from), NOWHERE);
    at = to;
  }
  if (n > at) say_run(m, s + at, n - at, how, NOWHERE, NOWHERE);
}

// ---- &amp;

static const struct { char name[9]; uint16_t is; } marks[] = {   // in the order of their letters
    {"AElig", 0xc6}, {"AMP", 0x26}, {"Aacute", 0xc1}, {"Acirc", 0xc2}, {"Agrave", 0xc0}, {"Alpha", 0x391}, {"Aring", 0xc5}, {"Atilde", 0xc3}, {"Auml", 0xc4},
    {"Beta", 0x392}, {"Ccedil", 0xc7}, {"Chi", 0x3a7}, {"Dagger", 0x2021}, {"Delta", 0x394}, {"ETH", 0xd0}, {"Eacute", 0xc9}, {"Ecirc", 0xca}, {"Egrave", 0xc8},
    {"Epsilon", 0x395}, {"Eta", 0x397}, {"Euml", 0xcb}, {"GT", 0x3e}, {"Gamma", 0x393}, {"Iacute", 0xcd}, {"Icirc", 0xce}, {"Igrave", 0xcc}, {"Iota", 0x399},
    {"Iuml", 0xcf}, {"Kappa", 0x39a}, {"LT", 0x3c}, {"Lambda", 0x39b}, {"Mu", 0x39c}, {"Ntilde", 0xd1}, {"Nu", 0x39d}, {"OElig", 0x152}, {"Oacute", 0xd3},
    {"Ocirc", 0xd4}, {"Ograve", 0xd2}, {"Omega", 0x3a9}, {"Omicron", 0x39f}, {"Oslash", 0xd8}, {"Otilde", 0xd5}, {"Ouml", 0xd6}, {"Phi", 0x3a6}, {"Pi", 0x3a0},
    {"Prime", 0x2033}, {"Psi", 0x3a8}, {"QUOT", 0x22}, {"Rho", 0x3a1}, {"Scaron", 0x160}, {"Sigma", 0x3a3}, {"THORN", 0xde}, {"Tau", 0x3a4}, {"Theta", 0x398},
    {"Uacute", 0xda}, {"Ucirc", 0xdb}, {"Ugrave", 0xd9}, {"Upsilon", 0x3a5}, {"Uuml", 0xdc}, {"Xi", 0x39e}, {"Yacute", 0xdd}, {"Yuml", 0x178}, {"Zeta", 0x396},
    {"aacute", 0xe1}, {"acirc", 0xe2}, {"acute", 0xb4}, {"aelig", 0xe6}, {"agrave", 0xe0}, {"alpha", 0x3b1}, {"amp", 0x26}, {"and", 0x2227}, {"apos", 0x27},
    {"aring", 0xe5}, {"asymp", 0x2248}, {"atilde", 0xe3}, {"auml", 0xe4}, {"bdquo", 0x201e}, {"beta", 0x3b2}, {"brvbar", 0xa6}, {"bull", 0x2022}, {"cap", 0x2229},
    {"ccedil", 0xe7}, {"cedil", 0xb8}, {"cent", 0xa2}, {"check", 0x2713}, {"chi", 0x3c7}, {"circ", 0x2c6}, {"clubs", 0x2663}, {"copy", 0xa9}, {"cup", 0x222a},
    {"curren", 0xa4}, {"dagger", 0x2020}, {"darr", 0x2193}, {"deg", 0xb0}, {"delta", 0x3b4}, {"diams", 0x2666}, {"divide", 0xf7}, {"eacute", 0xe9}, {"ecirc", 0xea},
    {"egrave", 0xe8}, {"empty", 0x2205}, {"emsp", 0x2003}, {"ensp", 0x2002}, {"epsilon", 0x3b5}, {"equiv", 0x2261}, {"eta", 0x3b7}, {"eth", 0xf0}, {"euml", 0xeb},
    {"euro", 0x20ac}, {"exist", 0x2203}, {"fnof", 0x192}, {"forall", 0x2200}, {"frac12", 0xbd}, {"frac14", 0xbc}, {"frac34", 0xbe}, {"gamma", 0x3b3}, {"ge", 0x2265},
    {"gt", 0x3e}, {"hArr", 0x21d4}, {"harr", 0x2194}, {"hearts", 0x2665}, {"hellip", 0x2026}, {"iacute", 0xed}, {"icirc", 0xee}, {"iexcl", 0xa1}, {"igrave", 0xec},
    {"infin", 0x221e}, {"int", 0x222b}, {"iota", 0x3b9}, {"iquest", 0xbf}, {"isin", 0x2208}, {"iuml", 0xef}, {"kappa", 0x3ba}, {"lambda", 0x3bb}, {"laquo", 0xab},
    {"larr", 0x2190}, {"ldquo", 0x201c}, {"le", 0x2264}, {"loz", 0x25ca}, {"lrm", 0x200e}, {"lsaquo", 0x2039}, {"lsquo", 0x2018}, {"lt", 0x3c}, {"macr", 0xaf},
    {"mdash", 0x2014}, {"micro", 0xb5}, {"middot", 0xb7}, {"minus", 0x2212}, {"mu", 0x3bc}, {"nbsp", 0xa0}, {"ndash", 0x2013}, {"ne", 0x2260}, {"not", 0xac},
    {"notin", 0x2209}, {"ntilde", 0xf1}, {"nu", 0x3bd}, {"oacute", 0xf3}, {"ocirc", 0xf4}, {"oelig", 0x153}, {"ograve", 0xf2}, {"omega", 0x3c9}, {"omicron", 0x3bf},
    {"or", 0x2228}, {"ordf", 0xaa}, {"ordm", 0xba}, {"oslash", 0xf8}, {"otilde", 0xf5}, {"ouml", 0xf6}, {"para", 0xb6}, {"part", 0x2202}, {"permil", 0x2030},
    {"phi", 0x3c6}, {"pi", 0x3c0}, {"plusmn", 0xb1}, {"pound", 0xa3}, {"prime", 0x2032}, {"prod", 0x220f}, {"psi", 0x3c8}, {"quot", 0x22}, {"rArr", 0x21d2},
    {"radic", 0x221a}, {"raquo", 0xbb}, {"rarr", 0x2192}, {"rdquo", 0x201d}, {"reg", 0xae}, {"rho", 0x3c1}, {"rlm", 0x200f}, {"rsaquo", 0x203a}, {"rsquo", 0x2019},
    {"sbquo", 0x201a}, {"scaron", 0x161}, {"sect", 0xa7}, {"shy", 0xad}, {"sigma", 0x3c3}, {"sigmaf", 0x3c2}, {"spades", 0x2660}, {"star", 0x2606}, {"sub", 0x2282},
    {"sum", 0x2211}, {"sup", 0x2283}, {"sup1", 0xb9}, {"sup2", 0xb2}, {"sup3", 0xb3}, {"szlig", 0xdf}, {"tau", 0x3c4}, {"there4", 0x2234}, {"theta", 0x3b8},
    {"thinsp", 0x2009}, {"thorn", 0xfe}, {"tilde", 0x2dc}, {"times", 0xd7}, {"trade", 0x2122}, {"uacute", 0xfa}, {"uarr", 0x2191}, {"ucirc", 0xfb}, {"ugrave", 0xf9},
    {"uml", 0xa8}, {"upsilon", 0x3c5}, {"uuml", 0xfc}, {"xi", 0x3be}, {"yacute", 0xfd}, {"yen", 0xa5}, {"yuml", 0xff}, {"zeta", 0x3b6}, {"zwj", 0x200d},
    {"zwnj", 0x200c},
};
// s stands at an &. How many bytes it takes, 0 if it is only an &; `is`: the letter.
static size_t entity(const char *s, size_t n, uint32_t *is) {
  if (n < 3) return 0;
  if (s[1] == '#') {
    bool hex = (s[2] | 32) == 'x';
    size_t at = hex ? 3 : 2, first = at;
    uint32_t v = 0;
    for (; at < n && at - first < 8; at++) {
      int d = hex ? hex_of(s[at]) : is_digit(s[at]) ? s[at] - '0' : -1;
      if (d < 0) break;
      v = v * (hex ? 16 : 10) + (uint32_t)d;
    }
    if (at == first) return 0;
    if (at < n && s[at] == ';') at++;
    static const uint16_t windows[32] = {0x20ac, 0x81,   0x201a, 0x192,  0x201e, 0x2026, 0x2020, 0x2021, 0x2c6, 0x2030, 0x160, 0x2039, 0x152, 0x8d, 0x17d, 0x8f,
                                         0x90,   0x2018, 0x2019, 0x201c, 0x201d, 0x2022, 0x2013, 0x2014, 0x2dc, 0x2122, 0x161, 0x203a, 0x153, 0x9d, 0x17e, 0x178};
    if (v >= 0x80 && v < 0xa0) v = windows[v - 0x80];
    *is = !v || v > 0x10ffff || (v >= 0xd800 && v < 0xe000) ? 0xfffd : v;
    return at;
  }
  size_t k = 1;
  while (k < n && k < 9 && (is_letter(s[k]) || is_digit(s[k]))) k++;
  if (k == 1 || k == n || s[k] != ';') return 0;
  for (size_t lo = 0, hi = sizeof marks / sizeof *marks; lo < hi;) {
    size_t mid = (lo + hi) / 2;
    int by = strncmp(marks[mid].name, s + 1, k - 1);
    if (!by && marks[mid].name[k - 1]) by = 1;                // it goes on
    if (!by) return *is = marks[mid].is, k + 1;
    if (by < 0) lo = mid + 1;
    else hi = mid;
  }
  return 0;
}
static void add_letter(Bytes *b, uint32_t c) {
  char s[4];
  int n = c < 0x80 ? 1 : c < 0x800 ? 2 : c < 0x10000 ? 3 : 4;
  if (n == 1) s[0] = (char)c;
  else {
    for (int i = n; --i; c >>= 6) s[i] = (char)(0x80 | (c & 0x3f));
    s[0] = (char)((0xf00 >> n & 0xff) | c);
  }
  add(b, s, (size_t)n);
}
static bool is_shown(uint32_t c) { return c >= ' ' && c != 0x7f && c != 0xfffc; }

// x² and H₂O, where there are such letters.
static uint32_t raised(uint32_t c, int how) {
  static const uint16_t up[10] = {0x2070, 0xb9, 0xb2, 0xb3, 0x2074, 0x2075, 0x2076, 0x2077, 0x2078, 0x2079};
  if (c >= '0' && c <= '9') return how > 0 ? up[c - '0'] : 0x2080 + c - '0';
  static const char signs[] = "+-=()";
  const char *at = c && c < 0x80 ? strchr(signs, (int)c) : NULL;
  if (at) return (how > 0 ? 0x207a : 0x208a) + (uint32_t)(at - signs);
  return how > 0 && c == 'n' ? 0x207f : how > 0 && c == 'i' ? 0x2071 : c;
}

// Words between two tags.
static void read_words(Made *m, const char *s, size_t n) {
  if (m->skip) return;
  Bytes *w = &m->word;
  w->n = 0;
  for (size_t i = 0; i < n;) {
    char c = s[i];
    if (is_blank(c)) {
      i++;
      if (m->pre) {                                           // as it is; what a tab leaves free is filled, for there are no stops in a line of words
        if (c == '\t') do add(w, " ", 1); while (++m->column & 3);
        else if (c == '\n') {
          if (m->column >= 0 && (m->any || w->n)) add(w, "\n", 1);   // the one after <pre> isn't seen in a browser either
          m->column = 0;
        } else if (c == ' ') add(w, " ", 1), m->column++;
        continue;
      }
      if (w->n && w->at[w->n - 1] != ' ') add(w, " ", 1);     // as a browser reads it: any number of them is one, and none begins a line
      else if (!w->n) m->space = true;
      continue;
    }
    if (m->column < 0) m->column = 0;
    if (c == '&' || m->raised) {
      uint32_t is = 0;
      size_t k = c == '&' ? entity(s + i, n - i, &is) : 0;
      if (!k) is = letter(s + i, n - i, &k);
      if (is_shown(is)) add_letter(w, m->raised ? raised(is, m->raised) : is), m->column++;
      i += k;
      continue;
    }
    size_t from = i;
    while (i < n && s[i] != '&' && (uint8_t)s[i] > ' ' && s[i] != 0x7f) i++;
    if (i == from) i++;                                       // something that isn't seen
    else {
      add(w, s + from, i - from);
      for (size_t k = from; k < i; k++) m->column += (s[k] & 0xc0) != 0x80;
    }
  }
  if (!w->n) return;
  bool owes = !m->pre && w->at[w->n - 1] == ' ';
  if (owes) w->n--;
  if (w->n) words(m, w->at, w->n, inlined(m));
  if (owes) m->space = true;
}

// ---- tags

typedef struct { const char *at; size_t n; } Value;
typedef struct { Value href, src, alt, title, spoiler, start, value; bool spoils, closing; char name[12]; } Tag;

// s stands behind a <. How many bytes the tag takes with its >, or 0: there is no end to it.
static size_t read_tag(const char *s, size_t n, Tag *t) {
  *t = (Tag){};
  size_t at = 0, k = 0;
  if (s[at] == '/') t->closing = true, at++;
  for (; at < n && (is_letter(s[at]) || is_digit(s[at]) || s[at] == '-'); at++)
    if (k < sizeof t->name - 1) t->name[k++] = is_letter(s[at]) ? s[at] | 32 : s[at];
  while (at < n && s[at] != '>') {
    if (is_blank(s[at]) || s[at] == '/') {
      at++;
      continue;
    }
    size_t name = at;
    at++;                                                     // even a = begins one
    while (at < n && !is_blank(s[at]) && s[at] != '/' && s[at] != '>' && s[at] != '=') at++;
    size_t name_n = at - name;
    while (at < n && is_blank(s[at])) at++;
    Value v = {"", 0};
    if (at < n && s[at] == '=') {
      at++;
      while (at < n && is_blank(s[at])) at++;
      if (at < n && (s[at] == '"' || s[at] == '\'')) {
        const char *e = memchr(s + at + 1, s[at], n - at - 1);
        if (!e) return 0;
        v = (Value){s + at + 1, (size_t)(e - s) - at - 1};
        at = (size_t)(e - s) + 1;
      } else {
        size_t from = at;
        while (at < n && !is_blank(s[at]) && s[at] != '>') at++;
        v = (Value){s + from, at - from};
      }
    }
    static const struct { const char *name; size_t at; } known[] = {{"href", offsetof(Tag, href)},   {"src", offsetof(Tag, src)},     {"alt", offsetof(Tag, alt)},    {"title", offsetof(Tag, title)},
                                                                    {"start", offsetof(Tag, start)}, {"value", offsetof(Tag, value)}, {"data-mx-spoiler", offsetof(Tag, spoiler)}};
    for (int i = 0; i < 7; i++) {
      if (!same_letters(s + name, name_n, known[i].name)) continue;
      Value *to = (Value *)((char *)t + known[i].at);
      if (!to->at) *to = v;                                   // the first of two is the one that counts
      if (i == 6) t->spoils = true;
    }
  }
  return at < n ? at + 1 : 0;
}
// What an attribute says, into m->word: no letters in it that aren't seen.
static AzaStr said(Made *m, Value v) {
  Bytes *w = &m->word;
  w->n = 0;
  for (size_t i = 0; i < v.n;) {
    uint32_t c = 0;
    size_t k = v.at[i] == '&' ? entity(v.at + i, v.n - i, &c) : 0;
    if (!k) c = letter(v.at + i, v.n - i, &k);
    if (is_blank((char)c) && c < 0x80) c = ' ';
    if (is_shown(c)) add_letter(w, c);
    i += k;
  }
  return aza_trim((AzaStr){w->at, w->n});
}
static int whole(Value v, int otherwise) {
  int n = 0;
  size_t i = 0;
  for (; i < v.n && i < 6 && is_digit(v.at[i]); i++) n = n * 10 + v.at[i] - '0';
  return i && i == v.n ? n : otherwise;
}
static void step(int *n, bool closing) {
  if (!closing) ++*n;
  else if (*n) --*n;
}

typedef enum { T_NONE, T_SKIP, T_B, T_I, T_CODE, T_S, T_U, T_PRE, T_BR, T_LINE, T_HEAD, T_QUOTE, T_UL, T_OL, T_LI, T_A, T_IMG, T_SPAN, T_SUP, T_SUB, T_HR, T_ROW, T_CELL, T_HEAD_CELL } Kind;
static Kind kind_of(const char *s) {
  static const struct { char name[12]; uint8_t is; } all[] = {
      {"p", T_LINE}, {"br", T_BR}, {"a", T_A}, {"b", T_B}, {"strong", T_B}, {"i", T_I}, {"em", T_I}, {"code", T_CODE}, {"img", T_IMG}, {"span", T_SPAN}, {"del", T_S}, {"s", T_S}, {"strike", T_S}, {"u", T_U},
      {"ins", T_U}, {"pre", T_PRE}, {"div", T_LINE}, {"blockquote", T_QUOTE}, {"ul", T_UL}, {"ol", T_OL}, {"li", T_LI}, {"sup", T_SUP}, {"sub", T_SUB}, {"hr", T_HR}, {"table", T_LINE}, {"caption", T_LINE},
      {"tr", T_ROW}, {"td", T_CELL}, {"th", T_HEAD_CELL}, {"details", T_LINE}, {"summary", T_LINE}, {"thead", T_LINE}, {"tbody", T_LINE}, {"mx-reply", T_SKIP}, {"script", T_SKIP}, {"style", T_SKIP},
      {"section", T_LINE}, {"article", T_LINE}, {"cite", T_I}, {"mark", T_B}, {"tt", T_CODE}, {"kbd", T_CODE}, {"samp", T_CODE},
  };
  if (s[0] == 'h' && s[1] >= '1' && s[1] <= '6' && !s[2]) return T_HEAD;
  for (size_t i = 0; i < sizeof all / sizeof *all; i++)
    if (all[i].name[0] == s[0] && !strcmp(s, all[i].name)) return all[i].is;
  return T_NONE;
}

// Behind the words of something that is no link: where it wanted to go. Not if that is what they say, or if there are none.
static void shut_ends(Made *m) {
  if (m->shut == NOWHERE) return;
  const char *to = m->links.at + m->shut;
  size_t n = strlen(to), at = m->shut_from ? m->shut_from - 1 : 0;   // they may go on a run, in the place of the 0 behind it
  while (at < m->text.n && (!m->text.at[at] || m->text.at[at] == ' ')) at++;
  m->shut = NOWHERE;
  if (at >= m->text.n || !strcmp(m->text.at + at, to)) return;
  bool cut = n > ADDRESS_MOST;
  if (cut) for (n = ADDRESS_MOST; n && (to[n] & 0xc0) == 0x80;) n--;
  m->space = true;
  say_run(m, "(", 1, inlined(m), NOWHERE, NOWHERE);
  say_run(m, to, n, inlined(m), NOWHERE, NOWHERE);
  say_run(m, cut ? "\u2026)" : ")", cut ? 4 : 1, inlined(m), NOWHERE, NOWHERE);
}
static void tag(Made *m, const Tag *t) {
  Kind k = kind_of(t->name);
  bool closing = t->closing;
  if (k == T_SKIP) return step(&m->skip, closing);
  if (m->skip) return;
  switch (k) {
    case T_B: step(&m->bold, closing); break;
    case T_I: step(&m->slanted, closing); break;
    case T_CODE: step(&m->code, closing); break;
    case T_S: step(&m->struck, closing); break;
    case T_U: step(&m->under, closing); break;
    case T_SUP: m->raised = closing ? 0 : 1; break;
    case T_SUB: m->raised = closing ? 0 : -1; break;
    case T_PRE:
      if (closing && !m->pre) break;
      if (closing && m->n && m->pre == 1 && !m->fresh && m->runs[m->n - 1].how & AZ_RUN_BLOCK && m->text.n > 2 && m->text.at[m->text.n - 2] == '\n' && m->text.at[m->text.n - 3])
        m->text.at[--m->text.n - 1] = 0, m->kept_text = m->text.n;   // nor is the one before </pre>
      end_line(m, false);
      step(&m->pre, closing);
      m->column = closing ? 0 : -1;
      break;
    case T_BR: end_line(m, true); break;
    case T_LINE: case T_ROW:
      end_line(m, false);
      m->cell = 0;
      break;
    case T_CELL: case T_HEAD_CELL:
      if (k == T_HEAD_CELL) step(&m->bold, closing);
      if (!closing && m->cell++ && !m->fresh) m->space = false, say_run(m, " | ", 3, 0, NOWHERE, NOWHERE);
      break;
    case T_HEAD:
      end_line(m, false);
      m->head = closing ? 0 : t->name[1] - '0';
      break;
    case T_QUOTE:
      end_line(m, false);
      step(&m->quote, closing);
      break;
    case T_UL: case T_OL:
      end_line(m, false);
      m->item = false;
      if (closing) {
        if (m->list_n) m->list_n--;
      } else {
        if (m->list_n < LISTS) m->lists[m->list_n].ordered = k == T_OL, m->lists[m->list_n].n = whole(t->start, 1) - 1;
        m->list_n++;
      }
      break;
    case T_LI:
      end_line(m, false);
      m->item = false;
      if (closing) break;
      m->item = true, m->number = 0;
      if (m->list_n && m->list_n <= LISTS && m->lists[m->list_n - 1].ordered) m->number = m->lists[m->list_n - 1].n = whole(t->value, m->lists[m->list_n - 1].n + 1);
      break;
    case T_A: {
      shut_ends(m);
      m->link = NOWHERE, m->person = false;                   // one in another ends it, as in a browser
      if (closing || !t->href.at) break;
      AzaStr to = said(m, t->href);
      char who[256];
      size_t n = person(to.at, to.length, who);
      if (n) m->person = true, m->link = link_add(m, "", who, n);
      else if (may_open(to.at, to.length)) m->link = link_add(m, "", to.at, to.length);
      else if (to.length) m->shut = link_add(m, "", to.at, to.length), m->shut_from = m->text.n;
      break;
    }
    case T_IMG: {
      if (closing) break;
      bool ours = t->src.n > 6 && begins(t->src.at, t->src.n, "mxc://");
      if (!ours && !t->alt.n && !t->title.n) break;
      size_t picture = NOWHERE;
      if (ours) {
        AzaStr src = said(m, t->src);
        picture = link_add(m, "emote:", src.at, src.length);
      }
      AzaStr alt = said(m, t->alt.n ? t->alt : t->title);
      if (!alt.length) alt = AZA_STR("Emoji");
      say_run(m, alt.at, alt.length, inlined(m) | (m->link == NOWHERE ? 0 : m->person ? AZ_RUN_NAME : AZ_RUN_LINK), m->link, picture);
      break;
    }
    case T_SPAN:
      if (closing) {
        if (!m->span_n) break;
        m->span_n--;
        if (m->span_n < SPANS && m->spoilers >> m->span_n & 1) step(&m->hidden, true), m->spoilers &= ~(1ull << m->span_n);
        break;
      }
      if (t->spoils && m->span_n < SPANS) {
        AzaStr why = said(m, t->spoiler);
        if (why.length) {                                     // what it is about is said before it, uncovered
          say_run(m, "(", 1, inlined(m), NOWHERE, NOWHERE);
          say_run(m, why.at, why.length, inlined(m), NOWHERE, NOWHERE);
          say_run(m, ")", 1, inlined(m), NOWHERE, NOWHERE);
          m->space = true;
        }
        m->hidden++, m->spoilers |= 1ull << m->span_n;
      }
      m->span_n++;
      break;
    case T_HR:
      end_line(m, false);
      say_run(m, "\u2014\u2014\u2014", 9, 0, NOWHERE, NOWHERE);
      end_line(m, false);
      break;
    case T_NONE: case T_SKIP: break;
  }
}

static void read_html(Made *m, const char *s, size_t n) {
  bool tags = true, notes = true;                             // false: one had no end, so none that follows has; and it isn't looked for again
  for (size_t i = 0; i < n;) {
    if (is_full(m)) {                                         // is there anything to be seen in what is left?
      for (bool in = false; i < n && !m->more; i++) {
        if (s[i] == '<') in = true;
        else if (s[i] == '>') in = false;
        else if (!in && !is_blank(s[i])) m->more = true;
      }
      return;
    }
    const char *open = tags ? memchr(s + i, '<', n - i) : NULL;
    size_t to = open ? (size_t)(open - s) : n;
    // A < with nothing like a name behind it is only that.
    while (to + 1 < n && !(is_letter(s[to + 1]) || s[to + 1] == '/' || s[to + 1] == '!' || s[to + 1] == '?')) {
      open = memchr(s + to + 1, '<', n - to - 1);
      to = open ? (size_t)(open - s) : n;
    }
    if (to + 1 >= n) to = n;
    if (to > i) read_words(m, s + i, to - i);
    if (to == n) return;
    i = to + 1;
    if (s[i] == '!' || s[i] == '?') {
      bool note = notes && n - i > 5 && s[i + 1] == '-' && s[i + 2] == '-';
      const char *end = note ? memmem(s + i + 3, n - i - 3, "-->", 3) : NULL;
      if (note && !end) notes = false;
      if (end) i = (size_t)(end - s) + 3;
      else if ((end = memchr(s + i, '>', n - i))) i = (size_t)(end - s) + 1;
      else return;
      continue;
    }
    Tag t;
    size_t k = read_tag(s + i, n - i, &t);
    if (!k) {
      tags = false;
      read_words(m, "&lt;", 4);
      continue;
    }
    tag(m, &t);
    i += k;
  }
}

// Plain text: its lines as they are.
static void read_plain(Made *m, const char *s, size_t n) {
  while (n && is_blank(s[n - 1])) n--;
  size_t first = 0;
  for (size_t i = 0; i < n && is_blank(s[i]); i++)
    if (s[i] == '\n') first = i + 1;
  s += first, n -= first;
  bool clean = true;
  for (size_t i = 0; i < n && clean; i++) clean = (uint8_t)s[i] >= ' ' || s[i] == '\n';
  if (!clean) {
    Bytes *w = &m->word;
    w->n = 0;
    for (size_t i = 0; i < n; i++)
      if (s[i] == '\t') add(w, "    ", 4);
      else if ((uint8_t)s[i] >= ' ' || s[i] == '\n') add(w, s + i, 1);
    s = w->at, n = w->n;
  }
  words(m, s, n, inlined(m));
}

static void read_all(Made *m, const char *text, const char *html, const char *prefix, size_t most) {
  made_start(m);
  m->most = most;
  m->always_slanted = prefix;
  if (prefix && *prefix) {
    size_t n = strlen(prefix);
    while (n && prefix[n - 1] == ' ') n--;
    say_run(m, prefix, n, AZ_RUN_BOLD | AZ_RUN_SLANTED, NOWHERE, NOWHERE);
    say_run(m, " ", 1, AZ_RUN_SLANTED, NOWHERE, NOWHERE);
    m->led = m->fresh = true;
  }
  int before = m->n;
  size_t text_before = m->text.n;
  if (html && *html) read_html(m, html, strlen(html)), shut_ends(m);
  // HTML that says nothing: what the text says, then.
  if (text && *text && m->n == before && m->text.n == text_before) {
    m->skip = m->pre = m->head = m->quote = m->code = m->hidden = 0, m->link = NOWHERE, m->item = false;
    read_plain(m, text, strlen(text));
  }
  if (m->more) m->space = false, say_run(m, "\u2026", 3, 0, NOWHERE, NOWHERE);
  if (m->n > m->kept) m->n = m->kept;
  if (m->n && m->text.n > m->kept_text) m->text.n = m->kept_text, m->text.at[m->text.n - 1] = 0;
}

AzRich *rich_of(const char *text, const char *html, const char *prefix, AzSet s) { return rich_most(text, html, prefix, s, SIZE_MAX, NULL); }
AzRich *rich_most(const char *text, const char *html, const char *prefix, AzSet s, size_t most, bool *more) {
  Made m;
  if (s.lines > 0 && s.lines < 64 && (size_t)s.lines * 1024 < most) most = (size_t)s.lines * 1024;   // no line has so many
  read_all(&m, text, html, prefix, most);
  if (more) *more = m.more;
  AzRun first[RUN_ROOM], *runs = m.n > RUN_ROOM ? aza_alloc_many((size_t)m.n, sizeof *runs) : first;
  for (int i = 0; i < m.n; i++) {
    const Run *r = m.runs + i;
    runs[i] = (AzRun){.text = m.text.at + r->text, .how = r->how, .level = r->level, .link = r->link == NOWHERE ? NULL : m.links.at + r->link, .picture = r->picture == NOWHERE ? NULL : m.links.at + r->picture};
  }
  if (!m.n) runs[m.n++] = (AzRun){.text = ""};
  AzRich *made = az_rich(runs, m.n, s);
  if (runs != first) free(runs);
  made_end(&m);
  return made;
}

// Only custom emoji, and few enough to be shown large.
bool rich_only_emotes(const char *html) {
  if (!html || strnlen(html, EMOTES_MOST) == EMOTES_MOST || !strcasestr(html, "<img")) return false;
  Made m;
  read_all(&m, NULL, html, NULL, SIZE_MAX);
  int pictures = 0;
  bool only = true;
  for (int i = 0; i < m.n && only; i++) {
    if (m.runs[i].picture != NOWHERE) pictures++;
    else only = !m.text.at[m.runs[i].text + strspn(m.text.at + m.runs[i].text, " \n")];
  }
  made_end(&m);
  return only && pictures && pictures <= LARGE_MOST;
}
