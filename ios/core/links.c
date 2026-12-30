// What a link shows: the homeserver fetches the page and reads its OpenGraph tags, as the web app asks it to. Kept while the app runs.
#include "talk.h"
#include <stdlib.h>
#include <strings.h>

// ==== the first link in a text =====================================================================

static bool ends_link(unsigned char c) { return c <= ' ' || c == '<' || c == '>' || c == '"' || c == '`' || c == '{' || c == '}' || c == '|' || c == '\\' || c == '^'; }
// How far it could go: to white space, or what no address has in it.
static size_t link_runs(const char *s, const char *end) {
  size_t n = 0;
  while (s + n < end && !ends_link((unsigned char)s[n])) {
    if (!strncmp(s + n, "\u00a0", 2) || !strncmp(s + n, "\u3000", 3) || !strncmp(s + n, "\u2028", 3) || !strncmp(s + n, "\u2019", 3) || !strncmp(s + n, "\u201d", 3)) break;
    n++;
  }
  return n;
}
// Less the marks that end a sentence, and a bracket it didn't open. As the engine finds them when a message is sent (markdown.rs).
static size_t link_ends(const char *s, size_t n) {
  int round = 0, square = 0;
  for (size_t i = 0; i < n; i++) round += (s[i] == '(') - (s[i] == ')'), square += (s[i] == '[') - (s[i] == ']');
  for (; n; n--) {
    char c = s[n - 1];
    if (c == ')' && round < 0) round++;
    else if (c == ']' && square < 0) square++;
    else if (!strchr(".,:;!?'*_~", c)) break;
  }
  return n;
}
static bool host_ends(char c) { return c == '/' || c == '?' || c == '#' || ends_link((unsigned char)c); }
// Whoever writes to him chooses the text: nothing in it is gone over twice. What is no link is told by its first letters alone; only one that is one, or a stretch
// with nothing after the scheme but marks, which holds no other, is followed to its end.
const char *first_link(const char *text, int *length) {
  enum { LONGEST = 1 << 16 };                                 // an event isn't longer
  *length = 0;
  const char *end = text ? text + strnlen(text, LONGEST) : NULL;
  for (const char *at = text; at && (at = strnstr(at, "http", (size_t)(end - at)));) {
    size_t scheme = !strncmp(at, "https://", 8) ? 8 : !strncmp(at, "http://", 7) ? 7 : 0;
    const char *host = at + scheme;
    if (!scheme || host >= end || host_ends(*host) || (at > text && (((unsigned char)at[-1] | 32) >= 'a' && ((unsigned char)at[-1] | 32) <= 'z'))
        || (!strncasecmp(host, "matrix.to", 9) && host_ends(host[9]))) {
      at += 4;
      continue;
    }
    size_t run = link_runs(at, end), n = link_ends(at, run);
    if (n <= scheme || (n == scheme + 9 && !strncasecmp(host, "matrix.to", 9))) {
      at += run;
      continue;
    }
    *length = (int)n;
    return at;
  }
  return NULL;
}

// ==== what is behind them ==========================================================================

enum { KEPT = 256 };
typedef struct { uint64_t url; const LinkInfo *info; bool asked, known; } Entry;   // known, and no info: there is nothing to it
static Entry all[KEPT * 2];                                   // half of it empty, always
static uint64_t order[KEPT];
static int count, oldest;
static uint64_t turn = 1;
static uint32_t account;

static Entry *entry(uint64_t url) {
  size_t i = url & (KEPT * 2 - 1);
  while (all[i].url && all[i].url != url) i = (i + 1) & (KEPT * 2 - 1);
  return all + i;
}
static void forget(uint64_t url) {
  Entry *e = entry(url);
  if (!e->url) return;
  let_go(e->info);
  size_t gap = (size_t)(e - all);
  for (size_t i = (gap + 1) & (KEPT * 2 - 1); all[i].url; i = (i + 1) & (KEPT * 2 - 1)) {
    size_t home = all[i].url & (KEPT * 2 - 1);
    if (((i - home) & (KEPT * 2 - 1)) < ((i - gap) & (KEPT * 2 - 1))) continue;
    all[gap] = all[i];
    gap = i;
  }
  all[gap] = (Entry){};
}
static void forget_all(void) {
  for (int i = 0; i < KEPT * 2; i++) let_go(all[i].info), all[i] = (Entry){};
  count = oldest = 0;
  account++, turn++;
}
static void again(void) {                                     // what couldn't be asked is, once the account opens
  for (int i = 0; i < count; i++) if (!entry(order[i])->info) entry(order[i])->asked = entry(order[i])->known = false;
}
uint64_t links_turn(void) { return turn; }

static int side(const AzaJson *v) {
  double n = aza_json_number(v, 0);
  if (!n) aza_double(aza_json_str(v), &n);
  return n > 0 && n < 1 << 20 ? (int)n : 0;
}
typedef struct { uint32_t account; char url[]; } Asked;
static void answered(void *of, const char *problem, const AzaJson *og) {
  Asked *a = of;
  Entry *e = a->account == account ? entry(hash_of(a->url)) : NULL;
  if (!e || !e->url) { free(a); return; }
  e->known = true;
  AzaStr title = aza_json_str(aza_json_get(og, "og:title")), detail = aza_json_str(aza_json_get(og, "og:description")), image = aza_json_str(aza_json_get(og, "og:image")), site = aza_json_str(aza_json_get(og, "og:site_name"));
  if (!problem && (title.at || detail.at || image.at)) {
    AzaArena *arena;
    LinkInfo *l = aza_snap_with_arena(sizeof *l, &arena);
    if (!site.at) {
      site = aza_from(aza_str(a->url), (size_t)aza_find(aza_str(a->url), AZA_STR("://")) + 3);
      site = aza_upto(site, strcspn(site.at, "/?#"));
    }
    *l = (LinkInfo){.url = aza_put_text(arena, aza_str(a->url)), .title = aza_put_text(arena, title), .detail = aza_put_text(arena, detail), .site = aza_put_text(arena, site),
                    .image = aza_starts(image, AZA_STR("mxc://")) ? aza_put_text(arena, image) : NULL};
    l->w = side(aza_json_get(og, "og:image:width")), l->h = side(aza_json_get(og, "og:image:height"));
    if (!l->w || !l->h) l->w = l->h = 0;
    e->info = l;
  }
  free(a);
  turn++;
  az_wake();
}

const LinkInfo *link_about(AzaStr url, bool fetch, bool *known) {
  static bool once;
  if (!once) once = true, when_ended(forget_all), when_open(again);
  uint64_t id = aza_hash(url) | 1;
  Entry *e = entry(id);
  *known = e->url && e->known;
  if (e->info || (e->url && e->asked) || !fetch) return e->info;
  if (!e->url) {
    if (count == KEPT) forget(order[oldest]);
    e = entry(id);
    e->url = id;
    order[oldest] = id, oldest = (oldest + 1) % KEPT, count += count < KEPT;
  }
  e->asked = true;
  Asked *a = aza_alloc(sizeof *a + url.length + 1);
  a->account = account;
  memcpy(a->url, url.at, url.length);
  AzaBuf path = {};
  aza_add_text(&path, "/_matrix/client/v1/media/preview_url?url=");
  aza_add_url(&path, url);
  ask_server("GET", path.at, NULL, answered, a);
  aza_free(&path);
  return NULL;
}
const LinkInfo *link_info(const char *url) {
  bool known;
  return url && *url ? link_about(aza_str(url), true, &known) : NULL;
}
