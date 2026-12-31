// What an account's store holds, by table: store_look FOLDER KEYHEX
#include <stdio.h>
#include "../../archive_inside.h"
static bool look(AzaTxn *t, void *of) {
  (void)of;
  static const char *const names[] = {"meta", "rooms", "room ids", "events", "ids", "waiting", "links", "packs", "pages", "edges", "rows", "said", "said by", "signs", "stale", "files", "small", "small for"};
  for (int i = 0; i < (int)(sizeof names / sizeof *names); i++) {
    AzaWalk w = {0};
    size_t n = 0, bytes = 0, large = 0;
    for (bool on = aza_walk_from(&w, t, i, AZA_NONE); on; on = aza_walk_on(&w)) { size_t l = aza_walk_key(&w).length + aza_walk_value(&w).length; n++, bytes += l, large += l > 1280 ? (l + 4095) / 4096 : 0; }
    aza_walk_done(&w);
    printf("%-10s %8zu  %9.1f KB  %zu pages of large ones\n", names[i], n, (double)bytes / 1024, large);
  }
  return true;
}
int main(int n, char **v) {
  uint8_t key[32] = {0};
  AzaError e = {0};
  if (n > 2) aza_from_hex(aza_str(v[2]), key, 32);
  Archive *a = archive_open(v[1], key, &e);
  if (!a) return printf("%s\n", e.message), 1;
  aza_keep_read(a->db, look, NULL, &e);
  bool good = aza_keep_check(a->db, &e);
  printf("in use %lld KB, %s %s\n", aza_keep_size(a->db) / 1024, good ? "sound" : "not sound:", e.message);
  archive_close(a);
}
