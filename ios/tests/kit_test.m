// Every part there is on one sheet, light and dark, and what of them went wrong once or easily could.
//   tests/build.sh with tests/kit_test.sh OUT       checks, and draws the pictures into OUT (nothing is drawn without it), on the objects tests/build.sh made
#ifdef TEST_KIT
#import "metal.h"
#import <ImageIO/ImageIO.h>
#import <QuartzCore/QuartzCore.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#define Rect AzRect
#include "app.h"
#include "emoji.h"
#include "pictures.h"
#undef Rect

// ---- what stands behind the parts in the app
static NSMutableDictionary<NSString *, NSString *> *kept;
const char *keep_text(const char *name) { return kept[@(name)].UTF8String; }
void keep_set_text(const char *name, const char *text) { kept[@(name)] = text ? @(text) : nil; }
void host_light(int which) {}
Here here(const char *user) { return !strcmp(user, "on") ? HERE_ONLINE : !strcmp(user, "away") ? HERE_AWAY : HERE_OFFLINE; }
static void finds(const char *key, int pixels, AzWanted *w) {   // a picture of any kind; "missing": there is none
  if (strstr(key, "missing")) return az_photo_none(w, true);
  enum { SIDE = 64 };
  static uint8_t p[SIDE * SIDE * 4];
  for (int y = 0; y < SIDE; y++)
    for (int x = 0; x < SIDE; x++) memcpy(p + (y * SIDE + x) * 4, (uint8_t[]){(uint8_t)(120 + x * 2), 92, (uint8_t)(255 - y * 2), 255}, 4);
  az_photo_pixels(w, p, SIDE, SIDE);
}
void emoji_draw(const char *text, float x, float y, float size, float alpha) { az_text(x, y + size * .36f, text, (TextStyle){.size = size * .84f, .weight = 400, .color = {1, 1, 1, alpha}, .flags = TEXT_CENTER}); }
float text_scale = 1;
bool text_right;

static float W = 402, H = 874, K = 3;
static double now = 1000;
static id<MTLDevice> dev;
static id<MTLCommandQueue> queue;
static AzGpu *gpu;
static NSString *out;
static int bad, checks, page;
#define CHECK(x) (checks++, (x) ? (void)0 : (void)(bad++, printf("line %d: %s\n", __LINE__, #x)))

static AzChoice choice(int i) {
  return (AzChoice[]){{.icon = AZ_REPLY, .title = "Reply"}, {.icon = AZ_COPY, .title = "Copy"}, {.icon = AZ_PIN_OFF, .title = "Unpin"}, {.icon = AZ_BELL, .title = "Notifications"}, {AZ_CHECK, "Mentions only", .ticked = true}, {AZ_FORWARD, "Forward", .faint = true}, {AZ_TRASH, "Delete", .red = true}}[i];
}
static void did(int i) {}
static float all_of_them(float y) {
  static const char *names[] = {"Mira", "émile", "@tobi", "🦊 Fox", "日本", "Val", "", "Ωmega"}, *ids[] = {"a", "b", "c", "d", "e", "f", "g", "h"};
  for (int i = 0; i < 8; i++) avatar((AzRect){16 + i * 47.f, y, 40, 40}, i == 5 ? "mxc://missing" : NULL, names[i], ids[i], 1);
  y += 52;
  avatar((AzRect){16, y, 48, 48}, "mxc://x", "Mira", "a", 1), avatar_here((AzRect){16, y, 48, 48}, "on", theme.main, 1);
  avatar((AzRect){76, y, 48, 48}, NULL, "Tobi", "b", 1), avatar_here((AzRect){76, y, 48, 48}, "away", theme.main, 1);
  avatar_space((AzRect){140, y + 4, 40, 40}, NULL, "Maths", "!s", 1), kit_space_badge(185, y + 1, 3, 0, 1);
  avatar_space((AzRect){200, y + 4, 40, 40}, "mxc://x", "Maths", "!t", 1), kit_space_badge(245, y + 1, 0, 128, 1);
  kit_badge(300, y + 12, (Badge){.count = 7, .mention = true}, 1), kit_badge(300, y + 38, (Badge){.count = 12}, 1);
  kit_badge(350, y + 12, (Badge){.count = 3, .mention = true, .named = true}, 1), kit_badge(350, y + 38, (Badge){.dot = true}, 1);
  y += 62;
  kit_still((AzRect){16, y, 60, 44}, "x", false, 8, 1), kit_play(46, y + 22, 36, 1);
  kit_still((AzRect){86, y, 44, 44}, "x", false, 8, 1), kit_ring(108, y + 22, 36, .37f, 1);
  kit_still((AzRect){140, y + 13, 18, 18}, "x", true, 4, 1);
  kit_ring(190, y + 22, 40, .02f, 1), kit_ring(236, y + 22, 40, .75f, 1), kit_ring(282, y + 22, 40, 1, 1);
  kit_emoji("🎉", 330, y + 22, 32, 1), kit_emoji("mxc://e", 370, y + 22, 28, 1);
  y += 58;
  kit_pill((AzRect){16, y, 120, 44}, AZ_NONE, "Verify", PILL_FIRST, true, 1, 1, 0), kit_pill((AzRect){144, y, 120, 44}, AZ_PLUS, "New chat", PILL, true, 1, 1, 1), kit_pill((AzRect){272, y, 114, 44}, AZ_NONE, "Sign out", PILL_RED, true, 1, 1, 2);
  y += 52;
  kit_pill((AzRect){16, y, 120, 44}, AZ_NONE, "Save", PILL_FIRST, false, 1, 2, 0), kit_pill((AzRect){144, y, 120, 44}, AZ_TRASH, "Delete", PILL_RED_FIRST, true, 1, 2, 1), kit_pill((AzRect){272, y, 114, 44}, AZ_NONE, "A name too long for it", PILL, true, 1, 2, 2);
  return y + 60;
}
static float rows(float y) {
  KitRow r[] = {{.icon = AZ_BELL, .title = "Notifications", .value = "Mentions only", .go = true, .what = 10}, {.icon = AZ_POINTER, .title = "Swipe to reply", .detail = "Drag a message to the left, and it is quoted in what you write", .toggle = true, .on = true, .what = 11},
                {.icon = AZ_EYE, .title = "Read receipts", .toggle = true, .what = 12}, {.icon = (AzIcon)AZ_NONE, .title = "Bubbles", .on = true, .what = 13}, {.icon = AZ_LOG_OUT, .title = "Sign out", .red = true, .last = true, .what = 14}};
  float high = 0, w = W - 2 * MARGIN;
  for (int i = 0; i < 5; i++) high += kit_row_high(w, r + i);
  float at = kit_group(MARGIN, y, w, "In this chat", high, 1);
  for (int i = 0; i < 5; i++) at += kit_row(MARGIN, at, w, r + i, 1);
  at += kit_note(MARGIN, at, w, "What is said under a group, in as many lines as it takes, and never wider than the words in it.", 1) + 16;
  KitRow who[] = {{.icon = (AzIcon)AZ_NONE, .title = "Mira Lindqvist", .detail = "@mira:example.org", .value = "Admin", .face_id = "a", .last = true, .what = 15}};
  high = kit_row_high(w, who);
  at = kit_group(MARGIN, at, w, NULL, high, 1);
  return at + kit_row(MARGIN, at, w, who, 1) + 16;
}
static void parts_of_the_engine(float y) {
  static const char *names[] = {"Chats", "Messages", "Media"};
  az_chips(16, y, names, 3, 7, 1, 1, 20);
  az_switch(270, y + 16, 1, 1, false), az_switch(334, y + 16, 0, 1, true);
  y += 44;
  az_fill((AzRect){16, y, 260, 44}, 22, theme.sunken);
  az_find_field((AzRect){16, y, 260, 44}, "find", "", "Search", 1, 21, 22, "Clear");
  az_behind((AzRect){280, y - 10, 120, 64}), az_glass_button(310, y + 22, 22, AZ_X, 14, 1, 23, "Close"), az_glass_button(362, y + 22, 22, AZ_SQUARE_PEN, 17, 1, 24, "New chat");
  y += 56;
  az_slider((AzRect){16, y, 180, 32}, .4f, 1, 25, "Volume"), az_progress((AzRect){216, y + 14, 90, 4}, .6f, theme.accent);
  y += 40;
  az_pill((AzRect){16, y, 110, 44}, AZ_PLAY, "Play", true, 1, 26, 0), az_pill((AzRect){134, y, 110, 44}, AZ_NONE, "Later", false, 1, 26, 1);
  az_button((AzRect){256, y, 44, 44}, AZ_HEART, 20, theme.fg, 27, "Like"), az_link(310, y + 27, "What is this?", (TextStyle){.size = 14, .weight = 500, .color = theme.accent}, 28, 0);
}
static void icons(void) {
  for (int i = 0; i < AZ_ICONS; i++) {
    float x = 30 + i % 10 * 38.f, y = 80 + i / 10 * 42.f;
    az_icon((AzIcon)i, x, y, 20, theme.fg);
    az_text(x, y + 20, say("%d", i), (TextStyle){.size = 7, .weight = 400, .color = theme.subtle, .flags = TEXT_CENTER});
  }
}
static void draw(float w, float h, float scale, double t, AzRect safe) {
  az_fill((AzRect){0, 0, w, h}, 0, theme.main);
  az_say_over(w / 2, 64, true);
  if (page == 0) {
    float y = all_of_them(20);
    rows(y);
  } else if (page == 1) {
    kit_words(16, 96, w - 32, "The conversation under the bar goes on here, and fades out before it is read through what stands on it.", 16.5f, 400, theme.fg, false);
    KitBar bar = {.title = "Share with", .close = true, .done = "Send", .can = true, .what = 30};
    kit_bar(w, &bar, 1);
    float y = kit_empty(w, 200, AZ_MESSAGES_SQUARE, "No chats yet", "Whoever writes to you, or whom you write to, is found here.");
    kit_pill((AzRect){w / 2 - 60, y, 120, 44}, AZ_NONE, "New chat", PILL, true, 1, 3, 0);
    y = kit_head(w, y + 80, AZ_SHIELD_CHECK, "Verify this device", "Compare the emoji on your other device. They are the same, in the same order.", (Color){}, 1);
    parts_of_the_engine(y + 30);
  } else if (page == 2) icons();
  else rows(all_of_them(20));
}
static int layers(AzLayer *o, int most) { return 0; }
static void act(AzHot h, float x, float y) {}
static AzApp app;
static id<MTLTexture> target(void) {
  MTLTextureDescriptor *t = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:W * K height:H * K mipmapped:NO];
  t.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
  return [dev newTextureWithDescriptor:t];
}
static void frame_into(float dt, id<MTLTexture> t) {
  now += dt;
  theme_step(dt), app.step(dt, now);
  az_begin(W, H, K, now);
  app.draw(W, H, K, now, (AzRect){0, 59, W, H - 93});
  AzOut o = az_end();
  if (!gpu || !(t || o.tile_count || o.atlas_dirty_to > o.atlas_dirty_from)) return;   // new letters are told of once: a frame that has some is never thrown away
  static id<MTLTexture> none;
  if (!none) none = target();
  id<MTLCommandBuffer> cb = [queue commandBuffer];
  az_gpu_draw(gpu, cb, o, t ? t : none);
  [cb commit], [cb waitUntilCompleted];
}
static void frame(float dt) { frame_into(dt, nil); }
static void run(float s) { for (int n = (int)(s * 120); n-- > 0;) frame(1 / 120.f); }
static void save(NSString *name) {
  if (!out) return;
  id<MTLTexture> t = target();
  for (int i = 0; i < 12; i++) {                              // pictures come from other threads
    usleep(4000);
    frame_into(.001f, t);
  }
  size_t w = t.width, h = t.height;
  uint8_t *p = malloc(w * h * 4);
  [t getBytes:p bytesPerRow:w * 4 fromRegion:MTLRegionMake2D(0, 0, w, h) mipmapLevel:0];
  CGColorSpaceRef rgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
  CGContextRef c = CGBitmapContextCreate(p, w, h, 8, w * 4, rgb, (CGBitmapInfo)kCGImageAlphaNoneSkipFirst | kCGBitmapByteOrder32Little);
  CGImageRef image = CGBitmapContextCreateImage(c);
  CGImageDestinationRef d = CGImageDestinationCreateWithURL((__bridge CFURLRef)[NSURL fileURLWithPath:[out stringByAppendingPathComponent:name]], (__bridge CFStringRef)UTTypePNG.identifier, 1, NULL);
  CGImageDestinationAddImage(d, image, NULL), CGImageDestinationFinalize(d);
  CFRelease(d), CGImageRelease(image), CGContextRelease(c), CGColorSpaceRelease(rgb), free(p);
}

static void menu_rows(const char *id) {
  az_menu_rows(id, (AzRow[]){{.kind = AZ_ROW_PROFILE, .id = "me", .title = "Jules", .value = "@jules:example.org"}, {.kind = AZ_ROW_HEAD, .title = "Chat"}, {.kind = AZ_ROW_PAGE, .id = "a", .title = "Appearance", .value = "Dark", .icon = AZ_PALETTE},
                             {.kind = AZ_ROW_TOGGLE, .id = "b", .title = "Haptics", .detail = "Touches that are felt", .on = true, .icon = AZ_POINTER}, {.kind = AZ_ROW_NOTE, .title = "Said once, under the group it belongs to."}, {.kind = AZ_ROW_HEAD, .title = ""},
                             {.kind = AZ_ROW_ACTION, .id = "c", .title = "Sign out", .red = true, .icon = AZ_LOG_OUT}}, 7);
}
static void check(void) {
  CHECK(file_icon("a.PDF") == AZ_FILE_TEXT && file_icon("b.tar.gz") == AZ_FILE_ARCHIVE && file_icon("x.heic") == AZ_IMAGE && file_icon("Makefile") == AZ_FILE && file_icon(NULL) == AZ_FILE && file_icon("a.") == AZ_FILE && file_icon("a. pdf") == AZ_FILE && file_icon("main.c") == AZ_FILE_CODE);
  // Every theme with every colour: what is written on a bubble or an accent can be read.
  Looks l = {.light = "default", .dark = "default", .accent = "theme", .mine = "theme", .theirs = "theme"};
  Swatch s[16];
  for (int dark = 0; dark < 2; dark++) {
    int n;
    const Theme *all = themes(dark, &n);
    CHECK(n == 6);
    for (int i = 0; i < n; i++) {
      az_copy_text(dark ? l.dark : l.light, 32, all[i].id);
      CHECK(swatches(all + i, s) == 12);
      for (int k = 0; k < 12; k++) {
        snprintf(l.mine, sizeof l.mine, "p:%s", s[k].id);
        Theme t = theme_with(&l, dark);
        CHECK(!memcmp(&t.mine, &s[k].color, sizeof(Color)));
      }
      strcpy(l.mine, "theme");
    }
  }
  Color c;
  CHECK(theme_color(&theme, "#ff0080", &c) && c.r == 1 && c.g == 0);
  CHECK(!theme_color(&theme, "#ff008", &c) && !theme_color(&theme, "#zzzzzz", &c) && !theme_color(&theme, "theme", &c) && !theme_color(&theme, "p:none", &c));
  CHECK(fabsf(mix(RGB(0xff0000), 0, RGB(0x00ff00)).r - 1) < .001f && fabsf(mix(RGB(0x336699), .5f, RGB(0x336699)).g - .4f) < .002f);
  // A change melts over, once, and is then exactly the new one.
  uint64_t turn = theme_turn;
  Looks set = looks;
  strcpy(set.dark, "nord"), set.mode = LOOK_DARK;
  looks_set(&set);
  CHECK(!strcmp(keep_text("theme.dark"), "nord") && !strcmp(keep_text("mode"), "dark"));
  Color before = theme.main;
  theme_step(.064f);
  Theme nord = theme_with(&looks, true);
  CHECK(theme.main.r != before.r && theme.main.r != nord.main.r);
  int steps = 1;
  while (theme_step(1 / 120.f)) steps++;
  CHECK(steps > 16 && steps < 40 && theme_turn > turn && !memcmp(&theme.main, &nord.main, sizeof(Color)) && !theme_step(.1f));
  // Nothing is left moving once all has settled, and all that can be touched is large enough.
  page = 0;
  run(1);
  CHECK(!app.step(1 / 120.f, now));
  int n;
  for (page = 0; page < 2; page++) {
    frame(.01f);
    const AzHot *h = az_hots(&n);
    CHECK(n > 5);
    for (int i = 0; i < n; i++)
      if (h[i].what < 20 || h[i].what >= 30) CHECK((h[i].what == AZ_HEADING || (h[i].r.h >= 43.9f && h[i].r.w >= 43.9f)) && h[i].label && *h[i].label);
  }
  // Larger text makes the rows higher, and what is on them still fits.
  float w = 370, was = kit_row_high(w, &(KitRow){.icon = AZ_BELL, .title = "Notifications", .detail = "Two words"});
  text_scale = 1.6f, theme_again();
  CHECK(kit_row_high(w, &(KitRow){.icon = AZ_BELL, .title = "Notifications", .detail = "Two words"}) > was);
  text_scale = 1, theme_again();
  page = 0;
}
int main(int argc, char **argv) {
  @autoreleasepool {
    kept = [NSMutableDictionary dictionary];
    if (argc > 1) out = @(argv[1]);
    NSString *engine = @(getenv("ENGINE"));
    NSData *font = [NSData dataWithContentsOfFile:[engine stringByAppendingPathComponent:@"assets/SF.ttf"]];
    az_init(font.bytes, font.length), az_system_letters();
    az_photo_find = finds;
    if (out) {
      dev = MTLCreateSystemDefaultDevice(), queue = [dev newCommandQueue];
      gpu = az_gpu(dev, [engine stringByAppendingPathComponent:@"build"], (AzRoom){1, 1, 1});
    }
    app = az_stage((AzStage){.draw = draw, .layers = layers, .act = act});
    az_menu_ask = menu_rows;
    theme_start();
    check();
    for (int dark = 0; dark < 2 && out; dark++) {
      Looks l = looks;
      l.mode = dark ? LOOK_DARK : LOOK_LIGHT, strcpy(l.dark, "default"), text_scale = 1;
      looks_set(&l), theme_step(1);
      NSString *(^name)(NSString *) = ^(NSString *s) { return [NSString stringWithFormat:@"%@-%s.png", s, dark ? "dark" : "light"]; };
      page = 0, run(.5), save(name(@"parts"));
      page = 1, run(.5), save(name(@"more"));
      page = 2, run(.1), save(name(@"icons"));
      page = 0, az_choices_open(&(AzChoices){.title = "The lighthouse", .count = 7, .at = choice, .did = did}), run(1), save(name(@"choices"));
      az_choices_close(), run(1);
      az_say("Copied", NULL, NULL), run(.4), save(name(@"said"));
      az_say("Left the chat", "Undo", NULL), run(.4), save(name(@"undo"));
      say_problem("Couldn’t reach your server. Check your connection, and then try once more, for it is there again now."), run(.4), save(name(@"wrong"));
      run(6);
      az_menu_open("first", "Settings"), run(1), save(name(@"menu"));
      az_menu_close(), run(1);
      page = 3, text_scale = 1.35f, theme_again(), run(.5), save(name(@"large"));
      text_scale = 1, theme_again();
    }
    printf("%d checks, %d wrong\n", checks, bad);
    return bad > 0;
  }
}
#endif
