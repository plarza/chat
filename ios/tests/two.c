// One of two processes at an account's store, for two_real.ts: the app, or its notification extension, each on the engine itself as they use it on a phone. `TEST_TWO`
//   two push FOLDER KEY ROOM EVENT    as Notifications/notify.m: opens it for a look, asks for the message, closes it, and says what came: one line of JSON
//   two app FOLDER KEY                the app, which does what it is told line by line: signin SERVER USER PASSWORD | open | close | send ROOM TEXT. Answers each: "ok MS", or "no WHY"
#ifdef TEST_TWO
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#include "base.h"
#include "chat_engine.h"
#include "json.h"

typedef struct { pthread_mutex_t lock; pthread_cond_t came; bool there; char *problem, *text; ChatEngine *engine; } Answer;
#define ANSWER (Answer){PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, false, NULL, NULL, NULL}
static void comes(Answer *a, const ChatProblem *p, ChatBytes *b, ChatEngine *e) {
  pthread_mutex_lock(&a->lock);
  a->there = true, a->engine = e;
  if (p) a->problem = strdup(p->message);
  if (b) a->text = strdup(chat_bytes_at(b));
  chat_bytes_drop(b);
  pthread_cond_signal(&a->came);
  pthread_mutex_unlock(&a->lock);
}
static void done(void *of, const ChatProblem *p, ChatBytes *b) { comes(of, p, b, NULL); }
static void opened(void *of, const ChatProblem *p, ChatEngine *e) { comes(of, p, NULL, e); }
static bool wait_for(Answer *a) {
  pthread_mutex_lock(&a->lock);
  while (!a->there) pthread_cond_wait(&a->came, &a->lock);
  pthread_mutex_unlock(&a->lock);
  return !a->problem;
}
static double now(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return (double)t.tv_sec * 1e3 + (double)t.tv_nsec / 1e6;
}

static int push(const char *folder, const uint8_t *key, const char *room, const char *event) {
  double began = now(), open_ms, told_ms;
  Answer open = ANSWER, told = ANSWER, closed = ANSWER;
  chat_open(folder, key, false, opened, &open);
  bool well = wait_for(&open);
  open_ms = now() - began;
  if (well) {
    AzaBuf arg = {};
    AzaJsonOut out = {.buf = &arg};
    aza_json_open(&out), aza_json_key(&out, "roomId"), aza_json_put_text(&out, room), aza_json_key(&out, "eventId"), aza_json_put_text(&out, event), aza_json_close(&out);
    chat_call(open.engine, "notification", arg.at, done, &told);
    wait_for(&told);
    told_ms = now() - began;
    chat_close(open.engine, done, &closed);
    wait_for(&closed);
  } else told_ms = open_ms;
  AzaBuf line = {};
  AzaJsonOut out = {.buf = &line};
  aza_json_open(&out);
  aza_json_key(&out, "problem"), aza_json_put_text(&out, open.problem ? open.problem : told.problem);
  aza_json_key(&out, "open"), aza_json_put_double(&out, open_ms), aza_json_key(&out, "told"), aza_json_put_double(&out, told_ms), aza_json_key(&out, "gone"), aza_json_put_double(&out, now() - began);
  aza_json_key(&out, "said"), aza_json_put_raw(&out, aza_str(told.text ? told.text : "null"));
  aza_json_close(&out);
  puts(line.at);
  return 0;
}

static void nothing(void *of, const ChatProblem *p, ChatBytes *b) { chat_bytes_drop(b); }
static int app(const char *folder, const uint8_t *key) {
  char line[4096];
  ChatEngine *e = NULL;
  while (fgets(line, sizeof line, stdin)) {
    line[strcspn(line, "\n")] = 0;
    char *rest = line, *what = strsep(&rest, " ");
    double began = now();
    Answer a = ANSWER;
    if (!strcmp(what, "signin")) {
      char *server = strsep(&rest, " "), *user = strsep(&rest, " ");
      Answer found = ANSWER;
      chat_discover(server, done, &found), wait_for(&found);
      chat_password(user, rest, "The app", done, &a);
    } else if (!strcmp(what, "open") && !e) chat_open(folder, key, true, opened, &a);
    else if (!strcmp(what, "close") && e) chat_close(e, done, &a), e = NULL;
    else if (!strcmp(what, "send") && e) {
      char *room = strsep(&rest, " ");
      AzaBuf arg = {};
      AzaJsonOut out = {.buf = &arg};
      aza_json_open(&out), aza_json_key(&out, "roomId"), aza_json_put_text(&out, room), aza_json_key(&out, "body"), aza_json_put_text(&out, rest), aza_json_close(&out);
      chat_call(e, "send", arg.at, done, &a);
      aza_free(&arg);
    } else a.there = true, a.problem = "not now";
    if (wait_for(&a)) printf("ok %.0f\n", now() - began);
    else printf("no %s\n", a.problem);
    if (a.engine) {
      e = a.engine;
      chat_next(chat_watch(e, "rooms"), nothing, NULL);       // somebody looks, as in the app
    }
    fflush(stdout);
  }
  return 0;
}

int main(int argc, char **argv) {
  uint8_t key[32];
  if (argc < 4 || !aza_from_hex(aza_str(argv[3]), key, 32)) return 64;
  chat_start();
  return !strcmp(argv[1], "push") && argc > 5 ? push(argv[2], key, argv[4], argv[5]) : app(argv[2], key);
}
#endif
