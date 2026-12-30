// Small things only the system does: opening, copying, sharing, saving, looking at files, the icon, light and dark, what the hand feels, time in the background, and
// whom you write to.
#import "here.h"
#include "opens.h"
#define Rect AzRect
#include "media.h"
#include "pages.h"
#include "photo.h"
#undef Rect
#import "view.h"
#import <AudioToolbox/AudioToolbox.h>
#import <AuthenticationServices/AuthenticationServices.h>
#import <Intents/Intents.h>
#import <Photos/Photos.h>
#import <QuickLook/QuickLook.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#import <os/log.h>

static void say_wrong(NSString *what) { with_lock(^{ say_problem(what.UTF8String); }); }
static void say_done(NSString *what) {
  with_lock(^{
    az_say(what.UTF8String, NULL, NULL);
    az_felt(AZ_DONE);
  });
}

// ---- open, copy, share

static void open_it(NSURL *u) {
  on_main(^{ [UIApplication.sharedApplication openURL:u options:@{} completionHandler:^(BOOL ok) { if (!ok) say_wrong(@"No app here opens that link"); }]; });
}
static void asked(void *of, bool yes) {
  NSURL *u = CFBridgingRelease(of);
  if (yes) open_it(u);
}
void host_open(const char *url) {
  Opens how = opens(url);
  NSURL *u = how == OPENS_NEVER ? nil : [NSURL URLWithString:words(url) ?: @""];
  NSString *all = u.absoluteString;                           // letters that only look like others stand in it as they are sent, %D0%B0
  if (!u || all.length > 960) return with_lock(^{ say_problem("That link can’t be opened"); });   // more isn't shown whole, and what isn't shown isn't asked for
  if (how == OPENS_AT_ONCE) return open_it(u);
  with_lock(^{ az_ask(&(AzAsk){.title = "Open this in another app?", .text = all.UTF8String, .yes = "Open", .no = "Cancel", .did = asked, .of = (void *)CFBridgingRetain(u)}); });
}
void host_open_settings(void) { open_it([NSURL URLWithString:UIApplicationOpenSettingsURLString]); }

void host_copy(const char *text) {
  NSString *t = words(text) ?: @"";
  on_main(^{ UIPasteboard.generalPasteboard.string = t; });
}
// It goes away by itself. His other devices get it as well: a password manager may be there.
void host_copy_secret(const char *text) {
  NSString *t = words(text) ?: @"";
  on_main(^{ [UIPasteboard.generalPasteboard setItems:@[@{UTTypeUTF8PlainText.identifier: t}] options:@{UIPasteboardOptionExpirationDate: [NSDate dateWithTimeIntervalSinceNow:1024]}]; });
}

void host_share(const char *text_or_path) {
  NSString *t = words(text_or_path);
  if (!t.length) return;
  dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
    id what = t;
    NSURL *copy = nil;
    if ([t hasPrefix:@"/"] && [NSFileManager.defaultManager fileExistsAtPath:t]) {
      NSURL *file = [NSURL fileURLWithPath:t];                // whoever asked may let go of it while the sheet is up. A copy costs nothing on one disk
      copy = own_place(file.lastPathComponent);
      if (!copy || ![NSFileManager.defaultManager copyItemAtURL:file toURL:copy error:NULL]) {
        if (copy) [NSFileManager.defaultManager removeItemAtURL:copy.URLByDeletingLastPathComponent error:NULL];
        return say_wrong(@"Couldn’t share that file");
      }
      what = copy;
    } else if (([t hasPrefix:@"https://"] || [t hasPrefix:@"http://"]) && ![t containsString:@" "] && [NSURL URLWithString:t]) what = [NSURL URLWithString:t];
    on_main(^{
      UIActivityViewController *v = [[UIActivityViewController alloc] initWithActivityItems:@[what] applicationActivities:nil];
      v.completionWithItemsHandler = ^(UIActivityType type, BOOL done, NSArray *back, NSError *error) {
        if (copy && (done || !type)) [NSFileManager.defaultManager removeItemAtURL:copy.URLByDeletingLastPathComponent error:NULL];
      };
      app_present(v);
    });
  });
}

// ---- a message's file: held for as long as it is used

static void came(void *of, const char *problem, MediaFile *file) {   // with the lock
  void (^then)(MediaFile *) = CFBridgingRelease(((void **)of)[0]);
  NSString *wrong = CFBridgingRelease(((void **)of)[1]);
  free(of);
  if (!file) return say_problem(wrong.UTF8String);
  dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{ then(file); });
}
// `source`: a message's, or a file's path. `then`: on a thread that may wait, with the file to be dropped.
static void with_file(const char *source, const char *name, const char *mime, NSString *wrong, void (^then)(MediaFile *file, NSURL *at)) {
  if (!source || !*source) return say_problem(wrong.UTF8String);
  if (*source == '/') {
    NSURL *at = [NSURL fileURLWithPath:words(source)];
    return dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{ then(NULL, at); });
  }
  void **of = calloc(2, sizeof *of);
  of[0] = (void *)CFBridgingRetain([^(MediaFile *file) { then(file, [NSURL fileURLWithFileSystemRepresentation:media_file_path(file) isDirectory:NO relativeToURL:nil]); } copy]);
  of[1] = (void *)CFBridgingRetain(wrong);
  media_file(source, name, mime, false, came, of);
}
static const char *kind_of(const char *name) {                // by its name
  UTType *t = [UTType typeWithFilenameExtension:words(name).pathExtension ?: @""];
  return (t.preferredMIMEType ?: @"application/octet-stream").UTF8String;
}

void host_copy_picture(const char *source) {
  with_file(source, NULL, NULL, @"Couldn’t download the photo", ^(MediaFile *file, NSURL *at) {
    NSData *d = [NSData dataWithContentsOfURL:at options:NSDataReadingMappedIfSafe error:NULL];
    CGImageSourceRef s = d ? CGImageSourceCreateWithData((__bridge CFDataRef)d, NULL) : NULL;
    NSString *type = s ? (__bridge NSString *)CGImageSourceGetType(s) : nil;
    NSMutableDictionary *item = [NSMutableDictionary dictionary];
    // As it is where every app reads it, so that a GIF still moves; and as a PNG where not.
    if (type && [@[UTTypePNG.identifier, UTTypeJPEG.identifier, UTTypeGIF.identifier] containsObject:type]) item[type] = [NSData dataWithData:d];
    if (!item.count || [type isEqual:UTTypeGIF.identifier]) {
      NSData *png = UIImagePNGRepresentation([UIImage imageWithData:d]);
      if (png) item[UTTypePNG.identifier] = png;
    }
    if (s) CFRelease(s);
    media_file_drop(file);
    if (!item.count) return say_wrong(@"Couldn’t copy the photo");
    on_main(^{
      UIPasteboard.generalPasteboard.items = @[item];
      with_lock(^{
        az_say("Copied", NULL, NULL);
        az_felt(AZ_TICK);
      });
    });
  });
}

// ---- into the photo library

void host_save(const char *source, bool video, const char *name) {
  if (video) az_lock(), az_say("Saving…", NULL, NULL), az_unlock(), az_wake();
  NSString *called = words(name);
  with_file(source, name, video ? "video/mp4" : NULL, video ? @"Couldn’t download the video" : @"Couldn’t download the photo", ^(MediaFile *file, NSURL *at) {
    if (video && !UIVideoAtPathIsCompatibleWithSavedPhotosAlbum(at.path)) {
      media_file_drop(file);
      return say_wrong(@"Couldn’t save this video");
    }
    [PHPhotoLibrary requestAuthorizationForAccessLevel:PHAccessLevelAddOnly handler:^(PHAuthorizationStatus may) {
      if (may != PHAuthorizationStatusAuthorized && may != PHAuthorizationStatusLimited) {
        media_file_drop(file);
        return say_wrong(@"Allow Chat to add to Photos in Settings");
      }
      void (^said)(BOOL) = ^(BOOL ok) {
        media_file_drop(file);
        if (ok) say_done(@"Saved");
        else say_wrong(@"Couldn’t save");
      };
      [PHPhotoLibrary.sharedPhotoLibrary performChanges:^{
        // The file itself: it stays what it was, and a GIF moves.
        PHAssetResourceCreationOptions *o = [PHAssetResourceCreationOptions new];
        o.originalFilename = called;
        [[PHAssetCreationRequest creationRequestForAsset] addResourceWithType:video ? PHAssetResourceTypeVideo : PHAssetResourceTypePhoto fileURL:at options:o];
      } completionHandler:^(BOOL ok, NSError *error) {
        UIImage *drawn = ok || video ? nil : [UIImage imageWithContentsOfFile:at.path];
        if (!drawn) return said(ok);
        // A kind the library doesn't take: drawn anew then.
        [PHPhotoLibrary.sharedPhotoLibrary performChanges:^{ [PHAssetChangeRequest creationRequestForAssetFromImage:drawn]; } completionHandler:^(BOOL ok, NSError *error) { said(ok); }];
      }];
    }];
  });
}

// ---- the system's viewer

@interface Looks_ : QLPreviewController <QLPreviewControllerDataSource, QLPreviewControllerDelegate>
@property(nonatomic) MediaFile *file;
@property(nonatomic, strong) NSURL *at;
@end
@implementation Looks_
- (NSInteger)numberOfPreviewItemsInPreviewController:(QLPreviewController *)c { return 1; }
- (id<QLPreviewItem>)previewController:(QLPreviewController *)c previewItemAtIndex:(NSInteger)i { return self.at; }
- (QLPreviewItemEditingMode)previewController:(QLPreviewController *)c editingModeForPreviewItem:(id<QLPreviewItem>)i { return QLPreviewItemEditingModeDisabled; }
- (void)dealloc { media_file_drop(_file); }
@end

void host_look(const char *source, const char *name, const char *mime) {
  NSString *wrong = [NSString stringWithFormat:@"Couldn’t open %@", words(name) ?: @"that file"];
  with_file(source, name, mime ? mime : kind_of(name), wrong, ^(MediaFile *file, NSURL *at) {
    on_main(^{
      Looks_ *v = [Looks_ new];
      v.file = file;
      v.at = at;
      v.dataSource = v;
      v.delegate = v;
      app_present(v);
    });
  });
}

// ---- pages of the web: signing in, and your account's own

@interface Page_ : NSObject <ASWebAuthenticationPresentationContextProviding>
@property(nonatomic, strong) ASWebAuthenticationSession *session;
@property(nonatomic, copy) void (^said)(NSString *callback, NSString *problem);
@end
static Page_ *page;                                           // one at a time
@implementation Page_
- (ASPresentationAnchor)presentationAnchorForWebAuthenticationSession:(ASWebAuthenticationSession *)s { return app_window(); }
- (void)ends:(NSString *)callback problem:(NSString *)problem {   // once
  void (^said)(NSString *, NSString *) = self.said;
  self.said = nil;
  if (page == self) page = nil;
  if (said) said(callback, problem);
}
@end

static void open_page(NSString *url, NSString *scheme, void (^said)(NSString *callback, NSString *problem)) {
  on_main(^{
    [page.session cancel];
    [page ends:nil problem:@""];
    NSURL *u = [NSURL URLWithString:url ?: @""];
    if (!u.host.length || !([u.scheme.lowercaseString isEqual:@"https"] || [u.scheme.lowercaseString isEqual:@"http"])) return said(nil, @"Couldn’t open the sign-in window");
    if (!app_window() || !app_in_front()) return said(nil, @"Return to Chat to finish signing in.");
    Page_ *p = page = [Page_ new];
    p.said = said;
    p.session = [[ASWebAuthenticationSession alloc] initWithURL:u callback:[ASWebAuthenticationSessionCallback callbackWithCustomScheme:scheme] completionHandler:^(NSURL *back, NSError *error) {
      bool gone = [error.domain isEqual:ASWebAuthenticationSessionErrorDomain] && error.code == ASWebAuthenticationSessionErrorCodeCanceledLogin;
      on_main(^{ [p ends:back.absoluteString problem:back ? nil : gone ? @"" : error.localizedDescription ?: @""]; });
    }];
    p.session.presentationContextProvider = p;
    if (![p.session start]) [p ends:nil problem:@"Couldn’t open the sign-in window"];   // it may not say so itself
  });
}
void host_web_sign_in(const char *url, const char *scheme, void (*got)(void *, const char *, const char *), void *of) {
  open_page(words(url), words(scheme), ^(NSString *callback, NSString *problem) { with_lock(^{ got(of, callback.UTF8String, problem.UTF8String); }); });
}
// In Safari, as before: it knows who is signed in there, and iOS doesn't ask whether Chat may "sign in" with it.
void host_web_page(const char *url) { host_open(url); }

// ---- the icon

static _Atomic(const char *) icon_now;
static void icon_is(NSString *name) { icon_now = name ? strdup(name.UTF8String) : NULL; }   // a handful in the app's whole life: the ones before may still be looked at
const char *host_icon_now(void) { return icon_now; }
void host_icon(const char *name) {
  NSString *n = words(name);
  on_main(^{
    UIApplication *a = UIApplication.sharedApplication;
    if (!a.supportsAlternateIcons || (n ? [n isEqual:a.alternateIconName] : !a.alternateIconName)) return;
    NSString *was = a.alternateIconName;
    with_lock(^{ icon_is(n); });
    [a setAlternateIconName:n completionHandler:^(NSError *error) {
      if (!error) return;
      with_lock(^{ icon_is(was); });
      say_wrong(error.localizedDescription);
    }];
  });
}

// ---- light and dark

static _Atomic int light;
void light_window(UIWindow *w) {
  UIUserInterfaceStyle s = light == 1 ? UIUserInterfaceStyleLight : light == 2 ? UIUserInterfaceStyleDark : UIUserInterfaceStyleUnspecified;
  if (w.overrideUserInterfaceStyle != s) w.overrideUserInterfaceStyle = s;   // sheets that are open follow it too
}
void host_light(int which) {
  light = which;
  on_main(^{ light_window(app_window()); });
}

// ---- what the hand feels

static void felt(AzFelt what) {                               // with the lock, from any thread
  if (!prefs.haptics) return;
  on_main(^{
    static UISelectionFeedbackGenerator *tick;
    static UIImpactFeedbackGenerator *grab;
    static UINotificationFeedbackGenerator *end;
    if (!tick) tick = [UISelectionFeedbackGenerator new], grab = [[UIImpactFeedbackGenerator alloc] initWithStyle:UIImpactFeedbackStyleRigid], end = [UINotificationFeedbackGenerator new];
    if (what == AZ_TICK) [tick selectionChanged], [tick prepare];
    else if (what == AZ_GRAB) [grab impactOccurredWithIntensity:.8];
    else [end notificationOccurred:what == AZ_DONE ? UINotificationFeedbackTypeSuccess : UINotificationFeedbackTypeError];
  });
}

// ---- time in the background

static UIBackgroundTaskIdentifier held;                       // with the lock
static bool holds, up;                                        // up: iOS has said that its time is over
void host_let_sleep(void) {
  az_lock();
  if (holds) {
    if (up) os_log(OS_LOG_DEFAULT, "closed, after iOS's time was up");
    holds = up = false;
    [UIApplication.sharedApplication endBackgroundTask:held];
  }
  az_unlock();
}
void host_hold_awake(void) {
  az_lock();
  if (!holds && UIApplication.sharedApplication) {
    held = [UIApplication.sharedApplication beginBackgroundTaskWithName:@"Closing the store" expirationHandler:^{
      // Asleep with a file of the group's open the app would be killed (0xdead10cc). So the time isn't given back now, but once the store is closed: session.c does that then.
      os_log(OS_LOG_DEFAULT, "iOS's time is up, and the store is open");
      az_lock();
      up = holds;
      you_out_of_time();
      az_unlock();
    }];
    holds = held != UIBackgroundTaskInvalid;
  }
  az_unlock();
}
double host_time_left(void) {
#ifdef DEBUG
  if ([NSUserDefaults.standardUserDefaults boolForKey:@"proof.timeless"]) return 1 << 20;   // to see what happens when iOS takes it all the same (tests/out_of_time.sh)
#endif
  double t = UIApplication.sharedApplication.backgroundTimeRemaining;
  return t < 1 << 20 ? t : 1 << 20;                           // in front it is as long as there is
}

// ---- the phone

static bool readable(void) {                                  // whether it was unlocked once since it was started
  char *json;
  Keychain how = keychain_get("account", &json);
  if (json) memset_s(json, strlen(json), 0, strlen(json));
  free(json);
  return how != KEYCHAIN_LOCKED;
}
void host_when_unlocked(void (*f)(void)) {
  __block id token;
  token = [NSNotificationCenter.defaultCenter addObserverForName:UIApplicationProtectedDataDidBecomeAvailable object:nil queue:NSOperationQueue.mainQueue usingBlock:^(NSNotification *n) {
    if (!token) return;
    [NSNotificationCenter.defaultCenter removeObserver:token];
    token = nil;
    with_lock(^{ f(); });
  }];
  // It may have been while this was asked.
  dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
    if (readable()) on_main(^{ [NSNotificationCenter.defaultCenter postNotificationName:UIApplicationProtectedDataDidBecomeAvailable object:nil]; });
  });
}

const char *host_device_name(void) {
  static const char *name;
  static dispatch_once_t once;
  dispatch_once(&once, ^{ name = strdup(UIDevice.currentDevice.name.UTF8String); });
  return name;
}

// ---- whom you write to: iOS suggests them in the share sheet. It is told which chat a message went to, never what it said, and it stays on this phone.

static NSData *drawn_face(NSString *room, NSString *name) {   // its initial on its colour, as the app shows it
  static const uint32_t tints[] = {0xe5484d, 0xf76b15, 0xffc53d, 0x30a46c, 0x12a594, 0x0090ff, 0x6e56cf, 0xd6409f};
  uint32_t h = 0;
  for (const uint8_t *b = (const uint8_t *)room.UTF8String; *b; b++) h = h * 31 + *b;
  uint32_t c = tints[h % 8];
  NSUInteger from = 0;
  while (from < name.length && [@"@#!" containsString:[name substringWithRange:NSMakeRange(from, 1)]]) from++;
  NSString *letter = from < name.length ? [name substringWithRange:[name rangeOfComposedCharacterSequenceAtIndex:from]].uppercaseString : @"?";
  UIGraphicsImageRendererFormat *f = [UIGraphicsImageRendererFormat preferredFormat];
  f.scale = 1;
  CGSize size = CGSizeMake(192, 192);
  return [[[UIGraphicsImageRenderer alloc] initWithSize:size format:f] PNGDataWithActions:^(UIGraphicsImageRendererContext *x) {
    [[UIColor colorWithRed:(c >> 16) / 255. green:(c >> 8 & 255) / 255. blue:(c & 255) / 255. alpha:1] setFill];
    [x fillRect:(CGRect){{0, 0}, size}];
    NSDictionary *look = @{NSFontAttributeName: [UIFont systemFontOfSize:84 weight:UIFontWeightSemibold], NSForegroundColorAttributeName: UIColor.whiteColor};
    CGSize t = [letter sizeWithAttributes:look];
    [letter drawAtPoint:CGPointMake((size.width - t.width) / 2, (size.height - t.height) / 2) withAttributes:look];
  }];
}
static NSData *small_face(NSString *path) {                   // the system keeps each: no more of it than it shows
  CGImageSourceRef s = path ? CGImageSourceCreateWithURL((__bridge CFURLRef)[NSURL fileURLWithPath:path], NULL) : NULL;
  if (!s) return nil;
  CGImageRef small = CGImageSourceCreateThumbnailAtIndex(s, 0, (__bridge CFDictionaryRef)@{(__bridge id)kCGImageSourceCreateThumbnailFromImageAlways: @YES,
    (__bridge id)kCGImageSourceCreateThumbnailWithTransform: @YES, (__bridge id)kCGImageSourceThumbnailMaxPixelSize: @192});
  CFRelease(s);
  if (!small) return nil;
  NSData *png = UIImagePNGRepresentation([UIImage imageWithCGImage:small]);
  CGImageRelease(small);
  return png;
}

void host_suggest(const char *room, const char *name, const char *face_path, bool dm) {
  NSString *r = words(room), *n = words(name) ?: @"", *f = words(face_path);
  if (!r) return;
  dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
    INSendMessageIntent *i = [[INSendMessageIntent alloc] initWithRecipients:nil outgoingMessageType:INOutgoingMessageTypeOutgoingMessageText content:nil
                                                          speakableGroupName:[[INSpeakableString alloc] initWithSpokenPhrase:n] conversationIdentifier:r serviceName:nil sender:nil attachments:nil];
    [i setImage:[INImage imageWithImageData:small_face(f) ?: drawn_face(r, n)] forParameterNamed:@"speakableGroupName"];
    INInteraction *one = [[INInteraction alloc] initWithIntent:i response:nil];
    one.direction = INInteractionDirectionOutgoing;
    one.groupIdentifier = r;
    [one donateInteractionWithCompletion:nil];
  });
}
void host_forget(const char *room) {
  if (room) [INInteraction deleteInteractionsWithGroupIdentifier:words(room) completion:nil];
  else [INInteraction deleteAllInteractionsWithCompletion:nil];
}

// ---- as it starts

static void announces(const char *text) {                     // what is said for a moment, to whoever doesn't see it
  NSString *said = words(text);
  if (said) on_main(^{ UIAccessibilityPostNotification(UIAccessibilityAnnouncementNotification, said); });
}
void system_start(void) {
  az_feels_it = felt;
  az_said = announces;
  on_main(^{                                                  // once there is an application to ask
    UIApplication *a = UIApplication.sharedApplication;
    with_lock(^{ icon_is(a.alternateIconName); });
    // One the app no longer has goes back to its own.
    if (a.alternateIconName && ![@[@"Lattice", @"Smile"] containsObject:a.alternateIconName]) host_icon(NULL);
  });
}
