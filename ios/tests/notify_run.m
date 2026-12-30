// The extension that fills in notifications, run by hand: iOS starts it for a push from Apple only, never for one from simctl. On the made-up account:
//   tests/notify.sh          on this Mac
//   SIM=<udid> tests/notify.sh     in a simulator, where iOS makes it a message from a person
//   SIM=<udid> REAL=1 tests/notify.sh     with the engine itself, on the account that is signed in there: the app's Keychain, its store. NOTIFY="!room $event": a message of it
// Says what would be shown, and how much memory that took at the worst: iOS gives 24 MB.
#include "host.h"
#ifndef REAL
#include "fake.h"
#endif
#import <Foundation/Foundation.h>
#import <UserNotifications/UserNotifications.h>
#import <mach/mach.h>

#ifndef REAL
// In place of host/keychain.m: a program without an app has no Keychain group.
static bool signed_in = true;
Keychain keychain_get(const char *name, char **json) {
  *json = signed_in ? strdup("{\"folder\":\"chat\\/00000000-0000-4000-8000-000000000000\",\"key\":\"AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA=\"}") : NULL;
  return signed_in ? KEYCHAIN_OK : KEYCHAIN_NONE;
}
const char *host_folder(void) { return NSTemporaryDirectory().fileSystemRepresentation; }
#endif

static double most(void) {
  task_vm_info_data_t i;
  mach_msg_type_number_t n = TASK_VM_INFO_COUNT;
  task_info(mach_task_self(), TASK_VM_INFO, (task_info_t)&i, &n);
  return i.ledger_phys_footprint_peak / 1048576.;
}
static UNNotificationContent *fill(NSDictionary *about, bool hurry) {
  UNMutableNotificationContent *c = [UNMutableNotificationContent new];
  c.title = @"Chat", c.body = @"New message", c.userInfo = about;
  UNNotificationRequest *r = [UNNotificationRequest requestWithIdentifier:@"x" content:c trigger:nil];
  UNNotificationServiceExtension *e = [NSClassFromString(@"NotificationService") new];
  dispatch_semaphore_t done = dispatch_semaphore_create(0);
  __block UNNotificationContent *shown;
  __block int times = 0;
  [e didReceiveNotificationRequest:r withContentHandler:^(UNNotificationContent *x) {
    shown = x;
    times++;
    dispatch_semaphore_signal(done);
  }];
  if (hurry) [e serviceExtensionTimeWillExpire];
  if (dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, 30 * NSEC_PER_SEC))) puts("never answered"), exit(1);
  usleep(300000);                                             // a second answer would come now
  if (times != 1) printf("answered %d times\n", times), exit(1);
  return shown;
}
#define IS(x) do { if (!(x)) printf("%d: not so: %s\n", __LINE__, #x), exit(1); } while (0)
#ifdef REAL
int main(void) {
  @autoreleasepool {
    double before = most();
    char *json;
    IS(keychain_get("account", &json) == KEYCHAIN_OK);
    NSArray *a = [@(getenv("NOTIFY") ?: "!nowhere:example.org $nothing") componentsSeparatedByString:@" "];
    for (int i = 0; i < 4; i++) {
      double began = CFAbsoluteTimeGetCurrent();
      UNNotificationContent *c = fill(@{@"room_id": a[0], @"event_id": a[1]}, false);
      printf("%s; %.0f ms; %.1f MB at most, %.1f of them before anything was done\n", c.categoryIdentifier.length ? "filled in" : "left as it came", (CFAbsoluteTimeGetCurrent() - began) * 1e3 - 300, most(), before);
    }
  }
}
#else
int main(void) {
  @autoreleasepool {
    double before = most();
    NSDictionary *two = @{@"room_id": @"!dm-mira:example.org", @"event_id": @"$1"}, *many = @{@"room_id": @"!paradoxes:example.org", @"event_id": @"$2"};
    for (NSDictionary *d in @[two, many]) {
      UNNotificationContent *c = fill(d, false);
      printf("%s | %s | %s | %s\n", c.title.UTF8String, c.subtitle.UTF8String, c.body.UTF8String, c.categoryIdentifier.UTF8String);
      IS([c.categoryIdentifier isEqual:@"message"] && [c.threadIdentifier isEqual:d[@"room_id"]] && [c.body hasSuffix:@"Sunday?"] && [c.userInfo isEqual:d]);
      IS([c.title isEqual:@"mira"] && (d == two ? !c.subtitle.length : [c.subtitle isEqual:@"paradoxes"]));
    }
    IS([fill(@{@"room_id": @"!x"}, false).body isEqual:@"New message"]);
    // Out of time at once: the push's own words, and nothing twice.
    IS([fill(two, true).body isEqual:@"New message"]);
    // Two at a time, one after the other.
    dispatch_group_t g = dispatch_group_create();
    __block int right = 0;
    for (int i = 0; i < 4; i++) dispatch_group_async(g, dispatch_get_global_queue(0, 0), ^{ if ([fill(two, false).body hasSuffix:@"Sunday?"]) __atomic_add_fetch(&right, 1, __ATOMIC_RELAXED); });
    dispatch_group_wait(g, DISPATCH_TIME_FOREVER);
    IS(right == 4);
    // The store is opened by one at a time, and each closed before the next.
    for (const char *p = fake_did, *was = ""; (p = strpbrk(p, "oc")); p++) {
      bool opens = !strncmp(p, "open", 4), closes = !strncmp(p, "close", 5);
      if (!opens && !closes) continue;
      IS(!(opens && !strncmp(was, "open", 4)));
      was = p, p += 3;
    }
    // Too slow: it leaves by itself, with the store closed before iOS hears of it. Each step takes .7 s, and after 1 it goes.
    fake_delay = .7;
    fake_did_clear();
    double began = CFAbsoluteTimeGetCurrent();
    UNNotificationContent *slow = fill(two, false);
    double took = CFAbsoluteTimeGetCurrent() - began - .3;
    printf("slow: \"%s\" after %.1f s\n", slow.body.UTF8String, took);
    IS(took > 1.6 && took < 4 && strstr(fake_did, "close"));
    fake_delay = 0;
    signed_in = false;
    IS([fill(two, false).body isEqual:@"New message"]);
    printf("notify: good; %.1f MB at most, %.1f of them before anything was done\n", most(), before);
  }
}
#endif
