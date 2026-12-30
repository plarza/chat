// Chat on this Mac without a window: the real core and interface on a made-up account (fake.c), drawn into pictures.
//   chat run OUT 'COMMAND; COMMAND; …'    goes through it as somebody would, see `commands` below. OUT is a folder for its pictures
//   chat shots OUT                        every screen, light and dark (shots.txt)
//   chat bench                            what a frame costs while things move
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
#undef Rect
#include "fake.h"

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
    double t = CACurrentMediaTime();
    az_lock();
    bool more = app.step(dt, now);
    az_begin(W, H, K, now);
    app.draw(W, H, K, now, safe());
    AzOut o = az_end();
    if (cpu) *cpu = (CACurrentMediaTime() - t) * 1e3;
    if (show && gpu) {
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
    frame(1 / 120.f, n == 1, nil, NULL, NULL);
    if (n % 16 == 1) fake_settle();
  }
}
static void rest(double most) {                               // until nothing moves
  for (int n = 0; n < most * 120; n++) {
    bool more = frame(1 / 120.f, false, nil, NULL, NULL);
    if (n % 16 == 0) fake_settle();
    if (!more && n > 24) break;
  }
  frame(1 / 120.f, true, nil, NULL, NULL);
}
static void save(NSString *name) {
  for (int i = 0; i < 24; i++) frame(1 / 120.f, true, nil, NULL, NULL), fake_settle(), usleep(4000);   // pictures come in from other threads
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

static void touch(AzPhase phase, float x, float y) { az_lock(), app.touch(phase, x, y, now), az_unlock(); }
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
    "size W H K | dark | light | text SCALE | go ROOM [EVENT] | thread ROOM ROOT | settings [PAGE] | info ROOM | back | wait S | rest | tap WHAT | twice WHAT | hold WHAT [S] | drop | drag X Y DX DY S | pull … (not let go)\n"
    "type TEXT | keys HIGH | shot NAME | film NAME FRAMES EVERY | list (all that can be touched) | say ROOM WHO TEXT | as ROOM JSON | react ROOM BACK WHO KEY | typing ROOM WHO | offline | online | state TOPIC JSON | fail METHOD WORDS\n"
    "did (what the engine was asked) | still (Reduce Motion) | WHAT is a name, a name#n, or X,Y";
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
  else if (IS("go")) az_lock(), go_chat(w[1].UTF8String, w.count > 2 ? w[2].UTF8String : NULL), az_unlock(), run(.1), rest(2);
  else if (IS("thread")) az_lock(), go_thread(w[1].UTF8String, w[2].UTF8String), az_unlock(), rest(2);
  else if (IS("settings")) az_lock(), open_settings(w.count > 1 ? w[1].UTF8String : NULL), az_unlock(), rest(2);
  else if (IS("info")) az_lock(), open_info(w[1].UTF8String), az_unlock(), rest(2);
  else if (IS("back")) az_lock(), az_back(), az_unlock(), rest(2);
  else if (IS("wait")) run(num(1));
  else if (IS("rest")) rest(4);
  else if (IS("tap")) { if (at(rest_of, &x, &y)) tap(x, y), rest(2); }
  else if (IS("twice")) { if (at(rest_of, &x, &y)) tap(x, y), run(.08), tap(x, y), run(.1); }
  else if (IS("hold")) { NSString *what = w.count > 2 && w.lastObject.floatValue > 0 ? [[w subarrayWithRange:NSMakeRange(1, w.count - 2)] componentsJoinedByString:@" "] : from(1); if (at(what.UTF8String, &x, &y)) touch(AZ_TOUCH, x, y), run(w.lastObject.floatValue > 0 ? w.lastObject.floatValue : .8); }
  else if (IS("drop")) touch(AZ_UP, 0, 0), rest(2);
  else if (IS("drag") || IS("pull")) drag(num(1), num(2), num(3), num(4), w.count > 5 ? num(5) : .2f, IS("drag"));
  else if (IS("type")) {
    az_lock();
    if (az_typing()) az_text_changed(rest_of);
    else if (az_editor_changed) for (const char *const *id = (const char *const[]){"write", "edit", NULL}; *id; id++) if (az_editor_has(*id)) az_editor_text(*id, rest_of, (int)strlen(rest_of), (int)strlen(rest_of)), az_editor_changed(*id, rest_of, (int)strlen(rest_of), (int)strlen(rest_of));
    az_unlock(), rest(1);
  } else if (IS("keys")) keyboard = num(1), rest(1);
  else if (IS("shot")) save(from(1));
  else if (IS("film")) for (int i = 0, n = (int)num(2); i < n; i++) { save([NSString stringWithFormat:@"%@-%03d", w[1], i]); for (int k = 25; k < (int)num(3); k++) frame(1 / 120.f, false, nil, NULL, NULL); }
  else if (IS("list")) {
    frame(0, false, nil, NULL, NULL);
    int n;
    const AzHot *all = az_hots(&n);
    for (int i = az_hots_above(); i < n; i++) printf("%5d %4d  %4.0f %4.0f %4.0f %4.0f  %s\n", all[i].what, all[i].n, all[i].r.x, all[i].r.y, all[i].r.w, all[i].r.h, all[i].label ?: "(no name)");
  } else if (IS("say")) fake_say(w[1].UTF8String, w[2].UTF8String, from(3).UTF8String), fake_settle(), run(.05);
  else if (IS("as")) fake_say_as(w[1].UTF8String, from(2).UTF8String), fake_settle(), run(.05);
  else if (IS("react")) fake_react(w[1].UTF8String, (int)num(2), w[3].UTF8String, w[4].UTF8String), fake_settle(), run(.05);
  else if (IS("typing")) fake_typing(w[1].UTF8String, w[2].UTF8String, true), fake_settle(), run(.05);
  else if (IS("offline") || IS("online")) fake_offline(IS("offline")), fake_settle(), run(.05);
  else if (IS("state")) fake_state(w[1].UTF8String, from(2).UTF8String), fake_settle(), run(.05);
  else if (IS("fail")) fake_fail(w[1].UTF8String, from(2).UTF8String);
  else if (IS("did")) printf("%s", fake_did), fake_did_clear();
  else if (IS("still")) az_still = true;
  else printf("“%s” isn’t one of:\n%s\n", c, commands), wrong++;
}
static void script(NSString *all) {
  for (NSString *part in [[all stringByReplacingOccurrencesOfString:@"\n" withString:@";"] componentsSeparatedByString:@";"]) {
    NSString *line = [part stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceCharacterSet];
    if (line.length && ![line hasPrefix:@"#"]) @autoreleasepool { does(line); }
  }
}

static void begin(void) {                                     // signed in, the chats there
  app = ui_open();
  az_lock();
  looks_system(dark);
  you_boot();
  az_unlock();
  fake_settle(), run(.2), fake_settle(), rest(2);
}

// ---- what a frame costs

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

static double what_time(void) { return now; }
static void look(void) { frame(0, false, nil, NULL, NULL); }
static void fresh(void) { az_lock(); for (int i = 0; i < 32 && az_back(); i++) {} az_unlock(); rest(2); }
static bool plays(void) { return false; }
static bool wanders(int what) { return false; }
static bool leaves(const char *label) { return false; }
static int robot(int steps) {
  int bad = 0;
  begin();
  for (int i = 0; i < 3; i++) {
    W = (float[]){402, 320, 440}[i], H = (float[]){874, 568, 956}[i];
    bad += az_robot(&(AzRobot){.app = app, .w = W, .h = H, .run = run, .look = look, .now = what_time, .fresh = fresh, .plays = plays, .wanders = wanders, .leaves = leaves}, steps, 7);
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

int main(int argc, char **argv) {
  @autoreleasepool {
    setvbuf(stdout, NULL, _IOLBF, 0);
    NSString *here = NSProcessInfo.processInfo.environment[@"ENGINE"] ?: @".deps/ui/engine";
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
    if (!strcmp(how, "run") && argc > 3) out = @(argv[2]), begin(), script(@(argv[3]));
    else if (!strcmp(how, "shots") && argc > 2) out = @(argv[2]), begin(), script([NSString stringWithContentsOfFile:@"ios/tests/shots.txt" encoding:NSUTF8StringEncoding error:NULL]);
    else if (!strcmp(how, "bench")) benches();
    else if (!strcmp(how, "robot")) return robot(argc > 2 ? atoi(argv[2]) : 256);
    else if (!strcmp(how, "play") && argc > 2) play(atoi(argv[2]), argc > 3 ? atoi(argv[3]) : 7);
    else printf("%s\n", commands);
  }
  return wrong > 0;
}
