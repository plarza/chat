// Who and what there is to write to: people from the chats you have, at once; those the server knows, as it answers; and the chat an address or a link leads to.
#include "chat.h"
#include "unicode.h"
#include <stdio.h>
#include <stdlib.h>

// ==== letters ======================================================================================

typedef AZA_LIST(uint32_t) Letters;
typedef struct { Letters is; struct { int *items; size_t count, room; } at; } Folded;   // `at`: where in the text each letter began
static void folds(Folded *f, uint32_t c, int at) {
#define PUT(l) do { AZA_PUSH(&f->is, l); AZA_PUSH(&f->at, at); } while (0)
  if (c < 0x80) {
    PUT(c >= 'A' && c <= 'Z' ? c + 32 : c);
    return;
  }
  uint32_t parts[18], low[3];
  size_t n = aza_decompose(c, parts);
  for (size_t i = 0; i < n; i++) {
    if (aza_is_mark(parts[i])) continue;
    size_t m = aza_lower(parts[i], low);
    for (size_t k = 0; k < m; k++) {                          // as the store's index has them (aza-store's text.rs)
      switch (low[k]) {
      case 0xDF: PUT('s'); PUT('s'); break;
      case 0xE6: PUT('a'); PUT('e'); break;
      case 0x153: PUT('o'); PUT('e'); break;
      case 0xFE: PUT('t'); PUT('h'); break;
      case 0xF8: PUT('o'); break;
      case 0x111: case 0xF0: PUT('d'); break;
      case 0x142: PUT('l'); break;
      case 0x131: PUT('i'); break;
      case 0x3C2: PUT(0x3C3); break;
      case 0x640: break;
      default: if (!aza_is_mark(low[k])) PUT(low[k]);
      }
    }
  }
#undef PUT
}
static Folded folded(AzaStr s) {
  Folded f = {};
  for (AzaStr rest = s; rest.length;) {
    int at = (int)(rest.at - s.at);
    folds(&f, aza_take_char(&rest), at);
  }
  AZA_PUSH(&f.at, (int)s.length);
  return f;
}
static void unfold(Folded *f) { free(f->is.items), free(f->at.items); }

int words_in(const char *text, const char *words, int (*out)[2], int most) {
  if (!text || !words) return -1;
  Folded t = folded(aza_str(text)), w = folded(aza_str(words));
  int n = 0;
  bool all = true;
  for (size_t from = 0; from < w.is.count && all;) {
    if (aza_is_space(w.is.items[from])) {
      from++;
      continue;
    }
    size_t to = from;
    while (to < w.is.count && !aza_is_space(w.is.items[to])) to++;
    size_t long_ = to - from;
    bool any = false;
    for (size_t i = 0; i + long_ <= t.is.count; i++) {
      if (memcmp(t.is.items + i, w.is.items + from, long_ * sizeof *t.is.items)) continue;
      any = true;
      int a = t.at.items[i], b = t.at.items[i + long_];
      if (b <= a) {                                           // half of what one letter was folded into: all of it
        size_t k = i + long_;
        while (k < t.is.count && t.at.items[k] <= a) k++;
        b = t.at.items[k];
      }
      i += long_ - 1;
      if (n < most) out[n][0] = a, out[n++][1] = b;
    }
    all = any;
    from = to;
  }
  unfold(&t), unfold(&w);
  if (!all) return -1;
  for (int i = 1; i < n; i++)
    for (int k = i; k > 0 && out[k][0] < out[k - 1][0]; k--) {
      int a = out[k][0], b = out[k][1];
      out[k][0] = out[k - 1][0], out[k][1] = out[k - 1][1], out[k - 1][0] = a, out[k - 1][1] = b;
    }
  int kept = 0;
  for (int i = 0; i < n; i++)
    if (kept && out[i][0] <= out[kept - 1][1]) out[kept - 1][1] = out[i][1] > out[kept - 1][1] ? out[i][1] : out[kept - 1][1];
    else out[kept][0] = out[i][0], out[kept++][1] = out[i][1];
  return kept;
}

// ==== addresses ====================================================================================

static bool spaced(AzaStr s) {
  for (AzaStr rest = s; rest.length;)
    if (aza_is_space(aza_take_char(&rest))) return true;
  return false;
}
static bool put(char *to, size_t room, AzaStr s) {
  if (!s.length || s.length >= room) return false;            // cut short it would be another one
  memcpy(to, s.at, s.length);
  to[s.length] = 0;
  return true;
}
// "@mira:aza.network" itself. A chat's id may have no server in it (room version 12); a name always has.
static bool address_is(AzaStr s, Address *out) {
  if (s.length < 2 || spaced(s) || !strchr("@#!", *s.at)) return false;
  ptrdiff_t colon = aza_find(s, AZA_STR(":"));
  if (*s.at != '!' && (colon < 2 || (size_t)colon + 1 >= s.length)) return false;
  if (*s.at == '!' && colon < 0 && s.length < 32) return false;
  if (!put(out->is, sizeof out->is, s)) return false;
  out->kind = *s.at == '@' ? ADDRESS_USER : ADDRESS_ROOM;
  return true;
}
static void vias(AzaStr query, Address *out) {
  while (query.length && out->vias < 4) {
    AzaStr one = aza_split(&query, AZA_STR("&"));
    if (!aza_starts(one, AZA_STR("via="))) continue;
    AzaBuf plain = {};
    aza_from_url(&plain, aza_from(one, 4));
    if (put(out->via[out->vias], sizeof *out->via, aza_all(&plain))) out->vias++;
    aza_free(&plain);
  }
}
bool address_in(const char *typed, Address *out) {
  *out = (Address){};
  AzaStr s = aza_trim(aza_str(typed));
  if (address_is(s, out)) return true;
  bool link = false, uri = aza_starts(s, AZA_STR("matrix:"));
  static const char *heads[] = {"https://matrix.to/#/", "http://matrix.to/#/", "matrix.to/#/", "https://matrix.to/%23/"};
  for (int i = 0; i < 4 && !link && !uri; i++)
    if (aza_starts(s, aza_str(heads[i]))) link = true, s = aza_from(s, strlen(heads[i]));
  if (uri) s = aza_from(s, 7);
  if (!link && !uri) return false;
  AzaStr query = s, path = aza_split(&query, AZA_STR("?"));
  AzaBuf plain = {}, event = {};
  if (uri) {                                                  // matrix:u/mira:aza.network, matrix:r/cats:aza.network, matrix:roomid/id:server/e/event
    AzaStr kind = aza_split(&path, AZA_STR("/"));
    const char *sign = aza_same(kind, AZA_STR("u")) ? "@" : aza_same(kind, AZA_STR("r")) ? "#" : aza_same(kind, AZA_STR("roomid")) ? "!" : NULL;
    if (sign) aza_add_text(&plain, sign);
    aza_from_url(&plain, aza_split(&path, AZA_STR("/")));
    if (aza_same(aza_split(&path, AZA_STR("/")), AZA_STR("e"))) aza_add_text(&event, "$");
  } else aza_from_url(&plain, aza_split(&path, AZA_STR("/")));
  AzaStr said = aza_split(&path, AZA_STR("/"));
  if (said.length && (!uri || event.length)) aza_from_url(&event, said);
  bool is = address_is(aza_all(&plain), out);
  if (is && event.length && *event.at == '$') put(out->event, sizeof out->event, aza_all(&event));
  if (is) vias(query, out);
  aza_free(&plain), aza_free(&event);
  if (!is) *out = (Address){};
  return is;
}

// "?via=a&via=b", after a path.
static void add_vias(AzaBuf *path, const Address *a, const char *name) {
  for (int i = 0; i < a->vias; i++) {
    aza_add_format(path, "%s%s=", i ? "&" : "?", name);
    aza_add_url(path, aza_str(a->via[i]));
  }
}
void directory_join(const Address *a, Answered done, void *of) {
  AzaBuf buf = {};
  AzaJsonOut out = {.buf = &buf};
  aza_json_open(&out);
  aza_json_key(&out, "idOrAlias"), aza_json_put_text(&out, a->is);
  aza_json_key(&out, "via");
  aza_json_open_list(&out);
  for (int i = 0; i < a->vias; i++) aza_json_put_text(&out, a->via[i]);
  aza_json_close_list(&out);
  aza_json_close(&out);
  ask("joinRoom", buf.at, done, of);
  aza_free(&buf);
}

// ==== the directory ================================================================================

enum { KNOWN = 32, ASKED = 32, OPEN = 16 };
typedef struct { const Listing **items; size_t count, room; } Several;
struct Directory {
  Listings found;
  Several all, known, people, chats;                          // `all` is the others, one after the other
  char *typed;
  Address address;
  int out;                                                    // questions that are out
  bool asks, again, over;                                     // asks: about `typed`, or what it was when they were sent
  uint64_t question;
  Directory *next;
};
static Directory *directories;

static void drop_several(Several *s) {
  for (size_t i = 0; i < s->count; i++) aza_snap_drop(s->items[i]);
  s->count = 0;
}
static const char *kept(AzaArena *arena, const char *s) { return s && *s ? aza_put_text(arena, aza_str(s)) : NULL; }
static const Listing *listing(Listing of) {
  AzaArena *arena;
  Listing *l = aza_snap_with_arena(sizeof *l, &arena);
  *l = of;
  l->id = aza_put_text(arena, aza_str(of.id));
  l->name = kept(arena, of.name), l->face = kept(arena, of.face), l->topic = kept(arena, of.topic), l->alias = kept(arena, of.alias);
  if (!l->name) {                                             // somebody without a name yet: the first part of the address
    AzaStr rest = aza_from(aza_str(of.id), of.person);
    l->name = aza_put_text(arena, of.person ? aza_split(&rest, AZA_STR(":")) : aza_str(of.alias ? of.alias : of.id));
  }
  return l;
}
static bool has(const Several *s, const char *id) {
  for (size_t i = 0; i < s->count; i++)
    if (!strcmp(s->items[i]->id, id)) return true;
  return false;
}
static void gather(Directory *d) {
  drop_several(&d->all);
  const Several *from[] = {&d->known, &d->people, &d->chats};
  for (int k = 0; k < 3; k++)
    for (size_t i = 0; i < from[k]->count; i++)
      if (!has(&d->all, from[k]->items[i]->id)) AZA_PUSH(&d->all, (const Listing *)aza_snap_hold(from[k]->items[i]));
  d->found.all = d->all.items;
  d->found.count = (int)d->all.count;
  d->found.looking = d->out > 0;
  d->found.turn++;
  az_wake();
}

// Those you have a chat of two with, the one you wrote with last first.
static void know(Directory *d) {
  drop_several(&d->known);
  const char *me = you()->id, *typed = d->typed ? d->typed : "";
  if (d->address.kind == ADDRESS_USER && !(me && !strcmp(me, d->address.is))) {   // anyone can be written to by their address, found or not
    const char *name = NULL, *face = NULL;
    Section s[4];
    for (int i = 0, n = rooms_sections(NULL, s); i < n && !name; i++)
      for (int k = 0; k < s[i].count && !name; k++)
        if (s[i].rooms[k]->with && !strcmp(s[i].rooms[k]->with, d->address.is)) name = s[i].rooms[k]->name, face = s[i].rooms[k]->face;
    AZA_PUSH(&d->known, listing((Listing){.id = d->address.is, .name = name, .face = face, .person = true, .members = -1}));
  }
  Section s[4];
  int marks[16][2];
  const Chat *near[KNOWN];
  int n = 0, sections = rooms_sections(NULL, s);
  for (int i = 0; i < sections; i++) {
    if (s[i].group == GROUP_INVITES) continue;
    for (int k = 0; k < s[i].count; k++) {
      const Chat *r = s[i].rooms[k];
      if (!r->dm || !r->with || (me && !strcmp(r->with, me)) || (*typed && words_in(r->name, typed, marks, 16) < 0 && words_in(r->with, typed, marks, 16) < 0)) continue;
      int at = n;                                             // pinned or not, the latest first
      while (at > 0 && near[at - 1]->latest.at < r->latest.at) at--;
      if (at >= KNOWN) continue;
      if (n < KNOWN) n++;
      memmove(near + at + 1, near + at, (size_t)(n - 1 - at) * sizeof *near);
      near[at] = r;
    }
  }
  for (int i = 0; i < n; i++)
    if (!has(&d->known, near[i]->with)) AZA_PUSH(&d->known, listing((Listing){.id = near[i]->with, .name = near[i]->name, .face = near[i]->face, .person = true, .members = -1}));
}

typedef struct { Directory *of; uint64_t question; char *alias; } Asked;
static void ask_all(Directory *d);
static Directory *back(Asked *a, bool *stale) {               // one question is; NULL: nobody wants it any more
  Directory *d = a->of;
  *stale = a->question != d->question;
  free(a->alias);
  free(a);
  d->out--;
  if (d->out) return d->over ? NULL : d;
  if (d->over) {
    free(d);
    return NULL;
  }
  if (d->again) d->again = false, ask_all(d);
  return d;
}
static Asked *asked(Directory *d) {
  Asked *a = AZA_NEW(Asked);
  *a = (Asked){.of = d, .question = d->question};
  d->out++;
  return a;
}

static void people_came(void *of, const char *problem, const ChatBytes *bytes) {
  Several came = {};
  if (!problem && bytes) {
    RowsUpdate u = rows_update(bytes);
    for (RowsChange c; rows_next(&u, &c);)
      for (uint32_t i = 0; c.view == 0 && i < c.rows.count; i++) {
        char *id = aza_text(rows_str(&c.rows, i, 0)), *name = aza_text(rows_str(&c.rows, i, 1)), *face = aza_text(rows_str(&c.rows, i, 2));
        if (id && *id) AZA_PUSH(&came, listing((Listing){.id = id, .name = name, .face = face, .person = true, .members = -1}));
        free(id), free(name), free(face);
      }
  }
  az_lock();
  bool stale;
  Directory *d = back(of, &stale);
  if (d && !stale) {
    drop_several(&d->people);
    for (size_t i = 0; i < came.count; i++)
      if (!you()->id || strcmp(came.items[i]->id, you()->id)) AZA_PUSH(&d->people, (const Listing *)aza_snap_hold(came.items[i]));
  }
  if (d) gather(d);
  az_unlock();
  drop_several(&came);
  free(came.items);
}
static const Listing *listing_of(const AzaJson *a) {          // of the public ones, or a summary: they say it alike
  AzaStr rule = aza_json_str_at(a, "join_rule");
  AzaStr id = aza_json_str_at(a, "room_id");
  if (!id.length) return NULL;
  return listing((Listing){.id = id.at, .name = aza_json_str_at(a, "name").at, .face = aza_json_str_at(a, "avatar_url").at, .topic = aza_json_str_at(a, "topic").at,
                           .alias = aza_json_str_at(a, "canonical_alias").at, .members = (int)aza_json_int(aza_json_get(a, "num_joined_members"), -1),
                           .space = aza_same(aza_json_str_at(a, "room_type"), AZA_STR("m.space")), .knock = aza_starts(rule, AZA_STR("knock"))});
}
static void chats_came(void *of, const char *problem, const AzaJson *answer) {
  bool stale;
  Directory *d = back(of, &stale);
  if (!d) return;
  if (!stale && !problem) {
    drop_several(&d->chats);
    AZA_EACH(one, aza_json_get(answer, "chunk")) {
      const Listing *l = listing_of(one);
      if (l) AZA_PUSH(&d->chats, l);
    }
  }
  gather(d);
}
static void alias_came(void *of, const char *problem, const AzaJson *answer) {
  char *alias = ((Asked *)of)->alias;
  ((Asked *)of)->alias = NULL;
  bool stale;
  Directory *d = back(of, &stale);
  AzaStr id = aza_json_str_at(answer, "room_id");
  if (d && !stale && !problem && id.length) {
    drop_several(&d->chats);
    AZA_PUSH(&d->chats, listing((Listing){.id = id.at, .alias = alias, .members = -1}));
  }
  if (d) gather(d);
  free(alias);
}
static void summary_came(void *of, const char *problem, const AzaJson *answer) {
  Directory *d = ((Asked *)of)->of;
  bool stale = ((Asked *)of)->question != d->question;
  const Listing *l = problem || stale ? NULL : listing_of(answer);
  if (!stale && !d->over && !l && *d->address.is == '#') {    // a server that has no summaries, or has none for us: is there such a chat at all?
    AzaBuf path = {};
    aza_add_text(&path, "/_matrix/client/v3/directory/room/");
    aza_add_url(&path, aza_str(d->address.is));
    Asked *next = asked(d);
    next->alias = strdup(d->address.is);
    ask_server("GET", path.at, NULL, alias_came, next);
    aza_free(&path);
  } else if (!stale && !d->over) {
    if (!l) l = listing((Listing){.id = d->address.is, .members = -1});   // an id is as good as the chat: one can always try
    drop_several(&d->chats);
    AZA_PUSH(&d->chats, l);
    l = NULL;
  }
  aza_snap_drop(l);
  if ((d = back(of, &stale))) gather(d);
}

static void ask_all(Directory *d) {
  d->question++;
  if (d->address.kind == ADDRESS_ROOM) {
    AzaBuf path = {};
    aza_add_text(&path, "/_matrix/client/v1/room_summary/");
    aza_add_url(&path, aza_str(d->address.is));
    add_vias(&path, &d->address, "via");
    ask_server("GET", path.at, NULL, summary_came, asked(d));
    aza_free(&path);
    return;
  }
  const char *term = d->address.kind == ADDRESS_USER ? d->address.is : d->typed;
  char *json = json_of("{s:s,s:i}", "term", term, "limit", (int64_t)ASKED);
  ask_list("searchUsers", json, people_came, asked(d));
  free(json);
  if (d->address.kind == ADDRESS_USER || aza_count_chars(aza_str(d->typed)) < 2) return;
  AzaBuf buf = {};
  AzaJsonOut out = {.buf = &buf};
  aza_json_open(&out);
  aza_json_key(&out, "limit"), aza_json_put_int(&out, OPEN);
  aza_json_key(&out, "filter");
  aza_json_open(&out);
  aza_json_key(&out, "generic_search_term"), aza_json_put_text(&out, d->typed);
  aza_json_close(&out);
  aza_json_close(&out);
  ask_server("POST", "/_matrix/client/v3/publicRooms", buf.at, chats_came, asked(d));
  aza_free(&buf);
}

void directory_for(Directory *d, const char *typed) {
  char *now = aza_text(aza_trim(typed ? aza_str(typed) : AZA_STR("")));
  if (d->typed && !strcmp(d->typed, now)) return free(now);
  free(d->typed);
  d->typed = now;
  address_in(now, &d->address);
  know(d);
  // What the server said of the letters before stays where it still fits.
  Several *old[] = {&d->people, &d->chats};
  int marks[16][2];
  for (int k = 0; k < 2; k++) {
    size_t n = 0;
    for (size_t i = 0; i < old[k]->count; i++) {
      const Listing *l = old[k]->items[i];
      bool fits = *now && !d->address.kind && (words_in(l->name, now, marks, 16) >= 0 || words_in(l->person ? l->id : l->alias, now, marks, 16) >= 0);
      if (fits) old[k]->items[n++] = l;
      else aza_snap_drop(l);
    }
    old[k]->count = n;
  }
  d->again = false;
  if (!*now) d->question++;                                   // whatever is on its way isn't wanted
  else if (d->out) d->again = true, d->question++;            // one at a time: the last that was typed, once these are back
  else ask_all(d);
  gather(d);
}
const Listings *directory_found(const Directory *d) { return &d->found; }

static void forget(Directory *d) {
  drop_several(&d->all), drop_several(&d->known), drop_several(&d->people), drop_several(&d->chats);
  free(d->typed);
  d->typed = NULL;
  d->address = (Address){};
  d->again = false;
  d->question++;
  d->found = (Listings){.turn = d->found.turn + 1};
}
static void account_ended(void) {
  for (Directory *d = directories; d; d = d->next) forget(d);
  az_wake();
}
Directory *directory_new(void) {
  static bool told;
  if (!told) told = true, when_ended(account_ended);
  Directory *d = AZA_NEW(Directory);
  d->next = directories;
  return directories = d;
}
void directory_free(Directory *d) {
  if (!d) return;
  for (Directory **at = &directories; *at; at = &(*at)->next)
    if (*at == d) {
      *at = d->next;
      break;
    }
  forget(d);
  free(d->all.items), free(d->known.items), free(d->people.items), free(d->chats.items);
  d->all = d->known = d->people = d->chats = (Several){};
  if (d->out) d->over = true;
  else free(d);
}
