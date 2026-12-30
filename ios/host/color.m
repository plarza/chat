// The system's colour picker, for a colour of one's own: its grid, its spectrum, its dropper, and those that were kept.
#import <UIKit/UIKit.h>
#include "color.h"
#define Rect AzRect
#include "ui.h"
#undef Rect

@interface AzColorHand : NSObject <UIColorPickerViewControllerDelegate>
@end
static AzColorHand *hand;
static void (*told)(void *, const char *, bool);
static void *whose;

static void tell(UIColor *c, bool done) {
  CGFloat r = 0, g = 0, b = 0, a = 0;
  [c getRed:&r green:&g blue:&b alpha:&a];
  char hex[8];
#define BYTE(v) ((int)lround(MAX(0, MIN(1, v)) * 255))
  snprintf(hex, sizeof hex, "#%02x%02x%02x", BYTE(r), BYTE(g), BYTE(b));
  az_lock();
  if (told) told(whose, hex, done);
  if (done) told = NULL;
  az_unlock();
}
@implementation AzColorHand
- (void)colorPickerViewController:(UIColorPickerViewController *)p didSelectColor:(UIColor *)c continuously:(BOOL)on { tell(c, false); }
- (void)colorPickerViewControllerDidFinish:(UIColorPickerViewController *)p { tell(p.selectedColor, true); }
@end

void host_pick_color(const char *now, void (*got)(void *, const char *, bool), void *of) {
  unsigned long n = now && *now == '#' ? strtoul(now + 1, NULL, 16) : 0x3478f6;
  dispatch_async(dispatch_get_main_queue(), ^{
    UIWindow *window = nil;
    for (UIScene *s in UIApplication.sharedApplication.connectedScenes)
      if ([s isKindOfClass:UIWindowScene.class] && !window) window = ((UIWindowScene *)s).keyWindow;
    UIViewController *top = window.rootViewController;
    while (top.presentedViewController) top = top.presentedViewController;
    if (!top) return;
    if (!hand) hand = [AzColorHand new];
    az_lock();
    told = got;
    whose = of;
    az_unlock();
    UIColorPickerViewController *p = [UIColorPickerViewController new];
    p.supportsAlpha = NO;
    p.selectedColor = [UIColor colorWithRed:(n >> 16 & 255) / 255. green:(n >> 8 & 255) / 255. blue:(n & 255) / 255. alpha:1];
    p.delegate = hand;
    [top presentViewController:p animated:YES completion:nil];
  });
}
