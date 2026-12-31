// Pictures, films and voices as they are made ready, without the app: what is asked of the engine is answered here.
//   tests/media_test.sh           builds it and goes through it; SAN=address,undefined: under that.
//   media_test make DIR           photos and films to make things of
//   media_test map LAT,LON        whether Maps gives one
//   media_test sizes FILE…        what each becomes, for holding against another build's
#ifdef TEST_MEDIA
#import <AVFoundation/AVFoundation.h>
#import <ImageIO/ImageIO.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#define Rect AzRect
#include "../../.deps/protocol/c/film/flow.h"
#include "engine.h"
#include "make.h"
#include "media.h"
#include "voice.h"
#undef Rect
#include <pthread.h>
#include <stdatomic.h>
#include <fcntl.h>
#include <objc/runtime.h>
#include <sys/stat.h>
#include <unistd.h>

static int wrong;
static void is_(bool so, const char *what, int line, const char *more, ...) {
  if (so) return;
  char text[512];
  va_list all;
  va_start(all, more), vsnprintf(text, sizeof text, more, all), va_end(all);
  wrong++, printf("  %d: %s   %s\n", line, what, text);
}
#define IS(what, ...) is_((what), #what, __LINE__, "" __VA_ARGS__)
static NSString *dir;
static const char *in(NSString *name) { return [dir stringByAppendingPathComponent:name].fileSystemRepresentation; }
static bool until(bool (^so)(void), double most) {
  for (int i = 0; i < most * 500; i++) {
    az_lock();
    bool is = so();
    az_unlock();
    if (is) return true;
    [NSRunLoop.mainRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:.002]];
  }
  return false;
}

// ==== what stands round it

static pthread_mutex_t one;
__attribute__((constructor)) static void make_lock(void) {
  pthread_mutexattr_t a;
  pthread_mutexattr_init(&a), pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE), pthread_mutex_init(&one, &a);
}
void az_lock(void) { pthread_mutex_lock(&one); }
void az_unlock(void) { pthread_mutex_unlock(&one); }
void az_wake(void) {}
static char said[256];
void say_problem(const char *what) { strlcpy(said, what, sizeof said); }
static int busy_now;
void busy(int by) { busy_now += by; }
static char kept[64];
const char *keep_text(const char *name) { (void)name; return *kept ? kept : NULL; }
void keep_set_text(const char *name, const char *text) { (void)name; strlcpy(kept, text, sizeof kept); }
static void (*on_end)(void);
void when_ended(void (*f)(void)) { on_end = f; }
const Chat *room(const char *id) { (void)id; return NULL; }
static uint8_t *(*shrink)(const uint8_t *, size_t, size_t *);
void chat_shrink_with(uint8_t *(*f)(const uint8_t *, size_t, size_t *)) { shrink = f; }
static int allowed = -1;
void chat_fetch_pictures(int a) { allowed = a; }
bool chat_blurhash(const uint8_t *rgba, uint32_t w, uint32_t h, char out[static 128]) {   // its mean colour, for what is looked at here
  uint64_t c[3] = {};
  for (uint32_t i = 0; i < w * h; i++) c[0] += rgba[i * 4], c[1] += rgba[i * 4 + 1], c[2] += rgba[i * 4 + 2];
  return snprintf(out, 128, "%ux%u %02x%02x%02x", w, h, (int)(c[0] / (w * h)), (int)(c[1] / (w * h)), (int)(c[2] / (w * h))), true;
}
struct ChatBytes { atomic_int holds; size_t length; _Alignas(8) uint8_t at[]; };
static atomic_int bytes_out;
static ChatBytes *bytes_of(const void *p, size_t n) {
  ChatBytes *b = malloc(sizeof *b + n);
  b->holds = 1, b->length = n, memcpy(b->at, p, n), bytes_out++;
  return b;
}
const void *chat_bytes_at(const ChatBytes *b) { return b->at; }
size_t chat_bytes_length(const ChatBytes *b) { return b->length; }
ChatBytes *chat_bytes_hold(ChatBytes *b) { return b->holds++, b; }
void chat_bytes_drop(ChatBytes *b) {
  if (b && --b->holds == 0) bytes_out--, free(b);
}
ChatEngine *engine_hold(void) { return (ChatEngine *)&one; }
void engine_let_go(ChatEngine *e) { (void)e; }
ChatBytes *chat_preview(ChatEngine *e, const char *source) { (void)e; return strstr(source, "here") ? bytes_of("small", 5) : NULL; }

// The server: mxc://s/<status of the thumbnail>/<status of the whole>; 0 is no answer.
static char asked[4096];
static int hold_back;
static _Thread_local int status;
int ask_status(void) { return status; }
static NSMutableArray<dispatch_block_t> *held_back;
void ask_media(const char *source, uint32_t side, bool animated, bool again, Fetched done, void *of) {
  size_t n = strlen(asked);
  snprintf(asked + n, sizeof asked - n, "%u%s%s ", side, animated ? "a" : "", again ? "!" : "");
  NSString *s = @(source);
  dispatch_block_t answer = ^{
    int thumb = 200, whole = 200;
    sscanf(s.UTF8String, "mxc://s/%d/%d", &thumb, &whole);
    int is = side ? thumb : whole;
    if (is == 200 || is == 201) {
      NSData *d = is == 201 ? [@"<html>" dataUsingEncoding:NSUTF8StringEncoding] : [NSData dataWithContentsOfFile:@(in(@"small.jpg"))];
      ChatBytes *b = bytes_of(d.bytes, d.length);
      done(of, NULL, b, "image/jpeg");
      chat_bytes_drop(b);
    } else status = is, done(of, "No", NULL, NULL), status = 0;
  };
  if (hold_back) return (void)[held_back addObject:answer];
  dispatch_async(dispatch_get_global_queue(0, 0), answer);
}
// A film arrives as far as `arrive` says, and no further until that is more.
static struct { char path[1024]; Arrives got; Arrived done; void *of; uint64_t length; int cancelled; } film;
static void arrive(double part) {
  NSData *d = [NSData dataWithContentsOfFile:@(in(@"plays.mp4"))];
  film.length = d.length;
  NSData *some = [d subdataWithRange:NSMakeRange(0, (NSUInteger)(d.length * part))];
  int f = open(film.path, O_WRONLY | O_CREAT, 0600);
  write(f, some.bytes, some.length), close(f);
  film.got(film.of, some.length, film.length);
  if (part >= 1) film.done(film.of, NULL);
}
uint64_t ask_media_to(const char *source, const char *path, Arrives got, Arrived done, void *of) {
  (void)source;
  film.got = got, film.done = done, film.of = of;
  strlcpy(film.path, path, sizeof film.path);
  return 7;
}
void ask_cancel(uint64_t a) {
  if (a != 7) return;
  film.cancelled++;
  dispatch_async(dispatch_get_global_queue(0, 0), ^{ film.done(film.of, "Cancelled"); });
}
typedef struct { NSString *json; NSData *bytes, *thumb; } SentFile;
static NSMutableArray<NSDictionary *> *outbox;
static const char *refuse;
void ask_send_file(const char *json, ChatGiven bytes, ChatGiven small, Answered done, void *of) {
  NSMutableDictionary *m = [[NSJSONSerialization JSONObjectWithData:[@(json) dataUsingEncoding:NSUTF8StringEncoding] options:0 error:NULL] mutableCopy] ?: [@{@"broken": @(json)} mutableCopy];
  AzaBuf grown = {};
  if (bytes.grows) {                                          // read as it's made, as the engine does
    while (film_flow_next(bytes.grows, grown.length, 1 << 16, &grown, NULL, NULL) > 0) {}
    AzaStr all;
    if (film_flow_whole(bytes.grows, &all) && all.length == grown.length) bytes.at = grown.at, bytes.length = grown.length;
    film_flow_drop(bytes.grows);
  }
  m[@"bytes"] = [NSData dataWithBytes:bytes.at length:bytes.length];
  aza_free(&grown);
  if (small.at) m[@"small"] = [NSData dataWithBytes:small.at length:small.length];
  if (bytes.free) bytes.free(bytes.of);
  if (small.free) small.free(small.of);
  [outbox addObject:m];
  dispatch_async(dispatch_get_global_queue(0, 0), ^{ az_lock(), done(of, refuse, NULL), az_unlock(); });
}

// The pictures' side: what was answered.
void (*az_photo_find)(const char *, int, AzWanted *);
struct AzWanted { char what[32]; size_t length; int w, h; bool sure, unwanted; atomic_int times; };
void az_photo_bytes(AzWanted *w, const void *bytes, size_t length, void (*f)(void *), void *of) { (void)bytes; w->length = length, strcpy(w->what, "bytes"), f(of), w->times++; }
void az_photo_pixels(AzWanted *w, const uint8_t *rgba, int wide, int high) { (void)rgba; w->w = wide, w->h = high, strcpy(w->what, "pixels"), w->times++; }
void az_photo_none(AzWanted *w, bool sure) { w->sure = sure, strcpy(w->what, "none"), w->times++; }
bool az_photo_unwanted(const AzWanted *w) { return w->unwanted; }
AVURLAsset *(*az_film_asset)(NSString *path);
static int again_n, gone_n;
void az_photo_again(const char *key) { (void)key; again_n++; }
void az_photo_gone(const char *key) { (void)key; gone_n++; }

// A chat with three voice messages, a page each.
static Item items[4];
static Line line_of[4];
static const Line *rows_[4][1];
Talk *talk_open(const char *room, TalkKind kind, const char *root) { (void)room, (void)kind, (void)root; return (Talk *)items; }
void talk_close(Talk *t) { (void)t; }
int talk_pages(Talk *t) { (void)t; return 4; }
int64_t talk_page(Talk *t, int i) { (void)t; return i; }
const Line *const *talk_lines(Talk *t, int64_t page, int *count) { (void)t; return *count = 1, rows_[page]; }
bool talk_find(Talk *t, const char *event, int64_t ms, int64_t *page, uint64_t *key) {
  (void)t, (void)ms, *key = 0;
  for (int i = 0; i < 4; i++)
    if (!strcmp(items[i].m.event, event)) return *page = i, true;
  return false;
}

// ==== photos and films to make things of

static CGImageRef a_photo(int w, int h, bool clear) {
  CGColorSpaceRef rgb = CGColorSpaceCreateWithName(kCGColorSpaceDisplayP3);
  uint8_t *p = malloc((size_t)w * h * 4);
  uint32_t seed = 7;
  float *soft = malloc((size_t)(w / 32 + 3) * (h / 32 + 3) * sizeof(float));
  for (int i = 0; i < (w / 32 + 3) * (h / 32 + 3); i++) seed = seed * 1664525 + 1013904223, soft[i] = (seed >> 24) / 255.f;
  for (int y = 0; y < h; y++)
    for (int x = 0; x < w; x++) {                              // soft shapes, an edge here and there, and the grain a sensor has
      float u = x / 32.f, v = y / 32.f, a = u - floorf(u), b = v - floorf(v);
      const float *s = soft + (int)v * (w / 32 + 3) + (int)u;
      float n = (s[0] * (1 - a) + s[1] * a) * (1 - b) + (s[w / 32 + 3] * (1 - a) + s[w / 32 + 4] * a) * b;
      seed = seed * 1664525 + 1013904223;
      float grain = ((seed >> 24) - 128) / 12.f, edge = ((x / 211 + y / 173) & 3) == 0 ? 40 : 0;
      uint8_t *q = p + ((size_t)y * w + x) * 4;
      q[0] = (uint8_t)clampf(60 + n * 120 + edge + grain, 0, 255), q[1] = (uint8_t)clampf(90 * y / h + n * 90 + grain, 0, 255), q[2] = (uint8_t)clampf(170 - 90 * x / w + n * 40 + edge + grain, 0, 255), q[3] = 255;
      if (clear && hypotf(x - w / 2.f, y - h / 2.f) > h / 3.f) memset(q, 0, 4);
    }
  CGContextRef c = CGBitmapContextCreate(p, w, h, 8, w * 4, rgb, (CGBitmapInfo)(clear ? kCGImageAlphaPremultipliedLast : kCGImageAlphaNoneSkipLast));
  CGImageRef i = CGBitmapContextCreateImage(c);
  CGContextRelease(c), CGColorSpaceRelease(rgb), free(p), free(soft);
  return i;
}
static void write_photo(NSString *name, UTType *type, int w, int h, int frames, NSDictionary *says) {
  CGImageRef i = a_photo(w, h, type == UTTypePNG);
  CGImageDestinationRef d = CGImageDestinationCreateWithURL((__bridge CFURLRef)[NSURL fileURLWithPath:@(in(name))], (__bridge CFStringRef)type.identifier, frames, NULL);
  for (int k = 0; k < frames; k++) CGImageDestinationAddImage(d, i, (__bridge CFDictionaryRef)says);
  CGImageDestinationFinalize(d);
  CFRelease(d), CGImageRelease(i);
}
static void write_film(NSString *name, AVFileType type, AVVideoCodecType codec, int w, int h, double seconds, CGAffineTransform turn) {
  unlink(in(name));
  AVAssetWriter *to = [AVAssetWriter assetWriterWithURL:[NSURL fileURLWithPath:@(in(name))] fileType:type error:NULL];
  AVAssetWriterInput *see = [AVAssetWriterInput assetWriterInputWithMediaType:AVMediaTypeVideo outputSettings:@{AVVideoCodecKey: codec, AVVideoWidthKey: @(w), AVVideoHeightKey: @(h)}];
  AVAssetWriterInput *hear = [AVAssetWriterInput assetWriterInputWithMediaType:AVMediaTypeAudio outputSettings:@{AVFormatIDKey: @(kAudioFormatMPEG4AAC), AVSampleRateKey: @48000, AVNumberOfChannelsKey: @1}];
  see.transform = turn;
  AVAssetWriterInputPixelBufferAdaptor *puts = [AVAssetWriterInputPixelBufferAdaptor assetWriterInputPixelBufferAdaptorWithAssetWriterInput:see sourcePixelBufferAttributes:@{(id)kCVPixelBufferPixelFormatTypeKey: @(kCVPixelFormatType_32BGRA)}];
  to.shouldOptimizeForNetworkUse = YES;
  [to addInput:see], [to addInput:hear];
  [to startWriting], [to startSessionAtSourceTime:kCMTimeZero];
  CGImageRef photo = a_photo(w + 256, h, false);
  CMFormatDescriptionRef f = NULL;
  CMAudioFormatDescriptionCreate(NULL, &(AudioStreamBasicDescription){48000, kAudioFormatLinearPCM, kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked, 4, 1, 4, 1, 32, 0}, 0, NULL, 0, NULL, NULL, &f);
  for (int k = 0, a = 0; k < seconds * 30 || a < seconds * 10;) {
    if (k < seconds * 30 && see.readyForMoreMediaData) {
      CVPixelBufferRef b = NULL;
      CVPixelBufferCreate(NULL, w, h, kCVPixelFormatType_32BGRA, NULL, &b);
      CVPixelBufferLockBaseAddress(b, 0);
      CGColorSpaceRef rgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
      CGContextRef c = CGBitmapContextCreate(CVPixelBufferGetBaseAddress(b), w, h, 8, CVPixelBufferGetBytesPerRow(b), rgb, (CGBitmapInfo)kCGImageAlphaNoneSkipFirst | kCGBitmapByteOrder32Little);
      CGContextDrawImage(c, CGRectMake(-k * 4 % 256, 0, w + 256, h), photo);
      CGContextRelease(c), CGColorSpaceRelease(rgb), CVPixelBufferUnlockBaseAddress(b, 0);
      [puts appendPixelBuffer:b withPresentationTime:CMTimeMake(k++, 30)];
      CVPixelBufferRelease(b);
      if (k >= seconds * 30) [see markAsFinished];
    } else if (a < seconds * 10 && hear.readyForMoreMediaData) {
      float s[4800];
      for (int i = 0; i < 4800; i++) s[i] = .3f * sinf(2 * PI * 440 * (a * 4800 + i) / 48000.f);
      CMBlockBufferRef b = NULL;
      CMSampleBufferRef out = NULL;
      CMBlockBufferCreateWithMemoryBlock(NULL, NULL, sizeof s, NULL, NULL, 0, sizeof s, kCMBlockBufferAssureMemoryNowFlag, &b);
      CMBlockBufferReplaceDataBytes(s, b, 0, sizeof s);
      CMAudioSampleBufferCreateReadyWithPacketDescriptions(NULL, b, f, 4800, CMTimeMake(a++ * 4800, 48000), NULL, &out);
      [hear appendSampleBuffer:out];
      CFRelease(b), CFRelease(out);
      if (a >= seconds * 10) [hear markAsFinished];
    } else usleep(500);
  }
  CFRelease(f), CGImageRelease(photo);
  dispatch_semaphore_t done = dispatch_semaphore_create(0);
  [to finishWritingWithCompletionHandler:^{ dispatch_semaphore_signal(done); }];
  dispatch_semaphore_wait(done, DISPATCH_TIME_FOREVER);
}
static void makes(bool photos, bool films) {
  NSDictionary *phone = @{(id)kCGImagePropertyOrientation: @6,
    (id)kCGImagePropertyTIFFDictionary: @{(id)kCGImagePropertyTIFFMake: @"Apple", (id)kCGImagePropertyTIFFModel: @"iPhone 17 Pro", (id)kCGImagePropertyTIFFSoftware: @"27.2", (id)kCGImagePropertyTIFFOrientation: @6},
    (id)kCGImagePropertyExifDictionary: @{(id)kCGImagePropertyExifLensModel: @"iPhone 17 Pro back triple camera 6.86mm f/1.78", (id)kCGImagePropertyExifExposureTime: @(1 / 125.), (id)kCGImagePropertyExifFNumber: @1.78,
      (id)kCGImagePropertyExifISOSpeedRatings: @[@64], (id)kCGImagePropertyExifFocalLenIn35mmFilm: @24, (id)kCGImagePropertyExifFocalLength: @6.86, (id)kCGImagePropertyExifDateTimeOriginal: @"2026:12:24 18:05:09"},
    (id)kCGImagePropertyGPSDictionary: @{(id)kCGImagePropertyGPSLatitude: @33.85678, (id)kCGImagePropertyGPSLatitudeRef: @"S", (id)kCGImagePropertyGPSLongitude: @151.21531, (id)kCGImagePropertyGPSLongitudeRef: @"E"}};
  NSDictionary *mounted = @{(id)kCGImagePropertyTIFFDictionary: @{(id)kCGImagePropertyTIFFMake: @"Canon", (id)kCGImagePropertyTIFFModel: @"Canon EOS R5", (id)kCGImagePropertyTIFFSoftware: @"1.8.1"},
    (id)kCGImagePropertyExifDictionary: @{(id)kCGImagePropertyExifLensModel: @"RF24-70mm f/2.8L IS USM", (id)kCGImagePropertyExifExposureTime: @2, (id)kCGImagePropertyExifFNumber: @8, (id)kCGImagePropertyExifFocalLength: @50}};
  write_photo(@"small.jpg", UTTypeJPEG, 640, 480, 1, nil);
  FILE *f = fopen(in(@"a.svg"), "w");
  fputs("<svg xmlns='http://www.w3.org/2000/svg' width='10' height='10'/>", f), fclose(f);
  f = fopen(in(@"not.jpg"), "w"), fputs("this is no picture", f), fclose(f);
  if (films) {
    write_film(@"turned.mov", AVFileTypeQuickTimeMovie, AVVideoCodecTypeHEVC, 960, 540, 1, CGAffineTransformMake(0, 1, -1, 0, 540, 0));
    write_film(@"plays.mp4", AVFileTypeMPEG4, AVVideoCodecTypeH264, 1280, 720, 1, CGAffineTransformIdentity);
  }
  if (!photos) return;
  write_photo(@"phone.jpg", UTTypeJPEG, 4032, 3024, 1, phone);
  write_photo(@"phone.heic", UTTypeHEIC, 2016, 1512, 1, phone);
  write_photo(@"canon.jpg", UTTypeJPEG, 1500, 1000, 1, mounted);
  write_photo(@"clear.png", UTTypePNG, 1200, 900, 1, nil);
  write_photo(@"moves.gif", UTTypeGIF, 200, 100, 3, @{(id)kCGImagePropertyGIFDictionary: @{(id)kCGImagePropertyGIFDelayTime: @.1}});
}

// ==== each part

static void of_pictures(void) {
  Pictured p;
  IS(picture_read(in(@"phone.jpg"), &p) && p.w == 3024 && p.h == 4032 && !p.moves && !strcmp(p.mime, "image/jpeg"), "%dx%d", p.w, p.h);
  IS(picture_read(in(@"moves.gif"), &p) && p.moves && p.frames == 3);
  IS(!picture_read(in(@"a.svg"), &p)), IS(!picture_read(in(@"not.jpg"), &p));

  AzaArena arena = {};
  Says s = picture_says(in(@"phone.jpg"), &arena);
  static const char *const want[][2] = {{"Camera", "Apple iPhone 17 Pro"}, {"Lens", "Back triple camera"}, {"Exposure", "1/125 s · ƒ/1.78 · ISO 64 · 24 mm"}, {"Taken", NULL}, {"Location", "33.85678° S, 151.21531° E"}, {"Software", "iOS 27.2"}};
  IS(s.count == 6, "%d", s.count);
  for (int i = 0; i < MIN(s.count, 6); i++) IS(!strcmp(s.facts[i].label, want[i][0]) && (!want[i][1] || !strcmp(s.facts[i].value, want[i][1])), "%s: %s", s.facts[i].label, s.facts[i].value);
  IS(s.placed && fabs(s.lat + 33.85678) < 1e-4 && fabs(s.lon - 151.21531) < 1e-4, "%f %f", s.lat, s.lon);
  IS(s.all_count >= 14, "%d", s.all_count);
  s = picture_says(in(@"canon.jpg"), &arena);
  IS(s.count == 4 && !strcmp(s.facts[0].value, "Canon EOS R5") && !strcmp(s.facts[1].value, "RF24-70mm f/2.8L IS USM") && !strcmp(s.facts[2].value, "2 s · ƒ/8 · 50 mm") && !strcmp(s.facts[3].value, "1.8.1"), "%s | %s | %s", s.facts[0].value, s.facts[1].value, s.facts[2].value);
  s = picture_says(in(@"small.jpg"), &arena);
  IS(!s.count && !s.placed);

  // Rid of it, its pixels are the same bytes, and it still stands upright.
  for (NSString *name in @[@"phone.jpg", @"phone.heic"]) {
    IS(picture_strip(in(name), NULL)), IS(picture_strip(in(name), in(@"bare")));
    s = picture_says(in(@"bare"), &arena);
    IS(!s.count && !s.placed, "%s still says %d: %s", name.UTF8String, s.count, s.count ? s.facts[0].value : "");
    IS(picture_read(in(@"bare"), &p) && p.h > p.w, "%dx%d", p.w, p.h);
    CGImageSourceRef a = CGImageSourceCreateWithURL((__bridge CFURLRef)[NSURL fileURLWithPath:@(in(name))], NULL), b = CGImageSourceCreateWithURL((__bridge CFURLRef)[NSURL fileURLWithPath:@(in(@"bare"))], NULL);
    CGImageRef x = CGImageSourceCreateImageAtIndex(a, 0, NULL), y = CGImageSourceCreateImageAtIndex(b, 0, NULL);
    NSData *m = CFBridgingRelease(CGDataProviderCopyData(CGImageGetDataProvider(x))), *n = CFBridgingRelease(CGDataProviderCopyData(CGImageGetDataProvider(y)));
    IS([m isEqual:n]);
    CFRelease(a), CFRelease(b), CGImageRelease(x), CGImageRelease(y);
  }
  IS(!picture_strip(in(@"moves.gif"), NULL) || picture_strip(in(@"moves.gif"), in(@"bare")));
  int w, h;
  IS(picture_make(in(@"phone.jpg"), PHOTO_SIDE, MADE_AVIF, AVIF_QUALITY, in(@"o.avif"), &w, &h) && w == 1920 && h == 2560, "%dx%d", w, h);
  IS(picture_read(in(@"o.avif"), &p) && p.w == 1920 && p.h == 2560 && !strcmp(p.mime, "image/avif"));
  s = picture_says(in(@"o.avif"), &arena);
  IS(!s.placed && !s.count, "%d", s.count);
  aza_arena_free(&arena);

  size_t n = 0;
  Mapped m = mapped(in(@"clear.png"));
  uint8_t *small = media_shrink(m.at, m.length, &n);
  IS(small && n > 8 && !memcmp(small, "\x89PNG", 4));
  free(small), unmapped(m);
  m = mapped(in(@"phone.jpg")), small = media_shrink(m.at, m.length, &n);
  IS(small && n && small[0] == 0xff && n < 40000, "%zu", n);
  free(small), unmapped(m);
  IS(!media_shrink((const uint8_t *)"nothing", 7, &n));
}

static Attachment *got[8];
static int got_n;
static void takes(void *of, Attachment *a) { got[(intptr_t)of] = a, got_n++; }
static Attachment *attach(NSString *name) {
  int n = got_n;
  attach_file(in(name), name.UTF8String, false, takes, (void *)0);
  IS(until(^bool { return got_n > n; }, 10));
  return got[0];
}
static char why[256];
static int went;
static void goes(void *of, const char *problem) { (void)of, strlcpy(why, problem ?: "", sizeof why), went++; }
static NSDictionary *sends_(Attachment *a, bool bridged, int64_t limit) {
  int n = went;
  NSUInteger before = outbox.count;
  az_lock();
  attach_send(a, "!r:s", NULL, "$reply", "look", (const char *const[][2]){{":box:", "mxc://a/b"}}, 1, bridged, limit, goes, NULL);
  az_unlock();
  IS(until(^bool { return went > n; }, 240));
  return outbox.count > before ? outbox.lastObject : nil;
}
static void lets_go(Attachment *a) { az_lock(), attach_free(a), az_unlock(); }
static int left_behind(void) { return (int)[NSFileManager.defaultManager contentsOfDirectoryAtPath:[@(file_folder()) stringByAppendingPathComponent:@"attach"] error:NULL].count; }

static void of_attachments(void) {
  Attachment *a = attach(@"phone.jpg");
  IS(a && a->kind == ATTACH_IMAGE && a->w == 3024 && a->h == 4032 && !a->original && a->can_strip && a->placed && a->fact_count == 6);
  IS(!strcmp(a->small_name, "phone.avif") && a->small_w == 1920 && a->small_h == 2560 && !a->small_bytes);
  IS(!aza_exists([[@(a->path) stringByDeletingLastPathComponent] stringByAppendingPathComponent:@".small.avif"].UTF8String), "nothing is made before it is asked for");
  az_lock(), attach_make_small(a), az_unlock();
  IS(until(^bool { return a->small_bytes > 0; }, 20));
  AzWanted w = {};
  attach_find(a->id, 300, &w);
  IS(w.times == 1 && (int64_t)w.length == a->bytes);
  NSDictionary *m = sends_(a, false, 0);
  IS([m[@"filename"] isEqual:@"phone.avif"] && [m[@"mimetype"] isEqual:@"image/avif"] && [m[@"width"] isEqual:@1920] && [m[@"height"] isEqual:@2560] && [m[@"kind"] isEqual:@"image"], "%s", [m description].UTF8String);
  IS([m[@"bytes"] length] == (NSUInteger)a->small_bytes);
  IS([m[@"thumbnail"] isEqual:(@{@"mimetype": @"image/jpeg", @"width": @768, @"height": @1024})] && [m[@"small"] length] > 1000, "%s", [m[@"thumbnail"] description].UTF8String);
  IS([m[@"blurhash"] hasPrefix:@"24x32 "], "%s", [m[@"blurhash"] description].UTF8String);
  IS([m[@"localId"] isEqual:@(a->id)] && [m[@"replyTo"] isEqual:@"$reply"] && [m[@"caption"] isEqual:@"look"] && [m[@"mentions"] isEqual:NSNull.null] && [m[@"emotes"][@":box:"] isEqual:@"mxc://a/b"] && !m[@"threadRoot"]);
  a->mentions = "{\"userIds\":[\"@m:s\"],\"room\":false}";
  m = sends_(a, true, 0);
  IS([m[@"mimetype"] isEqual:@"image/jpeg"] && [m[@"filename"] isEqual:@"phone.jpg"] && [m[@"width"] isEqual:@1920] && [m[@"mentions"][@"userIds"][0] isEqual:@"@m:s"], "%s", [m description].UTF8String);
  a->original = true;
  m = sends_(a, false, 0);
  IS((int64_t)[m[@"bytes"] length] == a->bytes && [m[@"width"] isEqual:@3024]);
  a->strip = true;
  m = sends_(a, false, 0);
  [m[@"bytes"] writeToFile:@(in(@"went.jpg")) atomically:NO];
  AzaArena arena = {};
  Says s = picture_says(in(@"went.jpg"), &arena);
  IS([m[@"filename"] isEqual:@"phone.jpg"] && !s.placed && !s.count);
  aza_arena_free(&arena);
  IS(!sends_(a, false, 1000000) && !strcmp(why, "phone.jpg exceeds the server’s 977 KB upload limit."), "%s", why);
  refuse = "No room for it";
  sends_(a, false, 0), IS(!strcmp(why, "No room for it")), refuse = NULL;
  lets_go(a);

  a = attach(@"moves.gif");
  IS(a->kind == ATTACH_IMAGE && a->original && !a->small_name);
  m = sends_(a, true, 0);
  IS([m[@"mimetype"] isEqual:@"image/gif"] && !m[@"thumbnail"] && m[@"blurhash"]);
  lets_go(a);
  a = attach(@"small.jpg");
  m = sends_(a, false, 0), IS(!m[@"thumbnail"] && m[@"blurhash"]);
  lets_go(a);
  a = attach(@"a.svg"), IS(a->kind == ATTACH_FILE && !strcmp(a->mime, "image/svg+xml")), lets_go(a);
  a = attach(@"not.jpg"), IS(a->kind == ATTACH_FILE), lets_go(a);
  IS(!attach(@"nowhere.txt"));

  a = attach(@"plays.mp4");
  IS(a->kind == ATTACH_VIDEO && a->w == 1280 && a->h == 720 && llabs(a->lasts - 1000) < 64 && !a->small_name, "%dx%d %lld", a->w, a->h, a->lasts);
  m = sends_(a, false, 0);
  IS((int64_t)[m[@"bytes"] length] == a->bytes && [m[@"mimetype"] isEqual:@"video/mp4"] && [m[@"thumbnail"] isEqual:(@{@"mimetype": @"image/jpeg", @"width": @800, @"height": @450})], "%s", [m[@"thumbnail"] description].UTF8String);
  lets_go(a);
  a = attach(@"turned.mov");
  IS(a->w == 540 && a->h == 960 && a->small_name);
  m = sends_(a, true, 0), IS((int64_t)[m[@"bytes"] length] == a->bytes && [m[@"filename"] isEqual:@"turned.mov"]);
  m = sends_(a, false, 0);
  IS([m[@"filename"] isEqual:@"turned.mp4"] && (int64_t)[m[@"bytes"] length] < a->bytes && [m[@"width"] isEqual:@540] && [m[@"height"] isEqual:@960], "%lu of %lld", [m[@"bytes"] length], a->bytes);
  [m[@"bytes"] writeToFile:@(in(@"went.mp4")) atomically:NO];
  Filmed f;
  int sw, sh;
  IS(film_read(in(@"went.mp4"), "went.mp4", &f, in(@"went.jpg"), &sw, &sh) && f.w == 540 && f.h == 960 && llabs(f.lasts - 1000) < 64, "%dx%d %lld", f.w, f.h, f.lasts);
  // As AV1, out while it's made: handed over at once, and whole by the time it's read to its end.
  films_grow = true, m = sends_(a, false, 0), films_grow = false;
  IS([m[@"filename"] isEqual:@"turned.mp4"] && [m[@"bytes"] length] > 4096 && [m[@"width"] isEqual:@540] && [m[@"height"] isEqual:@960], "%lu", [m[@"bytes"] length]);
  [m[@"bytes"] writeToFile:@(in(@"grew.mp4")) atomically:NO];
  IS(film_read(in(@"grew.mp4"), "grew.mp4", &f, in(@"grew.jpg"), &sw, &sh) && f.w == 540 && f.h == 960 && llabs(f.lasts - 1000) < 64 && sw, "%dx%d %lld", f.w, f.h, f.lasts);
  // Deleted while it is made ready: nothing of it is handed over.
  int n = went;
  NSUInteger given = outbox.count;
  az_lock(), attach_send(a, "!r:s", NULL, NULL, NULL, NULL, 0, true, 0, goes, NULL), a->unwanted = true, az_unlock();
  IS(until(^bool { return went > n; }, 60) && !*why && outbox.count == given);
  a->unwanted = false;
  // Let go of while it is still being sent: it goes all the same.
  n = went;
  az_lock(), attach_send(a, "!r:s", "$root", NULL, NULL, NULL, 0, true, 0, goes, NULL), attach_free(a), az_unlock();
  IS(until(^bool { return went > n; }, 60) && !*why && [outbox.lastObject[@"threadRoot"] isEqual:@"$root"]);

  Mapped raw = mapped(in(@"small.jpg"));
  n = got_n;
  attach_bytes(raw.at, raw.length, NULL, takes, (void *)0), unmapped(raw);
  IS(until(^bool { return got_n > n; }, 5) && got[0] && got[0]->w == 640 && strstr(got[0]->name, "photo.jp"), "%s", got[0] ? got[0]->name : "");
  lets_go(got[0]);
  // In the order they were picked in.
  n = got_n;
  for (int i = 0; i < 4; i++) attach_file(in(i & 1 ? @"small.jpg" : @"phone.heic"), NULL, false, takes, (void *)(intptr_t)i);
  IS(until(^bool { return got_n == n + 4; }, 10));
  for (int i = 0; i < 4; i++) IS(!strcmp(got[i]->name, i & 1 ? "small.jpg" : "phone.heic")), lets_go(got[i]);
  IS(until(^bool { return !left_behind(); }, 5), "%d left behind", left_behind());
  IS(!busy_now, "%d", busy_now);
}

static AzWanted find(const char *key, int pixels) {
  __block AzWanted w = {};
  AzWanted *p = &w;
  *asked = 0;
  az_photo_find(key, pixels, p);
  IS(until(^bool { return p->times > 0; }, 5), "%s", key);
  usleep(2000);
  IS(p->times == 1, "%s answered %d times", key, (int)p->times);
  return w;
}
static MediaFile *file_got;
static int files_got;
static void takes_file(void *of, const char *problem, MediaFile *f) { (void)of, (void)problem, files_got++, media_file_drop(file_got), file_got = f; }

static void of_names(void) {
  media_start();
  IS(until(^bool { return allowed >= 0; }, 5));
  AzWanted w;
#define ASKS(key, pixels, what_, sure_, asks) w = find(key, pixels), IS(!strcmp(w.what, what_) && w.sure == sure_ && !strcmp(asked, asks), "%s: %s %d, asked %s", key, w.what, w.sure, asked)
  ASKS("face:mxc://s/200/200", 100, "bytes", false, "128 ");
  ASKS("face:mxc://s/200/200", 900, "bytes", false, "1024 ");
  ASKS("face:https://x", 100, "none", true, "");
  ASKS("emote:mxc://s/200/200", 54, "bytes", false, "64a ");
  ASKS("media:mxc://s/200/200", 840, "bytes", false, "1024 ");
  ASKS("media:mxc://s/200/200", 1025, "bytes", false, "2048 ");
  ASKS("media:mxc://s/415/200", 840, "bytes", false, "1024 0 ");
  ASKS("media:mxc://s/201/200", 840, "bytes", false, "1024 0 ");
  ASKS("media:mxc://s/404/404", 840, "none", true, "1024 0 ");
  ASKS("media:mxc://s/503/200", 840, "none", false, "1024 ");
  ASKS("media:mxc://s/429/200", 840, "none", false, "1024 ");
  ASKS("media:mxc://s/0/200", 840, "none", false, "1024 ");
  ASKS("whole:mxc://s/404/200", 840, "bytes", false, "0 ");
  ASKS("media:{\"file\":{\"url\":\"mxc://a/b\"}}", 840, "bytes", false, "0 ");
  ASKS("media:{\"local\":\"x\"}", 840, "bytes", false, "0 ");
  ASKS("media:{\"url\":\"mxc://a/b\"}", 840, "bytes", false, "1024 ");
  ASKS("still:{\"url\":\"here\"}", 300, "bytes", false, "");
  ASKS("still:{\"url\":\"gone\"}", 300, "none", false, "");
  ASKS("nonsense", 300, "none", true, "");
  ASKS("map:200,0", 300, "none", true, "");
  az_lock(), media_again("whole:mxc://s/200/200"), az_unlock();
  ASKS("whole:mxc://s/200/200", 840, "bytes", false, "0! ");
  ASKS("whole:mxc://s/200/200", 840, "bytes", false, "0 ");
  char key[512];
  snprintf(key, sizeof key, "file:%s", in(@"small.jpg"));
  ASKS(key, 100, "bytes", false, "");
  ASKS("file:/nowhere/at/all", 100, "none", true, "");
  Attachment *a = attach(@"small.jpg");
  snprintf(key, sizeof key, "media:attach:%s", a->id), ASKS(key, 100, "bytes", false, "");
  snprintf(key, sizeof key, "attach:%s", a->id), ASKS(key, 100, "bytes", false, "");
  media_file(key, "small.jpg", NULL, false, takes_file, NULL);
  IS(until(^bool { return files_got == 1; }, 5) && file_got && aza_file_size(media_file_path(file_got)) == a->bytes);
  lets_go(a);
  ASKS(key, 100, "none", true, "");

  // What was asked for one account isn't given to the next.
  hold_back = 1, held_back = [NSMutableArray new];
  AzWanted late = {};
  az_photo_find("media:mxc://s/200/200", 300, &late);
  az_lock(), on_end(), az_unlock();
  IS(gone_n == 1);
  held_back[0](), hold_back = 0;
  IS(!strcmp(late.what, "none") && !late.sure);

  // A file is fetched once for all who ask, is there while it is held, under a name it may have, and goes after that.
  media_file_drop(file_got), file_got = NULL, *asked = 0, files_got = 0;
  media_file("mxc://s/200/200", "../../etc/a photo", "image/png", false, takes_file, NULL), media_file("mxc://s/200/200", "x", NULL, false, takes_file, NULL);
  IS(until(^bool { return files_got == 2; }, 5) && file_got && !strcmp(asked, "0 "), "%s", asked);
  NSString *path = @(media_file_path(file_got));
  IS([path.lastPathComponent isEqual:@"a photo.jpeg"] || [path.lastPathComponent isEqual:@"a photo.jpg"], "%s", path.UTF8String);
  IS(aza_exists(path.UTF8String));
  media_file_drop(file_got), file_got = NULL;
  IS(until(^bool { return !aza_exists(path.UTF8String); }, 5));
  media_file("mxc://s/200/404", "x", NULL, false, takes_file, NULL);
  IS(until(^bool { return files_got == 3; }, 5) && !file_got);
  IS(!bytes_out, "%d answers never let go of", (int)bytes_out);
}

static bool loads_tracks(AVURLAsset *a, double most) {
  __block int n = -1;
  [a loadTracksWithMediaType:AVMediaTypeVideo completionHandler:^(NSArray *all, NSError *e) { (void)e; n = (int)all.count; }];
  until(^bool { return n >= 0; }, most);
  return n > 0;
}
static void of_films(void) {
  media_start();
  az_lock();
  MediaFile *f = media_film("mxc://s/film", "a film.mp4", "video/mp4", false);
  az_unlock();
  IS(!strncmp(media_film_key(f), "coming:", 7) && !media_film_coming(f).whole);
  IS(until(^bool { return *film.path != 0; }, 20));
  arrive(.6);
  IS(media_film_coming(f).so_far && media_film_coming(f).so_far < media_film_coming(f).length);
  @autoreleasepool {                                          // whoever plays it has let go of it after this
    AVURLAsset *a = az_film_asset(@(media_film_key(f)));
    IS(a && loads_tracks(a, 60), "it can't be read before all of it is here");
    AVAssetImageGenerator *g = [AVAssetImageGenerator assetImageGeneratorWithAsset:a];
    __block int seen = 0;
    [g generateCGImageAsynchronouslyForTime:kCMTimeZero completionHandler:^(CGImageRef i, CMTime at, NSError *e) { (void)at, (void)e; seen = i ? 1 : 2; }];
    IS(until(^bool { return seen; }, 60) && seen == 1, "no picture of it");
  }
  files_got = 0;
  media_file("mxc://s/film", "x", "video/mp4", false, takes_file, NULL);   // to be saved: it waits for the same one
  arrive(1);
  IS(until(^bool { return files_got == 1; }, 20) && file_got == f && media_film_coming(f).whole);
  IS(!strcmp(media_film_key(f), media_file_path(f)) && !film.cancelled);
  NSString *whole = @(media_file_path(f));
  media_file_drop(file_got), file_got = NULL, media_file_drop(f);
  IS(until(^bool { return !aza_exists(whole.UTF8String); }, 60), "it stays though nobody has it");
  // Let go of before it is here, it is given up, and nothing of it stays.
  *film.path = 0;
  az_lock(), f = media_film("mxc://s/another", "a film.mp4", "video/mp4", false), az_unlock();
  IS(until(^bool { return *film.path != 0; }, 20));
  arrive(.3);
  NSString *path = @(film.path);
  media_file_drop(f);
  IS(film.cancelled == 1 && until(^bool { return !aza_exists(path.UTF8String); }, 20));
  IS(!az_film_asset(@"coming:0x1") && !az_film_asset(@"/a/file.mp4"));
}

// A system that never answers, as this Mac's sound once did for minutes: nobody who draws may wait with it.
static dispatch_semaphore_t never;
static bool deaf;
static id (*opens_)(id, SEL, NSURL *, NSError **);
static id opens_never(id me, SEL s, NSURL *u, NSError **e) {
  if (deaf) dispatch_semaphore_wait(never, DISPATCH_TIME_FOREVER);
  return opens_(me, s, u, e);
}
static void of_silence(void) {
  never = dispatch_semaphore_create(0), deaf = true;
  Method m = class_getInstanceMethod(AVAudioPlayer.class, @selector(initWithContentsOfURL:error:));
  opens_ = (typeof(opens_))method_setImplementation(m, (IMP)opens_never);
  double from = CFAbsoluteTimeGetCurrent(), worst = 0;
  for (int i = 0; i < 256; i++) {
    double t = CFAbsoluteTimeGetCurrent();
    az_lock();
    const char *one = i / 64 & 1 ? "mxc://s/200/200" : "mxc://s/200/201";
    if (i % 32 == 0) voice_play(one, "!r:s", "$a");
    if (i % 32 == 9) voice_seek(one, .5);
    if (i % 32 == 17) voice_speed(1.5f);
    if (i % 32 == 25) voice_pause();
    voice_now(), voice_left(one), voice_made();
    az_unlock();
    worst = fmax(worst, CFAbsoluteTimeGetCurrent() - t);
    usleep(2000);
  }
  IS(worst < .25 && CFAbsoluteTimeGetCurrent() - from < 8, "%.3f s", worst);
  IS(!voice_now().ready, "it can't be");
  deaf = false;
  for (int i = 0; i < 16; i++) dispatch_semaphore_signal(never);
  az_lock(), voice_play("mxc://s/200/200", "!r:s", "$a"), az_unlock();   // and as it answers again all goes on
  IS(until(^bool { return !voice_now().source || !voice_now().playing || voice_now().ready; }, 10));
}

static void of_voices(void) {
  // A tone, written, read by the system, and as long as it was, to the sample.
  float *s = malloc(sizeof(float) * 100000);
  for (int i = 0; i < 100000; i++) s[i] = .5f * sinf(2 * PI * (200 + i * .006f) * i / 48000.f);   // rising: no part of it is like another
  Ogg *o = ogg_new(in(@"tone.ogg"));
  IS(o);
  for (int at = 0; at < 100000; at += 1777) ogg_hear(o, s + at, MIN(1777, 100000 - at));
  IS(ogg_end(o));
  AVAudioFile *f = [[AVAudioFile alloc] initForReading:[NSURL fileURLWithPath:@(in(@"tone.ogg"))] error:NULL];
  IS(f && f.length == 100000, "%lld", f.length);
  AVAudioPCMBuffer *b = [[AVAudioPCMBuffer alloc] initWithPCMFormat:f.processingFormat frameCapacity:200000];
  IS([f readIntoBuffer:b error:NULL] && b.frameLength > 90000, "%u", b.frameLength);
  double best = 0;                                            // how alike the two are where they fit best: a wrong count of what comes first would shift them
  int shift = 0;
  for (int d = -200; d <= 200; d++) {
    double xy = 0, xx = 0, yy = 0;
    for (int i = 20000; i < 40000 && b; i++) xy += s[i] * b.floatChannelData[0][i + d], xx += s[i] * s[i], yy += b.floatChannelData[0][i + d] * b.floatChannelData[0][i + d];
    if (xy / sqrt(xx * yy + 1e-9) > best) best = xy / sqrt(xx * yy + 1e-9), shift = d;
  }
  IS(best > .99 && abs(shift) <= 4, "%.4f, %d off", best, shift);
  struct stat st;
  stat(in(@"tone.ogg"), &st);
  printf("  a voice of %.1f s is %lld bytes, %.0f kbit/s\n", 100000 / 48000., st.st_size, st.st_size * 8 / (100000 / 48.));
  free(s);

  int n = got_n;
  az_lock(), voice_record(), az_unlock();
  IS(until(^bool { return voice_made().wave_count >= 12; }, 5) && voice_made().on);
  az_lock(), voice_record_end(true, takes, (void *)0), az_unlock();
  IS(until(^bool { return got_n > n; }, 5) && got[0] && got[0]->kind == ATTACH_VOICE && got[0]->lasts >= 700 && got[0]->wave_count >= 12);
  Attachment *a = got[0];
  int most = 0;
  for (int i = 0; i < a->wave_count; i++) most = MAX(most, a->wave[i]);
  IS(most == 255);
  NSDictionary *m = sends_(a, false, 0);
  IS([m[@"kind"] isEqual:@"voice"] && [m[@"mimetype"] isEqual:@"audio/ogg"] && [m[@"waveform"] count] == (NSUInteger)a->wave_count && [[m[@"waveform"] valueForKeyPath:@"@max.self"] isEqual:@1024] && [m[@"durationMs"] longLongValue] == a->lasts, "%s", [m description].UTF8String);

  // It plays, stands where it is put, keeps its speed, and the next of the chat goes on by itself.
  char source[64];
  snprintf(source, sizeof source, "attach:%s", a->id);
  for (int i = 0; i < 4; i++) {
    items[i] = (Item){.m = {.event = (const char *[]){"$a", "$b", "$c", "$d"}[i], .said = i == 1 ? SAID_TEXT : SAID_VOICE, .media.source = source}};
    line_of[i] = (Line){.kind = LINE_MESSAGE, .item = &items[i]}, rows_[i][0] = &line_of[i];
  }
  az_lock(), voice_play(source, "!r:s", "$a"), az_unlock();
  IS(until(^bool { return voice_now().ready; }, 5) && voice_now().playing && fabs(voice_now().length * 1000 - a->lasts) < 30, "%f", voice_now().length);
  az_lock(), voice_pause(), voice_seek(source, .5), az_unlock();
  double half = voice_now().at;
  usleep(50000);
  IS(!voice_now().playing && voice_now().at == half && fabs(voice_left(source) - .5) < .01);
  az_lock(), voice_speed(2), voice_play(source, "!r:s", "$a"), az_unlock();
  IS(!strcmp(kept, "2") && voice_now().speed == 2);
  IS(until(^bool { return !voice_now().source; }, 8), "it goes on for ever");
  IS(!*said, "%s", said);
  az_lock(), voice_play("mxc://s/200/404", "!r:s", "$z"), az_unlock();
  IS(until(^bool { return !voice_now().source; }, 5) && strstr(said, "voice message"));
  lets_go(a);
  az_lock(), voice_record(), voice_record_end(false, takes, (void *)0), az_unlock();
  IS(until(^bool { return got_n > n + 1; }, 5) && !got[0]);
}

static void sizes(const char *path) {                         // as the Swift before prints them
  NSString *name = @(path).lastPathComponent;
  int w, h;
  Pictured p;
  if (picture_read(path, &p)) {
    if (picture_make(path, PHOTO_SIDE, MADE_AVIF, AVIF_QUALITY, in(@"s"), &w, &h)) printf("%s avif %dx%d %lld\n", name.UTF8String, w, h, aza_file_size(in(@"s")));
    if (picture_make(path, PHOTO_SIDE, MADE_JPEG, JPEG_QUALITY, in(@"s"), &w, &h)) printf("%s jpeg %dx%d %lld\n", name.UTF8String, w, h, aza_file_size(in(@"s")));
    if (picture_make(path, SMALL_SIDE, MADE_JPEG, SMALL_QUALITY, in(@"s"), &w, &h)) printf("%s small %dx%d %lld\n", name.UTF8String, w, h, aza_file_size(in(@"s")));
    if (picture_strip(path, in(@"s"))) printf("%s bare %lld\n", name.UTF8String, aza_file_size(in(@"s")));
    else printf("%s bare no\n", name.UTF8String);
    return;
  }
  char problem[256];
  double t = CFAbsoluteTimeGetCurrent();
  if (film_make(path, in(@"s.mp4"), &w, &h, NULL, NULL, problem)) printf("%s film %dx%d %lld\n", name.UTF8String, w, h, aza_file_size(in(@"s.mp4")));
  else printf("%s film no: %s\n", name.UTF8String, problem);
  fprintf(stderr, "  %.2f s\n", CFAbsoluteTimeGetCurrent() - t);
}

int main(int n, char **v) {
  setvbuf(stdout, NULL, _IOLBF, 0);
  @autoreleasepool {
    dir = n > 2 && !strcmp(v[1], "make") ? @(v[2]) : [NSTemporaryDirectory() stringByAppendingPathComponent:[@"media_test" stringByAppendingPathComponent:NSUUID.UUID.UUIDString]];
    [NSFileManager.defaultManager createDirectoryAtPath:dir withIntermediateDirectories:YES attributes:nil error:NULL];
    outbox = [NSMutableArray new];
    if (n > 2 && !strcmp(v[1], "make")) return makes(true, true), 0;
    if (n > 2 && !strcmp(v[1], "map")) {                      // by hand only: asks Apple's Maps. "-33.8568,151.2153"
      media_start();
      char key[128];
      snprintf(key, sizeof key, "map:%s", v[2]);
      __block AzWanted w = {};
      az_photo_find(key, 1110, &w);
      until(^bool { return w.times > 0; }, 30);
      return printf("%s %dx%d\n", w.what, w.w, w.h), 0;
    }
    if (n > 2 && !strcmp(v[1], "sizes")) {
      for (int i = 2; i < n; i++) sizes(v[i]);
      return aza_remove_tree(dir.UTF8String), 0;
    }
    // Each stands by itself: media_test.sh has them go at the same time.
    const struct { const char *name; void (*of)(void); } parts[] = {{"pictures", of_pictures}, {"attachments", of_attachments}, {"names", of_names}, {"films", of_films}, {"voices", of_voices}, {"silence", of_silence}};
    for (int i = 0; i < 6; i++)
      if (n < 2 || !strcmp(v[1], parts[i].name)) puts(parts[i].name), makes(i < 2, i == 1 || i == 3), parts[i].of();
    aza_remove_tree(dir.UTF8String);
    printf("%d wrong\n", wrong);
    return wrong > 0;
  }
}
#endif
