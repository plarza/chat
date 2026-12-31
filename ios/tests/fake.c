#include "fake.h"
#include "json.h"
#include "task.h"
#include <dispatch/dispatch.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

double fake_delay;
bool fake_signed_in = true;
uint32_t fake_history = 65536, fake_more_chats;
char fake_did[8192];

// ---- bytes, counted

struct ChatBytes { _Atomic int holds; size_t length; _Alignas(8) uint8_t at[]; };
const void *chat_bytes_at(const ChatBytes *b) { return b->at; }
size_t chat_bytes_length(const ChatBytes *b) { return b->length; }
ChatBytes *chat_bytes_hold(ChatBytes *b) { atomic_fetch_add(&b->holds, 1); return b; }
void chat_bytes_drop(ChatBytes *b) { if (b && atomic_fetch_sub(&b->holds, 1) == 1) free(b); }
static ChatBytes *bytes_of(const void *at, size_t n) {
  ChatBytes *b = aligned_alloc(16, (sizeof *b + n + 16) & ~(size_t)15);
  atomic_init(&b->holds, 1);
  b->length = n;
  if (n) memcpy(b->at, at, n);
  b->at[n] = 0;
  return b;
}
static ChatBytes *text_of(const char *s) { return bytes_of(s, strlen(s)); }

// ---- rows, as aza-store writes them

typedef struct { uint32_t columns; AzaBuf kinds, cells, text, blobs; } Out;
static void cell(Out *o, uint8_t kind, uint64_t v) { aza_add_byte(&o->kinds, kind); aza_add(&o->cells, aza_bytes(&v, 8)); }
static void o_int(Out *o, int64_t n) { cell(o, 1, (uint64_t)n); }
static void o_null(Out *o) { cell(o, 0, 0); }
static void o_str(Out *o, AzaStr s) { if (!s.at) return o_null(o); cell(o, 3, (uint64_t)s.length << 32 | o->text.length); aza_add(&o->text, s); }
static void o_text(Out *o, const char *s) { o_str(o, aza_str(s)); }
static void o_blob(Out *o, AzaBuf *b) { cell(o, 4, (uint64_t)b->length << 32 | o->blobs.length); aza_add(&o->blobs, aza_all(b)); aza_free(b); }
static uint32_t o_count(const Out *o) { return o->columns ? (uint32_t)(o->kinds.length / o->columns) : 0; }
static AzaBuf o_done(Out *o) {
  AzaBuf b = {};
  size_t cells = 24 + ((o->kinds.length + 7) & ~(size_t)7), text = cells + o->cells.length, blobs = text + o->text.length, end = blobs + o->blobs.length;
  uint32_t head[6] = {o_count(o), o->columns, (uint32_t)text, (uint32_t)blobs, (uint32_t)end, 0};
  aza_add(&b, aza_bytes(head, 24));
  aza_add(&b, aza_all(&o->kinds));
  aza_add_space(&b, cells - b.length);
  aza_add(&b, aza_all(&o->cells)), aza_add(&b, aza_all(&o->text)), aza_add(&b, aza_all(&o->blobs));
  aza_free(&o->kinds), aza_free(&o->cells), aza_free(&o->text), aza_free(&o->blobs);
  return b;
}
static void o_list(Out *o, Out *in) { if (!in->kinds.length) o_null(o); else { AzaBuf b = o_done(in); o_blob(o, &b); } }

typedef struct { AzaBuf b; uint64_t changes; } Update;
static void u_begin(Update *u, uint64_t version) { *u = (Update){}; aza_add(&u->b, aza_bytes(&version, 8)); aza_add_space(&u->b, 8); }
static void u_change(Update *u, uint32_t view, const uint32_t (*edits)[4], uint32_t n, Out *rows) {
  AzaBuf r = o_done(rows);
  uint32_t a[2] = {view, 0}, c[2] = {n, (uint32_t)r.length};
  aza_add(&u->b, aza_bytes(a, 8)), aza_add_space(&u->b, 16), aza_add(&u->b, aza_bytes(c, 8));
  aza_add(&u->b, aza_bytes(edits, n * 16));
  aza_add(&u->b, aza_all(&r));
  aza_add_space(&u->b, (8 - u->b.length % 8) % 8);
  aza_free(&r);
  u->changes++;
}
static void u_whole(Update *u, uint32_t view, Out *rows) { uint32_t e[1][4] = {{0, 0, 0, o_count(rows)}}; u_change(u, view, e, 1, rows); }
static ChatBytes *u_done(Update *u) { memcpy(u->b.at + 8, &u->changes, 8); ChatBytes *b = bytes_of(u->b.at, u->b.length); aza_free(&u->b); return b; }

// ---- the world

typedef struct { char *key; char **who; int count; } React;
typedef struct Msg {
  char *id, *txn, *who, *text, *html, *file, *source, *thumb, *blur, *wave, *root, *thread_text, *thread_who;
  int64_t at, bytes, lasts;
  int kind, w, h, reply, thread, sending;                     // reply: a place in the chat, -1 none; sending: -1 sent, 0 on its way, 1 failed
  double gone;
  bool edited, moves;
  React *reacts;
  int react_count, mention_count, answer_count, reader_count;
  char **mentions, **answers, **readers;
  uint64_t turn;
} Msg;
typedef struct {
  char *id, *name, *topic, *face, *with, *tells, *inviter;
  char **people, **typing, **pinned;
  int people_count, typing_count, pinned_count;
  Msg **msgs;
  int count, room;
  bool dm, invite, favourite, low, marked, encrypted, space, gone;
  int unread, mentions, level;
  int read;                                                   // up to which message
  uint32_t history;                                           // so many before the first of `msgs`, made as they are asked for
  uint64_t turn;
} Place;
typedef struct Watch { struct ChatWatch *w; struct Watch *next; } Watch;

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static AzaPool *engine;                                       // one thread: what is asked is answered in its order
static pthread_cond_t settled = PTHREAD_COND_INITIALIZER;
static pthread_mutex_t counting = PTHREAD_MUTEX_INITIALIZER;
static int under_way;
static Place *places;
static int place_count, place_room;
static AzaArena world_arena;
static const AzaJson *world;
static uint64_t turn = 1, next_ticket = 1;
static AzaBuf states;                                         // topic\0json\0…
static struct { char *name, *json; } events[64];
static int event_count;
static struct { char *method, *problem; } fails[16];
static int fail_count;
static char *fail_all;
static bool offline;
static uint64_t cancelled[64];
static int cancelled_at;

struct ChatEngine { bool closed, sync; int id; };
struct ChatWatch {
  ChatEngine *e;
  char topic[256];
  bool first, ended;
  ChatDone done;
  void *of;
  uint64_t seen;
  char **ids;                                                 // what it was last given
  uint64_t *turns;
  int count;
  char *state;
  Watch link;
};
static Watch *watches;

static char *copy(const char *s) { return s ? strdup(s) : NULL; }
static const char *people[] = {"jules", "mira", "tobi", "val", "nadia", "dex", "oskar", "fern", "kai", "ollie"};
static const char *user_id(const char *who) {
  static _Thread_local char s[4][160];
  static _Thread_local int i;
  char *to = s[i++ & 3];
  if (*who == '@') snprintf(to, 160, "%s", who);
  else snprintf(to, 160, "@%s:example.org", who);
  return to;
}
static AzaStr key_of(const char *user) { AzaStr s = aza_str(user); if (aza_starts(s, AZA_STR("@"))) s = aza_from(s, 1); ptrdiff_t c = aza_find(s, AZA_STR(":")); return c < 0 ? s : aza_upto(s, (size_t)c); }
static const char *name_of(const char *user) {
  static _Thread_local char s[4][160];
  static _Thread_local int i;
  char *to = s[i++ & 3], key[96];
  snprintf(key, sizeof key, "%.*s", AZA_ARG(key_of(user)));
  AzaStr n = aza_json_str(aza_json_get(aza_json_get(world, "people"), key));
  snprintf(to, 160, "%.*s", AZA_ARG(n.at ? n : aza_str(key)));
  return to;
}
static const char *face_of(const char *user) {
  static _Thread_local char s[4][160];
  static _Thread_local int i;
  char *to = s[i++ & 3];
  for (size_t p = 0; p < sizeof people / sizeof *people; p++) if (aza_same(key_of(user), aza_str(people[p]))) return snprintf(to, 160, "mxc://demo/%s.png", people[p]), to;
  return NULL;
}
static bool is_me(const char *who) { return !strcmp(user_id(who), FAKE_ME); }

static Place *place_of(const char *id) { for (int i = 0; i < place_count; i++) if (!strcmp(places[i].id, id) && !places[i].gone) return &places[i]; return NULL; }
static Place *add_place(void) {
  if (place_count == place_room) places = realloc(places, sizeof *places * (size_t)(place_room = place_room ? place_room * 2 : 64));
  places[place_count] = (Place){.read = -1, .turn = ++turn, .encrypted = true};
  return &places[place_count++];
}
static Msg *add_msg(Place *p, const char *who, int64_t at) {
  if (p->count == p->room) p->msgs = realloc(p->msgs, sizeof *p->msgs * (size_t)(p->room = p->room ? p->room * 2 : 16));
  Msg *m = calloc(1, sizeof *m);
  char id[128];
  snprintf(id, sizeof id, "$%.24s-%d", p->id + 1, p->count);
  *m = (Msg){.id = strdup(id), .who = strdup(user_id(who)), .at = at, .reply = -1, .sending = -1, .gone = -1, .turn = ++turn};
  p->msgs[p->count++] = m;
  p->turn = turn;
  return m;
}
static void react(Msg *m, const char *who, const char *key) {
  const char *u = user_id(who);
  m->turn = ++turn;
  for (int i = 0; i < m->react_count; i++) {
    React *r = &m->reacts[i];
    if (strcmp(r->key, key)) continue;
    for (int k = 0; k < r->count; k++)
      if (!strcmp(r->who[k], u)) {
        r->who[k] = r->who[--r->count];
        if (!r->count) m->reacts[i] = m->reacts[--m->react_count];
        return;
      }
    r->who = realloc(r->who, sizeof(char *) * (size_t)(r->count + 1));
    r->who[r->count++] = strdup(u);
    return;
  }
  m->reacts = realloc(m->reacts, sizeof(React) * (size_t)(m->react_count + 1));
  m->reacts[m->react_count++] = (React){strdup(key), NULL, 0};
  react(m, who, key);
}
static char **names_in(const AzaJson *list, int *count, bool users) {
  char **out = NULL;
  *count = 0;
  AZA_EACH(i, list) {
    out = realloc(out, sizeof(char *) * (size_t)(*count + 1));
    char *t = aza_text(aza_json_str(i));
    out[(*count)++] = users ? strdup(user_id(t)) : strdup(t);
    free(t);
  }
  return out;
}
static int64_t today_at(int days, const char *hhmm) {
  time_t t = time(NULL);
  struct tm d;
  localtime_r(&t, &d);
  int h = 12, m = 0;
  if (hhmm) sscanf(hhmm, "%d:%d", &h, &m);
  d.tm_hour = h, d.tm_min = m, d.tm_sec = 0, d.tm_mday -= days, d.tm_isdst = -1;
  int64_t at = (int64_t)mktime(&d) * 1000, now = (int64_t)t * 1000;
  return at > now ? now - 60000 - (24 * 60 - h * 60 - m) * 40 : at;   // what isn't yet today was just now, one after the other as ever
}
static void add_lines(Place *p, const AzaJson *lines) {
  int first = p->count;
  AZA_EACH(l, lines) {
    char *who = aza_text(aza_json_str(aza_json_get(l, "who"))), *at = aza_text(aza_json_str(aza_json_get(l, "at")));
    Msg *m = add_msg(p, who ? who : "mira", today_at((int)aza_json_int(aza_json_get(l, "daysAgo"), 0), at));
    if (p->count > first + 1 && m->at <= p->msgs[p->count - 2]->at) m->at = p->msgs[p->count - 2]->at + 1000;
    m->text = aza_text(aza_json_str(aza_json_get(l, "text")));
    const AzaJson *image = aza_json_get(l, "image");
    if (image) {
      char s[256];
      m->kind = 3;
      m->file = aza_text(aza_json_str(aza_json_get(image, "file")));
      snprintf(s, sizeof s, "{\"url\":\"mxc://demo/%s\"}", m->file);
      m->source = strdup(s);
      m->w = (int)aza_json_int(aza_json_get(image, "w"), 0), m->h = (int)aza_json_int(aza_json_get(image, "h"), 0);
      m->text = aza_text(aza_json_str(aza_json_get(image, "caption")));
      m->bytes = 1 << 18;
    }
    int64_t reply = aza_json_int(aza_json_get(l, "reply"), -1);
    m->reply = reply < 0 ? -1 : first + (int)reply;
    m->edited = aza_json_true(aza_json_get(l, "edited"));
    m->mentions = names_in(aza_json_get(l, "mentions"), &m->mention_count, true);
    AZA_EACH(r, aza_json_get(l, "reactions")) {
      char *key = aza_text(r->key);
      AZA_EACH(w, r) { char *n = aza_text(aza_json_str(w)); react(m, n, key); free(n); }
      free(key);
    }
    const AzaJson *thread = aza_json_get(l, "thread"), *last = NULL;
    AZA_EACH(t, thread) m->thread++, last = t;
    if (last) m->thread_text = aza_text(aza_json_str(aza_json_get(last, "text"))), m->thread_who = strdup(user_id(aza_json_str(aza_json_get(last, "who")).at));
    char *root = m->id;
    AZA_EACH(t, thread) {
      char *w = aza_text(aza_json_str(aza_json_get(t, "who"))), *h = aza_text(aza_json_str(aza_json_get(t, "at")));
      Msg *r = add_msg(p, w, today_at(0, h));
      r->text = aza_text(aza_json_str(aza_json_get(t, "text")));
      r->root = strdup(root);
      free(w), free(h);
      first++;                                                // replies count places without these
    }
    free(who), free(at);
  }
}
static char *format_of(const char *f, const char *a) { char *s; asprintf(&s, f, a); return s; }
static void state_set(const char *topic, const char *json) {
  AzaBuf b = {};
  for (size_t i = 0; i < states.length;) {
    const char *t = states.at + i, *j = t + strlen(t) + 1;
    if (strcmp(t, topic)) aza_add(&b, aza_bytes(t, strlen(t) + 1)), aza_add(&b, aza_bytes(j, strlen(j) + 1));
    i = (size_t)(j + strlen(j) + 1 - states.at);
  }
  aza_add(&b, aza_bytes(topic, strlen(topic) + 1)), aza_add(&b, aza_bytes(json, strlen(json) + 1));
  aza_free(&states);
  states = b;
}
static const char *state_get(const char *topic) {
  for (size_t i = 0; i < states.length;) {
    const char *t = states.at + i, *j = t + strlen(t) + 1;
    if (!strcmp(t, topic)) return j;
    i = (size_t)(j + strlen(j) + 1 - states.at);
  }
  return NULL;
}
static void build(void) {
  if (places) return;
  AzaBuf file = {};
  const char *paths[] = {getenv("FAKE_WORLD"), "ios/tests/world.json", "tests/world.json", "world.json"};
  for (int i = 0; i < 4 && !file.length; i++) if (paths[i]) aza_read_file(&file, paths[i], NULL);
  world = aza_json_read(&world_arena, aza_all(&file), NULL);
  if (!world) fprintf(stderr, "fake: world.json isn't here (FAKE_WORLD says where)\n"), abort();
  AZA_EACH(r, aza_json_get(world, "rooms")) {
    Place *p = add_place();
    char *key = aza_text(aza_json_str(aza_json_get(r, "key"))), *face = aza_text(aza_json_str(aza_json_get(r, "avatar")));
    p->id = format_of("!%s:example.org", key), p->name = aza_text(aza_json_str(aza_json_get(r, "name"))), p->topic = aza_text(aza_json_str(aza_json_get(r, "topic")));
    p->face = face ? format_of("mxc://demo/%s.png", face) : NULL;
    p->people = names_in(aza_json_get(r, "members"), &p->people_count, true);
    p->unread = (int)aza_json_int(aza_json_path(r, "unread.count"), 0), p->mentions = (int)aza_json_int(aza_json_path(r, "unread.mentions"), 0);
    if (aza_json_true(aza_json_get(r, "muted"))) p->tells = strdup("mute");
    add_lines(p, aza_json_get(r, "lines"));
    AZA_EACH(n, aza_json_get(r, "pinned")) {
      p->pinned = realloc(p->pinned, sizeof(char *) * (size_t)(p->pinned_count + 1));
      p->pinned[p->pinned_count++] = strdup(p->msgs[aza_json_int(n, 0)]->id);
    }
    AzaStr typing = aza_json_str(aza_json_get(r, "typing"));
    if (typing.at) p->typing = malloc(sizeof(char *)), p->typing[p->typing_count++] = strdup(user_id(typing.at));
    p->read = p->count - 1 - p->unread;
    free(key), free(face);
  }
  AZA_EACH(d, aza_json_get(world, "dms")) {
    AzaStr with = aza_json_str(aza_json_get(d, "who"));
    if (!with.at) with = aza_json_str(aza_json_get(d, "with"));
    if (!with.at) with = aza_json_str(aza_json_get(d, "key"));
    Place *p = add_place();
    p->id = format_of("!dm-%s:example.org", with.at), p->name = strdup(name_of(with.at)), p->dm = true, p->with = strdup(user_id(with.at)), p->face = copy(face_of(with.at));
    p->people = malloc(2 * sizeof(char *)), p->people[0] = strdup(FAKE_ME), p->people[1] = strdup(p->with), p->people_count = 2;
    p->unread = (int)aza_json_int(aza_json_path(d, "unread.count"), aza_json_int(aza_json_get(d, "unread"), 0));
    add_lines(p, aza_json_get(d, "lines"));
    p->read = p->count - 1 - p->unread;
    // Yours were read.
    for (int i = 0; i < p->count; i++) if (is_me(p->msgs[i]->who) && i == p->count - 1) p->msgs[i]->readers = malloc(sizeof(char *)), p->msgs[i]->readers[p->msgs[i]->reader_count++] = strdup(p->with);
  }
  if (fake_history) {
    Place *p = add_place();
    p->id = strdup(FAKE_LONG), p->name = strdup("five years"), p->topic = strdup("Everything since the beginning"), p->history = fake_history & ~255u;
    p->people = malloc(sizeof(char *) * 10);
    for (int i = 0; i < 10; i++) p->people[p->people_count++] = strdup(user_id(people[i]));
    for (int i = 0; i < 24; i++) { Msg *m = add_msg(p, people[1 + i / 3 % 4], today_at(0, "08:00") + i * 60000); char s[64]; snprintf(s, sizeof s, "Live message %d", i); m->text = strdup(s); }
    p->read = p->count - 1;
  }
  Place *in = add_place();
  in->id = strdup("!invite:example.org"), in->name = strdup("category-theory-café"), in->topic = strdup("Arrows, all the way down"), in->face = strdup("mxc://demo/category.png"), in->invite = true, in->inviter = strdup(user_id("nadia"));
  for (uint32_t i = 0; i < fake_more_chats; i++) {
    Place *p = add_place();
    char s[64];
    snprintf(s, sizeof s, "!more-%u:example.org", i), p->id = strdup(s);
    static const char *const odd[] = {"The very long name of a chat that was named by a committee, and nobody dared to shorten it since", "קבוצת הטיולים של יום שישי", "🧗🏽‍♀️ Klettern & Käse 🧀", "مجموعة القراءة الشهرية في المكتبة العامة"};
    snprintf(s, sizeof s, "chat number %u", i), p->name = strdup(i < 4 ? odd[i] : s);
    p->people = malloc(sizeof(char *)), p->people[p->people_count++] = strdup(FAKE_ME);
    add_msg(p, people[1 + i % 9], today_at(3 + (int)(i / 8), "10:00"))->text = strdup("Something was said here once");
    p->read = 0;
  }
  AZA_EACH(s, aza_json_get(world, "spaces")) {
    Place *p = add_place();
    AzaStr key = aza_json_str(aza_json_get(s, "key")), face = aza_json_str(aza_json_get(s, "avatar"));
    p->id = format_of("!space-%s:example.org", key.at), p->name = aza_text(aza_json_str(aza_json_get(s, "name"))), p->topic = aza_text(aza_json_str(aza_json_get(s, "topic"))), p->face = format_of("mxc://demo/%s.png", face.at), p->space = true;
    AZA_EACH(r, aza_json_get(s, "rooms")) p->people = realloc(p->people, sizeof(char *) * (size_t)(p->people_count + 1)), p->people[p->people_count++] = format_of("!%s:example.org", aza_json_str(r).at);
  }
  state_set("session", "{\"status\":\"ready\",\"userId\":\"" FAKE_ME "\",\"deviceId\":\"FAKE\",\"homeserver\":\"https://example.org\",\"displayName\":\"Jules\",\"avatarUrl\":\"mxc://demo/jules.png\",\"sync\":\"live\",\"syncing\":true}");
  state_set("settings", "{\"privacy\":{\"readReceipts\":true,\"typing\":true,\"presence\":true},\"reactions\":[\"❤️\",\"👍\",\"😂\",\"😮\"],\"spaceOrder\":[],\"ignored\":[]}");
  state_set("crypto", "{\"verification\":\"verified\",\"recovery\":\"enabled\",\"backup\":\"1\",\"hasOtherDevices\":true}");
  state_set("verification", "{\"step\":\"idle\"}");
  state_set("history", "{\"reading\":false}");
}

// ---- a message as a row (core/lists.c)

static void o_names(Out *o, char *const *names, int n) {
  if (!n) return o_null(o);
  AzaBuf b = {};
  for (int i = 0; i < n; i++) { if (i) aza_add_byte(&b, '\n'); aza_add_text(&b, names[i]); }
  o_str(o, aza_all(&b));
  aza_free(&b);
}
static const char *said(const Msg *m) {
  static const char *const words[] = {"", "", "", "Photo", "Video", "Audio", "Voice message", "File", "Sticker", "Location", "", "Deleted", "Encrypted message", "", "", ""};
  return m->text && *m->text && m->kind != 11 ? m->text : words[m->kind];
}
static void o_quote(Out *o, const Msg *m) {
  Out q = {.columns = 8};
  o_text(&q, m->id), o_int(&q, 0), o_text(&q, m->who), o_text(&q, name_of(m->who)), o_text(&q, said(m)), o_text(&q, m->kind == 3 || m->kind == 8 ? m->source : m->thumb), o_int(&q, m->w), o_int(&q, m->h);
  o_list(o, &q);
}
static bool jumbo(const char *s) { int n = 0; if (!s) return false; for (; *s; s++) if ((uint8_t)*s < 0x80 || (n += (*s & 0xc0) != 0x80) > 8) return false; return n > 0 && n <= 8 && (uint8_t)s[-1] >= 0x80; }
static void o_item(Out *o, int kind, const char *id, int64_t at) { o_text(o, id), o_int(o, kind), o_int(o, at); for (int i = 3; i < 34; i++) o_null(o); }
static void o_msg(Out *o, const Place *p, const Msg *m) {
  bool mine = !strcmp(m->who, FAKE_ME), file = m->kind >= 3 && m->kind <= 8, sent = m->sending < 0;
  char id[160];
  if (m->txn) snprintf(id, sizeof id, "txn:%s", m->txn);
  else snprintf(id, sizeof id, "%s", m->id);
  o_text(o, id), o_int(o, 0), o_int(o, m->at);
  o_int(o, mine | m->edited << 1 | (mine && sent && m->kind < 9) << 2 | (sent && m->kind < 11) << 3 | (m->kind == 0 && jumbo(m->text)) << 4 | !sent << 5 | m->moves << 8);
  o_text(o, sent ? m->id : NULL), o_text(o, m->txn), o_text(o, m->who), o_text(o, name_of(m->who)), o_text(o, face_of(m->who));
  o_int(o, m->kind), o_text(o, m->text), o_text(o, m->html);
  if (file) {
    o_text(o, m->file ? m->file : "file"), o_text(o, m->source ? m->source : "{\"url\":\"mxc://demo/none\"}"), o_text(o, m->thumb), o_text(o, m->kind == 3 ? "image/png" : NULL);
    if (m->bytes) o_int(o, m->bytes); else o_null(o);
    if (m->w) o_int(o, m->w), o_int(o, m->h); else o_null(o), o_null(o);
    o_text(o, m->blur);
    if (m->lasts) o_int(o, m->lasts); else o_null(o);
  } else for (int i = 0; i < 9; i++) o_null(o);
  if (m->kind == 10) {
    Out a = {.columns = 4};
    for (int i = 0; i < m->answer_count; i++) { char n[16]; snprintf(n, sizeof n, "%d", i); o_text(&a, n), o_text(&a, m->answers[i]), o_int(&a, i), o_int(&a, i == 1); }
    o_list(o, &a), o_int(o, 1);
  } else {
    if (m->kind == 6) o_text(o, m->wave); else o_names(o, m->mentions, m->mention_count);
    o_null(o);
  }
  Out r = {.columns = 3};
  for (int i = 0; i < m->react_count; i++) {
    bool me = false;
    for (int k = 0; k < m->reacts[i].count; k++) me |= !strcmp(m->reacts[i].who[k], FAKE_ME);
    o_text(&r, m->reacts[i].key), o_int(&r, me), o_names(&r, m->reacts[i].who, m->reacts[i].count);
  }
  o_list(o, &r);
  Out by = {.columns = 2};
  for (int i = 0; i < m->reader_count; i++) o_text(&by, m->readers[i]), o_int(&by, m->at + 60000 * (i + 1));
  o_list(o, &by);
  if (p && m->reply >= 0 && m->reply < p->count) o_quote(o, p->msgs[m->reply]); else o_null(o);
  o_text(o, m->root);
  if (m->thread) {
    o_int(o, m->thread);
    Msg last = {.id = "$thread", .who = m->thread_who, .text = m->thread_text};
    if (last.who) o_quote(o, &last); else o_null(o);
  } else o_null(o), o_null(o);
  if (sent) o_null(o), o_null(o); else o_int(o, m->sending), o_text(o, m->sending ? "The server refused it" : NULL);
  if (m->gone >= 0) o_int(o, (int64_t)(m->gone * m->bytes)), o_int(o, m->bytes); else o_null(o), o_null(o);
  o_null(o);
}

// ---- five years, each message made of its number alone

static uint32_t mixed(uint32_t n) { n ^= n >> 16, n *= 0x7feb352d, n ^= n >> 15, n *= 0x846ca68b; return n ^ n >> 16; }
static int64_t history_at(const Place *p, uint32_t i) {
  static int64_t today;
  if (!today) today = today_at(0, "07:00");
  return today - (int64_t)(p->history - i) * (int64_t)(157680000000.0 / p->history);
}
static void o_history(Out *o, const Place *p, uint32_t i) {
  static const char *const said_[] = {"ok", "Did you see the talk on Thursday? The second half was better than the first, and nobody has put the slides up yet.", "haha yes", "I’ll be ten minutes late", "https://example.org/a/long/link",
    "That’s the one thing nobody mentions: it only works if you already know the answer. After that it’s bookkeeping, and bookkeeping is where all the mistakes are made, so in the end you’ve moved the difficulty to somewhere you can’t see it.",
    "no", "Lunch?", "Проверено, работает", "行きましょう。明日の朝、駅で会いましょう。", "🎉", "one more thing\nand another\nand the last"};
  uint32_t h = mixed(i);
  char id[32];
  snprintf(id, sizeof id, "$fiveyear-%u", i);
  Msg m = {.id = id, .who = (char *)user_id(people[mixed(i / 3) % 10]), .text = (char *)said_[h % 12], .at = history_at(p, i), .reply = -1, .sending = -1, .gone = -1};
  char *who[2] = {(char *)user_id("mira"), (char *)user_id("tobi")};
  React r = {(char *)"👍", who, 1 + (int)(h >> 8 & 1)};
  if (h >> 4 & 15) {} else m.reacts = &r, m.react_count = 1;
  if (h % 61 == 0) m.kind = 3, m.file = (char *)"lorenz.png", m.source = (char *)"{\"url\":\"mxc://demo/lorenz.png\"}", m.w = 1200, m.h = 900, m.text = NULL, m.bytes = 1 << 18;
  o_msg(o, NULL, &m);
}

// ---- what a topic is now, and the way there from what was given

typedef struct { char **ids; uint64_t *turns; int count, room; } Now;
static void n_add(Now *n, const char *id, uint64_t t) {
  if (n->count == n->room) n->room = n->room ? n->room * 2 : 64, n->ids = realloc(n->ids, sizeof(char *) * (size_t)n->room), n->turns = realloc(n->turns, 8 * (size_t)n->room);
  n->ids[n->count] = strdup(id), n->turns[n->count++] = t;
}
static void n_free(Now *n) { for (int i = 0; i < n->count; i++) free(n->ids[i]); free(n->ids), free(n->turns); }

typedef struct { int kind, msg; int64_t at; char id[176]; } Shown;   // one row of a timeline
static bool same_day(int64_t a, int64_t b) { time_t x = a / 1000, y = b / 1000; struct tm p, q; localtime_r(&x, &p), localtime_r(&y, &q); return p.tm_yday == q.tm_yday && p.tm_year == q.tm_year; }
static Shown *timeline(const Place *p, const char *view, int *count) {
  Shown *out = calloc((size_t)p->count * 2 + 4, sizeof *out);
  int n = 0;
  int64_t last = 0;
  bool pins = view && !strcmp(view, "pinned");
  if (!view && !p->history) out[n++] = (Shown){.kind = 3, .id = "start"};
  for (int i = 0; i < p->count; i++) {
    const Msg *m = p->msgs[i];
    if (pins) { bool is = false; for (int k = 0; k < p->pinned_count; k++) is |= !strcmp(p->pinned[k], m->id); if (!is) continue; }
    else if (view ? strcmp(m->id, view) && (!m->root || strcmp(m->root, view)) : m->root != NULL) continue;
    if (!pins && (!last || !same_day(last, m->at))) { out[n] = (Shown){.kind = 1, .at = m->at}; snprintf(out[n].id, sizeof out->id, "day:%lld", (long long)(m->at / 86400000)); n++; }
    last = m->at;
    out[n] = (Shown){.kind = 0, .msg = i};
    if (m->txn) snprintf(out[n].id, sizeof out->id, "txn:%s", m->txn); else snprintf(out[n].id, sizeof out->id, "%s", m->id);
    n++;
    if (!view && i == p->read && i < p->count - 1) out[n++] = (Shown){.kind = 2, .id = "read"};
  }
  *count = n;
  return out;
}
static void o_place(Out *o, const Place *p) {
  bool dm = p->dm;
  o_text(o, p->id), o_text(o, p->name), o_text(o, dm ? NULL : p->face), o_text(o, p->topic), o_null(o);
  o_int(o, dm | p->space << 1 | p->encrypted << 2 | p->favourite << 4 | p->low << 5 | p->marked << 7);
  o_int(o, p->invite), o_text(o, p->inviter), o_text(o, p->inviter ? name_of(p->inviter) : NULL);
  Out h = {.columns = 3};
  for (int i = 0, n = 0; i < p->people_count && n < 3 && !p->space; i++) if (strcmp(p->people[i], FAKE_ME)) o_text(&h, p->people[i]), o_text(&h, name_of(p->people[i])), o_text(&h, face_of(p->people[i])), n++;
  o_list(o, &h);
  o_int(o, p->people_count), o_int(o, p->unread), o_int(o, dm || p->mentions ? p->unread : 0), o_int(o, p->mentions), o_text(o, p->tells ? p->tells : ""), o_null(o);
  o_names(o, p->pinned, p->pinned_count), o_null(o);
  const Msg *m = NULL;
  for (int i = p->count; i-- && !m;) if (!p->msgs[i]->root) m = p->msgs[i];
  for (int k = 0; k < 2; k++) {
    if (!m || p->invite) { o_null(o); continue; }
    Out l = {.columns = 7};
    o_text(&l, m->who), o_text(&l, name_of(m->who)), o_text(&l, said(m)), o_int(&l, m->at), o_int(&l, !strcmp(m->who, FAKE_ME) | (m->sending == 0) << 1 | (m->sending == 1) << 4), o_text(&l, m->kind == 3 ? m->source : NULL), o_null(&l);
    o_list(o, &l);
  }
  const char *typing[8];
  int writes = p->typing_count < 8 ? p->typing_count : 8;
  for (int i = 0; i < writes; i++) typing[i] = strdup(name_of(p->typing[i]));
  o_names(o, (char *const *)typing, writes);
  for (int i = 0; i < writes; i++) free((char *)typing[i]);
}
static int by_latest(const void *a, const void *b) {
  const Place *x = &places[*(const int *)a], *y = &places[*(const int *)b];
  int64_t s = x->count ? x->msgs[x->count - 1]->at : INT64_MAX, t = y->count ? y->msgs[y->count - 1]->at : INT64_MAX;
  return s < t ? 1 : s > t ? -1 : *(const int *)a - *(const int *)b;
}

// The edits from what a watch has to `now`, `put` writing the i-th row. False: nothing is new.
static bool change(ChatWatch *w, Now *now, Update *u, void (*put)(Out *o, int i, const void *of), const void *of, uint32_t columns) {
  uint32_t (*e)[4] = malloc(16 * (size_t)(now->count + 4));
  uint32_t edits = 0;
  Out rows = {.columns = columns};
  if (w->first) {
    for (int i = 0; i < now->count; i++) put(&rows, i, of);
    memcpy(e[edits++], (uint32_t[]){0, 0, 0, (uint32_t)now->count}, 16);
  } else {
    int a = 0, b = 0, old = w->count, new = now->count;
    while (a < old && a < new && !strcmp(w->ids[a], now->ids[a])) a++;
    while (b < old - a && b < new - a && !strcmp(w->ids[old - 1 - b], now->ids[new - 1 - b])) b++;
    // One that went to the top.
    if (old == new && old - a - b > 1 && !strcmp(w->ids[old - 1 - b], now->ids[a]) && !strcmp(w->ids[a], now->ids[a + 1])) {
      bool rest = true;
      for (int i = a; i < old - 1 - b; i++) rest &= !strcmp(w->ids[i], now->ids[i + 1]);
      if (rest) {
        memcpy(e[edits++], (uint32_t[]){2, (uint32_t)(old - 1 - b), (uint32_t)a, 1}, 16);
        uint64_t t = w->turns[old - 1 - b];
        memmove(w->turns + a + 1, w->turns + a, 8 * (size_t)(old - 1 - b - a)), w->turns[a] = t;
        a = old, b = 0;
      }
    }
    if (old - a - b > 0) memcpy(e[edits++], (uint32_t[]){1, (uint32_t)a, 0, (uint32_t)(old - a - b)}, 16);
    if (new - a - b > 0) {
      memcpy(e[edits++], (uint32_t[]){3, (uint32_t)a, 0, (uint32_t)(new - a - b)}, 16);
      for (int i = a; i < new - b; i++) put(&rows, i, of);
    }
    for (int i = 0; i < new; i++) {
      if (i >= a && i < new - b) continue;
      if (w->turns[i < a ? i : i - new + old] == now->turns[i]) continue;
      memcpy(e[edits++], (uint32_t[]){4, (uint32_t)i, o_count(&rows), 1}, 16);
      put(&rows, i, of);
    }
  }
  if (edits) u_change(u, 0, e, edits, &rows);
  else { AzaBuf b = o_done(&rows); aza_free(&b); }
  free(e);
  for (int i = 0; i < w->count; i++) free(w->ids[i]);
  free(w->ids), free(w->turns);
  w->ids = now->ids, w->turns = now->turns, w->count = now->count;
  *now = (Now){};
  return edits > 0;
}
static void puts_place(Out *o, int i, const void *of) { o_place(o, &places[((const int *)of)[i]]); }
typedef struct { const Place *p; const Shown *all; } InPlace;
static void puts_line(Out *o, int i, const void *of) {
  const InPlace *l = of;
  if (l->all[i].kind) o_item(o, l->all[i].kind, l->all[i].id, l->all[i].at);
  else o_msg(o, l->p, l->p->msgs[l->all[i].msg]);
}
static ChatBytes *look(ChatWatch *w) {                        // with the lock; NULL: nothing new
  Update u;
  u_begin(&u, w->first);
  if (!strcmp(w->topic, "rooms")) {
    int *order = malloc(sizeof(int) * (size_t)place_count), n = 0;
    for (int i = 0; i < place_count; i++) if (!places[i].gone) order[n++] = i;
    qsort(order, (size_t)n, sizeof *order, by_latest);
    Now now = {};
    for (int i = 0; i < n; i++) n_add(&now, places[order[i]].id, places[order[i]].turn);
    change(w, &now, &u, puts_place, order, 21);
    n_free(&now), free(order);
    if (w->first) { Out about = {.columns = 1}; o_int(&about, 1); u_whole(&u, 1, &about); }
  } else if (!strcmp(w->topic, "spaces")) {
    if (w->first) {
      Out o = {.columns = 7};
      for (int i = 0; i < place_count; i++) if (places[i].space) o_text(&o, places[i].id), o_text(&o, places[i].name), o_text(&o, places[i].face), o_text(&o, places[i].topic), o_int(&o, places[i].level), o_int(&o, 12), o_names(&o, places[i].people, places[i].people_count);
      u_whole(&u, 0, &o);
    }
  } else if (!strncmp(w->topic, "timeline:", 9)) {
    char id[256];
    snprintf(id, sizeof id, "%s", w->topic + 9);
    char *view = strchr(id, '|');
    if (view) *view++ = 0;
    const Place *p = place_of(id);
    if (p) {
      int n;
      Shown *all = timeline(p, view, &n);
      Now now = {};
      for (int i = 0; i < n; i++) n_add(&now, all[i].id, all[i].kind ? 0 : p->msgs[all[i].msg]->turn);
      change(w, &now, &u, puts_line, &(InPlace){p, all}, 34);
      n_free(&now), free(all);
      if (w->first) {
        Out about = {.columns = 4};
        o_int(&about, 0), o_text(&about, p->read >= 0 ? p->msgs[p->read]->id : NULL), o_int(&about, view ? 0 : p->history >> 8), o_int(&about, 1);
        u_whole(&u, 1, &about);
      }
    }
  } else if (!strcmp(w->topic, "events")) {
    if (event_count) {
      Out o = {.columns = 2};
      for (int i = 0; i < event_count; i++) o_text(&o, events[i].name), o_text(&o, events[i].json), free(events[i].name), free(events[i].json);
      event_count = 0;
      u_whole(&u, 0, &o);
    }
  } else if (strncmp(w->topic, "pages:", 6)) {
    AzaBuf typing = {};
    const char *s = state_get(w->topic);
    if (!strncmp(w->topic, "typing:", 7)) {
      const Place *p = place_of(w->topic + 7);
      aza_add_text(&typing, "[");
      for (int i = 0; p && i < p->typing_count; i++) aza_add_format(&typing, "%s\"%s\"", i ? "," : "", p->typing[i]);
      aza_add_text(&typing, "]");
      s = typing.at;
    }
    if (s && (!w->state || strcmp(s, w->state))) {
      free(w->state), w->state = strdup(s);
      Out o = {.columns = 1};
      o_text(&o, s);
      u_whole(&u, 0, &o);
    }
    aza_free(&typing);
  }
  if (!u.changes) return aza_free(&u.b), NULL;
  w->first = false;
  return u_done(&u);
}

// ---- answering

// What is done on the engine's thread, with what it needs. `a` and `b` are freed after it.
typedef struct Later {
  void (*f)(const struct Later *);
  uint64_t t;
  ChatEngine *e;
  ChatWatch *w;
  ChatDone done;
  ChatOpened opened;
  ChatMedia media;
  void (*got)(void *, uint64_t, uint64_t);
  void *of;
  const char *what, *says;
  char *a, *b;
  size_t length;
} Later;
static void runs(void *of) {
  Later *l = of;
  l->f(l), free(l->a), free(l->b), free(l);
  pthread_mutex_lock(&counting);
  if (!--under_way) pthread_cond_broadcast(&settled);
  pthread_mutex_unlock(&counting);
}
static void later_by(uint32_t ms, Later l) {
  pthread_mutex_lock(&counting);
  under_way++;
  pthread_mutex_unlock(&counting);
  aza_run_later(engine, ms, runs, memcpy(malloc(sizeof l), &l, sizeof l));
}
static void soon(Later l) { later_by(0, l); }
static void later(Later l) { later_by((uint32_t)(fake_delay * 1000), l); }
static void looks(const Later *l_) {                          // whoever waits is looked after
  for (bool again = true; again;) {
    again = false;
    pthread_mutex_lock(&lock);
    for (Watch *l = watches; l; l = l->next) {
      ChatWatch *w = l->w;
      if (!w->done) continue;
      ChatBytes *b = w->ended || w->e->closed ? NULL : look(w);
      if (!b && !w->ended && !w->e->closed) continue;
      ChatDone done = w->done;
      void *of = w->of;
      w->done = NULL;
      pthread_mutex_unlock(&lock);
      done(of, NULL, b);
      again = true;
      goto next;
    }
    pthread_mutex_unlock(&lock);
  next:;
  }
}
static void poke(void) { soon((Later){looks}); }
static bool was_cancelled(uint64_t t) { if (!t) return false; bool is = false; pthread_mutex_lock(&lock); for (int i = 0; i < 64; i++) is |= cancelled[i] == t; pthread_mutex_unlock(&lock); return is; }
void chat_cancel(ChatTicket t) { pthread_mutex_lock(&lock); cancelled[cancelled_at++ & 63] = t; pthread_mutex_unlock(&lock); }
static void did(const char *method, const char *json) {
  size_t n = strlen(fake_did), more = strlen(method) + (json ? strlen(json) : 0) + 3;
  if (more >= sizeof fake_did) return;
  while (n + more >= sizeof fake_did) { char *line = strchr(fake_did, '\n'); size_t cut = line ? (size_t)(line + 1 - fake_did) : n; memmove(fake_did, fake_did + cut, n - cut + 1); n -= cut; }
  snprintf(fake_did + n, sizeof fake_did - n, "%s %s\n", method, json ? json : "");
}
static char *failure(const char *method) {
  for (int i = 0; i < fail_count; i++) if (!strcmp(fails[i].method, method)) { char *p = fails[i].problem; free(fails[i].method); fails[i] = fails[--fail_count]; return p; }
  return fail_all ? strdup(fail_all) : NULL;
}
static void answer(uint64_t t, ChatDone done, void *of, char *problem, bool network, ChatBytes *b) {
  ChatProblem p = {.message = problem, .network = network, .status = problem && !network ? 403 : 0, .code = problem && !network ? "M_FORBIDDEN" : NULL};
  if (problem && problem[0] == '4' && !strncmp(problem + 3, " {", 2)) p.status = atoi(problem), p.body = problem + 4, p.code = NULL, p.message = "The server said no";   // fake_fail(…, "401 {…}")
  if (was_cancelled(t)) p.message = "Cancelled", p.cancelled = true, chat_bytes_drop(b), b = NULL, done(of, &p, NULL);
  else if (problem) chat_bytes_drop(b), done(of, &p, NULL);
  else done(of, NULL, b);
  free(problem);
}

static Msg *msg_of(Place *p, const char *item, int *at) {
  for (int i = 0; p && item && i < p->count; i++) if (!strcmp(p->msgs[i]->id, item) || (p->msgs[i]->txn && !strncmp(item, "txn:", 4) && !strcmp(p->msgs[i]->txn, item + 4))) { if (at) *at = i; return p->msgs[i]; }
  return NULL;
}
static void arrived(Place *p, Msg *m) {
  if (m->root) { Msg *r = msg_of(p, m->root, NULL); if (r) r->thread++, free(r->thread_text), r->thread_text = copy(m->text), free(r->thread_who), r->thread_who = strdup(m->who), r->turn = ++turn; }
  if (is_me(m->who)) p->read = p->count - 1, p->unread = p->mentions = 0;
  else p->unread++;
  p->turn = ++turn;
}
static void sent(const Later *l) {
  pthread_mutex_lock(&lock);
  Place *p = place_of(l->a);
  char it[256];
  snprintf(it, sizeof it, "txn:%s", l->b);
  Msg *m = msg_of(p, it, NULL);
  if (m && !offline) m->sending = -1, m->gone = -1, m->turn = ++turn, p->turn = turn;
  pthread_mutex_unlock(&lock);
  poke();
}
static void sent_later(const char *room, const char *txn) {
  char *r = strdup(room), *t = strdup(txn);
  later((Later){sent, .a = r, .b = t});
}
// Your account's data, and a room's packs of emoji: as they are written, and to begin with a few of the demo's pictures.
static struct { char type[64], *json; } account_data[16];
static char **account_data_at(const char *type) {
  int i = 0;
  while (i < 15 && *account_data[i].type && strcmp(account_data[i].type, type)) i++;
  if (!*account_data[i].type) snprintf(account_data[i].type, sizeof account_data[i].type, "%s", type);
  return &account_data[i].json;
}
static const char *emotes_of(const char *type) {
  if (!strcmp(type, "im.ponies.user_emotes"))
    return "{\"images\":{\"manifold\":{\"url\":\"mxc://demo/manifold.png\"},\"topology\":{\"url\":\"mxc://demo/topology.png\",\"usage\":[\"emoticon\"]},"
           "\"proof\":{\"url\":\"mxc://demo/manifold.png\",\"usage\":[\"sticker\"],\"body\":\"A proof\",\"info\":{\"w\":256,\"h\":256}},\"knot\":{\"url\":\"mxc://demo/topology.png\",\"usage\":[\"sticker\"]},"
           "\"party_blob\":{\"url\":\"mxc://demo/topology.png\"},\"shrug_cat\":{\"url\":\"mxc://demo/manifold.png\"},\"wave\":{\"url\":\"mxc://demo/topology.png\"}}}";
  if (!strcmp(type, "im.ponies.emote_rooms")) return "{\"rooms\":{\"!math-general:example.org\":{\"\":{}}}}";
  return NULL;
}
#define S(k) aza_json_str(aza_json_get(a, k)).at
static char *call(const char *method, const AzaJson *a) {     // with the lock; the answer as JSON, from malloc, or NULL
  const char *room = S("roomId") ? S("roomId") : aza_json_str(a).at, *item = S("itemId") ? S("itemId") : S("eventId");
  Place *p = room ? place_of(room) : NULL;
  Msg *m = msg_of(p, item, NULL);
  if (!strcmp(method, "send") || !strcmp(method, "sendSticker")) {
    if (!p) return NULL;
    bool sticker = method[4] != 0;
    int at = -1;
    if (S("replyTo")) msg_of(p, S("replyTo"), &at);
    char txn[64];
    snprintf(txn, sizeof txn, "%s", S("transactionId") ? S("transactionId") : "");
    if (!*txn) snprintf(txn, sizeof txn, "t%llu", ++turn);
    Msg *n = add_msg(p, "jules", (int64_t)time(NULL) * 1000);
    n->txn = strdup(txn), n->sending = 0, n->reply = at, n->text = copy(S("body")), n->root = copy(S("threadRoot"));
    if (sticker) n->kind = 8, n->file = copy(S("body")), n->source = format_of("{\"url\":\"%s\"}", S("url")), n->w = n->h = 160, n->text = NULL;
    n->mentions = names_in(aza_json_path(a, "mentions.userIds"), &n->mention_count, true);
    arrived(p, n), sent_later(room, txn);
  } else if (!strcmp(method, "edit") && m) free(m->text), m->text = copy(S("body")), m->edited = true, m->turn = ++turn, p->turn = turn;
  else if (!strcmp(method, "react") && m) react(m, "jules", S("key"));
  else if (!strcmp(method, "redact") && m) m->kind = 11, free(m->text), m->text = NULL, m->react_count = 0, m->turn = ++turn, p->turn = turn;
  else if (!strcmp(method, "retrySend") && m) m->sending = 0, m->turn = ++turn, sent_later(room, m->txn);
  else if (!strcmp(method, "pin") && p && item) {
    bool on = aza_json_true(aza_json_get(a, "pinned"));
    for (int i = 0; i < p->pinned_count; i++) if (!strcmp(p->pinned[i], item)) free(p->pinned[i]), p->pinned[i] = p->pinned[--p->pinned_count], i--;
    if (on) p->pinned = realloc(p->pinned, sizeof(char *) * (size_t)(p->pinned_count + 1)), p->pinned[p->pinned_count++] = strdup(item);
    p->turn = ++turn;
  } else if (!strcmp(method, "forward")) {
    Place *to = S("to") ? place_of(S("to")) : NULL;
    if (to && m) { Msg *n = add_msg(to, "jules", (int64_t)time(NULL) * 1000); n->kind = m->kind, n->text = copy(m->text), n->source = copy(m->source), n->file = copy(m->file), n->w = m->w, n->h = m->h; arrived(to, n); }
  } else if (!strcmp(method, "markRead") && p) p->unread = p->mentions = 0, p->marked = false, p->read = p->count - 1, p->turn = ++turn;
  else if (!strcmp(method, "setMarkedUnread") && p) p->marked = aza_json_true(aza_json_get(a, "unread")), p->turn = ++turn;
  else if (!strcmp(method, "setFavourite") && p) p->favourite = aza_json_true(aza_json_get(a, "favourite")), p->turn = ++turn;
  else if (!strcmp(method, "setLowPriority") && p) p->low = aza_json_true(aza_json_get(a, "lowPriority")), p->turn = ++turn;
  else if (!strcmp(method, "setNotificationMode") && p) free(p->tells), p->tells = strcmp(S("mode"), "default") ? copy(S("mode")) : NULL, p->turn = ++turn;
  else if (!strcmp(method, "setRoomName") && p) free(p->name), p->name = copy(S("name")), p->turn = ++turn;
  else if (!strcmp(method, "setRoomTopic") && p) free(p->topic), p->topic = copy(S("topic")), p->turn = ++turn;
  else if ((!strcmp(method, "leaveRoom") || !strcmp(method, "rejectInvite")) && p) p->gone = true;
  else if (!strcmp(method, "joinRoom")) { Place *q = S("idOrAlias") ? place_of(S("idOrAlias")) : NULL; if (q) q->invite = false, q->turn = ++turn; return format_of("\"%s\"", S("idOrAlias") ? S("idOrAlias") : ""); }
  else if (!strcmp(method, "createRoom") || !strcmp(method, "dmRoom")) return strdup("\"!dm-mira:example.org\"");
  else if (!strcmp(method, "permissions")) return strdup("{\"canSend\":true,\"canRedactOther\":true,\"canInvite\":true,\"canKick\":true,\"canBan\":true,\"canPin\":true,\"canStartCall\":true,\"canChangeName\":true,\"canChangeTopic\":true}");
  else if (!strcmp(method, "isBridged")) return strdup("false");
  else if (!strcmp(method, "notification")) {                 // as the extension asks for it
    char *n;
    asprintf(&n, "{\"roomName\":\"%s\",\"isDm\":%s,\"senderId\":\"@mira:example.org\",\"senderName\":\"%s\",\"senderAvatar\":\"%s\",\"text\":\"Are you coming along on Sunday?\",\"decrypted\":true,\"mention\":false}",
             p ? p->name : "Chat", p && !strncmp(p->id, "!dm-", 4) ? "true" : "false", name_of("mira"), face_of("mira"));
    return n;
  }
  else if (!strcmp(method, "editableSpaces")) return strdup("[\"!space-agora:example.org\"]");
  else if (!strcmp(method, "notificationSettings")) return strdup("{\"groups\":\"mentions\",\"dms\":\"all\",\"userMention\":true,\"roomMention\":true,\"invites\":true,\"calls\":true,\"keywords\":[\"gödel\"]}");
  else if (!strcmp(method, "enableRecovery") || !strcmp(method, "resetRecoveryKey")) return strdup("\"EsTb AAAA BBBB CCCC DDDD EEEE FFFF GGGG HHHH JJJJ KKKK LLLL\"");
  else if (!strcmp(method, "accountUrl")) return strdup("\"https://account.example.org\"");
  else if (!strcmp(method, "permalink")) return strdup("\"https://matrix.to/#/!paradoxes:example.org\"");
  else if (!strcmp(method, "profile")) { const char *u = S("userId") ? S("userId") : aza_json_str(a).at; char *s; asprintf(&s, "{\"displayName\":\"%s\",\"avatarUrl\":\"%s\"}", name_of(u ? u : "mira"), face_of(u ? u : "mira") ? face_of(u ? u : "mira") : ""); return s; }
  else if (!strcmp(method, "getAccountData")) {
    const char *type = aza_json_str(a).at, *is = type ? *account_data_at(type) ? *account_data_at(type) : emotes_of(type) : NULL;
    return is ? strdup(is) : NULL;
  } else if (!strcmp(method, "roomState")) {
    if (!S("type") || strcmp(S("type"), "im.ponies.room_emotes") || !room || strcmp(room, "!math-general:example.org")) return strdup("[]");
    return strdup("[{\"type\":\"im.ponies.room_emotes\",\"state_key\":\"\",\"content\":{\"pack\":{\"display_name\":\"Mathematics\"},\"images\":{\"klein\":{\"url\":\"mxc://demo/manifold.png\"},\"torus\":{\"url\":\"mxc://demo/topology.png\"}}}}]");
  } else if (!strcmp(method, "setAccountData")) {
    if (S("type")) {
      AzaBuf its = {};
      aza_json_put(&(AzaJsonOut){.buf = &its}, aza_json_get(a, "content"));
      char **at = account_data_at(S("type"));
      free(*at), *at = its.at;
    }
    // The settings say so too.
    AzaArena arena = {};
    const AzaJson *now = aza_json_read(&arena, aza_str(state_get("settings")), NULL), *c = aza_json_get(a, "content");
    AzaBuf b = {};
    AzaJsonOut o = {.buf = &b};
    const char *type = S("type") ? S("type") : "", *of[][3] = {{"network.aza.chat.privacy", "privacy", NULL}, {"network.aza.chat.reactions", "reactions", "reactions"}, {"network.aza.chat.space_order", "spaceOrder", "order"}, {"", "ignored", NULL}};
    aza_json_open(&o);
    for (int i = 0; i < 4; i++) aza_json_key(&o, of[i][1]), aza_json_put(&o, !strcmp(type, of[i][0]) ? of[i][2] ? aza_json_get(c, of[i][2]) : c : aza_json_get(now, of[i][1]));
    aza_json_close(&o);
    state_set("settings", b.at);
    aza_free(&b), aza_arena_free(&arena);
  } else if (!strcmp(method, "api")) {
    AzaStr path = aza_json_str(aza_json_get(a, "path"));
    ptrdiff_t data = aza_find(path, AZA_STR("/account_data/"));
    if (data >= 0) {
      const char *type = path.at + data + 14, *is = *account_data_at(type) ? *account_data_at(type) : emotes_of(type);
      return strdup(is ? is : "{}");
    }
    if (aza_find(path, AZA_STR("/presence/")) >= 0) {
      const char *how = "offline";
      for (int i = 0; i < 10; i++) { char s[64], t[64]; snprintf(s, sizeof s, "%s%%3A", people[i]), snprintf(t, sizeof t, "here:%s", people[i]); if (aza_find(path, aza_str(s)) >= 0) how = state_get(t) ? state_get(t) : i == 1 || i == 2 || i == 7 || i == 8 ? "online" : "offline"; }
      char *s;
      asprintf(&s, "{\"presence\":\"%s\",\"currently_active\":true,\"last_active_ago\":1000}", how);
      return s;
    }
    if (aza_find(path, AZA_STR("media/config")) >= 0) return strdup("{\"m.upload.size\":104857600}");
    if (aza_find(path, AZA_STR("preview_url")) >= 0) return strdup("{\"og:title\":\"A long title of a page that somebody linked to\",\"og:description\":\"What the page says about itself, in a line or two.\",\"og:site_name\":\"example.org\",\"og:image\":\"mxc://demo/manifold.png\",\"og:image:width\":256,\"og:image:height\":256}");
    if (aza_find(path, AZA_STR("/profile/")) >= 0 && aza_find(path, AZA_STR("jules")) < 0 && !getenv("FAKE_PROFILE")) return strdup("{}");
    if (aza_find(path, AZA_STR("/profile/")) >= 0) return strdup(getenv("FAKE_PROFILE") ? getenv("FAKE_PROFILE") : "{\"m.color_preference\":{\"on_dark\":\"#88a6e0\",\"on_light\":\"#4a6fa5\"}}");
    if (aza_find(path, AZA_STR("/devices")) >= 0) return strdup("{\"devices\":[{\"device_id\":\"FAKE\",\"display_name\":\"Chat on iPhone\",\"last_seen_ts\":1767000000000,\"last_seen_ip\":\"10.0.0.2\"},{\"device_id\":\"OTHER\",\"display_name\":\"Chat on the web\",\"last_seen_ts\":1766900000000}]}");
    return strdup("{}");
  }
  return NULL;
}
static void calls(const Later *l) {
  AzaArena arena = {};
  const AzaJson *a = *l->b ? aza_json_read(&arena, aza_str(l->b), NULL) : NULL;
  pthread_mutex_lock(&lock);
  did(l->a, l->b);
  char *problem = l->e->closed ? strdup("The account is closed") : *l->b && !a ? strdup("That isn't JSON") : failure(l->a), *out = problem ? NULL : call(l->a, a);
  bool net = offline;
  pthread_mutex_unlock(&lock);
  ChatBytes *b = out ? text_of(out) : NULL;
  free(out), aza_arena_free(&arena);
  answer(l->t, l->done, l->of, problem, net, b);
  poke();
}
ChatTicket chat_call(ChatEngine *e, const char *method, const char *json, ChatDone done, void *of) {
  char *name = strdup(method), *arg = strdup(json ? json : "");
  pthread_mutex_lock(&lock);
  uint64_t t = next_ticket++;
  pthread_mutex_unlock(&lock);
  later((Later){calls, .t = t, .e = e, .done = done, .of = of, .a = name, .b = arg});
  return t;
}
static void found(Out *o, const Place *p, const Msg *m) {
  o_text(o, m->id), o_text(o, p->id), o_text(o, m->who), o_text(o, name_of(m->who)), o_text(o, face_of(m->who)), o_int(o, m->at), o_text(o, m->text ? m->text : ""), o_null(o), o_text(o, "1");
}
static void lists(const Later *l) {
  const char *name = l->a;
  AzaArena arena = {};
  const AzaJson *a = aza_json_read(&arena, aza_str(l->b), NULL);
  pthread_mutex_lock(&lock);
  did(name, l->b);
  char *problem = l->e->closed ? strdup("The account is closed") : failure(name);
  Update u;
  u_begin(&u, 1);
  if (!strcmp(name, "members") || !strcmp(name, "searchUsers")) {
    const Place *p = aza_json_str(a).at ? place_of(aza_json_str(a).at) : NULL;
    Out o = {.columns = 7};
    int n = p ? p->people_count : 10;
    for (int i = 0; i < n; i++) { const char *w = p ? p->people[i] : user_id(people[i]); o_text(&o, w), o_text(&o, name_of(w)), o_text(&o, face_of(w)), o_text(&o, "join"), o_int(&o, i == 0 ? 100 : i == 1 ? 50 : 0), o_text(&o, i == 0 ? "admin" : "user"), o_int(&o, 0); }
    u_whole(&u, 0, &o);
  } else if (!strcmp(name, "searchPage")) {
    Out o = {.columns = 9}, about = {.columns = 2}, stills = {.columns = 1};
    unsigned kinds = 0;
    AZA_EACH(k, aza_json_get(a, "kinds")) for (unsigned i = 0; i < 4; i++) if (aza_same(aza_json_str(k), aza_str((const char *[]){"photo", "link", "file", "voice"}[i]))) kinds |= 1u << i;
    AzaStr term = aza_json_str(aza_json_get(a, "term"));
    const AzaJson *in = aza_json_get(a, "roomIds");
    AzaBuf low = {};
    for (size_t i = 0; i < term.length; i++) aza_add_byte(&low, (uint8_t)(term.at[i] >= 'A' && term.at[i] <= 'Z' ? term.at[i] + 32 : term.at[i]));
    for (int i = 0; i < place_count && (low.length || kinds); i++) {
      bool is = !in || !in->first;
      AZA_EACH(r, in) is |= aza_same(aza_json_str(r), aza_str(places[i].id));
      for (int k = places[i].count; is && k--;) {
        const Msg *m = places[i].msgs[k];
        unsigned of = m->kind == 3 || m->kind == 4 ? 1 : m->kind == 7 || m->kind == 5 ? 4 : m->kind == 6 ? 8 : m->text && strstr(m->text, "https://") ? 2 : 0;
        if (low.length ? !m->text || !strcasestr(m->text, low.at) : false) continue;
        if (kinds && !(kinds & of)) continue;
        found(&o, &places[i], m), o_text(&stills, of != 1 ? NULL : m->kind == 3 && !m->thumb ? m->source : m->thumb);
      }
    }
    aza_free(&low);
    u_whole(&u, 0, &o), o_int(&about, 0), o_int(&about, 0), u_whole(&u, 1, &about), u_whole(&u, 2, &stills);
  } else if (!strcmp(name, "roomPreview")) {
    const Place *p = aza_json_str(a).at ? place_of(aza_json_str(a).at) : NULL;
    Out o = {.columns = 34};
    for (int i = p ? (p->count > 16 ? p->count - 16 : 0) : 0; p && i < p->count; i++) if (!p->msgs[i]->root) o_msg(&o, p, p->msgs[i]);
    u_whole(&u, 0, &o);
  } else { Out o = {.columns = 8}; u_whole(&u, 0, &o); }
  bool net = offline;
  pthread_mutex_unlock(&lock);
  aza_arena_free(&arena);
  answer(l->t, l->done, l->of, problem, net, u_done(&u));
}
ChatTicket chat_list(ChatEngine *e, const char *method, const char *json, ChatDone done, void *of) {
  char *name = strdup(method), *arg = strdup(json ? json : "");
  pthread_mutex_lock(&lock);
  uint64_t t = next_ticket++;
  pthread_mutex_unlock(&lock);
  later((Later){lists, .t = t, .e = e, .done = done, .of = of, .a = name, .b = arg});
  return t;
}

// ---- watches

ChatWatch *chat_watch(ChatEngine *e, const char *topic) {
  ChatWatch *w = calloc(1, sizeof *w);
  w->e = e, w->first = true;
  snprintf(w->topic, sizeof w->topic, "%s", topic);
  w->link.w = w;
  pthread_mutex_lock(&lock);
  w->link.next = watches, watches = &w->link;
  pthread_mutex_unlock(&lock);
  return w;
}
void chat_next(ChatWatch *w, ChatDone done, void *of) {
  pthread_mutex_lock(&lock);
  w->done = done, w->of = of;
  pthread_mutex_unlock(&lock);
  poke();
}
static void ends(const Later *l_) {
  ChatWatch *w = l_->w;
  pthread_mutex_lock(&lock);
  for (Watch **l = &watches; *l; l = &(*l)->next) if (*l == &w->link) { *l = w->link.next; break; }
  pthread_mutex_unlock(&lock);
  for (int i = 0; i < w->count; i++) free(w->ids[i]);
  free(w->ids), free(w->turns), free(w->state), free(w);
}
void chat_watch_end(ChatWatch *w) {
  pthread_mutex_lock(&lock);
  w->ended = true;
  pthread_mutex_unlock(&lock);
  poke();
  soon((Later){ends, .w = w});
}

// ---- opening

static void starts(void *of) { engine = aza_pool_new("fake engine", 1); }
void chat_start(void) {
  static dispatch_once_t once;
  dispatch_once_f(&once, NULL, starts);
}
const char *chat_version(void) { return "made up"; }
static void opens(const Later *l) {
  pthread_mutex_lock(&lock);
  build();
  did("open", NULL);
  char *problem = failure("open");
  bool in = fake_signed_in;
  pthread_mutex_unlock(&lock);
  static int id;
  ChatEngine *e = calloc(1, sizeof *e);
  e->sync = l->length, e->id = ++id;
  if (problem || !in) free(e), e = NULL, l->opened(l->of, &(ChatProblem){.message = problem ? problem : "Not signed in"}, NULL), free(problem);
  else l->opened(l->of, NULL, e);
}
void chat_open(const char *folder, const uint8_t key[32], bool sync, ChatOpened done, void *of) {
  chat_start();
  later((Later){opens, .length = sync, .opened = done, .of = of});
}
const char *chat_user(const ChatEngine *e) { return FAKE_ME; }
const char *chat_device(const ChatEngine *e) { return "FAKE"; }
const char *chat_homeserver(const ChatEngine *e) { return "https://example.org"; }
void chat_wake(ChatEngine *e) { poke(); }
static void frees(void *e) { free(e); }
static void closed(const Later *l) { if (l->done) l->done(l->of, NULL, NULL); aza_run_later(engine, 1024, frees, l->e); }
static void end(ChatEngine *e, const char *how, ChatDone done, void *of) {
  pthread_mutex_lock(&lock);
  e->closed = true;
  did(how, NULL);
  if (*how == 'l') fake_signed_in = false;
  pthread_mutex_unlock(&lock);
  poke();
  later((Later){closed, .e = e, .done = done, .of = of});
}
void chat_close(ChatEngine *e, ChatDone done, void *of) { end(e, "close", done, of); }
void chat_logout(ChatEngine *e, const char *folder, ChatDone done, void *of) { end(e, "logout", done, of); }
static void said_later(const Later *l) {
  pthread_mutex_lock(&lock);
  did(l->what, NULL);
  char *p = failure(l->what);
  bool net = offline;
  pthread_mutex_unlock(&lock);
  answer(0, l->done, l->of, p, net, l->says ? text_of(l->says) : NULL);
}
static ChatTicket say_later(const char *what, const char *json, ChatDone done, void *of) {
  chat_start();
  later((Later){said_later, .what = what, .says = json, .done = done, .of = of});
  return 0;
}
const char *fake_ways;
ChatTicket chat_discover(const char *server, ChatDone done, void *of) { return say_later("discover", fake_ways ? fake_ways : getenv("FAKE_WAYS") ? getenv("FAKE_WAYS") : "{\"homeserver\":\"https://example.org\",\"slidingSync\":true,\"supportsOAuth\":true,\"supportsPassword\":true}", done, of); }
#define WHOSE "{\"userId\":\"" FAKE_ME "\",\"deviceId\":\"FAKE\",\"homeserver\":\"https://example.org\"}"
ChatTicket chat_oauth_start(const char *r, const char *c, const char *n, ChatDone done, void *of) { return say_later("oauth_start", "https://example.org/authorize", done, of); }
// On the device it was before, as a session that ended is gone on with: the made-up one is always the same.
ChatTicket chat_oauth_start_on(const char *r, const char *c, const char *n, const char *on, ChatDone done, void *of) { return chat_oauth_start(r, c, n, done, of); }
ChatTicket chat_password_on(const char *u, const char *p, const char *d, const char *on, ChatDone done, void *of) { return chat_password(u, p, d, done, of); }
ChatTicket chat_oauth_finish(const char *callback, ChatDone done, void *of) { fake_signed_in = true; return say_later("oauth_finish", WHOSE, done, of); }
void chat_oauth_abort(void) {}
ChatTicket chat_password(const char *u, const char *p, const char *d, ChatDone done, void *of) { fake_signed_in = true; return say_later("password", WHOSE, done, of); }
ChatTicket chat_delete_stores(const char *folder, ChatDone done, void *of) { return say_later("delete_stores", NULL, done, of); }

// ---- pages: each 256 messages of the long chat, by its number >> 8

ChatBytes *chat_page_table(ChatEngine *e, const char *room, int64_t below, const int64_t *only, size_t count) {
  pthread_mutex_lock(&lock);
  const Place *p = place_of(room);
  Out o = {.columns = 7};
  int64_t n = p ? p->history >> 8 : 0;
  if (n > below) n = below;
  for (int64_t i = 0; i < (only ? (int64_t)count : n); i++) {
    int64_t at = only ? only[i] : i;
    if (at < 0 || at >= n) continue;
    o_int(&o, at), o_int(&o, 1), o_int(&o, 256), o_int(&o, history_at(p, (uint32_t)at << 8));
    uint16_t shape[18] = {256, 90, 0, 1, 250, 0, 16, 4, 192, 0, 1700, 1100, 850, 620, 520, 420, 380, 340};
    AzaBuf b = {};
    aza_add(&b, aza_bytes(shape, 36));
    o_blob(&o, &b), o_null(&o), o_null(&o);
  }
  Update u;
  u_begin(&u, 1), u_whole(&u, 0, &o);
  pthread_mutex_unlock(&lock);
  return u_done(&u);
}
ChatBytes *chat_pages(ChatEngine *e, const char *room, const int64_t *at, size_t count) {
  pthread_mutex_lock(&lock);
  const Place *p = place_of(room);
  Out about = {.columns = 3};
  Update u;
  u_begin(&u, 1);
  for (size_t k = 0; k < count; k++) {
    Out o = {.columns = 34};
    int64_t from = at[k] << 8, to = from + 256;
    bool there = p && at[k] >= 0 && from < p->history, before = there && from > 0, after = there && to < p->history;
    if (there) for (int64_t i = from - before; i < to + after; i++) o_history(&o, p, (uint32_t)i);
    u_whole(&u, (uint32_t)k, &o);
    o_int(&about, at[k]), o_int(&about, before), o_int(&about, after);
  }
  u_whole(&u, 100, &about);
  pthread_mutex_unlock(&lock);
  return u_done(&u);
}
bool chat_find_page(ChatEngine *e, const char *room, const char *event, uint64_t ms, int64_t *page) {
  pthread_mutex_lock(&lock);
  const Place *p = place_of(room);
  bool there = false;
  unsigned n;
  if (p && p->history && event && sscanf(event, "$fiveyear-%u", &n) == 1 && n < p->history) *page = n >> 8, there = true;
  if (p && p->history && !event) { uint32_t lo = 0, hi = p->history - 1; while (lo < hi) { uint32_t m = (lo + hi + 1) / 2; if (history_at(p, m) <= (int64_t)ms) lo = m; else hi = m - 1; } *page = lo >> 8, there = true; }
  pthread_mutex_unlock(&lock);
  return there;
}
void chat_measured(ChatEngine *e, const char *room, const char *look, const int64_t *at, const double *heights, size_t count) {}

// ---- media: the demo's pictures

static ChatBytes *picture(const char *source) {
  const char *s = strstr(source, "mxc://demo/");
  if (!s) return NULL;
  char name[128], path[512];
  snprintf(name, sizeof name, "%s", s + 11);
  name[strcspn(name, "\"}/ ")] = 0;
  const char *roots[] = {getenv("FAKE_IMAGES"), "web/lib/demo/img", "../web/lib/demo/img"};
  for (int i = 0; i < 3; i++) {
    AzaBuf b = {};
    if (!roots[i]) continue;
    snprintf(path, sizeof path, "%s/%s", roots[i], name);
    if (aza_read_file(&b, path, NULL)) { ChatBytes *out = bytes_of(b.at, b.length); aza_free(&b); return out; }
  }
  return NULL;
}
ChatBytes *chat_preview(ChatEngine *e, const char *source) { return picture(source); }
static void finds(const Later *l) {
  ChatBytes *b = offline ? NULL : picture(l->a);
  ChatProblem p = {.message = was_cancelled(l->t) ? "Cancelled" : offline ? "Offline" : "Not found", .status = offline ? 0 : 404, .network = offline, .cancelled = was_cancelled(l->t)};
  l->media(l->of, b ? NULL : &p, b, b ? "image/png" : NULL);
}
ChatTicket chat_media(ChatEngine *e, const char *source, uint32_t side, bool animated, bool again, ChatMedia done, void *of) {
  char *s = strdup(source);
  uint64_t t = __atomic_add_fetch(&next_ticket, 1, __ATOMIC_RELAXED);
  later((Later){finds, .t = t, .media = done, .of = of, .a = s});
  return t;
}
static void writes(const Later *l) {
  ChatBytes *b = offline ? NULL : picture(l->a);
  FILE *f = b && !was_cancelled(l->t) ? fopen(l->b, "wb") : NULL;
  for (size_t at = 0, n = b ? b->length : 0; f && at < n;) {   // in four parts
    size_t part = n / 4 + 1 < n - at ? n / 4 + 1 : n - at;
    fwrite((const char *)b->at + at, 1, part, f), fflush(f), at += part;
    if (l->got) l->got(l->of, at, n);
  }
  ChatProblem p = {.message = was_cancelled(l->t) ? "Cancelled" : offline ? "Offline" : "Not found", .status = offline || was_cancelled(l->t) ? 0 : 404, .network = offline, .cancelled = was_cancelled(l->t)};
  if (f) fclose(f);
  l->done(l->of, f ? NULL : &p, NULL);
  chat_bytes_drop(b);
}
ChatTicket chat_media_to(ChatEngine *e, const char *source, const char *path, void (*got)(void *, uint64_t, uint64_t), ChatDone done, void *of) {
  char *s = strdup(source), *to = strdup(path);
  uint64_t t = __atomic_add_fetch(&next_ticket, 1, __ATOMIC_RELAXED);
  later((Later){writes, .t = t, .got = got, .done = done, .of = of, .a = s, .b = to});
  return t;
}
ChatTicket chat_upload(ChatEngine *e, ChatGiven bytes, const char *kind, ChatDone done, void *of) {
  if (bytes.free) bytes.free(bytes.of);
  return say_later("upload", "mxc://demo/topology.png", done, of);
}
static void sends(const Later *l) {
  AzaArena arena = {};
  const AzaJson *a = aza_json_read(&arena, aza_str(l->a), NULL);
  pthread_mutex_lock(&lock);
  did("sendFile", l->a);
  char *problem = failure("sendFile");
  Place *p = S("roomId") ? place_of(S("roomId")) : NULL;
  if (p && !problem) {
    Msg *m = add_msg(p, "jules", (int64_t)time(NULL) * 1000);
    const char *k = S("kind") ? S("kind") : "file";
    m->kind = !strcmp(k, "image") ? 3 : !strcmp(k, "video") ? 4 : !strcmp(k, "audio") ? 5 : !strcmp(k, "voice") ? 6 : 7;
    m->txn = copy(S("localId")), m->sending = 0, m->gone = .5, m->bytes = (int64_t)l->length, m->file = copy(S("filename")), m->text = copy(S("caption")), m->source = strdup("{\"url\":\"mxc://demo/topology.png\"}");
    m->w = (int)aza_json_int(aza_json_get(a, "width"), 0), m->h = (int)aza_json_int(aza_json_get(a, "height"), 0), m->lasts = aza_json_int(aza_json_get(a, "durationMs"), 0), m->root = copy(S("threadRoot"));
    arrived(p, m);
    if (m->txn) sent_later(p->id, m->txn);
  }
  pthread_mutex_unlock(&lock);
  aza_arena_free(&arena);
  answer(0, l->done, l->of, problem, offline, NULL);
  poke();
}
ChatTicket chat_send_file(ChatEngine *e, const char *json, ChatGiven bytes, ChatGiven thumb, ChatDone done, void *of) {
  char *arg = strdup(json);
  size_t length = bytes.length;
  if (bytes.free) bytes.free(bytes.of);
  if (thumb.free) thumb.free(thumb.of);
  later((Later){sends, .length = length, .done = done, .of = of, .a = arg});
  return 0;
}
void chat_shrink_with(uint8_t *(*shrink)(const uint8_t *picture, size_t length, size_t *out)) {}
void chat_fetch_pictures(int allowed) {}
bool chat_blurhash(const uint8_t *rgba, uint32_t w, uint32_t h, char out[static 128]) { strcpy(out, "LEHV6nWB2yk8pyo0adR*.7kCMdnj"); return true; }

// ---- what a test does to the world

#define WORLD(...) do { chat_start(); pthread_mutex_lock(&lock); build(); __VA_ARGS__; pthread_mutex_unlock(&lock); poke(); } while (0)
void fake_did_clear(void) { pthread_mutex_lock(&lock); *fake_did = 0; pthread_mutex_unlock(&lock); }
void fake_say(const char *room, const char *who, const char *text) { WORLD(Place *p = place_of(room); if (p) { Msg *m = add_msg(p, who, (int64_t)time(NULL) * 1000); m->text = strdup(text); arrived(p, m); }); }
void fake_say_as(const char *room, const char *json) {
  AzaArena arena = {};
  const AzaJson *a = aza_json_read(&arena, aza_str(json), NULL);
  static const char *const kinds[] = {"text", "quiet", "emote", "image", "video", "audio", "voice", "file", "sticker", "location", "poll", "deleted", "locked", "event", "call", "unknown"};
  WORLD(Place *p = place_of(room); if (p && a) {
    Msg *m = add_msg(p, S("who") ? S("who") : "mira", aza_json_int(aza_json_get(a, "at"), (int64_t)time(NULL) * 1000));
    for (int i = 0; i < 16; i++) if (S("kind") && !strcmp(S("kind"), kinds[i])) m->kind = i;
    m->text = copy(S("text")), m->html = copy(S("html")), m->file = copy(S("file")), m->source = copy(S("source")), m->thumb = copy(S("thumb")), m->blur = copy(S("blur")), m->wave = copy(S("wave")), m->root = copy(S("root"));
    m->w = (int)aza_json_int(aza_json_get(a, "w"), 0), m->h = (int)aza_json_int(aza_json_get(a, "h"), 0), m->lasts = aza_json_int(aza_json_get(a, "lasts"), 0), m->bytes = aza_json_int(aza_json_get(a, "bytes"), 0);
    m->thread = (int)aza_json_int(aza_json_get(a, "thread"), 0); if (m->thread) m->thread_who = strdup(user_id("tobi")), m->thread_text = strdup("the last word on it");
    int64_t reply = aza_json_int(aza_json_get(a, "reply"), -1); m->reply = reply < 0 ? -1 : p->count - 2 - (int)reply;
    m->edited = aza_json_true(aza_json_get(a, "edited")), m->moves = aza_json_true(aza_json_get(a, "moves"));
    if (aza_json_true(aza_json_get(a, "failed"))) m->sending = 1;
    if (aza_json_true(aza_json_get(a, "sending"))) m->sending = 0, m->gone = aza_json_number(aza_json_get(a, "gone"), -1);
    if (m->sending >= 0) m->txn = strdup(m->id + 1);
    m->mentions = names_in(aza_json_get(a, "mentions"), &m->mention_count, true), m->answers = names_in(aza_json_get(a, "answers"), &m->answer_count, false), m->readers = names_in(aza_json_get(a, "readers"), &m->reader_count, true);
    arrived(p, m);
  });
  aza_arena_free(&arena);
}
#define THE(back) (p && p->count > back ? p->msgs[p->count - 1 - back] : NULL)
void fake_edit(const char *room, int back, const char *text) { WORLD(Place *p = place_of(room); Msg *m = THE(back); if (m) free(m->text), m->text = strdup(text), m->edited = true, m->turn = ++turn, p->turn = turn); }
void fake_react(const char *room, int back, const char *who, const char *key) { WORLD(Place *p = place_of(room); Msg *m = THE(back); if (m) react(m, who, key)); }
void fake_delete(const char *room, int back) { WORLD(Place *p = place_of(room); Msg *m = THE(back); if (m) m->kind = 11, free(m->text), m->text = NULL, m->react_count = 0, m->turn = ++turn, p->turn = turn); }
void fake_read(const char *room, const char *who, int back) {
  WORLD(Place *p = place_of(room); const char *u = user_id(who);
    for (int i = 0; p && i < p->count; i++) for (int k = 0; k < p->msgs[i]->reader_count; k++) if (!strcmp(p->msgs[i]->readers[k], u)) free(p->msgs[i]->readers[k]), p->msgs[i]->readers[k] = p->msgs[i]->readers[--p->msgs[i]->reader_count], p->msgs[i]->turn = ++turn;
    Msg *m = THE(back); if (m) m->readers = realloc(m->readers, sizeof(char *) * (size_t)(m->reader_count + 1)), m->readers[m->reader_count++] = strdup(u), m->turn = ++turn);
}
void fake_typing(const char *room, const char *who, bool on) {
  WORLD(Place *p = place_of(room); const char *u = user_id(who);
    if (p) { for (int i = 0; i < p->typing_count; i++) if (!strcmp(p->typing[i], u)) free(p->typing[i]), p->typing[i] = p->typing[--p->typing_count], i--;
      if (on) p->typing = realloc(p->typing, sizeof(char *) * (size_t)(p->typing_count + 1)), p->typing[p->typing_count++] = strdup(u);
      p->turn = ++turn; });
}
void fake_here(const char *who, const char *presence) { char t[64]; snprintf(t, sizeof t, "here:%s", who); WORLD(state_set(t, presence)); }
void fake_state(const char *topic, const char *json) { WORLD(state_set(topic, json)); }
void fake_event(const char *name, const char *json) { WORLD(if (event_count < 64) events[event_count].name = strdup(name), events[event_count++].json = strdup(json ? json : "null")); }
void fake_fail(const char *method, const char *problem) {
  pthread_mutex_lock(&lock);
  if (!method) free(fail_all), fail_all = copy(problem);
  else if (fail_count < 16) fails[fail_count].method = strdup(method), fails[fail_count++].problem = strdup(problem);
  pthread_mutex_unlock(&lock);
}
void fake_offline(bool on) {
  WORLD(offline = on; free(fail_all); fail_all = on ? strdup("You’re offline") : NULL;
    state_set("session", on ? "{\"status\":\"ready\",\"userId\":\"" FAKE_ME "\",\"displayName\":\"Jules\",\"avatarUrl\":\"mxc://demo/jules.png\",\"sync\":\"offline\",\"syncing\":false}" : "{\"status\":\"ready\",\"userId\":\"" FAKE_ME "\",\"displayName\":\"Jules\",\"avatarUrl\":\"mxc://demo/jules.png\",\"sync\":\"live\",\"syncing\":false}"));
}
void fake_settle(void) { chat_start(); pthread_mutex_lock(&counting); while (under_way) pthread_cond_wait(&settled, &counting); pthread_mutex_unlock(&counting); }
void fake_reset(void) {                                       // what was is left where it is: a test ends soon
  fake_settle();
  pthread_mutex_lock(&lock);
  places = NULL, place_count = place_room = 0, event_count = fail_count = 0, fail_all = NULL, offline = false, *fake_did = 0, fake_signed_in = true;
  aza_free(&states);
  pthread_mutex_unlock(&lock);
}

#ifdef TEST_FAKE
#include "rows.h"
static void got(void *of, const ChatProblem *p, ChatBytes *b) { printf("%s: %s %zu bytes\n", (char *)of, p ? p->message : "ok", b ? chat_bytes_length(b) : 0); chat_bytes_drop(b); }
static ChatEngine *it;
static void opened(void *of, const ChatProblem *p, ChatEngine *e) { it = e; }
int main(void) {
  chat_open("x", (uint8_t[32]){}, true, opened, NULL), fake_settle();
  ChatWatch *r = chat_watch(it, "rooms"), *t = chat_watch(it, "timeline:!paradoxes:example.org");
  chat_next(r, got, "rooms"), chat_next(t, got, "talk"), fake_settle();
  chat_next(r, got, "rooms again"), chat_next(t, got, "talk again"), fake_say("!paradoxes:example.org", "mira", "hello"), fake_settle();
  chat_next(t, got, "talk, sent"), chat_call(it, "send", "{\"roomId\":\"!paradoxes:example.org\",\"body\":\"hi\",\"transactionId\":\"a\"}", got, "send"), fake_settle();
  chat_list(it, "searchPage", "{\"term\":\"box\"}", got, "search"), fake_settle();
  struct timespec a, b;
  clock_gettime(CLOCK_MONOTONIC, &a);
  chat_bytes_drop(chat_pages(it, FAKE_LONG, (int64_t[]){100}, 1));
  clock_gettime(CLOCK_MONOTONIC, &b);
  printf("a page: %.2f ms\n%s", (b.tv_sec - a.tv_sec) * 1e3 + (b.tv_nsec - a.tv_nsec) / 1e6, fake_did);
  chat_watch_end(r), chat_watch_end(t), chat_close(it, got, "close"), fake_settle();
}
#endif
