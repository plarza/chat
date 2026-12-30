// Notifications while the app isn't open. Apple hands over this phone's token, the server gets it (core/session.c), and each message comes as an event's id, which the
// extension fills in (ios/notifications). Here: asking for the right to them, a tap on one, and what is answered without opening the app: a reply, your first
// reaction, and that it was read.
//
// Such an answer starts the app in the background, or wakes it there, where its account is closed: it is opened for that, and closed again before iOS puts the app to
// sleep. It never runs in the extension: only one process may change the keys, and that is the app.
#import "here.h"
#include "engine.h"
#include "rows.h"
#include <stdatomic.h>

static NSString *const REPLY = @"reply", *const READ = @"read", *const REACT = @"react:", *const MESSAGE = @"message";   // the last as the extension names it
enum { MOST_S = 24 };                                         // iOS gives thirty

static UNUserNotificationCenter *center(void) { return UNUserNotificationCenter.currentNotificationCenter; }

// ---- the right to them, and the token

static _Atomic int may = -1;
static void (*token_to)(const char *hex);                     // with the lock
int host_may_notify(void) { return may; }
static void look(void) {
  [center() getNotificationSettingsWithCompletionHandler:^(UNNotificationSettings *s) {
    int now = s.authorizationStatus == UNAuthorizationStatusNotDetermined ? -1 : s.authorizationStatus != UNAuthorizationStatusDenied;
    if (now == may) return;
    may = now;
    az_wake();
  }];
}
void host_ask_to_notify(void (*token)(const char *hex)) {
  az_lock();
  token_to = token;
  az_unlock();
#ifdef DEBUG
  if ([NSUserDefaults.standardUserDefaults stringForKey:@"proof"]) return;   // nothing over the screen while it is looked at
#endif
  [center() requestAuthorizationWithOptions:UNAuthorizationOptionAlert | UNAuthorizationOptionBadge | UNAuthorizationOptionSound completionHandler:^(BOOL yes, NSError *error) {
    look();
    if (yes) on_main(^{ [UIApplication.sharedApplication registerForRemoteNotifications]; });
  }];
}
void push_token(NSData *token) {
  NSMutableString *hex = [NSMutableString string];
  for (NSUInteger i = 0; i < token.length; i++) [hex appendFormat:@"%02x", ((const uint8_t *)token.bytes)[i]];
  with_lock(^{ if (token_to) token_to(hex.UTF8String); });
}
// Apple has two services, and a token is good for one: the sandbox's for an app that was signed for development. That says the profile it came with, not how it was
// compiled: what scripts/deploy.sh puts on the phone is a release, signed for development. One from the App Store has no profile.
bool host_push_sandbox(void) {
#if TARGET_OS_SIMULATOR
  return true;
#else
  static bool sandbox;
  static dispatch_once_t once;
  dispatch_once(&once, ^{
    NSData *profile = [NSData dataWithContentsOfURL:[NSBundle.mainBundle URLForResource:@"embedded" withExtension:@"mobileprovision"]];
    NSRange from = profile ? [profile rangeOfData:[@"<plist" dataUsingEncoding:NSUTF8StringEncoding] options:0 range:NSMakeRange(0, profile.length)] : (NSRange){NSNotFound, 0};
    if (from.location == NSNotFound) return;
    NSRange to = [profile rangeOfData:[@"</plist>" dataUsingEncoding:NSUTF8StringEncoding] options:0 range:NSMakeRange(from.location, profile.length - from.location)];
    if (to.location == NSNotFound) return;
    NSDictionary *all = [NSPropertyListSerialization propertyListWithData:[profile subdataWithRange:NSUnionRange(from, to)] options:0 format:NULL error:NULL];
    sandbox = [all[@"Entitlements"][@"aps-environment"] isEqual:@"development"];
  });
  return sandbox;
#endif
}

// Something was read, here or on another device: what was said of it goes. Of a chat with nothing new in it, but not of what came just now and isn't on the phone yet.
static void sweep(void) {
  [center() getDeliveredNotificationsWithCompletionHandler:^(NSArray<UNNotification *> *all) {
    if (!all.count) return;
    NSMutableArray *gone = [NSMutableArray array];
    az_lock();
    for (UNNotification *n in all) {
      NSString *id = n.request.content.userInfo[@"room_id"];
      const Chat *r = [id isKindOfClass:NSString.class] && n.request.content.userInfo[@"event_id"] ? room(id.UTF8String) : NULL;
      if (r && !r->invite && !r->unread && !r->notifications && !r->marked && n.date.timeIntervalSince1970 - r->latest.at / 1e3 < 16) [gone addObject:n.request.identifier];
    }
    az_unlock();
    if (gone.count) [center() removeDeliveredNotificationsWithIdentifiers:gone];
  }];
}
void host_badge(int unread) {
  static _Atomic int was = -1;
  if (atomic_exchange(&was, unread) == unread) return;
  [center() setBadgeCount:unread withCompletionHandler:nil];
  sweep();
}

// Only those of the chat that was read: the others are still news.
void host_clear(const char *room) {
  if (!room) return [center() removeAllDeliveredNotifications];
  NSString *r = words(room);
  [center() getDeliveredNotificationsWithCompletionHandler:^(NSArray<UNNotification *> *all) {
    NSMutableArray *gone = [NSMutableArray array];
    for (UNNotification *n in all) if ([n.request.content.userInfo[@"room_id"] isEqual:r]) [gone addObject:n.request.identifier];
    if (gone.count) [center() removeDeliveredNotificationsWithIdentifiers:gone];
  }];
}

// ---- what can be done with one

static void offer(const char *reaction) {
  static NSString *was;
  NSString *key = words(reaction) ?: @"";
  if ([key isEqual:was]) return;
  was = key;
  UNNotificationActionOptions mine = UNNotificationActionOptionAuthenticationRequired;   // nobody else writes in your name on a phone that lies there locked
  NSMutableArray *all = [NSMutableArray arrayWithObject:[UNTextInputNotificationAction actionWithIdentifier:REPLY title:@"Reply" options:mine
    icon:[UNNotificationActionIcon iconWithSystemImageName:@"arrowshape.turn.up.left"] textInputButtonTitle:@"Send" textInputPlaceholder:@"Message"]];
  if (key.length) [all addObject:[UNNotificationAction actionWithIdentifier:[REACT stringByAppendingString:key] title:key options:mine]];
  [all addObject:[UNNotificationAction actionWithIdentifier:READ title:@"Mark as Read" options:UNNotificationActionOptionNone icon:[UNNotificationActionIcon iconWithSystemImageName:@"checkmark"]]];
  [center() setNotificationCategories:[NSSet setWithObject:[UNNotificationCategory categoryWithIdentifier:MESSAGE actions:all intentIdentifiers:@[@"INSendMessageIntent"]
    hiddenPreviewsBodyPlaceholder:@"New message" options:UNNotificationCategoryOptionNone]]];
}
static void offer_now(const AzaJson *settings) {              // `reactions` were read from the same settings, by whoever was told before
  on_main(^{
    char key[64] = "";
    az_lock();
    for (int i = 0; i < 4 && !*key; i++) if (reactions[i] && strncmp(reactions[i], "mxc://", 6)) strlcpy(key, reactions[i], sizeof key);   // a picture can't stand on a button
    const char *was = keep_text("notification.reaction");
    if (!was || strcmp(was, key)) keep_set_text("notification.reaction", key);
    az_unlock();
    offer(key);
  });
}

// ---- answers

@interface Answer_ : NSObject
@property(nonatomic, copy) NSString *action, *text, *room, *event, *title;
@property(nonatomic, copy) void (^done)(void);
@property(nonatomic) UIBackgroundTaskIdentifier awake;
// With the lock:
@property(nonatomic) Follow *follow;
@property(nonatomic) void *held;                              // itself, for as long as it follows
@property(nonatomic, copy) NSString *before;                  // what stood last in the chat's row before it was sent
@property(nonatomic) int waits;                               // for so many answers
@property(nonatomic) bool begun, sending, sent, failed, through, over;   // sent: it is in the chat; through: the server has it
@end
@implementation Answer_
@end
static NSMutableArray<Answer_ *> *answers;                    // with the lock

static NSString *json(NSDictionary *d) { return [[NSString alloc] initWithData:[NSJSONSerialization dataWithJSONObject:d options:NSJSONWritingWithoutEscapingSlashes error:NULL] encoding:NSUTF8StringEncoding]; }

static void tell_wrong(Answer_ *a, NSString *what, NSString *body) {
  UNMutableNotificationContent *c = [UNMutableNotificationContent new];
  c.title = what;
  c.body = body;
  c.sound = UNNotificationSound.defaultSound;
  c.threadIdentifier = a.room;
  c.userInfo = @{@"room_id": a.room};                         // a tap goes to the chat, where it can be tried again
  [center() addNotificationRequest:[UNNotificationRequest requestWithIdentifier:NSUUID.UUID.UUIDString content:c trigger:nil] withCompletionHandler:nil];
}

// With the lock, once. `problem` nil: it went well.
static void ends(Answer_ *a, NSString *problem) {
  if (a.over) return;
  a.over = true;
  if (a.through) problem = nil;                               // that it isn't marked as read as well is nothing to be told of
  else if (problem && !problem.length) problem = @"Chat was closed before it was done";
  Follow *f = a.follow;
  void *held = a.held;
  a.follow = NULL, a.held = NULL;
  if (!problem) host_clear(a.room.UTF8String);
  else if ([a.action isEqual:READ]) tell_wrong(a, @"That chat wasn’t marked as read", problem);
  else if (![a.action isEqual:REPLY]) tell_wrong(a, @"Your reaction wasn’t sent", problem);
  else {
    if (!a.sent && you()->are != YOU_SIGNED_OUT) {            // it never got as far as the chat: what was written isn't lost
      Draft *d = draft(a.room.UTF8String, NULL);
      const char *was = d ? draft_text(d) : NULL;
      NSString *all = was && *was ? [NSString stringWithFormat:@"%@\n%@", words(was), a.text] : a.text;
      int end = (int)strlen(all.UTF8String);
      if (d && !d->edit) draft_set(d, all.UTF8String, end, end), drafts_flush();   // not into a correction: the notification has the words too
    }
    NSString *how = a.sent && !a.failed ? @"hasn’t gone out yet" : @"wasn’t sent";
    tell_wrong(a, a.title.length ? [NSString stringWithFormat:@"Your reply to %@ %@", a.title, how] : [@"Your reply " stringByAppendingString:how], [NSString stringWithFormat:@"%@\n“%@”", problem, a.text]);
  }
  [answers removeObject:a];
  you_work(-1);                                               // the account is closed again, unless the app was opened meanwhile. That holds the app awake by itself
  if (f) dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
    unfollow(f);                                              // not from its own callback
    CFRelease(held);
  });
  on_main(^{
    a.done();
    [UIApplication.sharedApplication endBackgroundTask:a.awake];
  });
}
static void one_less(Answer_ *a) { if (--a.waits == 0) ends(a, nil); }

static void answered(void *of, const char *problem, const AzaJson *answer) {   // a read marker, a reaction: it was through
  Answer_ *a = CFBridgingRelease(of);
  if (problem) ends(a, words(problem));
  else one_less(a);
}
static void read_along(void *of, const char *problem, const AzaJson *answer) { one_less(CFBridgingRelease(of)); }   // that a reply was sent is what counts
static void queued(void *of, const char *problem, const AzaJson *answer) {   // it stands in the chat, and is kept: from now on it goes by itself, now or later
  Answer_ *a = CFBridgingRelease(of);
  if (problem) ends(a, words(problem));
  else a.sent = true;
}

// Up to the very message he was told of: what the phone knows of the chat may be older than that.
static void read_to(Answer_ *a, Answered done) {
  AzaBuf path = {};
  aza_add_text(&path, "/_matrix/client/v3/rooms/");
  aza_add_url(&path, aza_str(a.room.UTF8String));
  aza_add_text(&path, "/read_markers");
  const You *y = you();
  a.waits++;
  ask_server("POST", path.at, json(@{@"m.fully_read": a.event, y->known && y->receipts ? @"m.read" : @"m.read.private": a.event}).UTF8String, done, (void *)CFBridgingRetain(a));
  aza_free(&path);
}

// The chat's row says how it goes with what was sent last: columns as sdk/src/room/summary.rs has them. Without the lock.
static void row_changed(void *of, RowsUpdate u, bool first) {
  Answer_ *a = (__bridge Answer_ *)of;
  NSString *last = nil;
  int64_t is = 0;
  AzaStr room = aza_str(a.room.UTF8String);
  for (RowsChange c; rows_next(&u, &c);) {
    for (uint32_t i = 0; !c.view && i < c.rows.count; i++) {
      if (!aza_same(rows_str(&c.rows, i, 0), room)) continue;
      Rows latest = rows_list(&c.rows, i, 18);
      if (!latest.count) continue;
      AzaStr text = rows_str(&latest, 0, 2);
      is = rows_int(&latest, 0, 4);
      last = [NSString stringWithFormat:@"%lld %@", rows_int(&latest, 0, 3), [[NSString alloc] initWithBytes:text.at ?: "" length:text.length encoding:NSUTF8StringEncoding]];
    }
  }
  bool mine = is & 1, goes = is >> 1 & 1, failed = is >> 4 & 1;
  az_lock();
  if (a.over) {}
  else if (!a.sending) {
    a.before = last;
    a.sending = true;
    ask("send", json(@{@"roomId": a.room, @"body": a.text, @"transactionId": NSUUID.UUID.UUIDString, @"emotes": @{}, @"mentions": NSNull.null}).UTF8String, queued, (void *)CFBridgingRetain(a));
  } else if (last && mine && !goes && ![last isEqual:a.before]) {
    a.before = last;
    a.sent = true;
    a.failed = failed;
    a.through = !failed;
    if (failed) ends(a, @"The server didn’t take it");
    else one_less(a);
  }
  az_unlock();
}

static void goes(Answer_ *a) {                                // with the lock: there is an account
  if (a.begun || a.over) return;
  a.begun = true;
  if ([a.action isEqual:READ]) return read_to(a, answered);
  if ([a.action isEqual:REPLY]) {
    a.waits++;                                                // the sending
    read_to(a, read_along);
    a.held = (void *)CFBridgingRetain(a);
    a.follow = follow("rooms", row_changed, a.held);
    return;
  }
  a.waits++;
  NSDictionary *to = @{@"rel_type": @"m.annotation", @"event_id": a.event, @"key": [a.action substringFromIndex:REACT.length]};
  ask("sendRaw", json(@{@"roomId": a.room, @"type": @"m.reaction", @"content": @{@"m.relates_to": to}}).UTF8String, answered, (void *)CFBridgingRetain(a));
}
static void open_now(void) { for (Answer_ *a in answers.copy) goes(a); }

static void answer(UNNotificationResponse *r, NSString *room, void (^done)(void)) {
  UNNotificationContent *c = r.notification.request.content;
  Answer_ *a = [Answer_ new];
  a.action = r.actionIdentifier;
  a.room = room;
  a.event = c.userInfo[@"event_id"];
  a.title = c.title;
  a.text = [r isKindOfClass:UNTextInputNotificationResponse.class] ? [((UNTextInputNotificationResponse *)r).userText stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet] : @"";
  a.done = done;
  if (![a.event isKindOfClass:NSString.class] || ([a.action isEqual:REPLY] && !a.text.length)) return done();
  a.awake = [UIApplication.sharedApplication beginBackgroundTaskWithName:@"Answering" expirationHandler:^{ with_lock(^{ ends(a, a.sent ? @"It goes out once Chat is open" : @"There wasn’t enough time"); }); }];
  az_lock();
  answers = answers ?: [NSMutableArray array];
  [answers addObject:a];
  you_work(1);
  app_unseen();                                               // to answer isn't to be here: nobody is shown that you are
  YouAre are = you()->are;
  if (are == YOU_READY) goes(a);
  else if (are == YOU_SIGNED_OUT) ends(a, @"You’re signed out of Chat");
  az_unlock();
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, MOST_S * NSEC_PER_SEC), dispatch_get_main_queue(), ^{
    az_lock();
    ends(a, a.sent ? @"It goes out once you’re online and Chat is open" : you()->are == YOU_READY ? @"Your server can’t be reached" : @"Chat couldn’t open your chats");
    az_unlock();
  });
}

// ---- what iOS says

ChatPush *push;
@implementation ChatPush
// Both are answered on the main thread: UIKit takes the app's picture as they are, and ends an app that answers from elsewhere.
- (void)userNotificationCenter:(UNUserNotificationCenter *)c willPresentNotification:(UNNotification *)n withCompletionHandler:(void (^)(UNNotificationPresentationOptions))done {
  NSString *room = n.request.content.userInfo[@"room_id"];
  on_main(^{
    az_lock();
    const char *at = host_on_screen && app_in_front() ? host_on_screen() : NULL;
    bool looked_at = at && [room isEqual:words(at)];
    az_unlock();
    done(looked_at ? UNNotificationPresentationOptionNone : UNNotificationPresentationOptionBanner | UNNotificationPresentationOptionList | UNNotificationPresentationOptionSound);
  });
}
- (void)userNotificationCenter:(UNUserNotificationCenter *)c didReceiveNotificationResponse:(UNNotificationResponse *)r withCompletionHandler:(void (^)(void))done {
  NSString *room = r.notification.request.content.userInfo[@"room_id"], *what = r.actionIdentifier;
  on_main(^{
    if (![room isKindOfClass:NSString.class] || [what isEqual:UNNotificationDismissActionIdentifier]) return done();
    if (![what isEqual:UNNotificationDefaultActionIdentifier]) return answer(r, room, done);
    with_lock(^{ if (host_opened) host_opened(room.UTF8String, NULL); });
    done();
  });
}
@end

void push_start(void) {
  push = [ChatPush new];
  center().delegate = push;
  az_lock();
  const char *key = keep_text("notification.reaction");
  NSString *was = words(key ? key : reactions[0]);
  when_settings(offer_now);
  when_open(open_now);
  az_unlock();
  offer(was.UTF8String);
  look();
}
void push_seen(void) {
  look();                                                     // he may come from Settings
  az_lock();
  NSString *room = words(host_on_screen ? host_on_screen() : NULL);
  az_unlock();
  if (room) host_clear(room.UTF8String);
}
