// Finding emoji, packs and what is changed in them, and GIFs' answers, against a server of a few lines here:
//   tests/emoji_test.sh                 SAN=address,undefined tests/emoji_test.sh
#ifdef TEST_EMOJI
#include "../core/gifs.c"
#include "session.h"
#include <stdio.h>
#include <time.h>
#include <unistd.h>

static int wrong, right;
#define GOOD(x) ((x) ? (void)right++ : (void)(wrong++, printf("line %d: %s\n", __LINE__, #x)))

// ---- the phone: what is kept, and what is said
static struct { char *name, *value; } keeps[16];
static char **kept_at(const char *name) {
  int i = 0;
  while (keeps[i].name && strcmp(keeps[i].name, name)) i++;
  if (!keeps[i].name) keeps[i].name = strdup(name);
  return &keeps[i].value;
}
void keep_set_text(const char *name, const char *text) { char **v = kept_at(name); free(*v); *v = text ? strdup(text) : NULL; }
const char *keep_text(const char *name) { return *kept_at(name); }
void keep_set_json(const char *name, const char *json) { keep_set_text(name, json); }
const AzaJson *keep_json(AzaArena *a, const char *name) { const char *v = keep_text(name); return v ? aza_json_read(a, aza_put_str(a, aza_str(v)), NULL) : NULL; }
void az_copy_text(char *to, size_t room, const char *s) { strlcpy(to, s, room); }
static _Thread_local int locks;
void az_lock(void) { locks++; }
void az_unlock(void) { locks--; }
void az_wake(void) {}
void az_felt(AzFelt f) {}
static char said[256];
void say_problem(const char *s) { strlcpy(said, s, sizeof said); }
const char *say(const char *f, ...) { static char all[8][512]; static int n; char *to = all[n++ & 7]; va_list a; va_start(a, f); vsnprintf(to, 512, f, a); va_end(a); return to; }
void problem_words(const ChatProblem *p, char *out, size_t size) { strlcpy(out, p->network ? "Offline" : p->message ? p->message : "", size); }
bool problem_offline(const char *problem) { return problem && !strcmp(problem, "Offline"); }
static int out_;
void busy(int by) { out_ += by; }
char *json_text(const char *t) { AzaBuf b = {}; AzaJsonOut o = {&b, false}; aza_json_put_text(&o, t); return b.at; }
char *(json_of)(const char *shape, ...) {                       // the shapes emotes.c uses
  AzaBuf b = {}; AzaJsonOut o = {&b, false}; va_list a; va_start(a, shape); aza_json_open(&o);
  for (const char *p = shape; (p = strstr(p, "s:")); p += 3) { aza_json_key(&o, va_arg(a, const char *)); const char *v = va_arg(a, const char *); p[2] == 'j' ? aza_json_put_raw(&o, aza_str(v)) : aza_json_put_text(&o, v); }
  va_end(a); aza_json_close(&o); return b.at;
}
void let_go(const void *s) { aza_snap_drop(s); }

// ---- the account
static uint32_t account = 1;
uint32_t account_now(void) { return account; }
const You *you(void) { static You y = {.id = "@jules:example.org"}; return &y; }
static void (*opens)(void), (*ends_)(void);
void when_open(void (*f)(void)) { opens = f; }
void when_ended(void (*f)(void)) { ends_ = f; }

// ---- the server. What it is asked is answered by settle_(), later, as in the app
static char *user_doc, *rooms_doc, *room_state, *other_state; // NULL: there is none
static int fails_get, sets, uploads;
static bool phone_knows = true;                               // the phone's own copy is what the server has
typedef struct { void (*run)(void *); void *of; } Later;
static AZA_LIST(Later) queue;
typedef struct { char *method, *json; Answered done; ChatDone raw; void *of; } Req;
struct ChatBytes { char *text; };
const void *chat_bytes_at(const ChatBytes *b) { return b->text; }
size_t chat_bytes_length(const ChatBytes *b) { return strlen(b->text); }
void chat_bytes_drop(ChatBytes *b) { if (b) free(b->text), free(b); }
static const char *state(AzaStr room) { return aza_find(room, AZA_STR("other")) >= 0 ? other_state : room_state; }
static void runs(void *of) {
  Req *q = of;
  AzaArena a = {};
  const AzaJson *j = aza_json_read(&a, aza_str(q->json), NULL);
  char *out = NULL;
  const char *problem = NULL;
  if (q->raw) {                                               // GET account_data
    AzaStr path = aza_json_str(aza_json_get(j, "path"));
    const char *doc = aza_find(path, AZA_STR("user_emotes")) >= 0 ? user_doc : rooms_doc;
    ChatProblem none = {.message = "no", .code = "M_NOT_FOUND", .status = 404}, down = {.message = "down", .status = 500};
    ChatBytes *b = doc ? AZA_NEW(ChatBytes) : NULL;
    if (b) b->text = strdup(doc);
    if (fails_get) fails_get--, chat_bytes_drop(b), q->raw(q->of, &down, NULL);
    else q->raw(q->of, doc ? NULL : &none, b);
  } else {
    if (!strcmp(q->method, "getAccountData")) out = !phone_knows ? strdup("null") : strdup(aza_same(aza_json_str(j), AZA_STR("im.ponies.user_emotes")) ? user_doc ? user_doc : "null" : rooms_doc ? rooms_doc : "null");
    else if (!strcmp(q->method, "roomState")) { const char *s = state(aza_json_str(aza_json_get(j, "roomId"))); asprintf(&out, s ? "[{\"type\":\"im.ponies.room_emotes\",\"state_key\":\"\",\"content\":%s}]" : "[]", s); }
    else if (!strcmp(q->method, "setAccountData")) {
      AzaBuf b = {}; AzaJsonOut o = {&b, false}; aza_json_put(&o, aza_json_get(j, "content")); sets++;
      char **doc = aza_same(aza_json_str(aza_json_get(j, "type")), AZA_STR("im.ponies.user_emotes")) ? &user_doc : &rooms_doc; free(*doc); *doc = b.at;
    } else problem = "no";
    az_lock();
    const AzaJson *answer = out ? aza_json_read(&a, aza_str(out), NULL) : NULL;
    if (q->done) q->done(q->of, problem, answer);
    az_unlock();
  }
  free(out), free(q->method), free(q->json), free(q), aza_arena_free(&a);
}
static void later(const char *method, const char *json, Answered done, ChatDone raw, void *of) {
  Req *q = AZA_NEW(Req); *q = (Req){strdup(method), strdup(json ? json : "null"), done, raw, of};
  AZA_PUSH(&queue, ((Later){runs, q}));
}
void ask(const char *m, const char *j, Answered d, void *of) { later(m, j, d, NULL, of); }
void ask_server(const char *verb, const char *path, const char *json, Answered d, void *of) { later("server", NULL, d, NULL, of); }
ChatEngine *engine_now(void) { return (ChatEngine *)&account; }
ChatTicket chat_call(ChatEngine *e, const char *m, const char *j, ChatDone d, void *of) { later(m, j, NULL, d, of); return 0; }
typedef struct { Answered done; void *of; } Up;
static void upped(void *of) { Up *u = of; AzaArena a = {}; az_lock(); u->done(u->of, NULL, aza_json_read(&a, AZA_STR("\"mxc://example.org/new\""), NULL)); az_unlock(); aza_arena_free(&a); free(u); }
void ask_upload(ChatGiven b, const char *kind, Answered done, void *of) { uploads++; b.free(b.of); Up *u = AZA_NEW(Up); *u = (Up){done, of}; AZA_PUSH(&queue, ((Later){upped, u})); }
void run_aside(void (*work)(void *), void *of) { AZA_PUSH(&queue, ((Later){work, of})); }

// ==== finding ======================================================================================
static const char *first(const char *words, int i) { const char *out[128]; int n = emoji_find(words, out, 128); return i < n ? out[i] : ""; }
#define FIRST(words, is) (!strcmp(first(words, 0), is) ? (void)right++ : (void)(wrong++, printf("%s: %s, not %s\n", words, first(words, 0), is)))
static double ms(void) { struct timespec t; clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t); return (double)t.tv_sec * 1e3 + (double)t.tv_nsec / 1e6; }
static void finding(void) {
  keep_set_json("emoji.usage", "{\"🍿\":3,\"nothing known\":2}");
  keep_set_json("emoji.recent", "[\"🍿\",\"mxc://example.org/old\",\"👍\"]");
  const char *const *r;
  GOOD(emoji_recent(&r) == 3 && !strcmp(r[0], "🍿") && !strcmp(r[1], "mxc://example.org/old") && !strcmp(r[2], "👍"));   // yours are among them
  GOOD((!strcmp(first("quriky", 0), "😜") && !strcmp(first("quriky", 1), "🤪")) || !strcmp(first("quriky", 0), "🤪"));
  FIRST("lol", "😂"); FIRST("love", "❤️"); FIRST("party", "🎉"); FIRST("fire", "🔥"); FIRST(":fire:", "🔥"); FIRST("  Fire ", "🔥"); FIRST("usa", "🇺🇸"); FIRST("ireland", "🇮🇪");
  FIRST("unic", "🦄"); FIRST("preg", "🤰"); FIRST("+1", "👍"); FIRST("piñata", "🪅"); FIRST("pinata", "🪅"); FIRST("thumbs up", "👍");
  GOOD(strstr("🕐🕑🕕🕙🕓🕔🕘🕒🕖🕗🕛🕚", first("o'clock", 0)) && !strcmp(first("o'clock", 0), first("o’clock", 0)));
  GOOD(!*first("", 0) && !*first(":", 0) && !*first("   ", 0) && !*first("qqqqqqqqqzzzzzzz", 0));
  char junk[4096];
  memset(junk, 'a', sizeof junk - 1), junk[sizeof junk - 1] = 0;
  first(junk, 0), first("\xff\xfe\x80 a \xf0\x9f", 0), first("a b c d e f g h i j k l m n o p", 0), first("ÅÄÖ ß ﬁre İ", 0);
  int wave = emoji_index("👋"), hands = emoji_index("🤝");
  GOOD(wave >= 0 && emoji_index("👋🏽") == wave && emoji_at(wave).skins == 5 && emoji_index("nothing") == -1 && emoji_at(hands).skins == 25);
  GOOD(!strcmp(emoji_skin(hands, 0), "🤝🏻") && !strcmp(emoji_skin(hands, 4), "🤝🏿") && !strcmp(emoji_skin(hands, 5), "🫱🏻‍🫲🏼"));
  emoji_give_skin(wave, 2);
  GOOD(!strcmp(emoji_yours(wave), "👋🏽") && strstr(keep_text("emoji.skins"), "👋🏽"));
  GOOD(!strcmp(first("waving hand", 0), "👋🏽"));
  emoji_used("👋🏽"), emoji_used("👍");
  GOOD(emoji_recent(&r) == 4 && !strcmp(r[0], "👍") && !strcmp(r[1], "👋🏽") && !strcmp(r[2], "🍿"));
  for (int i = 0; i < 40; i++) emoji_used(emoji_at(i).text);
  GOOD(emoji_recent(&r) == 24 && !strcmp(r[0], emoji_at(39).text));
  emoji_used(r[23]);                                          // one of the list itself
  GOOD(emoji_recent(&r) == 24 && !strcmp(r[0], emoji_at(16).text));
  GOOD(strstr(keep_text("emoji.usage"), "nothing known"));    // what isn't known here is kept
  // What is used often is lifted among good matches.
  FIRST("heart face", first("heart face", 0));
  const char *second = first("cat", 1);
  char now[64];
  strlcpy(now, second, sizeof now);
  for (int i = 0; i < 20; i++) emoji_used(now);
  FIRST("cat", now);
  // Every beginning of what is looked for: a letter is answered in its own frame.
  static const char *const all[] = {"birthday cake", "crying laughing", "unicorn", "quriky", "face with monocle", "thumbs up", "congradulations"};
  double worst = 0, sum = 0;
  int n = 0, out[128];
  for (int i = 0; i < 7; i++)
    for (size_t k = 1; k <= strlen(all[i]); k++, n++) {
      char words[64];
      snprintf(words, sizeof words, "%.*s", (int)k, all[i]);
      double t = ms();
      emoji_search(words, out, 128);
      t = ms() - t;
      sum += t, worst = t > worst ? t : worst;
    }
  printf("a search: %.2f ms, the slowest %.2f\n", sum / n, worst);
}

// ==== packs ========================================================================================
static void settle_(void) { for (int i = 0; i < 16 && queue.count; i++) { Later *l = queue.items; size_t n = queue.count; queue = (typeof(queue)){}; for (size_t k = 0; k < n; k++) l[k].run(l[k].of); free(l); } }
static const char *code_at(int i) { EmotesMine m = emotes_mine(); return i < m.count ? m.all[i].code : ""; }
static void doc(char **at, const char *json) { free(*at); *at = json ? strdup(json) : NULL; }
static void packs(void) {
  doc(&user_doc, "{\"more\":1,\"images\":{\"wave\":{\"url\":\"mxc://a/wave\",\"body\":\"wave\",\"info\":{\"w\":64,\"h\":32,\"size\":1000,\"mimetype\":\"image/png\"}},\"blob\":{\"url\":\"mxc://a/blob\",\"usage\":[\"sticker\"]},\"bad\":{},\"cat\":{\"url\":\"mxc://a/cat\",\"usage\":[]}}}");
  doc(&rooms_doc, "{\"rooms\":{\"!here:x\":{\"\":{}},\"!other:x\":{\"\":{},\"two\":{}}}}");
  doc(&room_state, "{\"pack\":{\"display_name\":\"Here\",\"usage\":[\"emoticon\"]},\"images\":{\"cat\":{\"url\":\"mxc://b/cat\"},\"dog\":{\"url\":\"mxc://b/dog\"}}}");
  doc(&other_state, "{\"images\":{\"owl\":{\"url\":\"mxc://c/owl\"}}}");
  emotes_start(), opens(), settle_();
  const EmotePack *p;
  int n = emote_packs(NULL, &p);
  GOOD(n >= 2 && !strcmp(p[0].id, "user") && p[0].count == 3 && !strcmp(p[0].name, "Your emoji"));
  GOOD(!strcmp(p[0].emotes[0].code, "blob") && p[0].emotes[0].sticker && !p[0].emotes[0].emoji && p[0].emotes[1].emoji && p[0].emotes[1].sticker && p[0].emotes[2].w == 64 && p[0].emotes[2].bytes == 1000);
  GOOD(!emotes_known("!here:x"));
  emotes_want("!here:x"), settle_();
  GOOD(emotes_known("!here:x"));
  n = emote_packs("!here:x", &p);
  GOOD(n == 3 && !strcmp(p[1].id, "!here:x|") && !strcmp(p[1].name, "Here") && p[1].emotes[0].emoji && !p[1].emotes[0].sticker && !strcmp(p[2].name, "Room emoji"));   // the room's own once
  GOOD(!strcmp(emote_named("!here:x", "cat", 3), "mxc://a/cat") && !strcmp(emote_named("!here:x", "dog", 3), "mxc://b/dog") && !strcmp(emote_named("!here:x", "owl!", 3), "mxc://c/owl"));
  GOOD(!emote_named("!here:x", "blob", 4) && !emote_named("!here:x", "ca", 2) && !emote_named("!here:x", "cats", 4));
  uint64_t t = emotes_turn();
  emotes_want("!here:x"), settle_();
  GOOD(emotes_turn() == t);                                   // the same again is nothing new

  // Another device adds one meanwhile: what is changed here leaves it, and all else, as it is.
  emotes_edit(), settle_();
  doc(&user_doc, "{\"more\":1,\"images\":{\"wave\":{\"url\":\"mxc://a/wave\",\"body\":\"wave\"},\"cat\":{\"url\":\"mxc://a/cat\"},\"new\":{\"url\":\"mxc://a/new\"}}}");
  GOOD(emotes_rename("wave", "Hello There") && !strcmp(code_at(2), "hello_there"));   // seen at once
  settle_();
  GOOD(strstr(user_doc, "\"hello_there\":{\"url\":\"mxc://a/wave\",\"body\":\"hello_there\"}") && strstr(user_doc, "\"new\"") && strstr(user_doc, "\"more\":1") && !strstr(user_doc, "\"wave\"") && out_ == 0);
  GOOD(!emotes_rename("cat", "new") && strstr(said, ":new: is taken") && emotes_rename("cat", "cat") && emotes_rename("cat", "!?"));
  // Two at once, and one of a name that is taken by the time it goes out.
  *said = 0;
  emotes_use("cat", EMOTE_STICKER), emotes_remove("new"), emotes_rename("hello_there", "late");
  GOOD(emotes_mine().count == 2 && !emotes_mine().all[0].emoji);
  settle_();
  GOOD(strstr(user_doc, "\"cat\":{\"url\":\"mxc://a/cat\",\"usage\":[\"sticker\"]}") && !strstr(user_doc, "\"new\"") && strstr(user_doc, "\"late\"") && !*said);
  char *clash = strdup("{\"images\":{\"cat\":{\"url\":\"mxc://a/cat\"},\"kitten\":{\"url\":\"mxc://elsewhere\"}}}");
  emotes_rename("cat", "kitten");
  doc(&user_doc, clash), settle_();
  GOOD(strstr(user_doc, "mxc://elsewhere") && strstr(user_doc, "\"cat\""));
  // The server can't be read: nothing is written, or everything there would be gone.
  int before = sets;
  fails_get = 1, *said = 0;
  emotes_remove("cat");
  GOOD(emotes_mine().count == 1);
  settle_();
  GOOD(sets == before && *said && emotes_mine().count == 2 && strstr(user_doc, "\"cat\"") && out_ == 0);
  // The first one there ever was.
  doc(&user_doc, NULL);
  emotes_edit(), settle_();
  GOOD(emotes_mine().count == 0 && emotes_mine().known);
  char path[] = "/tmp/emoji_test_XXXXXX";
  int f = mkstemp(path);
  GOOD(write(f, "picture", 7) == 7), close(f);
  emotes_add("first", path, "image/png", 32, 16);
  GOOD(emotes_mine().count == 1 && !strncmp(emotes_mine().all[0].url, "file:", 5) && emote_packs(NULL, &p) >= 1 && strcmp(p[0].id, "user"));   // offered once it can be sent
  settle_();
  GOOD(uploads == 1 && strstr(user_doc, "\"first\":{\"url\":\"mxc://example.org/new\",\"info\":{\"mimetype\":\"image/png\",\"w\":32,\"h\":16,\"size\":7}}") && !strcmp(emotes_file("mxc://example.org/new"), path));
  // Rooms' packs.
  EmotesMine m = emotes_mine();
  GOOD(m.room_count == 3 && !strcmp(m.rooms[0].name, "Here") && m.rooms[0].count == 2);
  emotes_drop_room("!other:x", "");
  GOOD(emotes_mine().room_count == 2);
  settle_();
  GOOD(!strcmp(rooms_doc, "{\"rooms\":{\"!here:x\":{\"\":{}},\"!other:x\":{\"two\":{}}}}"));
  emotes_drop_room("!other:x", "two"), settle_();
  GOOD(!strcmp(rooms_doc, "{\"rooms\":{\"!here:x\":{\"\":{}}}}"));
  // The account ends while something is on its way: nothing of it is there, nothing goes to the next one.
  before = sets;
  emotes_remove("first");
  ends_(), account++;
  GOOD(!emotes_mine().known && emote_packs("!here:x", &p) == 0 && out_ == 0);
  opens(), settle_();
  GOOD(sets == before && strstr(user_doc, "\"first\"") && emotes_mine().count == 1);
  char out[8];
  emotes_clean("Hi, Thére-1_!", out, sizeof out);
  GOOD(!strcmp(out, "hi_thre"));
  unlink(path);
}

// ==== GIFs =========================================================================================
static void gif_answers(void) {
  char name[300];
  GOOD(!strcmp(gif_file(&(Gif){.id = "x", .title = "  Hello:  \"World\" / *  "}, name, sizeof name), "Hello World.webp"));
  GOOD(!strcmp(gif_file(&(Gif){.id = "some-id", .title = " ?? "}, name, sizeof name), "some-id.webp"));
  char longer[400];
  memset(longer, 'x', 399), longer[399] = 0;
  GOOD(strlen(gif_file(&(Gif){.id = "x", .title = longer}, name, sizeof name)) == 96 + 5);
  home_from(AZA_STR("{\"categories\":[{\"name\":\"hello\",\"src\":\"https://a/1\"},{\"name\":\"hello\",\"src\":\"https://a/2\"},{\"name\":\"\",\"src\":\"https://a/3\"},{\"name\":\"bad\",\"src\":\"http://a\"},7,{\"name\":\"lol\",\"src\":\"https://a/4\"}],\"gifs\":[{\"id\":\"q\"},{\"id\":\"g\",\"gif_src\":\"https://a/g\",\"width\":0}]}"));
  GifHome h = gifs_home();
  GOOD(h.count == 2 && !strcmp(h.kinds[1].name, "lol") && h.trending && h.trending->w == 1 && !strcmp(h.trending->title, "g"));
  char words[8];
  for (int i = 0; i < 40; i++) snprintf(words, sizeof words, "w%d", i), found(words, AZA_STR("[{\"id\":\"1\",\"title\":\"One\",\"gif_src\":\"https://a/1\",\"width\":220,\"height\":110},{\"id\":\"1\",\"gif_src\":\"https://a/1\"},{},null]"));
  GifsFound f = gifs_found();
  GOOD(f.count == 1 && !strcmp(f.what, "w39") && f.all[0].w == 220 && answer_to("w38") && !answer_to("w3"));
  gifs_want("w38", true);                                     // one that was answered before is there at once
  GOOD(!strcmp(gifs_found().what, "w38"));
  found("w40", AZA_STR("not JSON"));
  GOOD(gifs_found().count == 0 && !strcmp(gifs_found().what, "w40"));
  gifs_want(NULL, false);
  GOOD(!gifs_found().what);
}
int main(int argc, char **argv) {
  finding(), packs(), gif_answers();
  if (argc > 1) {                                             // the service itself, once: tests/emoji_test.sh net
    locks = 0;
    home = (typeof(home)){};
    gifs_want_home(), gifs_want("cat", false);
    for (int i = 0; i < 100 && !(home.came && shown); i++) usleep(100000);
    GOOD(gifs_home().count > 8 && gifs_home().trending && gifs_found().count > 16 && !gifs_found().problem);
    printf("%d tiles, %d cats\n", gifs_home().count, gifs_found().count);
  }
  printf("%d right, %d wrong\n", right, wrong);
  return wrong != 0;
}
#endif
