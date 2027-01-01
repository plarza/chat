// By bubble_test.sh. Every kind of line there is, in bubbles and in rows: drawn, held to what can be said of it in numbers, and timed.
//   bubble_test shots OUT [LOOK [NAME]]   light and dark, at 320, 402 and 440 points, and with the largest text
//   bubble_test check         nothing stands off the screen, over something else, or is too small to be touched; made-up ones too
//   bubble_test bench         what a line costs to lay out and to draw, and the memory it takes
#ifdef TEST_BUBBLE
#import "metal.h"
#import <ImageIO/ImageIO.h>
#import <QuartzCore/QuartzCore.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#define Rect AzRect
#include "app.h"
#include "media.h"
#include "voice.h"
#undef Rect

extern size_t bubble_bytes(const Bubble *b);
extern int64_t format_now;
enum { MOST = 128 };
#define N(a) (int)(sizeof(a) / sizeof *(a))

// ---- made-up lines. They are as chat.h has them: counted, never changed, and what they point to stays

static const Line *lines[MOST];
static const char *names[MOST];
static int count;
static const int64_t NOON = 1767060300000;

static Line *line(const char *name, LineKind kind) {
  Line *l = aza_snap_new(sizeof *l, NULL);
  l->key = (uint64_t)count + 1, l->kind = kind, l->tail = true;
  names[count] = name, lines[count++] = l;
  return l;
}
static Message *message(const char *name, Said said, const char *text, bool mine, Line **out) {
  Line *l = line(name, LINE_MESSAGE);
  Item *i = calloc(1, sizeof *i);
  *i = (Item){.id = name, .kind = ITEM_MESSAGE, .at = NOON};
  i->m = (Message){.event = "$one", .who = mine ? "@jules:example.org" : "@mira:example.org", .name = mine ? "Jules" : "Mira Holt", .at = NOON, .said = said, .text = text, .mine = mine, .gone = -1, .can_reply = true};
  l->item = i;
  if (out) *out = l;
  return &i->m;
}
#define KEEP(type, ...) ({ type *k_ = calloc(1, sizeof(type)); *k_ = (type)__VA_ARGS__; k_; })
static const Media PHOTO = {.source = "mxc://a/photo", .w = 1600, .h = 1066, .blur = "LEHV6nWB2yk8pyo0adR*.7kCMdnj"}, TALL = {.source = "mxc://a/tall", .w = 900, .h = 1900}, SMALL = {.source = "mxc://a/small", .w = 60, .h = 40};
static const Reader readers[] = {{"@tobi:example.org", "Tobi", NULL, 0}, {"@fern:example.org", "Fern", "mxc://a/fern", 0}, {"@val:example.org", "Val", NULL, 0}, {"@noor:example.org", "Noor", NULL, 0}, {"@kit:example.org", "Kit", NULL, 0}, {"@sol:example.org", "Sol", NULL, 0}};
static const char *const who[] = {"@tobi:example.org", "@fern:example.org"};
static const Reaction gave[] = {{"👍", true, who, 2}, {"❤️", false, who, 1}, {"mxc://a/emote", false, who, 12}, {"lgtm", false, who, 1}, {"1️⃣", false, who, 3}, {"🏳️‍🌈", true, who, 128}, {"😂", false, who, 4}};
static const Quote quote = {.event = "$0", .who = "@tobi:example.org", .name = "Tobi", .text = "Shall we take the early train, or the one after it that stops everywhere?", .ready = true};
static const Quote pictured = {.event = "$0", .who = "@tobi:example.org", .name = "Tobi", .text = "Photo", .still = "mxc://a/photo", .ready = true};
static const Quote coming = {.event = "$0"};
static const LinkInfo card = {.url = "https://example.org/lake", .site = "example.org", .title = "The lake in winter, and how to get there", .detail = "Three trains a day, a bus on Sundays, and a path along the shore that is open all year.", .image = "mxc://a/lake", .w = 1200, .h = 630};
static const LinkInfo bare_card = {.url = "https://example.org/", .site = "example.org", .title = "Example"};
static uint8_t wave[96];
static const char LONG[] = "I looked it up: the early train is at 7:04 from platform 3, and the one after it at 7:34, but that one stops everywhere and takes an hour longer. So I'd say the early one, and we have breakfast there. "
                           "Tell me by tonight, then I'll get the tickets.";

static void all_lines(void) {
  for (int i = 0; i < N(wave); i++) wave[i] = (uint8_t)(20 + 235 * fabs(sin(i * .37) * sin(i * .11 + 1)));
  Line *l;
  Message *m;
  line("day", LINE_DAY)->text = "Yesterday";
  message("theirs, first of two", SAID_TEXT, "Are you coming tonight?", false, &l), l->tail = false;
  message("theirs, last of two", SAID_TEXT, "We could take the train at 7.", false, &l), l->grouped = true;
  message("mine", SAID_TEXT, "Yes!", true, &l), l->tail = false;
  message("mine, long", SAID_TEXT, LONG, true, &l), l->grouped = true, l->tail = false;
  message("mine, middle", SAID_TEXT, "See https://aza.network/spaces/12 for it", true, &l), l->grouped = true, l->tail = false;
  message("mine, seen", SAID_TEXT, "Ok", true, &l), l->grouped = true, l->latest_mine = true, l->seen = 3;
  message("theirs, long", SAID_TEXT, LONG, false, NULL);
  message("theirs, alone with you", SAID_TEXT, "Only the two of us here", false, &l), l->dm = true;
  m = message("edited, read", SAID_TEXT, "Changed my mind about it", false, NULL), m->edited = true, m->readers = readers, m->reader_count = 3;
  m = message("long and read by many", SAID_TEXT, LONG, false, &l), m->edited = true, m->readers = readers, m->reader_count = 6, l->pinned = true;
  m = message("html", SAID_TEXT, "x", false, NULL);
  m->html = "<p><strong>Friday</strong>: train at <code>7:04</code>, <em>lunch</em> at the <a href=\"https://example.org/lake\">lake</a> with <a href=\"https://matrix.to/#/@tobi:example.org\">Tobi</a>, <del>not</del> <u>really</u></p><ul><li>bread</li><li>cheese<ol><li>soft</li><li>hard</li></ol></li></ul><blockquote>as you said<blockquote>as I said</blockquote></blockquote><pre><code>int main(void) {\n  return 0;\n}</code></pre><h3>After</h3><span data-mx-spoiler=\"the end\">they get lost</span> <img data-mx-emoticon src=\"mxc://a/emote\" alt=\":cat:\" height=\"32\">";
  Message *mine = message("html, mine", SAID_TEXT, "x", true, NULL);
  mine->html = m->html;
  message("names you", SAID_TEXT, "Jules, are you there?", false, &l), l->for_you = true, ((Message *)&l->item->m)->html = "<a href=\"https://matrix.to/#/@jules:example.org\">Jules</a>, are you there?";
  message("highlighted", SAID_TEXT, "This is the one you were looking for", false, &l), l->highlighted = true;
  message("emote", SAID_EMOTE, "waves from the platform", false, NULL);
  message("quiet", SAID_QUIET, "The build is through", false, NULL);
  message("quote", SAID_TEXT, "The early one", false, NULL)->reply = &quote;
  message("quote, mine", SAID_TEXT, "The early one, then", true, NULL)->reply = &pictured;
  message("quote that isn't here", SAID_TEXT, "Yes, that", false, NULL)->reply = &coming;
  m = message("photo", SAID_IMAGE, NULL, false, NULL), m->media = PHOTO;
  m = message("photo with words, mine", SAID_IMAGE, "The lake this morning, before the fog came", true, NULL), m->media = PHOTO;
  m = message("tall photo, quoted", SAID_IMAGE, "This one?", false, NULL), m->media = TALL, m->reply = &quote;
  m = message("small photo", SAID_IMAGE, NULL, false, NULL), m->media = SMALL;
  m = message("photo on its way", SAID_IMAGE, NULL, true, NULL), m->media = PHOTO, m->sending = true, m->gone = .4;
  m = message("video", SAID_VIDEO, NULL, false, NULL), m->media = (Media){.source = "mxc://a/film", .w = 1920, .h = 1080}, m->thumb = PHOTO, m->lasts = 64000;
  for (int k = 0; k < 4; k++) {
    int many = (int[]){2, 3, 5, 8}[k];
    m = message(((const char *[]){"two photos", "three photos", "five photos", "eight photos"})[k], SAID_IMAGE, k == 2 ? "All of them" : NULL, k & 1, &l), m->media = PHOTO;
    const Item **all = calloc((size_t)many, sizeof *all);
    for (int i = 0; i < many; i++) all[i] = KEEP(Item, {.kind = ITEM_MESSAGE, .m = {.event = "$p", .who = m->who, .said = i == 1 ? SAID_VIDEO : SAID_IMAGE, .media = i & 1 ? TALL : PHOTO, .thumb = i == 1 ? PHOTO : (Media){}, .gone = -1}});
    l->photos = all, l->photo_count = many;
  }
  m = message("file", SAID_FILE, NULL, false, NULL), m->file = "The timetable for the winter.pdf", m->bytes = 1843200, m->media.source = "mxc://a/file";
  m = message("file on its way, with words", SAID_FILE, "Here it is", true, NULL), m->file = "notes.zip", m->bytes = 120000, m->sending = true, m->gone = .7, m->media.source = "mxc://a/file2";
  m = message("audio", SAID_AUDIO, NULL, false, NULL), m->file = "song.flac", m->lasts = 212000, m->media.source = "mxc://a/song";
  m = message("voice", SAID_VOICE, NULL, false, NULL), m->lasts = 14000, m->wave = wave, m->wave_count = N(wave), m->media.source = "mxc://a/voice";
  m = message("voice, mine", SAID_VOICE, NULL, true, NULL), m->lasts = 64000, m->wave = wave, m->wave_count = N(wave), m->media.source = "mxc://a/voice2";
  m = message("voice without a wave", SAID_VOICE, NULL, false, NULL), m->lasts = 3000, m->media.source = "mxc://a/voice3";
  static const char *const answers[] = {"The early one", "The late one, and we sleep longer", "Neither"};
  m = message("poll", SAID_POLL, "Which train do we take?", false, NULL), m->answers = answers, m->answer_count = 3;
  message("place", SAID_LOCATION, "Platform 3, Central Station", false, NULL);
  m = message("sticker", SAID_STICKER, "a cat", false, NULL), m->media = (Media){.source = "mxc://a/sticker", .w = 512, .h = 512, .moves = true};
  m = message("sticker, mine, quoted", SAID_STICKER, "a cat", true, NULL), m->media = (Media){.source = "mxc://a/sticker", .w = 512, .h = 300}, m->reply = &quote;
  message("large emoji", SAID_TEXT, "🎉😂", false, NULL)->jumbo = true;
  m = message("large emoji of a pack, mine", SAID_TEXT, ":cat:", true, NULL), m->html = "<img data-mx-emoticon src=\"mxc://a/emote\" alt=\":cat:\"> <img data-mx-emoticon src=\"mxc://a/emote\" alt=\":cat:\">";
  message("link", SAID_TEXT, "https://example.org/lake", false, &l), l->link = &card;
  message("link, mine", SAID_TEXT, "Look at example.org", true, &l), l->link = &bare_card;
  m = message("reactions", SAID_TEXT, "Shall we?", false, NULL), m->reactions = gave, m->reaction_count = 3;
  m = message("many reactions, mine", SAID_TEXT, "I have the tickets", true, NULL), m->reactions = gave, m->reaction_count = 7;
  m = message("reactions under a long one", SAID_TEXT, LONG, false, NULL), m->reactions = gave, m->reaction_count = 2, m->edited = true, m->readers = readers, m->reader_count = 6;
  m = message("thread", SAID_TEXT, "Where do we eat?", false, NULL), m->thread_count = 12, m->thread_latest = "I know a place by the station that is open until late", m->thread_who = readers[1];
  m = message("thread and reactions, mine", SAID_TEXT, "And who drives?", true, NULL), m->thread_count = 1, m->thread_latest = "Not me", m->thread_who = readers[0], m->reactions = gave, m->reaction_count = 1;
  m = message("on its way", SAID_TEXT, "Just now", true, &l), m->sending = true, l->latest_mine = true;
  message("sent", SAID_TEXT, "Did you get it?", true, &l), l->latest_mine = true;
  message("seen by the other", SAID_TEXT, "Good night", true, &l), l->latest_mine = true, l->dm = true, l->seen = 1;
  message("seen, long", SAID_TEXT, LONG, true, &l), l->latest_mine = true, l->seen = 24, ((Message *)&l->item->m)->edited = true;
  message("failed", SAID_TEXT, "This one never went out", true, NULL)->failed = true;
  message("pinned", SAID_TEXT, "Friday, 7:04, platform 3", false, &l), l->pinned = true;
  message("deleted", SAID_DELETED, NULL, false, NULL);
  message("deleted, mine", SAID_DELETED, NULL, true, NULL);
  message("locked", SAID_LOCKED, "This message can't be read on this phone yet", false, NULL);
  message("unknown", SAID_UNKNOWN, NULL, false, NULL);
  message("hebrew", SAID_TEXT, "שלום, מה שלומך? נתראה ב-7:04 ברציף 3", false, NULL);
  message("arabic, mine", SAID_TEXT, "مرحبا! نلتقي غدا في المحطة الساعة السابعة صباحا، ثم نتناول الفطور هناك معا", true, NULL);
  message("japanese", SAID_TEXT, "明日の朝、駅で会いましょう。7時の電車に乗って、向こうで朝ごはんを食べませんか。", false, NULL);
  message("one long word", SAID_TEXT, "Donaudampfschifffahrtselektrizitätenhauptbetriebswerkbauunterbeamtengesellschaft", false, NULL);
  message("no name", SAID_TEXT, "Hello", false, &l), ((Message *)&l->item->m)->name = NULL;
  line("notice", LINE_NOTICE)->text = "Tobi changed the chat's name to “The lake”";
  line("call", LINE_CALL)->text = "Mira started a call";
  line("run", LINE_RUN)->text = "4 changes to the chat";
  static const char *const each[] = {"Tobi joined", "Fern joined", "Tobi changed the topic to “All about the trip to the lake, and what to bring”", "Val left"};
  l = line("run, open", LINE_RUN), l->text = "4 changes to the chat", l->each = each, l->each_count = 4;
  line("new", LINE_NEW);
  line("replies", LINE_REPLIES)->more = 12;
  l = line("typing", LINE_TYPING), l->typing = readers, l->typing_count = 1;
  l = line("two typing", LINE_TYPING), l->typing = readers, l->typing_count = 2;
  l = line("many typing", LINE_TYPING), l->typing = readers, l->typing_count = 5;
}

// In the place of voice.m, which bubble_test.sh leaves out: one of them is heard.
VoiceNow voice_now(void) { return (VoiceNow){.source = "mxc://a/voice", .playing = true, .ready = true, .at = 5.2, .length = 14, .speed = 1.5f}; }

// ---- drawing

static id<MTLDevice> dev;
static id<MTLCommandQueue> queue;
static AzGpu *gpu;
static double now = 1000;

// Hills under a sky, another for each name, so that it is seen where a picture stands and which way up.
static void found(const char *key, int pixels, AzWanted *w) {
  if (strstr(key, "none")) return az_photo_none(w, true);
  uint32_t h = (uint32_t)aza_hash(aza_str(strrchr(key, '/') ? strrchr(key, '/') : key));
  int W = strstr(key, "tall") ? 180 : 384, H = strstr(key, "tall") ? 380 : 256;
  bool cut = strstr(key, "sticker") || strstr(key, "emote");
  if (cut) W = H = 256;
  uint8_t *p = malloc((size_t)(W * H * 4));
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++) {
      float u = (float)x / W, v = (float)y / H, hill = .55f + .12f * sinf(u * 7 + h % 7) + .05f * sinf(u * 19), a = 1;
      float r = v < hill ? .45f + .4f * v : .16f, g = v < hill ? .62f + .25f * v : .36f - .2f * (v - hill), b = v < hill ? .9f : .22f;
      if (cut) a = hypotf(u - .5f, v - .5f) < .46f, r = .96f, g = .72f, b = .3f, r *= hypotf(u - .35f, v - .4f) < .06f || hypotf(u - .65f, v - .4f) < .06f ? .1f : 1;
      p[(y * W + x) * 4] = (uint8_t)(r * a * 255), p[(y * W + x) * 4 + 1] = (uint8_t)(g * a * 255), p[(y * W + x) * 4 + 2] = (uint8_t)(b * a * 255), p[(y * W + x) * 4 + 3] = (uint8_t)(a * 255);
    }
  az_photo_pixels(w, p, W, H);
  free(p);
}

static void save(id<MTLTexture> t, NSString *path) {
  size_t w = t.width, h = t.height;
  uint8_t *p = malloc(w * h * 4);
  [t getBytes:p bytesPerRow:w * 4 fromRegion:MTLRegionMake2D(0, 0, w, h) mipmapLevel:0];
  CGColorSpaceRef rgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
  CGContextRef c = CGBitmapContextCreate(p, w, h, 8, w * 4, rgb, (CGBitmapInfo)kCGImageAlphaNoneSkipFirst | kCGBitmapByteOrder32Little);
  CGImageRef image = CGBitmapContextCreateImage(c);
  CGImageDestinationRef d = CGImageDestinationCreateWithURL((__bridge CFURLRef)[NSURL fileURLWithPath:path], (__bridge CFStringRef)UTTypePNG.identifier, 1, NULL);
  CGImageDestinationAddImage(d, image, NULL), CGImageDestinationFinalize(d);
  CFRelease(d), CGImageRelease(image), CGContextRelease(c), CGColorSpaceRelease(rgb), free(p);
}
static id<MTLTexture> texture(float w, float h, float k) {
  MTLTextureDescriptor *t = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:(NSUInteger)(w * k) height:(NSUInteger)(h * k) mipmapped:NO];
  t.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
  t.storageMode = MTLStorageModeShared;
  return [dev newTextureWithDescriptor:t];
}
// The lines from `from` on, as many as fit; gives back the next.
static int page(BubbleLook k, int from, float high, float scale, NSString *path, const char *only) {
  Bubble *made[MOST] = {};
  int to = from;
  float y = 0;
  for (; to < count; to++) {
    if (only && !strstr(names[to], only)) continue;
    made[to] = bubble_new(lines[to], k);
    if (y > 0 && y + bubble_high(made[to]) > high) { bubble_drop(made[to]), made[to] = NULL; break; }
    y += bubble_high(made[to]);
  }
  id<MTLTexture> t = texture(k.width, high, scale);
  static bool warm;
  int frames = warm ? 10 : 48;
  warm = true;
  for (int i = 0; i < frames; i++) {                          // pictures and letters in colour come from other threads
    @autoreleasepool {
      az_lock();
      az_begin(k.width, high, scale, now += 1 / 60.0);
      az_hot_begin();
      az_fill((AzRect){0, 0, k.width, high}, 0, theme.main);
      y = 0;
      for (int j = from; j < to; j++)
        if (made[j]) bubble_draw(made[j], 0, y, 1, j), y += bubble_high(made[j]);
      id<MTLCommandBuffer> cb = [queue commandBuffer];
      while (!az_gpu_free(gpu, 1)) {}
      az_gpu_draw(gpu, cb, az_end(), t);
      az_unlock();
      [cb commit], [cb waitUntilCompleted];
    }
    if (i < frames - 1) usleep(4000);
  }
  save(t, path);
  for (int i = 0; i < MOST; i++) bubble_drop(made[i]);
  return to;
}
static void looks_like(bool dark) { looks_system(dark); while (theme_step(1)) {} }
static void shots(NSString *out, int one, const char *only) {   // one: of the looks; -1: all
  [NSFileManager.defaultManager createDirectoryAtPath:out withIntermediateDirectories:YES attributes:nil error:NULL];
  const BubbleLook all[] = {{false, 402, 1, false}, {true, 402, 1, false}, {false, 320, 1, false}, {true, 320, 1, false}, {false, 440, 1, false}, {false, 320, 1.65f, false}, {true, 402, 1.65f, false}, {false, 402, 1, true}, {true, 402, 1, true}};
  for (int i = 0; i < N(all); i++)
    for (int dark = 0; dark < 2; dark++) {
      if (i > 1 && dark != (i & 1)) continue;                 // the others need be seen in one of the two
      if (one >= 0 && one != (i < 2 ? i * 2 + dark : i + 2)) continue;
      looks_like(dark), text_scale = all[i].text;
      for (int at = 0, n = 1; at < count; n++) at = page(all[i], at, 700, 3, [out stringByAppendingFormat:@"/%@-%.0f-%.0f%@-%@-%d.png", all[i].rows ? @"rows" : @"bubbles", all[i].width, all[i].text * 100, all[i].right ? @"-right" : @"", dark ? @"dark" : @"light", n], only);
    }
}

// ---- what can be said in numbers

static int bad;
static void wrong(const char *name, BubbleLook k, const char *what) { bad++, printf("%s (%s, %.0f, %.2f%s): %s\n", name, k.rows ? "rows" : "bubbles", k.width, k.text, k.right ? ", right" : "", what); }
static void check_one(const Line *l, const char *name, BubbleLook k) {
  Bubble *b = bubble_new(l, k);
  char s[256];
  float h = bubble_high(b);
  if (!(h > 8 && h < 40000)) snprintf(s, sizeof s, "is %.0f high", h), wrong(name, k, s);
  AzCorners round;
  AzRect r = bubble_lift(b, &round);
  if (l->kind == LINE_MESSAGE && (r.w < 1 || r.h < 1 || r.x < 0 || r.x + r.w > k.width + .5f || r.y < 0 || r.y + r.h > h + 4)) snprintf(s, sizeof s, "stands at %.0f %.0f, %.0f by %.0f of %.0f by %.0f", r.x, r.y, r.w, r.h, k.width, h), wrong(name, k, s);
  az_lock();
  text_scale = k.text;
  az_begin(k.width, h, 3, now);
  az_hot_begin();
  bubble_soon(b);
  bubble_draw(b, 0, 0, 1, 7);
  int n;
  const AzHot *all = az_hots(&n);
  if (n < 1) wrong(name, k, "can't be touched");
  float pills = 1e9;
  for (int i = 0; i < n; i++) if (all[i].what == HIT_REACTION) pills = minf(pills, all[i].r.y);
  float low = -1e9f;
  for (int i = 0; i < n; i++) if (all[i].what == HIT_REACTION) low = maxf(low, all[i].r.y + all[i].r.h);
  if (pills < 1e8 && (k.rows ? pills < r.y + r.h - 8 : low < r.y + r.h - 1 || low > r.y + r.h + 8)) wrong(name, k, "its reactions don't stand under it");   // what is lifted ends with them
  for (int i = 0; i < n; i++) {
    const AzHot *a = all + i;
    if (a->n != 7) wrong(name, k, "something in it has another row's number");
    if (a->what == HIT_LINK || a->what == HIT_ROW) continue;
    if (minf(a->r.w, a->r.h) < 36 || maxf(a->r.w, a->r.h) < 44) snprintf(s, sizeof s, "“%s” is %.0f by %.0f", a->label, a->r.w, a->r.h), wrong(name, k, s);
    if (a->r.x + a->r.w / 2 < 0 || a->r.x + a->r.w / 2 > k.width) snprintf(s, sizeof s, "“%s” is off the screen, at %.0f, %.0f wide", a->label, a->r.x, a->r.w), wrong(name, k, s);
    if (!a->label || !*a->label) wrong(name, k, "something to touch has no name");
    int part = bubble_part(b, a->what, a->r.x + a->r.w / 2, a->r.y + a->r.h / 2);
    if ((a->what == HIT_MEDIA || a->what == HIT_REACTION) && part < 0) wrong(name, k, "a touch in the middle of it finds nothing");
  }
  if (l->kind == LINE_MESSAGE && !*bubble_spoken(b)) wrong(name, k, "says nothing");
  bubble_draw_lifted(b, r, 1), bubble_draw_lifted(b, (AzRect){10, 10, r.w * 1.02f, r.h / 2}, 1);
  az_end();
  az_unlock();
  bubble_drop(b);
}
static uint32_t dice(uint32_t n) { static uint64_t s = 88172645463325252; return s ^= s << 13, s ^= s >> 7, s ^= s << 17, (uint32_t)(s >> 16) % n; }
static void check(void) {
  const float widths[] = {320, 375, 402, 440, 700}, scales[] = {1, .82f, 1.65f};
  for (int i = 0; i < count; i++)
    for (int w = 0; w < N(widths); w++)
      for (int t = 0; t < N(scales); t++)
        for (int how = 0; how < 4; how++) check_one(lines[i], names[i], (BubbleLook){how & 1, widths[w], scales[t], how >> 1});
  // The second photo of a grid is where a touch of it says it is.
  for (int i = 0; i < count; i++) {
    if (lines[i]->photo_count < 2) continue;
    Bubble *b = bubble_new(lines[i], (BubbleLook){false, 402, 1, false});
    for (int j = 0; j < lines[i]->photo_count; j++) {
      AzCorners c;
      AzRect r = bubble_photo(b, j, &c);
      if (bubble_part(b, HIT_MEDIA, r.x + r.w / 2, r.y + r.h / 2) != j) wrong(names[i], (BubbleLook){}, "another photo than the one that was touched");
    }
    bubble_drop(b);
  }
  // What stands beside a bubble must not be what makes it move: seen, or followed by another, it is as high as before.
  Line *l;
  message("moves", SAID_TEXT, "Ok", true, &l);
  float before[2];
  for (int i = 0; i < 2; i++) {
    l->latest_mine = true, l->seen = l->typing_count = i, l->typing = &(Reader){.who = "@tobi:x", .name = "tobi"};
    Bubble *b = bubble_new(l, (BubbleLook){false, 402, 1, false});
    before[i] = bubble_high(b), bubble_drop(b);
  }
  if (before[0] != before[1]) wrong("seen", (BubbleLook){}, "makes the line another height");
  // Any of it with any of the rest.
  const char *texts[] = {NULL, "", "Ok", LONG, "שלום", "👍🏽", "a\nb\n\nc", "https://example.org/x"};
  for (int i = 0; i < 4096; i++) {
    Line *r = aza_snap_new(sizeof *r, NULL);
    Item it = {.id = "any", .kind = ITEM_MESSAGE};
    Message *m = &it.m;
    *m = (Message){.event = dice(4) ? "$a" : NULL, .who = "@a:b", .name = dice(4) ? "Ann" : NULL, .at = NOON, .said = (Said)dice(16), .text = texts[dice(8)], .html = dice(4) ? NULL : texts[dice(8)], .file = dice(2) ? "a.txt" : NULL, .mine = dice(2), .edited = !dice(3), .jumbo = !dice(8),
                   .sending = !dice(5), .failed = !dice(6), .gone = dice(2) ? -1 : dice(100) / 100., .lasts = dice(9000000), .bytes = dice(1 << 30), .reactions = gave, .reaction_count = dice(3) ? 0 : (int)dice(8), .readers = readers, .reader_count = dice(2) ? 0 : (int)dice(7),
                   .reply = dice(3) ? NULL : (const Quote *[]){&quote, &pictured, &coming}[dice(3)], .thread_count = dice(3) ? 0 : (int)dice(400), .thread_latest = texts[dice(8)], .thread_who = dice(2) ? readers[0] : (Reader){}, .wave = dice(2) ? wave : NULL, .wave_count = (int)dice(97)};
    if (dice(3)) m->media = (Media){.source = dice(4) ? "mxc://a/b" : NULL, .w = (int)dice(5000), .h = (int)dice(5000), .moves = dice(2)};
    *r = (Line){.key = 1, .kind = LINE_MESSAGE, .item = &it, .grouped = dice(2), .tail = dice(2), .dm = dice(2), .in_thread = dice(2), .highlighted = !dice(4), .pinned = !dice(4), .for_you = !dice(4), .latest_mine = m->mine && dice(2), .seen = (int)dice(3), .link = dice(4) ? NULL : dice(2) ? &card : &bare_card};
    check_one(r, "made up", (BubbleLook){dice(2), (float)(320 + dice(500)), .8f + dice(90) / 100.f, dice(2)});
    aza_snap_drop(r);
  }
  BubbleLook k = {true, 440, 1.65f, true};
  char name[32];
  bubble_look_name(k, name);
  if (strlen(name) >= 31) wrong(name, k, "is too long a name");
  printf("%d wrong\n", bad);
}

// ---- how long
// Of this thread alone: the Mac is shared, and what others do would be counted otherwise.
static double own(void) { struct timespec t; clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t); return t.tv_sec + t.tv_nsec / 1e9; }

static void bench(void) {
  for (int rows = 0; rows < 2; rows++) {
    BubbleLook k = {rows, 402, 1, false};
    double worst = 0, all = 0, plain = 0;
    const char *usual[] = {"theirs, last of two", "mine, long", "mine, middle", "photo", "voice", "reactions", "html", "japanese", "hebrew"};
    size_t bytes = 0, plain_bytes = 0, most = 0;
    int slow = 0, big = 0, plains = 0;
    for (int i = 0; i < count; i++) {
      bubble_drop(bubble_new(lines[i], k));
      double t = 1e9;
      for (int part = 0; part < 8; part++) {                  // the best of eight: what is slower was held up
        double from = own();
        for (int j = 0; j < 16; j++) bubble_drop(bubble_new(lines[i], k));
        t = fmin(t, (own() - from) / 16 * 1e6);
      }
      Bubble *b = bubble_new(lines[i], k);
      size_t n = bubble_bytes(b);
      bubble_drop(b);
      for (int u = 0; u < N(usual); u++)
        if (!strcmp(names[i], usual[u])) printf("  %5.1f us %5zu bytes  %s\n", t, n, names[i]);
      all += t, bytes += n;
      if (t > worst) worst = t, slow = i;
      if (n > most) most = n, big = i;
      if (lines[i]->item && lines[i]->item->m.said == SAID_TEXT && !lines[i]->item->m.html && !lines[i]->item->m.reaction_count && !lines[i]->item->m.thread_count) plain += t, plain_bytes += n, plains++;
    }
    printf("%s: %.1f us a line, %.0f bytes; of words alone %.1f us, %.0f bytes; the slowest %.1f us (%s), the largest %zu bytes (%s)\n", rows ? "rows" : "bubbles", all / count, (double)bytes / count, plain / plains, (double)plain_bytes / plains, worst, names[slow], most, names[big]);
    Bubble *made[MOST];
    for (int i = 0; i < count; i++) made[i] = bubble_new(lines[i], k);
    double t = own();
    for (int j = 0; j < 100; j++)
      for (int i = 0; i < count; i++) {
        if (i % 16 == 0) az_begin(402, 874, 3, now += .008), az_hot_begin();
        bubble_draw(made[i], 0, 0, 1, i);
        if (i % 16 == 15 || i == count - 1) az_end();
      }
    printf("  drawn in %.2f us a line\n", (own() - t) / 100 / count * 1e6);
    for (int i = 0; i < count; i++) bubble_drop(made[i]);
  }
}

static const char *bubble_said(const Bubble *b) {             // what can be touched in it
  int n;
  static char all[4096];
  all[0] = 0;
  az_begin(402, 874, 3, now += .008), az_hot_begin();
  bubble_draw(b, 0, 0, 1, 0);
  const AzHot *h = az_hots(&n);
  for (int i = 0; i < n; i++) if (h[i].what == HIT_ALL) strlcat(all, h[i].label, sizeof all);
  az_end();
  return all;
}
// Words of which none comes twice, for the system keeps what it has set once: another each time this is called. Thai has no blanks to tell words by.
static size_t new_word(char *to, int kind) {
  static uint32_t made;
  uint32_t v = made++;
  size_t n = 0;
  for (int i = 0; i < 6; i++) {
    uint32_t c = kind == 1 ? 0x627 + v % 8 : kind == 2 ? 0xe01 + v % 32 : 'a' + v % 26;
    v = kind == 1 ? v / 8 : kind == 2 ? v / 32 : v / 26;
    if (c < 0x80) to[n++] = (char)c;
    else if (c < 0x800) to[n++] = (char)(0xc0 | c >> 6), to[n++] = (char)(0x80 | (c & 63));
    else to[n++] = (char)(0xe0 | c >> 12), to[n++] = (char)(0x80 | (c >> 6 & 63)), to[n++] = (char)(0x80 | (c & 63));
  }
  if (kind != 2) to[n++] = ' ';
  return n;
}
// The longest messages there can be, by whoever means it badly: what it costs to lay one out, which bubble.c cuts, and one as long as may still be made in a frame.
// What they take is only said: it hangs on what else the Mac does. Held is that they are cut.
static int longest(void) {
  int whole = 0;
  static char s[65537];
  const char *kinds[] = {"plain words", "a slanted one", "arabic", "runs of a letter, bold and plain", "line breaks", "addresses", "japanese", "list items", "slanted, no word twice", "arabic, no word twice", "thai, no word twice"};
  const char *of[] = {"we could take the early train and have breakfast there, ", "we could take the early train and have breakfast there, ", "\u0645\u0631\u062d\u0628\u0627 \u0646\u0644\u062a\u0642\u064a \u063a\u062f\u0627 ", "<b>a</b>b", "a\n", "a.co ", "\u660e\u65e5\u306e\u671d\u3001\u99c5\u3067", "<li>a", NULL, NULL, NULL};
  for (int i = 0; i < N(kinds); i++) {
    printf("  %-34s", kinds[i]);
    for (int small = 0; small < 2; small++) {
      size_t all = small ? 1 << 11 : 65536, k = 0;
      char word[64];
      while (true) {
        size_t n = of[i] ? strlen(of[i]) : new_word(word, i - 8);
        if (k + n > all) break;
        memcpy(s + k, of[i] ? of[i] : word, n), k += n;
      }
      s[k] = 0;
      bool html = i == 3 || i == 7;
      Line *l;
      int was = count;
      Message *m = message("long", i == 1 || i == 8 ? SAID_EMOTE : SAID_TEXT, html ? "x" : s, false, &l);
      if (html) m->html = s;
      count = was;
      double first = own(), best = 1e9;
      Bubble *b = bubble_new(l, (BubbleLook){false, 402, 1, false});
      first = own() - first;
      for (int j = 0; j < 4; j++) {
        double from = own();
        bubble_drop(bubble_new(l, (BubbleLook){false, 402, 1, false}));
        best = fmin(best, own() - from);
      }
      if (!small && !strstr(bubble_said(b), "Show all")) whole++, printf(" NOT CUT ");
      if (small && strstr(bubble_said(b), "Show all")) whole++, printf(" CUT ");
      printf("%s first %6.2f ms, again %6.2f, %4.0f kB", small ? "  |  2^11 bytes:" : "64 KB:", first * 1e3, best * 1e3, (double)bubble_bytes(b) / 1024);
      bubble_drop(b), aza_snap_drop(l);
    }
    printf("\n");
  }
  return whole;
}

int main(int argc, char **argv) {
  @autoreleasepool {
    setvbuf(stdout, NULL, _IOLBF, 0);
    NSString *here = NSProcessInfo.processInfo.environment[@"ENGINE"] ?: @"../.deps/std/engine";
    NSData *font = [NSData dataWithContentsOfFile:[here stringByAppendingPathComponent:@"assets/SF.ttf"]];
    if (!font) return fprintf(stderr, "run it from ios/, or say ENGINE=…/ui/engine\n"), 2;
    az_init(font.bytes, font.length);
    az_system_letters();
    az_photo_find = found;
    format_now = NOON + 86400000;
    theme_start();
    looks_like(true);
    all_lines();
    const char *how = argc > 1 ? argv[1] : "";
    az_begin(402, 874, 3, now), az_end();
    if (!strcmp(how, "check")) return check(), bad > 0;
    if (!strcmp(how, "bench")) { int whole = longest(); bench(); return whole; }
    dev = MTLCreateSystemDefaultDevice(), queue = [dev newCommandQueue];
    gpu = az_gpu(dev, [here stringByAppendingPathComponent:@"build"], (AzRoom){1, 1, 1});
    az_gpu_ready(gpu, MTLPixelFormatBGRA8Unorm);
    if (!strcmp(how, "shots") && argc > 2) shots(@(argv[2]), argc > 3 ? atoi(argv[3]) : -1, argc > 4 ? argv[4] : NULL);
  }
  return 0;
}
#endif
