// Pictures by their names, for the engine's photo.h, and a message's file on the disk. The Rust engine fetches, decrypts and keeps them; the drawing one decodes them to
// the size they are shown at. Here is only which is which, and what to do when a server can't.
#import <AVFoundation/AVFoundation.h>
#import <Foundation/Foundation.h>
#import <ImageIO/ImageIO.h>
#import <MapKit/MapKit.h>
#import <Network/Network.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#if TARGET_OS_IPHONE
#import <Photos/Photos.h>
#import <UIKit/UIKit.h>
#endif
#define Rect AzRect
#include "engine.h"
#include "http.h"
#include "make.h"
#include "media.h"
#undef Rect
#include <fcntl.h>
#include <objc/runtime.h>
#include <stdatomic.h>
#include <sys/stat.h>
#include <unistd.h>
asm(".linker_option \"-framework\", \"Network\"");
asm(".linker_option \"-framework\", \"MapKit\"");
#if TARGET_OS_IPHONE
asm(".linker_option \"-framework\", \"Photos\"");
#endif

extern AVURLAsset *(*az_film_asset)(NSString *path);          // the engine's, hosts/film.m
static atomic_uint account;                                   // another number: another account. What was asked for the one before goes nowhere

// ---- files

const char *mime_of_name(const char *name) {
  static NSMutableDictionary<NSString *, NSValue *> *known;   // a few kinds, for as long as the app is there
  NSString *ext = @(name).pathExtension.lowercaseString ?: @"";
  @synchronized(NSURL.class) {
    if (!known) known = [NSMutableDictionary new];
    if (!known[ext]) known[ext] = [NSValue valueWithPointer:strdup(([UTType typeWithFilenameExtension:ext].preferredMIMEType ?: @"application/octet-stream").UTF8String)];
    return known[ext].pointerValue;
  }
}
#if !TARGET_OS_IPHONE
static void folder_gone(void) { aza_remove_tree(file_folder()); }
#endif
const char *file_folder(void) {
  static char path[1024];
  static dispatch_once_t once;
  dispatch_once(&once, ^{
#if TARGET_OS_IPHONE
    snprintf(path, sizeof path, "%s/", NSTemporaryDirectory().fileSystemRepresentation);
#else
    snprintf(path, sizeof path, "%s/chat-%d/", NSTemporaryDirectory().fileSystemRepresentation, getpid());
    atexit(folder_gone);
#endif
  });
  return path;
}
bool file_place(const char *under, const char *name, const char *mime, char out[static 1024]) {
  @autoreleasepool {
    NSString *its = [@(name ?: "") ?: @"" lastPathComponent];
    if (!its.length || [@[@".", @"..", @"/"] containsObject:its] || strlen(its.UTF8String) > 255) its = @"file";
    NSString *ext = its.pathExtension.length || !mime ? nil : [UTType typeWithMIMEType:@(mime)].preferredFilenameExtension;
    if (ext) its = [strlen(its.UTF8String) + 1 + strlen(ext.UTF8String) > 255 ? @"file" : its stringByAppendingPathExtension:ext];
    NSString *folder = [[@(file_folder()) stringByAppendingPathComponent:@(under)] stringByAppendingPathComponent:NSUUID.UUID.UUIDString];
    if (![NSFileManager.defaultManager createDirectoryAtPath:folder withIntermediateDirectories:YES attributes:@{NSFilePosixPermissions: @0700} error:NULL]) return false;
    if (strlcpy(out, [folder stringByAppendingPathComponent:its].fileSystemRepresentation, 1024) < 1024) return true;
    [NSFileManager.defaultManager removeItemAtPath:folder error:NULL];
    return *out = 0, false;
  }
}
void file_gone(const char *path) {
  const char *end = path ? strrchr(path, '/') : NULL;
  if (!end || end == path) return;
  char folder[1024];
  snprintf(folder, sizeof folder, "%.*s", (int)(end - path), path);
  aza_remove_tree(folder);
}

typedef struct Waits { MediaGot done; void *of; struct Waits *next; } Waits;
struct MediaFile {
  atomic_int holds;
  char *source, *name, *mime;
  char path[1024];
  bool here;                                                  // else `waits` are told once it is
  bool placed, given_up;                                      // of a film that is arriving: its file can be read from; nobody wants it any more
  uint64_t ask, so_far, length;
  char key[32], problem[256];
  Waits *waits;
  MediaFile *next;
};
static MediaFile *files;                                      // with the lock: those somebody holds or waits for
const char *media_file_path(const MediaFile *f) { return f->path; }
const char *media_file_mime(const MediaFile *f) { return f->mime; }
MediaFile *media_file_hold(MediaFile *f) { return atomic_fetch_add(&f->holds, 1), f; }
static void unlisted(MediaFile *f) {
  for (MediaFile **at = &files; *at; at = &(*at)->next)
    if (*at == f) return (void)(*at = f->next);
}
void media_file_drop(MediaFile *f) {
  if (!f) return;
  az_lock();                                                  // or it could be found, and held, as it goes
  int held = atomic_fetch_sub(&f->holds, 1);
  bool last = held == 1;
  if (last) unlisted(f);
  if (held == 2 && *f->key && !f->here && !f->waits && !f->given_up) {   // only whoever fetches it is left
    f->given_up = true;
    unlisted(f);
    if (f->ask) ask_cancel(f->ask);
  }
  az_unlock();
  if (!last) return;
  dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
    if (*f->path) file_gone(f->path);
    free(f->source), free(f->name), free(f->mime), free(f);
  });
}
static void films_go_on(const MediaFile *f);
static void file_there(MediaFile *f, const char *problem) {   // the hold of whoever fetched it ends here
  az_lock();
  f->here = !problem;
  if (problem) unlisted(f), strlcpy(f->problem, problem, sizeof f->problem);
  else f->so_far = f->length = (uint64_t)MAX(aza_file_size(f->path), 0);
  Waits *w = f->waits;
  f->waits = NULL;
  for (Waits *next; w; w = next) {
    next = w->next;
    w->done(w->of, problem, problem ? NULL : media_file_hold(f));
    free(w);
  }
  az_unlock();
  az_wake();
  if (*f->key) films_go_on(f);
  media_file_drop(f);
}
static void file_written(MediaFile *f, const char *kind, bool (^write)(const char *to)) {   // on a thread that may wait
  if (kind && *kind && strcmp(kind, "application/octet-stream")) free(f->mime), f->mime = strdup(kind);
  bool ok = file_place("files", f->name, f->mime, f->path) && write(f->path);
  file_there(f, ok ? NULL : "There is no room for it on this phone");
}
static void file_fetched(void *of, const char *problem, ChatBytes *bytes, const char *kind) {
  MediaFile *f = of;
  if (problem || !bytes) return file_there(f, problem ?: "It isn’t there any more");
  ChatBytes *b = chat_bytes_hold(bytes);
  NSString *k = kind ? @(kind) : nil;
  dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{   // the engine goes on meanwhile
    file_written(f, k.UTF8String, ^bool(const char *to) { return aza_write_file(to, aza_bytes(chat_bytes_at(b), chat_bytes_length(b)), NULL); });
    chat_bytes_drop(b);
  });
}
static void file_from_gif(void *of, const char *problem, const MediaBytes *bytes) {
  if (problem) return file_there(of, problem);
  file_written(of, NULL, ^bool(const char *to) { return aza_write_file(to, aza_bytes(media_bytes_at(bytes), media_bytes_length(bytes)), NULL); });
}
static void film_arrives(void *of, uint64_t so_far, uint64_t length) {
  MediaFile *f = of;
  az_lock();
  f->so_far = so_far, f->length = length;
  az_unlock();
  films_go_on(f);
  az_wake();
}
static void film_arrived(void *of, const char *problem) { file_there(of, problem); }
static void fetches(MediaFile *f, bool again) {               // with a hold of its own
  if (!strncmp(f->source, "attach:", 7)) {
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{ file_written(f, NULL, ^bool(const char *to) { return attach_give(f->source + 7, to); }); });
  } else if (!strncmp(f->source, "https://", 8)) media_gif(f->source, file_from_gif, f);
  else if (!*f->key) ask_media(f->source, 0, false, again, file_fetched, f);
  else dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{   // straight to the disk: a film can be larger than there is memory for
    bool ok = file_place("files", f->name, f->mime, f->path);
    az_lock();
    f->placed = ok;
    bool wanted = ok && !f->given_up;
    if (wanted) f->ask = ask_media_to(f->source, f->path, film_arrives, film_arrived, f);
    az_unlock();
    if (!wanted) file_there(f, ok ? "Nobody wants it" : "There is no room for it on this phone");
  });
}
static MediaFile *file_new(const char *source, const char *name, const char *mime, bool film) {   // with the lock
  MediaFile *f = AZA_NEW(MediaFile);
  *f = (MediaFile){.holds = 1, .source = strdup(source), .name = strdup(name ?: ""), .mime = strdup(mime ?: ""), .next = files};
  if (film) snprintf(f->key, sizeof f->key, "coming:%p", (void *)f);
  return files = f;
}
static MediaFile *file_known(const char *source) {
  MediaFile *f = files;
  while (f && strcmp(f->source, source)) f = f->next;
  return f;
}
void media_file(const char *source, const char *name, const char *mime, bool again, MediaGot done, void *of) {
  Waits *w = AZA_NEW(Waits);
  *w = (Waits){done, of, NULL};
  az_lock();
  MediaFile *f = again ? NULL : file_known(source);
  bool new = !f, here = f && f->here;
  if (new) f = file_new(source, name, mime, mime && !strncmp(mime, "video/", 6));
  w->next = f->waits, f->waits = w;
  if (here) media_file_hold(f);
  az_unlock();
  if (new) fetches(f, again);
  else if (here) dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INTERACTIVE, 0), ^{ file_there(f, NULL); });
}
MediaFile *media_film(const char *source, const char *name, const char *mime, bool again) {
  az_lock();
  MediaFile *f = again ? NULL : file_known(source);
  if (f) media_file_hold(f);
  else fetches(media_file_hold(f = file_new(source, name, mime, true)), again);
  az_unlock();
  return f;
}
const char *media_film_key(const MediaFile *f) { return f->here || !*f->key ? f->path : f->key; }
MediaComing media_film_coming(const MediaFile *f) { return f ? (MediaComing){f->so_far, f->length, f->here, *f->problem ? f->problem : NULL} : (MediaComing){}; }

// What the system's player reads of a film that is still arriving: it asks for a part of it, and is given that as it comes.
@interface Coming : NSObject <AVAssetResourceLoaderDelegate> {
@public
  MediaFile *_file;
  dispatch_queue_t _queue;
  NSMutableArray<AVAssetResourceLoadingRequest *> *_asked;
  atomic_bool _goes;
}
@end
static NSHashTable<Coming *> *comings;                        // with the lock
@implementation Coming
- (void)dealloc { media_file_drop(_file); }
- (BOOL)resourceLoader:(AVAssetResourceLoader *)l shouldWaitForLoadingOfRequestedResource:(AVAssetResourceLoadingRequest *)r {
  (void)l;
  [_asked addObject:r];
  [self goOn];
  return YES;
}
- (void)resourceLoader:(AVAssetResourceLoader *)l didCancelLoadingRequest:(AVAssetResourceLoadingRequest *)r { (void)l, [_asked removeObject:r]; }
- (void)goOn {
  atomic_store(&_goes, false);
  az_lock();
  MediaComing c = media_film_coming(_file);
  bool broke = c.problem;
  bool there = c.whole || _file->placed;
  az_unlock();
  int file = there && !broke && _asked.count ? open(_file->path, O_RDONLY | O_CLOEXEC) : -1;
  for (AVAssetResourceLoadingRequest *r in _asked.copy) {
    if (broke) {
      [r finishLoadingWithError:[NSError errorWithDomain:NSURLErrorDomain code:NSURLErrorNetworkConnectionLost userInfo:nil]];
      [_asked removeObject:r];
      continue;
    }
    if (!c.length || file < 0) continue;                      // how long it is has to be said first
    AVAssetResourceLoadingContentInformationRequest *about = r.contentInformationRequest;
    if (about) {
      UTType *type = [UTType typeWithMIMEType:@(_file->mime)] ?: [UTType typeWithFilenameExtension:@(_file->path).pathExtension];
      about.contentType = (type && [type conformsToType:UTTypeMovie] ? type : UTTypeMPEG4Movie).identifier;
      about.contentLength = (long long)c.length;
      about.byteRangeAccessSupported = YES;
    }
    AVAssetResourceLoadingDataRequest *d = r.dataRequest;
    int64_t end = !d ? 0 : d.requestsAllDataToEndOfResource ? (int64_t)c.length : MIN((int64_t)c.length, d.requestedOffset + d.requestedLength), at = d.currentOffset;
    while (at < end && at < (int64_t)c.so_far && !r.cancelled) {
      size_t n = (size_t)MIN(MIN(end, (int64_t)c.so_far) - at, 1 << 18);
      NSMutableData *part = [NSMutableData dataWithLength:n];
      ssize_t got = pread(file, part.mutableBytes, n, at);
      if (got <= 0) break;
      part.length = (NSUInteger)got;
      [d respondWithData:part];
      at += got;
    }
    if (at >= end) [r finishLoading], [_asked removeObject:r];
  }
  if (file >= 0) close(file);
}
@end
static void films_go_on(const MediaFile *f) {
  az_lock();
  for (Coming *c in comings)
    if (c->_file == f && !atomic_exchange(&c->_goes, true)) dispatch_async(c->_queue, ^{ [c goOn]; });
  az_unlock();
}
static AVURLAsset *film_asset(NSString *key) {                // the engine's film.m asks for each of its films
  if (![key hasPrefix:@"coming:"]) return nil;
  az_lock();
  MediaFile *f = files;
  while (f && strcmp(f->key, key.UTF8String)) f = f->next;
  if (f) media_file_hold(f);
  AVURLAsset *a = nil;
  if (f && f->here) a = [AVURLAsset URLAssetWithURL:[NSURL fileURLWithPath:@(f->path)] options:nil], media_file_drop(f);
  else if (f) {
    Coming *c = [Coming new];
    c->_file = f, c->_asked = [NSMutableArray new];
    c->_queue = dispatch_queue_create("films.arrive", dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_USER_INITIATED, 0));
    a = [AVURLAsset URLAssetWithURL:[NSURL URLWithString:@"arriving://film/film.mp4"] options:nil];
    [a.resourceLoader setDelegate:c queue:c->_queue];
    objc_setAssociatedObject(a, "coming", c, OBJC_ASSOCIATION_RETAIN);   // it holds its delegate weakly
    if (!comings) comings = [NSHashTable weakObjectsHashTable];
    [comings addObject:c];
  }
  az_unlock();
  return a;
}

// ---- GIFs, straight from where they lie: no cookies, nothing said of who asks

const void *media_bytes_at(const MediaBytes *b) { return ((__bridge NSData *)b).bytes; }
size_t media_bytes_length(const MediaBytes *b) { return ((__bridge NSData *)b).length; }
const MediaBytes *media_bytes_hold(const MediaBytes *b) { return CFRetain(b); }
void media_bytes_drop(const MediaBytes *b) {
  if (b) CFRelease(b);
}
typedef void (^GotGif)(NSString *problem, NSData *bytes);
static NSCache<NSString *, NSData *> *gifs;
static NSMutableDictionary<NSString *, NSMutableArray<GotGif> *> *gifs_coming;
static AzaHttp *web;
static AzaPool *fetchers;
static void gif_fetch(void *of) {
  @autoreleasepool {
    NSString *address = CFBridgingRelease(of), *problem = nil;
    AzaAnswer answer = {};
    AzaError error = {};
    NSData *d = nil;
    if (aza_http_good(web, &(AzaAsk){.url = address.UTF8String}, &answer, &error)) d = [NSData dataWithBytes:answer.body.at length:answer.body.length];
    else problem = error.status ? [NSString stringWithFormat:@"Couldn’t download the GIF (%d)", error.status] : @"Couldn’t download the GIF";
    aza_answer_free(&answer);
    if (d) [gifs setObject:d forKey:address cost:d.length];
    NSArray<GotGif> *all;
    @synchronized(gifs) { all = gifs_coming[address], [gifs_coming removeObjectForKey:address]; }
    for (GotGif got in all) got(problem, d);
  }
}
static void gif(NSString *address, GotGif got) {
  static dispatch_once_t once;
  dispatch_once(&once, ^{
    gifs = [NSCache new], gifs.totalCostLimit = 32 << 20;
    gifs_coming = [NSMutableDictionary new];
    web = aza_http_new("Mozilla/5.0");
    fetchers = aza_pool_new("gifs", 8);
  });
  NSData *hit = [gifs objectForKey:address];
  if (hit) return dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INTERACTIVE, 0), ^{ got(nil, hit); });
  @synchronized(gifs) {
    if (gifs_coming[address]) return [gifs_coming[address] addObject:got];
    gifs_coming[address] = [NSMutableArray arrayWithObject:got];
  }
  aza_run(fetchers, gif_fetch, (void *)CFBridgingRetain(address));
}
void media_gif(const char *address, void (*done)(void *of, const char *problem, const MediaBytes *bytes), void *of) {
  gif(@(address), ^(NSString *problem, NSData *bytes) { done(of, problem.UTF8String, (__bridge const MediaBytes *)bytes); });
}

// ---- one picture

static void let_go(void *of) { CFRelease(of); }
static void gives(AzWanted *w, NSData *d) { az_photo_bytes(w, d.bytes, d.length, let_go, (void *)CFBridgingRetain(d)); }
static void dropped(void *of) { chat_bytes_drop(of); }

typedef struct { AzWanted *w; char *source; unsigned account; bool small, again; } Want;
static void want_ends(Want *q) { free(q->source), free(q); }
static bool never(int status) { return status >= 400 && status < 500 && status != 401 && status != 408 && status != 429; }   // it won't be another time either
static bool reads_as_picture(const ChatBytes *b) {
  CFDataRef d = CFDataCreateWithBytesNoCopy(NULL, chat_bytes_at(b), (CFIndex)chat_bytes_length(b), kCFAllocatorNull);
  CGImageSourceRef s = CGImageSourceCreateWithData(d, NULL);
  bool ok = s && CGImageSourceGetType(s) && CGImageSourceGetCount(s);
  if (s) CFRelease(s);
  CFRelease(d);
  return ok;
}
static void fetched(void *of, const char *problem, ChatBytes *bytes, const char *kind) {
  (void)kind;
  Want *q = of;
  if (q->account != atomic_load(&account)) az_photo_none(q->w, false);
  else if (!problem && bytes && !(q->small && !reads_as_picture(bytes))) az_photo_bytes(q->w, chat_bytes_at(bytes), chat_bytes_length(bytes), dropped, chat_bytes_hold(bytes));
  else {
    int status = problem ? ask_status() : 415;
    // Some servers can't make a thumbnail of what the phone can show. Not so when it was only busy: whole files would keep it so.
    if (q->small && (status == 400 || status == 404 || status == 415 || status == 501) && !az_photo_unwanted(q->w)) {
      q->small = false;
      return ask_media(q->source, 0, false, q->again, fetched, q);
    }
    az_photo_none(q->w, !problem || never(status));
  }
  want_ends(q);
}
static bool scaled(const char *source) {                      // a server can make it small: it isn't encrypted, nor still here
  if (*source != '{') return true;
  AzaArena arena = {};
  const AzaJson *j = aza_json_read(&arena, aza_str(source), NULL);
  bool ok = !aza_json_get(j, "file") && !aza_json_get(j, "local");
  aza_arena_free(&arena);
  return ok;
}

static uint64_t again[16];                                    // with the lock: keys that are to be fetched past what is kept
static uint64_t spread(const char *key) { return aza_hash(aza_str(key)) | 1; }
void media_again(const char *key) {
  static int at;
  az_lock();
  again[at++ & 15] = spread(key);
  az_unlock();
  az_photo_again(key);
}
static bool is_again(const char *key) {
  uint64_t k = spread(key);
  bool is = false;
  az_lock();
  for (int i = 0; i < 16; i++)
    if (again[i] == k) is = true, again[i] = 0;
  az_unlock();
  return is;
}

static void still_find(const char *source, AzWanted *w) {     // from the store, on this thread: there at once
  unsigned now = atomic_load(&account);
  ChatEngine *e = engine_hold();
  ChatBytes *b = e ? chat_preview(e, source) : NULL;
  engine_let_go(e);
  if (b && now == atomic_load(&account)) return az_photo_bytes(w, chat_bytes_at(b), chat_bytes_length(b), dropped, b);
  chat_bytes_drop(b);
  az_photo_none(w, false);                                    // it may be made in a moment
}
static void file_find(const char *path, AzWanted *w) {
  Mapped m = mapped(path);
  if (!m.at) return az_photo_none(w, true);
  gives(w, [[NSData alloc] initWithBytesNoCopy:(void *)m.at length:m.length deallocator:^(void *at, NSUInteger n) { unmapped((Mapped){at, n}); }]);
}
static void drawn(AzWanted *w, CGImageRef i) {
  size_t wide = i ? CGImageGetWidth(i) : 0, high = i ? CGImageGetHeight(i) : 0;
  if (!wide || !high) return az_photo_none(w, false);
  uint8_t *p = aza_alloc(wide * high * 4);
  CGColorSpaceRef rgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
  CGContextRef c = CGBitmapContextCreate(p, wide, high, 8, wide * 4, rgb, (CGBitmapInfo)kCGImageAlphaPremultipliedLast);
  CGContextDrawImage(c, CGRectMake(0, 0, wide, high), i);
  CGContextRelease(c), CGColorSpaceRelease(rgb);
  az_photo_pixels(w, p, (int)wide, (int)high);
  free(p);
}
// Twice as wide as it is high, the place in its middle, about a mile across.
static void map_find(const char *place, bool dark, int pixels, AzWanted *w) {
  double lat, lon;
  if (sscanf(place, "%lf,%lf", &lat, &lon) != 2 || !(fabs(lat) <= 90) || !(fabs(lon) <= 180)) return az_photo_none(w, true);
  dispatch_async(dispatch_get_main_queue(), ^{
    MKMapSnapshotOptions *how = [MKMapSnapshotOptions new];
    how.region = MKCoordinateRegionMakeWithDistance(CLLocationCoordinate2DMake(lat, lon), 1024, 2048);
    double wide = MAX(64, MIN(pixels, 2048));
#if TARGET_OS_IPHONE
    how.traitCollection = [UITraitCollection traitCollectionWithTraits:^(id<UIMutableTraits> t) { t.displayScale = 3, t.userInterfaceStyle = dark ? UIUserInterfaceStyleDark : UIUserInterfaceStyleLight; }];
    how.size = CGSizeMake(ceil(wide / 3), ceil(wide / 6));
#else
    how.appearance = [NSAppearance appearanceNamed:dark ? NSAppearanceNameDarkAqua : NSAppearanceNameAqua];
    how.size = CGSizeMake(ceil(wide / 2), ceil(wide / 4));
#endif
    MKMapSnapshotter *maker = [[MKMapSnapshotter alloc] initWithOptions:how];
    [maker startWithQueue:dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0) completionHandler:^(MKMapSnapshot *s, NSError *error) {
      (void)error, (void)maker;                               // it lives until it is through
#if TARGET_OS_IPHONE
      drawn(w, s.image.CGImage);
#else
      drawn(w, [s.image CGImageForProposedRect:NULL context:nil hints:nil]);
#endif
    }];
  });
}
#if TARGET_OS_IPHONE
static void recent_find(const char *id, int pixels, AzWanted *w) {
  PHAsset *a = [PHAsset fetchAssetsWithLocalIdentifiers:@[@(id)] options:nil].firstObject;
  if (!a) return az_photo_none(w, true);
  PHImageRequestOptions *how = [PHImageRequestOptions new];
  how.deliveryMode = PHImageRequestOptionsDeliveryModeHighQualityFormat;   // answers once
  how.resizeMode = PHImageRequestOptionsResizeModeFast;
  how.networkAccessAllowed = YES;                             // it may only be in his iCloud
  [PHImageManager.defaultManager requestImageForAsset:a targetSize:CGSizeMake(pixels, pixels) contentMode:PHImageContentModeAspectFill options:how resultHandler:^(UIImage *i, NSDictionary *info) {
    (void)info;
    if (i && i.imageOrientation != UIImageOrientationUp) {
      UIGraphicsImageRendererFormat *f = [UIGraphicsImageRendererFormat new];
      f.scale = i.scale;
      i = [[[UIGraphicsImageRenderer alloc] initWithSize:i.size format:f] imageWithActions:^(UIGraphicsImageRendererContext *c) { (void)c, [i drawAtPoint:CGPointZero]; }];
    }
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{ drawn(w, i.CGImage); });
  }];
}
#endif

static const char *past(const char *key, const char *kind) {
  size_t n = strlen(kind);
  return strncmp(key, kind, n) ? NULL : key + n;
}
// A server keeps thumbnails in a few sizes, and so does the store on this phone: one of them is asked for, the next above what is wanted.
static uint32_t next_of(const uint32_t *sizes, int n, uint32_t last, int pixels) {
  for (int i = 0; i < n; i++)
    if ((int)sizes[i] >= pixels) return sizes[i];
  return last;
}
static void find(const char *key, int pixels, AzWanted *w) {
  @autoreleasepool {
    const char *of;
    if ((of = past(key, "attach:"))) return attach_find(of, pixels, w);
    if ((of = past(key, "file:"))) return file_find(of, w);
    if ((of = past(key, "map:"))) return map_find(of, false, pixels, w);
    if ((of = past(key, "map-dark:"))) return map_find(of, true, pixels, w);
#if TARGET_OS_IPHONE
    if ((of = past(key, "recent:"))) return recent_find(of, pixels, w);
#endif
    const char *still = past(key, "still:"), *media = past(key, "media:"), *whole = past(key, "whole:"), *face = past(key, "face:"), *emote = past(key, "emote:"), *moves = past(key, "gif:");
    const char *source = still ?: media ?: whole;
    const char *attached = source ? past(source, "attach:") : NULL;
    if (attached) return attach_find(attached, pixels, w);
    if (source && !strncmp(source, "https://", 8)) moves = source;
    if (moves) return gif(@(moves), ^(NSString *problem, NSData *d) { d ? gives(w, d) : (void)(az_photo_none(w, false), problem); });
    if (still) return still_find(still, w);
    if ((face || emote) && strncmp(face ?: emote, "mxc://", 6)) return az_photo_none(w, true);
    if (!source && !face && !emote) return az_photo_none(w, true);
    static const uint32_t small[] = {32, 64, 96, 128, 256, 640}, large[] = {320, 640, 1024};
    Want *q = AZA_NEW(Want);
    *q = (Want){.w = w, .source = strdup(source ?: face ?: emote), .account = atomic_load(&account), .again = is_again(key)};
    q->small = !whole && scaled(q->source);
    uint32_t side = !q->small ? 0 : media ? next_of(large, 3, 2048, pixels) : next_of(small, 6, 1024, pixels);
    ask_media(q->source, side, emote != NULL, q->again, fetched, q);
  }
}

// ---- the small ones the engine keeps of every picture in every chat

uint8_t *media_shrink(const uint8_t *picture, size_t length, size_t *out_length) {
  @autoreleasepool {
    CFDataRef d = CFDataCreateWithBytesNoCopy(NULL, picture, (CFIndex)length, kCFAllocatorNull);
    CGImageSourceRef s = CGImageSourceCreateWithData(d, NULL);
    CGImageRef i = s ? CGImageSourceCreateThumbnailAtIndex(s, 0, (__bridge CFDictionaryRef)@{
      (id)kCGImageSourceCreateThumbnailFromImageAlways: @YES, (id)kCGImageSourceCreateThumbnailWithTransform: @YES,
      (id)kCGImageSourceShouldCacheImmediately: @YES, (id)kCGImageSourceThumbnailMaxPixelSize: @256}) : NULL;
    if (s) CFRelease(s);
    CFRelease(d);
    if (!i) return NULL;
    // A sticker or a drawing without a ground keeps it so.
    CGImageAlphaInfo a = CGImageGetAlphaInfo(i);
    bool clear = a != kCGImageAlphaNone && a != kCGImageAlphaNoneSkipFirst && a != kCGImageAlphaNoneSkipLast;
    NSMutableData *out = [NSMutableData new];
    CGImageDestinationRef to = CGImageDestinationCreateWithData((__bridge CFMutableDataRef)out, (__bridge CFStringRef)(clear ? UTTypePNG : UTTypeJPEG).identifier, 1, NULL);
    CGImageDestinationAddImage(to, i, clear ? NULL : (__bridge CFDictionaryRef)@{(id)kCGImageDestinationLossyCompressionQuality: @.5});
    bool ok = CGImageDestinationFinalize(to);
    CFRelease(to), CGImageRelease(i);
    if (!ok) return NULL;
    uint8_t *p = malloc(out.length);
    if (p) memcpy(p, out.bytes, *out_length = out.length);
    return p;
  }
}

static void ended(void) {                                     // nothing of one account is seen in another
  atomic_fetch_add(&account, 1);
  az_photo_gone(NULL);
  files = NULL;                                               // whoever holds one still has it; nobody finds it any more
  memset(again, 0, sizeof again);
}
void media_start(void) {
  az_photo_find = find;
  az_film_asset = film_asset;
  chat_shrink_with(media_shrink);
  when_ended(ended);
  // What an app that was ended left on the disk was decrypted.
  attach_sweep();
  aza_remove_tree([@(file_folder()) stringByAppendingPathComponent:@"files"].fileSystemRepresentation);
  static nw_path_monitor_t network;
  network = nw_path_monitor_create();
  nw_path_monitor_set_queue(network, dispatch_queue_create("network", dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_UTILITY, 0)));
  // Where he pays by the gigabyte only those the server makes small; with Low Data Mode, none.
  nw_path_monitor_set_update_handler(network, ^(nw_path_t p) { chat_fetch_pictures(nw_path_is_constrained(p) ? 0 : nw_path_is_expensive(p) ? 1 : 2); });
  nw_path_monitor_start(network);
}
