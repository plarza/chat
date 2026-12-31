// SQLite on Chrome's private files (OPFS), which a worker reads and writes at once: each file has one handle here, whoever opens it. Only this worker has
// them, so what connections say to each other, who reads and who writes, and the log's index, is kept in memory.
#include "../../.deps/protocol/c/base/base.h"
#include "../../.deps/protocol/c/base/task.h"
#include <sqlite3.h>

JS_CALL(file_open) int js_open(const char *path, int make);   // waits. Below 0: there is none, or it can't be had
JS_CALL(file_delete) int js_delete(const char *path);         // waits
JS_CALL(file_close) void js_close(int file);
JS_CALL(file_read) int js_read(int file, void *to, uint32_t n, double at);   // how much there was
JS_CALL(file_write) int js_write(int file, const void *from, uint32_t n, double at);   // 1: all of it, 0: no room, -1: it failed
JS_CALL(file_cut) int js_cut(int file, double size);
JS_CALL(file_size) double js_size(int file);
JS_CALL(file_sync) int js_sync(int file);

typedef struct Node {
  struct Node *next;
  char *path;
  int file, opens;
  int readers;                                                // that have SHARED or more
  int level;                                                  // the highest anybody has
  int maps;
  AZA_LIST(void *) index;
  int slots[SQLITE_SHM_NLOCK];                                // so many read; -1: one writes
} Node;
typedef struct { sqlite3_file base; Node *node; int level; bool mapped; uint32_t reads, writes; } File;
static Node *nodes;
static pthread_mutex_t opening = PTHREAD_MUTEX_INITIALIZER;   // others have their turn while Chrome opens one

static int close_file(sqlite3_file *f);
static int read_file(sqlite3_file *f, void *to, int n, sqlite3_int64 at) {
  int got = js_read(((File *)f)->node->file, to, (uint32_t)n, (double)at);
  if (got < 0) return SQLITE_IOERR_READ;
  if (got < n) return memset((char *)to + got, 0, (size_t)(n - got)), SQLITE_IOERR_SHORT_READ;
  return SQLITE_OK;
}
static int write_file(sqlite3_file *f, const void *from, int n, sqlite3_int64 at) {
  int did = js_write(((File *)f)->node->file, from, (uint32_t)n, (double)at);
  return did > 0 ? SQLITE_OK : did ? SQLITE_IOERR_WRITE : SQLITE_FULL;
}
static int cut_file(sqlite3_file *f, sqlite3_int64 size) { return js_cut(((File *)f)->node->file, (double)size) ? SQLITE_OK : SQLITE_IOERR_TRUNCATE; }
static int sync_file(sqlite3_file *f, int how) { return js_sync(((File *)f)->node->file) ? SQLITE_OK : SQLITE_IOERR_FSYNC; }
static int size_file(sqlite3_file *f, sqlite3_int64 *size) { return *size = (sqlite3_int64)js_size(((File *)f)->node->file), SQLITE_OK; }

static int lock_file(sqlite3_file *of, int level) {
  File *f = (File *)of;
  Node *n = f->node;
  if (f->level >= level) return SQLITE_OK;
  if (level == SQLITE_LOCK_SHARED) {
    if (n->level >= SQLITE_LOCK_PENDING) return SQLITE_BUSY;
    n->readers++, f->level = level;
    if (n->level < level) n->level = level;
    return SQLITE_OK;
  }
  if (n->level > f->level && n->level >= SQLITE_LOCK_RESERVED) return SQLITE_BUSY;   // another has it
  if (level == SQLITE_LOCK_EXCLUSIVE && n->readers > 1) return n->level = f->level = SQLITE_LOCK_PENDING, SQLITE_BUSY;
  return n->level = f->level = level, SQLITE_OK;
}
static int unlock_file(sqlite3_file *of, int level) {
  File *f = (File *)of;
  Node *n = f->node;
  if (f->level <= level) return SQLITE_OK;
  if (f->level >= SQLITE_LOCK_RESERVED) n->level = SQLITE_LOCK_SHARED;
  if (level == SQLITE_LOCK_NONE && !--n->readers) n->level = SQLITE_LOCK_NONE;
  return f->level = level, SQLITE_OK;
}
static int reserved_file(sqlite3_file *f, int *is) { return *is = ((File *)f)->node->level >= SQLITE_LOCK_RESERVED, SQLITE_OK; }
static int control(sqlite3_file *f, int what, void *arg) { return SQLITE_NOTFOUND; }
static int sector(sqlite3_file *f) { return 4096; }
static int ways(sqlite3_file *f) { return SQLITE_IOCAP_UNDELETABLE_WHEN_OPEN | SQLITE_IOCAP_POWERSAFE_OVERWRITE; }

static int map_index(sqlite3_file *of, int region, int size, int make, void volatile **at) {
  File *f = (File *)of;
  Node *n = f->node;
  if (!f->mapped) f->mapped = true, n->maps++;
  *at = NULL;
  if ((size_t)region >= n->index.count && !make) return SQLITE_OK;
  while ((size_t)region >= n->index.count) AZA_PUSH(&n->index, calloc(1, (size_t)size));
  return *at = n->index.items[region], SQLITE_OK;
}
static int lock_index(sqlite3_file *of, int from, int count, int how) {
  File *f = (File *)of;
  int *slot = f->node->slots;
  uint32_t mask = ((1u << count) - 1) << from;
  if (how & SQLITE_SHM_UNLOCK) {
    for (int i = from; i < from + count; i++) {
      if (f->writes >> i & 1) slot[i] = 0;
      else if (f->reads >> i & 1) slot[i]--;
    }
    return f->writes &= ~mask, f->reads &= ~mask, SQLITE_OK;
  }
  if (how & SQLITE_SHM_SHARED) {
    if (f->reads & mask) return SQLITE_OK;
    if (slot[from] < 0) return SQLITE_BUSY;
    return slot[from]++, f->reads |= mask, SQLITE_OK;
  }
  for (int i = from; i < from + count; i++) if (!(f->writes >> i & 1) && slot[i]) return SQLITE_BUSY;
  for (int i = from; i < from + count; i++) slot[i] = -1;
  return f->writes |= mask, SQLITE_OK;
}
static void barrier(sqlite3_file *f) {}
static int unmap_index(sqlite3_file *of, int delete) {
  File *f = (File *)of;
  if (!f->mapped) return SQLITE_OK;
  f->mapped = false;
  if (--f->node->maps) return SQLITE_OK;
  for (size_t i = 0; i < f->node->index.count; i++) free(f->node->index.items[i]);
  return free(f->node->index.items), memset(&f->node->index, 0, sizeof f->node->index), SQLITE_OK;
}
static const sqlite3_io_methods methods = {2, close_file, read_file, write_file, cut_file, sync_file, size_file, lock_file, unlock_file, reserved_file, control, sector, ways, map_index, lock_index, barrier, unmap_index};

static int close_file(sqlite3_file *of) {
  File *f = (File *)of;
  Node *n = f->node;
  unmap_index(of, 0), unlock_file(of, SQLITE_LOCK_NONE);
  if (--n->opens) return SQLITE_OK;
  for (Node **at = &nodes; *at; at = &(*at)->next) if (*at == n) { *at = n->next; break; }
  return js_close(n->file), free(n->path), free(n), SQLITE_OK;
}
static Node *node_at(const char *path) {
  Node *n = nodes;
  while (n && strcmp(n->path, path)) n = n->next;
  return n;
}
__attribute__((noinline)) static int opens(const char *path, int make) { int file; WEB_WAITS(file = js_open(path, make)); return file; }
__attribute__((noinline)) static int deletes(const char *path) { int did; WEB_WAITS(did = js_delete(path)); return did; }

static int open_file(sqlite3_vfs *v, const char *path, sqlite3_file *of, int flags, int *got) {
  File *f = (File *)of;
  *f = (File){0};
  if (!path) return SQLITE_CANTOPEN;                          // what is only for a moment is in memory
  pthread_mutex_lock(&opening);
  Node *n = node_at(path);
  if (!n) {
    int file = opens(path, (flags & SQLITE_OPEN_CREATE) != 0);
    if (file >= 0) n = AZA_NEW(Node), n->path = strdup(path), n->file = file, n->next = nodes, nodes = n;
  }
  if (n) n->opens++, f->node = n, f->base.pMethods = &methods;
  pthread_mutex_unlock(&opening);
  if (got) *got = flags;
  return n ? SQLITE_OK : SQLITE_CANTOPEN;
}
int web_unlink(const char *path) {
  pthread_mutex_lock(&opening);
  bool did = !node_at(path) && deletes(path);
  pthread_mutex_unlock(&opening);
  return did ? 0 : -1;
}
static int delete_file(sqlite3_vfs *v, const char *path, int sync) { return web_unlink(path) ? SQLITE_IOERR_DELETE_NOENT : SQLITE_OK; }
static int is_there(sqlite3_vfs *v, const char *path, int what, int *is) {
  pthread_mutex_lock(&opening);
  if (!(*is = node_at(path) != NULL)) {
    int file = opens(path, 0);
    // An empty one says nothing: SQLite asks so of a log or a journal that may have been left.
    if (file >= 0) *is = js_size(file) > 0, js_close(file);
  }
  pthread_mutex_unlock(&opening);
  return SQLITE_OK;
}
static int full_path(sqlite3_vfs *v, const char *path, int size, char *to) { return sqlite3_snprintf(size, to, "%s", path), SQLITE_OK; }
static int random_bytes(sqlite3_vfs *v, int n, char *to) { return aza_random(to, (size_t)n), n; }
static int sleeps(sqlite3_vfs *v, int us) { return aza_sleep(NULL, (uint32_t)us / 1000 + 1), us; }
static int last_error(sqlite3_vfs *v, int n, char *to) { return 0; }
static int now64(sqlite3_vfs *v, sqlite3_int64 *at) { return *at = aza_now_ms() + 210866760000000, SQLITE_OK; }
static int now_days(sqlite3_vfs *v, double *at) { return *at = (double)(aza_now_ms() + 210866760000000) / 86400000., SQLITE_OK; }

int sqlite3_os_init(void) {
  static sqlite3_vfs vfs = {.iVersion = 2, .szOsFile = sizeof(File), .mxPathname = 512, .zName = "opfs", .xOpen = open_file, .xDelete = delete_file, .xAccess = is_there, .xFullPathname = full_path,
                            .xRandomness = random_bytes, .xSleep = sleeps, .xCurrentTime = now_days, .xGetLastError = last_error, .xCurrentTimeInt64 = now64};
  return sqlite3_vfs_register(&vfs, 1);
}
int sqlite3_os_end(void) { return SQLITE_OK; }
