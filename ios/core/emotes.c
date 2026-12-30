// Custom emoji and stickers: packs of pictures as MSC2545 has them, and as the web app keeps them. Yours lie in your account's data, a room's in its state, and your
// account says which rooms' you use everywhere.
//
// What a chat offers is yours, then its own, then those; read from the engine's store, so it is there before anybody looks. Changing yours: each change shows at once,
// goes out after the one before it, and is made to what the server has by then, never to what this phone last heard: else it would undo what another device did.
#include "emoji.h"
#include "session.h"
#include <stdlib.h>

#define USER "im.ponies.user_emotes"
#define PACK "im.ponies.room_emotes"
#define EVERYWHERE "im.ponies.emote_rooms"
enum { PLACES = 32 };

typedef struct { EmotePack pack; const char *json; bool named; } Pack;   // counted. json: what it was made of, so that the same isn't another one; named: by itself
typedef struct { const Pack **items; size_t count, room; } Packs;
typedef struct { char *id; Packs own; bool known; uint64_t asked, turn; EmotePack *list; int list_n; } Place;
typedef struct Every { char *room, *key; const Pack *pack; bool gone; struct Every *next; } Every;
typedef enum { DOC_USER, DOC_ROOMS, DOCS } Doc;
static const char *const doc_name[DOCS] = {USER, EVERYWHERE};
typedef enum { ADDS, RENAMES, USES, REMOVES, LEAVES } Kind;
typedef struct Edit { Kind kind; AzaArena words; const char *code, *to, *url, *path, *mime; EmoteUse use; int w, h; int64_t bytes; struct Edit *next; } Edit;   // LEAVES: code is the room, to its pack's key
typedef struct Sent { char *url, *path; struct Sent *next; } Sent;

static Place places[PLACES];
static Every *every;                                          // the rooms' packs that are used everywhere, in your account's order
static char *docs[DOCS];                                      // as they were last heard of; NULL: not yet
static const Pack *mine, *offered;                            // yours: all of it, and what of it is on the server
static Edit *edits;                                           // still to go out, oldest first; the first is on its way while `going`
static bool going;
static uint64_t turn = 1, clock_ = 1;
static uint32_t of_account;                                   // what this is about
static Sent *sent;

uint64_t emotes_turn(void) { return turn; }
static void changed(void) {
  turn++;
  az_wake();
}

// ---- reading a pack

static int by_code(const void *a, const void *b) { return strcmp(((const Emote *)a)->code, ((const Emote *)b)->code); }
static int size_in(const AzaJson *info, const char *what) {
  int64_t n = aza_json_int(aza_json_get(info, what), 0);
  return n > 0 && n <= INT32_MAX ? (int)n : 0;
}
static int used_as(const AzaJson *usage) {                    // 0: it isn't said. A list of nothing is anything
  if (!aza_json_is(usage, AZA_LISTED)) return 0;
  int use = 0, n = 0;
  AZA_EACH(u, usage) {
    AzaStr s = aza_json_str(u);
    n++;
    use |= aza_same(s, AZA_STR("emoticon")) ? EMOTE_EMOJI : aza_same(s, AZA_STR("sticker")) ? EMOTE_STICKER : 0;
  }
  return n ? use | 4 : EMOTE_BOTH;                            // 4: it was said, whatever it was
}
static const Pack *pack_of(const char *id, const char *name, AzaStr json, bool all) {   // all: those too that are only on this phone
  AzaArena *a;
  Pack *p = aza_snap_with_arena(sizeof *p, &a);
  p->json = aza_put_text(a, json);
  const AzaJson *c = aza_json_read(a, json, NULL), *pack = aza_json_get(c, "pack"), *images = aza_json_get(c, "images");
  AzaStr own = aza_json_str(aza_json_get(pack, "display_name"));
  int usual = used_as(aza_json_get(pack, "usage")), n = 0;
  Emote *out = AZA_PUTS(a, Emote, aza_json_is(images, AZA_OBJECT) ? images->count + 1 : 1);
  if (aza_json_is(images, AZA_OBJECT)) AZA_EACH(j, images) {
    const AzaJson *info = aza_json_get(j, "info");
    const char *url = aza_json_str(aza_json_get(j, "url")).at;
    if (!url || !j->key.length || (!all && !strncmp(url, "file:", 5))) continue;
    int use = used_as(aza_json_get(j, "usage"));
    int64_t bytes = aza_json_int(aza_json_get(info, "size"), 0);
    if (!use) use = usual ? usual : EMOTE_BOTH;
    out[n++] = (Emote){.code = aza_put_text(a, j->key), .url = url, .body = aza_json_str(aza_json_get(j, "body")).at, .mime = aza_json_str(aza_json_get(info, "mimetype")).at,
                       .w = size_in(info, "w"), .h = size_in(info, "h"), .bytes = bytes > 0 ? bytes : 0,
                       .emoji = use & EMOTE_EMOJI, .sticker = use & EMOTE_STICKER};
  }
  qsort(out, (size_t)n, sizeof *out, by_code);
  p->named = own.length;
  p->pack = (EmotePack){aza_put_text(a, aza_str(id)), own.length ? own.at : aza_put_text(a, aza_str(name)), out, n};
  return p;
}
static bool put(const Pack **at, const char *id, const char *name, AzaStr json, bool all) {
  if (*at && !strcmp((*at)->pack.id, id) && aza_same(aza_str((*at)->json), json)) return false;
  const Pack *was = *at;
  *at = pack_of(id, name, json, all);
  let_go(was);
  return true;
}
static AzaBuf written(const AzaJson *j) {                     // "{}" for what isn't there
  AzaBuf b = {};
  AzaJsonOut o = {&b, false};
  if (aza_json_is(j, AZA_OBJECT)) aza_json_put(&o, j);
  else aza_add_text(&b, "{}");
  return b;
}

// ---- your changes, made to a document

static void put_image(AzaJsonOut *o, const AzaJson *j, const Edit *e) {
  if (!aza_json_is(j, AZA_OBJECT)) return aza_json_put(o, j);
  aza_json_open(o);
  AZA_EACH(k, j) {
    if (e->kind == USES && aza_same(k->key, AZA_STR("usage"))) continue;
    aza_json_key_str(o, k->key);
    if (e->kind == RENAMES && aza_same(k->key, AZA_STR("body")) && aza_same(aza_json_str(k), aza_str(e->code))) aza_json_put_text(o, e->to);
    else aza_json_put(o, k);
  }
  if (e->kind == USES) {
    aza_json_key(o, "usage");
    aza_json_open_list(o);
    if (e->use & EMOTE_EMOJI) aza_json_put_text(o, "emoticon");
    if (e->use & EMOTE_STICKER) aza_json_put_text(o, "sticker");
    aza_json_close_list(o);
  }
  aza_json_close(o);
}
static void put_images(AzaJsonOut *o, const AzaJson *images, const Edit *e) {
  // Never over one that was added elsewhere meanwhile.
  bool clash = e->kind == RENAMES && aza_json_get(images, e->to);
  AzaStr code = aza_str(e->code);
  aza_json_open(o);
  if (aza_json_is(images, AZA_OBJECT)) AZA_EACH(j, images) {
    bool it = aza_same(j->key, code) && !clash;
    if (it && (e->kind == REMOVES || e->kind == ADDS)) continue;
    aza_json_key_str(o, it && e->kind == RENAMES ? aza_str(e->to) : j->key);
    if (it) put_image(o, j, e);
    else aza_json_put(o, j);
  }
  if (e->kind == ADDS) {
    aza_json_key(o, e->code);
    aza_json_open(o);
    aza_json_key(o, "url");
    if (e->url) aza_json_put_text(o, e->url);
    else {
      AzaBuf f = {};
      aza_add_format(&f, "file:%s", e->path);
      aza_json_put_text(o, f.at);
      aza_free(&f);
    }
    aza_json_key(o, "info");
    aza_json_open(o);
    aza_json_key(o, "mimetype"), aza_json_put_text(o, e->mime);
    aza_json_key(o, "w"), aza_json_put_int(o, e->w);
    aza_json_key(o, "h"), aza_json_put_int(o, e->h);
    aza_json_key(o, "size"), aza_json_put_int(o, e->bytes);
    aza_json_close(o);
    aza_json_close(o);
  }
  aza_json_close(o);
}
static void put_rooms(AzaJsonOut *o, const AzaJson *rooms, const Edit *e) {
  aza_json_open(o);
  if (aza_json_is(rooms, AZA_OBJECT)) AZA_EACH(r, rooms) {
    bool it = aza_same(r->key, aza_str(e->code)) && aza_json_is(r, AZA_OBJECT);
    if (it && r->count <= (aza_json_get(r, e->to) != NULL)) continue;   // it was the only one of that room
    aza_json_key_str(o, r->key);
    if (!it) {
      aza_json_put(o, r);
      continue;
    }
    aza_json_open(o);
    AZA_EACH(k, r)
      if (!aza_same(k->key, aza_str(e->to))) aza_json_key_str(o, k->key), aza_json_put(o, k);
    aza_json_close(o);
  }
  aza_json_close(o);
}
static Doc doc_of(const Edit *e) { return e->kind == LEAVES ? DOC_ROOMS : DOC_USER; }
static char *with(const char *doc, const Edit *e) {           // whatever else is in it stays. From malloc
  AzaArena a = {};
  const AzaJson *j = aza_json_read(&a, aza_str(doc), NULL);
  const char *part = e->kind == LEAVES ? "rooms" : "images";
  AzaBuf b = {};
  AzaJsonOut o = {&b, false};
  aza_json_open(&o);
  if (aza_json_is(j, AZA_OBJECT)) AZA_EACH(k, j)
    if (!aza_same(k->key, aza_str(part))) aza_json_key_str(&o, k->key), aza_json_put(&o, k);
  aza_json_key(&o, part);
  (e->kind == LEAVES ? put_rooms : put_images)(&o, aza_json_get(j, part), e);
  aza_json_close(&o);
  aza_arena_free(&a);
  return b.at;
}
static char *as_it_will_be(Doc d) {
  char *now = strdup(docs[d]);
  for (const Edit *e = edits; e; e = e->next) {
    if (doc_of(e) != d) continue;
    char *next = with(now, e);
    free(now);
    now = next;
  }
  return now;
}

// ---- the rooms' packs that are used everywhere

typedef struct { char *room, *key; uint32_t account; } Asked;
static void asked_free(Asked *q) {
  free(q->room), free(q->key);
  free(q);
}
static Every *every_at(const char *room, const char *key) {
  Every *e = every;
  while (e && (strcmp(e->room, room) || strcmp(e->key, key))) e = e->next;
  return e;
}
static void every_is(Asked *q, const AzaJson *content) {
  Every *e = every_at(q->room, q->key);
  if (!e) return;
  AzaBuf id = {}, b = written(content);
  aza_add_format(&id, "%s|%s", q->room, q->key);
  if (put(&e->pack, id.at, "Room emoji", aza_all(&b), true)) changed();
  aza_free(&id), aza_free(&b);
}
static void from_server(void *of, const char *problem, const AzaJson *answer) {
  Asked *q = of;
  if (q->account == account_now() && !problem && aza_json_is(answer, AZA_OBJECT)) every_is(q, answer);
  asked_free(q);
}
static void add_path(AzaBuf *b, const char *part) {
  aza_add_byte(b, '/');
  aza_add_url(b, aza_str(part));
}
static void from_store(void *of, const char *problem, const AzaJson *answer) {
  Asked *q = of;
  if (q->account != account_now()) return asked_free(q);
  const AzaJson *is = NULL;
  AZA_EACH(j, answer)
    if (aza_same(aza_json_str(aza_json_get(j, "type")), AZA_STR(PACK)) && aza_same(aza_json_str(aza_json_get(j, "state_key")), aza_str(q->key))) is = aza_json_get(j, "content");
  if (is) {
    every_is(q, is);
    return asked_free(q);
  }
  AzaBuf path = {};                                           // a room you aren't in, or whose state isn't here: the server may still say it
  aza_add_text(&path, "/_matrix/client/v3/rooms");
  add_path(&path, q->room);
  aza_add_text(&path, "/state/" PACK);
  add_path(&path, q->key);
  ask_server("GET", path.at, NULL, from_server, q);
  aza_free(&path);
}
static void every_asks(void) {
  for (Every *e = every; e; e = e->next) {
    Asked *q = AZA_NEW(Asked);
    *q = (Asked){strdup(e->room), strdup(e->key), account_now()};
    char *json = json_of("{s:s,s:s,s:s}", "roomId", e->room, "type", PACK, "stateKey", e->key);
    ask("roomState", json, from_store, q);
    free(json);
  }
}
static void every_free(Every *e) {
  let_go(e->pack);
  free(e->room), free(e->key);
  free(e);
}
static bool every_from(const char *json) {                    // whether it is another list
  AzaArena a = {};
  Every *was = every, **end = &every;
  bool other = false;
  every = NULL;
  const AzaJson *rooms = aza_json_get(aza_json_read(&a, aza_str(json), NULL), "rooms");
  if (aza_json_is(rooms, AZA_OBJECT)) AZA_EACH(r, rooms) if (aza_json_is(r, AZA_OBJECT)) AZA_EACH(k, r) {
    char *room = aza_text(r->key), *key = aza_text(k->key);
    Every **at = &was, *e;
    while (*at && (strcmp((*at)->room, room) || strcmp((*at)->key, key))) at = &(*at)->next;
    other |= at != &was;
    if ((e = *at)) *at = e->next, free(room), free(key);
    else e = AZA_NEW(Every), *e = (Every){.room = room, .key = key}, other = true;
    e->next = NULL;
    *end = e;
    end = &e->next;
  }
  for (Every *e; (e = was);) was = e->next, every_free(e), other = true;
  aza_arena_free(&a);
  return other;
}

// ---- yours

static void settle(void) {                                    // what is seen, from what was heard and what you changed since
  bool other = false;
  if (docs[DOC_USER]) {
    char *json = as_it_will_be(DOC_USER);
    other |= put(&mine, "user", "Your emoji", aza_str(json), true);
    other |= put(&offered, "user", "Your emoji", aza_str(json), false);
    free(json);
  }
  if (docs[DOC_ROOMS]) {
    char *json = as_it_will_be(DOC_ROOMS);
    if (every_from(json)) other = true, every_asks();
    free(json);
  }
  if (other) changed();
}
static void heard(Doc d, AzaBuf b) {                          // takes it over
  free(docs[d]);
  docs[d] = b.at;
  settle();
}
static void user_read(void *of, const char *problem, const AzaJson *answer) {
  if (account_is(of) && !problem) heard(DOC_USER, written(answer));
}
static void rooms_read(void *of, const char *problem, const AzaJson *answer) {
  if (account_is(of) && !problem) heard(DOC_ROOMS, written(answer));
}
static void reads(void) {
  char *user = json_text(USER), *rooms = json_text(EVERYWHERE);
  ask("getAccountData", user, user_read, account_of(account_now()));
  ask("getAccountData", rooms, rooms_read, account_of(account_now()));
  free(user), free(rooms);
}

// What the server has now. `ask_server` doesn't say why it failed, and here that matters: nothing there yet is an empty pack, but one that can't be read isn't, or the
// next change would replace everything you have.
typedef struct { Doc doc; bool to_edit; uint32_t account; } Fresh;
static void goes(void);
static void over(const char *why) {                           // the change that was on its way is there; or why it isn't, and then it is taken back
  Edit *e = edits;
  edits = e->next;
  going = false;
  if (why && *why) say_problem(why);
  aza_arena_free(&e->words);
  free(e);
  busy(-1);
  settle();
  goes();
}
static void went(void *of, const char *problem, const AzaJson *answer) {
  if (!account_is(of) || !going) return;
  if (problem) return over(problem);
  Edit *e = edits;
  Doc d = doc_of(e);
  char *now = with(docs[d], e);
  free(docs[d]);
  docs[d] = now;
  if (e->kind == ADDS) az_felt(AZ_DONE);
  over(NULL);
}
static void fresh_is(void *of, const ChatProblem *problem, ChatBytes *answer) {   // on the engine's thread
  Fresh *q = of;
  az_lock();
  if (q->account == account_now() && (going || !q->to_edit)) {
    AzaArena a = {};
    const AzaJson *j = answer ? aza_json_read(&a, aza_bytes(chat_bytes_at(answer), chat_bytes_length(answer)), NULL) : NULL;
    bool none = problem && problem->status == 404 && problem->code && !strcmp(problem->code, "M_NOT_FOUND"), good = none || (!problem && aza_json_is(j, AZA_OBJECT));
    if (good) {
      heard(q->doc, written(j));
      if (q->to_edit) {
        char *json = with(docs[q->doc], edits), *all = json_of("{s:s,s:j}", "type", doc_name[q->doc], "content", json);
        ask("setAccountData", all, went, account_of(account_now()));
        free(json), free(all);
      }
    } else if (q->to_edit) {
      char why[512] = "";
      if (problem) problem_words(problem, why, sizeof why);
      over(problem_offline(why) ? why : "Couldn’t read your emoji from the server");
    }
    else if (q->doc == DOC_USER && !docs[DOC_USER]) say_problem("Couldn’t load your emoji");
    aza_arena_free(&a);
  }
  az_unlock();
  chat_bytes_drop(answer);
  free(q);
}
static void fresh(Doc d, bool to_edit) {
  ChatEngine *e = engine_now();
  if (!e || !you()->id) return to_edit ? over("Couldn’t reach your server. Check your connection") : (void)0;
  AzaBuf path = {};
  aza_add_text(&path, "/_matrix/client/v3/user");
  add_path(&path, you()->id);
  aza_add_text(&path, "/account_data");
  add_path(&path, doc_name[d]);
  char *json = json_of("{s:s,s:s}", "method", "GET", "path", path.at);
  Fresh *q = AZA_NEW(Fresh);
  *q = (Fresh){d, to_edit, account_now()};
  chat_call(e, "api", json, fresh_is, q);
  free(json);
  aza_free(&path);
}
static void uploaded(void *of, const char *problem, const AzaJson *answer) {
  if (!account_is(of) || !going) return;
  AzaStr url = aza_json_str(answer);
  if (problem || !url.length) return over(problem ? problem : "The picture didn’t get there");
  Edit *e = edits;
  e->url = aza_put_text(&e->words, url);
  Sent *s = AZA_NEW(Sent);
  *s = (Sent){strdup(e->url), strdup(e->path), sent};
  sent = s;
  fresh(DOC_USER, true);
}
typedef struct { char *path, *mime; uint32_t account; } Sends;
static void sends(void *of) {
  Sends *s = of;
  AzaBuf b = {};
  bool good = aza_read_file(&b, s->path, NULL) && b.length;
  az_lock();
  if (s->account != account_now() || !going) aza_free(&b);
  else if (!good) aza_free(&b), over("Couldn’t read that image");
  else ask_upload((ChatGiven){b.at, b.length, free, b.at}, s->mime, uploaded, account_of(s->account));
  az_unlock();
  free(s->path), free(s->mime);
  free(s);
}
static void goes(void) {
  if (going || !edits) return;
  going = true;
  if (edits->kind != ADDS || edits->url) return fresh(doc_of(edits), true);
  Sends *s = AZA_NEW(Sends);
  *s = (Sends){strdup(edits->path), strdup(edits->mime), account_now()};
  run_aside(sends, s);
}
static void edit(Edit e) {
  if (!docs[doc_of(&e)]) return;
  Edit *it = AZA_NEW(Edit), **end = &edits;
  *it = e;
  it->code = aza_put_text(&it->words, aza_str(e.code));
  it->to = aza_put_text(&it->words, aza_str(e.to));
  it->path = aza_put_text(&it->words, aza_str(e.path));
  it->mime = aza_put_text(&it->words, aza_str(e.mime));
  while (*end) end = &(*end)->next;
  *end = it;
  busy(1);                                                    // it goes out, also when the app is left right away
  settle();
  goes();
}

static const Emote *in_pack(const Pack *p, const char *code, size_t length) {
  int lo = 0, hi = p ? p->pack.count : 0;
  while (lo < hi) {
    int mid = (lo + hi) / 2, c = strncmp(p->pack.emotes[mid].code, code, length);
    if (!c && p->pack.emotes[mid].code[length]) c = 1;
    if (!c) return p->pack.emotes + mid;
    if (c < 0) lo = mid + 1;
    else hi = mid;
  }
  return NULL;
}
void emotes_clean(const char *typed, char *out, size_t room) {
  size_t n = 0;
  for (; *typed && n + 1 < room; typed++) {
    char c = *typed == ' ' ? '_' : *typed >= 'A' && *typed <= 'Z' ? (char)(*typed + 32) : *typed;
    if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-') out[n++] = c;
  }
  out[n] = 0;
}
bool emotes_taken(const char *code) { return in_pack(mine, code, strlen(code)); }
bool emotes_rename(const char *code, const char *to) {
  char name[256];
  emotes_clean(to, name, sizeof name);
  if (!*name || !strcmp(name, code)) return true;
  if (emotes_taken(name)) return say_problem(say(":%s: is taken", name)), false;
  edit((Edit){.kind = RENAMES, .code = code, .to = name});
  return true;
}
void emotes_use(const char *code, EmoteUse use) { edit((Edit){.kind = USES, .code = code, .use = use}); }
void emotes_remove(const char *code) { edit((Edit){.kind = REMOVES, .code = code}); }
void emotes_add(const char *code, const char *path, const char *mime, int w, int h) { edit((Edit){.kind = ADDS, .code = code, .path = path, .mime = mime, .w = w, .h = h, .bytes = aza_file_size(path)}); }
void emotes_drop_room(const char *room, const char *key) { edit((Edit){.kind = LEAVES, .code = room, .to = key}); }
const char *emotes_file(const char *url) {
  for (const Sent *s = sent; s; s = s->next)
    if (!strcmp(s->url, url)) return s->path;
  return NULL;
}
static int by_name(const void *a, const void *b) {
  const EmoteRoom *x = a, *y = b;
  int c = strcmp(x->name, y->name);
  return c ? c : strcmp(x->room, y->room);
}
EmotesMine emotes_mine(void) {
  static EmoteRoom *rooms;
  static size_t have;
  size_t n = 0;
  for (const Every *e = every; e; e = e->next) {
    if (n == have) rooms = aza_grow(rooms, aza_times(have = have ? have * 2 : 8, sizeof *rooms));
    rooms[n++] = (EmoteRoom){e->room, e->key, e->pack && e->pack->named ? e->pack->pack.name : *e->key ? e->key : "Room emoji", e->pack ? e->pack->pack.count : 0};
  }
  if (n) qsort(rooms, n, sizeof *rooms, by_name);
  return (EmotesMine){mine, mine ? mine->pack.emotes : NULL, mine ? mine->pack.count : 0, rooms, (int)n};
}
void emotes_edit(void) {
  if (!docs[DOC_USER]) reads();
  fresh(DOC_USER, false);
  fresh(DOC_ROOMS, false);
}

// ---- what a chat offers

static Place *place_at(const char *id, bool make) {
  Place *oldest = places;
  for (int i = 0; i < PLACES; i++) {
    if (places[i].id && !strcmp(places[i].id, id)) return places + i;
    if (places[i].asked < oldest->asked) oldest = places + i;
  }
  if (!make) return NULL;
  for (size_t i = 0; i < oldest->own.count; i++) let_go(oldest->own.items[i]);
  free(oldest->own.items), free(oldest->id), free(oldest->list);
  *oldest = (Place){.id = strdup(id)};
  return oldest;
}
static void place_read(void *of, const char *problem, const AzaJson *answer) {
  Asked *q = of;
  Place *p = q->account == account_now() ? place_at(q->room, false) : NULL;
  if (p && !problem) {
    Packs now = {};
    bool other = !p->known;
    AZA_EACH(j, answer) {
      if (!aza_same(aza_json_str(aza_json_get(j, "type")), AZA_STR(PACK))) continue;
      AzaBuf id = {}, b = written(aza_json_get(j, "content"));
      const char *key = aza_json_str(aza_json_get(j, "state_key")).at;
      aza_add_format(&id, "%s|%s", q->room, key ? key : "");
      const Pack *k = now.count < p->own.count ? aza_snap_hold(p->own.items[now.count]) : NULL;
      other |= put(&k, id.at, "Room emoji", aza_all(&b), true);
      AZA_PUSH(&now, k);
      aza_free(&id), aza_free(&b);
    }
    other |= now.count != p->own.count;
    for (size_t i = 0; i < p->own.count; i++) let_go(p->own.items[i]);
    free(p->own.items);
    p->own = now;
    p->known = true;
    if (other) changed();
  }
  asked_free(q);
}
void emotes_want(const char *room) {
  reads();
  if (!room) return;
  Place *p = place_at(room, true);
  p->asked = ++clock_;
  Asked *q = AZA_NEW(Asked);
  *q = (Asked){strdup(room), strdup(""), account_now()};
  char *json = json_of("{s:s,s:s}", "roomId", room, "type", PACK);
  ask("roomState", json, place_read, q);
  free(json);
}
bool emotes_known(const char *room) {
  const Place *p = room ? place_at(room, false) : NULL;
  return room ? p && p->known : docs[DOC_USER] != NULL;
}
static void offers(EmotePack **list, int *n, int *have, const Pack *p) {
  if (!p || !p->pack.count) return;
  for (int i = 0; i < *n; i++)
    if (!strcmp((*list)[i].id, p->pack.id)) return;           // one that is this room's and used everywhere is there once
  if (*n == *have) *list = aza_grow(*list, aza_times((size_t)(*have = *have ? *have * 2 : 8), sizeof **list));
  (*list)[(*n)++] = p->pack;
}
int emote_packs(const char *room, const EmotePack **out) {
  static Place nowhere;                                       // no chat in particular, or one nobody asked about: yours and those used everywhere
  Place *p = room ? place_at(room, false) : NULL;
  if (!p) p = &nowhere;
  if (p->turn != turn) {
    int have = 0;
    free(p->list);
    p->list = NULL;
    p->list_n = 0;
    p->turn = turn;
    offers(&p->list, &p->list_n, &have, offered);
    for (size_t i = 0; i < p->own.count; i++) offers(&p->list, &p->list_n, &have, p->own.items[i]);
    for (const Every *e = every; e; e = e->next) offers(&p->list, &p->list_n, &have, e->pack);
  }
  *out = p->list;
  return p->list_n;
}
const char *emote_named(const char *room, const char *code, int length) {   // the first pack to have one wins
  const EmotePack *all;
  int n = emote_packs(room, &all);
  for (int i = 0; i < n; i++) {
    const Emote *e = in_pack(&(Pack){.pack = all[i]}, code, (size_t)length);
    if (e && e->emoji) return e->url;
  }
  return NULL;
}

// ---- an account comes and goes

static void begins(void) {
  if (of_account == account_now()) return;                    // the same one, back from the background
  of_account = account_now();
  reads();
}
static void ends(void) {
  for (Place *p = places; p < places + PLACES; p++) {
    for (size_t i = 0; i < p->own.count; i++) let_go(p->own.items[i]);
    free(p->own.items), free(p->id), free(p->list);
    *p = (Place){};
  }
  for (Every *e; (e = every);) every = e->next, every_free(e);
  for (Edit *e; (e = edits);) edits = e->next, aza_arena_free(&e->words), free(e), busy(-1);
  for (Sent *s; (s = sent);) sent = s->next, free(s->url), free(s->path), free(s);
  for (int d = 0; d < DOCS; d++) free(docs[d]), docs[d] = NULL;
  let_go(mine), let_go(offered);
  mine = offered = NULL;
  going = false;
  of_account = 0;
  changed();
}
void emotes_start(void) {
  when_open(begins);
  when_ended(ends);
}
