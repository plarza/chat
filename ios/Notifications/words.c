#include "words.h"

Words words_of(AzaArena *arena, const AzaJson *n) {
  Words w = {.id = aza_json_str(aza_json_get(n, "senderId")), .face = aza_json_str(aza_json_get(n, "senderAvatar"))};
  AzaStr room = aza_json_str(aza_json_get(n, "roomName"));
  w.known = room.at != NULL;
  if (!room.length) room = AZA_STR("Chat");
  w.who = aza_json_str(aza_json_get(n, "senderName"));
  if (!w.who.length && w.id.length) {                         // "@mira:aza.network" is mira
    AzaStr rest = aza_from(w.id, 1);
    w.who = aza_put_str(arena, aza_split(&rest, AZA_STR(":")));
  }
  const AzaJson *opened = aza_json_get(n, "decrypted");
  w.text = aza_json_str(aza_json_get(n, "text"));
  if (!aza_json_is_null(opened) && !aza_json_true(opened)) w.text = AZA_STR("Encrypted message");
  else if (!w.text.length) w.text = AZA_STR("New message");
  bool two = aza_json_true(aza_json_get(n, "isDm"));
  if (!two) w.group = room;
  w.title = two && w.who.length ? w.who : room;
  w.body = two || !w.who.length ? w.text : aza_put_format(arena, "%.*s: %.*s", AZA_ARG(w.who), AZA_ARG(w.text));
  if (!aza_starts(w.face, AZA_STR("mxc://"))) w.face = AZA_NONE;
  return w;
}

#ifdef TEST_WORDS
// clang -std=gnu23 -fsanitize=address,undefined -DTEST_WORDS -I../.deps/protocol/c/base notifications/words.c ../.deps/protocol/c/base/{base,json}.c
#include <assert.h>
#include <stdio.h>
static void is(const char *json, const char *title, const char *body, const char *group) {
  AzaArena a = {};
  Words w = words_of(&a, aza_json_read(&a, aza_str(json), NULL));
  if (!aza_same(w.title, aza_str(title)) || !aza_same(w.body, aza_str(body)) || !aza_same(w.group, aza_str(group))) {
    printf("%s\n  %.*s | %.*s | %.*s\n", json, AZA_ARG(w.title), AZA_ARG(w.body), AZA_ARG(w.group));
    assert(false);
  }
  aza_arena_free(&a);
}
int main(void) {
  is("{\"roomName\":\"Mira\",\"isDm\":true,\"senderId\":\"@mira:aza.network\",\"senderName\":\"Mira\",\"text\":\"hello\",\"decrypted\":true}", "Mira", "hello", NULL);
  is("{\"roomName\":\"Climbing\",\"isDm\":false,\"senderId\":\"@mira:aza.network\",\"senderName\":\"Mira\",\"text\":\"hello\",\"decrypted\":true}", "Climbing", "Mira: hello", "Climbing");
  is("{\"roomName\":\"Climbing\",\"isDm\":false,\"senderId\":\"@mira:aza.network\",\"senderName\":null,\"text\":\"\",\"decrypted\":true}", "Climbing", "mira: New message", "Climbing");
  is("{\"roomName\":\"Climbing\",\"isDm\":true,\"senderId\":\"@mira:aza.network\",\"senderName\":\"Mira\",\"text\":\"x\",\"decrypted\":false}", "Mira", "Encrypted message", NULL);
  is("{\"isDm\":false,\"senderId\":\"@mira:aza.network\",\"text\":\"\",\"decrypted\":true}", "Chat", "mira: New message", "Chat");
  is("{\"roomName\":\"Two\",\"isDm\":true}", "Two", "New message", NULL);
  is("{}", "Chat", "New message", "Chat");
  puts("words: good");
}
#endif
