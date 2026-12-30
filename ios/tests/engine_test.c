// The account over many openings: a hundred times away and back while others ask, follow, let go and read pages. `TEST_ENGINE`; tests/engine_test.sh builds and runs it.
//   engine_test                                    on the made-up account of fake.c
//   engine_test SERVER USER PASSWORD [TURNS]       on a homeserver, with the engine itself (libchat_engine.dylib)
// What it watches for: every question is answered once, whatever happens; nothing is called after `unfollow`; no file of the account is open once a pause says so, for
// iOS ends an app that sleeps with one (0xdead10cc); and nobody waits for anybody for ever. The thread sanitizer watches the rest.
#ifdef TEST_ENGINE
#include <CommonCrypto/CommonCrypto.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/param.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "engine.h"
#include "task.h"
#ifdef FAKE
#include "fake.h"
enum { SENDS = 32 };                                          // one in so many, for the same reason
#else
enum { SENDS = 1 };
#endif

static _Atomic int wrong;
#define SO(what) ((what) ? (void)0 : (void)(wrong++, fprintf(stderr, "%s:%d: %s\n", __FILE_NAME__, __LINE__, #what)))

// ---- what the interface has otherwise
static pthread_mutex_t az;
static _Thread_local int held;
void az_lock(void) { pthread_mutex_lock(&az), held++; }
void az_unlock(void) { held--, pthread_mutex_unlock(&az); }
bool az_locked(void) { return held; }
void az_wake(void) {}
static _Atomic int said;
void say_problem(const char *what) { said++; }

// ---- a moment that is waited for
typedef struct { pthread_mutex_t lock; pthread_cond_t changed; bool there; char *problem, *text; } Moment;
#define MOMENT (Moment){PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, false, NULL, NULL}
static void comes(Moment *m, const char *problem, const char *text) {
  pthread_mutex_lock(&m->lock);
  if (m->there) wrong++, fprintf(stderr, "answered twice\n");
  m->there = true;
  m->problem = problem ? strdup(problem) : NULL, m->text = text ? strdup(text) : NULL;
  pthread_cond_signal(&m->changed);
  pthread_mutex_unlock(&m->lock);
}
static bool wait_for(Moment *m, const char *what) {
  struct timespec until;
  clock_gettime(CLOCK_REALTIME, &until);
  until.tv_sec += 64;
  pthread_mutex_lock(&m->lock);
  while (!m->there)
    if (pthread_cond_timedwait(&m->changed, &m->lock, &until)) {
      fprintf(stderr, "never came: %s\n", what);
      abort();                                                // where everybody stands is in the report
    }
  pthread_mutex_unlock(&m->lock);
  if (m->problem) fprintf(stderr, "%s: %s\n", what, m->problem);
  return !m->problem;
}
static void done(void *of, const ChatProblem *p, ChatBytes *b) {
  comes(of, p ? p->message : NULL, b ? chat_bytes_at(b) : NULL);
  chat_bytes_drop(b);
}
static void engine_done(void *of, const char *problem) { SO(held); comes(of, problem, NULL); }
static void ask_done(void *of, const char *problem, const AzaJson *a) {
  SO(held);
  AzaStr s = aza_json_str(a), id = aza_json_str_at(a, "room_id");
  comes(of, problem, s.at ? s.at : id.at);
}

static char folder[PATH_MAX];
static bool file_open(void) {                                 // of the account, in this process
  char path[MAXPATHLEN], real[PATH_MAX];
  if (!realpath(folder, real)) return false;
  bool any = false;
  for (int fd = 0; fd < 4096; fd++)
    if (!fcntl(fd, F_GETPATH, path) && !strncmp(path, real, strlen(real))) any = true, fprintf(stderr, "open: %s\n", strrchr(path, '/'));
  return any;
}

// ---- those who ask
static _Atomic bool over;
static _Atomic long asked, answered_, cut, looked;
static char chat_id[256];
typedef struct { _Atomic int answers; } Question;
static void once(Question *q, const char *problem) {
  if (atomic_fetch_add(&q->answers, 1)) wrong++, fprintf(stderr, "a question was answered twice\n");
  if (problem) cut++;
  answered_++;                                                // never freed: a second answer is seen and not a crash
}
static void got(void *of, const char *problem, const AzaJson *a) { SO(held); once(of, problem); }
static void got_list(void *of, const char *problem, const ChatBytes *b) {
  SO(!held);
  RowsUpdate u = rows_update(b);
  for (RowsChange c; rows_next(&u, &c);) looked += c.rows.count;
  once(of, problem);
}
static void got_media(void *of, const char *problem, ChatBytes *b, const char *kind) { SO(!held); once(of, problem); }
static void got_file(void *of, const char *problem) { once(of, problem); }
static void got_some(void *of, uint64_t so_far, uint64_t length) { looked++; }
static void given_back(void *of) { free(of), looked++; }

static uint32_t roll(uint32_t *seed, uint32_t n) { return (*seed = *seed * 1664525 + 1013904223) >> 8 & 0xffffff ? (*seed >> 8) % n : 0; }
static void nap(uint32_t us) { usleep(us); }

static void *asks(void *of) {
  uint32_t seed = (uint32_t)(uintptr_t)of * 77777;
  while (!over) {
    if (asked - answered_ > 32) { nap(1000); continue; }
    Question *q = calloc(1, sizeof *q);
    asked++;
    bool with = roll(&seed, 2);
    if (with) az_lock();
    switch (roll(&seed, 9)) {
      case 0: ask("permissions", "\"!nowhere:test\"", got, q); break;
      case 1: ask_server("GET", "/_matrix/client/versions", NULL, got, q); break;
      case 2: {
        char *json = json_of("s", chat_id);
        ask_list("members", json, got_list, q);
        free(json);
        break;
      }
      case 3: ask_media("mxc://test.local/none", 64, false, false, got_media, q); break;
      case 4: {
        if (roll(&seed, SENDS)) { ask("getAccountData", "\"m.direct\"", got, q); break; }
        char *json = json_of("{s:s,s:s}", "roomId", chat_id, "body", "one of many");
        ask("send", json, got, q);
        free(json);
        break;
      }
      case 5: {
        char *json = json_of("{s:s,s:i}", "roomId", chat_id, "below", 1);
        ask_cancel(ask_list("pageTable", json, got_list, q));
        free(json);
        break;
      }
      case 6: {
        void *bytes = calloc(1, 4096);
        ask_upload((ChatGiven){bytes, 4096, given_back, bytes}, "image/png", got, q);
        break;
      }
      case 7: {
        char path[64];
        snprintf(path, sizeof path, "/tmp/chat-engine-test-%d-%u", getpid(), roll(&seed, 8));
        ask_media_to("mxc://test.local/none", path, got_some, got_file, q);
        break;
      }
      default: ask("nosuch", NULL, got, q);
    }
    if (with) az_unlock();
    nap(roll(&seed, 4000));
  }
  return NULL;
}

// ---- those who follow: what `of` points to is gone right after `unfollow`
typedef struct { uint32_t alive; int calls; _Atomic int inside; RowsShown shown; } Follower;
static _Atomic long updates, firsts;
static const void *no_row(const Rows *r, uint32_t row, void *of) { return aza_snap_new(8, NULL); }
static void changed(void *of, RowsUpdate u, bool first) {
  Follower *f = of;
  SO(!held && f->alive == 0xa11fe);
  SO(!atomic_fetch_add(&f->inside, 1));                       // never two at once
  if (!f->calls++) SO(first);
  if (first) firsts++, rows_clear(&f->shown, aza_snap_drop);
  for (RowsChange c; rows_next(&u, &c);) if (!c.view) rows_apply(&f->shown, &c, no_row, aza_snap_drop, NULL);
  az_lock();                                                  // as those do who put a list in its place
  f->calls++;
  az_unlock();
  updates++;
  f->inside--;
}
static void state(void *of, const AzaJson *s) {
  Follower *f = of;
  SO(held && f->alive == 0xa11fe && s);
  updates++;
}
// Those that stay for all of it: each opening has them start over.
typedef struct { _Atomic long firsts, all; } Lasting;
static void lasting_list(void *of, RowsUpdate u, bool first) { Lasting *l = of; l->all++, l->firsts += first; }
static void lasting_state(void *of, const AzaJson *s) { Lasting *l = of; l->all++; }
static bool goes_past(_Atomic long *n, long was) {
  for (int i = 0; i < 32000 && *n <= was; i++) usleep(2000);
  return *n > was;
}

static void *follows(void *of) {
  uint32_t seed = (uint32_t)(uintptr_t)of * 99991;
  char topic[300];
  snprintf(topic, sizeof topic, "timeline:%s", chat_id);
  while (!over) {
    Follower *f = calloc(1, sizeof *f);
    f->alive = 0xa11fe;
    bool states = roll(&seed, 3) == 0;
    Follow *it = states ? follow_state(roll(&seed, 2) ? "session" : "settings", state, f) : follow((const char *[]){"rooms", topic, "spaces", "nosuch"}[roll(&seed, 4)], changed, f);
    nap(roll(&seed, 2) ? roll(&seed, 50) : roll(&seed, 60000));
    bool with = states && roll(&seed, 2);                     // one of `follow` is let go of without the lock
    if (with) az_lock();
    unfollow(it);
    f->alive = 0xdead;
    rows_clear(&f->shown, aza_snap_drop);
    free(f);
    if (with) az_unlock();
  }
  return NULL;
}

static void *reads(void *of) {                                // pages, off the lock and with it
  uint32_t seed = 5;
  while (!over) {
    ChatEngine *e = engine_hold();
    if (e) {
      ChatBytes *b = chat_page_table(e, chat_id, INT64_MAX, NULL, 0);
      looked += b != NULL;
      chat_bytes_drop(b);
      SO(chat_user(e)[0] == '@');
    }
    engine_let_go(e);
    az_lock();
    if ((e = engine_now())) chat_bytes_drop(chat_preview(e, "mxc://test.local/none"));
    az_unlock();
    nap(roll(&seed, 3000));
  }
  return NULL;
}

// ---- media into a file as it arrives, and a recording as others expect it: against a real server only
typedef struct { Moment m; _Atomic uint64_t so_far, length; _Atomic int steps; char path[PATH_MAX]; } Film;
static void film_arrives(void *of, uint64_t so_far, uint64_t length) {
  Film *f = of;
  SO(!held && so_far > f->so_far && (!length || so_far <= length));
  struct stat st;
  SO(!stat(f->path, &st) && (uint64_t)st.st_size >= so_far);   // what is said to be there is there
  f->so_far = so_far, f->length = length, f->steps++;
}
static void film_arrived(void *of, const char *problem) { SO(!held); comes(&((Film *)of)->m, problem, NULL); }
static bool film(Film *f, const char *source, const uint8_t *is, size_t n, bool cancel) {
  *f = (Film){.m = MOMENT};
  snprintf(f->path, sizeof f->path, "%s/chat-engine-film-%d", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp", getpid());
  uint64_t ask = ask_media_to(source, f->path, film_arrives, film_arrived, f);
  if (cancel) ask_cancel(ask);
  bool well = wait_for(&f->m, "a film");
  AzaBuf got = {};
  bool there = aza_read_file(&got, f->path, NULL);
  SO(there == well);                                          // no file after a problem
  if (well) SO(got.length == n && !memcmp(got.at, is, n) && f->so_far == n);
  aza_free(&got), unlink(f->path);
  return well;
}
static _Atomic int freed;
static void film_free(void *of) { free(of), freed++; }
static char *upload(const uint8_t *bytes, size_t n) {
  Moment up = MOMENT;
  uint8_t *copy = malloc(n);
  memcpy(copy, bytes, n);
  ask_upload((ChatGiven){copy, n, film_free, copy}, "application/octet-stream", ask_done, &up);
  SO(wait_for(&up, "an upload") && up.text && !strncmp(up.text, "mxc://", 6));
  return up.text;
}
static char *base64(const void *at, size_t n, AzaBase64 kind) {
  AzaBuf b = {};
  aza_add_base64(&b, aza_bytes(at, n), kind);
  while (b.length && b.at[b.length - 1] == '=') b.at[--b.length] = 0;
  return b.at;
}
static AzaBuf heard;
static void recordings(void *of, const char *problem, const AzaJson *a) {
  AzaJsonOut out = {.buf = &heard};
  AZA_EACH(e, aza_json_get(a, "chunk")) {
    const AzaJson *c = aza_json_get(e, "content");
    if (aza_json_get(c, "org.matrix.msc3245.voice")) aza_json_put(&out, c);
  }
  comes(of, problem, NULL);
}
static void media(void) {
  enum { N = 3 << 20 };
  uint8_t *clear = malloc(N), *sealed = malloc(N), key[32], iv[16] = {}, hash[32];
  aza_random(clear, N), aza_random(key, 32), aza_random(iv, 8);
  Film *f = calloc(1, sizeof *f);
  char *plain = upload(clear, N);
  SO(film(f, plain, clear, N, false) && f->steps > 1 && f->length == N);
  printf("3 MB came in %d steps\n", f->steps);
  SO(!film(f, plain, clear, N, true));
  SO(!film(f, "mxc://test.local/none", clear, N, false));

  CCCryptorRef aes;
  size_t moved;
  CCCryptorCreateWithMode(kCCEncrypt, kCCModeCTR, kCCAlgorithmAES, ccNoPadding, iv, key, 32, NULL, 0, 0, kCCModeOptionCTR_BE, &aes);
  CCCryptorUpdate(aes, clear, N, sealed, N, &moved), CCCryptorRelease(aes);
  CC_SHA256(sealed, N, hash);
  char *at = upload(sealed, N);
  for (int spoilt = 0; spoilt < 2; spoilt++) {
    hash[5] ^= (uint8_t)spoilt;
    char *k = base64(key, 32, AZA_BASE64_URL), *v = base64(iv, 16, AZA_BASE64), *h = base64(hash, 32, AZA_BASE64);
    char *source = json_of("{s:{s:s,s:s,s:{s:s,s:s,s:s,s:a,s:b},s:s,s:{s:s}}}", "file", "url", at, "v", "v2", "key", "kty", "oct", "alg", "A256CTR", "k", k,
                           "key_ops", ((const char *[]){"encrypt", "decrypt", NULL}), "ext", true, "iv", v, "hashes", "sha256", h);
    SO(film(f, source, clear, N, false) == !spoilt);          // one that isn't what was sent leaves no file
    free(source), free(k), free(v), free(h);
  }

  Moment sent = MOMENT;
  uint8_t *copy = malloc(4096);
  memcpy(copy, clear, 4096);
  char *json = json_of("{s:s,s:s,s:s,s:s,s:s,s:i,s:j}", "roomId", chat_id, "kind", "voice", "mimetype", "audio/mp4", "filename", "Voice message.m4a", "localId", "local-1",
                       "durationMs", 1500, "waveform", "[0,512,1024,4096]");
  ask_send_file(json, (ChatGiven){copy, 4096, film_free, copy}, (ChatGiven){}, ask_done, &sent);
  SO(wait_for(&sent, "a recording"));
  AzaBuf path = {};
  aza_add_text(&path, "/_matrix/client/v3/rooms/"), aza_add_url(&path, aza_str(chat_id)), aza_add_text(&path, "/messages?dir=b&limit=16");
  for (int i = 0; i < 64 && !heard.length; i++) {
    Moment look = MOMENT;
    ask_server("GET", path.at, NULL, recordings, &look);
    wait_for(&look, "the messages");
    if (!heard.length) usleep(100000);
  }
  AzaArena arena = {};
  const AzaJson *c = aza_json_read(&arena, aza_all(&heard), NULL);
  SO(aza_same(aza_json_str_at(c, "msgtype"), AZA_STR("m.audio")));
  const AzaJson *audio = aza_json_get(c, "org.matrix.msc1767.audio"), *wave = aza_json_get(audio, "waveform");
  SO(aza_json_int(aza_json_get(audio, "duration"), 0) == 1500 && wave && wave->count == 4 && aza_json_int(aza_json_at(wave, 3), 0) == 1024);
  aza_arena_free(&arena);
  for (int i = 0; i < 1000 && freed < 3; i++) usleep(10000);
  SO(freed == 3);                                             // what was lent was given back, once each
  free(json), free(copy == clear ? NULL : plain), free(at), free(clear), free(sealed), free(f), aza_free(&path);
}

static double now(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}
static int by_size(const void *a, const void *b) { return (*(const double *)a > *(const double *)b) - (*(const double *)a < *(const double *)b); }

static void says_so(int signal) { _exit(77); }
static bool caught(void) {                                    // letting go of a `follow` with the lock, which could wait for ever, is an assertion and not a rare hang
  pid_t child = fork();
  if (!child) {
    signal(SIGABRT, says_so);
    freopen("/dev/null", "w", stderr);
    az_lock();
    unfollow(follow("rooms", changed, NULL));
    _exit(0);
  }
  int status = 0;
  waitpid(child, &status, 0);
  return WIFEXITED(status) && WEXITSTATUS(status) == 77;
}

int main(int argc, char **argv) {
  pthread_mutexattr_t twice;
  pthread_mutexattr_init(&twice), pthread_mutexattr_settype(&twice, PTHREAD_MUTEX_RECURSIVE), pthread_mutex_init(&az, &twice);
  SO(caught());
  bool real = argc > 3;
  int turns = argc > 4 ? atoi(argv[4]) : 100;
  setvbuf(stdout, NULL, _IOLBF, 0);
  chat_start();
#ifdef FAKE
  fake_history = 256;                                         // it goes through all of them each time something is sent
#endif

  // Before there is an account: a problem, and not at once.
  Moment none = MOMENT;
  ask("profile", NULL, ask_done, &none);
  SO(!wait_for(&none, "without an account (that is right)"));

  snprintf(folder, sizeof folder, "%s/chat-engine-test-%d", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp", getpid());
  mkdir(folder, 0700);
  uint8_t key[32];
  aza_random(key, sizeof key);
  if (real) {
    Moment found = MOMENT, in = MOMENT;
    chat_discover(argv[1], done, &found);
    if (!wait_for(&found, "the server")) return 1;
    chat_password(argv[2], argv[3], "Chat's engine test", done, &in);
    if (!wait_for(&in, "signing in")) return 1;
  }
  Moment open = MOMENT, made = MOMENT;
  engine_open(folder, key, true, engine_done, &open);
  // Asked before it is open: it waits.
  if (real) ask("createRoom", "{\"name\":\"Engine test\"}", ask_done, &made);
  if (!wait_for(&open, "opening")) return 1;
  if (real) {
    if (!wait_for(&made, "a chat")) return 1;
    strlcpy(chat_id, made.text ? made.text : "", sizeof chat_id);
  } else strlcpy(chat_id, "!paradoxes:example.org", sizeof chat_id);
  SO(chat_id[0] == '!');

  if (real) media();

  pthread_t threads[7];
  for (size_t i = 0; i < 3; i++) pthread_create(&threads[i], NULL, asks, (void *)(i + 1));
  for (size_t i = 3; i < 6; i++) pthread_create(&threads[i], NULL, follows, (void *)(i + 1));
  pthread_create(&threads[6], NULL, reads, NULL);

  Lasting rooms = {}, session = {};
  Follow *stays = follow("rooms", lasting_list, &rooms), *stays_too = follow_state("session", lasting_state, &session);
  SO(goes_past(&rooms.firsts, 0) && goes_past(&session.all, 0));

  double *shut = calloc((size_t)turns + 1, sizeof *shut), *back = calloc((size_t)turns + 1, sizeof *back);
  uint32_t seed = 3;
  for (int i = 0; i < turns; i++) {
    nap(roll(&seed, 40000));
    Moment away = MOMENT, here = MOMENT;
    double t = now();
    bool with = roll(&seed, 2);
    if (with) az_lock();
    engine_pause(engine_done, &away);
    SO(!engine_now() && !engine_hold());
    if (with) az_unlock();
    wait_for(&away, "away");
    shut[i] = now() - t;
    SO(!file_open());
    if (roll(&seed, 4) == 0) nap(roll(&seed, 10000));
    long before = rooms.firsts, before_too = session.all;
    t = now();
    engine_resume(engine_done, &here);
    if (roll(&seed, 8) == 0) engine_resume(NULL, NULL), engine_pause(NULL, NULL), engine_resume(NULL, NULL);   // somebody who can't decide
    wait_for(&here, "back");
    back[i] = now() - t;
    SO(goes_past(&rooms.firsts, before) && goes_past(&session.all, before_too));
  }
  over = true;
  for (int i = 0; i < 7; i++) pthread_join(threads[i], NULL);

  long heard = rooms.all;
  unfollow(stays), unfollow(stays_too);
  Moment last = MOMENT, ended = MOMENT;
  ask("nosuch", NULL, ask_done, &last);
  engine_end(true, engine_done, &ended);
  wait_for(&ended, "signing out");
  wait_for(&last, "the last question (a problem is right)");
  for (int i = 0; i < 640 && answered_ < asked; i++) nap(100000);
  SO(asked == answered_);
  if (real) SO(access(folder, F_OK));
  qsort(shut, (size_t)turns, sizeof *shut, by_size), qsort(back, (size_t)turns, sizeof *back, by_size);
  printf("%d turns: closed in %.1f ms (%.1f at most), open again in %.1f (%.1f)\n", turns, shut[turns / 2] * 1e3, shut[turns ? turns - 1 : 0] * 1e3, back[turns / 2] * 1e3, back[turns ? turns - 1 : 0] * 1e3);
  printf("%ld questions, %ld answers, %ld of them problems; %ld updates, %ld of them the first; %ld looked at\n", asked, answered_, cut, updates, firsts, looked);
  printf("the chat list: %ld updates over %ld openings\n", heard, (long)rooms.firsts);
  puts(wrong ? "WRONG" : "engine: all right");
  return wrong != 0;
}
#endif
