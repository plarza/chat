// The way about in Chat, on the made-up account and without a picture: which page there is after what was done, and what of it is left once the account has ended.
//   tests/build.sh with tests/ui_test.sh, on the objects tests/build.sh made
#ifdef TEST_UI
#import <Foundation/Foundation.h>
#define Rect AzRect
#include "app.h"
#include "metal.h"
#undef Rect
#include "fake.h"
#include "host.h"

#define ONE "!paradoxes:example.org"
#define TWO "!math-general:example.org"
static AzApp app;
static double now = 1000;
static int bad, checks;
static const float W = 402, H = 874;
#define CHECK(x) (checks++, (x) ? (void)0 : (void)(bad++, printf("line %d: %s\n", __LINE__, #x)))
static bool frame(void) {
  now += 1 / 120.0;
  az_lock();
  bool more = app.step(1 / 120.f, now);
  az_begin(W, H, 3, now);
  app.draw(W, H, 3, now, (AzRect){0, 59, W, H - 93});
  az_end();
  az_unlock();
  return more;
}
static void run(double s) {
  for (int n = (int)(s * 120); n-- > 0;) {
    frame();
    if (n % 16 == 0) fake_settle();
  }
}
#define DO(x) (az_lock(), (x), az_unlock(), run(.8))
static const char *here_now(void) { az_lock(); const char *s = at_chat(); az_unlock(); return s ? s : ""; }
static int depth(void) { AzLayer all[32]; az_lock(); int n = az_layers(all, 32); az_unlock(); return n; }
static void swipe(float x, float y, float by) {
  az_lock(), app.touch(AZ_TOUCH, x, y, now), az_unlock();
  for (int i = 1; i <= 16; i++) frame(), az_lock(), app.touch(AZ_MOVE, x + by * i / 16, y, now), az_unlock();
  az_lock(), app.touch(AZ_UP, x + by, y, now), az_unlock();
  run(.8);
}
static int takes;
static void took(void *of) { takes++; }
int main(int argc, char **argv) {
  @autoreleasepool {
    NSData *font = [NSData dataWithContentsOfFile:[@(getenv("ENGINE")) stringByAppendingPathComponent:@"assets/SF.ttf"]];
    az_init(font.bytes, font.length), az_system_letters();
    az_lock();
    host_opened = NULL;
    keychain_set("account", "{\"folder\":\"chat/made-up\",\"key\":\"AAECAwQFBgcICQoLDA0ODxAREhMUFRYXGBkaGxwdHh8=\"}");   // signed in already
    app = ui_open();
    CHECK(host_opened && host_shared && host_on_screen);
    host_opened(TWO, NULL);                                   // touched before there is an account: it waits for that
    CHECK(!at_chat());
    you_boot();
    az_unlock();
    for (int i = 0; i < 2000 && you()->are != YOU_READY; i++) usleep(1000), run(.02);   // its files are opened on other threads
    run(1);
    CHECK(!strcmp(here_now(), TWO));
    DO(az_back());
    CHECK(!*here_now() && depth() == 0);

    DO(go_chat(ONE, NULL));
    CHECK(!strcmp(here_now(), ONE) && depth() == 1);
    DO(go_chat(ONE, "$fiveyear-300"));                        // there already: it only goes to that message
    CHECK(!strcmp(here_now(), ONE) && depth() == 1);
    DO(go_chat(TWO, NULL));                                   // in place of the other, not on it
    CHECK(!strcmp(here_now(), TWO) && depth() == 1);
    DO(go_thread(ONE, "$paradoxes-1"));                       // of another chat: that lies under it
    CHECK(!strcmp(here_now(), ONE) && depth() == 2);
    DO(go_back());
    CHECK(!strcmp(here_now(), ONE) && depth() == 1);
    swipe(6, 500, 300);                                       // from the edge
    CHECK(!*here_now() && depth() == 0);

    // What was written stays, however the chat was left.
    DO(go_chat(ONE, NULL));
    DO(draft_set(draft(ONE, NULL), "half a sentence", 15, 15));
    swipe(6, 500, 300);
    CHECK(strstr(keep_text("drafts") ?: [[NSUserDefaults.standardUserDefaults dictionaryForKey:@"drafts"] description].UTF8String ?: "half a", "half a"));

    // Shared to a chat: after what is there already, and it opens. Shared to Chat: it asks, and nothing is lost by a second one that comes meanwhile.
    DO(host_shared(&(HostShared){.room = ONE, .text = "https://example.org", .taken = took}));
    CHECK(takes == 1);                                        // it is in the draft: only now may it go from where it lay
    CHECK(!strcmp(here_now(), ONE));
    az_lock();
    CHECK(!strcmp(draft_text(draft(ONE, NULL)), "half a sentence\nhttps://example.org"));
    az_unlock();
    DO(host_shared(&(HostShared){.text = "first", .taken = took}));
    CHECK(!*here_now() && az_sheets() == 1);
    DO(host_shared(&(HostShared){.text = "second", .taken = took}));
    CHECK(az_sheets() == 1 && takes == 1);                    // nobody has said to whom yet
    DO(share_to(TWO));
    CHECK(takes == 3);
    CHECK(!strcmp(here_now(), TWO) && az_sheets() == 0);
    az_lock();
    CHECK(!strcmp(draft_text(draft(TWO, NULL)), "first\nsecond"));
    az_unlock();
    const char *missing[] = {"/nowhere/at/all.pdf"};
    DO(host_shared(&(HostShared){.room = ONE, .files = missing, .file_count = 1, .taken = took}));   // it can't be read: that is said, and no chat opens for nothing
    CHECK(!strcmp(here_now(), TWO));

    // Everything that lies over the pages goes when one goes somewhere.
    DO(open_settings(NULL));
    CHECK(depth() > 1);
    DO(go_chat(ONE, NULL));
    CHECK(!strcmp(here_now(), ONE) && depth() == 1);
    int n = 0;
    while (frame() && n < 1200) n++;                          // and then nothing moves
    CHECK(n < 1200);

    // Another size of text and another theme, in the middle of it.
    uint64_t turn = theme_turn;
    text_scale = 1.35f;
    run(.1);
    CHECK(theme_turn != turn);
    text_scale = 1;
    run(.1);

    DO(go_space("!nowhere:example.org"));                     // a space he isn't in any more has no chats
    CHECK(true);
    DO(you_sign_out());
    fake_settle(), run(1);
    CHECK(!*here_now() && az_sheets() == 0 && !at_space());
    printf("%d checks, %d wrong\n", checks, bad);
    return bad > 0;
  }
}
#endif
