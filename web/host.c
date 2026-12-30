// What the phone's own parts do (host/*.m, core/*.m), done by the page. What Chrome has no way to do answers that there is none.
#include "chat.h"
#include "color.h"
#include "engine.h"
#include "host.h"
#include "make.h"
#include "media.h"
#include "photo.h"
#include "voice.h"
#include "yours.h"
#include <errno.h>

JS_CALL(open) void js_open(const char *url);
JS_CALL(copy) void js_copy(const char *text);
JS_CALL(share) void js_share(const char *what);
JS_CALL(badge) void js_badge(int n);
JS_CALL(light) void js_light(int which);
JS_CALL(kept) int js_kept(const char *name, char *to, int size);   // how long it is, or -1
JS_CALL(keep) void js_keep(const char *name, const char *value);   // NULL: gone
JS_CALL(pick) void js_pick(int most, int photos, int turn);
JS_CALL(device) void js_device(char *to, int size);

void (*host_shared)(const HostShared *);
void (*host_opened)(const char *, const char *);
const char *(*host_on_screen)(void);

void host_open(const char *url) { js_open(url); }
void host_web_page(const char *url) { js_open(url); }
void host_copy(const char *text) { js_copy(text); }
void host_copy_secret(const char *text) { js_copy(text); }
void host_copy_picture(const char *source) {}
void host_share(const char *what) { js_share(what); }
void host_save(const char *source, bool video, const char *name) {}
void host_look(const char *source, const char *name, const char *mime) {}
void host_badge(int n) { js_badge(n); }
void host_ask_to_notify(void (*token)(const char *)) {}
int host_may_notify(void) { return -1; }
void host_open_settings(void) {}
void host_icon(const char *name) {}
const char *host_icon_now(void) { return NULL; }
void host_light(int which) { js_light(which); }
void host_suggest(const char *room, const char *name, const char *face, bool dm) {}
void host_forget(const char *room) {}
void host_recent_photos(int most, void (*got)(void *, const char *const *, int), void *of) { got(of, NULL, 0); }
void host_take_recent(const char *id, void (*got)(void *, const char *, const char *), void *of) { got(of, NULL, NULL); }
void host_camera(void (*got)(void *, const char *, const char *), void *of) { got(of, NULL, NULL); }
void host_scan(void (*got)(void *, const void *, size_t), void *of) { got(of, NULL, 0); }
void host_web_sign_in(const char *url, const char *scheme, void (*got)(void *, const char *, const char *), void *of) { got(of, NULL, "Not here yet"); }
void host_pick_color(const char *now, void (*got)(void *, const char *, bool), void *of) {}
void host_ask_photos(void (*may)(void *, bool), void *of) { may(of, false); }
void host_clear(const char *room) {}
void host_clock(bool shown) {}
bool host_push_sandbox(void) { return false; }
void host_routes(bool look) {}
bool host_route(void) { return false; }
void host_route_button(float x, float y, float size, float wide, void (*opens)(void)) {}
void host_route_ask(void) {}
void host_when_unlocked(void (*f)(void)) { f(); }
const char *host_folder(void) { return "/chat"; }
const char *host_device_name(void) {
  static char name[128];
  if (!*name) js_device(name, sizeof name);
  return name;
}
void host_hold_awake(void) {}
void host_let_sleep(void) {}
double host_time_left(void) { return 1e9; }

// ---- files one chooses: the page puts them into its file system and says so, one by one
static struct { void (*file)(void *, const char *, const char *, bool); void (*picture)(void *, const char *); void *of; } picks[16];
static int picked;
static int pick(int most, bool photos) { js_pick(most, photos, picked); return picked++ & 15; }
void host_pick_photos(int most, void (*each)(void *, const char *, const char *, bool), void *of) { picks[pick(most, true)] = (typeof(*picks)){.file = each, .of = of}; }
void host_pick_files(void (*each)(void *, const char *, const char *, bool), void *of) { picks[pick(32, false)] = (typeof(*picks)){.file = each, .of = of}; }
void host_pick_picture(void (*got)(void *, const char *), void *of) { picks[pick(1, true)] = (typeof(*picks)){.picture = got, .of = of}; }
__attribute__((export_name("web_picked"))) void web_picked(int turn, const char *path, const char *name, int last) {
  auto p = picks + (turn & 15);
  if (p->picture) p->picture(p->of, path);
  else if (p->file) p->file(p->of, path, name, last);
}

// ---- what is kept: a letter for what it is, and then the value
static char *kept(const char *name, char kind) {              // from malloc, or NULL
  char some[256], *s = some;
  int n = js_kept(name, some, sizeof some);
  if (n >= (int)sizeof some) s = malloc((size_t)n + 1), js_kept(name, s, n + 1);
  char *out = n > 0 && *s == kind ? strdup(s + 1) : NULL;
  if (s != some) free(s);
  return out;
}
static void keeps(const char *name, char kind, const char *value) {
  if (!value) return js_keep(name, NULL);
  char *s = malloc(strlen(value) + 2);
  *s = kind, strcpy(s + 1, value);
  js_keep(name, s);
  free(s);
}
bool keep_bool(const char *name, bool otherwise) {
  char *s = kept(name, 'b');
  bool is = s ? *s == '1' : otherwise;
  free(s);
  return is;
}
void keep_set_bool(const char *name, bool on) { keeps(name, 'b', on ? "1" : "0"); }
static struct { char *name, *text; } said[64];                // given out until it is set again
const char *keep_text(const char *name) {
  int i = 0;
  while (i < 63 && said[i].name && strcmp(said[i].name, name)) i++;
  if (!said[i].name) said[i].name = strdup(name), said[i].text = kept(name, 't');
  return said[i].text;
}
void keep_set_text(const char *name, const char *text) {
  keep_text(name);
  int i = 0;
  while (i < 63 && strcmp(said[i].name, name)) i++;
  char *now = text ? strdup(text) : NULL;
  keeps(name, 't', now);
  free(said[i].text);
  said[i].text = now;
}
const AzaJson *keep_json(AzaArena *arena, const char *name) {
  char *s = kept(name, 'j');
  const AzaJson *j = s ? aza_json_read(arena, aza_put_str(arena, aza_str(s)), NULL) : NULL;
  free(s);
  return j;
}
void keep_set_json(const char *name, const char *json) { keeps(name, 'j', json); }
Keychain keychain_get(const char *name, char **json) { return (*json = kept(name, 'k')) ? KEYCHAIN_OK : KEYCHAIN_NONE; }
Keychain keychain_set(const char *name, const char *json) { return keeps(name, 'k', json), KEYCHAIN_OK; }
Keychain keychain_delete(const char *name) { return js_keep(name, NULL), KEYCHAIN_OK; }

Prefs prefs = {.swipe_to_reply = true, .double_tap = true, .swipe_back = true, .haptics = true, .deleted = true, .updates = true, .previews = true};
#define EACH(f) f(swipe_to_reply, "swipeToReply") f(double_tap, "doubleTapToReact") f(swipe_back, "swipeBackAnywhere") f(haptics, "haptics") f(deleted, "showDeleted") f(updates, "showUpdates") f(previews, "linkPreviews") f(previews_encrypted, "linkPreviewsEncrypted")
void prefs_load(void) {
#define LOADS(is, name) prefs.is = keep_bool(name, prefs.is);
  EACH(LOADS)
  const char *way = keep_text("replyWay");
  prefs.reply_rightwards = way && !strcmp(way, "right");
}
void prefs_save(void) {
#define SAVES(is, name) keep_set_bool(name, prefs.is);
  EACH(SAVES)
  keep_set_text("replyWay", prefs.reply_rightwards ? "right" : "left");
}

// ---- pictures: found by the engine, read by Chrome
static void dropped(void *b) { chat_bytes_drop(b); }
static void fetched(void *of, const char *problem, ChatBytes *b, const char *kind) {
  if (problem || !b) return az_photo_none(of, false);
  az_photo_bytes(of, chat_bytes_at(b), chat_bytes_length(b), dropped, b);
}
static const char *past(const char *key, const char *kind) { size_t n = strlen(kind); return strncmp(key, kind, n) ? NULL : key + n; }
static void find(const char *key, int pixels, AzWanted *w) {
  const char *still = past(key, "still:"), *source = past(key, "media:"), *whole = past(key, "whole:"), *face = past(key, "face:"), *emote = past(key, "emote:");
  if (still) {
    ChatEngine *e = engine_hold();
    ChatBytes *b = e ? chat_preview(e, still) : NULL;
    engine_let_go(e);
    return b ? az_photo_bytes(w, chat_bytes_at(b), chat_bytes_length(b), dropped, b) : az_photo_none(w, false);
  }
  const char *of = source ? source : whole ? whole : face ? face : emote;
  if (!of || ((face || emote) && strncmp(of, "mxc://", 6))) return az_photo_none(w, true);
  ask_media(of, whole || pixels > 1024 ? 0 : pixels > 640 ? 1024 : pixels > 320 ? 640 : pixels > 128 ? 320 : 128, emote != NULL, false, fetched, w);
}
void media_start(void) { az_photo_find = find; }
void media_again(const char *key) { az_photo_again(key); }
const char *file_folder(void) { return "/tmp/"; }
void file_gone(const char *path) { unlink(path); }
bool file_place(const char *under, const char *name, const char *mime, char out[static 1024]) { static int n; return snprintf(out, 1024, "/tmp/%s-%d-%s", under, ++n, name ? name : "file"), true; }
const char *mime_of_name(const char *name) { return "application/octet-stream"; }
struct MediaFile { int none; };
void media_file(const char *source, const char *name, const char *mime, bool again, MediaGot done, void *of) { done(of, "Not here yet", NULL); }
const char *media_file_path(const MediaFile *f) { return ""; }
const char *media_file_mime(const MediaFile *f) { return ""; }
MediaFile *media_file_hold(MediaFile *f) { return f; }
void media_file_drop(MediaFile *f) {}
MediaFile *media_film(const char *source, const char *name, const char *mime, bool again) { return NULL; }
const char *media_film_key(const MediaFile *f) { return ""; }
MediaComing media_film_coming(const MediaFile *f) { return (MediaComing){.problem = "Not here yet"}; }
void media_gif(const char *address, void (*done)(void *, const char *, const MediaBytes *), void *of) { done(of, "Not here yet", NULL); }
const void *media_bytes_at(const MediaBytes *b) { return NULL; }
size_t media_bytes_length(const MediaBytes *b) { return 0; }
const MediaBytes *media_bytes_hold(const MediaBytes *b) { return b; }
void media_bytes_drop(const MediaBytes *b) {}
Mapped mapped(const char *path) {
  FILE *f = fopen(path, "rb");
  if (!f) return (Mapped){};
  fseek(f, 0, SEEK_END);
  long n = ftell(f);
  rewind(f);
  void *at = malloc(n > 0 ? (size_t)n : 1);
  size_t got = fread(at, 1, (size_t)n, f);
  fclose(f);
  return (Mapped){at, got};
}
void unmapped(Mapped m) { free((void *)m.at); }
bool picture_make(const char *path, int side, MadeAs as, double quality, const char *to, int *w, int *h) { return false; }

AzFilm *az_film(const char *path, bool loops, bool quiet) { return NULL; }
void az_film_free(AzFilm *f) {}
void az_film_play(AzFilm *f, bool on) {}
void az_film_seek(AzFilm *f, double s, bool exact) {}
void az_film_quiet(AzFilm *f, bool on) {}
void az_film_speed(AzFilm *f, float by) {}
int az_film_tracks(const AzFilm *f, AzTracks of, char names[][48], int most, int *on) { return 0; }
void az_film_track(AzFilm *f, AzTracks of, int i) {}
bool az_film_words(const AzFilm *f, char *out, size_t room) { return false; }
AzFilmNow az_film_now(const AzFilm *f) { return (AzFilmNow){.failed = true}; }
bool az_film_draw(AzFilm *f, Rect r, const AzPhoto *how) { return false; }

// ---- voices and attachments: still to come
VoiceNow voice_now(void) { return (VoiceNow){}; }
void voice_play(const char *source, const char *room, const char *event) {}
void voice_pause(void) {}
void voice_seek(const char *source, double part) {}
void voice_speed(float by) {}
void voice_record(void) {}
void voice_record_end(bool keep, void (*made)(void *, Attachment *), void *of) { if (made) made(of, NULL); }
double voice_left(const char *source) { return 0; }
VoiceMade voice_made(void) { return (VoiceMade){}; }
void attach_file(const char *path, const char *name, bool movable, void (*done)(void *, Attachment *), void *of) { done(of, NULL); }
void attach_bytes(const void *b, size_t n, const char *mime, void (*done)(void *, Attachment *), void *of) { done(of, NULL); }
Attachment *attach_voice(const char *path, int64_t lasts, const uint8_t *wave, int count) { return NULL; }
void attach_free(Attachment *a) {}
bool attach_give(const char *id, const char *to) { return false; }
void attach_make_small(Attachment *a) {}
double attach_made(const char *id) { return -1; }
int attach_all(const Attachment *a, const Fact **out) { return 0; }
const char *attach_place(Attachment *a) { return NULL; }
void attach_send(Attachment *a, const char *room, const char *root, const char *reply, const char *caption, const char *const (*emotes)[2], int n, bool bridged, int64_t limit, void (*gone)(void *, const char *), void *of) { gone(of, "Not here yet"); }


// ---- the network by itself, for GIFs: still to come. Everything else goes through the engine
#include "http.h"
AzaHttp *aza_http_new(const char *agent) { return (AzaHttp *)1; }
bool aza_http(AzaHttp *h, const AzaAsk *ask, AzaAnswer *answer, AzaError *error) { return false; }
void aza_answer_free(AzaAnswer *answer) {}
void aza_add_pair(AzaBuf *b, const char *name, AzaStr value) { aza_add_format(b, "%s=%.*s", name, AZA_ARG(value)); }
