// The engine for the apps: include/chat_engine.h says what each function does.
//
// Whoever calls never waits: what waits runs on a pool. Every answer is given on one thread, one after another in the order they came about, with no
// lock held, so whoever is told may call back in. Each is given once, whatever becomes of what was asked.

#include "include/chat_engine.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>

#include "../.deps/protocol/c/base/snap.h"
#include "media.h"
#include "engine.h"
#include "signin.h"

// ---- bytes

struct ChatBytes { _Atomic uint32_t holds; size_t length; void *at; };
static const uint64_t NO_BYTES;

static ChatBytes *bytes_of(AzaBuf *b) {  // taken over
  ChatBytes *c = AZA_NEW(ChatBytes);
  c->holds = 1, c->length = b->length, c->at = b->at;
  *b = (AzaBuf){0};
  return c;
}
static ChatBytes *bytes_text(AzaStr s) {
  if (!s.at) return NULL;
  AzaBuf b = {0};
  aza_add(&b, s), aza_add_byte(&b, 0), b.length--;
  return bytes_of(&b);
}
const void *chat_bytes_at(const ChatBytes *b) { return b && b->at ? b->at : &NO_BYTES; }
size_t chat_bytes_length(const ChatBytes *b) { return b ? b->length : 0; }
ChatBytes *chat_bytes_hold(ChatBytes *b) { if (b) atomic_fetch_add(&b->holds, 1); return b; }
void chat_bytes_drop(ChatBytes *b) { if (b && atomic_fetch_sub(&b->holds, 1) == 1) free(b->at), free(b); }

// ---- telling

typedef enum { TELL_DONE, TELL_MEDIA, TELL_OPENED, TELL_GOT, TELL_FREE } TellKind;
typedef void (*Got)(void *of, uint64_t so_far, uint64_t length);
typedef struct Tell {
  TellKind kind;
  union { ChatDone done; ChatMedia media; ChatOpened opened; Got got; void (*free)(void *of); } to;
  void *of;
  bool good;
  Problem problem;
  ChatBytes *bytes;
  char *type;
  ChatEngine *engine;
  uint64_t so_far, length;
  struct Tell *next;
} Tell;

static struct { pthread_mutex_t lock; Tell *first, **last; AzaSignal *any; AzaPool *pool; Map asks; uint64_t tickets; } all = {.lock = PTHREAD_MUTEX_INITIALIZER, .last = &all.first};

static void tell_one(Tell *t) {
  ChatProblem p = {.message = t->problem.message, .code = *t->problem.code ? t->problem.code : NULL, .body = t->problem.body, .status = t->problem.status, .network = t->problem.is == NO_NETWORK, .cancelled = t->problem.is == CANCELLED};
  const ChatProblem *said = t->good ? NULL : &p;
  switch (t->kind) {
    case TELL_DONE: if (t->to.done) t->to.done(t->of, said, t->bytes); else chat_bytes_drop(t->bytes); break;
    case TELL_MEDIA: if (t->to.media) t->to.media(t->of, said, t->bytes, t->type); else chat_bytes_drop(t->bytes); break;
    case TELL_OPENED: if (t->to.opened) t->to.opened(t->of, said, t->engine); break;
    case TELL_GOT: if (t->to.got) t->to.got(t->of, t->so_far, t->length); break;
    case TELL_FREE: t->to.free(t->of); break;
  }
  problem_free(&t->problem), free(t->type), free(t);
}

static void teller(void *unused) {
  (void)unused;
  for (;;) {
    aza_wait(all.any, NULL, AZA_FOREVER);
    for (;;) {
      pthread_mutex_lock(&all.lock);
      Tell *t = all.first;
      if (t && !(all.first = t->next)) all.last = &all.first;
      pthread_mutex_unlock(&all.lock);
      if (!t) break;
      tell_one(t);
    }
  }
}

static void begin_all(void) {
  all.any = aza_signal_new(), all.pool = aza_pool_new("chat-open", 16);
  aza_thread_new("chat", AZA_QUICK, teller, NULL);
}
static void ready(void) { static pthread_once_t once = PTHREAD_ONCE_INIT; pthread_once(&once, begin_all); }

static void tell_locked(const Tell *what) {
  Tell *t = AZA_NEW(Tell);
  *t = *what, t->next = NULL;
  *all.last = t, all.last = &t->next;
  aza_raise(all.any);
}
static void tell(const Tell *what) { ready(), pthread_mutex_lock(&all.lock), tell_locked(what), pthread_mutex_unlock(&all.lock); }

// ---- what's asked. LOOKS stops when it's cancelled; DOES goes on, and only whoever waited is told.

typedef enum { LOOKS, DOES } AskKind;
typedef struct Ask {
  char ticket[24];
  AskKind kind;
  bool answered;
  Tell to;               // how it's told, and whom
  AzaCancel *cancel;
  Engine *e;
  void (*run)(struct Ask *a);
  char *text[4];         // may be secrets
  Got got;
  ChatGiven given, small;
  uint32_t side;
  bool animated, again;
} Ask;

static Ask *ask_new(AskKind kind, void (*run)(Ask *a), ChatDone done, void *of) {
  ready();
  Ask *a = AZA_NEW(Ask);
  a->kind = kind, a->run = run, a->to = (Tell){.kind = TELL_DONE, .to.done = done, .of = of};
  return a;
}
static char *copied(const char *s) { return aza_text(s ? aza_str(s) : S("")); }

// Whatever is given is given back if somebody else answered first.
static void answer(Ask *a, Problem *p, ChatBytes *bytes, char *type) {
  pthread_mutex_lock(&all.lock);
  bool first = !a->answered;
  a->answered = true;
  if (first) {
    Tell t = a->to;
    t.good = !p, t.bytes = bytes, t.type = type;
    if (p) t.problem = *p, *p = (Problem){0};
    tell_locked(&t);
  }
  pthread_mutex_unlock(&all.lock);
  if (!first) chat_bytes_drop(bytes), free(type);
  if (p) problem_free(p);
}
static void answer_as(Ask *a, bool good, Problem *p, ChatBytes *bytes) { answer(a, good ? NULL : p, good ? bytes : (chat_bytes_drop(bytes), NULL), NULL); if (good) problem_free(p); }

static void ask_free(void *of) {
  Ask *a = of;
  pthread_mutex_lock(&all.lock);
  map_take(&all.asks, aza_str(a->ticket));
  pthread_mutex_unlock(&all.lock);
  Problem p = {.is = CANCELLED, .message = "Cancelled"};  // it never ran, or was cut off
  answer(a, &p, NULL, NULL);
  aza_cancel_drop(a->cancel);
  for (int i = 0; i < 4; i++) if (a->text[i]) aza_wipe(a->text[i], strlen(a->text[i])), free(a->text[i]);
  ChatGiven *given[] = {&a->given, &a->small};
  for (int i = 0; i < 2; i++) if (given[i]->free) tell(&(Tell){.kind = TELL_FREE, .to.free = given[i]->free, .of = given[i]->of});
  free(a);
}

static void run_ask(void *of) { Ask *a = of; a->run(a); ask_free(a); }
static void run_with(Engine *e, void *of) { Ask *a = of; a->e = e; e->doing += a->kind == DOES; a->run(a); e->doing -= a->kind == DOES; }

static ChatTicket ask_go(Ask *a, ChatEngine *e);

void chat_cancel(ChatTicket t) {
  char ticket[24];
  snprintf(ticket, sizeof ticket, "%llu", (unsigned long long)t);
  pthread_mutex_lock(&all.lock);
  Ask *a = map_get(&all.asks, aza_str(ticket));
  AzaCancel *cancel = a && a->kind == LOOKS && a->cancel ? aza_cancel_hold(a->cancel) : NULL;
  if (a && !a->answered) {
    Tell said = a->to;
    said.problem = (Problem){.is = CANCELLED, .message = "Cancelled"};
    a->answered = true, tell_locked(&said);
  }
  pthread_mutex_unlock(&all.lock);
  if (cancel) aza_cancel(cancel), aza_cancel_drop(cancel);
}

void chat_start(void) { ready(); }
const char *chat_version(void) { return "4.0.2"; }

// ---- signing in

static void discover(Ask *a) {
  AzaArena arena = {0};
  Problem p = {0};
  AzaStr out = AZA_NONE;
  bool good = signin_discover(&arena, aza_str(a->text[0]), &out, &p);
  answer_as(a, good, &p, bytes_text(out)), aza_arena_free(&arena);
}
static void oauth_start(Ask *a) {
  AzaArena arena = {0};
  Problem p = {0};
  AzaStr out = AZA_NONE;
  bool good = signin_browser(&arena, aza_str(a->text[0]), aza_str(a->text[1]), aza_str(a->text[2]), aza_str(a->text[3]), &out, &p);
  answer_as(a, good, &p, bytes_text(out)), aza_arena_free(&arena);
}
static void whose(Ask *a, bool good, Problem *p) {
  AzaArena arena = {0};
  answer_as(a, good, p, good ? bytes_text(signin_whose(&arena)) : NULL), aza_arena_wipe(&arena);
}
static void oauth_finish(Ask *a) { Problem p = {0}; bool good = signin_browser_back(aza_str(a->text[0]), &p); whose(a, good, &p); }
static void password(Ask *a) { Problem p = {0}; bool good = signin_password(aza_str(a->text[0]), aza_str(a->text[1]), aza_str(a->text[2]), aza_str(a->text[3]), &p); whose(a, good, &p); }
static void delete_stores(Ask *a) { Problem p = {0}; bool good = account_delete(a->text[0], &p); answer_as(a, good, &p, NULL); }

static ChatTicket outside(Ask *a, const char *one, const char *two, const char *three, const char *four) {
  a->text[0] = copied(one), a->text[1] = copied(two), a->text[2] = copied(three), a->text[3] = copied(four);
  return ask_go(a, NULL);
}
ChatTicket chat_discover(const char *server, ChatDone done, void *of) { return outside(ask_new(LOOKS, discover, done, of), server, NULL, NULL, NULL); }
ChatTicket chat_oauth_start(const char *redirect, const char *client, const char *name, ChatDone done, void *of) { return chat_oauth_start_on(redirect, client, name, NULL, done, of); }
ChatTicket chat_oauth_start_on(const char *redirect, const char *client, const char *name, const char *on, ChatDone done, void *of) { return outside(ask_new(LOOKS, oauth_start, done, of), redirect, client, name, on); }
ChatTicket chat_oauth_finish(const char *callback, ChatDone done, void *of) { return outside(ask_new(LOOKS, oauth_finish, done, of), callback, NULL, NULL, NULL); }
void chat_oauth_abort(void) { signin_abort(); }
ChatTicket chat_password(const char *user, const char *password_, const char *device, ChatDone done, void *of) { return chat_password_on(user, password_, device, NULL, done, of); }
ChatTicket chat_password_on(const char *user, const char *password_, const char *device, const char *on, ChatDone done, void *of) { return outside(ask_new(LOOKS, password, done, of), user, password_, device, on); }
ChatTicket chat_delete_stores(const char *folder, ChatDone done, void *of) { return outside(ask_new(DOES, delete_stores, done, of), folder, NULL, NULL, NULL); }

// ---- an account. What the screens watch is done in order, by the thread that answers them: what they ask of it waits in a line, which outlives the
// account, as they do.

typedef enum { ORDER_WATCH, ORDER_NEXT, ORDER_END } OrderKind;
typedef struct Order { OrderKind kind; ChatWatch *w; Tell to; struct Order *next; } Order;
typedef struct { _Atomic uint32_t holds; pthread_mutex_t lock; Order *first, **last; AzaSignal *signal; bool over; } Line;
struct ChatWatch { Line *line; Feed *feed; char *topic; };
struct ChatEngine { Engine *e; Line *line; };

static Line *line_new(void) {
  Line *l = AZA_NEW(Line);
  l->holds = 1, l->last = &l->first;
  pthread_mutex_init(&l->lock, NULL);
  return l;
}
static void line_drop(Line *l) { if (atomic_fetch_sub(&l->holds, 1) == 1) pthread_mutex_destroy(&l->lock), free(l); }
static void watch_free(ChatWatch *w) { line_drop(w->line), free(w->topic), free(w); }

static void told_update(void *of, const Problem *p, AzaBuf *update) {
  Tell *t = of;
  t->good = !p;
  if (p) t->problem = problem_copy(p);
  else if (update->length) t->bytes = bytes_of(update);
  tell(t), free(t);
}

static void orders(Engine *e, void *of) {
  Line *l = of;
  for (;;) {
    pthread_mutex_lock(&l->lock);
    Order *o = l->first;
    l->signal = e->screens;
    if (o && !(l->first = o->next)) l->last = &l->first;
    if (!o && e->closed) l->over = true, l->signal = NULL;  // the last look: whoever asks after this hears that it has ended
    pthread_mutex_unlock(&l->lock);
    if (!o) return;
    if (o->kind == ORDER_WATCH) o->w->feed = feed_open(e, o->w->topic);
    else if (o->kind == ORDER_NEXT) {
      Tell *t = AZA_NEW(Tell);
      *t = o->to, feed_next(o->w->feed, told_update, t);
    } else feed_end(o->w->feed), watch_free(o->w);
    free(o);
  }
}

static void order(OrderKind kind, ChatWatch *w, Tell to) {
  Line *l = w->line;
  pthread_mutex_lock(&l->lock);
  bool over = l->over;
  if (!over) {
    Order *o = AZA_NEW(Order);
    *o = (Order){kind, w, to, NULL};
    *l->last = o, l->last = &o->next;
    if (l->signal) aza_raise(l->signal);
  }
  pthread_mutex_unlock(&l->lock);
  if (!over) return;
  if (kind == ORDER_NEXT) to.good = true, tell(&to);  // it has ended
  if (kind == ORDER_END) watch_free(w);
}

ChatWatch *chat_watch(ChatEngine *e, const char *topic) {
  ChatWatch *w = AZA_NEW(ChatWatch);
  w->line = e->line, atomic_fetch_add(&w->line->holds, 1), w->topic = copied(topic);
  order(ORDER_WATCH, w, (Tell){0});
  return w;
}
void chat_next(ChatWatch *w, ChatDone done, void *of) { order(ORDER_NEXT, w, (Tell){.kind = TELL_DONE, .to.done = done, .of = of}); }
void chat_watch_end(ChatWatch *w) { if (w) order(ORDER_END, w, (Tell){0}); }

static ChatTicket ask_go(Ask *a, ChatEngine *e) {
  if (e) a->cancel = aza_cancel_new(e->e->life);
  pthread_mutex_lock(&all.lock);
  ChatTicket t = ++all.tickets;
  snprintf(a->ticket, sizeof a->ticket, "%llu", (unsigned long long)t);
  map_put(&all.asks, aza_str(a->ticket), a);
  pthread_mutex_unlock(&all.lock);
  if (e) engine_go(e->e, run_with, a, ask_free);
  else if (!aza_run(all.pool, run_ask, a)) ask_free(a);
  return t;
}

typedef struct { char *folder; uint8_t key[32]; bool sync; ChatOpened done; void *of; } Open;
static void open_account(void *of) {
  Open *o = of;
  Tell t = {.kind = TELL_OPENED, .to.opened = o->done, .of = o->of};
  Line *line = line_new();
  Engine *e = account_open(o->folder, o->key, o->sync, orders, line, &t.problem);
  if (e) {
    problem_free(&t.problem);
    pthread_mutex_lock(&line->lock), line->signal = e->screens, pthread_mutex_unlock(&line->lock);
    t.good = true, t.engine = AZA_NEW(ChatEngine), *t.engine = (ChatEngine){e, line};
  } else line_drop(line), problem(&t.problem, STORE, "Something went wrong in Chat's engine");
  tell(&t);
  aza_wipe(o->key, 32), free(o->folder), free(o);
}
void chat_open(const char *folder, const uint8_t key[32], bool sync, ChatOpened done, void *of) {
  ready();
  Open *o = AZA_NEW(Open);
  *o = (Open){.folder = copied(folder), .sync = sync, .done = done, .of = of};
  memcpy(o->key, key, 32);
  aza_run(all.pool, open_account, o);
}

const char *chat_user(const ChatEngine *e) { return e ? e->e->me.at : NULL; }
const char *chat_device(const ChatEngine *e) { return e ? e->e->device.at : NULL; }
const char *chat_homeserver(const ChatEngine *e) { return e ? e->e->server.at : NULL; }
static void wake(Engine *e, void *of) { (void)of, account_wake(e); }
void chat_wake(ChatEngine *e) { if (e) engine_go(e->e, wake, NULL, NULL); }

typedef struct { ChatEngine *e; char *folder; bool out; Tell to; } Leave;
static void leave(void *of) {
  Leave *l = of;
  l->to.good = true;
  if (l->e) {
    if (l->out) l->to.good = account_logout(l->e->e, l->folder, &l->to.problem);
    else account_close(l->e->e);
    line_drop(l->e->line), free(l->e);
  }
  if (l->to.good) problem_free(&l->to.problem);
  tell(&l->to);
  free(l->folder), free(l);
}
static void leaves(ChatEngine *e, const char *folder, bool out, ChatDone done, void *of) {
  ready();
  Leave *l = AZA_NEW(Leave);
  *l = (Leave){e, copied(folder), out, {.kind = TELL_DONE, .to.done = done, .of = of}};
  aza_run(all.pool, leave, l);
}
void chat_close(ChatEngine *e, ChatDone done, void *of) { leaves(e, NULL, false, done, of); }
void chat_logout(ChatEngine *e, const char *folder, ChatDone done, void *of) { leaves(e, folder, true, done, of); }

// ---- requests

static void call(Ask *a) {
  AzaArena arena = {0};
  Problem p = {0};
  AzaStr out = AZA_NONE;
  bool good = ops_call(a->e, &arena, aza_str(a->text[0]), aza_str(a->text[1]), &out, &p);
  answer_as(a, good, &p, good ? bytes_text(out) : NULL), aza_arena_wipe(&arena);
}
static void list(Ask *a) {
  Problem p = {0};
  AzaBuf out = {0};
  bool good = ops_list(a->e, aza_str(a->text[0]), aza_str(a->text[1]), &out, &p);
  answer_as(a, good, &p, good ? bytes_of(&out) : NULL), aza_free(&out);
}
static ChatTicket request(ChatEngine *e, AskKind kind, void (*run)(Ask *a), const char *method, const char *json, ChatDone done, void *of) {
  Ask *a = ask_new(kind, run, done, of);
  a->text[0] = copied(method), a->text[1] = copied(json);
  return ask_go(a, e);
}
ChatTicket chat_call(ChatEngine *e, const char *method, const char *json, ChatDone done, void *of) { return request(e, DOES, call, method, json, done, of); }
ChatTicket chat_list(ChatEngine *e, const char *method, const char *json, ChatDone done, void *of) { return request(e, LOOKS, list, method, json, done, of); }

// ---- read at once

static ChatBytes *rows_or(bool good, AzaBuf *out) {
  if (good) return bytes_of(out);
  aza_free(out);
  return NULL;
}
ChatBytes *chat_page_table(ChatEngine *e, const char *room, int64_t below, const int64_t *only, size_t count) {
  AzaBuf out = {0};
  return rows_or(archive_table(e->e->store, aza_str(room), below, only, only ? count : 0, &out, NULL), &out);
}
ChatBytes *chat_pages(ChatEngine *e, const char *room, const int64_t *at, size_t count) {
  AzaBuf out = {0};
  return rows_or(archive_pages(e->e->store, e->e->me, aza_str(room), at, count, &out, NULL), &out);
}
bool chat_find_page(ChatEngine *e, const char *room, const char *event, uint64_t ms, int64_t *page) {
  Count at = {0};
  if (!archive_find_page(e->e->store, aza_str(room), aza_str(event), ms, &at, NULL) || !at.is) return false;
  if (page) *page = (int64_t)at.n;
  return true;
}
ChatBytes *chat_preview(ChatEngine *e, const char *source) {
  AzaArena arena = {0};
  AzaStr small = AZA_NONE;
  AzaBuf b = {0};
  bool there = archive_small(e->e->store, &arena, aza_str(source), &small, NULL) && small.length;
  if (there) aza_add(&b, small);
  aza_arena_free(&arena);
  return there ? bytes_of(&b) : NULL;
}
void chat_measured(ChatEngine *e, const char *room, const char *look, const int64_t *at, const double *heights, size_t count) { archive_measured(e->e->store, aza_str(room), aza_str(look), at, heights, count); }

// ---- media

static void media(Ask *a) {
  Problem p = {0};
  Media m = {0};
  bool good = media_get(a->e, aza_str(a->text[0]), a->side, a->animated, a->again, a->cancel, &m, &p);
  answer(a, good ? NULL : &p, good ? bytes_of(&m.bytes) : NULL, good ? m.type : NULL);
  if (good) problem_free(&p);
}
ChatTicket chat_media(ChatEngine *e, const char *source, uint32_t side, bool animated, bool again, ChatMedia done, void *of) {
  Ask *a = ask_new(LOOKS, media, NULL, NULL);
  a->to = (Tell){.kind = TELL_MEDIA, .to.media = done, .of = of};
  a->text[0] = copied(source), a->side = side, a->animated = animated, a->again = again;
  return ask_go(a, e);
}

static void arrives(void *of, uint64_t so_far, uint64_t length) {
  Ask *a = of;
  pthread_mutex_lock(&all.lock);
  if (!a->answered && a->got) tell_locked(&(Tell){.kind = TELL_GOT, .to.got = a->got, .of = a->to.of, .so_far = so_far, .length = length});
  pthread_mutex_unlock(&all.lock);
}
static void media_to(Ask *a) {
  Problem p = {0};
  bool good = media_file(a->e, aza_str(a->text[0]), a->text[1], a->cancel, arrives, a, &p);
  answer_as(a, good, &p, NULL);
}
ChatTicket chat_media_to(ChatEngine *e, const char *source, const char *path, void (*got)(void *of, uint64_t so_far, uint64_t length), ChatDone done, void *of) {
  Ask *a = ask_new(LOOKS, media_to, done, of);
  a->text[0] = copied(source), a->text[1] = copied(path), a->got = got;
  return ask_go(a, e);
}

static void upload(Ask *a) {
  AzaArena arena = {0};
  Problem p = {0};
  AzaStr address = AZA_NONE;
  bool good = media_upload(a->e, &arena, aza_bytes(a->given.at ? a->given.at : "", a->given.length), aza_str(a->text[0]), &address, &p);
  answer_as(a, good, &p, good ? bytes_text(address) : NULL), aza_arena_free(&arena);
}
ChatTicket chat_upload(ChatEngine *e, ChatGiven bytes, const char *kind, ChatDone done, void *of) {
  Ask *a = ask_new(LOOKS, upload, done, of);
  a->text[0] = copied(kind), a->given = bytes;
  return ask_go(a, e);
}

static void given_back(void *of) {
  ChatGiven *g = of;
  if (g->free) tell(&(Tell){.kind = TELL_FREE, .to.free = g->free, .of = g->of});
  free(g);
}
static void send_file(Ask *a) {
  Problem p = {0};
  Upload u = {0};
  ChatGiven *given[] = {&a->given, &a->small}, *kept[2] = {0};
  for (int i = 0; i < 2; i++) if (given[i]->at || !i) kept[i] = AZA_NEW(ChatGiven), *kept[i] = *given[i], *given[i] = (ChatGiven){0};
  u.bytes = aza_bytes(kept[0]->at ? kept[0]->at : "", kept[0]->length), u.free = given_back, u.of = kept[0];
  if (kept[0]->grows) u.flow = kept[0]->grows, u.bytes = AZA_NONE;   // the engine's from here on
  if (kept[1]) u.small = aza_bytes(kept[1]->at, kept[1]->length), u.free_small = given_back, u.of_small = kept[1];
  bool good = ops_file(a->e, aza_str(a->text[0]), &u, &p);
  answer_as(a, good, &p, NULL);
}
ChatTicket chat_send_file(ChatEngine *e, const char *json, ChatGiven bytes, ChatGiven thumbnail, ChatDone done, void *of) {
  Ask *a = ask_new(DOES, send_file, done, of);
  a->text[0] = copied(json), a->given = bytes, a->small = thumbnail;
  return ask_go(a, e);
}

void chat_shrink_with(uint8_t *(*shrink)(const uint8_t *picture, size_t length, size_t *out_length)) { if (shrink) pictures_shrink(shrink); }
void chat_fetch_pictures(int allowed) { pictures_allow(allowed <= 0 ? PICTURES_NONE : allowed == 1 ? PICTURES_SMALL : PICTURES_ALL); }
