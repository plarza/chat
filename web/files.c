// Files, pictures, films, voices and the network, done by the page (files.ts). What C has of a file is a path; the bytes stay with the page, which hands them on without a copy.
#include "chat.h"
#include "engine.h"
#include "host.h"
#include "http.h"
#include "make.h"
#include "media.h"
#include "photo.h"
#include "photo_host.h"
#include "stage.h"
#include "talk.h"
#include "voice.h"
#include "yours.h"
void ui_drops(bool on);                                       // ui.c
#include <stdarg.h>

extern void (*host_shared)(const HostShared *);

JS_CALL(pick) void js_pick(int most, int photos, int turn);
JS_CALL(save) void js_save(const char *source, const char *name, int how);   // 0: to the downloads, 1: a picture to the clipboard, 2: opened
JS_CALL(sign_in) void js_sign_in(const char *url, int turn);
JS_CALL(notify_ask) void js_notify_ask(void);
JS_CALL(notify_may) int js_notify_may(void);

// ---- what goes and comes back under a number
typedef struct { void (*f)(void); void *of; } Turn;
static Turn turns[256];
static int turn_n = 1;
static int turn(void *f, void *of) {
  while (turns[turn_n &= 255].f || !turn_n) turn_n++;
  return turns[turn_n] = (Turn){(void (*)(void))f, of}, turn_n++;
}
static Turn turn_of(int n) { Turn t = turns[n & 255]; return turns[n & 255] = (Turn){}, t; }

// ==== asked of whoever sits there ==================================================================

void host_save(const char *source, bool video, const char *name) { js_save(source, name, 0); }
void host_copy_picture(const char *source) { js_save(source, NULL, 1), az_say("Copied", NULL, NULL); }
void host_look(const char *source, const char *name, const char *mime) { js_save(source, name, 0); }
void host_ask_to_notify(void (*token)(const char *)) { js_notify_ask(); }
int host_may_notify(void) { return js_notify_may(); }
__attribute__((export_name("web_opened"))) void web_opened(const char *room) { if (host_opened) host_opened(room, NULL), az_wake(); }
__attribute__((export_name("web_on_screen"))) const char *web_on_screen(void) { return host_on_screen ? host_on_screen() : NULL; }

__attribute__((export_name("web_say"))) void web_say(const char *what) { az_say_wrong(what), az_wake(); }

static struct { void (*got)(void *, const char *, const char *); void *of; } signing;
void host_web_sign_in(const char *url, const char *scheme, void (*got)(void *, const char *, const char *), void *of) { signing.got = got, signing.of = of, js_sign_in(url, 0); }
__attribute__((export_name("web_signed_in"))) void web_signed_in(const char *callback, const char *problem) {
  auto s = signing;
  signing.got = NULL;
  if (s.got) s.got(s.of, callback, problem), az_wake();
}

typedef enum { ONE_FILE, ONE_PICTURE } PickKind;
static struct { void (*file)(void *, const char *, const char *, bool); void (*picture)(void *, const char *); void *of; } picks;
void host_pick_photos(int most, void (*each)(void *, const char *, const char *, bool), void *of) { picks = (typeof(picks)){each, NULL, of}, js_pick(most, 1, 0); }
void host_pick_files(void (*each)(void *, const char *, const char *, bool), void *of) { picks = (typeof(picks)){each, NULL, of}, js_pick(32, 0, 0); }
void host_pick_picture(void (*got)(void *, const char *), void *of) { picks = (typeof(picks)){NULL, got, of}, js_pick(1, 1, 1); }
__attribute__((export_name("web_picked"))) void web_picked(const char *path, const char *name, int last) {
  auto p = picks;
  if (last) picks = (typeof(picks)){};
  if (p.picture) p.picture(p.of, path);
  else if (p.file) p.file(p.of, path, name, last);
  az_wake();
}
// Dropped on the window, or pasted: they go with what is written in the chat that is open.
__attribute__((export_name("web_dropped"))) int web_dropped(const char *path) {
  const char *room = host_on_screen ? host_on_screen() : NULL;
  if (!room || !host_shared) return false;
  host_shared(&(HostShared){.room = room, .files = &path, .file_count = 1});
  return true;
}

__attribute__((export_name("web_drag"))) void web_drag(bool on) { ui_drops(on), az_wake(); }

// ==== pictures =====================================================================================

JS_CALL(find) void js_find(const char *key, const char *what, AzWanted *w);   // what the page has itself: answers with web_found
static void dropped(void *b) { chat_bytes_drop(b); }
__attribute__((export_name("web_found"))) void web_found(AzWanted *w, uint8_t *bytes, int length) { bytes ? az_photo_bytes(w, bytes, (size_t)length, free, bytes) : az_photo_none(w, false); }

typedef struct { AzWanted *w; char *source; bool small; } Want;
static void fetched(void *of, const char *problem, ChatBytes *b, const char *kind) {
  Want *q = of;
  int status = problem ? ask_status() : 0;
  if (b) az_photo_bytes(q->w, chat_bytes_at(b), chat_bytes_length(b), dropped, chat_bytes_hold(b));
  else if (q->small && (status == 400 || status == 404 || status == 415 || status == 501) && !az_photo_unwanted(q->w)) return q->small = false, ask_media(q->source, 0, false, false, fetched, q);   // the server can't make it small
  else az_photo_none(q->w, status >= 400 && status < 500 && status != 401 && status != 408 && status != 429);
  free(q->source), free(q);
}
static const char *past(const char *key, const char *kind) { size_t n = strlen(kind); return strncmp(key, kind, n) ? NULL : key + n; }
static void finds(const char *key, int pixels, AzWanted *w) {
  const char *still = past(key, "still:"), *source = past(key, "media:"), *whole = past(key, "whole:"), *face = past(key, "face:"), *emote = past(key, "emote:"), *own = past(key, "attach:"), *of;
  if ((of = own ? own : source && past(source, "attach:") ? past(source, "attach:") : whole ? past(whole, "attach:") : still ? past(still, "attach:") : NULL)) return js_find("attach", of, w);
  if ((of = past(key, "file:"))) return js_find("file", of, w);
  if ((of = past(key, "gif:")) || (source && !strncmp(source, "https://", 8) && (of = source)) || (whole && !strncmp(whole, "https://", 8) && (of = whole))) return js_find("web", of, w);
  if (past(key, "map")) return az_photo_none(w, true);
  if (still) {
    ChatEngine *e = engine_hold();
    ChatBytes *b = e ? chat_preview(e, still) : NULL;
    engine_let_go(e);
    return b ? az_photo_bytes(w, chat_bytes_at(b), chat_bytes_length(b), dropped, b) : az_photo_none(w, false);
  }
  of = source ? source : whole ? whole : face ? face : emote;
  if (!of || ((face || emote) && strncmp(of, "mxc://", 6))) return az_photo_none(w, true);
  int side = whole || pixels > 1024 ? 0 : pixels > 640 ? 1024 : pixels > 320 ? 640 : pixels > 128 ? 320 : 128;
  Want *q = malloc(sizeof *q);
  *q = (Want){w, strdup(of), side > 0};
  if (*of == '{' && (strstr(of, "\"file\"") || strstr(of, "\"local\""))) q->small = false;   // encrypted, or still here: only the whole of it is there
  ask_media(of, q->small ? (uint32_t)side : 0, emote != NULL, false, fetched, q);
}
static AzaPool *finder;
typedef struct { char *key; int pixels; AzWanted *w; } Finds;
static void finds_it(void *of) { Finds *f = of; finds(f->key, f->pixels, f->w), free(f->key), free(f); }
static void find(const char *key, int pixels, AzWanted *w) {  // a frame asks, and some of it has to wait for the store
  Finds *f = malloc(sizeof *f);
  *f = (Finds){strdup(key), pixels, w};
  aza_run(finder, finds_it, f);
}
void media_start(void) { finder = aza_pool_new("pictures", 16), az_photo_find = find; }
void media_again(const char *key) { az_photo_again(key); }
bool picture_make(const char *path, int side, MadeAs as, double quality, const char *to, int *w, int *h) { return false; }

// ---- files by their paths
const char *file_folder(void) { return "/tmp/"; }
JS_CALL(file_gone) void js_file_gone(const char *path);
void file_gone(const char *path) { js_file_gone(path); }
bool file_place(const char *under, const char *name, const char *mime, char out[static 1024]) { static int n; return snprintf(out, 1024, "/tmp/%s-%d/%s", under, ++n, name ? name : "file"), true; }
JS_CALL(mime) void js_mime(const char *name, char *to, int size);
const char *mime_of_name(const char *name) {
  static char is[8][64];
  static int n;
  char *to = is[n++ & 7];
  return js_mime(name, to, sizeof *is), to;
}

// ---- a message's whole file
struct MediaFile { int holds; char *source, *path, *mime, *key; bool whole; char *problem; };
JS_CALL(media) void js_media(const char *source, const char *name, const char *mime, int turn);   // answers with web_media
typedef struct { MediaFile *f; MediaGot done; void *of; } Got;
static MediaFile *file_new(const char *source, const char *mime) {
  static int n;
  MediaFile *f = calloc(1, sizeof *f);
  *f = (MediaFile){.holds = 1, .source = strdup(source), .mime = strdup(mime ? mime : "")};
  f->key = strdup(say("film:%d", ++n));
  return f;
}
MediaFile *media_file_hold(MediaFile *f) { return f->holds++, f; }
void media_file_drop(MediaFile *f) {
  if (!f || --f->holds) return;
  if (f->path) js_file_gone(f->path);
  free(f->source), free(f->path), free(f->mime), free(f->key), free(f->problem), free(f);
}
__attribute__((export_name("web_media"))) void web_media(int n, const char *path, const char *problem) {
  Got *g = turn_of(n).of;
  if (!g) return;
  MediaFile *f = g->f;
  if (path) f->path = strdup(path), f->whole = true;
  else f->problem = strdup(problem ? problem : "That didn’t work");
  if (g->done) path ? g->done(g->of, NULL, media_file_hold(f)) : g->done(g->of, f->problem, NULL);
  media_file_drop(f), free(g), az_wake();
}
static void brings(MediaFile *f, const char *name, MediaGot done, void *of) {
  Got *g = malloc(sizeof *g);
  *g = (Got){media_file_hold(f), done, of};
  js_media(f->source, name ? name : "", f->mime, turn(NULL + 1, g));
}
void media_file(const char *source, const char *name, const char *mime, bool again, MediaGot done, void *of) {
  MediaFile *f = file_new(source, mime);
  brings(f, name, done, of), media_file_drop(f);
}
const char *media_file_path(const MediaFile *f) { return f->path ? f->path : ""; }
const char *media_file_mime(const MediaFile *f) { return f->mime; }
JS_CALL(film_of) void js_film_of(const char *key, const char *source, const char *mime);   // that film is played as it comes, by this key
MediaFile *media_film(const char *source, const char *name, const char *mime, bool again) {
  MediaFile *f = file_new(source, mime);
  js_film_of(f->key, source, mime ? mime : "video/mp4");
  return brings(f, name, NULL, NULL), f;
}
const char *media_film_key(const MediaFile *f) { return f->key; }
MediaComing media_film_coming(const MediaFile *f) { return (MediaComing){.whole = f->whole, .problem = f->problem}; }

struct MediaBytes { int holds; uint8_t *at; size_t length; };
typedef struct { char *address; void (*done)(void *, const char *, const MediaBytes *); void *of; } Gif;
static void gif_fetch(void *of) {
  Gif *g = of;
  AzaAnswer a = {};
  AzaError e = {};
  if (!aza_http_good((AzaHttp *)1, &(AzaAsk){.url = g->address}, &a, &e)) g->done(g->of, "Couldn’t get the GIF", NULL);
  else {
    MediaBytes *b = malloc(sizeof *b);
    *b = (MediaBytes){1, (uint8_t *)a.body.at, a.body.length};
    a.body = (AzaBuf){};
    g->done(g->of, NULL, b), media_bytes_drop(b);
  }
  aza_answer_free(&a), free(g->address), free(g);
}
void media_gif(const char *address, void (*done)(void *, const char *, const MediaBytes *), void *of) {
  Gif *g = malloc(sizeof *g);
  *g = (Gif){strdup(address), done, of};
  aza_run(finder, gif_fetch, g);
}
const void *media_bytes_at(const MediaBytes *b) { return b->at; }
size_t media_bytes_length(const MediaBytes *b) { return b->length; }
const MediaBytes *media_bytes_hold(const MediaBytes *b) { return ((MediaBytes *)b)->holds++, b; }
void media_bytes_drop(const MediaBytes *b_) {
  MediaBytes *b = (MediaBytes *)b_;
  if (b && !--b->holds) free(b->at), free(b);
}
Mapped mapped(const char *path) {
  FILE *f = fopen(path, "rb");
  if (!f) return (Mapped){};
  fseek(f, 0, SEEK_END);
  long n = ftell(f);
  rewind(f);
  void *at = malloc(n > 0 ? (size_t)n : 1);
  size_t got = fread(at, 1, (size_t)n, f);
  return fclose(f), (Mapped){at, got};
}
void unmapped(Mapped m) { free((void *)m.at); }

// ==== films: the page plays them, and puts each picture where it is drawn ==========================

struct AzFilm { int n, slot; double seen; };
typedef struct { double at, length; int32_t playing, ready, waiting, failed, ended, w, h; } FilmNow;
int web_photo_slot(void);
void web_photo_let_go(int slot);
JS_CALL(film_new) int js_film_new(const char *path, bool loops, bool quiet);
JS_CALL(film_do) void js_film_do(int n, int what, double to);  // 0 gone, 1 play or stop, 2 seek, 3 quiet, 4 speed
JS_CALL(film_now) void js_film_now(int n, FilmNow *out);
JS_CALL(film_frame) int js_film_frame(int n, int slot);        // its picture as it is now, into that texture; 0: none yet
AzFilm *az_film(const char *path, bool loops, bool quiet) {
  AzFilm *f = malloc(sizeof *f);
  return *f = (AzFilm){.n = js_film_new(path, loops, quiet)}, f;
}
void az_film_free(AzFilm *f) { if (f) js_film_do(f->n, 0, 0), web_photo_let_go(f->slot), free(f); }
void az_film_play(AzFilm *f, bool on) { js_film_do(f->n, 1, on); }
void az_film_seek(AzFilm *f, double s, bool exact) { js_film_do(f->n, 2, s); }
void az_film_quiet(AzFilm *f, bool on) { js_film_do(f->n, 3, on); }
void az_film_speed(AzFilm *f, float by) { js_film_do(f->n, 4, by); }
int az_film_tracks(const AzFilm *f, AzTracks of, char names[][48], int most, int *on) { return 0; }
void az_film_track(AzFilm *f, AzTracks of, int i) {}
bool az_film_words(const AzFilm *f, char *out, size_t room) { return false; }
AzFilmNow az_film_now(const AzFilm *f) {
  FilmNow n = {};
  js_film_now(f->n, &n);
  return (AzFilmNow){n.at, n.length, n.playing, n.ready, n.waiting, n.failed, n.ended, (float)n.w, (float)n.h, false};
}
bool az_film_draw(AzFilm *f, Rect r, const AzPhoto *how) {
  static const AzPhoto plain = {.alpha = 1};
  if (!how) how = &plain;
  if (f && !f->slot) f->slot = web_photo_slot();
  if (!f || !js_film_frame(f->n, f->slot)) return photo_stand(r, how, how->alpha);
  AzFilmNow n = az_film_now(f);
  if (n.playing) az_wake_in(1 / 60.f);
  Vec4 uv;
  Rect to = photo_place(r, how, n.w, n.h, 0, &uv);
  draw_photo(to, how->round, how->turn, 0, uv, (uint32_t)f->slot, true, how->alpha, how->gray, NULL);
  return true;
}

// ==== what goes with a message =====================================================================

typedef struct Own { Attachment a; AzaArena arena; Fact *all; int all_count; bool small_asked; struct Own *next; } Own;
static Own *own;
typedef struct { void (*done)(void *, Attachment *); void *of; } Reads;
JS_CALL(attach) void js_attach(const char *path, const char *name, int turn);   // answers with web_attached, once it knows what it is
JS_CALL(voice) void js_voice(const char *id, const char *path);   // that file is what goes under this id
JS_CALL(attach_do) void js_attach_do(const char *id, int what);   // 0: it is gone, 1: made small, to say how large it is then
JS_CALL(attach_send) void js_attach_send(const char *id, const char *json, int how, double limit, int turn);   // how: 1 as it is, 2 without what it says about itself, 4 to a bridge
static Own *known(const char *id) {
  Own *o = own;
  while (o && strcmp(o->a.id, id)) o = o->next;
  return o;
}
static Own *own_of(const AzaJson *j) {
  Own *o = calloc(1, sizeof *o);
  Attachment *a = &o->a;
  AzaArena *m = &o->arena;
#define TEXT(name) aza_put_text(m, aza_json_str(aza_json_get(j, name)))
#define INT(name, otherwise) aza_json_int(aza_json_get(j, name), otherwise)
  snprintf(a->id, sizeof a->id, "%s", TEXT("id"));
  a->kind = (AttachKind)INT("kind", ATTACH_FILE), a->name = TEXT("name"), a->mime = TEXT("mime"), a->path = TEXT("path"), a->bytes = INT("bytes", 0);
  a->w = (int)INT("w", 0), a->h = (int)INT("h", 0), a->lasts = INT("lasts", -1), a->preview = aza_put_format(m, "attach:%s", a->id).at;
  a->small_name = aza_json_get(j, "small") ? TEXT("small") : NULL, a->small_w = (int)INT("smallW", 0), a->small_h = (int)INT("smallH", 0);
  a->original = aza_json_true(aza_json_get(j, "moves")), a->can_strip = aza_json_true(aza_json_get(j, "strips"));
  const AzaJson *lat = aza_json_get(j, "lat"), *facts = aza_json_get(j, "facts"), *all = aza_json_get(j, "all");
  if (lat && !aza_json_is_null(lat)) a->placed = true, a->lat = aza_json_number(lat, 0), a->lon = aza_json_number(aza_json_get(j, "lon"), 0);
  AZA_EACH(f, facts) if (a->fact_count < 24) a->facts[a->fact_count++] = (Fact){aza_put_text(m, aza_json_str(aza_json_at(f, 0))), aza_put_text(m, aza_json_str(aza_json_at(f, 1)))};
  o->all = AZA_PUTS(m, Fact, aza_json_is(all, AZA_LISTED) ? all->count + 1 : 1);
  AZA_EACH(f, all) o->all[o->all_count++] = (Fact){aza_put_text(m, aza_json_str(aza_json_at(f, 0))), aza_put_text(m, aza_json_str(aza_json_at(f, 1)))};
  o->next = own;
  return own = o;
}
__attribute__((export_name("web_attached"))) void web_attached(int n, const char *json) {   // NULL: it can't be read
  Reads *r = turn_of(n).of;
  AzaArena arena = {};
  Own *o = json ? own_of(aza_json_read(&arena, aza_str(json), NULL)) : NULL;
  if (r) r->done(r->of, o ? &o->a : NULL), free(r);
  aza_arena_free(&arena), az_wake();
}
void attach_file(const char *path, const char *name, bool movable, void (*done)(void *, Attachment *), void *of) {
  Reads *r = malloc(sizeof *r);
  *r = (Reads){done, of};
  js_attach(path, name && *name ? name : "file", turn(NULL + 1, r));
}
JS_CALL(file_put) void js_file_put(const char *path, const void *bytes, uint32_t length, const char *mime);
void attach_bytes(const void *bytes, size_t length, const char *mime, void (*done)(void *, Attachment *), void *of) {
  char path[1024];
  const char *slash = mime ? strchr(mime, '/') : NULL, *ext = slash ? slash + 1 : "bin";
  file_place("bytes", say("%s.%.8s", mime && !strncmp(mime, "image/", 6) ? "photo" : mime && !strncmp(mime, "video/", 6) ? "video" : "file", !strcmp(ext, "jpeg") ? "jpg" : ext), mime, path);
  js_file_put(path, bytes, (uint32_t)length, mime);
  attach_file(path, strrchr(path, '/') + 1, true, done, of);
}
Attachment *attach_voice(const char *path, int64_t lasts, const uint8_t *wave, int n) {
  uint8_t r[8];
  aza_random(r, sizeof r);
  Own *o = calloc(1, sizeof *o);
  Attachment *a = &o->a;
  snprintf(a->id, sizeof a->id, "voice-%02x%02x%02x%02x%02x%02x%02x%02x", r[0], r[1], r[2], r[3], r[4], r[5], r[6], r[7]);
  a->kind = ATTACH_VOICE, a->name = "Voice message.ogg", a->mime = "audio/ogg", a->path = aza_put_text(&o->arena, aza_str(path)), a->lasts = lasts;
  a->wave = memcpy(aza_put(&o->arena, (size_t)n + 1), wave, (size_t)n), a->wave_count = n, a->preview = aza_put_format(&o->arena, "attach:%s", a->id).at;
  js_voice(a->id, path);
  return o->next = own, own = o, a;
}
void attach_free(Attachment *a) {
  for (Own **at = &own; a && *at; at = &(*at)->next) {
    if (&(*at)->a != a) continue;
    Own *o = *at;
    *at = o->next;
    return js_attach_do(a->id, 0), aza_arena_free(&o->arena), free(o);
  }
}
bool attach_give(const char *id, const char *to) { return false; }
void attach_find(const char *id, int pixels, AzWanted *w) { js_find("attach", id, w); }
void attach_make_small(Attachment *a) {
  Own *o = (Own *)a;
  if (a->kind != ATTACH_IMAGE || !a->small_name || o->small_asked) return;
  o->small_asked = true, js_attach_do(a->id, 1);
}
__attribute__((export_name("web_attach_small"))) void web_attach_small(const char *id, int w, int h, int bytes) {
  Own *o = known(id);
  if (o) o->a.small_w = w, o->a.small_h = h, o->a.small_bytes = bytes, az_wake();
}
int attach_all(const Attachment *a, const Fact **out) { return *out = ((const Own *)a)->all, ((const Own *)a)->all_count; }
const char *attach_place(Attachment *a) { return NULL; }

static struct { char id[40]; double at; } making[32];
__attribute__((export_name("web_attach_at"))) void web_attach_at(const char *id, double at) {   // below 0: it is through
  int k = -1;
  for (int i = 0; i < 32; i++) if (!strcmp(making[i].id, id)) k = i;
  for (int i = 0; i < 32 && k < 0; i++) if (!*making[i].id) k = i;
  if (k < 0) return;
  if (at < 0) *making[k].id = 0;
  else snprintf(making[k].id, sizeof making[k].id, "%s", id), making[k].at = at;
  az_wake();
}
double attach_made(const char *id) {
  for (int i = 0; id && i < 32; i++) if (*making[i].id && !strcmp(making[i].id, id)) return making[i].at;
  return -1;
}
typedef struct { char id[40]; void (*gone)(void *, const char *); void *of; } Sends;
void attach_send(Attachment *a, const char *room, const char *root, const char *reply, const char *caption, const char *const (*emotes)[2], int emote_count, bool bridged, int64_t limit, void (*gone)(void *, const char *), void *of) {
  Sends *s = malloc(sizeof *s);
  *s = (Sends){.gone = gone, .of = of};
  memcpy(s->id, a->id, sizeof s->id);
  char *json = attach_says(a, room, root, reply, caption, emotes, emote_count);
  busy(1), web_attach_at(a->id, 0);
  js_attach_send(a->id, json, a->original | a->strip << 1 | bridged << 2, (double)limit, turn(NULL + 1, s));
  free(json);
}
__attribute__((export_name("web_attach_unwanted"))) int web_attach_unwanted(const char *id) { Own *o = known(id); return o && o->a.unwanted; }
__attribute__((export_name("web_attach_sent"))) void web_attach_sent(int n, const char *problem) {
  Sends *s = turn_of(n).of;
  if (!s) return;
  web_attach_at(s->id, -1), busy(-1);
  if (s->gone) s->gone(s->of, problem);
  free(s), az_wake();
}

// ==== voices =======================================================================================

JS_CALL(sound_load) void js_sound_load(const char *path, int turn);   // answers with web_sound: how long it lasts
JS_CALL(sound) void js_sound(bool on, double at, float speed, int turn);
JS_CALL(mic) void js_mic(int how);                            // 1: listens, 2: is through and keeps it, 0: throws it away
static double clock_now(void) { return aza_ticks_ms() / 1e3; }
static struct { char *source, *room, *event; MediaFile *file; bool playing, ready; double from, since, length; float speed; int turn; } v = {.speed = 1};
static struct { uint64_t of; double part; } left[64];
static int left_at;
static double at_now(void) { return fmin(fmax(v.from + (v.playing && v.ready ? (clock_now() - v.since) * v.speed : 0), 0), v.length); }
VoiceNow voice_now(void) { return (VoiceNow){v.source, v.playing, v.ready, at_now(), v.length, v.speed}; }
static double *left_of(const char *source, bool make) {
  uint64_t k = aza_hash(aza_str(source)) | 1;
  for (int i = 0; i < 64; i++) if (left[i].of == k) return &left[i].part;
  if (!make) return NULL;
  int i = left_at++ & 63;
  return left[i].of = k, &left[i].part;
}
double voice_left(const char *source) {
  if (v.source && source && !strcmp(v.source, source) && v.ready) return v.length > 0 ? at_now() / v.length : 0;
  double *p = source ? left_of(source, false) : NULL;
  return p ? *p : 0;
}
static void plays(void) {
  v.from = v.ready && at_now() >= v.length - .05 ? 0 : at_now();
  v.playing = true, v.since = clock_now();
  if (v.ready) js_sound(true, v.from, v.speed, ++v.turn);
}
void voice_pause(void) {
  if (!v.source) return;
  v.from = at_now(), v.playing = false;
  if (v.ready) js_sound(false, 0, 1, ++v.turn);
  az_wake();
}
static void leaves(void) {
  if (!v.source) return;
  if (v.ready && v.length > 0) *left_of(v.source, true) = at_now() >= v.length - .05 ? 0 : at_now() / v.length;
  media_file_drop(v.file), free(v.source), free(v.room), free(v.event);
  v = (typeof(v)){.speed = v.speed, .turn = v.turn + 1};
}
static void came(void *of, const char *problem, MediaFile *file) {
  if ((int)(intptr_t)of != v.turn || !v.source) return media_file_drop(file);
  if (problem) return leaves(), say_problem("Couldn’t download the voice message");
  v.file = file, js_sound_load(media_file_path(file), v.turn);
}
__attribute__((export_name("web_sound"))) void web_sound(int turn, double lasts) {   // it can be played; or 0: it can't
  if (turn != v.turn || !v.source) return;
  if (lasts <= 0) return leaves(), say_problem("This voice message can’t be played");
  double *part = left_of(v.source, false);
  v.length = lasts, v.ready = true, v.from = part ? *part * lasts : 0, v.since = clock_now();
  if (v.playing) plays();
  az_wake();
}
void voice_play(const char *source, const char *room, const char *event) {
  static bool once;
  if (!once) once = true, v.speed = keep_text("voiceSpeed") ? clampf(strtof(keep_text("voiceSpeed"), NULL), .5f, 3) : 1;
  if (voice_made().on) return;
  if (v.source && !strcmp(v.source, source)) return v.playing ? (void)0 : plays(), az_wake();
  char *s = strdup(source), *r = room ? strdup(room) : NULL, *e = event ? strdup(event) : NULL;
  leaves(), js_sound(false, 0, 1, v.turn);
  v.source = s, v.room = r, v.event = e, v.playing = true;
  const char *own_ = past(source, "attach:");
  Own *o = own_ ? known(own_) : NULL;
  if (o) js_sound_load(o->a.path, v.turn);
  else media_file(source, "voice.ogg", "audio/ogg", false, came, (void *)(intptr_t)v.turn);
  az_wake();
}
void voice_seek(const char *source, double part) {
  part = fmin(fmax(part, 0), 1);
  if (v.source && !strcmp(v.source, source) && v.ready) {
    v.from = part * v.length, v.since = clock_now();
    if (v.playing) js_sound(true, v.from, v.speed, ++v.turn);
  } else *left_of(source, true) = part;
  az_wake();
}
void voice_speed(float by) {
  v.from = at_now(), v.since = clock_now(), v.speed = by;
  keep_set_text("voiceSpeed", say("%g", by));
  if (v.playing && v.ready) plays();
  az_wake();
}
static void next(void *of) {                                  // the next one of that chat goes on, from what is on this device
  auto was = *(struct { char *room, *event; } *)of;
  free(of);
  az_lock();
  Talk *t = talk_open(was.room, TALK_ROOM, NULL);
  int64_t page;
  uint64_t key;
  char *source = NULL, *event = NULL;
  if (talk_find(t, was.event, 0, &page, &key)) {
    int n = talk_pages(t), i = 0;
    bool past_ = false;
    while (i < n && talk_page(t, i) != page) i++;
    for (int most = 8; i < n && most-- && !source; i++) {
      int count = 0;
      const Line *const *lines = talk_lines(t, talk_page(t, i), &count);
      for (int k = 0; k < count && !source; k++) {
        const Item *it = lines[k]->kind == LINE_MESSAGE ? lines[k]->item : NULL;
        if (!it || !it->m.event) continue;
        if (!past_) past_ = !strcmp(it->m.event, was.event);
        else if (it->m.said == SAID_VOICE && it->m.media.source) source = strdup(it->m.media.source), event = strdup(it->m.event);
      }
    }
  }
  talk_close(t);
  if (source && !v.source) *left_of(source, true) = 0, voice_play(source, was.room, event);
  az_unlock();
  free(source), free(event), free(was.room), free(was.event);
}
__attribute__((export_name("web_sound_ended"))) void web_sound_ended(int turn) {
  if (turn != v.turn || !v.source || !v.playing) return;
  struct { char *room, *event; } *n = NULL;
  if (v.room && v.event) n = malloc(sizeof *n), n->room = strdup(v.room), n->event = strdup(v.event);
  v.from = 0, v.playing = false;
  char *source = strdup(v.source);
  leaves(), *left_of(source, true) = 0, free(source);
  if (n) aza_run(finder, next, n);
  az_wake();
}

static struct { bool on, refused; double lasts; float loud; uint8_t *wave; int count, room; void (*made)(void *, Attachment *); void *of; } m;
VoiceMade voice_made(void) { return (VoiceMade){m.on, m.refused, m.lasts, m.loud, m.wave, m.count}; }
void voice_record(void) {
  voice_pause();
  m.on = true, m.refused = false, m.lasts = 0, m.loud = 0, m.count = 0;
  js_mic(1);
}
__attribute__((export_name("web_heard"))) void web_heard(double loud) {   // sixteen times a second; below 0: it may not listen
  if (loud < 0) m.on = false, m.refused = true;
  else if (m.on) {
    if (m.count == m.room) m.wave = realloc(m.wave, (size_t)(m.room = m.room ? m.room * 2 : 256));
    m.wave[m.count++] = (uint8_t)round(loud * 255), m.loud = (float)loud, m.lasts += 1 / 16.;
  }
  az_wake();
}
void voice_record_end(bool keep, void (*made)(void *, Attachment *), void *of) {
  bool was = m.on;
  m.on = false, m.loud = 0;
  if (!was || !keep) { js_mic(0); if (made) made(of, NULL); return; }
  m.made = made, m.of = of, js_mic(2);
}
__attribute__((export_name("web_mic"))) void web_mic(const char *path, double lasts, int bytes) {   // it is written; NULL: it couldn't be
  Attachment *a = NULL;
  if (path) {
    enum { WAVE = 128 };
    uint8_t wave[WAVE];
    int n = m.count < WAVE ? m.count : WAVE;
    for (int i = 0; i < n; i++) {
      wave[i] = 0;
      for (int k = i * m.count / n; k < (i + 1) * m.count / n; k++) if (m.wave[k] > wave[i]) wave[i] = m.wave[k];
    }
    a = attach_voice(path, (int64_t)(lasts * 1000), wave, n);
    a->bytes = bytes;
  }
  if (m.made) m.made(m.of, a);
  m.made = NULL, az_wake();
}

// ==== the network by itself, for GIFs. On a thread: it waits =======================================

uint8_t *web_http(const char *url, uint32_t *length, int *status);   // system.c
AzaHttp *aza_http_new(const char *agent) { return (AzaHttp *)1; }
bool aza_http(AzaHttp *h, const AzaAsk *ask, AzaAnswer *answer, AzaError *error) {
  uint32_t length = 0;
  int status = 0;
  uint8_t *at = web_http(ask->url, &length, &status);
  *answer = (AzaAnswer){.status = status, .length = length};
  if (at) aza_add(&answer->body, aza_bytes((const char *)at, length)), free(at);
  return status > 0;
}
bool aza_http_good(AzaHttp *h, const AzaAsk *ask, AzaAnswer *answer, AzaError *error) { return aza_http(h, ask, answer, error) && answer->status >= 200 && answer->status < 300; }
void aza_answer_free(AzaAnswer *a) { aza_free(&a->body), aza_arena_free(&a->arena), *a = (AzaAnswer){}; }
void aza_add_pair(AzaBuf *b, const char *name, AzaStr value) {
  if (b->length) aza_add_byte(b, '&');
  aza_add_url(b, aza_str(name)), aza_add_byte(b, '='), aza_add_url(b, value);
}
