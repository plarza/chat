// The app: one window with one view in it, which the engine draws (engine/hosts/view.m). What is here is what iOS tells an app, passed on.
//
// How it starts: the GPU's shaders, the letters, the Keychain and the account's store are all begun before UIKit is, each on a thread of its own, so that they are
// ready when there is a window to draw in. iOS also starts apps ahead of time, up to UIApplicationMain and no further, and then puts them to sleep, for hours, and
// before the phone was unlocked: then nothing is begun, for a store that is open would get the app killed, and what is kept can't be read yet.
#import "here.h"
#define Rect AzRect
#include "app.h"
#include "emoji.h"
#undef Rect
#import "inbox.h"
#import "view.h"
#import <Intents/Intents.h>
#import <os/log.h>

enum { LATE_S = 1 };                                          // no window by then: the app was started for something in the background

void (*host_shared)(const HostShared *);
void (*host_opened)(const char *, const char *);
const char *(*host_on_screen)(void);

static id<MTLDevice> device;
static AzGpu *gpu;
static AzApp app;
static UIWindow *window;
static bool in_front, seen;                                   // seen: there was a window once

static dispatch_queue_t making(void) {
  static dispatch_queue_t q;
  static dispatch_once_t once;
  dispatch_once(&once, ^{ q = dispatch_queue_create("aza gpu", dispatch_queue_attr_make_with_qos_class(NULL, QOS_CLASS_USER_INTERACTIVE, 0)); });
  return q;
}
// The GPU, its shaders and the letters. Chat has no covers, only pictures of any shape (photo.h): one layer of each is the least there can be.
static void warm(void) {
  dispatch_async(making(), ^{
    device = MTLCreateSystemDefaultDevice();
    NSData *font = [NSData dataWithContentsOfURL:[NSBundle.mainBundle URLForResource:@"SF" withExtension:@"ttf"] options:NSDataReadingMappedAlways error:NULL];
    CFRetain((__bridge CFTypeRef)font);                       // read for as long as the app runs
    az_init(font.bytes, font.length);
    az_system_letters();
    az_colours_keep([NSSearchPathForDirectoriesInDomains(NSCachesDirectory, NSUserDomainMask, YES)[0] stringByAppendingPathComponent:@"emoji"]);   // the app's own, not the group's: it stays open
    gpu = az_gpu(device, NSBundle.mainBundle.resourcePath, (AzRoom){1, 1, 1});
    az_gpu_ready(gpu, MTLPixelFormatBGRA8Unorm);
    az_tell("gpu");
  });
}

static void take_shared(void);
static void clear_incoming(void);
static void ended(void) {                                     // what was meant for that account, and whom it wrote to
  bool keeps = you_keeps();                                   // the server ended the session and the same person will be back: what was shared waits for them
  if (!keeps) dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{ inbox_discard(); });
  clear_incoming();
  if (!keeps) host_forget(NULL);
  host_clear(NULL);
}

static void begin(void) {
  static dispatch_once_t once;
  dispatch_once(&once, ^{
    warm();
    clear_incoming();
    chat_start();
    system_start();
    az_lock();
    prefs_load();
    app = ui_open();
    when_open(take_shared);
    when_ended(ended);
    you_boot();
    az_unlock();
    az_tell("begun");
  });
}

// ---- what the share sheet left

// It lies in the inbox until it is in a draft: an app that ends in between brings it again.
static void taken(void *of) {
  Shared *s = CFBridgingRelease(of);
  if (you_keeps()) return inbox_back(s);
  dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{ inbox_done(s); });
}
static void take_shared(void) {
  static dispatch_queue_t one;
  static dispatch_once_t once;
  dispatch_once(&once, ^{ one = dispatch_queue_create("shared", DISPATCH_QUEUE_SERIAL); });
  dispatch_async(one, ^{
    az_lock();
    bool may = you()->are == YOU_READY && host_shared;        // signed out, it waits for you to sign in
    az_unlock();
    if (!may) return;
    for (Shared *s in inbox_new()) @autoreleasepool {
      NSMutableArray<NSURL *> *files = [NSMutableArray array];
      NSMutableArray<NSString *> *lost = [NSMutableArray array];
      for (NSString *name in s.files) {
        NSString *shown = inbox_name(name);
        NSURL *file = own_copy([s.folder URLByAppendingPathComponent:name], shown);
        if (file) [files addObject:file];
        else [lost addObject:shown];
      }
      const char **paths = calloc(files.count + 1, sizeof *paths);
      for (NSUInteger i = 0; i < files.count; i++) paths[i] = files[i].fileSystemRepresentation;
      with_lock(^{
        if (you()->are != YOU_READY) return inbox_back(s);
        for (NSString *name in lost) say_problem(say("Couldn’t read %s", name.UTF8String));
        if (files.count || s.text.length) host_shared(&(HostShared){.room = s.room.UTF8String, .text = s.text.UTF8String, .files = paths, .file_count = (int)files.count, .taken = taken, .of = (void *)CFBridgingRetain(s)});
        else inbox_done(s);
      });
      free(paths);
    }
  });
}

// ---- files of ours

static NSURL *incoming(void) { return [NSURL fileURLWithPath:[NSTemporaryDirectory() stringByAppendingPathComponent:@"in"] isDirectory:YES]; }
NSURL *own_place(NSString *name) {
  NSString *plain = [name stringByReplacingOccurrencesOfString:@"/" withString:@"-"], *kind = plain.pathExtension, *stem = plain.stringByDeletingPathExtension;
  while ([plain lengthOfBytesUsingEncoding:NSUTF8StringEncoding] > 240 && stem.length > 1) {   // the disk takes 255
    stem = [stem substringToIndex:[stem rangeOfComposedCharacterSequenceAtIndex:stem.length - 1].location];
    plain = kind.length ? [stem stringByAppendingPathExtension:kind] : stem;
  }
  if (!plain.length || [plain isEqual:@"."] || [plain isEqual:@".."]) plain = @"file";
  NSURL *folder = [incoming() URLByAppendingPathComponent:NSUUID.UUID.UUIDString isDirectory:YES];
  if (![NSFileManager.defaultManager createDirectoryAtURL:folder withIntermediateDirectories:YES attributes:nil error:NULL]) return nil;
  return [folder URLByAppendingPathComponent:plain isDirectory:NO];
}
NSURL *own(NSURL *file, NSString *name) {
  NSNumber *plain;
  if (![file getResourceValue:&plain forKey:NSURLIsRegularFileKey error:NULL] || !plain.boolValue) return nil;   // a folder, though it looks like a document
  NSURL *to = own_place(name ?: file.lastPathComponent);
  if (!to) return nil;
  NSFileManager *m = NSFileManager.defaultManager;
  return [m moveItemAtURL:file toURL:to error:NULL] || [m copyItemAtURL:file toURL:to error:NULL] ? to : nil;   // on one disk a copy costs nothing either
}
NSURL *own_copy(NSURL *file, NSString *name) {
  NSNumber *plain;
  if (![file getResourceValue:&plain forKey:NSURLIsRegularFileKey error:NULL] || !plain.boolValue) return nil;
  NSURL *to = own_place(name);
  return to && [NSFileManager.defaultManager copyItemAtURL:file toURL:to error:NULL] ? to : nil;
}
// Other people's words and pictures lie in them, opened: nothing of it stays over a start or an account. A draft has files of its own.
static void clear_incoming(void) {
  NSURL *all = incoming().URLByDeletingLastPathComponent;
  rename(incoming().fileSystemRepresentation, [all URLByAppendingPathComponent:[@"in-gone-" stringByAppendingString:NSUUID.UUID.UUIDString]].fileSystemRepresentation);   // at once: what comes from now on is new
  dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
    for (NSString *name in [NSFileManager.defaultManager contentsOfDirectoryAtPath:all.path error:NULL])
      if ([name hasPrefix:@"in-gone-"]) [NSFileManager.defaultManager removeItemAtURL:[all URLByAppendingPathComponent:name] error:NULL];
  });
}

// ---- the window

@interface ChatScreen : UIViewController
@end
static bool clock_hidden;
@implementation ChatScreen
- (UIStatusBarStyle)preferredStatusBarStyle { return UIStatusBarStyleDefault; }   // dark on light and light on dark, as the window's style is
- (BOOL)prefersStatusBarHidden { return clock_hidden; }
- (UIStatusBarAnimation)preferredStatusBarUpdateAnimation { return UIStatusBarAnimationFade; }
@end

UIWindow *app_window(void) { return window; }
UIViewController *app_top(void) {
  UIViewController *v = window.rootViewController;
  while (v.presentedViewController && !v.presentedViewController.isBeingDismissed) v = v.presentedViewController;
  return v;
}
bool app_in_front(void) { return in_front; }
void app_present(UIViewController *v) {
  [window endEditing:YES];
  UIViewController *top = app_top();
  v.popoverPresentationController.sourceView = top.view;
  [top presentViewController:v animated:YES completion:nil];
}
void host_clock(bool shown) {
  on_main(^{
    if (clock_hidden == !shown) return;
    clock_hidden = !shown;
    [UIView animateWithDuration:UIAccessibilityIsReduceMotionEnabled() ? 0 : .25 animations:^{ [window.rootViewController setNeedsStatusBarAppearanceUpdate]; }];
  });
}

static void front(bool on) {
  in_front = on;
  az_lock();
  if (!on) drafts_flush();
  you_front(on);
  az_unlock();
}

void app_unseen(void) {
  if (!seen) front(false);
}

@interface ChatScene : UIResponder <UIWindowSceneDelegate>
@property(nonatomic, strong) UIWindow *window;
@end
@implementation ChatScene
// The system's own, not the window's: that has what was chosen in Settings.
static void follow_light(UIWindowScene *scene, bool first) {
  bool dark = scene.traitCollection.userInterfaceStyle == UIUserInterfaceStyleDark;
  with_lock(^{
    looks_system(dark);
    if (first) theme_step(1);                                 // the first frame isn't the end of a change
  });
}
static void text_is(float scale) {                            // on the main thread, with the lock
  text_scale = scale;
  text_right = [UIView userInterfaceLayoutDirectionForSemanticContentAttribute:UISemanticContentAttributeUnspecified] == UIUserInterfaceLayoutDirectionRightToLeft;
}

- (void)scene:(UIScene *)scene willConnectToSession:(UISceneSession *)session options:(UISceneConnectionOptions *)options {
  if (![scene isKindOfClass:UIWindowScene.class]) return;
  UIWindowScene *s = (UIWindowScene *)scene;
  begin();
  seen = true;
  follow_light(s, true);
  [s registerForTraitChanges:@[UITraitUserInterfaceStyle.class] withHandler:^(id<UITraitEnvironment> now, UITraitCollection *was) { follow_light((UIWindowScene *)now, false); }];

  window = self.window = [[UIWindow alloc] initWithWindowScene:s];
  UIColor *ground = [UIColor colorNamed:@"Background"];       // the launch screen's, until the first frame
  window.backgroundColor = ground;
  light_window(window);
  ChatScreen *screen = [ChatScreen new];
  dispatch_sync(making(), ^{});                               // it began long before; what is left of it is waited for here
  AzView *view = [[AzView alloc] initWithApp:app gpu:gpu device:device];
  view.scaled = text_is;                                      // larger text, not larger everything
  view.backgroundColor = ground;
  UITraitCollection *look = window.traitCollection;
  for (CALayer *l in view.layer.sublayers) if ([l isKindOfClass:CAMetalLayer.class]) l.backgroundColor = [ground resolvedColorWithTraitCollection:look].CGColor;
  screen.view = view;
  window.rootViewController = screen;
  [window makeKeyAndVisible];
  az_tell("window");

  [self opened:options.URLContexts];
  for (NSUserActivity *a in options.userActivities) [self went:a];
}

// Emoji that are likely are painted before they are seen: each takes a few milliseconds the first time, and one of those is half a frame.
static void paint_ahead(void) {
  static dispatch_once_t once;
  dispatch_once(&once, ^{
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 512 * NSEC_PER_MSEC), dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
      enum { AHEAD = 128 };                                   // beside yours: the first of them all, which are the faces
      for (int i = 0; i < 4 + 24 + AHEAD; i++) {
        az_lock();                                            // for each anew: nothing waits for all of them
        const char *const *recent;
        int n = emoji_recent(&recent), k = i - 4 - 24;
        const char *e = i < 4 ? reactions[i] : i < 28 ? (i - 4 < n ? recent[i - 4] : NULL) : k < emoji_count() ? emoji_yours(k) : NULL;
        if (e && strncmp(e, "mxc://", 6)) az_text_soon(e, (TextStyle){.size = 17, .weight = 400});
        az_unlock();
      }
      az_tell("emoji ahead");
    });
  });
}

- (void)sceneWillEnterForeground:(UIScene *)scene { front(true); }
- (void)sceneDidEnterBackground:(UIScene *)scene { front(false); }
- (void)sceneDidBecomeActive:(UIScene *)scene {
  take_shared();                                              // in case the share sheet couldn't open the app itself
  push_seen();
  paint_ahead();
}

- (void)opened:(NSSet<UIOpenURLContext *> *)urls {
  for (UIOpenURLContext *u in urls) if ([u.URL.scheme isEqual:INBOX.scheme] && [u.URL.host isEqual:INBOX.host]) take_shared();
}
- (void)went:(NSUserActivity *)a {
  INIntent *i = a.interaction.intent;
  if (![a.activityType isEqual:@"INSendMessageIntent"] || ![i isKindOfClass:INSendMessageIntent.class]) return;
  NSString *room = ((INSendMessageIntent *)i).conversationIdentifier;
  if (room) with_lock(^{ if (host_opened) host_opened(room.UTF8String, NULL); });
}
- (void)scene:(UIScene *)scene openURLContexts:(NSSet<UIOpenURLContext *> *)urls { [self opened:urls]; }
- (void)scene:(UIScene *)scene continueUserActivity:(NSUserActivity *)a { [self went:a]; }
@end

@interface ChatApp : UIResponder <UIApplicationDelegate>
@end
@implementation ChatApp
// iOS keeps an app's scenes over its updates, each with the class that ran it. The one on his phone is SwiftUI's, of the app before: nobody is asked for a new one, and
// it would stay black. So it is told who runs it now, before it connects; and one that comes with somebody else's delegate all the same is taken over.
static void take_over(UIApplication *a) {
  for (UISceneSession *s in a.openSessions) {
    if (s.configuration.delegateClass == ChatScene.class) continue;
    os_log(OS_LOG_DEFAULT, "a scene of %{public}@ is there from before", NSStringFromClass(s.configuration.delegateClass) ?: @"nobody");
    s.configuration.delegateClass = ChatScene.class;
  }
  static ChatScene *ours;                                     // a scene doesn't hold its delegate
  [NSNotificationCenter.defaultCenter addObserverForName:UISceneWillConnectNotification object:nil queue:nil usingBlock:^(NSNotification *n) {
    UIScene *s = n.object;
    if ([s.delegate isKindOfClass:ChatScene.class] || ours) return;
    os_log(OS_LOG_DEFAULT, "a scene of %{public}@ is taken over", s.delegate ? NSStringFromClass([(NSObject *)s.delegate class]) : @"nobody");
    ours = [ChatScene new];
    s.delegate = ours;
    [ours scene:s willConnectToSession:s.session options:(UISceneConnectionOptions *_Nonnull)nil];
  }];
}
- (BOOL)application:(UIApplication *)a didFinishLaunchingWithOptions:(NSDictionary *)options {
  begin();
  take_over(a);
  push_start();
  // Started without a window, to answer a notification: what stays open then is closed again. Whether it is so can't be asked: until there is a window the app is
  // always said to be in the background.
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, LATE_S * NSEC_PER_SEC), dispatch_get_main_queue(), ^{ app_unseen(); });
  return YES;
}
- (UISceneConfiguration *)application:(UIApplication *)a configurationForConnectingSceneSession:(UISceneSession *)s options:(UISceneConnectionOptions *)o {
  UISceneConfiguration *c = [UISceneConfiguration configurationWithName:nil sessionRole:s.role];
  c.delegateClass = ChatScene.class;
  return c;
}
- (void)application:(UIApplication *)a didRegisterForRemoteNotificationsWithDeviceToken:(NSData *)token { push_token(token); }
- (void)application:(UIApplication *)a didFailToRegisterForRemoteNotificationsWithError:(NSError *)error {}   // tried again with the next start
- (void)applicationWillTerminate:(UIApplication *)a {
  az_lock();
  drafts_flush();
  az_unlock();
}
@end

int main(int argc, char *argv[]) {
  @autoreleasepool {
    if (!getenv("ActivePrewarm")) begin();
    return UIApplicationMain(argc, argv, nil, NSStringFromClass(ChatApp.class));
  }
}
