// Chat on this Mac without a window: the real core and interface on a made-up account (fake.c), drawn into pictures.
//   chat run OUT 'COMMAND; COMMAND; …'    goes through it as somebody would, see `commands` below. OUT is a folder for its pictures
//   chat shots OUT                        every screen, light and dark (shots.txt)
//   chat check viewer                    goes through the viewer and holds it to what it does
//   chat bench [emoji]                    what a frame costs while things move
//   chat robot [N]                        opens everything there is and holds it to what every app promises
//   chat play N [SEED]                    N random things a person could do, for the sanitizers to watch
#import "view.h"
#import "metal.h"
#import <ImageIO/ImageIO.h>
#import <QuartzCore/QuartzCore.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#include <mach/mach.h>
#define Rect AzRect
#include "app.h"
#include "robot.h"
#include "photo_host.h"
#undef Rect
#include "host_test.h"
#ifdef CHAT_REAL                                              // real.sh: a real engine and a real server, and the time on the wall
#include "yours.h"
#define fake_settle() ((void)0)
#define fake_signed_in false
#define PACE() usleep(7600)
#else
#include "fake.h"
#define PACE() ((void)0)
#endif

static id<MTLDevice> dev;
static id<MTLCommandQueue> queue;
static AzGpu *gpu;
static AzApp app;
static float W = 402, H = 874, K = 3, keyboard;
static double now = 1000;
static bool dark = true;
static NSString *out = @".";
static int wrong;

static AzRect safe(void) { return (AzRect){0, 59, W, H - 93}; }
static id<MTLTexture> target(MTLStorageMode mode) {
  static id<MTLTexture> kept[2];
  static float w, h, k;
  if (w != W || h != H || k != K) kept[0] = kept[1] = nil, w = W, h = H, k = K;
  int i = mode == MTLStorageModeShared;
  if (kept[i]) return kept[i];
  MTLTextureDescriptor *t = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:W * K height:H * K mipmapped:NO];
  t.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
  t.storageMode = mode;
  return kept[i] = [dev newTextureWithDescriptor:t];
}
// One frame as the host makes it: `cpu` is ours, in milliseconds, `gpu_ms` the GPU's.
static bool frame(float dt, bool show, id<MTLTexture> to, double *cpu, double *gpu_ms) {
  @autoreleasepool {
    now += dt;
    double t = clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID) / 1e9;                // ours alone: not what others do on this Mac
    az_lock();
    bool more = app.step(dt, now);
    az_begin(W, H, K, now);
    app.draw(W, H, K, now, safe());
    AzOut o = az_end();
    if (cpu) *cpu = (clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID) / 1e9 - t) * 1e3;
    if ((show || o.tile_count || o.atlas_dirty_to > o.atlas_dirty_from) && gpu) {   // new letters are told of once: a frame that has some is never thrown away
      id<MTLCommandBuffer> cb = [queue commandBuffer];
      while (!az_gpu_free(gpu, 1)) {}
      az_gpu_draw(gpu, cb, o, to ?: target(MTLStorageModePrivate));
      az_unlock();
      [cb commit];
      if (gpu_ms || to) [cb waitUntilCompleted];
      if (gpu_ms) *gpu_ms = (cb.GPUEndTime - cb.GPUStartTime) * 1e3;
    } else az_unlock();
    return more;
  }
}
static void run(double seconds) {                             // time passes; what the engine answers meanwhile is taken in
  for (int n = (int)ceil(seconds * 120); n > 0; n--) {
    frame(1 / 120.f, n == 1, nil, NULL, NULL), PACE();
    if (n % 16 == 1) fake_settle();
  }
}
static void rest(double most) {                               // until nothing moves
  for (int n = 0; n < most * 120; n++) {
    bool more = frame(1 / 120.f, false, nil, NULL, NULL);
    PACE();
    if (n % 16 == 0) fake_settle();
    if (!more && n > 24) break;
  }
  frame(1 / 120.f, true, nil, NULL, NULL);
}
static void draws_into(NSString *name);
static void save(NSString *name) {
  for (int i = 0; i < 24; i++) frame(1 / 120.f, true, nil, NULL, NULL), fake_settle(), usleep(4000);   // pictures come in from other threads
  draws_into(name);
}
static void draws_into(NSString *name) {                      // the next frame, as it is
  id<MTLTexture> t = target(MTLStorageModeShared);
  frame(1 / 120.f, true, t, NULL, NULL);
  size_t w = t.width, h = t.height;
  uint8_t *p = malloc(w * h * 4);
  [t getBytes:p bytesPerRow:w * 4 fromRegion:MTLRegionMake2D(0, 0, w, h) mipmapLevel:0];
  CGColorSpaceRef rgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
  CGContextRef c = CGBitmapContextCreate(p, w, h, 8, w * 4, rgb, (CGBitmapInfo)kCGImageAlphaNoneSkipFirst | kCGBitmapByteOrder32Little);
  CGImageRef image = CGBitmapContextCreateImage(c);
  [NSFileManager.defaultManager createDirectoryAtPath:out withIntermediateDirectories:YES attributes:nil error:NULL];
  CGImageDestinationRef d = CGImageDestinationCreateWithURL((__bridge CFURLRef)[NSURL fileURLWithPath:[NSString stringWithFormat:@"%@/%@.png", out, name]], (__bridge CFStringRef)UTTypePNG.identifier, 1, NULL);
  CGImageDestinationAddImage(d, image, NULL), CGImageDestinationFinalize(d);
  CFRelease(d), CGImageRelease(image), CGContextRelease(c), CGColorSpaceRelease(rgb), free(p);
}

static float at_x, at_y;                                      // where the finger is
static void touch(AzPhase phase, float x, float y) { at_x = x, at_y = y, az_lock(), app.touch(phase, x, y, now), az_unlock(); }
static const AzHot *named(const char *name, int nth) {        // whose name it is, or else begins with it, or has it in it
  frame(0, false, nil, NULL, NULL);
  int n;
  const AzHot *all = az_hots(&n);
  for (int how = 0; how < 3; how++)
    for (int i = n, k = nth; i-- > az_hots_above();) {
      const char *l = all[i].label;
      if (l && (how == 0 ? !strcmp(l, name) : how == 1 ? !strncmp(l, name, strlen(name)) : strstr(l, name) != NULL) && !k--) return &all[i];
    }
  return NULL;
}
static bool at(const char *what, float *x, float *y) {        // "120,400", or a name, or "name#2": the third of them from the end
  if (sscanf(what, "%f,%f", x, y) == 2) return true;
  char name[256];
  snprintf(name, sizeof name, "%s", what);
  char *mark = strrchr(name, '#');
  int nth = mark && mark[1] >= '0' && mark[1] <= '9' ? atoi(mark + 1) : 0;
  if (nth || (mark && mark[1] == '0')) *mark = 0;
  const AzHot *h = named(name, nth);
  if (!h && (!strcmp(name, "Close") || !strcmp(name, "Back"))) return az_lock(), az_back(), az_unlock(), rest(2), false;   // by hand it is a finger to the right
  if (!h) return printf("nothing here is called “%s”\n", what), wrong++, false;
  *x = h->r.x + h->r.w / 2, *y = h->r.y + h->r.h / 2;
  return true;
}
static void tap(float x, float y) { touch(AZ_TOUCH, x, y), run(.05), touch(AZ_UP, x, y); }
static void drag(float x, float y, float dx, float dy, float seconds, bool let_go) {
  int n = MAX(2, (int)(seconds * 120));
  touch(AZ_TOUCH, x, y);
  for (int i = 1; i <= n; i++) frame(1 / 120.f, false, nil, NULL, NULL), touch(AZ_MOVE, x + dx * i / n, y + dy * i / n);
  if (let_go) touch(AZ_UP, x + dx, y + dy);
}

static float keys(void) { return keyboard; }
float (*az_keyboard_stand_in)(void);                          // editor.c asks it where there is no keyboard; see `keys` below

static const char *commands =
    "size W H K | dark | light | text SCALE | rows | bubbles | go ROOM [EVENT] | thread ROOM ROOT | settings [PAGE] | info ROOM | back | wait S | rest | tap WHAT | touch WHAT (doesn't wait) | twice WHAT | hold WHAT [S] | drop | drag X Y DX DY S | pull … (not let go)\n"
    "type TEXT | keys HIGH | shot NAME | film NAME FRAMES EVERY | grows NAME FRAMES TEXT (each frame from when it is typed) | list (all that can be touched) | say ROOM WHO TEXT | as ROOM JSON | react ROOM BACK WHO KEY | typing ROOM WHO | offline | online | state TOPIC JSON | fail METHOD WORDS\n"
    "real S (as a clock on the wall has it: films) | sharp PIXELS KEY (a picture that is seen has come, and so large) | attach ROOM PATH | gives PATH PATH … (what the pickers, the camera and the last photos have) | pinch X Y SCALE | spread X Y SCALE (not let go)\n"
    "did (what the engine was asked) | asked WORDS (waits until it was) | still (Reduce Motion) | WHAT is a name, a name#n, or X,Y";
#ifdef CHAT_REAL
#include "real.inc"
#endif
static void attached(void *of, Attachment *a) {
  if (a) draft_attach(of, a);
  else printf("that file can't be read\n"), wrong++;
}
static void does(NSString *line) {
  NSArray<NSString *> *w = [line componentsSeparatedByString:@" "];
  const char *c = w[0].UTF8String;
  NSString *(^from)(NSUInteger) = ^(NSUInteger i) { return i < w.count ? [[w subarrayWithRange:NSMakeRange(i, w.count - i)] componentsJoinedByString:@" "] : @""; };
  float (^num)(NSUInteger) = ^(NSUInteger i) { return i < w.count ? w[i].floatValue : 0.f; };
  const char *rest_of = from(1).UTF8String;
  float x, y;
#define IS(s) (!strcmp(c, s))
  if (IS("size")) W = num(1), H = num(2), K = w.count > 3 ? num(3) : 3;
  else if (IS("dark") || IS("light")) dark = IS("dark"), az_lock(), looks_system(dark), az_unlock(), run(.4);
  else if (IS("text")) az_lock(), text_scale = num(1), az_unlock();
  else if (IS("rows") || IS("bubbles")) { az_lock(); Looks l = looks; l.rows = IS("rows"), looks_set(&l), az_unlock(), run(.1); }
  else if (IS("go")) az_lock(), go_chat(w[1].UTF8String, w.count > 2 ? w[2].UTF8String : NULL), az_unlock(), run(.1), rest(2);
  else if (IS("thread")) az_lock(), go_thread(w[1].UTF8String, w[2].UTF8String), az_unlock(), rest(2);
  else if (IS("settings")) az_lock(), open_settings(w.count > 1 ? w[1].UTF8String : NULL), az_unlock(), rest(2);
  else if (IS("info")) az_lock(), open_info(w[1].UTF8String), az_unlock(), rest(2);
  else if (IS("back")) az_lock(), az_back(), az_unlock(), rest(2);
  else if (IS("wait")) run(num(1));
  else if (IS("rest")) rest(4);
  else if (IS("field")) {                                     // the field of one line that is written in: where a phone lays its own over it, and whether it may
    frame(0, false, nil, NULL, NULL);
    const AzLine *l = az_line_now();
    printf("%s, kind %d: %s%s%s at %.1f %.1f, %.0f wide, seen %.0f %.0f %.0f %.0f\n", az_typing() ? az_typing_id() : "(none)", az_typing_kind(), l->drawn ? "drawn" : "not drawn", l->open ? ", open" : "", l->covered ? ", COVERED" : "", l->x, l->y, l->wide, l->cut.x, l->cut.y, l->cut.w, l->cut.h);
  }
  else if (IS("tap")) { if (at(rest_of, &x, &y)) tap(x, y), rest(2); }
  else if (IS("touch")) { if (at(rest_of, &x, &y)) tap(x, y); }   // and nothing after it: for a film
  else if (IS("twice")) { if (at(rest_of, &x, &y)) tap(x, y), run(.08), tap(x, y), run(.1); }
  else if (IS("hold")) { NSString *what = w.count > 2 && w.lastObject.floatValue > 0 ? [[w subarrayWithRange:NSMakeRange(1, w.count - 2)] componentsJoinedByString:@" "] : from(1); if (at(what.UTF8String, &x, &y)) touch(AZ_TOUCH, x, y), run(w.lastObject.floatValue > 0 ? w.lastObject.floatValue : .8); }
  else if (IS("drop")) touch(AZ_UP, at_x, at_y), rest(2);
  else if (IS("drag") || IS("pull")) drag(num(1), num(2), num(3), num(4), w.count > 5 ? num(5) : .2f, IS("drag"));
  else if (IS("type")) {
    az_lock();
    if (az_typing()) az_text_changed(rest_of);
    else if (az_editor_changed) for (const char *const *id = (const char *const[]){"write", "edit", NULL}; *id; id++) if (az_editor_has(*id)) az_editor_text(*id, rest_of, (int)strlen(rest_of), (int)strlen(rest_of)), az_editor_changed(*id, rest_of, (int)strlen(rest_of), (int)strlen(rest_of));
    az_unlock(), rest(1);
  } else if (IS("keys")) keyboard = num(1), rest(1);
  else if (IS("shot")) save(from(1));
  else if (IS("film")) for (int i = 0, n = (int)num(2); i < n; i++) {   // every so many frames, and nothing in between
    draws_into([NSString stringWithFormat:@"%@-%03d", w[1], i]);
    for (int k = 1; k < (int)num(3); k++) frame(1 / 120.f, false, nil, NULL, NULL);
    fake_settle();
  }
  else if (IS("list")) {
    frame(0, false, nil, NULL, NULL);
    int n;
    const AzHot *all = az_hots(&n);
    for (int i = az_hots_above(); i < n; i++) printf("%5d %4d  %4.0f %4.0f %4.0f %4.0f  %s\n", all[i].what, all[i].n, all[i].r.x, all[i].r.y, all[i].r.w, all[i].r.h, all[i].label ?: "(no name)");
  }
#ifdef CHAT_REAL
  else if (real_does(c, w, from)) {}
#else
  else if (IS("say")) fake_say(w[1].UTF8String, w[2].UTF8String, from(3).UTF8String), fake_settle(), run(.05);
  else if (IS("as")) fake_say_as(w[1].UTF8String, from(2).UTF8String), fake_settle(), run(.05);
  else if (IS("react")) fake_react(w[1].UTF8String, (int)num(2), w[3].UTF8String, w[4].UTF8String), fake_settle(), run(.05);
  else if (IS("typing")) fake_typing(w[1].UTF8String, w[2].UTF8String, true), fake_settle(), run(.05);
  else if (IS("offline") || IS("online")) fake_offline(IS("offline")), fake_settle(), run(.05);
  else if (IS("state")) fake_state(w[1].UTF8String, from(2).UTF8String), fake_settle(), run(.05);
  else if (IS("fail")) fake_fail(w[1].UTF8String, from(2).UTF8String);
  else if (IS("did")) printf("%s", fake_did), fake_did_clear();
  else if (IS("asked")) {                                     // what is made on other threads takes as long as the machine lets it
    for (int i = 0; i < 4096 && !strstr(fake_did, rest_of); i++) frame(1 / 120.f, false, nil, NULL, NULL), fake_settle(), usleep(8000);
    if (!strstr(fake_did, rest_of)) printf("the engine was never asked “%s”\n", rest_of), wrong++;
  }
#endif
  else if (IS("grows")) {                                     // NAME FRAMES TEXT: the field has it, and each frame from then on
    const char *t = from(3).UTF8String;
    int n = (int)strlen(t);
    az_lock(), az_editor_text("write", t, n, n), az_editor_changed("write", t, n, n), az_unlock();
    for (int i = 0; i < (int)num(2); i++) draws_into([NSString stringWithFormat:@"%@-%03d", w[1], i]);
  }
  else if (IS("still")) az_still = true;
  else if (IS("gives")) { for (host_gives_count = 0; host_gives_count + 1 < (int)w.count && host_gives_count < 16; host_gives_count++) host_gives[host_gives_count] = strdup(w[host_gives_count + 1].UTF8String); }
  else if (IS("real")) for (double until = CACurrentMediaTime() + num(1); CACurrentMediaTime() < until;) frame(1 / 60.f, true, nil, NULL, NULL), fake_settle(), [NSRunLoop.mainRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:1 / 60.]];
  else if (IS("sharp")) {                                     // what is drawn is as large as its place, and not the small one that stands there first
    for (int i = 0; i < 480 && photo_side(from(2).UTF8String) < (int)num(1); i++) frame(1 / 120.f, true, nil, NULL, NULL), fake_settle(), usleep(8000);
    int is = photo_side(from(2).UTF8String);
    if (is < (int)num(1)) printf("%s is drawn with %d pixels, and wants %d\n", from(2).UTF8String, is, (int)num(1)), wrong++;
  }
  else if (IS("attach")) az_lock(), attach_file(w[2].UTF8String, NULL, false, attached, draft(w[1].UTF8String, NULL)), az_unlock(), run(1), rest(2);
  else if (IS("pinch") || IS("spread")) {                     // two fingers at X Y, to SCALE; `pinch` lets go, `spread` doesn't
    for (int i = 0; i <= 12; i++) az_lock(), app.pinch(i ? AZ_MOVE : AZ_TOUCH, 1 + (num(3) - 1) * i / 12, num(1), num(2)), az_unlock(), run(1 / 120.);
    if (IS("pinch")) az_lock(), app.pinch(AZ_UP, num(3), num(1), num(2)), az_unlock(), rest(2);
  }
  else printf("“%s” isn’t one of:\n%s\n", c, commands), wrong++;
}
static void script(NSString *all) {
  for (NSString *part in [[all stringByReplacingOccurrencesOfString:@"\n" withString:@";"] componentsSeparatedByString:@";"]) {
    NSString *line = [part stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceCharacterSet];
    if (line.length && ![line hasPrefix:@"#"]) @autoreleasepool { does(line); }
  }
}

static void begin(void) {                                     // signed in, the chats there
  if (fake_signed_in) keychain_set("account", "{\"folder\":\"chat/made-up\",\"key\":\"AAECAwQFBgcICQoLDA0ODxAREhMUFRYXGBkaGxwdHh8=\"}");
  app = ui_open();
  az_lock();
  looks_system(dark);
  you_boot();
  az_unlock();
  for (int i = 0; i < 4096; i++) {                            // `now` is made up, the threads that open the account aren't: on a busy Mac they come later
    az_lock();
    bool opens = fake_signed_in && you()->are != YOU_READY && you()->are != YOU_FAILED;
    az_unlock();
    if (!opens) break;
    usleep(4000), frame(1 / 120.f, false, nil, NULL, NULL);
  }
  fake_settle(), run(.2), fake_settle(), rest(2);
}

// ---- what a frame costs

// What a hand does in the viewer, and what comes of it. FAKE_IMAGES has the engine's tests/words.mp4 beside the pictures: forty seconds, no sound, and words.
#ifndef CHAT_REAL                                              // these know the made-up account
#define HOLDS(what, ...) do { if (!(what)) wrong++, printf("%d: %s   ", __LINE__, #what), printf("" __VA_ARGS__), puts(""); } while (0)
static bool there(const char *name) { return named(name, 0) != NULL; }
static AzValue value_of(const char *name) {
  const AzHot *h = named(name, 0);
  return h ? app.value(h->what, h->n) : (AzValue){};
}
static double stands(void) {                                  // where the video is, in seconds
  int m = 0, s = 0;
  sscanf(value_of("Position").text, "%d:%d", &m, &s);
  return m * 60 + s;
}
static char seen_with[2][256];                                // what is looked for among all that is written, and what was
static void sees(const char *s, AzRect r, TextStyle t) { if (s && *seen_with[0] && !strncmp(s, seen_with[0], strlen(seen_with[0]))) snprintf(seen_with[1], sizeof seen_with[1], "%s", s); }
static const char *written_with(const char *begins) {
  snprintf(seen_with[0], sizeof seen_with[0], "%s", begins), *seen_with[1] = 0;
  void (*was)(const char *, AzRect, TextStyle) = az_text_seen;
  az_text_seen = sees;
  frame(0, false, nil, NULL, NULL);
  az_text_seen = was;
  return seen_with[1];
}
static void touched(const char *name) { float x, y; if (at(name, &x, &y)) tap(x, y), rest(2); }
static void viewer_check(void) {
  begin();
  az_lock(), go_chat("!math-general:example.org", NULL), az_unlock(), rest(2);
  touched("Open the photo");
  HOLDS(!strcmp(value_of("Photo from").text, "Photo 5 of 5") && value_of("Photo from").kind == AZ_SLIDER, "%s", value_of("Photo from").text);
  const AzHot *h = named("Photo from", 0);
  int what = h ? h->what : 0, n = h ? h->n : 0;
  for (int i = 0; i < 2; i++) az_lock(), app.nudge(what, n, -1), az_unlock(), rest(1);
  HOLDS(!strcmp(value_of("Photo from").text, "Photo 3 of 5") && named("Photo from", 0)->n == n, "%s", value_of("Photo from").text);
  for (int i = 0; i < 9; i++) az_lock(), app.nudge(what, n, 1), az_unlock(), rest(1);
  HOLDS(!strcmp(value_of("Photo from").text, "Photo 5 of 5"), "%s", value_of("Photo from").text);
  HOLDS(!there("Playback") && !there("AirPlay") && !app.actions(what, n, (const char *[4]){}, 4), "a photo has nothing of a video's");
  tap(360, 430), run(.05), tap(360, 430), rest(2);            // twice at a side: a photo is made larger
  HOLDS(!there("Share"));
  az_lock(), az_back(), az_unlock(), rest(2);

  fake_say_as("!quantum:example.org", "{\"who\":\"kai\",\"kind\":\"video\",\"file\":\"words.mp4\",\"source\":\"mxc://demo/words.mp4\",\"thumb\":\"mxc://demo/lorenz.png\",\"w\":64,\"h\":64,\"lasts\":40000}");
  az_lock(), go_chat("!quantum:example.org", NULL), az_unlock(), rest(2);
  if (there("Jump to the latest")) touched("Jump to the latest");
  else if (there("1 new message")) touched("1 new message");
  host_forget_all();
  touched("Open the video");
  HOLDS(strstr(host_did, "routes 1"), "%s", host_did);
  for (int i = 0; i < 40 && !strstr(value_of("Position").text, "0:40"); i++) does(@"real .25");
  HOLDS(strstr(value_of("Position").text, " of 0:40"), "%s", value_of("Position").text);
  touched("Pause");
  double from = stands();
  bool bars = there("Share");
  tap(360, 430), run(.05), tap(360, 430), does(@"real .3");
  HOLDS(fabs(stands() - from - 10) <= 1 && there("Share") == bars, "from %g to %g", from, stands());
  run(.8);
  tap(360, 430), run(.05), tap(360, 430), run(.05), tap(360, 430), does(@"real .3");   // a third touch goes on
  HOLDS(fabs(stands() - from - 30) <= 1, "from %g to %g", from, stands());
  run(.8);
  tap(40, 430), run(.05), tap(40, 430), does(@"real .3");
  HOLDS(fabs(stands() - from - 20) <= 1, "from %g to %g", from, stands());
  const char *does_[4];
  h = named("Video from", 0);
  HOLDS(h && app.actions(h->what, h->n, does_, 4) == 2 && !strcmp(does_[0], "10 seconds back"));
  if (h) az_lock(), app.acted(h->what, h->n, 0), az_unlock(), does(@"real .3");
  HOLDS(fabs(stands() - from - 10) <= 1, "from %g to %g", from, stands());
  run(.8);

  touched("Playback");                                        // its list: the speeds, and what it has several of
  HOLDS(there("Normal speed") && there("2×") && !there("Language: ") && there("Subtitles: Off") && !there("Sound off"));
  touched("1.5×");
  HOLDS(there("Playback, 1.5 times as fast"));
  touched("Playback"), touched("Normal speed");
  touched("Playback"), touched("Subtitles: ");
  HOLDS(there("Off") && there("English"));
  touched("English");
  touched("Play#0"), does(@"real 1.5");                       // the sentence that is said there, though it had begun before
  out = [NSString stringWithFormat:@"%@", @(getenv("OUT") ?: "/tmp/viewer_check")];
  char words[256] = "";
  for (int i = 0; i < 64 && !*words; i++) frame(1 / 60.f, true, nil, NULL, NULL), usleep(8000), snprintf(words, sizeof words, "%s", written_with("Words "));
  HOLDS(!strcmp(words, "Words 3"), "“%s” at %g", words, stands());
  save(@"words");
  if (!there("Position")) tap(200, 300), rest(1);
  from = stands();
  double t = CACurrentMediaTime();
  touch(AZ_TOUCH, 200, 430), run(.4);                         // held: twice as fast, until it is let go of
  double held = CACurrentMediaTime();
  does(@"real 4"), save(@"fast");
  double by = (stands() - from) / (CACurrentMediaTime() - t);
  touch(AZ_UP, 200, 430), run(.1);
  HOLDS(by > 1.5 && by < 2.4 && held - t < 2, "%.2f times", by);
  HOLDS(there("Share"), "letting go is no touch");

  HOLDS(!there("AirPlay"));                                   // only where there is a television
  host_television = true, host_forget_all(), rest(1);
  HOLDS(there("AirPlay") && there("Sound off") && strstr(host_did, "route button "), "%s", host_did);
  save(@"television");
  W = 320, H = 568, rest(1);
  HOLDS(there("AirPlay") && !there("Sound off"));
  touched("Playback");
  HOLDS(there("Sound off"));
  az_lock(), az_back(), az_unlock(), rest(1);
  W = 402, H = 874, host_forget_all();
  az_lock(), az_back(), az_unlock(), rest(2);
  HOLDS(strstr(host_did, "routes 0") && strstr(host_did, "route button 0 0 0"), "%s", host_did);
  printf("%d wrong\n", wrong);
}

static int by_size(const void *a, const void *b) { double x = *(const double *)a, y = *(const double *)b; return x < y ? -1 : x > y; }
static size_t memory(void) {
  task_vm_info_data_t info;
  mach_msg_type_number_t n = TASK_VM_INFO_COUNT;
  return task_info(mach_task_self(), TASK_VM_INFO, (task_info_t)&info, &n) ? 0 : info.phys_footprint >> 20;
}
static void bench(const char *name, int n, void (^each)(int i)) {
  double *cpu = calloc((size_t)n, 8), *g = calloc((size_t)n, 8);
  for (int i = 0; i < n; i++) each(i), frame(1 / 120.f, true, nil, &cpu[i], &g[i]);
  double worst = 0;
  for (int i = 0; i < n; i++) worst = MAX(worst, cpu[i]);
  qsort(cpu, (size_t)n, 8, by_size), qsort(g, (size_t)n, 8, by_size);
  printf("%-34s cpu %5.2f ms, 99%% %5.2f, worst %5.2f   gpu %5.2f ms, 99%% %5.2f   %3zu MB\n", name, cpu[n / 2], cpu[n * 99 / 100], worst, g[n / 2], g[n * 99 / 100], memory());
  free(cpu), free(g);
}
static void benches(void) {
  begin();
  bench("the chats, at rest", 240, ^(int i) {});
  bench("the chats, scrolling", 480, ^(int i) { if (i % 120 == 0) touch(AZ_TOUCH, 200, i % 240 ? 300 : 700); if (i % 120 < 30) touch(AZ_MOVE, 200, i % 240 < 120 ? 700 - (i % 120) * 14 : 300 + (i % 120) * 14); if (i % 120 == 30) touch(AZ_UP, 200, 300); });
  double t = CACurrentMediaTime(), first;
  az_lock(), go_chat(FAKE_LONG, NULL), az_unlock();
  frame(1 / 120.f, true, nil, NULL, NULL);
  first = CACurrentMediaTime() - t;
  printf("%-34s %.2f ms to its first frame\n", "a chat of five years, opened", first * 1e3);
  rest(2);
  bench("a chat, thrown upwards", 960, ^(int i) { if (i % 60 == 0) touch(AZ_TOUCH, 200, 250); if (i % 60 < 10) touch(AZ_MOVE, 200, 250 + (i % 60) * 45); if (i % 60 == 10) touch(AZ_UP, 200, 700); });
  bench("messages arriving", 480, ^(int i) { if (i % 60 == 0) fake_say(FAKE_LONG, "mira", "And another one, while it is looked at"); });
  az_lock(), go_chat("!math-general:example.org", NULL), az_unlock(), rest(2);
  bench("a chat of photographs", 480, ^(int i) { if (i % 60 == 0) touch(AZ_TOUCH, 200, i % 120 ? 700 : 250); if (i % 60 < 20) touch(AZ_MOVE, 200, i % 120 < 60 ? 250 + (i % 60) * 20 : 700 - (i % 60) * 20); if (i % 60 == 20) touch(AZ_UP, 200, 500); });
}

// The emoji: opened, thrown from end to end at the screen's own pace, and a letter typed. `missing`: frames in which some of what is seen wasn't there.
int photo_pending(void);
static void bench_emoji(void) {
  begin();
  az_lock(), go_chat("!paradoxes:example.org", NULL), az_unlock(), rest(1), usleep(500000);
  __block int missing = 0;
  double t = CACurrentMediaTime(), cpu = 0;
  az_lock(), open_emoji("!paradoxes:example.org", PICK_EMOJI, NULL, NULL), az_unlock();
  frame(1 / 120.f, true, nil, &cpu, NULL);
  printf("%-34s %.2f ms to its first frame, %d of its pictures missing\n", "the emoji, opened", (CACurrentMediaTime() - t) * 1e3, photo_pending());
  rest(1);
  void (^thrown)(int) = ^(int i) {
    missing += photo_pending() > 0;
    usleep(6000);
    int k = i % 40;
    if (k == 0) touch(AZ_TOUCH, 200, i < 320 ? 850 : 640);
    if (k < 8) touch(AZ_MOVE, 200, i < 320 ? 850 - k * 26 : 640 + k * 26);
    if (k == 8) touch(AZ_UP, 200, 700);
  };
  bench("the emoji, thrown, the first time", 640, thrown);
  printf("%-34s %d of 640 frames\n", "  something was missing in", missing), missing = 0;
  bench("the emoji, thrown again", 640, thrown);
  printf("%-34s %d of 640 frames\n", "  something was missing in", missing);
  const char *hots[] = {"Symbols & flags", "Food & drink", "Activities & objects", "Animals & nature"};
  missing = 0;
  for (int i = 0; i < 4; i++) { float x, y; if (at(hots[i], &x, &y)) tap(x, y); for (int k = 0; k < 40; k++) frame(1 / 120.f, true, nil, NULL, NULL), missing += photo_pending() > 0, usleep(6000); }
  printf("%-34s %d of 160 frames\n", "groups gone to, something missing", missing);
  float x, y;
  if (at("Search emoji", &x, &y)) tap(x, y);
  for (int i = 0; i < 40; i++) frame(1 / 120.f, true, nil, NULL, NULL), usleep(8000);   // the keyboard comes up
  static const char words[] = "birthday cake and party";
  int late = 0;
  double sum = 0, worst = 0;                                  // of this thread alone, whatever else the Mac is doing
  for (int i = 0; i < 92; i++) {
    char some[32];
    snprintf(some, sizeof some, "%.*s", i % 23 + 1, words);
    uint64_t from = clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID);
    az_lock(), az_text_changed(some), az_unlock();
    frame(1 / 120.f, false, nil, NULL, NULL);
    late += photo_pending();
    double ms = (double)(clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID) - from) / 1e6;
    sum += ms, worst = MAX(worst, ms);
    if (i == 0) printf("%-34s %.2f ms, %d of its pictures missing\n", "the emoji, the first letter", ms, late);
    usleep(16000);
  }
  printf("%-34s %.2f ms with the frame it is answered in, worst %.2f; %d pictures came later\n", "the emoji, a letter typed", sum / 92, worst, late);
}
static void viewer_bench(void) {
  begin();
  float x, y;
  az_lock(), go_chat("!math-general:example.org", NULL), az_unlock(), rest(2);
  if (!at("Open the photo", &x, &y)) return;
  touch(AZ_TOUCH, x, y), touch(AZ_UP, x, y);
  bench("the viewer, opening", 48, ^(int i) {});
  bench("the viewer, pulled about", 240, ^(int i) { if (!i) touch(AZ_TOUCH, 200, 400); touch(AZ_MOVE, 200 + 60 * sinf(i * .1f), 400 + 90 * fabsf(sinf(i * .07f))); });
  touch(AZ_GONE, 200, 400), rest(2);
  bench("the viewer, pinched", 240, ^(int i) { az_lock(), app.pinch(i ? AZ_MOVE : AZ_TOUCH, 1.5f + sinf(i * .05f) * .8f, 200, 430), az_unlock(); });
}

static double what_time(void) { return now; }
static void look(void) { frame(0, false, nil, NULL, NULL); }
static void fresh(void) { az_lock(); for (int i = 0; i < 32 && az_back(); i++) {} az_unlock(); rest(2); }
static bool plays(void) { return false; }
static bool wanders(int what) { return false; }
static bool leaves(const char *label) { return false; }
static bool silent(int what) { return what == IN_VIEWER; }      // the picture itself
static AzApp bare;                                            // as the phone's view does it: whatever a hand does has the lock
static void locked_touch(AzPhase phase, float x, float y, double t) { az_lock(), bare.touch(phase, x, y, t), az_unlock(); }
static bool locked_step(float dt, double t) { az_lock(); bool more = bare.step(dt, t); return az_unlock(), more; }
static bool locked_key(int key, bool command) { az_lock(); bool its = bare.key && bare.key(key, command); return az_unlock(), its; }
static void locked_wheel(AzWheel how, float dx, float dy, float x, float y) { az_lock(), bare.wheel(how, dx, dy, x, y), az_unlock(); }
static int robot(int steps, int only) {                       // only: one of the three sizes, so that they can go side by side
  int bad = 0;
  begin();
  bare = app;
  AzApp its = app;
  its.touch = locked_touch, its.step = locked_step, its.key = locked_key, its.wheel = locked_wheel;
  for (int i = 0; i < 3; i++) {
    if (only >= 0 && i != only) continue;
    W = (float[]){402, 320, 440}[i], H = (float[]){874, 568, 956}[i];
    bad += az_robot(&(AzRobot){.app = its, .w = W, .h = H, .run = run, .look = look, .now = what_time, .fresh = fresh, .plays = plays, .wanders = wanders, .leaves = leaves, .silent = silent}, steps, 7);
  }
  return bad > 0;
}
static uint32_t dice(uint32_t n) { static uint32_t s = 0; if (!s) s = 0x9e3779b9; s ^= s << 13, s ^= s >> 17, s ^= s << 5; return s % n; }
static void play(int n, int seed) {
  begin();
  for (int i = 0; i < seed; i++) dice(2);
  const char *rooms[] = {"!paradoxes:example.org", "!math-general:example.org", FAKE_LONG, "!reading:example.org"}, *who[] = {"mira", "tobi", "fern", "val"};
  for (int i = 0; i < n; i++) {
    const char *room = rooms[dice(4)];
    float x = dice((uint32_t)W), y = dice((uint32_t)H);
    switch (dice(16)) {
      case 0 ... 4: tap(x, y); break;
      case 5: touch(AZ_TOUCH, x, y), run(.6), touch(AZ_UP, x, y); break;
      case 6 ... 8: drag(x, y, (float)dice(400) - 200, (float)dice(800) - 400, .02f + dice(30) / 100.f, true); break;
      case 9: az_lock(), az_back(), az_unlock(); break;
      case 10: fake_say(room, who[dice(4)], "a message"); break;
      case 11: fake_react(room, (int)dice(6), who[dice(4)], "👍"); break;
      case 12: fake_delete(room, (int)dice(6)); break;
      case 13: fake_typing(room, who[dice(4)], dice(2)); break;
      case 14: keyboard = dice(2) ? 336 : 0; break;
      case 15: az_lock(), go_chat(room, NULL), az_unlock(); break;
    }
    run(dice(40) / 100.f);
  }
}

#endif

int main(int argc, char **argv) {
  @autoreleasepool {
    setvbuf(stdout, NULL, _IOLBF, 0);
    NSString *here = NSProcessInfo.processInfo.environment[@"ENGINE"] ?: @".deps/std/engine";
    NSData *font = [NSData dataWithContentsOfFile:[here stringByAppendingPathComponent:@"assets/SF.ttf"]];
    if (!font) return fprintf(stderr, "run it from the repository's root, or say ENGINE=…/ui/engine\n"), 2;
    az_init(font.bytes, font.length);
    az_system_letters();
    az_keyboard_stand_in = keys;
    dev = MTLCreateSystemDefaultDevice();
    queue = [dev newCommandQueue];
    gpu = az_gpu(dev, [here stringByAppendingPathComponent:@"build"], (AzRoom){1, 1, 1});
    az_gpu_ready(gpu, MTLPixelFormatBGRA8Unorm);
    const char *how = argc > 1 ? argv[1] : "";
#ifdef CHAT_REAL
    if (!strcmp(how, "serve") && argc > 2) out = @(argv[2]), serves();
    else printf("chat-real serve OUT; what it is told comes line by line. Beside the others:\n%s\n", real_commands);
#else
    if (!strcmp(how, "run") && argc > 3) out = @(argv[2]), begin(), script(@(argv[3]));
    else if (!strcmp(how, "shots") && argc > 2) out = @(argv[2]), begin(), script([NSString stringWithContentsOfFile:@"ios/tests/shots.txt" encoding:NSUTF8StringEncoding error:NULL]);
    else if (!strcmp(how, "check") && argc > 2 && !strcmp(argv[2], "viewer")) viewer_check();
    else if (!strcmp(how, "bench") && argc > 2 && !strcmp(argv[2], "viewer")) viewer_bench();
    else if (!strcmp(how, "bench")) argc > 2 && !strcmp(argv[2], "emoji") ? bench_emoji() : benches();
    else if (!strcmp(how, "robot")) return robot(argc > 2 ? atoi(argv[2]) : 256, argc > 3 ? atoi(argv[3]) : -1);
    else if (!strcmp(how, "play") && argc > 2) play(atoi(argv[2]), argc > 3 ? atoi(argv[3]) : 7);
    else printf("%s\n", commands);
#endif
  }
  return wrong > 0;
}
