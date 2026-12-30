// Where a video can be seen beside this phone. Only the system may say what there is and ask which, so its own button lies over the one that is drawn, and is not seen.
#import "here.h"
#import <AVFoundation/AVFoundation.h>
#import <AVKit/AVKit.h>
#include <stdatomic.h>
asm(".linker_option \"-framework\", \"AVKit\"");

@interface Route_ : NSObject <AVRoutePickerViewDelegate>
@end
static AVRouteDetector *detector;                             // on `asks`: the system may take its time, and nobody waits for it
static AVRoutePickerView *button;                             // these on the main thread
static Route_ *told;
static void (*opens)(void);
static atomic_bool there;
static dispatch_queue_t asks(void) {
  static dispatch_queue_t q;
  static dispatch_once_t once;
  dispatch_once(&once, ^{ q = dispatch_queue_create("routes", dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_UTILITY, 0)); });
  return q;
}

@implementation Route_
- (void)routePickerViewWillBeginPresentingRoutes:(AVRoutePickerView *)v { with_lock(^{ if (opens) opens(); }); }
- (void)found:(NSNotification *)n {
  dispatch_async(asks(), ^{
    atomic_store(&there, detector.routeDetectionEnabled && detector.multipleRoutesDetected);
    az_wake();
  });
}
@end

void host_routes(bool look) {
  dispatch_async(asks(), ^{
    if (look && !detector) {
      static Route_ *hears;
      hears = [Route_ new];
      detector = [AVRouteDetector new];
      [NSNotificationCenter.defaultCenter addObserver:hears selector:@selector(found:) name:AVRouteDetectorMultipleRoutesDetectedDidChangeNotification object:detector];
    }
    detector.routeDetectionEnabled = look;                    // it asks the network for as long as it does
    atomic_store(&there, look && detector.multipleRoutesDetected);
    if (look) az_wake();
  });
}
bool host_route(void) { return atomic_load(&there); }
void host_route_button(float x, float y, float size, float wide, void (*on_open)(void)) {
  on_main(^{
    opens = on_open;
    if (size <= 0) return (void)(button.hidden = YES);
    UIView *over = app_window().rootViewController.view;
    if (!over) return;
    if (!button) {
      told = told ?: [Route_ new];
      button = [AVRoutePickerView new];
      button.prioritizesVideoDevices = YES;
      button.tintColor = button.activeTintColor = UIColor.clearColor;
      button.delegate = told;
    }
    if (button.superview != over) [over addSubview:button];
    [over bringSubviewToFront:button];
    CGFloat k = wide > 0 ? over.bounds.size.width / wide : 1;   // the page may be drawn larger than it is laid out
    button.frame = CGRectMake(x * k, y * k, size * k, size * k);
    button.hidden = NO;
  });
}
void host_route_ask(void) {
  on_main(^{
    for (UIView *v in button.subviews)
      if ([v isKindOfClass:UIButton.class]) return [(UIButton *)v sendActionsForControlEvents:UIControlEventTouchUpInside];
  });
}
