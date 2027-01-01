// The pictures' store once it is full, which it is for good after a week: what was just seen stays, what was longest unseen goes, and it is so after it was closed.
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include "../../archive.h"
static int bad;
static bool has(Archive *a, int i, size_t size) {
  AzaArena arena = {0};
  AzaStr bytes, type;
  AzaError error = {0};
  char k[32];
  snprintf(k, sizeof k, "mxc://p/%d", i);
  if (!archive_media(a, &arena, aza_str(k), &bytes, &type, &error)) printf("read %d: %s\n", i, error.message), bad++;
  bool is = bytes.length == size && bytes.at[size - 1] == (char)i;
  aza_arena_free(&arena);
  return is;
}
int main(void) {
  char folder[] = "/tmp/pictures-XXXXXX";
  if (!mkdtemp(folder)) return 2;
  uint8_t key[32] = {1};
  AzaError error = {0};
  enum { SIZE = 1 << 18, COUNT = 1 << 11 };                  // twice what there is room for
  char *b = malloc(SIZE);
  memset(b, 7, SIZE);
  Archive *a = archive_open(folder, key, &error);
  for (int i = 0; i < COUNT; i++) {
    char k[32];
    snprintf(k, sizeof k, "mxc://p/%d", i), b[SIZE - 1] = (char)i;
    error = (AzaError){0};
    if (!archive_keep_media(a, aza_str(k), aza_bytes(b, SIZE), AZA_STR("image/avif"), &error) && bad++ < 4) printf("write %d: %s\n", i, error.message);
    if (!has(a, i, SIZE) && bad++ < 8) printf("%d isn't there once it was written\n", i);
    if (i > 64 && !has(a, 0, SIZE) && bad++ < 8) printf("0 went at %d, though it was looked at all along\n", i);
  }
  for (int again = 0; again < 2; again++) {
    int n = 0, last = 0;
    for (int i = 0; i < COUNT; i++) { bool is = has(a, i, SIZE); n += is; if (i >= COUNT - 512) last += is; }
    printf("%d of %d there, %d of the last 512\n", n, COUNT, last);
    if (n < 1000 || last < 512) bad++;
    archive_close(a), a = archive_open(folder, key, &error);
    if (!a) return printf("doesn't open again: %s\n", error.message), 1;
  }
  archive_close(a);
  char rm[64];
  snprintf(rm, sizeof rm, "%s/chat.keep", folder), unlink(rm), snprintf(rm, sizeof rm, "%s/media.keep", folder), unlink(rm), rmdir(folder);
  return printf("%d wrong\n", bad), bad != 0;
}
