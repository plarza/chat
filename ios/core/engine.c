// One account over many openings: what is asked waits while its files are closed, and what is followed goes on afterwards.
//
// `guard` is over all of this and is held for a few instructions, never while anything of somebody else's is called but the engine's own functions, which only leave
// word. Whoever has az_lock may take it, and never the other way round: so the engine's thread, which waits for az_lock to give an answer, holds up nobody.
#include "engine.h"

#include <assert.h>
#include <os/lock.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

#include "task.h"

typedef enum { ASK_CALL, ASK_LIST, ASK_MEDIA, ASK_MEDIA_TO, ASK_UPLOAD, ASK_FILE } AskKind;
typedef struct Ask {
  struct Ask *next, *prev;
  AskKind kind;
  uint64_t id, whose;                                         // which account's
  uint64_t on;                                                // the opening it was asked in; 0: it waits for one
  ChatTicket ticket;
  bool cancelled;
  char *method, *json, *path;                                 // for media: its source, the file it goes to
  uint32_t side;
  bool animated, again;
  ChatGiven bytes, small;
  char *why;                                                  // answered without the engine
  union { Answered answered; Listed listed; Fetched fetched; Arrived arrived; } done;
  Arrives got;
  void *of;
} Ask;

struct Follow {
  Follow *next, *prev;
  char *topic;
  void (*changed)(void *of, RowsUpdate update, bool first);
  void (*state)(void *of, const AzaJson *state);
  void *of;
  uint64_t whose, on;
  ChatWatch *watch;                                           // while one is there, one `next` is under way, or its answer is being told
  int holds;
  bool ended;                                                 // nobody follows any more
  bool dead;                                                  // there is no such topic, or no such account
  bool telling;
  pthread_t teller;
};

typedef enum { STEP_OPEN, STEP_PAUSE, STEP_RESUME, STEP_END } StepKind;
typedef struct Step {
  struct Step *next;
  StepKind kind;
  char *folder;
  uint8_t key[32];
  bool sync, logout;
  uint64_t whose;
  EngineDone done;
  void *of;
  char *problem;
} Step;

static pthread_mutex_t guard = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t told = PTHREAD_COND_INITIALIZER;        // a follow's callback has returned
static struct {
  AzaPool *pool;                                              // one thread, for answers nobody else gives
  Step *first, *last;
  bool moving;                                                // a step is under way
  uint64_t numbers, latest;                                   // of accounts: the one asked for last, 0 for none
  uint64_t whose;                                             // the account there is, open or not; 0: none
  char *folder;                                               // its, or of the last that couldn't be opened
  uint8_t key[32];
  bool sync;
  ChatEngine *engine;                                         // NULL while it is closed
  uint64_t opening;                                           // goes up with each
  int holds;
  Step *closing;                                              // it closes as the last hold is given back
  ChatEngine *closes;
  char *failure;                                              // it couldn't be opened again: what is asked is told so, until it can
  Ask *asks;                                                  // all that aren't answered; the oldest is `asks->prev`
  Follow *follows;
} E;

#define CUT "Chat was closed before the server answered"
#define OUT "Signed out"
#define GIVEN_UP "Cancelled"

// ==== words ========================================================================================

#define OFFLINE "Couldn’t reach your server. Check your connection"

static bool is_code(AzaStr s) {                               // M_FORBIDDEN, invalid_grant: for programs
  size_t n = 0, bars = 0;
  for (; n < s.length; n++) {
    char c = s.at[n];
    if (c == '_') bars++;
    else if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.')) return false;
  }
  return bars > 0;
}
// The server's own reason where it has one ("Wrong username or password"): its first line, without its code and without a full stop. Else ours.
void problem_words(const ChatProblem *p, char *out, size_t size) {
  *out = 0;
  if (p->cancelled) return;
  if (p->network) { strlcpy(out, OFFLINE, size); return; }
  AzaStr code = aza_str(p->code), line = aza_trim(aza_str(p->message ? p->message : ""));
  if (line.length) line = aza_upto(line, strcspn(line.at, "\r\n"));
  if (aza_starts(line, AZA_STR("M_"))) {
    ptrdiff_t end = aza_find(line, AZA_STR(":"));
    if (end > 0 && is_code(aza_upto(line, (size_t)end))) line = aza_trim(aza_from(line, (size_t)end + 1));
  }
  if (is_code(line) || (code.length && aza_same(line, code)) || aza_starts(line, AZA_STR("Request failed ("))) line = AZA_NONE;
  const char *ours = NULL;
  if (aza_same(code, AZA_STR("M_NOT_FOUND"))) ours = "That isn’t there any more";
  else if (aza_same(code, AZA_STR("M_TOO_LARGE")) || p->status == 413) ours = "That’s too big for your server";
  else if (aza_same(code, AZA_STR("M_UNKNOWN_TOKEN"))) ours = "Your server signed you out";
  else if (aza_starts(line, AZA_STR("Malformed data"))) ours = "Your server’s answer couldn’t be read";   // the rest is a parser's
  else if (aza_starts(line, AZA_STR("Unknown room "))) ours = "That chat isn’t there any more";              // and here the room's id
  else if (!line.length) {
    if (aza_same(code, AZA_STR("M_LIMIT_EXCEEDED")) || p->status == 429) ours = "Too many requests. Try again in a moment";
    else if (aza_same(code, AZA_STR("M_FORBIDDEN")) || p->status == 403) ours = "You don’t have permission to do that here";
    else if (p->status == 408 || p->status == 504) ours = "Your server took too long. Try again in a moment";
    else if (p->status >= 500) ours = "Your server has trouble right now. Try again in a moment";
    else ours = "That didn’t work";
  }
  if (ours) { strlcpy(out, ours, size); return; }
  size_t at = 0, cut = line.length;                           // 120 letters: more can't be read in the time it is there
  for (int letters = 0; at < line.length; at++) {
    if ((line.at[at] & 0xc0) == 0x80) continue;
    if (++letters == 118) cut = at;
    if (letters > 120) break;
  }
  bool longer = at < line.length;
  if (longer) line.length = cut;
  else if (aza_ends(line, AZA_STR("."))) line.length--;
  snprintf(out, size, "%.*s%s", AZA_ARG(line), longer ? "…" : "");
}
bool problem_offline(const char *problem) { return problem && !strcmp(problem, OFFLINE); }

enum { WORDS = 512 };                                         // 120 letters of four bytes, and more
static const char *words(const ChatProblem *p, const char *otherwise, char out[static WORDS]) {
  problem_words(p, out, WORDS);
  return *out ? out : otherwise;
}

static char *copy(const char *s) { return s ? aza_text(aza_str(s)) : NULL; }

static void lock(void) {
  pthread_mutex_lock(&guard);
  if (!E.pool) E.pool = aza_pool_new("chat-answers", 1);
}
static void unlock(void) { pthread_mutex_unlock(&guard); }

// ==== asking =======================================================================================

static _Thread_local int status;
int ask_status(void) { return status; }

static void answered(void *of, const ChatProblem *p, ChatBytes *b);
static void fetched(void *of, const ChatProblem *p, ChatBytes *b, const char *kind);
static void arrives(void *of, uint64_t so_far, uint64_t length) {
  Ask *a = of;
  lock();                                                     // whoever asked is through with it
  unlock();
  if (a->got) a->got(a->of, so_far, length);
}

static void link_ask(Ask *a) {                                // the newest is first
  if (E.asks) {
    a->next = E.asks, a->prev = E.asks->prev;
    E.asks->prev->next = a, E.asks->prev = a;
  } else a->next = a->prev = a;
  E.asks = a;
}
static void unlink_ask(Ask *a) {
  if (a->next == a) E.asks = NULL;
  else {
    a->next->prev = a->prev, a->prev->next = a->next;
    if (E.asks == a) E.asks = a->next;
  }
  a->next = a->prev = NULL;
}

static void give_back(ChatGiven *g) {
  if (g->free) g->free(g->of);
  *g = (ChatGiven){};
}
static void free_ask(Ask *a) {
  give_back(&a->bytes), give_back(&a->small);
  if (a->json) aza_wipe(a->json, strlen(a->json));            // a recovery key, a password: only the engine knows which
  free(a->method), free(a->json), free(a->path), free(a->why), free(a);
}

// With the guard, and an engine that is open.
static void start(Ask *a) {
  ChatEngine *e = E.engine;
  a->on = E.opening;
  switch (a->kind) {
    case ASK_CALL: a->ticket = chat_call(e, a->method, a->json, answered, a); break;
    case ASK_LIST: a->ticket = chat_list(e, a->method, a->json, answered, a); break;
    case ASK_MEDIA: a->ticket = chat_media(e, a->method, a->side, a->animated, a->again, fetched, a); break;
    case ASK_MEDIA_TO: a->ticket = chat_media_to(e, a->method, a->path, arrives, answered, a); break;
    case ASK_UPLOAD: {
      ChatGiven bytes = a->bytes;
      a->bytes = (ChatGiven){};                               // the engine's from here on
      a->ticket = chat_upload(e, bytes, a->method, answered, a);
      break;
    }
    case ASK_FILE: {
      ChatGiven bytes = a->bytes, small = a->small;
      a->bytes = a->small = (ChatGiven){};
      a->ticket = chat_send_file(e, a->json, bytes, small, answered, a);
      break;
    }
  }
}

// Only looks: asked again when it was cut off by the files being closed, and nobody notices.
static bool only_looks(const Ask *a) {
  static const char *const names[] = {"accountUrl", "editableSpaces", "eventSource", "findPage", "getAccountData", "held", "ignoredUsers", "isBridged",
    "notificationSettings", "permalink", "permissions", "profile", "roomEvents", "roomState"};
  if (a->kind == ASK_LIST || a->kind == ASK_MEDIA || a->kind == ASK_MEDIA_TO) return true;
  if (a->kind != ASK_CALL) return false;
  for (size_t i = 0; i < sizeof names / sizeof *names; i++)
    if (!strcmp(a->method, names[i])) return true;
  return !strcmp(a->method, "api") && a->json && !strncmp(a->json, "{\"method\":\"GET\"", 15);   // as ask_server writes it
}

static void tell(Ask *a, const char *problem, ChatBytes *b, const char *kind) {
  switch (a->kind) {
    case ASK_LIST:
      if (a->done.listed) a->done.listed(a->of, problem, b);
      break;
    case ASK_MEDIA:
      if (a->done.fetched) a->done.fetched(a->of, problem, b, kind);
      break;
    case ASK_MEDIA_TO:
      if (a->done.arrived) a->done.arrived(a->of, problem);
      break;
    default: {
      if (!a->done.answered) break;
      AzaArena arena = {};
      AzaStr s = b ? aza_bytes(chat_bytes_at(b), chat_bytes_length(b)) : AZA_NONE;
      AzaJson address = {.kind = AZA_STRING, .text = s};
      const AzaJson *json = !b ? NULL : a->kind == ASK_UPLOAD ? &address : aza_json_read(&arena, s, NULL);
      az_lock();
      a->done.answered(a->of, problem, json);
      az_unlock();
      aza_arena_free(&arena);
    }
  }
}

// On the pool's thread.
static void answer_late(void *of) {
  Ask *a = of;
  status = 0;
  tell(a, a->why, NULL, NULL);
  free_ask(a);
}
// With the guard: an answer that isn't the engine's.
static void refuse(Ask *a, const char *why) {
  if (a->next) unlink_ask(a);
  a->why = copy(why);
  aza_run(E.pool, answer_late, a);
}

// The engine's, on its thread.
static void came(Ask *a, const ChatProblem *p, ChatBytes *b, const char *kind) {
  lock();
  bool closed = !E.engine || a->on != E.opening, cut = p && p->cancelled && closed && !a->cancelled;
  if (cut && only_looks(a) && a->whose == E.whose && !E.failure) {
    a->on = 0;
    if (E.engine) start(a);
    unlock();
    return;
  }
  bool over = cut && a->whose != E.whose;
  unlink_ask(a);
  unlock();
  status = p ? p->status : 0;
  char why[WORDS];
  tell(a, !p ? NULL : over ? OUT : cut ? CUT : words(p, GIVEN_UP, why), b, kind);
  status = 0;
  chat_bytes_drop(b);
  free_ask(a);
}
static void answered(void *of, const ChatProblem *p, ChatBytes *b) { came(of, p, b, NULL); }
static void fetched(void *of, const ChatProblem *p, ChatBytes *b, const char *kind) { came(of, p, b, kind); }

static uint64_t ask_it(Ask *a) {
  static uint64_t waited;
  lock();
  a->whose = E.latest;
  a->id = 1ull << 63 | ++waited;                              // the engine's own numbers never get there
  uint64_t id = a->id;
  link_ask(a);
  if (!a->whose) refuse(a, "Not signed in");
  else if (a->whose == E.whose && E.engine) {
    start(a);
    id = a->id = a->ticket;
  } else if (a->whose == E.whose && E.failure) refuse(a, E.failure);
  unlock();
  return id;
}

void ask_cancel(uint64_t ask) {
  lock();
  Ask *a = E.asks;
  if (a) do {
    if (a->id != ask) continue;
    a->cancelled = true;
    if (a->on) chat_cancel(a->ticket);
    else refuse(a, GIVEN_UP);
    break;
  } while ((a = a->next) != E.asks);
  unlock();
}

static Ask *new_ask(AskKind kind, const char *method, const char *json, void *of) {
  Ask *a = AZA_NEW(Ask);
  a->kind = kind, a->method = copy(method ? method : ""), a->json = copy(json ? json : ""), a->of = of;
  return a;
}
void ask(const char *method, const char *json, Answered done, void *of) {
  Ask *a = new_ask(ASK_CALL, method, json, of);
  a->done.answered = done;
  ask_it(a);
}
void ask_quietly(const char *method, const char *json) { ask(method, json, NULL, NULL); }
static void said(void *of, const char *problem, const AzaJson *answer) {
  if (problem && strcmp(problem, OUT)) say_problem(problem);
}
void ask_loudly(const char *method, const char *json) { ask(method, json, said, NULL); }
void ask_server(const char *verb, const char *path, const char *json, Answered done, void *of) {
  char *whole = json && *json ? json_of("{s:s,s:s,s:j}", "method", verb, "path", path, "body", json) : json_of("{s:s,s:s}", "method", verb, "path", path);
  ask("api", whole, done, of);
  free(whole);
}
ChatTicket ask_list(const char *method, const char *json, Listed done, void *of) {
  Ask *a = new_ask(ASK_LIST, method, json, of);
  a->done.listed = done;
  return ask_it(a);
}
void ask_media(const char *source, uint32_t side, bool animated, bool again, Fetched done, void *of) {
  Ask *a = new_ask(ASK_MEDIA, source, NULL, of);
  a->side = side, a->animated = animated, a->again = again, a->done.fetched = done;
  ask_it(a);
}
uint64_t ask_media_to(const char *source, const char *path, Arrives got, Arrived done, void *of) {
  Ask *a = new_ask(ASK_MEDIA_TO, source, NULL, of);
  a->path = copy(path), a->got = got, a->done.arrived = done;
  return ask_it(a);
}
void ask_upload(ChatGiven bytes, const char *kind, Answered done, void *of) {
  Ask *a = new_ask(ASK_UPLOAD, kind, NULL, of);
  a->bytes = bytes, a->done.answered = done;
  ask_it(a);
}
void ask_send_file(const char *json, ChatGiven bytes, ChatGiven thumbnail, Answered done, void *of) {
  Ask *a = new_ask(ASK_FILE, NULL, json, of);
  a->bytes = bytes, a->small = thumbnail, a->done.answered = done;
  ask_it(a);
}

// ---- JSON

#undef json_of
char *json_of(const char *shape, ...) {
  AzaBuf b = {};
  va_list args;
  va_start(args, shape);
  for (const char *c = shape; *c; c++) {
    AzaJsonOut out = {.buf = &b};                             // the commas are in the shape
    switch (*c) {
      case 's': aza_json_put_text(&out, va_arg(args, const char *)); break;
      case 'b': aza_json_put_bool(&out, va_arg(args, int64_t)); break;
      case 'i': aza_json_put_int(&out, va_arg(args, int64_t)); break;
      case 'd': aza_json_put_double(&out, va_arg(args, double)); break;
      case 'j': {
        const char *json = va_arg(args, const char *);
        aza_add_text(&b, json && *json ? json : "null");
        break;
      }
      case 'a': {
        const char *const *list = va_arg(args, const char *const *);
        aza_json_open_list(&out);
        for (; list && *list; list++) aza_json_put_text(&out, *list);
        aza_json_close_list(&out);
        break;
      }
      default: aza_add_byte(&b, (uint8_t)*c);
    }
  }
  va_end(args);
  return b.at ? b.at : aza_text(AZA_STR(""));
}

// ==== following ====================================================================================

static void drop_follow(Follow *f) {                          // with the guard
  if (--f->holds) return;
  free(f->topic);
  free(f);
}

static void followed(void *of, const ChatProblem *p, ChatBytes *b);
static void watch(Follow *f) {                                // with the guard, and an engine that is open
  f->on = E.opening;
  f->watch = chat_watch(E.engine, f->topic);
  f->holds++;
  chat_next(f->watch, followed, f);
}

static bool goes_on(const Follow *f) { return !f->ended && !f->dead; }

static void tell_follow(Follow *f, ChatBytes *b) {
  RowsUpdate u = rows_update(b);
  if (f->changed) {
    f->changed(f->of, u, u.version == 1);
    return;
  }
  RowsChange c;
  AzaArena arena = {};
  const AzaJson *state = rows_next(&u, &c) ? aza_json_read(&arena, rows_str(&c.rows, 0, 0), NULL) : NULL;
  if (state) {
    az_lock();
    // Whoever ends it with the lock has it by now, or doesn't until this is done.
    lock();
    bool on = goes_on(f);
    unlock();
    if (on) f->state(f->of, state);
    az_unlock();
  }
  aza_arena_free(&arena);
}

static void followed(void *of, const ChatProblem *p, ChatBytes *b) {
  Follow *f = of;
  lock();
  if (b && goes_on(f)) {
    f->telling = true, f->teller = pthread_self();
    unlock();
    tell_follow(f, b);
    lock();
    f->telling = false;
    pthread_cond_broadcast(&told);
    if (f->watch) {
      chat_next(f->watch, followed, f);                       // with the hold there is
      unlock();
      chat_bytes_drop(b);
      return;
    }
  } else {
    if (f->watch) chat_watch_end(f->watch);
    f->watch = NULL;
    if (p && !p->cancelled) f->dead = true;
    // Closed meanwhile, and open again already. One that ended in an account that is still open has ended for good, or until the next opening.
    if (goes_on(f) && E.engine && f->whose == E.whose && f->on != E.opening) watch(f);
  }
  drop_follow(f);
  unlock();
  chat_bytes_drop(b);
}

static Follow *follow_it(Follow *f, const char *topic, void *of) {
  f->topic = copy(topic), f->of = of, f->holds = 1;
  lock();
  f->whose = E.latest;
  f->dead = !f->whose;
  f->next = E.follows;
  if (f->next) f->next->prev = f;
  E.follows = f;
  if (goes_on(f) && E.engine && f->whose == E.whose) watch(f);
  unlock();
  return f;
}
Follow *follow(const char *topic, void (*changed)(void *of, RowsUpdate update, bool first), void *of) {
  Follow *f = AZA_NEW(Follow);
  f->changed = changed;
  return follow_it(f, topic, of);
}
Follow *follow_state(const char *topic, void (*changed)(void *of, const AzaJson *state), void *of) {
  Follow *f = AZA_NEW(Follow);
  f->state = changed;
  return follow_it(f, topic, of);
}

__attribute__((weak)) bool az_locked(void) { return false; }  // where a test has a lock of its own that can't say

void unfollow(Follow *f) {
  if (!f) return;
  // A state is told with az_lock: once this has it too, nobody is at it, and whoever comes next sees that it has ended.
  bool state = f->state;
  assert(state || !az_locked());                              // its callback may be waiting for the lock: then both wait for ever
  if (state) az_lock();
  lock();
  f->ended = true;
  if (f->watch) chat_watch_end(f->watch);
  f->watch = NULL;
  if (f->prev) f->prev->next = f->next;
  else E.follows = f->next;
  if (f->next) f->next->prev = f->prev;
  while (!state && f->telling && !pthread_equal(f->teller, pthread_self())) pthread_cond_wait(&told, &guard);
  drop_follow(f);
  unlock();
  if (state) az_unlock();
}

// ==== open and closed ==============================================================================

ChatEngine *engine_now(void) {
  lock();
  ChatEngine *e = E.engine;
  unlock();
  return e;
}
ChatEngine *engine_hold(void) {
  lock();
  ChatEngine *e = E.engine;
  if (e) E.holds++;
  unlock();
  return e;
}

static void go_on(void);
static void go_on_late(void *of) { go_on(); }
static void closed(void *of, const ChatProblem *p, ChatBytes *b);
static void close_it(Step *s, ChatEngine *e) {                // with the guard
  if (s->logout) chat_logout(e, s->folder, closed, s);
  else chat_close(e, closed, s);
}
void engine_let_go(ChatEngine *e) {
  if (!e) return;
  lock();
  if (!--E.holds && E.closing) {
    Step *s = E.closing;
    e = E.closes;
    E.closing = NULL, E.closes = NULL;
    if (s->logout) {                                          // as in go_on: nobody waits for the server
      E.moving = false;
      aza_run(E.pool, go_on_late, NULL);
    }
    close_it(s, e);
  }
  unlock();
}

static void free_step(Step *s) {
  aza_wipe(s->key, sizeof s->key);
  free(s->folder), free(s->problem), free(s);
}

static void say_done(Step *s) {
  if (s->done) {
    az_lock();
    s->done(s->of, s->problem);
    az_unlock();
  }
  free_step(s);
}
// Its `done`, and then whatever comes after it begins; without the guard.
static void over(Step *s) {
  say_done(s);
  lock();
  E.moving = false;
  unlock();
  go_on();
}
static void over_late(void *of) { over(of); }

static void answer_all(uint64_t whose, const char *why) {     // those that wait
  // From the oldest on. Refusing takes one out of the ring, so the next is looked up before.
  size_t n = 0;
  Ask *a = E.asks;
  if (a) do n++; while ((a = a->next) != E.asks);
  a = n ? E.asks->prev : NULL;
  while (n--) {
    Ask *before = a->prev;
    if (a->whose == whose && !a->on) refuse(a, why);
    a = before;
  }
}
static void begin_all(void) {                                 // it is open: those that wait are asked, in their order, and what is followed is watched
  size_t n = 0;
  Ask *a = E.asks;
  if (a) do n++; while ((a = a->next) != E.asks);
  a = n ? E.asks->prev : NULL;
  while (n--) {
    if (a->whose == E.whose && !a->on) start(a);
    a = a->prev;
  }
  for (Follow *f = E.follows; f; f = f->next)
    if (goes_on(f) && f->whose == E.whose && !f->watch && !f->telling) watch(f);
}

static void opened(void *of, const ChatProblem *p, ChatEngine *e) {
  Step *s = of;
  az_lock();                                                  // for engine_now
  lock();
  bool again = s->kind == STEP_RESUME;
  if (e) {
    E.whose = s->whose;
    E.engine = e;
    E.opening++;
    begin_all();
  } else {
    char why[WORDS];
    s->problem = copy(p && ((p->message && *p->message) || p->network) ? words(p, GIVEN_UP, why) : "Chat couldn’t open your account");
    answer_all(s->whose, s->problem);
    if (again) E.failure = copy(s->problem);
    else {
      E.whose = 0;
      if (E.latest == s->whose) E.latest = 0;
      for (Follow *f = E.follows; f; f = f->next) f->dead |= f->whose == s->whose;
    }
  }
  unlock();
  az_unlock();
  over(s);
}

static void closed(void *of, const ChatProblem *p, ChatBytes *b) {
  Step *s = of;
  chat_bytes_drop(b);
  lock();                                                     // whoever asked is through with it
  unlock();
  char why[WORDS];
  if (p) s->problem = copy(words(p, GIVEN_UP, why));
  if (s->logout) say_done(s);                                 // whatever comes next didn't wait for the server
  else over(s);
}

// It was away: the server can only be told from an open one.
static void opened_to_end(void *of, const ChatProblem *p, ChatEngine *e) {
  Step *s = of;
  lock();
  unlock();
  if (e) chat_logout(e, s->folder, closed, s);
  else chat_delete_stores(s->folder, closed, s);
}

static void forget_account(void) {                            // with the guard
  free(E.folder), free(E.failure);
  E.folder = E.failure = NULL;
  aza_wipe(E.key, sizeof E.key);
}

// Takes the next step, if none is under way. Without the guard.
static void go_on(void) {
  az_lock();                                                  // whoever has engine_now's has the lock: from here on nobody does
  lock();
  Step *s = E.moving ? NULL : E.first;
  if (!s) {
    unlock(), az_unlock();
    return;
  }
  E.first = s->next;
  if (!E.first) E.last = NULL;
  s->next = NULL;
  E.moving = true;

  switch (s->kind) {
    case STEP_OPEN:
      forget_account();
      E.folder = copy(s->folder), E.sync = s->sync;
      memcpy(E.key, s->key, sizeof E.key);
      E.whose = s->whose;
      chat_open(s->folder, s->key, s->sync, opened, s);
      break;

    case STEP_RESUME:
      s->whose = E.whose;
      if (E.engine) chat_wake(E.engine);
      if (!E.whose) s->problem = copy("Not signed in");
      if (E.engine || !E.whose || (E.first && E.first->kind != STEP_RESUME)) {   // open, or about to be closed again
        aza_run(E.pool, over_late, s);
        break;
      }
      free(E.failure);
      E.failure = NULL;
      chat_open(E.folder, E.key, E.sync, opened, s);
      break;

    case STEP_PAUSE:
    case STEP_END: {
      bool ends = s->kind == STEP_END;
      ChatEngine *e = E.engine;
      E.engine = NULL;
      if (ends) {
        uint64_t whose = E.whose;
        s->folder = copy(E.folder);
        memcpy(s->key, E.key, sizeof s->key);
        s->logout &= s->folder != NULL;
        E.whose = 0;
        forget_account();
        if (whose) answer_all(whose, OUT);
        for (Follow *f = E.follows; f; f = f->next) f->dead |= whose && f->whose == whose;
      }
      if (e && E.holds) E.closing = s, E.closes = e;
      else if (e) close_it(s, e);
      else if (s->logout) chat_open(s->folder, s->key, false, opened_to_end, s);
      else {
        aza_run(E.pool, over_late, s);
        break;
      }
      // The next account needn't wait for a server to hear of the end of this one.
      if (s->logout && E.closing != s) E.moving = false;
      break;
    }
  }
  bool more = !E.moving && E.first;
  unlock();
  az_unlock();
  if (more) go_on();
}

static void push(Step *s) {                                   // with the guard
  if (E.last) E.last->next = s;
  else E.first = s;
  E.last = s;
}
static void step(StepKind kind, bool logout, EngineDone done, void *of) {
  Step *s = AZA_NEW(Step);
  s->kind = kind, s->logout = logout, s->done = done, s->of = of;
  lock();
  if (kind == STEP_END) E.latest = 0;
  push(s);
  unlock();
  go_on();
}

void engine_open(const char *folder, const uint8_t key[32], bool sync, EngineDone done, void *of) {
  static pthread_once_t once = PTHREAD_ONCE_INIT;
  pthread_once(&once, chat_start);
  Step *s = AZA_NEW(Step);
  s->kind = STEP_OPEN, s->folder = copy(folder ? folder : ""), s->sync = sync, s->done = done, s->of = of;
  memcpy(s->key, key, sizeof s->key);
  lock();
  if (E.latest) {
    Step *end = AZA_NEW(Step);
    end->kind = STEP_END;
    push(end);
  }
  s->whose = E.latest = ++E.numbers;
  push(s);
  unlock();
  go_on();
}
void engine_pause(EngineDone done, void *of) { step(STEP_PAUSE, false, done, of); }
void engine_resume(EngineDone done, void *of) { step(STEP_RESUME, false, done, of); }
void engine_end(bool logout, EngineDone done, void *of) { step(STEP_END, logout, done, of); }
void engine_wake(void) {
  lock();
  if (E.engine) chat_wake(E.engine);
  unlock();
}
