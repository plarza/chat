// What the host's own files share.
#pragma once
#define Rect AzRect                                           // Apple has a Rect of its own
#include "chat.h"
#include "feel.h"
#undef Rect
#include "host.h"
#import <UIKit/UIKit.h>
#import <UserNotifications/UserNotifications.h>

static inline NSString *words(const char *s) { return s ? [NSString stringWithUTF8String:s] : nil; }   // nil too for what isn't UTF-8
static inline void on_main(dispatch_block_t f) { dispatch_async(dispatch_get_main_queue(), f); }   // never at once: whoever asks may hold the lock, and the main thread wait for it
static inline void with_lock(dispatch_block_t f) {            // and a frame after it
  az_lock();
  f();
  az_unlock();
  az_wake();
}
// ---- main.m
UIWindow *app_window(void);                                   // NULL: there is none, the app was started to do something in the background
UIViewController *app_top(void);                              // the uppermost, for whatever comes over the app
bool app_in_front(void);
void app_unseen(void);                                        // if there never was a window nobody is here: the account is told so, and closed once nothing needs it
void app_present(UIViewController *v);
NSURL *own_place(NSString *name);                             // for a file of that name, in a folder of its own. Gone with the next start, and with the account
NSURL *own(NSURL *file, NSString *name);                      // the file itself moved there, or copied where it can't be; nil: it can't be read
NSURL *own_copy(NSURL *file, NSString *name);                 // where it has to stay as well
// ---- system.m
void system_start(void);
void light_window(UIWindow *w);                               // as host_light last said
// ---- push.m
@interface ChatPush : NSObject <UNUserNotificationCenterDelegate>
@end
extern ChatPush *push;
void push_start(void);                                        // before the app has finished launching: a tap that started it comes right after
void push_token(NSData *token);
void push_seen(void);                                         // the app is in front again
