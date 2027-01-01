// What is worked out while one writes, without a picture: whom an @ finds, which emoji stand as pictures, what a hand on the microphone does, what is read while it
// is sent, and that a change of somebody's power leaves everybody else's alone. All that lies under it is made up here.
//   clang -std=gnu23 -DTEST_WRITE … (tests/write_test.sh)
#ifdef TEST_WRITE
#include "names.h"                                            // the engine's own, some of which are stood in for here
#include "../ui/write.c"
#undef N
#include "../ui/member.c"

static int bad;
#define IS(x) ((x) ? (void)0 : (void)(bad++, printf("line %d: %s\n", __LINE__, #x)))

// ---- what lies under it
Theme theme;
float text_scale = 1;
static struct { Draft d; char text[1024]; const char *emotes[8][2], *mentions[8][2]; Attachment *files[32]; char last[1100]; int sent, typing; } desk;
static struct { VoiceMade v; int ended, kept; } tape;
static char last_method[64], last_json[4096], last_path[512], said_[256], field[1024];
static Answered last_done;
static void *last_of;
static You me = {.id = "@me:x.org"};
static Chat chat = {.id = "!r:x.org", .name = "Room", .members = 4};
static Item *items[8];
static int item_count;

Talk *talk_open(const char *room, TalkKind kind, const char *root) { return (Talk *)&desk; }
void talk_close(Talk *t) {}
Draft *draft(const char *room, const char *root) { return &desk.d; }
const char *draft_text(const Draft *d) { return d->edit ? d->correction : desk.text; }
void draft_set(Draft *d, const char *t, int from, int to) { snprintf(desk.text, sizeof desk.text, "%s", t), d->from = from, d->to = to; }
void draft_reply(Draft *d, const Item *i) { d->reply = i, d->edit = NULL; }
void draft_edit(Draft *d, const Item *i) { d->edit = i; }
void draft_attach(Draft *d, Attachment *a) { d->files = desk.files, d->files[d->file_count++] = a; }
void draft_detach(Draft *d, int i) { memmove(d->files + i, d->files + i + 1, (size_t)(--d->file_count - i) * sizeof *d->files); }
void draft_emote(Draft *d, const char *code, const char *url) { d->emotes = desk.emotes, desk.emotes[d->emote_count][0] = strdup(code), desk.emotes[d->emote_count++][1] = strdup(url); }
void draft_mention(Draft *d, const char *name, const char *user) { d->mentions = desk.mentions, desk.mentions[d->mention_count][0] = strdup(name), desk.mentions[d->mention_count++][1] = strdup(user); }
bool draft_can_send(const Draft *d) { return d->reading <= 0 && (*desk.text || d->file_count); }
void draft_send(Draft *d, Talk *t) { snprintf(desk.last, sizeof desk.last, "%s %d", desk.text, d->file_count), desk.sent++, *desk.text = 0, d->file_count = 0; }
void draft_send_sticker(Draft *d, Talk *t, const char *u, const char *b, int w, int h, const char *k, int64_t n) {}
void draft_send_gif(Draft *d, Talk *t, const char *u, const char *n, int w, int h) {}
const char *talk_room(const Talk *t) { return chat.id; }
const char *talk_root(const Talk *t) { return NULL; }
void talk_typing(Talk *t, bool on) { desk.typing = on; }
const Item *const *talk_items(const Talk *t, int *n) { return *n = item_count, (const Item *const *)items; }
const Chat *room(const char *id) { return &chat; }
const You *you(void) { return &me; }
const char *say(const char *f, ...) {
  static char all[8][512];
  static int at;
  va_list a;
  va_start(a, f), vsnprintf(all[at = (at + 1) & 7], 512, f, a), va_end(a);
  return all[at];
}
void say_problem(const char *what) { snprintf(said_, sizeof said_, "%s", what); }
const char *short_name(const char *user) { return say("%.*s", (int)strcspn(user + 1, ":"), user + 1); }
void members(const char *room, void (*got)(void *, const char *, const Member *, int), void *of) {
  static const Member all_[] = {{"@me:x.org", "Me", NULL, "join", 100}, {"@mira:x.org", "Mira", NULL, "join", 0}, {"@tm:x.org", "Tobi Mills", NULL, "join", 0}, {"@mo:x.org", NULL, NULL, "join", 0},
                                {"@emil:x.org", "Emil", NULL, "join", 50}, {"@gone:x.org", "Mina", NULL, "leave", 0}, {"@ä:x.org", "ÄNNE", NULL, "join", 0}};
  got(of, NULL, all_, COUNTED(all_));
}
static void asked_(const char *m, const char *path, const char *json, Answered done, void *of) {
  snprintf(last_method, sizeof last_method, "%s", m), snprintf(last_path, sizeof last_path, "%s", path), snprintf(last_json, sizeof last_json, "%s", json ? json : "");
  last_done = done, last_of = of;
}
#undef json_of
char *json_of(const char *shape, ...) { return strdup("{}"); }
void ask(const char *m, const char *json, Answered done, void *of) {
  if (strcmp(m, "roomState")) return asked_(m, "", json, done, of);
  AzaArena a = {};
  done(of, NULL, aza_json_read(&a, AZA_STR("[{\"content\":{\"users\":{\"@me:x.org\":60},\"notifications\":{\"room\":50}}}]"), NULL));
  aza_arena_free(&a);
}
void ask_server(const char *verb, const char *path, const char *json, Answered done, void *of) { asked_(verb, path, json, done, of); }
int emote_packs(const char *room, const EmotePack **out) {
  static const Emote e[] = {{.code = "blobcat", .url = "mxc://x/cat", .emoji = true}, {.code = "catsticker", .url = "mxc://x/s", .sticker = true}};
  static const EmotePack p = {"user", "Yours", e, 2};
  return *out = &p, 1;
}
const char *emote_named(const char *room, const char *code, int n) { return n == 7 && !strncmp(code, "blobcat", 7) ? "mxc://x/cat" : NULL; }
int emoji_find(const char *words, const char **out, int most) { return out[0] = "🐈", 1; }
VoiceMade voice_made(void) { return tape.v; }
void voice_record(void) { tape.v = (VoiceMade){.on = true}; }
void voice_record_end(bool keep, void (*made)(void *, Attachment *), void *of) {
  tape.v.on = false, tape.ended++, tape.kept += keep;
  if (made) made(of, keep ? aza_alloc(sizeof(Attachment)) : NULL);
}
VoiceNow voice_now(void) { return (VoiceNow){}; }
static struct { void (*done)(void *, Attachment *); void *of; } reads_[8];
static int read_n, freed;
void attach_file(const char *path, const char *name, bool movable, void (*done)(void *, Attachment *), void *of) { reads_[read_n++] = (typeof(*reads_)){done, of}; }
void attach_free(Attachment *a) { freed += a != NULL, free(a); }
void host_take_recent(const char *id, void (*got)(void *, const char *, const char *), void *of) { got(of, "/tmp/x.heic", "IMG_1.heic"); }
void host_recent_photos(int most, void (*got)(void *, const char *const *, int), void *of) {}
void az_editor_text(const char *id, const char *text, int from, int to) { snprintf(field, sizeof field, "%s", text); }
void az_editor_focus(const char *id, bool on) {}
bool az_editor_has(const char *id) { return true; }
Crowd *crowd_hold(const char *room) { static Crowd c; return &c; }
void crowd_drop(Crowd *c) {}
void crowd_count(Crowd *c) {}
Somebody *crowd_find(const Crowd *c, const char *user) {
  static Somebody s = {.id = "@mira:x.org", .name = "Mira", .power = 0};
  return &s;
}
char *state_path(const char *room, const char *type) { return strdup(type); }

Color az_menu_accent;
Color az_menu_ground, az_menu_group;
float bar_tall = 44, mirror_wide = 402;
Color kit_ground;
bool text_right;
Stands kit_stands(float edge, float safe_foot) { return (Stands){MARGIN, 8}; }
void editors_begin(void) {}
void photo_begin(void) {}
void stage_begin(void) {}
void az_copy_text(char *to, size_t room, const char *s) { snprintf(to, room, "%s", s); }
void az_wake(void) {}
void az_felt(AzFelt what) {}
void az_say(const char *a, const char *b, void (*c)(void)) {}
void az_scroll_reset(AzScroll *s) {}
void az_scroll_forget(const void *from, size_t bytes) {}
void az_rich_drop(AzRich *r) {}
void az_sheet_close(void) {}
void (*az_editor_changed)(const char *, const char *, int, int);
bool (*az_editor_key)(const char *, int, bool, bool);
bool (*az_editor_paste)(const char *, const char *, const void *, size_t);

// ---- held against it
static Writing *w;
static void types(const char *text) { changed(ID, text, (int)strlen(text), (int)strlen(text)); }
static const char *found_n(int i) { return i < w->found_count ? w->found[i].text : ""; }

static void names(void) {
  types("hello @mi");
  IS(w->finds && w->found_count == 3);
  IS(!strcmp(found_n(0), "Mira"));                            // its name begins with it
  IS(!strcmp(found_n(1), "Tobi Mills"));                      // then a word of it
  IS(!strcmp(found_n(2), "Emil"));                            // then anywhere. Who left isn't there, nor are you
  complete(w, 0);
  IS(!strcmp(desk.text, "hello @Mira ") && !strcmp(field, desk.text));
  IS(desk.d.mention_count == 1 && !strcmp(desk.d.mentions[0][0], "@Mira") && !strcmp(desk.d.mentions[0][1], "@mira:x.org"));
  IS(!w->finds);
  types("mail@mi");
  IS(!w->finds);                                              // an address isn't a mention
  types("@ä");
  IS(w->finds && !strcmp(found_n(0), "ÄNNE"));                // as small letters, in every writing
  Item late = {.kind = ITEM_MESSAGE, .m = {.who = "@emil:x.org"}}, early = {.kind = ITEM_MESSAGE, .m = {.who = "@tm:x.org"}};
  items[0] = &early, items[1] = &late, item_count = 2;
  types("@");
  IS(!strcmp(found_n(0), "Emil") && !strcmp(found_n(1), "Tobi Mills"));   // who spoke last comes first
  IS(!strcmp(found_n(w->found_count - 1), "room"));           // with a power of 100, by the levels 50 is enough
  complete(w, w->found_count - 1);
  IS(!strcmp(desk.text, "@room ") && desk.d.room_mention);
  types("@mi");
  IS(key(ID, 27, false, false) && !w->finds);
  types("@mir");
  IS(!w->finds);                                              // put away, it stays away for that word
  types("@mir @mi");
  IS(w->finds);
  IS(key(ID, 'd', false, false) && w->chosen == 1);
  IS(key(ID, '\r', false, false) && !strcmp(desk.text, "@mir @Tobi Mills "));
  item_count = 0;
}
static void signs(void) {
  types(":c");
  IS(!w->finds);
  types("so :cat");
  IS(w->finds && w->signs_only && !strcmp(found_n(0), "blobcat") && !strcmp(found_n(1), "🐈") && w->found_count == 2);   // a sticker isn't among them
  complete(w, 0);
  IS(!strcmp(desk.text, "so :blobcat: "));
  types("`:cat");
  IS(!w->finds);
  AzEditPicture *p;
  IS(pictures_in(w, &desk.d, "a :blobcat: b:blobcat:", &p) == 2 && p[0].from == 2 && p[0].to == 11 && p[1].from == 13);
  IS(pictures_in(w, &desk.d, "at 10:30:blobcat: `:blobcat:` :nobody:", &p) == 1 && p[0].from == 8);   // one's end may be the next one's beginning; in code a name is a name
  IS(pictures_in(w, &desk.d, "::: : :a b:", &p) == 0);
}
static void hand(AzPhase phase, float x, float y) { mic_hand(&(AzHand){.phase = phase, .x0 = 380, .y0 = 800, .x = 380 + x, .y = 800 + y, .on = {.what = SEND, .n = (int)(w - all) * EACH}}); }
static void microphone(void) {
  types(""), w->away = 0;
  int sent = desk.sent;
  hand(AZ_TOUCH, 0, 0), IS(tape.v.on && mic.how == IN_HAND);
  mic.since -= 1000, hand(AZ_UP, 0, 0);
  IS(!tape.v.on && tape.kept == 1 && desk.sent == sent + 1);  // let go of, it is sent
  hand(AZ_TOUCH, 0, 0), hand(AZ_UP, 0, 0);
  IS(tape.v.on && mic.how == LOCKED);                         // a tap: it goes on by itself
  mic_ends(true, false);
  IS(tape.kept == 2 && desk.sent == sent + 1 && desk.d.file_count == 1);   // to be heard first
  draft_detach(&desk.d, 0);
  hand(AZ_TOUCH, 0, 0), hand(AZ_MOVE, -60, 0), IS(tape.v.on), hand(AZ_MOVE, -100, 0);
  IS(!tape.v.on && tape.kept == 2);                           // to the left: gone
  hand(AZ_MOVE, 0, 0), hand(AZ_UP, 0, 0), IS(desk.sent == sent + 1 && mic.how == NOT);
  hand(AZ_TOUCH, 0, 0), hand(AZ_MOVE, 0, -70), hand(AZ_UP, 0, -70);
  IS(tape.v.on && mic.how == LOCKED), mic_ends(false, false);
  hand(AZ_TOUCH, 0, 0), hand(AZ_GONE, 0, 0), IS(tape.v.on && mic.how == LOCKED), mic_ends(false, false);   // the system took the finger
}
static void photos(void) {
  desk.d.file_count = 0;
  touch_recent(w, "one"), touch_recent(w, "two");
  IS(desk.d.reading == 2 && read_n == 2);
  Attachment *a = aza_alloc(sizeof *a);
  strcpy(a->id, "A");
  touch_recent(w, "two");                                     // not that one after all, while it is still read
  reads_[1].done(reads_[1].of, aza_alloc(sizeof(Attachment)));
  IS(freed == 1 && desk.d.file_count == 0 && desk.d.reading == 1);
  reads_[0].done(reads_[0].of, a);
  IS(desk.d.file_count == 1 && desk.d.reading == 0 && !strcmp(taken(w, "one")->file, "A"));
  touch_recent(w, "one");
  IS(desk.d.file_count == 0 && !taken(w, "one"));
  Comes *c = comes(w);
  read_n = 0, reads(c, "/tmp/y.mov", "y.mov");
  account++;                                                  // signed out meanwhile
  int had = desk.d.reading;
  reads_[0].done(reads_[0].of, aza_alloc(sizeof(Attachment)));
  IS(desk.d.file_count == 0 && desk.d.reading == had && freed == 2);
  desk.d.reading = 0;
  *said_ = 0, reads(comes(w), NULL, "clip.mov"), IS(!strcmp(said_, "Couldn’t read that video"));
  reads(comes(w), NULL, "notes.pdf"), IS(!strcmp(said_, "Couldn’t read notes.pdf"));
}
static void early(void) {                                      // sent before its photo was read
  types("look"), read_n = 0, desk.d.file_count = 0;
  reads(comes(w), "/tmp/z.heic", "z.heic");
  int sent = desk.sent;
  send(w);
  IS(desk.sent == sent && !*desk.text);                       // the field is free at once
  types("and then");
  send(w);
  IS(desk.sent == sent && !strcmp(desk.text, "and then"));    // the next one waits behind it
  reads_[0].done(reads_[0].of, aza_alloc(sizeof(Attachment)));
  IS(desk.sent == sent + 1 && !strcmp(desk.last, "look 1") && !strcmp(desk.text, "and then"));
  reads(comes(w), "/tmp/z.heic", "z.heic"), send(w), reads_[1].done(reads_[1].of, NULL);   // it can't be read: the words go all the same
  IS(desk.sent == sent + 2 && !strcmp(desk.last, "and then 0"));
}
static void power(void) {
  Asks *a = AZA_NEW(Asks);
  strcpy(a->room, "!r:x.org"), strcpy(a->user, "@mira:x.org");
  a->level = 50;
  set_power(a);
  IS(!strcmp(last_method, "GET"));
  AzaArena arena = {};
  got_levels(a, NULL, aza_json_read(&arena, AZA_STR("{\"ban\":50,\"users\":{\"@me:x.org\":100,\"@mira:x.org\":0,\"@tm:x.org\":25},\"events\":{\"m.room.name\":75},\"users_default\":0}"), NULL));
  const AzaJson *put = aza_json_read(&arena, aza_str(last_json), NULL);
  IS(!strcmp(last_method, "PUT") && put);
  IS(aza_json_int(aza_json_get(aza_json_get(put, "users"), "@mira:x.org"), -1) == 50 && aza_json_int(aza_json_get(aza_json_get(put, "users"), "@tm:x.org"), -1) == 25 && aza_json_get(put, "users")->count == 3);
  IS(aza_json_int(aza_json_get(aza_json_get(put, "events"), "m.room.name"), 0) == 75 && aza_json_int(aza_json_get(put, "ban"), 0) == 50);
  IS(crowd_find(NULL, "")->power == 50);                      // it shows at once
  last_done(last_of, "You don’t have permission to do that here", NULL);
  IS(crowd_find(NULL, "")->power == 0 && !strncmp(said_, "You don’t", 9));   // and is taken back
  aza_arena_free(&arena);
}
int main(void) {
  FILE *f = fopen(getenv("FONT"), "rb");
  static char font[8 << 20];
  az_init(font, fread(font, 1, sizeof font, f)), fclose(f);
  az_begin(402, 874, 3, 1);
  w = writing(&desk.d, NULL), has_field = w, w->shown = strdup("");
  names(), signs(), microphone(), photos(), early(), power();
  char out[64];
  TextStyle t = {.size = 13, .weight = 500};
  in_the_middle(out, sizeof out, "A very long name of a file that goes on and on.pdf", t, 120);
  IS(strstr(out, "…") && !strcmp(out + strlen(out) - 4, ".pdf") && az_text_width(out, t) <= 121);
  in_the_middle(out, sizeof out, "short.pdf", t, 120), IS(!strcmp(out, "short.pdf"));
  clear(w);
  printf(bad ? "%d wrong\n" : "all right\n", bad);
  return bad > 0;
}
#endif
