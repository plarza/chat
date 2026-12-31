// Finding, without an engine: what is asked while a question is out, pages, history that still comes in, a search that is closed too soon; words, addresses.
//   clang -std=gnu23 -g -fsanitize=address,undefined -DTEST_SEARCH -Icore -I../core/include -I../.deps/protocol/c/base -I../.deps/ui/engine/src tests/search_test.c ../.deps/protocol/c/base/{base,json,snap,unicode}.c -licucore -framework CoreFoundation -framework Security -o /tmp/search && /tmp/search
#ifdef TEST_SEARCH
#include "../core/search.c"
#define account_ended directory_ended
#include "../core/directory.c"
#include <assert.h>

static int bad, checks;
#define IS(x) (checks++, (x) ? (void)0 : (void)(bad++, printf("%d: not so: %s\n", __LINE__, #x)))

// ---- the engine that isn't there. A page is a text: "id:words|id:words", with "+" for more, "?" for history that is missing.
typedef struct { const char *id, *text; bool settled; } Made;
struct ChatBytes { Made hits[64]; int n; int64_t more, pending; };
static struct { char json[1024]; Listed done; void *of; bool out; } asked_[8];
static int asked_n, cancelled;
static char last[1024];
ChatTicket ask_list(const char *method, const char *json, Listed done, void *of) {
  assert(asked_n < 8);
  asked_[asked_n] = (typeof(*asked_)){.done = done, .of = of, .out = true};
  snprintf(asked_[asked_n++].json, 1024, "%s", json);
  snprintf(last, sizeof last, "%s", json);
  return (ChatTicket)asked_n;
}
void ask_cancel(uint64_t t) { cancelled++; }
static void answer(const char *page) {                        // the one that has waited longest; NULL: it failed
  assert(asked_n);
  typeof(*asked_) a = asked_[0];
  memmove(asked_, asked_ + 1, sizeof *asked_ * (size_t)--asked_n);
  if (!page) return a.done(a.of, "It failed", NULL);
  struct ChatBytes b = {};
  char copy_[1024], *rest = copy_, *one;
  snprintf(copy_, sizeof copy_, "%s", page);
  for (char *c = copy_; *c; c++)
    if (*c == '+') b.more = 1, *c = 0;
    else if (*c == '?') b.more = b.pending = 1, *c = 0;
  while ((one = strsep(&rest, "|")) && *one) {
    char *text = strrchr(one, 58);
    *text = 0;
    b.hits[b.n++] = (Made){one, text + 1, !b.pending};
  }
  a.done(a.of, NULL, &b);
}
RowsUpdate rows_update(const ChatBytes *b) { return (RowsUpdate){.changes = 2, .at = (const void *)b, .end = NULL}; }
bool rows_next(RowsUpdate *u, RowsChange *c) {
  if (!u->changes) return false;
  const ChatBytes *b = (const void *)u->at;
  *c = (RowsChange){.view = 2 - u->changes, .rows = {.base = (const void *)b, .count = u->changes == 2 ? (uint32_t)b->n : 1}};
  u->changes--;
  return true;
}
AzaStr rows_str(const Rows *r, uint32_t i, uint32_t column) {
  const Made *m = ((const ChatBytes *)(const void *)r->base)->hits + i;
  return column == 0 || column == 1 || column == 2 ? aza_str(m->id) : column == 6 ? aza_str(m->text) : column == 8 && m->settled ? aza_str(m->id) : AZA_NONE;
}
int64_t rows_int(const Rows *r, uint32_t i, uint32_t column) {
  const ChatBytes *b = (const void *)r->base;
  return column == 5 ? 1000 : column == 0 ? b->more : b->pending;
}
Rows rows_list(const Rows *r, uint32_t i, uint32_t column) { return (Rows){}; }

static void (*ends[4])(void);
static int end_n;
void when_ended(void (*f)(void)) { ends[end_n++] = f; }
static int locks;
void az_lock(void) { assert(!locks++); }
void az_unlock(void) { assert(!--locks); }
void az_wake(void) {}
const You *you(void) { static You me = {.id = "@me:x"}; return &me; }
int rooms_sections(const char *space, Section out[4]) {
  static Chat a = {.id = "!1", .name = "Mira Å", .with = "@mira:x", .dm = true, .latest = {.at = 1}}, b = {.id = "!2", .name = "Tobi", .with = "@tobi:x", .dm = true, .latest = {.at = 5}}, c = {.id = "!3", .name = "Miracles"};
  static const Chat *all[] = {&a, &b, &c};
  out[0] = (Section){GROUP_RECENT, all, 3};
  return 1;
}
char *(json_of)(const char *shape, ...) { return strdup("{}"); }
void ask(const char *method, const char *json, Answered done, void *of) { snprintf(last, sizeof last, "%s", json); }
static char paths[4][256];
static struct { Answered done; void *of; } server[4];
static int server_n;
void ask_server(const char *verb, const char *path, const char *json, Answered done, void *of) {
  snprintf(paths[server_n], 256, "%s", path);
  server[server_n++] = (typeof(*server)){done, of};
}
static void serve(const char *json) {
  assert(server_n);
  typeof(*server) s = server[0];
  memmove(server, server + 1, sizeof *server * (size_t)--server_n);
  AzaArena arena = {};
  s.done(s.of, json ? NULL : "No", json ? aza_json_read(&arena, aza_str(json), NULL) : NULL);
  aza_arena_free(&arena);
}

static bool found_is(const Search *s, const char *ids) {
  char all[256] = "";
  const Found *f = search_found(s);
  for (int i = 0; i < f->count; i++) strcat(all, f->hits[i]->event);
  return !strcmp(all, ids);
}
static bool marks_are(const char *text, const char *words, int n, int a, int b) {
  int out[8][2] = {}, k = words_in(text, words, out, 8);
  return k == n && (n < 1 || (out[0][0] == a && out[0][1] == b));
}

int main(void) {
  Search *s = search_new();
  search_for(s, "a", NULL, 0);
  IS(asked_n == 1 && search_found(s)->looking);
  search_for(s, "ab", NULL, 0), search_for(s, "abc", NULL, 0);
  IS(asked_n == 1 && !cancelled);                             // one is out, and it isn't given up for nothing
  answer("x:wrong");
  IS(asked_n == 1 && strstr(last, "\"abc\"") && found_is(s, ""));   // the last that was typed; and what came for another word isn't shown
  answer("1:one|2:two+");
  IS(found_is(s, "12") && search_found(s)->more && !search_found(s)->looking);
  const Hit *kept_ = search_found(s)->hits[0];
  search_more(s), search_more(s);
  IS(asked_n == 1 && strstr(last, "\"before\":\"2\""));
  answer("3:three");
  IS(found_is(s, "123") && !search_found(s)->more);
  search_more(s);
  IS(!asked_n);
  search_for(s, " abc ", NULL, 0);
  IS(!asked_n);                                               // the same question
  search_for(s, "abcd", NULL, 0);
  IS(found_is(s, "123") && search_found(s)->looking);         // no letter empties the list
  answer("1:one");
  IS(found_is(s, "1") && search_found(s)->hits[0] == kept_);  // and what stays is the same thing
  // History still comes in.
  search_for(s, "h", NULL, 0);
  answer("1:one?");
  IS(!asked_n && found_is(s, "1") && search_found(s)->arriving && search_found(s)->more);
  search_more(s);
  IS(strstr(last, "\"advance\":true") && strstr(last, "\"showing\":1") && !strstr(last, "before"));
  answer("1:one?");
  IS(asked_n == 1);                                           // nothing new: on it goes
  answer("0:new|1:one?");
  IS(!asked_n && found_is(s, "01"));
  search_more(s);
  search_for(s, "other", NULL, 0);
  IS(cancelled == 1 && asked_n == 1);                         // that one may wait for the network
  answer(NULL);
  IS(asked_n == 1 && !search_found(s)->failed && strstr(last, "other"));
  answer(NULL);
  IS(search_found(s)->failed && !search_found(s)->looking);
  search_more(s);
  answer("5:five");
  IS(found_is(s, "5") && !search_found(s)->failed);
  search_sift(s, "", NULL, 0, &(Sift){.who = "@mira:x", .from = 5, .kinds = FIND_PHOTOS | FIND_VOICE});
  IS(strstr(last, "\"sender\":\"@mira:x\"") && strstr(last, "\"from\":5") && strstr(last, "[\"photo\",\"voice\"]") && !strstr(last, "\"to\""));
  search_for(s, "", NULL, 0);
  IS(found_is(s, "") && !search_found(s)->looking);
  answer("9:late");
  IS(found_is(s, ""));                                        // cleared while it was out
  search_for(s, "x", (const char *const[]){"!a"}, 0);
  IS(!asked_n);                                               // in no chat at all
  search_for(s, "x", (const char *const[]){"!a", "!b"}, 2);
  IS(strstr(last, "[\"!a\",\"!b\"]"));
  az_lock(), search_free(s), az_unlock();
  answer("1:one");                                            // it was closed: nothing is left, says the sanitizer

  IS(marks_are("Zoë’s café", "cafe", 1, 9, 14));
  IS(marks_are("STRASSE straße", "straße", 2, 0, 7));
  IS(marks_are("abcabc", "abc bca", 1, 0, 6));
  IS(marks_are("one two", "two one", 2, 0, 3));
  IS(marks_are("one", "one two", -1, 0, 0));
  IS(marks_are("anything", "", 0, 0, 0));
  IS(marks_are("東京タワー", "京タ", 1, 3, 9));
  IS(marks_are("مرحبا بك", "بك", 1, 11, 15));
  IS(marks_are("ﬁne", "f", 1, 0, 3));                         // half of a letter is all of it

  Address a;
  IS(address_in(" @mira:aza.network ", &a) && a.kind == ADDRESS_USER && !strcmp(a.is, "@mira:aza.network"));
  IS(address_in("#cats:aza.network", &a) && a.kind == ADDRESS_ROOM);
  IS(address_in("https://matrix.to/#/%23cats%3Aaza.network/%24event%3Ax?via=aza.network&via=b.org", &a) && !strcmp(a.is, "#cats:aza.network") && !strcmp(a.event, "$event:x") && a.vias == 2 && !strcmp(a.via[1], "b.org"));
  IS(address_in("https://matrix.to/#/!abc:x.org?via=x.org", &a) && !strcmp(a.is, "!abc:x.org") && a.vias == 1);
  IS(address_in("matrix:u/mira:aza.network?action=chat", &a) && !strcmp(a.is, "@mira:aza.network"));
  IS(address_in("matrix:roomid/abc:x/e/event?via=x", &a) && !strcmp(a.is, "!abc:x") && !strcmp(a.event, "$event"));
  IS(!address_in("mira", &a) && !address_in("@mira", &a) && !address_in("@:x", &a) && !address_in("a @mira:x", &a) && !address_in("https://example.org/#/x", &a) && !address_in("", &a) && !address_in("matrix:", &a));

  Directory *d = directory_new();
  directory_for(d, "");
  IS(directory_found(d)->count == 2 && !strcmp(directory_found(d)->all[0]->name, "Tobi") && !asked_n);   // whom you wrote with last
  directory_for(d, "mira");
  IS(directory_found(d)->count == 1 && directory_found(d)->looking && asked_n == 1 && server_n == 1);
  answer("@mira:x:x|@miranda:x:x");
  serve("{\"chunk\":[{\"room_id\":\"!c\",\"name\":\"Mirabelle\",\"num_joined_members\":3}]}");
  IS(directory_found(d)->count == 3 && !directory_found(d)->looking);   // Mira once, though both know her
  directory_for(d, "https://matrix.to/#/#cats:x");
  IS(server_n == 1 && strstr(paths[0], "room_summary/%23cats%3Ax"));
  serve(NULL);
  IS(server_n == 1 && strstr(paths[0], "directory/room/%23cats%3Ax"));
  serve("{\"room_id\":\"!cats\"}");
  IS(directory_found(d)->count == 1 && !strcmp(directory_found(d)->all[0]->name, "#cats:x"));
  directory_for(d, "@new:x");
  IS(directory_found(d)->count == 1 && directory_found(d)->all[0]->person && !strcmp(directory_found(d)->all[0]->name, "new"));
  az_lock(), directory_free(d), az_unlock();
  answer("");
  for (int i = 0; i < end_n; i++) ends[i]();
  printf("%d checks, %d wrong\n", checks, bad);
  return bad > 0;
}
#endif
