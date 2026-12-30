// The least an app can do, for what the simulator and the runner cost by themselves: its screen turns black as it is touched, and it writes down when the touch was made.
#import <UIKit/UIKit.h>
#import <mach/mach_time.h>
static double continuous(void) { mach_timebase_info_data_t b; mach_timebase_info(&b); return (double)mach_continuous_time() * b.numer / b.denom / 1e9; }
@interface Page : UIViewController
@end
@implementation Page
- (void)viewDidLoad { [super viewDidLoad]; self.view.backgroundColor = UIColor.whiteColor; }
- (void)touchesBegan:(NSSet<UITouch *> *)t withEvent:(UIEvent *)e {
  static bool on;
  self.view.backgroundColor = (on = !on) ? UIColor.blackColor : UIColor.whiteColor;
  FILE *f = fopen([NSSearchPathForDirectoriesInDomains(NSDocumentDirectory, NSUserDomainMask, YES)[0] stringByAppendingPathComponent:@"touches"].fileSystemRepresentation, "a");
  double here = continuous();
  fprintf(f, "%.6f %.6f\n", here - (NSProcessInfo.processInfo.systemUptime - e.timestamp), here), fclose(f);   // made, and told of
}
@end
@interface App : UIResponder <UIApplicationDelegate>
@end
@interface Scene : UIResponder <UIWindowSceneDelegate>
@property(nonatomic, strong) UIWindow *window;
@end
@implementation Scene
- (void)scene:(UIScene *)s willConnectToSession:(UISceneSession *)x options:(UISceneConnectionOptions *)o {
  self.window = [[UIWindow alloc] initWithWindowScene:(UIWindowScene *)s];
  self.window.rootViewController = [Page new];
  [self.window makeKeyAndVisible];
}
@end
@implementation App
- (UISceneConfiguration *)application:(UIApplication *)a configurationForConnectingSceneSession:(UISceneSession *)s options:(UISceneConnectionOptions *)o {
  UISceneConfiguration *c = [UISceneConfiguration configurationWithName:nil sessionRole:s.role];
  c.delegateClass = Scene.class;
  return c;
}
@end
int main(int argc, char **argv) { @autoreleasepool { return UIApplicationMain(argc, argv, nil, @"App"); } }
