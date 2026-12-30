// What VoiceOver offers on a chat and on a message, asked of the stage as the host asks it, and done.
//   tests/build.sh with tests/actions_test.sh, on the objects tests/build.sh made
#ifdef TEST_ACTIONS
#import <Foundation/Foundation.h>
#define Rect AzRect
#include "app.h"
#include "metal.h"
#undef Rect
#include "fake.h"
#include "host.h"

#define ONE "!paradoxes:example.org"
static AzApp app;
static double now = 1000;
static int bad, checks;
#define CHECK(x) (checks++, (x) ? (void)0 : (void)(bad++, printf("line %d: %s\n", __LINE__, #x)))
static void run(double s) {
  for (int n = (int)(s * 120); n-- > 0;) {
    now += 1 / 120.0;
    az_lock();
    app.step(1 / 120.f, now);
    az_begin(402, 874, 3, now);
    app.draw(402, 874, 3, now, (AzRect){0, 59, 402, 781});
    az_end();
    az_unlock();
    if (n % 16 == 0) fake_settle();
  }
}
static AzHot on;                                              // what VoiceOver stands on
static bool comes_to(int what, const char *part) {
  az_lock();
  int n;
  const AzHot *all = az_hots(&n);
  on = (AzHot){};
  for (int i = az_hots_above(); i < n; i++)
    if ((!what || all[i].what == what) && all[i].label && strstr(all[i].label, part)) on = all[i];
  az_unlock();
  return on.what;
}
static NSArray<NSString *> *offers(void) {
  const char *names[32];
  NSMutableArray *all = [NSMutableArray array];
  az_lock();
  for (int i = 0, n = app.actions(on.what, on.n, names, 32); i < n; i++) [all addObject:@(names[i])];
  az_unlock();
  return all;
}
static bool does(NSString *name) {
  NSUInteger i = [offers() indexOfObject:name];
  if (i == NSNotFound) return false;
  az_lock(), app.acted(on.what, on.n, (int)i), az_unlock();
  run(.5);
  return true;
}
static bool asked(const char *what) {                         // of the engine, since the last time
  bool did = strstr(fake_did, what);
  if (!did) printf("asked instead: %s\n", fake_did);
  fake_did_clear();
  return did;
}

int main(int argc, char **argv) {
  @autoreleasepool {
    NSData *font = [NSData dataWithContentsOfFile:[@(getenv("ENGINE")) stringByAppendingPathComponent:@"assets/SF.ttf"]];
    az_init(font.bytes, font.length), az_system_letters();
    az_lock();
    keychain_set("account", "{\"folder\":\"chat/made-up\",\"key\":\"AAECAwQFBgcICQoLDA0ODxAREhMUFRYXGBkaGxwdHh8=\"}");
    app = ui_open();
    you_boot();
    az_unlock();
    for (int i = 0; i < 2000 && you()->are != YOU_READY; i++) usleep(1000), run(.02);
    run(1);

    // A chat: its two swipes first, then the rest of what holding it offers.
    CHECK(app.actions && app.acted);
    az_lock();
    const Chat *r = room(ONE);
    char name[128];
    snprintf(name, sizeof name, "%s", r ? r->name : "?");
    az_unlock();
    CHECK(comes_to(0, name));
    NSArray *all = offers();
    printf("chat: %s\n", [all componentsJoinedByString:@", "].UTF8String);
    CHECK(all.count >= 7 && [all[0] hasPrefix:@"Mark as "] && [all[1] hasSuffix:@"ute"] && [all.lastObject isEqual:@"Leave"]);
    CHECK([NSSet setWithArray:all].count == all.count);       // each only once
    fake_did_clear();
    bool muted = [all[1] isEqual:@"Unmute"], pinned = [all containsObject:@"Unpin"], unread = [all[0] isEqual:@"Mark as read"];
    CHECK(does(all[0]) && asked(unread ? "markRead" : "setMarkedUnread") && comes_to(0, name) && ![offers()[0] isEqual:all[0]]);
    CHECK(does(all[1]) && asked("setNotificationMode") && comes_to(0, name));
    CHECK([offers()[1] isEqual:muted ? @"Mute" : @"Unmute"]);   // it says what it would do now
    CHECK(does(pinned ? @"Unpin" : @"Pin") && asked("setFavourite") && comes_to(0, name) && [offers() containsObject:pinned ? @"Pin" : @"Unpin"]);
    CHECK(!az_shuts());
    CHECK(does(@"Notifications") && comes_to(AZ_CHOICES, "Mentions only"));   // a list opens, about that chat
    CHECK(az_shuts());                                        // and there is a way to say no to it
    az_lock(), app.press(on.what, on.n), az_unlock(), run(.5);
    CHECK(asked("mentions"));
    CHECK(!app.actions(AZ_MENU, 0, NULL, 0) && !app.actions(IN_CHATS + 100, -5, (const char *[32]){}, 32));   // nothing there, nothing to do

    // A message: your four reactions, then what is held offers.
    az_lock(), go_chat(ONE, NULL), az_unlock(), run(1);
    fake_say(ONE, "mira", "Read this one aloud"), run(.5);
    CHECK(comes_to(HIT_ROW, "Read this one aloud") && !az_shuts());   // a page has its own way back
    az_lock(), app.touch(AZ_TOUCH, on.r.x + 60, on.r.y + on.r.h / 2, now), az_unlock(), run(.8), az_lock(), app.touch(AZ_UP, on.r.x + 60, on.r.y + on.r.h / 2, now), az_unlock(), run(.5);
    CHECK(az_lifted() && az_shuts());                         // held up, "Close" is offered beside it, and closes it
    az_lock(), app.key(27, false), az_unlock(), run(.8);
    CHECK(!az_lifted() && !az_shuts());
    az_lock(), open_settings(NULL), az_unlock(), run(.8);
    az_lock(), app.key(27, false), az_unlock(), run(.8);
    CHECK(comes_to(HIT_ROW, "Read this one aloud"));
    all = offers();
    printf("message: %s\n", [all componentsJoinedByString:@", "].UTF8String);
    NSUInteger faces = 0;
    for (int i = 0; i < 4; i++) faces += strncmp(reactions[i], "mxc://", 6) != 0;
    CHECK(all.count > faces + 4 && [all[faces] isEqual:@"More reactions"] && [all[faces + 1] isEqual:@"Reply"] && [all containsObject:@"Copy"] && [all containsObject:@"Forward"]);
    CHECK(![all containsObject:@"Delete"] && ![all containsObject:@"Edit"]);   // it isn't yours
    NSString *face = all[0];
    fake_did_clear();
    CHECK([face hasPrefix:@"React "] && does(face) && asked("eact") && comes_to(HIT_ROW, "Read this one aloud"));
    CHECK([offers()[0] hasPrefix:@"Remove "]);
    CHECK(does(@"Reply"));
    az_lock();
    const Draft *d = draft(ONE, NULL);
    CHECK(d->reply && !strcmp(d->reply->m.text, "Read this one aloud"));
    draft_reply(draft(ONE, NULL), NULL);
    az_unlock();
    run(.5);
    fake_say(ONE, "jules", "One of mine"), run(.5);
    CHECK(comes_to(HIT_ROW, "One of mine") && [offers() containsObject:@"Delete"]);
    CHECK(does(@"Delete") && comes_to(0, "Delete"));          // it asks first
    printf("%d of %d checks are not so\n", bad, checks);
  }
  return bad != 0;
}
#endif
