// Touches the simulator's screen for measure.py, and says when. It never asks an app anything: XCTest's own launches and queries put code of its own into the app that is
// tested, which would then be measured along with it. So apps are started by their icon and touched by place.
// Reads one JSON object a line from $CMD, answers each in $CMD.said: {"id":…,"from":…,"to":…}, in seconds of mach_continuous_time, the clock probe.m reads.
#import <XCTest/XCTest.h>
#import <mach/mach_time.h>

@interface XCPointerEventPath : NSObject
- (instancetype)initForTouchAtPoint:(CGPoint)p offset:(double)t;
- (void)moveToPoint:(CGPoint)p atOffset:(double)t;
- (void)liftUpAtOffset:(double)t;
@end
@interface XCSynthesizedEventRecord : NSObject
- (instancetype)initWithName:(NSString *)name displayID:(NSUInteger)d interfaceOrientation:(long)o;
- (void)setTargetProcessID:(int)pid;
- (BOOL)synthesizeWithError:(NSError **)error;
- (void)addPointerEventPath:(XCPointerEventPath *)p;
@end
static double now(void) { static mach_timebase_info_data_t b; if (!b.denom) mach_timebase_info(&b); return (double)mach_continuous_time() * b.numer / b.denom / 1e9; }

@interface Runner : XCTestCase
@end
@implementation Runner
// points: [[x, y, seconds], …], the last is where it is lifted.
- (NSString *)touch:(NSArray<NSArray<NSNumber *> *> *)at of:(int)pid {
  XCPointerEventPath *p = [[XCPointerEventPath alloc] initForTouchAtPoint:CGPointMake(at[0][0].doubleValue, at[0][1].doubleValue) offset:0];
  for (NSUInteger i = 1; i < at.count; i++) [p moveToPoint:CGPointMake(at[i][0].doubleValue, at[i][1].doubleValue) atOffset:at[i][2].doubleValue];
  [p liftUpAtOffset:at.lastObject[2].doubleValue];
  XCSynthesizedEventRecord *e = [[XCSynthesizedEventRecord alloc] initWithName:@"touch" displayID:[[XCUIScreen.mainScreen valueForKey:@"displayID"] unsignedIntegerValue] interfaceOrientation:1];
  if (pid) [e setTargetProcessID:pid];
  [e addPointerEventPath:p];
  NSError *error = nil;
  return [e synthesizeWithError:&error] ? nil : error.description ?: @"no reason given";
}
- (void)testRun {
  self.continueAfterFailure = YES;
  NSString *cmd = NSProcessInfo.processInfo.environment[@"CMD"], *saidAt = [cmd stringByAppendingString:@".said"];
  FILE *in = fopen(cmd.fileSystemRepresentation, "r"), *out = fopen(saidAt.fileSystemRepresentation, "w");
  char line[1 << 16];
  fprintf(out, "{\"id\":0}\n"), fflush(out);
  for (double last = now(); now() - last < 400;) {
    if (!fgets(line, sizeof line, in)) { clearerr(in), usleep(2000); continue; }
    if (!strchr(line, '\n')) { fseek(in, -(long)strlen(line), SEEK_CUR); usleep(2000); continue; }
    NSDictionary *c = [NSJSONSerialization JSONObjectWithData:[NSData dataWithBytes:line length:strlen(line)] options:0 error:NULL];
    NSString *what = c[@"do"];
    NSMutableDictionary *said = [@{@"id": c[@"id"]} mutableCopy];
    last = now();
    said[@"from"] = @(last);
    if ([what isEqual:@"end"]) break;
    else if ([what isEqual:@"touch"]) said[@"wrong"] = [self touch:c[@"at"] of:[c[@"pid"] intValue]];
    else if ([what isEqual:@"none"]) {}
    else if ([what isEqual:@"home"]) [XCUIDevice.sharedDevice pressButton:XCUIDeviceButtonHome];
    else if ([what isEqual:@"icons"]) {                        // of the Home Screen, which isn't measured
      XCUIApplication *home = [[XCUIApplication alloc] initWithBundleIdentifier:@"com.apple.springboard"];
      for (NSString *name in c[@"names"]) {
        XCUIElement *i = [home.icons matchingIdentifier:name].firstMatch;
        if (i.exists) { CGRect r = i.frame; said[name] = @[@(CGRectGetMidX(r)), @(r.origin.y + r.size.width / 2)]; }
      }
    } else if ([what isEqual:@"shot"]) [XCUIScreen.mainScreen.screenshot.PNGRepresentation writeToFile:c[@"file"] atomically:YES];
    said[@"to"] = @(now());
    fprintf(out, "%s\n", [[NSString alloc] initWithData:[NSJSONSerialization dataWithJSONObject:said options:0 error:NULL] encoding:NSUTF8StringEncoding].UTF8String), fflush(out);
  }
}
@end
