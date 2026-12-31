// What goes with a message: read as it is picked, made ready as it is sent. Each has a folder of its own in the temporary one, which goes with it; what is made of it
// is a file there too, and handed to the engine mapped.
#import <CoreLocation/CoreLocation.h>
#import <Foundation/Foundation.h>
#import <ImageIO/ImageIO.h>
#import <MapKit/MapKit.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#define Rect AzRect
#include "engine.h"
#include "../../.deps/protocol/c/film/flow.h"
#include "make.h"
#include "media.h"
#undef Rect
#include <copyfile.h>
#include <pthread.h>
#include <stdatomic.h>
#include <sys/stat.h>
#include <unistd.h>
asm(".linker_option \"-framework\", \"MapKit\"");
asm(".linker_option \"-framework\", \"CoreLocation\"");

typedef struct Own {
  Attachment a;                                               // first: what others hold is this
  atomic_int holds;
  AzaArena arena;                                             // only added to with the lock, once others know of it
  char path[1024], still[1024], small[1024];                  // still: a video's first picture. small: as it goes made small, once it was
  int still_w, still_h;
  bool compatible, small_done, small_asked, place_asked;
  Says says;
  const char *place;
  pthread_mutex_t making;                                     // whoever makes the small one; the other waits for it
  struct Own *next;
} Own;
static Own *all;                                              // with the lock

static Own *hold(Own *o) { return atomic_fetch_add(&o->holds, 1), o; }
static void drop(Own *o) {
  if (atomic_fetch_sub(&o->holds, 1) != 1) return;
  file_gone(o->path);
  pthread_mutex_destroy(&o->making);
  aza_arena_free(&o->arena);
  free(o);
}
static Own *own_new(void) {
  Own *o = AZA_NEW(Own);
  o->holds = 1;
  pthread_mutex_init(&o->making, NULL);
  uint8_t r[16];
  aza_random(r, sizeof r);
  r[6] = (r[6] & 15) | 64, r[8] = (r[8] & 63) | 128;
  snprintf(o->a.id, sizeof o->a.id, "%02X%02X%02X%02X-%02X%02X-%02X%02X-%02X%02X-%02X%02X%02X%02X%02X%02X", r[0], r[1], r[2], r[3], r[4], r[5], r[6], r[7], r[8], r[9], r[10], r[11], r[12], r[13], r[14], r[15]);
  o->a.preview = aza_put_format(&o->arena, "attach:%s", o->a.id).at;
  o->a.lasts = -1;
  return o;
}
static void known(Own *o) { o->next = all, all = o; }         // with the lock
void attach_sweep(void) { aza_remove_tree([@(file_folder()) stringByAppendingPathComponent:@"attach"].fileSystemRepresentation); }

static const char *named(AzaArena *arena, const char *name, const char *ext) {
  const char *dot = strrchr(name, '.');
  return aza_put_format(arena, "%.*s.%s", (int)(dot && dot != name ? dot - name : (ptrdiff_t)strlen(name)), name, ext).at;
}
static void beside(const Own *o, const char *name, char out[static 1024]) {   // in its folder, under a name no file of his has
  snprintf(out, 1024, "%.*s/%s", (int)(strrchr(o->path, '/') - o->path), o->path, name);
}

// ---- reading

static dispatch_queue_t reads(void) {                         // one after the other, so that they come in the order they were picked in
  static dispatch_queue_t q;
  static dispatch_once_t once;
  dispatch_once(&once, ^{ q = dispatch_queue_create("attach.read", dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_USER_INITIATED, 0)); });
  return q;
}

// Its file is in its place by now.
static bool own_read(Own *o, const char *name) {
  Attachment *a = &o->a;
  struct stat s;
  if (stat(o->path, &s) || !S_ISREG(s.st_mode)) return false;
  a->path = o->path;
  a->bytes = s.st_size;
  a->name = aza_put_text(&o->arena, aza_str(name));
  a->mime = mime_of_name(name);
  UTType *type = [UTType typeWithFilenameExtension:@(name).pathExtension];
  Pictured p;
  // A file whose name says nothing is looked into. SVG and the like, which the system can't draw, go as files.
  if ((!type || type.dynamic || [type conformsToType:UTTypeImage]) && picture_read(o->path, &p)) {
    a->kind = ATTACH_IMAGE;
    a->mime = p.mime, a->w = p.w, a->h = p.h;
    o->says = picture_says(o->path, &o->arena);
    a->fact_count = MIN(o->says.count, (int)(sizeof a->facts / sizeof *a->facts));
    memcpy(a->facts, o->says.facts, a->fact_count * sizeof *a->facts);
    a->lat = o->says.lat, a->lon = o->says.lon, a->placed = o->says.placed;
    a->can_strip = picture_strip(o->path, NULL);
    a->original = p.moves;                                    // a GIF goes as it is, so that it keeps moving
    if (!p.moves) a->small_name = named(&o->arena, name, "avif"), picture_fits(p.w, p.h, PHOTO_SIDE, &a->small_w, &a->small_h);
    return true;
  }
  a->kind = ATTACH_FILE;
  if ([type conformsToType:UTTypeAudio]) a->kind = ATTACH_AUDIO, a->lasts = sound_lasts(o->path);
  else if ([type conformsToType:UTTypeMovie]) {
    a->kind = ATTACH_VIDEO;
    beside(o, ".still.jpg", o->still);
    Filmed f;
    film_read(o->path, name, &f, o->still, &o->still_w, &o->still_h);
    a->w = f.w, a->h = f.h, a->lasts = f.lasts;
    o->compatible = f.compatible;
    if (!f.compatible && f.w) a->small_name = named(&o->arena, name, "mp4");
  }
  return true;
}
static void reads_in(NSString *name, bool (^bring)(const char *to), void (*done)(void *, Attachment *), void *of) {
  dispatch_async(reads(), ^{
    @autoreleasepool {
      Own *o = own_new();
      if (!file_place("attach", name.UTF8String, NULL, o->path) || !bring(o->path) || !own_read(o, name.UTF8String)) drop(o), o = NULL;
      az_lock();
      if (o) known(o);
      done(of, o ? &o->a : NULL);
      az_unlock();
      az_wake();
    }
  });
}
void attach_file(const char *path, const char *name, bool movable, void (*done)(void *of, Attachment *a), void *of) {
  NSString *from = @(path ?: ""), *its = @(name && *name ? name : path ?: "");
  reads_in(its.lastPathComponent, ^bool(const char *to) {
    if (movable && !rename(from.fileSystemRepresentation, to)) return true;
    // On this disk a copy is only another name for the same bytes, however many there are.
    bool ok = !copyfile(from.fileSystemRepresentation, to, NULL, COPYFILE_CLONE);
    if (ok) chmod(to, 0600);
    if (ok && movable) unlink(from.fileSystemRepresentation);
    return ok;
  }, done, of);
}
void attach_bytes(const void *bytes, size_t length, const char *mime, void (*done)(void *of, Attachment *a), void *of) {
  NSData *d = [NSData dataWithBytes:bytes length:length];
  UTType *type = mime ? [UTType typeWithMIMEType:@(mime)] : nil;
  if (!type && length) {                                      // it says itself what it is
    CGImageSourceRef s = CGImageSourceCreateWithData((__bridge CFDataRef)d, NULL);
    if (s && CGImageSourceGetType(s)) type = [UTType typeWithIdentifier:(__bridge NSString *)CGImageSourceGetType(s)];
    if (s) CFRelease(s);
  }
  NSString *is = [type conformsToType:UTTypeImage] ? @"photo" : [type conformsToType:UTTypeMovie] ? @"video" : [type conformsToType:UTTypeAudio] ? @"audio" : @"file", *ext = type.preferredFilenameExtension;
  reads_in(ext ? [is stringByAppendingPathExtension:ext] : is, ^bool(const char *to) { return d.length && [d writeToFile:@(to) options:0 error:NULL]; }, done, of);
}
Attachment *attach_voice(const char *path, int64_t lasts, const uint8_t *wave, int count) {
  Own *o = own_new();
  const char *ext = strrchr(path, '.') ?: ".ogg";
  char name[64];
  snprintf(name, sizeof name, "Voice message%s", ext);
  struct stat s;
  if (!file_place("attach", name, NULL, o->path) || rename(path, o->path) || stat(o->path, &s)) return drop(o), NULL;
  o->a.kind = ATTACH_VOICE;
  o->a.path = o->path, o->a.bytes = s.st_size, o->a.lasts = lasts;
  o->a.name = aza_put_text(&o->arena, aza_str(name));
  o->a.mime = strcmp(ext, ".ogg") ? "audio/mp4" : "audio/ogg";
  o->a.wave = memcpy(aza_put(&o->arena, (size_t)count + 1), wave, (size_t)count), o->a.wave_count = count;
  known(o);
  return &o->a;
}
void attach_free(Attachment *a) {
  if (!a) return;
  for (Own **at = &all; *at; at = &(*at)->next)
    if (&(*at)->a == a) {
      Own *o = *at;
      *at = o->next;
      dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{ drop(o); });   // files go: not with the lock
      return;
    }
}

static void unmap(void *length_of) {
  Mapped *m = length_of;
  unmapped(*m), free(m);
}
static Own *held(const char *id) {                            // without the lock; or NULL
  az_lock();
  Own *o = all;
  while (o && strcmp(o->a.id, id)) o = o->next;
  if (o) hold(o);
  az_unlock();
  return o;
}
bool attach_give(const char *id, const char *to) {
  Own *o = held(id);
  bool ok = o && !copyfile(o->path, to, NULL, COPYFILE_CLONE);
  if (o) drop(o);
  return ok;
}
void attach_find(const char *id, int pixels, AzWanted *w) {
  (void)pixels;
  Own *o = held(id);
  if (!o) return az_photo_none(w, true);
  Mapped m = o->a.kind == ATTACH_IMAGE ? mapped(o->path) : o->still_w ? mapped(o->still) : (Mapped){};
  drop(o);
  if (!m.at) return az_photo_none(w, true);
  Mapped *kept = AZA_NEW(Mapped);
  *kept = m;
  az_photo_bytes(w, m.at, m.length, unmap, kept);
}

// ---- made small

// True: o->small is there. Any thread, without the lock.
static bool small_now(Own *o) {
  pthread_mutex_lock(&o->making);
  if (!o->small_done && o->a.kind == ATTACH_IMAGE && o->a.small_name) {
    char to[1024];
    int w, h;
    beside(o, ".small.avif", to);
    if (picture_make(o->path, PHOTO_SIDE, MADE_AVIF, AVIF_QUALITY, to, &w, &h)) {
      az_lock();
      strlcpy(o->small, to, sizeof o->small);
      o->a.small_w = w, o->a.small_h = h, o->a.small_bytes = aza_file_size(to);
      az_unlock();
      az_wake();
    }
    o->small_done = true;
  }
  bool ok = *o->small;
  pthread_mutex_unlock(&o->making);
  return ok;
}
void attach_make_small(Attachment *a) {
  Own *o = (Own *)a;
  if (a->kind != ATTACH_IMAGE || !a->small_name || o->small_asked) return;
  o->small_asked = true;
  hold(o);
  dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{ small_now(o), drop(o); });
}
int attach_all(const Attachment *a, const Fact **out) { return *out = ((const Own *)a)->says.all, ((const Own *)a)->says.all_count; }

const char *attach_place(Attachment *a) {
  Own *o = (Own *)a;
  if (o->place || o->place_asked || !a->placed) return o->place;
  o->place_asked = true;
  hold(o);
  CLLocation *at = [[CLLocation alloc] initWithLatitude:a->lat longitude:a->lon];
  dispatch_async(dispatch_get_main_queue(), ^{
    MKReverseGeocodingRequest *ask = [[MKReverseGeocodingRequest alloc] initWithLocation:at];
    if (!ask) return drop(o);
    [ask getMapItemsWithCompletionHandler:^(NSArray<MKMapItem *> *items, NSError *error) {
      (void)error;
      NSString *name = items.firstObject.addressRepresentations.cityWithContext ?: items.firstObject.name;
      az_lock();
      if (name.length) o->place = aza_put_text(&o->arena, aza_str(name.UTF8String));
      az_unlock();
      az_wake();
      drop(o);
    }];
  });
  return NULL;
}

// ---- sending

enum { MAKING = 32 };
static struct { char id[40]; double at; } making[MAKING];     // with the lock
static void made(const char *id, double at) {                 // below 0: it is through
  az_lock();
  int k = -1;
  for (int i = 0; i < MAKING; i++)
    if (!strcmp(making[i].id, id)) k = i;
  for (int i = 0; i < MAKING && k < 0; i++)
    if (!*making[i].id) k = i;
  if (k >= 0) {
    if (at < 0) *making[k].id = 0;
    else strlcpy(making[k].id, id, sizeof making[k].id), making[k].at = at;
  }
  az_unlock();
  az_wake();
}
double attach_made(const char *id) {
  for (int i = 0; id && i < MAKING; i++)
    if (*making[i].id && !strcmp(making[i].id, id)) return making[i].at;
  return -1;
}

typedef struct {
  Own *o;
  char *json;                                                 // what is known of it when it is asked for: everything about where it goes
  bool original, strip, bridged;
  int64_t limit;
  void (*gone)(void *of, const char *problem);
  void *of;
  int told;
} Send;
typedef struct { const char *path, *name, *mime; int w, h; char problem[256]; } Ready;

static bool goes_on(void *of, double part) {
  Send *s = of;
  int at = (int)(part * 64);
  if (at != s->told) s->told = at, made(s->o->a.id, part);
  return !s->o->a.unwanted;
}
static void ready(Send *s, Ready *r, char to[static 1024], AzaArena *arena) {
  Own *o = s->o;
  const Attachment *a = &o->a;
  *r = (Ready){.path = o->path, .name = a->name, .mime = a->mime, .w = a->w, .h = a->h};
  if (a->kind == ATTACH_IMAGE) {
    if (s->original || !a->small_name) {
      if (!s->strip) return;
      beside(o, ".bare", to);
      if (picture_strip(o->path, to)) r->path = to;
      else strlcpy(r->problem, "Couldn’t remove the photo’s metadata", sizeof r->problem);   // it never goes with it after all
      return;
    }
    // WhatsApp and the like, on the other side of a bridge, take nothing but JPEG.
    if (!s->bridged && small_now(o)) return *r = (Ready){.path = o->small, .name = a->small_name, .mime = "image/avif", .w = a->small_w, .h = a->small_h}, (void)0;
    beside(o, ".small.jpg", to);
    if (!picture_make(o->path, PHOTO_SIDE, MADE_JPEG, JPEG_QUALITY, to, &r->w, &r->h)) return strlcpy(r->problem, "Couldn’t read the photo", sizeof r->problem), (void)0;
    r->path = to, r->name = named(arena, a->name, "jpg"), r->mime = "image/jpeg";
    return;
  }
  // What all can play goes as it is, unless there is no room for it.
  if (a->kind != ATTACH_VIDEO || s->original || s->bridged || (o->compatible && a->bytes <= (s->limit > 0 ? s->limit : 100 << 20))) return;
  beside(o, ".film.mp4", to);
  char why[256];
  int w, h;
  if (!film_make(o->path, to, &w, &h, goes_on, s, why)) return aza_log("a film couldn't be made smaller: %s", why);
  int64_t n = aza_file_size(to);
  if (n <= 0 || n >= a->bytes) return (void)unlink(to);
  r->path = to, r->name = named(arena, a->name, "mp4"), r->mime = "video/mp4", r->w = w, r->h = h;
}

typedef struct { Mapped m; Own *o; } Given;
static void given_back(void *of) {
  Given *g = of;
  unmapped(g->m), drop(g->o), free(g);
}
static ChatGiven give(const char *path, Own *o) {
  Mapped m = mapped(path);
  if (!m.at) return (ChatGiven){};
  Given *g = AZA_NEW(Given);
  *g = (Given){m, hold(o)};
  return (ChatGiven){m.at, m.length, given_back, g};
}
static void send_ends(Send *s, const char *problem) {         // with the lock
  made(s->o->a.id, -1);
  busy(-1);
  if (s->gone) s->gone(s->of, problem);
  Own *o = s->o;
  dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{ drop(o); });
  free(s->json), free(s);
}
static void sent(void *of, const char *problem, const AzaJson *answer) { (void)answer, send_ends(of, problem); }

// What is said of the file, and the small picture beside it.
static void tells(Send *s, const Ready *r, AzaBuf *json, ChatGiven *small) {
  Own *o = s->o;
  const Attachment *a = &o->a;
  char still[1024], blur[128] = "";
  aza_add_text(json, s->json);
  json->length--;                                             // it goes in before the end
  AzaJsonOut out = {json, true};
  aza_json_key(&out, "filename"), aza_json_put_text(&out, r->name);
  aza_json_key(&out, "mimetype"), aza_json_put_text(&out, r->mime);
  if (r->w > 0 && r->h > 0) aza_json_key(&out, "width"), aza_json_put_int(&out, r->w), aza_json_key(&out, "height"), aza_json_put_int(&out, r->h);
  int w = 0, h = 0;
  if (a->kind == ATTACH_IMAGE) {
    // None for a photo that is hardly larger. The blur is made of it, where there is one.
    beside(o, ".thumb.jpg", still);
    if (MAX(a->w, a->h) > SMALL_SIDE && picture_make(o->path, SMALL_SIDE, MADE_JPEG, SMALL_QUALITY, still, &w, &h)) *small = give(still, o);
    picture_blur(small->at ? still : o->path, blur);
  } else if (o->still_w) w = o->still_w, h = o->still_h, *small = give(o->still, o), picture_blur(o->still, blur);
  if (*blur) aza_json_key(&out, "blurhash"), aza_json_put_text(&out, blur);
  if (small->at) {
    aza_json_key(&out, "thumbnail"), aza_json_open(&out);
    aza_json_key(&out, "mimetype"), aza_json_put_text(&out, "image/jpeg");
    aza_json_key(&out, "width"), aza_json_put_int(&out, w), aza_json_key(&out, "height"), aza_json_put_int(&out, h);
    aza_json_close(&out);
  }
  aza_json_close(&out);
}

// ---- a film that goes out while it's made

bool films_grow = false;

typedef struct { Own *o; struct FilmFlow *flow; dispatch_semaphore_t begun; bool begins; int64_t most; } Growing;
static void grow_begins(void *of, int w, int h) { (void)w, (void)h; Growing *g = of; g->begins = true, dispatch_semaphore_signal(g->begun); }
static bool grow_goes_on(void *of, double part) {             // until nobody waits for it: the message was taken back, or the server wouldn't have it
  Growing *g = of;
  (void)part;
  return !g->begins || (!film_flow_alone(g->flow) && (g->most <= 0 || (int64_t)film_flow_so_far(g->flow) <= g->most));
}
// Whether it went that way. False: nothing has gone, and it's made whole first, as ever.
static bool sends_growing(Send *s) {
  Own *o = s->o;
  const Attachment *a = &o->a;
  Growing *g = AZA_NEW(Growing);
  *g = (Growing){.o = hold(o), .flow = film_flow_new(), .begun = dispatch_semaphore_create(0), .most = s->limit};
  struct FilmFlow *flow = film_flow_hold(g->flow);            // the engine's
  dispatch_semaphore_t begun = g->begun;
  __block bool begins = false;
  dispatch_group_t made_ = dispatch_group_create();
  dispatch_group_async(made_, dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
    char why[256];
    if (!film_grow(g->o->path, g->flow, grow_begins, grow_goes_on, g, why)) aza_log("a film couldn't be made on its way: %s", why);
    begins = g->begins;
    dispatch_semaphore_signal(g->begun);
    film_flow_drop(g->flow), drop(g->o), free(g);
  });
  dispatch_semaphore_wait(begun, DISPATCH_TIME_FOREVER);
  if (dispatch_group_wait(made_, DISPATCH_TIME_NOW) == 0) { if (!begins) return film_flow_drop(flow), false; }   // over already: `g` is gone
  int w = a->w, h = a->h;
  double k = MIN(1, 1080. / MAX(1, MIN(w, h)));
  AzaArena arena = {};
  Ready r = {.path = o->path, .name = named(&arena, a->name, "mp4"), .mime = "video/mp4", .w = (int)round(w * k / 2) * 2, .h = (int)round(h * k / 2) * 2};
  AzaBuf json = {};
  ChatGiven small = {};
  tells(s, &r, &json, &small);
  az_lock();
  bool goes = !a->unwanted;
  if (goes) ask_send_file(json.at, (ChatGiven){.grows = flow}, small, sent, s);
  else send_ends(s, "");
  az_unlock();
  if (!goes) { film_flow_drop(flow); if (small.at) small.free(small.of); }
  aza_free(&json), aza_arena_free(&arena);
  return true;
}

static void sends(Send *s) {
  Own *o = s->o;
  const Attachment *a = &o->a;
  AzaArena arena = {};
  Ready r;
  char to[1024];
  made(a->id, 0);
  // What is small enough already goes as it is: an hour of nothing much, or a film somebody sent before.
  bool lean = o->compatible && a->lasts > 0 && a->bytes * 8000. / a->lasts < 1.5e6 * a->w * a->h / (1920 * 1080);
  if (films_grow && a->kind == ATTACH_VIDEO && !s->original && !s->bridged && !lean && sends_growing(s)) return;
  ready(s, &r, to, &arena);
  int64_t n = aza_file_size(r.path);
  if (!*r.problem && s->limit > 0 && n > s->limit)
    snprintf(r.problem, sizeof r.problem, "%s exceeds the server’s %s upload limit.", r.name, [NSByteCountFormatter stringFromByteCount:s->limit countStyle:NSByteCountFormatterCountStyleBinary].UTF8String);
  ChatGiven file = *r.problem ? (ChatGiven){} : give(r.path, o), small = {};
  if (!*r.problem && !file.at) strlcpy(r.problem, n ? "Couldn’t read the file" : "The file is empty", sizeof r.problem);
  AzaBuf json = {};
  if (file.at) tells(s, &r, &json, &small);
  az_lock();
  bool goes = file.at && !a->unwanted;                        // the last moment to look: from here on it is the engine's
  ChatGiven back = goes ? (ChatGiven){} : file, back_small = goes ? (ChatGiven){} : small;
  if (goes) ask_send_file(json.at, file, small, sent, s);
  else send_ends(s, a->unwanted ? "" : r.problem);
  az_unlock();
  if (back.at) back.free(back.of);
  if (back_small.at) back_small.free(back_small.of);
  aza_free(&json);
  aza_arena_free(&arena);
}

void attach_send(Attachment *a, const char *room, const char *root, const char *reply, const char *caption, const char *const (*emotes)[2], int emote_count, bool bridged, int64_t limit,
                 void (*gone)(void *of, const char *problem), void *of) {
  Send *s = AZA_NEW(Send);
  *s = (Send){.o = hold((Own *)a), .json = attach_says(a, room, root, reply, caption, emotes, emote_count), .original = a->original, .strip = a->strip, .bridged = bridged, .limit = limit, .gone = gone, .of = of};
  busy(1);
  // In the order they were sent, one chat after itself: a long video holds up only what comes after it there.
  static NSMutableDictionary<NSString *, dispatch_queue_t> *chats;
  if (!chats) chats = [NSMutableDictionary new];
  NSString *chat = [NSString stringWithFormat:@"%s\n%s", room, root ?: ""];
  if (!chats[chat]) chats[chat] = dispatch_queue_create("attach.send", dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_USER_INITIATED, 0));
  dispatch_async(chats[chat], ^{ @autoreleasepool { sends(s); } });
}
