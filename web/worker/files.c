// What the store needs of a disk (../../.deps/protocol/c/keep/disk.h), in Chrome's private files (OPFS), which a worker reads and writes at once. Only this
// worker has them, so there's no other process to tell of anything.
#include "../../.deps/protocol/c/keep/disk.h"

JS_CALL(file_open) int js_open(const char *path, int make);   // waits. Below 0: there is none, or it can't be had
JS_CALL(file_delete) int js_delete(const char *path);         // waits
JS_CALL(file_close) void js_close(int file);
JS_CALL(file_read) int js_read(int file, void *to, uint32_t n, double at);   // how much there was
JS_CALL(file_write) int js_write(int file, const void *from, uint32_t n, double at);   // 1: all of it, 0: no room, -1: it failed
JS_CALL(file_cut) int js_cut(int file, double size);
JS_CALL(file_size) double js_size(int file);
JS_CALL(file_sync) int js_sync(int file);

__attribute__((noinline)) static int opens(const char *path, int make) { int file; WEB_WAITS(file = js_open(path, make)); return file; }
__attribute__((noinline)) static int deletes(const char *path) { int did; WEB_WAITS(did = js_delete(path)); return did; }

int aza_disk_open(const char *path, AzaError *error) {
  int file = opens(path, 1);
  if (file < 0) aza_fail(error, AZA_FAILED, "the browser doesn't open the store");
  return file;
}
bool aza_disk_exists(const char *path) {                      // an empty one says nothing
  int file = opens(path, 0);
  bool is = file >= 0 && js_size(file) > 0;
  if (file >= 0) js_close(file);
  return is;
}
void aza_disk_close(int file) { js_close(file); }
bool aza_disk_read(int file, void *to, size_t length, uint64_t at) { return js_read(file, to, (uint32_t)length, (double)at) == (int)length; }
int aza_disk_write(int file, const void *from, size_t length, uint64_t at) { return js_write(file, from, (uint32_t)length, (double)at); }
int64_t aza_disk_size(int file) { return (int64_t)js_size(file); }
void aza_disk_cut(int file, uint64_t size) { js_cut(file, (double)size); }
bool aza_disk_sync(int file, bool power) { return js_sync(file); }
AzaShared *aza_disk_share(const char *path, int *lock) { return *lock = -1, NULL; }
void aza_disk_unshare(AzaShared *s, int lock) {}
void aza_disk_lock(int lock, bool on) {}
bool aza_disk_lives(int32_t pid) { return true; }
int web_unlink(const char *path) { return deletes(path) ? 0 : -1; }
