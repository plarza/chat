// What the account's store costs: history coming in, messages one by one, pages, searches, pictures. A made-up account, the same each time.
// core/tests/tools/store_bench.sh [EVENTS]
#include <dirent.h>
#include <mach/mach.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "../../../.deps/protocol/c/base/snap.h"
#include "../../archive.h"

enum { ROOMS = 64, PART = 256, WORDS_ = 1 << 14 };
static uint64_t seed = 7;
static uint64_t dice(uint64_t n) { seed ^= seed << 13, seed ^= seed >> 7, seed ^= seed << 17; return seed % n; }
static double now(void) { return (double)clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1e6; }
static double cpu(void) { struct rusage r; getrusage(RUSAGE_SELF, &r); return (double)(r.ru_utime.tv_sec + r.ru_stime.tv_sec) * 1e3 + (double)(r.ru_utime.tv_usec + r.ru_stime.tv_usec) / 1e3; }
static double held(void) { task_vm_info_data_t i; mach_msg_type_number_t n = TASK_VM_INFO_COUNT; task_info(mach_task_self(), TASK_VM_INFO, (task_info_t)&i, &n); return (double)i.phys_footprint / 1048576; }
static double most(void) { task_vm_info_data_t i; mach_msg_type_number_t n = TASK_VM_INFO_COUNT; task_info(mach_task_self(), TASK_VM_INFO, (task_info_t)&i, &n); return (double)i.ledger_phys_footprint_peak / 1048576; }
static double on_disk(const char *folder) {
  double all = 0;
  DIR *d = opendir(folder);
  for (struct dirent *e; d && (e = readdir(d));) { char p[1024]; struct stat s; snprintf(p, sizeof p, "%s/%s", folder, e->d_name); if (!stat(p, &s) && S_ISREG(s.st_mode)) all += (double)s.st_size; }
  if (d) closedir(d);
  return all / 1048576;
}
static uint64_t written(void) { struct rusage_info_v4 r; proc_pid_rusage(getpid(), RUSAGE_INFO_V4, (rusage_info_t *)&r); return r.ri_logical_writes; }

static char *words[WORDS_];
static void take_words(void) {
  FILE *f = fopen("/usr/share/dict/words", "r");
  char line[128];
  int n = 0;
  for (int i = 0; f && n < WORDS_ && fgets(line, sizeof line, f); i++) if (i % 14 == 3) line[strcspn(line, "\n")] = 0, words[n++] = strdup(line);
  if (f) fclose(f);
  for (int i = n - 1; i > 0; i--) { int k = (int)dice((uint64_t)i + 1); char *w = words[i]; words[i] = words[k], words[k] = w; }
}
static const char *word(void) { double u = (double)dice(1 << 30) / (1 << 30); return words[(int)(exp(u * log(WORDS_)) - 1)]; }   // few are said often

static char ids[1 << 21][48];
static const Event *event_make(int room, int64_t seq, size_t n, uint64_t ts) {
  static const char ab[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
  char id[48], more[256] = "";
  AzaBuf text = {0}, raw = {0};
  id[0] = '$';
  for (int i = 1; i < 44; i++) id[i] = ab[dice(64)];
  id[44] = 0;
  for (uint64_t i = 1 + dice(3) * dice(8); i--;) aza_add_format(&text, "%s%s", word(), i ? " " : "");
  int kind = (int)dice(32), by = (int)dice(room % 4 ? 3 : 24);
  bool reacts = kind < 3 && n > 8;
  if (!reacts && kind < 8 && n > 8) snprintf(more, sizeof more, ",\"m.relates_to\":{\"m.in_reply_to\":{\"event_id\":\"%s\"}}", ids[(n - 1 - dice(8)) & ((1 << 21) - 1)]);
  if (reacts) aza_add_format(&raw, "{\"type\":\"m.reaction\",\"content\":{\"m.relates_to\":{\"rel_type\":\"m.annotation\",\"event_id\":\"%s\",\"key\":\"👍\"}}", ids[(n - 1 - dice(8)) & ((1 << 21) - 1)]);
  else if (kind == 9) aza_add_format(&raw, "{\"type\":\"m.room.message\",\"content\":{\"msgtype\":\"m.image\",\"body\":\"IMG_%llu.jpg\",\"file\":{\"url\":\"mxc://aza.network/%.20s\",\"key\":{\"k\":\"%.40s\"}},\"info\":{\"w\":1200,\"h\":900,\"size\":%llu,\"mimetype\":\"image/avif\"}}", dice(9999), id + 1, id + 3, dice(900000));
  else aza_add_format(&raw, "{\"type\":\"m.room.message\",\"content\":{\"msgtype\":\"m.text\",\"body\":\"%.*s%s\"%s}", AZA_ARG(aza_all(&text)), kind == 10 ? " https://aza.network/x" : "", more);
  aza_add_format(&raw, ",\"sender\":\"@person%d:aza.network\",\"origin_server_ts\":%llu,\"event_id\":\"%s\",\"room_id\":\"!room%d:aza.network\"}", by, (unsigned long long)ts, id, room);
  // As the engine has them: what was sent, sealed, and what it says.
  AzaBuf sealed = {0}, clear = {0};
  AzaStr all = aza_all(&raw);
  size_t end = (size_t)aza_find(all, AZA_STR(",\"sender\":"));
  aza_add_format(&clear, "%.*s}", (int)end, all.at);
  aza_add_format(&sealed, "{\"type\":\"m.room.encrypted\",\"content\":{\"algorithm\":\"m.megolm.v1.aes-sha2\",\"session_id\":\"%.43s\",\"ciphertext\":\"", words[room]);
  for (size_t i = 0; i < clear.length * 4 / 3 + 90; i++) aza_add_byte(&sealed, (uint8_t)ab[dice(64)]);
  aza_add_format(&sealed, "\"}%.*s", (int)(all.length - end), all.at + end);
  bool open = room % 2;                                       // half of the chats are encrypted
  memcpy(ids[n & ((1 << 21) - 1)], id, 45);
  Record r = {.seq = seq, .raw = open ? all : aza_all(&sealed), .clear = open ? AZA_NONE : aza_all(&clear)};
  const Event *e = event_new(&r);
  aza_free(&text), aza_free(&raw), aza_free(&sealed), aza_free(&clear);
  if (!e) puts("no event"), exit(1);
  return e;
}
static int by_size(const void *a, const void *b) { double x = *(const double *)a, y = *(const double *)b; return (x > y) - (x < y); }
static void say(const char *name, double *t, int n) {
  double all = 0;
  for (int i = 0; i < n; i++) all += t[i];
  qsort(t, (size_t)n, sizeof *t, by_size);
  printf("%-28s median %8.3f ms   p99 %8.3f ms   mean %8.3f ms\n", name, t[n / 2], t[n * 99 / 100], all / n);
}
#define OR_DIE(x) do { if (!(x)) printf("%s: %s\n", #x, error.message), exit(1); } while (0)

static Room *keep_room;
static void took(void *of, Room *r) { (void)of; room_free(r); }

int main(int argc, char **argv) {
  const char *folder = argv[1];
  size_t events = argc > 2 && *argv[2] ? (size_t)atol(argv[2]) : 1 << 18, n = 0, each = events / ROOMS / PART;
  uint8_t key[32] = {1, 2, 3};
  AzaError error = {0};
  (void)keep_room;
  take_words();
  Archive *a = archive_open(folder, key, &error);
  OR_DIE(a);
  char rooms[ROOMS][48];
  for (int i = 0; i < ROOMS; i++) snprintf(rooms[i], sizeof rooms[i], "!room%d:aza.network", i);
  static double t[1 << 17];
  // History: each chat's newest part first, one chat after the other.
  double t0 = now(), c0 = cpu(), spent = 0, m0 = held();
  uint64_t w0 = written();
  int parts = 0;
  for (size_t p = 0; p < each; p++)
    for (int r = 0; r < ROOMS; r++) {
      Batch *b = batch_new();
      int64_t at = -(int64_t)(p + 1) * PART;
      for (int i = 0; i < PART; i++) {
        const Event *e = event_make(r, at + i, n++, 1700000000000ull - p * PART * 60000ull * 8 + (uint64_t)i * 60000 * 8 + (uint64_t)r * 977);
        batch_event(b, aza_str(rooms[r]), e), aza_snap_drop(e);
      }
      double t1 = now(), c1 = cpu();
      OR_DIE(archive_commit(a, b, false, &error));
      t[parts++] = now() - t1, spent += cpu() - c1;
    }
  double in = 0;
  for (int i = 0; i < parts; i++) in += t[i];
  printf("%zu events of history       %.0f ms, %.0f events a second, CPU %.0f ms, wrote %.0f MB, holds %.0f MB more\n", n, in, (double)n / in * 1e3, spent, (double)(written() - w0) / 1048576, held() - m0);
  say("a part of 256", t, parts);
  t0 = now(), c0 = cpu(), w0 = written();
  t0 = now(), c0 = cpu(), w0 = written();
  for (size_t made = 1; made;) {
    AzaArena arena = {0};
    Mades out = {0};
    OR_DIE(archive_index(a, &arena, AZA_STR("@me:aza.network"), AZA_NONE, 8, true, &out, &error));
    made = out.count, free(out.items), aza_arena_free(&arena);
  }
  printf("pages made                 %.0f ms, CPU %.0f ms, wrote %.0f MB\n", now() - t0, cpu() - c0, (double)(written() - w0) / 1048576);
  // Said now, one by one.
  int64_t next[ROOMS] = {0};
  for (int durable = 0; durable < 2; durable++) {
    int many = durable ? 256 : 4096;
    c0 = cpu(), w0 = written();
    for (int i = 0; i < many; i++) {
      int r = (int)dice(8);
      const Event *e = event_make(r, next[r]++, n++, 1700000000000ull + n * 1000);
      Batch *b = batch_new();
      batch_event(b, aza_str(rooms[r]), e), aza_snap_drop(e);
      AzaBuf state = {0};
      aza_add_format(&state, "s%d_token_of_the_last_sync", i);
      batch_meta(b, "sync", &state);
      double t1 = now();
      OR_DIE(archive_commit(a, b, durable, &error));
      t[i] = now() - t1;
    }
    printf("%-26s CPU %.3f ms each, wrote %.1f KB each\n", durable ? "one message, on the disk" : "one message", (cpu() - c0) / many, (double)(written() - w0) / 1024 / many);
    say(durable ? "one message, on the disk" : "one message", t, many);
  }
  printf("on the disk                %.1f MB;  memory %.0f MB, at most %.0f MB\n", on_disk(folder), held(), most());
  archive_close(a);
  // As when the app is opened.
  for (int i = 0; i < 16; i++) { double t1 = now(); a = archive_open(folder, key, &error); OR_DIE(a); OR_DIE(archive_rooms(a, took, NULL, &error)); t[i] = now() - t1; if (i < 15) archive_close(a); }
  say("opened", t, 16);
  c0 = cpu();
  int looks = 0;
  for (int turn = 0; turn < 4; turn++)
    for (int r = 0; r < ROOMS; r++) {
      AzaBuf out = {0};
      double t1 = now();
      OR_DIE(archive_table(a, aza_str(rooms[r]), INT64_MAX, NULL, 0, &out, &error));
      aza_clear(&out);
      OR_DIE(archive_pages(a, AZA_STR("@me:aza.network"), aza_str(rooms[r]), (int64_t[]){-1 - turn, -2 - turn}, 2, &out, &error));
      t[looks++] = now() - t1, aza_free(&out);
    }
  say("a chat opened", t, looks);
  struct { const char *name, *term; int room; } asks[] = {{"a word said often", NULL, -1}, {"a rare word", NULL, -1}, {"three letters", "qua", -1}, {"two words", NULL, -1}, {"nobody said it", "zzgrubelwirsch", -1}, {"a rare word, in one chat", NULL, 5}, {"links", "", -1}};
  char two[128];
  snprintf(two, sizeof two, "%s %s", words[3], words[9]);
  asks[0].term = words[2], asks[1].term = words[9000], asks[3].term = two, asks[5].term = words[900];
  for (int k = 0; k < 7; k++) {
    size_t found = 0;
    c0 = cpu();
    for (int i = 0, turns = getenv("LONG") ? 800 : 33; i < turns; i++) {
      AzaArena arena = {0};
      Hits hits = {0};
      Texts in = {0};
      if (asks[k].room >= 0) AZA_PUSH(&in, aza_str(rooms[asks[k].room]));
      double t1 = now();
      OR_DIE(archive_search(a, &arena, &(Search){.term = aza_str(asks[k].term), .rooms = in.count ? &in : NULL, .limit = 32, .is = k == 6 ? IS_LINK : 0}, false, &hits, &error));
      t[i] = now() - t1, found = hits.count;
      free(hits.items), free(in.items), aza_arena_free(&arena);
    }
    char name[64];
    snprintf(name, sizeof name, "%s (%zu)", asks[k].name, found);
    printf("  first %.2f ms, CPU %.3f ms each  ", t[0], (cpu() - c0) / 33);
    say(name, t, 33);
  }
  // Pictures.
  AzaBuf picture = {0};
  for (int i = 0; i < 60000; i++) aza_add_byte(&picture, (uint8_t)dice(256));
  c0 = cpu();
  for (int i = 0; i < 1024; i++) { char k[32]; snprintf(k, sizeof k, "mxc://p/%d", i); double t1 = now(); OR_DIE(archive_keep_media(a, aza_str(k), aza_all(&picture), AZA_STR("image/avif"), &error)); t[i] = now() - t1; }
  printf("  CPU %.3f ms each  ", (cpu() - c0) / 1024), say("a picture kept, 60 KB", t, 1024);
  c0 = cpu();
  for (int i = 0; i < 1024; i++) { char k[32]; AzaArena arena = {0}; AzaStr bytes, type; snprintf(k, sizeof k, "mxc://p/%d", (int)dice(1024)); double t1 = now(); OR_DIE(archive_media(a, &arena, aza_str(k), &bytes, &type, &error)); t[i] = now() - t1; if (bytes.length != 60000) puts("not the picture"), exit(1); aza_arena_free(&arena); }
  printf("  CPU %.3f ms each  ", (cpu() - c0) / 1024), say("a picture read", t, 1024);
  printf("memory %.0f MB, at most %.0f MB; on the disk %.1f MB\n", held(), most(), on_disk(folder));
  archive_close(a);
}
