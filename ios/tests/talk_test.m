// A conversation as somebody uses it, on fake.c's account and without the GPU: where it stands, what a finger does to it, what is told of it: ios/tests/talk_test.sh
#ifdef TEST_TALK
#import <Foundation/Foundation.h>
#define Rect AzRect
#include "talk_page.h"
#include "core.h"
#undef Rect
#include "fake.h"
#include <unistd.h>

void az_system_letters(void);                                 // metal.m
static AzApp app;
static float WIDE = 402;
#define W WIDE
static const float H = 874;
static double now = 1000;
static float keyboard;
static int wrong, asked;
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
static const double A_FRAME = 32;                             // everything takes several times as long: only what is grossly wrong is seen
#else
static const double A_FRAME = 4;                              // milliseconds of our own time, at most
#endif
float (*az_keyboard_stand_in)(void);
static float keys(void) { return keyboard; }

#define IS(what, ...) (asked++, (what) ? (void)0 : (wrong++, printf("%d: ", __LINE__), printf(__VA_ARGS__), printf("\n")))
static double slowest;                                         // of the frames since it was set to 0
static double worked(void) {                                  // milliseconds this thread was at work, however busy the Mac is
  struct timespec t;
  clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
  return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}
static bool frame(void) {
  now += 1 / 120.;
  double from = worked();
  az_lock();
  bool more = app.step(1 / 120.f, now);
  az_begin(W, H, 3, now);
  app.draw(W, H, 3, now, (AzRect){0, 59, W, H - 93});
  az_end();
  az_unlock();
  slowest = fmax(slowest, worked() - from);
  return more;
}
static void run(double s) {
  for (int n = (int)ceil(s * 120), i = 0; i < n; i++) {
    frame();
    if (i % 16 == 0) fake_settle();
  }
}
static void rest(void) {
  for (int n = 0; n < 480; n++) {
    if (n % 16 == 0) fake_settle();
    if (!frame() && n > 48) break;
  }
}
static void touch(AzPhase p, float x, float y) { az_lock(), app.touch(p, x, y, now), az_unlock(); }
static void tap(float x, float y) { touch(AZ_TOUCH, x, y), run(.05), touch(AZ_UP, x, y); }
static void drag(float x, float y, float dx, float dy, float seconds, bool let_go) {
  int n = (int)(seconds * 120);
  touch(AZ_TOUCH, x, y);
  for (int i = 1; i <= n; i++) frame(), touch(AZ_MOVE, x + dx * i / n, y + dy * i / n);
  if (let_go) touch(AZ_UP, x + dx, y + dy);
}
static AzHot named(int what, const char *has) {               // the last, of those nothing lies over
  int n;
  const AzHot *all = az_hots(&n);
  for (int i = n; i-- > az_hots_above();)
    if (all[i].what == what && (!has || (all[i].label && strstr(all[i].label, has)))) return all[i];
  return (AzHot){};
}
static void press(int what, const char *has) {
  AzHot h = named(what, has);
  IS(h.what, "nothing to touch: %d %s", what, has ? has : "");
  if (h.what) tap(h.r.x + h.r.w / 2, h.r.y + h.r.h / 2);
}
typedef struct { AzHot at[128]; int n; } Seen;
static Seen seen(void) {                                      // the rows, by which thing each is
  Seen s = {};
  int n;
  const AzHot *all = az_hots(&n);
  for (int i = 0; i < n && s.n < 128; i++)
    if (all[i].what == HIT_ROW) s.at[s.n++] = all[i], s.at[s.n - 1].label = NULL;
  return s;
}
static float moved(const Seen *a, const Seen *b) {            // the furthest any row that is in both went
  float most = 0;
  int both = 0;
  for (int i = 0; i < a->n; i++)
    for (int j = 0; j < b->n; j++)
      if (a->at[i].n == b->at[j].n) both++, most = maxf(most, fabsf(a->at[i].r.y + a->at[i].r.h - b->at[j].r.y - b->at[j].r.h));
  return both ? most : 1e6f;
}
static void go(const char *id, const char *event) { az_lock(), go_chat(id, event), az_unlock(); }
static void back(void) { az_lock(), go_back(), az_unlock(), rest(); }
static void done_with(const char *name) { printf("%-52s %s\n", name, wrong ? "" : "right"); }

#define P "!paradoxes:example.org"
static Draft *its_draft(void) { return draft(P, NULL); }

static float words_at;                                        // where some words were written in the last frame: known also while the page comes in, when nothing can be touched
static void written(const char *s, AzRect r, TextStyle t) {
  if (s && strstr(s, "rather be")) words_at = r.y;               // of the last but one: the list of chats shows the last one too
}
static void opens(bool cold) {
  az_text_seen = written;
  words_at = -1;
  double from = worked();
  go(P, NULL);
  frame();
  printf("  opened and drawn in %.2f ms\n", worked() - from);
  float first = words_at, most = 0;
  if (cold && first < 0) {                                    // nothing of it was read yet: as soon as it is
    for (int i = 1; i < 32 && first < 0; i++) fake_settle(), frame(), first = words_at, printf("read cold: there in frame %d\n", i + 1);
  }
  IS(first > 0, "its messages aren’t in the frame of the tap");
  for (int i = 0; i < 240; i++) {
    if (i % 16 == 0) fake_settle();
    frame(), most = maxf(most, fabsf(words_at - first));
  }
  az_text_seen = NULL;
  IS(most < .5f, "it moved by %.1f after its first frame", most);
  IS(seen().n > 3 && !named(HIT_DOWN, NULL).what, "it isn’t at its end");
  back();
  done_with("opens at once, at its end, and stays");
}
static void comes(void) {
  go(FAKE_LONG, NULL), rest();
  drag(200, 300, 0, 400, .1f, true), rest();
  Seen before = seen();
  for (int i = 0; i < 3; i++) fake_say(FAKE_LONG, "mira", "while you read further up"), rest();
  Seen after = seen();
  IS(moved(&before, &after) < .01f, "what came moved it by %.2f", moved(&before, &after));
  IS(named(HIT_DOWN, "3 new messages").what, "the way down says “%s”", named(HIT_DOWN, NULL).label ?: "nothing");
  press(HIT_DOWN, NULL), rest();
  IS(!named(HIT_DOWN, NULL).what, "it didn’t go down");
  drag(200, 300, 0, 400, .1f, true), rest();
  Seen left = seen();
  back();
  go(FAKE_LONG, NULL), rest();
  Seen again = seen();
  IS(moved(&left, &again) < .5f, "it was left elsewhere: %.1f", moved(&left, &again));
  fake_say(FAKE_LONG, "mira", "and one more"), rest();
  IS(named(HIT_DOWN, "new message").what, "reopened further up, what comes isn’t counted: “%s”", named(HIT_DOWN, NULL).label ?: "nothing");
  press(HIT_DOWN, NULL), rest();
  back();
  done_with("what comes moves nothing, is counted; a place is kept");
}
static void jumps(void) {
  go(FAKE_LONG, NULL), rest();
  drag(200, 300, 0, 300, .1f, true), rest();
  Seen before = seen();
  go(FAKE_LONG, "$fiveyear-300"), rest();
  Seen there = seen();
  IS(moved(&before, &there) > 100, "it went nowhere");
  IS(named(HIT_DOWN, "Back to where you were").what, "no way back: “%s”", named(HIT_DOWN, NULL).label ?: "nothing");
  press(HIT_DOWN, NULL), rest();
  Seen after = seen();
  IS(moved(&before, &after) < .5f, "back, but %.1f off", moved(&before, &after));
  press(HIT_DOWN, NULL), rest();
  back();
  done_with("to a message and back again");
}
// Every page is laid out while nothing moves; then what was guessed of them can be held against what they are.
static void guesses(bool in_rows, float wide) {
  az_lock();
  Looks l = looks;
  l.rows = in_rows, looks_set(&l);
  az_unlock();
  WIDE = wide;
  go(FAKE_LONG, NULL), rest(), run(1.2);
  char name[32];
  bubble_look_name((BubbleLook){.rows = in_rows, .width = wide, .text = text_scale}, name);
  az_lock();
  Talk *t = talk_open(FAKE_LONG, TALK_ROOM, NULL);
  int n = talk_pages(t), left = n;
  int64_t some;
  az_unlock();
  for (int i = 0; i < 1000 && left; i++) {
    usleep(4000), frame();
    az_lock(), left = talk_unmeasured(t, name, LIVE, &some, 1), az_unlock();
  }
  // The newest first, and none left out; how far it came by now is the Mac's business.
  az_lock();
  int laid = 0, skipped = 0;
  for (int i = n; i--;) {
    int64_t page = talk_page(t, i);
    if (page == LIVE) continue;
    bool known = talk_page_tall(t, page, name).known;
    laid += known, skipped += !known && left && page > some;
  }
  int64_t one = talk_page(t, n - 2);
  az_unlock();
  IS(laid && !skipped, "%d pages laid out, %d left out on the way", laid, skipped);
  int count;
  const Line **l_ = talk_lines_quietly(t, one, &count);
  double from = worked();
  for (int i = 0; i < count; i++) bubble_drop(bubble_new(l_[i], (BubbleLook){.rows = in_rows, .width = wide, .text = text_scale}));
  double took = worked() - from;
  lines_free(l_, count);
  printf("  %d of %d pages laid out by now; a page of %d rows takes %.2f ms\n", laid, n - 1, count, took);
  double guessed = 0, is = 0, off = 0;
  az_lock();
  for (int i = 0; i < n; i++) {
    if (talk_page(t, i) == LIVE) continue;
    PageTall p = talk_page_tall(t, talk_page(t, i), name);
    float g = bubble_guess(&p, (BubbleLook){.rows = in_rows, .width = wide, .text = text_scale}, false);
    if (p.known) guessed += g, is += p.tall, off += fabsf(g - p.tall);
  }
  talk_close(t);
  az_unlock();
  printf("  %s at %.0f: %.0f points, guessed %.0f; a page is off by %.1f%%\n", in_rows ? "rows" : "bubbles", wide, is, guessed, is ? off / is * 100 : 0);
  IS(is && fabs(guessed - is) < is * .2, "all of it is guessed wrong by more than a fifth");
  back();
  az_lock(), l.rows = false, looks_set(&l), az_unlock();
  WIDE = 402;
}
static void answers(void) {
  go(P, NULL), rest();
  Seen s = seen();
  AzRect r = s.at[s.n - 2].r;
  float y = r.y + r.h / 2, way = prefs.reply_rightwards ? 1 : -1, x = 200;
  drag(x, y, way * 50, 0, .25f, false), run(.1), touch(AZ_UP, x + way * 50, y), rest();
  IS(!its_draft()->reply, "50 points were enough");
  drag(x, y, way * 70, 0, .25f, false), run(.1), touch(AZ_UP, x + way * 70, y), rest();
  IS(its_draft()->reply, "70 points were not enough");
  az_lock(), draft_reply(its_draft(), NULL), write_focus(false), az_unlock(), rest();
  back();
  done_with("a message pulled 55 points is answered");
}
static void held(void) {
  go(P, NULL), rest();
  Seen s = seen();
  AzHot h = s.at[s.n - 2];
  float x = W / 2, y = h.r.y + h.r.h / 2;
  const AzHot *on = az_hots(&(int){0});
  (void)on;
  x = 80;
  touch(AZ_TOUCH, x, y), run(.24);
  IS(!az_lifted(), "held before 256 ms");
  run(.04);
  IS(az_lifted(), "not held after 280 ms");
  run(.3), touch(AZ_UP, x, y), rest();
  IS(az_lifted(), "letting go without having moved took it away");
  IS(named(9300, NULL).what || named(HIT_LISTED, "React").what, "no reactions");
  az_lock(), az_back(), az_unlock(), rest();
  IS(!az_lifted(), "still up");
  touch(AZ_TOUCH, x, y), run(.1), touch(AZ_MOVE, x + 4, y), run(.3);
  IS(!az_lifted(), "held though it went aside");
  touch(AZ_UP, x + 4, y), rest();
  if (az_lifted()) az_lock(), az_lift_back(), az_unlock(), rest();
  fake_did_clear();
  tap(x, y), run(.08), tap(x, y), rest();
  IS(strstr(fake_did, "react"), "two taps gave no reaction: %.200s", fake_did);
  back();
  done_with("held at 256 ms, not aside; two taps react");
}
static void keyboard_moves(void) {
  go(P, NULL), rest();
  Seen a = seen();
  float before = a.at[a.n - 1].r.y + a.at[a.n - 1].r.h, most = 0;
  AzHot field = named(IN_WRITE, NULL);
  float gap = 0;
  (void)field;
  for (int i = 0; i <= 40; i++) {
    keyboard = 336 * ease(i, 0, 40);
    frame();
    Seen s = seen();
    float foot = s.at[s.n - 1].r.y + s.at[s.n - 1].r.h, should = before - maxf(az_keyboard() - 34, 0) - (kit_stands(maxf(az_keyboard(), 34), 34).over - kit_stands(34, 34).over);   // the bar comes closer to a keyboard than to the foot
    gap = foot - should, most = maxf(most, fabsf(gap));
  }
  IS(most < .5f, "the last message and the keyboard were %.1f apart", most);
  keyboard = 0, rest();
  back();
  done_with("the keyboard moves all of it as one");
}
// Long ones in writing the system sets word by word, and no word twice, for it keeps what it has set: laid out in a frame, one takes several frames' time.
static char *no_word_twice(int kind) {
  static uint32_t made;
  AzaBuf b = {};
  while (b.length < 1 << 15) {
    uint32_t v = made++ * 2654435761u;
    for (int i = 0; i < 6; i++, v >>= 5) {
      uint32_t c = kind == 0 ? 0xe01 + v % 32 : kind == 1 ? 0x627 + v % 8 : 'a' + v % 26;
      if (c < 0x80) aza_add_byte(&b, (uint8_t)c);
      else if (c < 0x800) aza_add_byte(&b, (uint8_t)(0xc0 | c >> 6)), aza_add_byte(&b, (uint8_t)(0x80 | (c & 63)));
      else aza_add_byte(&b, (uint8_t)(0xe0 | c >> 12)), aza_add_byte(&b, (uint8_t)(0x80 | (c >> 6 & 63))), aza_add_byte(&b, (uint8_t)(0x80 | (c & 63)));
    }
    if (kind) aza_add_byte(&b, ' ');
  }
  return b.at;
}
static void long_one(int kind) {
  char *s = no_word_twice(kind);
  AzaBuf b = {};
  aza_add_format(&b, "{\"who\":\"mira\",\"kind\":\"%s\",\"text\":\"%s\"}", kind == 2 ? "emote" : "text", s);
  fake_say_as(FAKE_LONG, b.at);
  aza_free(&b), free(s);
}
static float apart(const Seen *a, const Seen *b) {            // rows that are in both go the same way together: by how much one didn't
  float least = 1e9f, most = -1e9f;
  for (int i = 0; i < a->n; i++)
    for (int j = 0; j < b->n; j++) {
      if (a->at[i].n != b->at[j].n || a->at[i].r.h != b->at[j].r.h) continue;   // cut by the edge, it can't be told
      float by = b->at[j].r.y - a->at[i].r.y;
      least = minf(least, by), most = maxf(most, by);
    }
  return most > least ? most - least : 0;
}
static void long_ones(bool thrown) {
  double best = 1e9;
  float jumped = 0;
  for (int round = 0; round < 3; round++) {                   // the best of three: what a frame does itself it does each time, what the Mac does it doesn't
    go(FAKE_LONG, NULL), rest();
    if (thrown) drag(200, 250, 0, 450, .08f, true);
    slowest = 0;
    Seen was = seen();
    for (int i = 0; i < 150; i++) {
      if (i % 20 == 4 && i < 60) long_one(i / 20);
      if (i == 60) fake_say(FAKE_LONG, "tobi", "and after them");
      frame();
      if (i % 4 == 0) usleep(4000);                           // the other thread has its time in a real frame too
      Seen is = seen();
      jumped = maxf(jumped, apart(&was, &is));
      was = is;
    }
    for (int i = 0; i < 2000 && !named(thrown ? HIT_DOWN : HIT_ROW, thrown ? "4 new" : "and after them").what; i++) usleep(2000), frame();
    IS(named(thrown ? HIT_DOWN : HIT_ROW, thrown ? "4 new" : "and after them").what, "not all came: “%s”", named(HIT_DOWN, NULL).label ?: "nothing");
    if (thrown) press(HIT_DOWN, NULL);
    rest(), usleep(320000), rest();                          // looked at for 256 ms, by the real clock, it is read: else it opens there again
    Seen s = seen();
    IS(s.n < 3, "%d rows on the screen, and the last of the long ones isn’t right over what came after it", s.n);
    fake_react(FAKE_LONG, 1, "tobi", "👍"), fake_settle();     // it is another bubble then: shown as it was until that is there
    for (int i = 0; i < 128 && !named(HIT_REACTION, NULL).what; i++) usleep(2000), frame();
    // It is on the upper corner of a message that is higher than the screen: that it was laid out anew is seen by nothing having moved.
    rest();
    best = fmin(best, slowest);
    back();
  }
  printf("  the slowest frame took %.2f ms, and no row went %.2f points apart from the others\n", best, jumped);
  IS(best < A_FRAME, "a frame took %.2f ms", best);
  IS(jumped < .5f, "a row jumped by %.1f", jumped);
  done_with(thrown ? "long ones come while it is thrown" : "long ones come while it stands at its end");
}
static void yours(void) {                                     // as long: typed, then sent
  double best = 1e9;
  for (int round = 0; round < 3; round++) {
    go(FAKE_LONG, NULL), rest();
    char *s = no_word_twice(round);
    az_lock();
    Draft *d = draft(FAKE_LONG, NULL);
    draft_set(d, s, 0, 0);
    az_unlock();
    for (int i = 0; i < 60; i++) frame(), usleep(4000);
    slowest = 0;
    az_lock();
    Talk *t = talk_open(FAKE_LONG, TALK_ROOM, NULL);
    draft_send(d, t), talk_close(t);
    az_unlock();
    char start[16] = "";
    az_copy_text(start, sizeof start, s);
    frame(), frame();
    best = fmin(best, slowest);
    rest();
    IS(named(HIT_ROW, start).what, "yours isn’t there");
    usleep(320000), rest(), free(s), back();
  }
  printf("  yours, sent: %.2f ms for its first frames\n", best);
  IS(best < A_FRAME, "yours took %.2f ms", best);
  done_with("a long one of yours stands there at once");
}
static void several(void) {
  go(P, NULL), rest();
  Seen s = seen();
  AzHot h = s.at[s.n - 2];
  touch(AZ_TOUCH, 80, h.r.y + h.r.h / 2), run(.5), touch(AZ_UP, 80, h.r.y + h.r.h / 2), rest();
  float x = 0, y = 0;
  static const char *const way[] = {"More…", "Select"};      // what is seldom done is a step further
  for (int k = 0; k < 2; k++) {
    int n;
    const AzHot *all = az_hots(&n);
    x = 0;
    for (int i = az_hots_above(); i < n; i++)
      if (all[i].label && !strcmp(all[i].label, way[k])) x = all[i].r.x + 40, y = all[i].r.y + all[i].r.h / 2;
    if (!k && x) tap(x, y), rest();
  }
  IS(x, "it can’t be chosen");
  tap(x, y), rest();
  IS(named(HIT_CHOOSE, "Chosen").what, "the one that was held isn’t chosen");
  IS(named(HIT_MANY, "Forward").what && named(HIT_CANCEL, "Done choosing").what, "nothing to do with them");
  press(HIT_CANCEL, "Done choosing"), rest();
  IS(!named(HIT_CHOOSE, NULL).what, "still choosing");
  back();
  done_with("several are chosen");
}

int main(void) {
  @autoreleasepool {
    setvbuf(stdout, NULL, _IOLBF, 0);
    NSData *font = [NSData dataWithContentsOfFile:@".deps/std/engine/assets/SF.ttf"];
    az_init(font.bytes, font.length);
    az_system_letters();                                      // what the font lacks costs what it does on a phone
    az_keyboard_stand_in = keys;
    keychain_set("account", "{\"folder\":\"chat/made-up\",\"key\":\"AAECAwQFBgcICQoLDA0ODxAREhMUFRYXGBkaGxwdHh8=\"}");
    app = ui_open();
    az_lock(), looks_system(true), you_boot(), az_unlock();
    for (bool opens = true; opens;) {                         // `now` is made up, the threads that open the account aren't
      usleep(4000), frame();
      az_lock(), opens = you()->are != YOU_READY && you()->are != YOU_FAILED, az_unlock();
    }
    fake_settle(), run(.2), rest();
    fake_typing(P, "dex", false), fake_settle(), rest();       // that would come a moment after the messages, and move them
    if (!getenv("GUESSES")) {
    opens(true), opens(false), comes(), jumps(), answers(), held(), keyboard_moves(), several(), long_ones(true), long_ones(false), yours();
    } else {
      const char *how = getenv("GUESSES");
      guesses(*how == 'r', strstr(how, "320") ? 320 : 402);
      done_with("all pages laid out, and guessed well before");
    }
    printf("%d of %d right\n", asked - wrong, asked);
    fflush(stdout);
    _exit(wrong > 0);
  }
}
#endif
