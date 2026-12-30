// Two things that go wrong seldom and must go right, on the engine itself and a homeserver of its own. `TEST_EDGES`, by edges.ts:
//   edges secrets SERVER USER -              signs in, with the password from its input,, and tries a recovery key: neither may be found in the process's memory afterwards. (No sanitizer: they keep what is freed.)
//   edges full SERVER USER PASSWORD FOLDER   the store lies in FOLDER, on a small disk, which fills up: what can't be kept is said, and nothing is lost once there is room again
#ifdef TEST_EDGES
#include <errno.h>
#include <fcntl.h>
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <unistd.h>

#include "engine.h"

static int wrong;
#define SO(what) ((what) ? (void)0 : (void)(wrong++, printf("  ✗ %d: %s\n", __LINE__, #what)))
static pthread_mutex_t az;
void az_lock(void) { pthread_mutex_lock(&az); }
void az_unlock(void) { pthread_mutex_unlock(&az); }
void az_wake(void) {}
void say_problem(const char *what) {}

typedef struct { pthread_mutex_t lock; pthread_cond_t came; bool there; char problem[256], text[256]; uint32_t rows; } Answer;
#define ANSWER (Answer){.lock = PTHREAD_MUTEX_INITIALIZER, .came = PTHREAD_COND_INITIALIZER}
static void comes(Answer *a, const char *problem, AzaStr text, uint32_t rows) {
  pthread_mutex_lock(&a->lock);
  snprintf(a->problem, sizeof a->problem, "%s", problem ? problem : ""), snprintf(a->text, sizeof a->text, "%.*s", AZA_ARG(text));
  a->rows = rows, a->there = true;
  pthread_cond_signal(&a->came);
  pthread_mutex_unlock(&a->lock);
}
static bool well(Answer *a) {
  pthread_mutex_lock(&a->lock);
  while (!a->there) pthread_cond_wait(&a->came, &a->lock);
  pthread_mutex_unlock(&a->lock);
  return !*a->problem;
}
static void done(void *of, const ChatProblem *p, ChatBytes *b) {
  char words[256] = "";
  if (p) problem_words(p, words, sizeof words);
  comes(of, p ? *words ? words : "?" : NULL, AZA_NONE, 0);
  chat_bytes_drop(b);
}
static void opened(void *of, const char *problem) { comes(of, problem, AZA_NONE, 0); }
static void answered(void *of, const char *problem, const AzaJson *a) { comes(of, problem, aza_json_str(a), 0); }
static void listed(void *of, const char *problem, const ChatBytes *b) {
  RowsUpdate u = rows_update(b);
  RowsChange c;
  uint32_t n = 0;
  while (rows_next(&u, &c)) if (!c.view) n = c.rows.count;
  comes(of, problem, AZA_NONE, n);
}

static void sign_in(const char *server, const char *user, const char *password, const char *folder, const uint8_t key[32]) {
  Answer found = ANSWER, in = ANSWER, open = ANSWER;
  chat_start();
  chat_discover(server, done, &found), SO(well(&found));
  chat_password(user, password, "On the edge", done, &in), SO(well(&in));
  engine_open(folder, key, true, opened, &open), SO(well(&open));
}

// ---- secrets
enum { MASK = 0x5a, MOST = 128 };
typedef struct { uint8_t masked[MOST]; size_t n; } Secret;    // as nobody would write it, so that this one isn't found
static Secret hide(char *secret) {
  Secret s = {.n = strlen(secret)};
  for (size_t i = 0; i < s.n; i++) s.masked[i] = (uint8_t)secret[i] ^ MASK;
  aza_wipe(secret, s.n);
  return s;
}
static void show(const Secret *s, char out[static MOST]) { for (size_t i = 0; i <= s->n; i++) out[i] = i < s->n ? (char)(s->masked[i] ^ MASK) : 0; }
// How often it is in memory that can be written: what was allocated, freed or not, and every stack.
static int found(const Secret *s) {
  int n = 0;
  mach_vm_address_t at = 0;
  for (mach_vm_size_t size = 0;; at += size) {
    vm_region_basic_info_data_64_t info;
    mach_msg_type_number_t count = VM_REGION_BASIC_INFO_COUNT_64;
    mach_port_t port;
    if (mach_vm_region(mach_task_self(), &at, &size, VM_REGION_BASIC_INFO_64, (vm_region_info_t)&info, &count, &port)) return n;
    if ((info.protection & (VM_PROT_READ | VM_PROT_WRITE)) != (VM_PROT_READ | VM_PROT_WRITE) || size > 1ull << 30) continue;
    const uint8_t *from = (const uint8_t *)at, *end = from + size - s->n;
    for (const uint8_t *p = from; p < end && (p = memchr(p, s->masked[0] ^ MASK, (size_t)(end - p))); p++) {
      size_t i = 1;
      while (i < s->n && (p[i] ^ MASK) == s->masked[i]) i++;
      n += i == s->n;
    }
  }
}
static int secrets(char **argv, const char *folder) {
  char now[MOST] = "";                                        // not from the command line: the system keeps that
  ssize_t n = read(0, now, sizeof now - 1);
  if (n <= 0) return 1;
  Secret password = hide(now);
  uint8_t key[32];
  aza_random(key, sizeof key);
  SO(found(&password) == 0);
  show(&password, now);
  SO(found(&password) == 1);                                  // it is seen where it is
  sign_in(argv[2], argv[3], now, folder, key);
  aza_wipe(now, sizeof now);
  int left = found(&password);
  printf("the password after signing in: %d times in memory\n", left);
  SO(left == 0);

  char phrase[] = "Wx3-words only one person thinks of-Kq8";
  Secret theirs = hide(phrase);
  Answer set = ANSWER;
  show(&theirs, now);
  char *json = json_of("s", now);
  ask("enableRecovery", json, answered, &set);
  aza_wipe(json, strlen(json)), aza_wipe(now, sizeof now), free(json);
  SO(well(&set) && *set.text);
  left = found(&theirs);
  printf("the words recovery was set up with: %d times in memory\n", left);
  SO(left == 0);

  char recovery[] = "EsTc 4kVq XbZm 9rWd pLhG t7Yn UwJe 2sFo AcRi 6xKv HyQb 3dMz";   // as a person writes one; no account's
  Secret mine = hide(recovery);
  Answer no = ANSWER;
  show(&mine, now);
  json = json_of("s", now);
  ask("recover", json, answered, &no);
  aza_wipe(json, strlen(json)), aza_wipe(now, sizeof now), free(json);
  SO(!well(&no));
  usleep(200000);
  left = found(&mine);
  printf("the recovery key after it was tried (%s): %d times in memory\n", no.problem, left);
  SO(left == 0);
  Answer end = ANSWER;
  engine_end(true, opened, &end), well(&end);
  return wrong;
}

// ---- a full disk
static char chat_id[256];
static bool send(const char *text, char *why) {
  Answer a = ANSWER;
  char *json = json_of("{s:s,s:s}", "roomId", chat_id, "body", text);
  ask("send", json, answered, &a);
  free(json);
  bool is = well(&a);
  if (why) strlcpy(why, a.problem, 256);
  return is;
}
static uint32_t finds(const char *text) {
  Answer a = ANSWER;
  char *json = json_of("{s:s,s:i}", "term", text, "limit", 16);
  ask_list("searchPage", json, listed, &a);
  free(json);
  well(&a);
  return a.rows;
}
static bool comes_in(const char *text) {
  for (int i = 0; i < 300; i++, usleep(100000)) if (finds(text)) return true;
  return false;
}
static void from_elsewhere(const char *text, int n) {         // through the server, as another device of theirs would
  AzaBuf path = {};
  aza_add_text(&path, "/_matrix/client/v3/rooms/"), aza_add_url(&path, aza_str(chat_id)), aza_add_format(&path, "/send/m.room.message/elsewhere%d", n);
  char *json = json_of("{s:s,s:s}", "msgtype", "m.text", "body", text);
  Answer a = ANSWER;
  ask_server("PUT", path.at, json, answered, &a);
  SO(well(&a));
  free(json), aza_free(&path);
}
static long long fill(const char *path) {                     // all there is, to the last block
  int f = open(path, O_CREAT | O_WRONLY | O_TRUNC, 0600);
  static char block[1 << 16];
  long long all = 0;
  aza_random(block, sizeof block);
  for (size_t size = sizeof block; size >= 512; size /= 2) for (ssize_t n; (n = write(f, block, size)) > 0;) all += n;
  fsync(f), close(f);
  return all;
}
static int full(char **argv, const char *disk) {
  char folder[1024], filler[1024], why[256], film[1024];
  snprintf(folder, sizeof folder, "%s/store", disk), snprintf(filler, sizeof filler, "%s/filler", disk), snprintf(film, sizeof film, "%s/film", disk);
  mkdir(folder, 0700);
  uint8_t key[32];
  aza_random(key, sizeof key);
  sign_in(argv[2], argv[3], argv[4], folder, key);
  Answer made = ANSWER, sent = ANSWER;
  ask("createRoom", "{\"name\":\"Full\"}", answered, &made), SO(well(&made)), strlcpy(chat_id, made.text, sizeof chat_id);
  for (int i = 0; i < 100 && !send("before it was full", NULL); i++) usleep(100000);
  SO(comes_in("before it was full"));
  void *big = calloc(1, 1 << 20);
  ask_upload((ChatGiven){big, 1 << 20, free, big}, "video/mp4", answered, &sent), SO(well(&sent));

  printf("filled with %.1f MB\n", (double)fill(filler) / 1e6);
  bool all = true;
  int kept = 0;
  for (int i = 0; i < 64 && all; i++) {                       // the log has some room of its own yet
    char text[64];
    snprintf(text, sizeof text, "while full %d", i);
    if ((all = send(text, why))) kept++;
  }
  printf("%d more were kept, then: \"%s\"\n", kept, why);
  SO(!all && strstr(why, "room"));
  Answer film_no = ANSWER;
  ask_media_to(sent.text, film, NULL, opened, &film_no);
  SO(!well(&film_no) && strstr(film_no.problem, "room") && access(film, F_OK));
  from_elsewhere("came while full", 1);
  sleep(3);
  unlink(filler);
  SO(comes_in("came while full"));                            // it is asked for again: the place in sync didn't move past it
  SO(send("there is room again", NULL) && comes_in("there is room again"));

  // Closed and opened again on what is on the disk alone.
  Answer away = ANSWER, back = ANSWER;
  engine_pause(opened, &away), well(&away);
  engine_resume(opened, &back), SO(well(&back));
  SO(finds("before it was full") == 1 && finds("came while full") == 1 && finds("there is room again") == 1);
  for (int i = 0; i < kept; i++) {
    char text[64];
    snprintf(text, sizeof text, "while full %d", i);
    SO(comes_in(text));
  }
  Answer end = ANSWER;
  engine_end(true, opened, &end), well(&end);
  return wrong;
}

int main(int argc, char **argv) {
  pthread_mutexattr_t twice;
  pthread_mutexattr_init(&twice), pthread_mutexattr_settype(&twice, PTHREAD_MUTEX_RECURSIVE), pthread_mutex_init(&az, &twice);
  setvbuf(stdout, NULL, _IOLBF, 0);
  if (argc < 6) return 64;
  int bad = !strcmp(argv[1], "secrets") ? secrets(argv, argv[5]) : full(argv, argv[5]);
  printf("%s: %s\n", argv[1], bad ? "WRONG" : "all right");
  return bad != 0;
}
#endif
