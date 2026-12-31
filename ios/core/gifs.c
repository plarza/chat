// GIF search: Discord's own picker endpoints, which serve Klipy's library. They need no account, so the phone asks discord.com itself, as the web app does
// (web/lib/client/gifs.ts): `trending` has the tiles, `trending-gifs` what is trending, `search` up to 100 results for some words; there are no further pages.
//
// The tiles of last time are there at once, and new ones are fetched once while the app runs. The last answers are kept, so going back to one waits for nothing.
#define Rect MacRect                                          // Apple has one of its own
#include <CoreFoundation/CoreFoundation.h>
#undef Rect
#include "emoji.h"
#include "http.h"
#include "unicode.h"
#include <stdlib.h>

enum { LIMIT = 64, WAITS = 256, KEPT = 16 };                  // results at a time, of the 20 to 100 it takes; milliseconds after a letter; answers
typedef struct { AzaArena words; char *what; Gif *all; int count; uint64_t used; } Answer;
typedef struct { char *what; uint64_t turn; AzaCancel *cancel; } Ask;   // what NULL: the tiles

static struct { AzaArena words; GifKind *kinds; int count; Gif trending; bool has, seen, asked, came; char problem[128]; } home;
static Answer kept[KEPT];
static Answer *shown;
static char *wanted, problem[128];
static uint64_t turn, clock_;
static AzaCancel *under_way;
static AzaPool *pool;
static AzaHttp *http;

static bool address(AzaStr s) { return aza_starts(s, AZA_STR("https://")) && s.length > 8 && s.at[8] != '/'; }
static bool gif_of(AzaArena *a, const AzaJson *j, Gif *out) { // one that is malformed doesn't take its neighbours with it
  AzaStr id = aza_json_str(aza_json_get(j, "id")), title = aza_json_str(aza_json_get(j, "title")), src = aza_json_str(aza_json_get(j, "gif_src"));
  int64_t w = aza_json_int(aza_json_get(j, "width"), 1), h = aza_json_int(aza_json_get(j, "height"), 1);
  if (!id.length || !address(src)) return false;
  *out = (Gif){aza_put_text(a, id), aza_put_text(a, title.at ? title : id), aza_put_text(a, src), (int)clampf((float)w, 1, 8192), (int)clampf((float)h, 1, 8192)};
  return true;
}
static void add_language(AzaBuf *b) {
  CFArrayRef all = CFLocaleCopyPreferredLanguages();
  char name[64] = "en-US";
  if (all && CFArrayGetCount(all)) CFStringGetCString(CFArrayGetValueAtIndex(all, 0), name, sizeof name, kCFStringEncodingUTF8);
  if (all) CFRelease(all);
  aza_add_pair(b, "locale", aza_str(name));
}

static void home_from(AzaStr json) {
  AzaArena read = {};
  const AzaJson *j = aza_json_read(&read, json, NULL), *kinds = aza_json_get(j, "categories");
  aza_arena_free(&home.words);
  home.words = (AzaArena){};
  home.kinds = AZA_PUTS(&home.words, GifKind, aza_json_is(kinds, AZA_LISTED) ? kinds->count + 1 : 1);
  home.count = 0;
  AZA_EACH(k, kinds) {
    AzaStr name = aza_json_str(aza_json_get(k, "name")), src = aza_json_str(aza_json_get(k, "src"));
    bool twice = !name.length || !address(src);
    for (int i = 0; i < home.count && !twice; i++) twice = aza_same(aza_str(home.kinds[i].name), name);
    if (!twice) home.kinds[home.count++] = (GifKind){aza_put_text(&home.words, name), aza_put_text(&home.words, src)};
  }
  home.has = false;
  AZA_EACH(g, aza_json_get(j, "gifs"))
    if ((home.has = gif_of(&home.words, g, &home.trending))) break;
  aza_arena_free(&read);
}
static Answer *answer_to(const char *what) {
  for (int i = 0; i < KEPT; i++)
    if (kept[i].what && !strcmp(kept[i].what, what)) return kept + i;
  return NULL;
}
static void found(const char *what, AzaStr json) {
  Answer *to = answer_to(what);
  if (!to)
    for (int i = 0; i < KEPT; i++)
      if (kept + i != shown && (!to || kept[i].used < to->used)) to = kept + i;
  AzaArena read = {};
  const AzaJson *all = aza_json_read(&read, json, NULL);
  aza_arena_free(&to->words);
  *to = (Answer){.used = ++clock_};
  to->what = (char *)aza_put_text(&to->words, aza_str(what));
  to->all = AZA_PUTS(&to->words, Gif, aza_json_is(all, AZA_LISTED) ? all->count + 1 : 1);
  AZA_EACH(j, all) {
    Gif g;
    bool good = gif_of(&to->words, j, &g);
    for (int i = 0; i < to->count && good; i++) good = strcmp(to->all[i].id, g.id);
    if (good) to->all[to->count++] = g;
  }
  aza_arena_free(&read);
  shown = to;
}

static void asks(void *of) {                                  // on a thread of the pool
  Ask *q = of;
  AzaBuf url = {};
  AzaAnswer a = {};
  AzaError e = {};
  aza_add_format(&url, "https://discord.com/api/v9/gifs/%s?", !q->what ? "trending" : *q->what ? "search" : "trending-gifs");
  add_language(&url);
  aza_add_byte(&url, '&'), aza_add_pair(&url, "media_format", AZA_STR("webp"));
  if (q->what) aza_add_format(&url, "&limit=%d", LIMIT);
  if (q->what && *q->what) aza_add_byte(&url, '&'), aza_add_pair(&url, "q", aza_str(q->what));
  bool came = !aza_cancelled(q->cancel) && aza_http(http, &(AzaAsk){.url = url.at, .cancel = q->cancel, .quiet_ms = 16384}, &a, &e);
  az_lock();
  if (!aza_cancelled(q->cancel) && (!q->what || q->turn == turn)) {
    char *why = q->what ? problem : home.problem;
    *why = 0;
    if (!came) strlcpy(why, "Couldn’t reach the GIF search. Check your connection", sizeof problem);
    else if (a.status != 200) snprintf(why, sizeof problem, "GIF search failed (%d)", a.status);
    else if (q->what) found(q->what, aza_all(&a.body));
    else {
      if (!home.seen || !home.count) home_from(aza_all(&a.body));   // tiles that are looked at aren't swapped for others: next time
      if (home.count) keep_set_text("gifs.home", a.body.at);
      home.came = true;
    }
    if (!q->what) home.asked = false;
    az_wake();
  }
  az_unlock();
  aza_answer_free(&a);
  aza_free(&url);
  aza_cancel_drop(q->cancel);
  free(q->what);
  free(q);
}
static void go(const char *what, uint32_t ms) {
  if (!pool) pool = aza_pool_new("gifs", 2), http = aza_http_new("CFNetwork");
  Ask *q = AZA_NEW(Ask);
  *q = (Ask){what ? strdup(what) : NULL, turn, what ? aza_cancel_hold(under_way) : NULL};
  if (ms) aza_run_later(pool, ms, asks, q);
  else aza_run(pool, asks, q);
}

void gifs_want_home(void) {
  if (home.came || home.asked) return;
  if (!home.count) {
    const char *last = keep_text("gifs.home");
    if (last) home_from(aza_str(last));
  }
  home.asked = true;
  *home.problem = 0;
  go(NULL, 0);
}
GifHome gifs_home(void) {
  home.seen |= home.count > 0;
  return (GifHome){home.kinds, home.count, home.has ? &home.trending : NULL, home.count || !*home.problem ? NULL : home.problem};
}
void gifs_want(const char *words, bool typed) {
  if (words == wanted || (words && wanted && !strcmp(words, wanted))) return;
  free(wanted);
  wanted = words ? strdup(words) : NULL;
  turn++;
  *problem = 0;
  if (under_way) aza_cancel(under_way), aza_cancel_drop(under_way), under_way = NULL;
  if (!words) return (void)(shown = NULL);
  Answer *is = answer_to(words);
  if (is) return is->used = ++clock_, (void)(shown = is);
  under_way = aza_cancel_new(NULL);
  go(words, typed ? WAITS : 0);
}
void gifs_again(void) {
  if (*home.problem) gifs_want_home();
  if (!wanted || !*problem) return;
  char *words = wanted;
  wanted = NULL;
  gifs_want(words, false);
  free(words);
}
GifsFound gifs_found(void) {
  return (GifsFound){shown ? shown->all : NULL, shown ? shown->count : 0, shown ? shown->what : NULL, *problem ? problem : NULL};
}

// What Matrix clients show, and what it is found by when somebody searches.
const char *gif_file(const Gif *g, char *out, size_t room) {
  AzaBuf b = {};
  AzaStr left = aza_str(g->title);
  bool gap = false;
  for (int n = 0; left.length && n < 96;) {
    uint32_t c = aza_take_char(&left);
    if (c < 32 || (c >= 127 && c < 160) || aza_is_space(c) || (c < 128 && strchr("\\/:*?\"<>|", (int)c))) {
      gap = b.length;
      continue;
    }
    if (gap) aza_add_byte(&b, ' '), n++;
    gap = false;
    if (n < 96) aza_add_char(&b, c), n++;
  }
  snprintf(out, room, "%.*s.webp", b.length ? (int)b.length : (int)strlen(g->id), b.length ? b.at : g->id);
  aza_free(&b);
  return out;
}
