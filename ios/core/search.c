// Finding messages: the engine's searchPage, one question at a time. What is typed while one is out is asked as soon as that is back, the last of it only: nothing waits
// for a pause in the typing, and nothing piles up behind a slow answer. Until there is a new answer the last one stays.
//
// While history still comes in, more may be found between what is shown. The engine reads one missing page for each time it is asked to, so it is asked again until
// there is more to see than before, or all of it is here; and then again when the end of the list is reached.
#include "engine.h"
#include <stdlib.h>

enum { PAGE = 64 };

struct Search {
  Found found;
  const Hit **hits;
  int room;                                                   // for so many
  char *words, **in, *who;
  int in_count;                                               // below 0: everywhere
  Sift sift;
  char *cursor;                                               // where the next page starts; NULL: more may still come in before that
  int showing;                                                // how many there were when this was asked
  bool on;                                                    // there is something to look for
  bool stale;                                                 // what is shown is the answer to the question before
  bool pending, reading;                                      // history is missing; and the question that is out waits for a page of it
  bool out, again, over;                                      // over: whoever wanted it is gone
  ChatTicket ticket;
  Search *next;
};
static Search *all;

static void turned(Search *s) {
  s->found.turn++;
  az_wake();
}
static void drop_hits(Search *s) {
  for (int i = 0; i < s->found.count; i++) aza_snap_drop(s->hits[i]);
  s->found.count = 0;
}
static void drop_question(Search *s) {
  for (int i = 0; i < s->in_count; i++) free(s->in[i]);
  free(s->in), free(s->words), free(s->who), free(s->cursor);
  s->in = NULL, s->words = s->who = s->cursor = NULL, s->in_count = -1;
}
static void clear(Search *s) {
  drop_hits(s);
  s->on = s->stale = s->pending = s->again = false;
  s->found.more = s->found.looking = s->found.arriving = s->found.failed = false;
}
static void account_ended(void) {
  for (Search *s = all; s; s = s->next) {
    clear(s);
    drop_question(s);
    turned(s);
  }
}

// ---- an answer

typedef struct { const Hit **hits; int count; bool more, pending; char *cursor; } Page;
static const char *text_in(AzaArena *arena, AzaStr s) { return s.at ? aza_put_text(arena, s) : NULL; }
static const Hit *hit_of(const Rows *r, uint32_t i) {
  AzaArena *arena;
  Hit *h = aza_snap_with_arena(sizeof *h, &arena);
  h->event = aza_put_text(arena, rows_str(r, i, 0));
  h->room = aza_put_text(arena, rows_str(r, i, 1));
  h->who = aza_put_text(arena, rows_str(r, i, 2));
  h->name = text_in(arena, rows_str(r, i, 3));
  h->face = text_in(arena, rows_str(r, i, 4));
  h->at = rows_int(r, i, 5);
  h->text = aza_put_text(arena, rows_str(r, i, 6));
  Rows emotes = rows_list(r, i, 7);
  if (emotes.count) {
    const char *(*put)[2] = aza_put(arena, aza_times(emotes.count, sizeof *put));
    for (uint32_t k = 0; k < emotes.count; k++) {
      AzaStr code = rows_str(&emotes, k, 0), address = rows_str(&emotes, k, 1);
      if (code.length && address.length) put[h->emote_count][0] = aza_put_text(arena, code), put[h->emote_count++][1] = aza_put_text(arena, address);
    }
    h->emotes = put;
  }
  return h;
}
static Page page_of(const ChatBytes *bytes) {
  Page p = {};
  RowsUpdate u = rows_update(bytes);
  for (RowsChange c; rows_next(&u, &c);) {
    if (c.view == 0) {
      p.hits = aza_alloc_many((size_t)c.rows.count + 1, sizeof *p.hits);
      for (uint32_t i = 0; i < c.rows.count; i++) p.hits[p.count++] = hit_of(&c.rows, i);
      if (c.rows.count) p.cursor = aza_text(rows_str(&c.rows, c.rows.count - 1, 8));
    } else if (c.view == 1 && c.rows.count) p.more = rows_int(&c.rows, 0, 0), p.pending = rows_int(&c.rows, 0, 1);
    else if (c.view == 2)
      for (uint32_t i = 0; i < c.rows.count && i < (uint32_t)p.count; i++) {
        Hit *h = (Hit *)p.hits[i];                            // nobody else has it yet
        char *still = aza_text(rows_str(&c.rows, i, 0));
        if (!still) continue;
        char *kept = aza_snap_new(strlen(still) + 1, NULL);
        strcpy(kept, still);
        free(still);
        h->still = kept;
        aza_snap_also(h, kept);                               // which has it from here
      }
  }
  return p;
}
static bool same_text(const char *a, const char *b) { return a == b || (a && b && !strcmp(a, b)); }
static bool same_hit(const Hit *a, const Hit *b) {
  return a->at == b->at && !strcmp(a->event, b->event) && !strcmp(a->text, b->text) && same_text(a->name, b->name) && same_text(a->face, b->face) && same_text(a->still, b->still);
}

// What was found before and is found again is the same thing: whoever drew it needn't lay it out again.
static void keep_known(Search *s, Page *p) {
  if (!s->found.count || !p->count) return;
  uint32_t room = 64;
  while (room < (uint32_t)s->found.count * 2) room *= 2;
  int *at = aza_alloc_many(room, sizeof *at);
  for (int i = 0; i < s->found.count; i++) {
    uint32_t k = (uint32_t)aza_hash(aza_str(s->hits[i]->event)) & (room - 1);
    while (at[k]) k = (k + 1) & (room - 1);
    at[k] = i + 1;
  }
  for (int i = 0; i < p->count; i++)
    for (uint32_t k = (uint32_t)aza_hash(aza_str(p->hits[i]->event)) & (room - 1); at[k]; k = (k + 1) & (room - 1)) {
      const Hit *was = s->hits[at[k] - 1];
      if (!same_hit(was, p->hits[i])) continue;
      aza_snap_drop(p->hits[i]);
      p->hits[i] = aza_snap_hold(was);
      break;
    }
  free(at);
}

static void go(Search *s, bool reads);
static void answered(void *of, const char *problem, const ChatBytes *bytes) {
  Search *s = of;
  Page p = problem || !bytes ? (Page){} : page_of(bytes);     // before the lock: it takes nothing of anybody's
  az_lock();
  s->out = false;
  if (s->over) {
    drop_hits(s);
    drop_question(s);
    free(s->hits);
    free(s);
    goto done;
  }
  if (s->again || !s->on) {                                   // something else is wanted by now
    bool on = s->again && s->on;
    s->again = false;
    if (on) go(s, false);
    goto done;
  }
  if (problem) {
    s->found.looking = false;
    s->found.failed = true;
    turned(s);
    goto done;
  }
  bool after = s->cursor && !s->stale;                        // a page more, below the others; else all of it anew
  if (!after) keep_known(s, &p), drop_hits(s);
  if (s->found.count + p.count > s->room) {
    s->room = s->found.count + p.count + PAGE;
    s->hits = aza_grow(s->hits, aza_times((size_t)s->room, sizeof *s->hits));
  }
  for (int i = 0; i < p.count; i++) s->hits[s->found.count++] = p.hits[i];
  s->found.hits = s->hits;
  p.count = 0;
  if (p.cursor || !after) {
    free(s->cursor);
    s->cursor = p.cursor;
    p.cursor = NULL;
  }
  s->stale = false;
  s->pending = s->found.arriving = p.pending;
  if (p.pending && s->found.count <= s->showing) go(s, true);
  else s->found.looking = false, s->found.more = p.more;
  turned(s);
done:
  az_unlock();
  for (int i = 0; i < p.count; i++) aza_snap_drop(p.hits[i]);
  free(p.hits);
  free(p.cursor);
}

// ---- a question

static void go(Search *s, bool reads) {
  s->found.looking = true;
  s->found.failed = false;
  if (s->out) {
    s->again = true;
    if (s->reading) ask_cancel(s->ticket);                   // that one may wait for the network; the others are back in a moment
    return;
  }
  if (!reads) s->showing = s->stale ? 0 : s->found.count;
  AzaBuf buf = {};
  AzaJsonOut out = {.buf = &buf};
  aza_json_open(&out);
  aza_json_key(&out, "term"), aza_json_put_text(&out, s->words);
  aza_json_key(&out, "limit"), aza_json_put_int(&out, PAGE);
  if (s->in_count >= 0) {
    aza_json_key(&out, "roomIds");
    aza_json_open_list(&out);
    for (int i = 0; i < s->in_count; i++) aza_json_put_text(&out, s->in[i]);
    aza_json_close_list(&out);
  }
  if (s->cursor && !s->stale) aza_json_key(&out, "before"), aza_json_put_text(&out, s->cursor);
  aza_json_key(&out, "showing"), aza_json_put_int(&out, s->showing);
  s->reading = reads || s->pending;
  aza_json_key(&out, "advance"), aza_json_put_bool(&out, s->reading);
  if (s->who) aza_json_key(&out, "sender"), aza_json_put_text(&out, s->who);
  if (s->sift.from > 0) aza_json_key(&out, "from"), aza_json_put_int(&out, s->sift.from);
  if (s->sift.to > 0) aza_json_key(&out, "to"), aza_json_put_int(&out, s->sift.to);
  if (s->sift.kinds) {
    static const char *names[] = {"photo", "link", "file", "voice"};
    aza_json_key(&out, "kinds");
    aza_json_open_list(&out);
    for (int i = 0; i < 4; i++)
      if (s->sift.kinds >> i & 1) aza_json_put_text(&out, names[i]);
    aza_json_close_list(&out);
  }
  aza_json_close(&out);
  s->out = true;
  s->ticket = ask_list("searchPage", buf.at, answered, s);
  aza_free(&buf);
}

static bool same_question(const Search *s, const char *words, const char *const *in, int n, const Sift *w) {
  if (!s->on || strcmp(s->words, words) || s->in_count != n || !same_text(s->who, w->who) || s->sift.from != w->from || s->sift.to != w->to || s->sift.kinds != w->kinds) return false;
  for (int i = 0; i < n; i++)
    if (strcmp(s->in[i], in[i])) return false;
  return true;
}
void search_sift(Search *s, const char *typed, const char *const *in, int in_count, const Sift *sift) {
  Sift none = {}, w = sift ? *sift : none;
  char *words = aza_text(aza_trim(typed ? aza_str(typed) : AZA_STR("")));
  int n = in ? in_count : -1;
  if (same_question(s, words, in, n, &w)) return free(words);
  bool some = (*words || w.who || w.from || w.to || w.kinds) && n;
  if (!some) {
    free(words);
    if (!s->on && !s->found.count) return;
    clear(s);
    if (s->out && s->reading) ask_cancel(s->ticket);
    return turned(s);
  }
  char *who = w.who ? strdup(w.who) : NULL, **rooms = n > 0 ? aza_alloc_many((size_t)n, sizeof *rooms) : NULL;
  for (int i = 0; i < n; i++) rooms[i] = strdup(in[i]);       // they may be the ones that are here
  drop_question(s);
  s->words = words, s->who = who, s->in = rooms, s->in_count = n;
  s->sift = w;
  s->sift.who = s->who;
  s->on = s->stale = true;
  s->pending = s->found.more = false;
  go(s, false);
}
void search_for(Search *s, const char *words, const char *const *in, int in_count) { search_sift(s, words, in, in_count, NULL); }
void search_more(Search *s) {
  if (s->on && !s->found.looking && (s->found.more || s->found.failed)) go(s, false);
}
const Found *search_found(const Search *s) { return &s->found; }

Search *search_new(void) {
  static bool told;
  if (!told) told = true, when_ended(account_ended);
  Search *s = aza_alloc(sizeof *s);
  s->in_count = -1;
  s->next = all;
  return all = s;
}
void search_free(Search *s) {
  if (!s) return;
  for (Search **at = &all; *at; at = &(*at)->next)
    if (*at == s) {
      *at = s->next;
      break;
    }
  if (s->out) {                                               // it goes once its answer is back
    s->over = true;
    return ask_cancel(s->ticket);
  }
  drop_hits(s);
  drop_question(s);
  free(s->hits);
  free(s);
}
