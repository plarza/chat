// Every emoji, and finding one by its name, its shortcodes, its keywords, with typos in them, or by what a word means.
//
// emoji.bin is laid into the app and read where it lies: nothing is parsed, copied or allocated at any time (scripts/emoji.ts writes it, and says what is in it).
// How a match is ranked is aza/spotlight's and the web app's (src/lib/client/emoji-search.ts): the whole name, its start, a word's start, initials, anywhere, and last
// the letters in order with gaps; words near in meaning count as much as a middling match; of those about as good the one more commonly used is first, and yours are.
#include "emoji.h"
#include "unicode.h"
#include <stdlib.h>

alignas(8) static const uint8_t file[] = {
#embed "emoji.bin"
};
typedef struct { uint32_t text, label, names, words, skins; uint8_t name_n, word_n, skin_n, group, row, pad[3]; } One;
typedef struct { uint32_t at, length; uint64_t starts; } Name;   // starts: a bit for each byte that begins a word
typedef struct { uint32_t at, near; uint16_t means; uint8_t own, length; } Known;   // own: an emoji's word, not only near one; near: up to the next one's
static_assert(sizeof(One) == 28 && sizeof(Name) == 16 && sizeof(Known) == 12);
enum { ONES, NAMES, NAME_OF, WORD_OF, SKINS, KNOWN, NEAR_TO, NEAR_FAR, TEXT };
enum { EMOJI_MOST = 2048, NAMES_MOST = 8192, MEANS_MOST = 4096, WORD = 64, WORDS = 8, RECENT = 24 };   // RECENT: three rows

static const void *part(int p) { return file + aza_le32(file + 8 + p * 8); }
static int many(int p) { return (int)aza_le32(file + 12 + p * 8); }
#define ONE ((const One *)part(ONES))
#define TEXTS ((const char *)part(TEXT))

int emoji_count(void) { return many(ONES); }
Emoji emoji_at(int i) {
  const One *e = ONE + i;
  return (Emoji){TEXTS + e->text, TEXTS + e->label, e->group, e->skin_n};
}
const char *emoji_skin(int i, int k) {
  const One *e = ONE + i;
  return TEXTS + ((const uint32_t *)part(SKINS))[e->skins + (uint32_t)k];
}
static int skin_of(int i, const char *text) {
  for (int k = 0; k < ONE[i].skin_n; k++)
    if (!strcmp(emoji_skin(i, k), text)) return k;
  return -1;
}
int emoji_index(const char *text) {
  int n = emoji_count();
  for (int i = 0; i < n; i++)
    if (!strcmp(TEXTS + ONE[i].text, text)) return i;
  for (int i = 0; i < n; i++)
    if (skin_of(i, text) >= 0) return i;
  return -1;
}

// ---- what is yours: kept under the names the app before used

static bool read_;
static uint16_t uses[EMOJI_MOST];
static uint8_t skin[EMOJI_MOST];                              // one more than which
static char recent[RECENT][64];
static const char *recents[RECENT];
static int recent_n;
static void reads(void) {
  if (read_) return;
  read_ = true;
  AzaArena a = {};
  AZA_EACH(j, keep_json(&a, "emoji.usage")) {
    int i = j->key.at ? emoji_index(aza_put_text(&a, j->key)) : -1;
    if (i >= 0) uses[i] = (uint16_t)clampf(uses[i] + (float)aza_json_int(j, 0), 0, UINT16_MAX);
  }
  AZA_EACH(j, keep_json(&a, "emoji.skins")) {
    int i = j->key.at ? emoji_index(aza_put_text(&a, j->key)) : -1;
    if (i >= 0 && aza_json_str(j).at) skin[i] = (uint8_t)(skin_of(i, aza_json_str(j).at) + 1);
  }
  AZA_EACH(j, keep_json(&a, "emoji.recent")) {
    AzaStr s = aza_json_str(j);
    if (!s.length || s.length >= sizeof *recent || aza_starts(s, AZA_STR("mxc://")) || recent_n == RECENT) continue;
    memcpy(recent[recent_n], s.at, s.length + 1);
    recent_n++;
  }
  aza_arena_free(&a);
}
const char *emoji_yours(int i) {
  reads();
  return skin[i] ? emoji_skin(i, skin[i] - 1) : TEXTS + ONE[i].text;
}
void emoji_give_skin(int i, int k) {
  reads();
  if (skin[i] == k + 1) return;
  skin[i] = (uint8_t)(k + 1);
  AzaBuf b = {};
  AzaJsonOut o = {&b, false};
  aza_json_open(&o);
  for (int e = 0; e < emoji_count(); e++)
    if (skin[e]) aza_json_key(&o, TEXTS + ONE[e].text), aza_json_put_text(&o, emoji_yours(e));
  aza_json_close(&o);
  keep_set_json("emoji.skins", b.at);
  aza_free(&b);
}
int emoji_recent(const char *const **out) {
  reads();
  for (int i = 0; i < recent_n; i++) recents[i] = recent[i];
  *out = recents;
  return recent_n;
}
void emoji_used(const char *text) {
  reads();
  char now[sizeof *recent];
  if (strlen(text) >= sizeof now) return;
  strcpy(now, text);                                          // it may be one of `recent`
  int i = emoji_index(now), at = 0;
  if (i >= 0 && uses[i] < UINT16_MAX) uses[i]++;
  AzaArena a = {};
  AzaBuf b = {};
  AzaJsonOut o = {&b, false};
  const AzaJson *was = keep_json(&a, "emoji.usage");
  aza_json_open(&o);
  AZA_EACH(j, was)
    if (j->key.at && !aza_same(j->key, aza_str(now))) aza_json_key_str(&o, j->key), aza_json_put(&o, j);
  aza_json_key(&o, now);
  aza_json_put_int(&o, aza_json_int(aza_json_get(was, now), 0) + 1);
  aza_json_close(&o);
  keep_set_json("emoji.usage", b.at);
  while (at < recent_n && strcmp(recent[at], now)) at++;
  if (at == RECENT) at--;
  else if (at == recent_n) recent_n++;
  memmove(recent[1], recent[0], (size_t)at * sizeof *recent);
  strcpy(recent[0], now);
  aza_clear(&b);
  o = (AzaJsonOut){&b, false};
  aza_json_open_list(&o);
  for (int k = 0; k < recent_n; k++) aza_json_put_text(&o, recent[k]);
  aza_json_close_list(&o);
  keep_set_json("emoji.recent", b.at);
  aza_free(&b);
  aza_arena_free(&a);
}

// ---- how well what is typed matches a name: 0 not at all, 1 it is it

static bool initials(const char *q, int qn, const char *s, const Name *n) {
  int qi = 0;
  uint64_t left = n->starts;
  while (qi < qn && left) {
    int at = __builtin_ctzll(left);
    left &= left - 1;
    if (s[at] != q[qi]) return false;
    qi++;
    if (!left)                                                // the last word may be spelled out further
      for (uint32_t p = (uint32_t)at + 1; qi < qn && p < n->length && s[p] == q[qi]; p++) qi++;
  }
  return qi == qn;
}
static double scattered(const char *q, int qn, const char *s, const Name *n) {
  int qi = 0, gaps = 0, last = -1, at_start = 0;
  for (int i = 0; i < (int)n->length && qi < qn; i++) {
    if (s[i] != q[qi]) continue;
    gaps += last >= 0 && i != last + 1;
    at_start += n->starts >> i & 1;
    last = i;
    qi++;
  }
  return qi < qn ? 0 : .2 + .2 * (1 - (double)gaps / qn) + .1 * at_start / qn;
}
static double score(const char *q, int qn, const Name *n) {
  const char *s = TEXTS + n->at;
  int sn = (int)n->length;
  if (!qn || qn > sn) return 0;
  if (!memcmp(s, q, (size_t)qn)) return qn == sn ? 1 : .92 - .1 * (sn - qn) / sn;
  for (uint64_t left = n->starts & (n->starts - 1); left; left &= left - 1) {   // at the start of a word
    int at = __builtin_ctzll(left);
    if (at + qn <= sn && !memcmp(s + at, q, (size_t)qn)) return .8 - .1 * at / sn;
  }
  if (qn >= 2 && n->starts & (n->starts - 1) && initials(q, qn, s, n)) return .75;
  const char *found = strstr(s, q);
  if (found) return .6 - .1 * (double)(found - s) / sn;
  return qn >= 4 ? scattered(q, qn, s, n) : 0;                // with gaps only what is long enough to mean it
}

// ---- words that are known, and the one that was meant by one that isn't

static const Known *known_from(const char *w) {               // the first that isn't before it
  const Known *all = part(KNOWN);
  int lo = 0, hi = many(KNOWN) - 1;
  while (lo < hi) {
    int mid = (lo + hi) / 2;
    if (strcmp(TEXTS + all[mid].at, w) < 0) lo = mid + 1;
    else hi = mid;
  }
  return all + lo;
}
static const Known *known(const char *w) {
  const Known *k = known_from(w);
  return k - (const Known *)part(KNOWN) < many(KNOWN) - 1 && !strcmp(TEXTS + k->at, w) ? k : NULL;
}
static bool begun(const char *w) {                            // it is the beginning of an emoji's word: the rest is still to be typed
  const Known *end = (const Known *)part(KNOWN) + many(KNOWN) - 1;
  size_t n = strlen(w);
  for (const Known *k = known_from(w); k < end && !strncmp(TEXTS + k->at, w, n); k++)
    if (k->own) return true;
  return false;
}
// Letters changed, added, left out or two of them swapped, up to `most`; past it, one more.
static int edits(const char *a, int an, const char *b, int bn, int most) {
  if (abs(an - bn) > most) return most + 1;
  uint8_t rows[3][WORD + 1], *was2 = rows[0], *was = rows[1], *row = rows[2];
  for (int j = 0; j <= bn; j++) was[j] = (uint8_t)j;
  for (int i = 1; i <= an; i++) {
    int low = row[0] = (uint8_t)i;
    for (int j = 1; j <= bn; j++) {
      int v = was[j - 1] + (a[i - 1] != b[j - 1]);
      if (was[j] + 1 < v) v = was[j] + 1;
      if (row[j - 1] + 1 < v) v = row[j - 1] + 1;
      if (i > 1 && j > 1 && a[i - 1] == b[j - 2] && a[i - 2] == b[j - 1] && was2[j - 2] + 1 < v) v = was2[j - 2] + 1;
      row[j] = (uint8_t)v;
      if (v < low) low = v;
    }
    if (low > most) return most + 1;
    uint8_t *t = was2;
    was2 = was, was = row, row = t;
  }
  return was[bn];
}
static int alike(const char *a, const char *b) {
  int n = 0;
  while (a[n] && a[n] == b[n]) n++;
  return n;
}
static const char *meant(const char *w, bool last) {
  int n = (int)strlen(w), most = n >= 6 ? 2 : 1, best = most + 1, shared = -1;
  if (n < 3 || known(w) || (last && begun(w))) return w;
  const char *is = w;
  const Known *all = part(KNOWN), *from = all, *end = all + many(KNOWN) - 1;
  if (most == 1) from = known_from((char[]){w[0], 0}), end = known_from((char[]){(char)(w[0] + 1), 0});   // the first letter is right
  for (const Known *k = from; k < end; k++) {
    if (abs(k->length - n) > most || k->length > WORD) continue;
    const char *t = TEXTS + k->at;
    int d = edits(w, n, t, k->length, best < most ? best : most);
    if (d > best || d > most) continue;
    int s = alike(w, t);                                      // of words as near, the one that starts most like it: "usa" is "us", not Ukraine's "ua"
    if (d < best || s > shared) best = d, is = t, shared = s;
  }
  return is;
}

// ---- finding

static void fold(const char *s, char *out, int room) {
  AzaStr left = aza_trim(aza_str(s));
  AzaBuf b = {};
  while (left.length) {
    uint32_t c = aza_take_char(&left), parts[18], low[3];
    if (c == ':') continue;
    if (c == 0x2018 || c == 0x2019) c = '\'';                 // as the keyboard writes them
    if (c == 0x201c || c == 0x201d) c = '"';
    if (c == 0x2013 || c == 0x2014) c = '-';
    size_t n = aza_decompose(c, parts);
    for (size_t i = 0; i < n; i++) {
      if (aza_is_mark(parts[i])) continue;
      size_t m = aza_lower(parts[i], low);
      for (size_t k = 0; k < m; k++) aza_add_char(&b, low[k]);
    }
  }
  AzaStr all = aza_trim(aza_all(&b));
  if (b.at) b.at[all.at - b.at + (ptrdiff_t)all.length] = 0;
  az_copy_text(out, (size_t)room, b.at ? all.at : "");
  aza_free(&b);
}
static bool letter(uint32_t c) { return c < 128 ? (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') : aza_is_alphabetic(c); }
static int split(const char *s, char out[WORDS][WORD]) {
  static const char *const stop[] = {"with", "and", "the", "for", "of", "on", "in", "a", "an", "to", "emoji", "emojis"};
  int n = 0;
  AzaStr left = aza_str(s);
  while (left.length && n < WORDS) {
    AzaStr w = {left.at, 0};
    while (left.length && letter(aza_take_char(&(AzaStr){left.at, left.length}))) aza_take_char(&left), w.length = (size_t)(left.at - w.at);
    if (left.length && !letter(aza_take_char(&(AzaStr){left.at, left.length}))) aza_take_char(&left);
    if (!w.length || w.length >= WORD) continue;
    memcpy(out[n], w.at, w.length);
    out[n][w.length] = 0;
    bool stops = false;
    for (size_t i = 0; i < sizeof stop / sizeof *stop; i++) stops |= !strcmp(stop[i], out[n]);
    n += !stops;
  }
  return n;
}
static bool has_word(const char *label, const char *w, bool *last) {
  size_t n = strlen(w);
  bool has = false;
  *last = false;
  if (!n || strchr(w, ' ')) return false;
  for (const char *p = label; (p = strstr(p, w)); p += n)
    if ((p == label || p[-1] == ' ') && (p[n] == ' ' || !p[n])) has = true, *last |= !p[n];
  return has;
}

typedef struct { double score; int i; } Scored;
static int better(const void *a, const void *b) {
  const Scored *x = a, *y = b;
  return x->score != y->score ? x->score > y->score ? -1 : 1 : x->i - y->i;
}
int emoji_search(const char *text, int *out, int most) {
  static uint8_t near[WORDS][MEANS_MOST];
  static double of[NAMES_MOST];
  static Scored all[EMOJI_MOST];
  char typed[256], words[WORDS][WORD];
  reads();
  fold(text, typed, sizeof typed);
  if (!*typed) return 0;
  int word_n = split(typed, words), rows = 0, found = 0, n = emoji_count();
  bool other = false;
  size_t typed_n = strlen(typed);
  for (int i = 0; i < word_n; i++) {
    const char *is = meant(words[i], i == word_n - 1 && letter((uint8_t)typed[typed_n - 1]));
    if (is != words[i]) other = true, az_copy_text(words[i], WORD, is);
  }
  if (other) {
    *typed = 0;
    for (int i = 0; i < word_n; i++) strlcat(typed, i ? " " : "", sizeof typed), strlcat(typed, words[i], sizeof typed);
  }
  // How near each emoji word is to each of those typed, in hundredths: 0 is itself, 60 means the same, 105 has hardly to do with it.
  for (int i = 0; i < word_n; i++) {
    const Known *k = strlen(words[i]) >= 3 ? known(words[i]) : NULL;
    if (!k || (k->means == UINT16_MAX && k[1].near == k->near)) continue;
    uint8_t *row = near[rows++];
    memset(row, 200, MEANS_MOST);
    for (uint32_t p = k->near; p < k[1].near; p++) row[((const uint16_t *)part(NEAR_TO))[p]] = ((const uint8_t *)part(NEAR_FAR))[p];
    if (k->means != UINT16_MAX) row[k->means] = 0;
  }
  int qn = (int)strlen(typed), names = many(NAMES);
  for (int i = 0; i < names; i++) of[i] = score(typed, qn, (const Name *)part(NAMES) + i);
  for (int i = 0; i < n; i++) {
    const One *e = ONE + i;
    const uint16_t *its = (const uint16_t *)part(NAME_OF) + e->names, *means = (const uint16_t *)part(WORD_OF) + e->words;
    // The name counts most, above all when it ends in what was typed: "red heart" for "heart". A whole word of it is as good as a keyword.
    bool last;
    double best = of[its[0]] * 1.1;
    if (has_word(TEXTS + ((const Name *)part(NAMES))[its[0]].at, typed, &last)) best = last ? best + .15 : best > .95 ? best : .95;
    // A keyword that is exactly it says what the emoji is for: "lol" is 😆 before 🍭 lollipop.
    for (int k = 1; k < e->name_n && best < .95; k++) {
      double s = of[its[k]];
      s = s == 1 ? .95 : s >= .6 ? s < .85 ? s : .85 : 0;
      if (s > best) best = s;
    }
    if (rows && e->word_n) {                                  // every word typed should be near one of its words
      int all_far = 0;
      for (int r = 0; r < rows; r++) {
        int least = 200;
        for (int k = 0; k < e->word_n; k++) least = near[r][means[k]] < least ? near[r][means[k]] : least;
        all_far += least;
      }
      double far = all_far / 100. / rows;
      double close = .75 - (far > .6 ? far - .6 : 0) * .6;    // only the near ones: "fire" was a jellyfish, by way of "burn"
      if (far < .9 && close > best) best = close;
    }
    if (best < .5) continue;
    double often = uses[i] * .03;
    all[found++] = (Scored){best + .08 * (e->row < 11 ? 1 - e->row / 11. : 0) + (often < .3 ? often : .3), i};
  }
  qsort(all, (size_t)found, sizeof *all, better);
  if (found > most) found = most;
  for (int i = 0; i < found; i++) out[i] = all[i].i;
  return found;
}
int emoji_find(const char *words, const char **out, int most) {
  int at[128], n = emoji_search(words, at, most < 128 ? most : 128);
  for (int i = 0; i < n; i++) out[i] = emoji_yours(at[i]);
  return n;
}
