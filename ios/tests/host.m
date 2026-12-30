// host.h without a phone: no window, no Keychain, no network. What was asked for stands in `host_did`, a line for each, oldest first; what the pickers and the camera
// give is what a test has put into `host_gives`.
#define Rect AzRect
#include "chat.h"
#undef Rect
#include "color.h"
#include "host.h"
#include "host_test.h"
#import <Foundation/Foundation.h>

char host_did[4096];
const char *host_gives[16];
const char *host_scans, *host_signs = "network.aza.chat:/oauth/callback?code=made-up&state=made-up", *host_colors = "#3366ff";
int host_gives_count, host_may = 1;
size_t host_scans_length;
double host_left = 32;

void (*host_shared)(const HostShared *);
void (*host_opened)(const char *, const char *);
const char *(*host_on_screen)(void);

static NSLock *lock;
static NSMutableDictionary *items;
static NSString *items_at;
static dispatch_queue_t later;                                // answers come after what was asked has returned, one after the other
__attribute__((constructor)) static void begin(void) {
  lock = [NSLock new];
  items = [NSMutableDictionary dictionary];
  const char *store = getenv("CHAT_STORE");                   // real.sh: a folder that is still there the next time, and what the Keychain held with it
  if (store) items_at = [@(store) stringByAppendingPathComponent:@"keychain.plist"], [items addEntriesFromDictionary:[NSDictionary dictionaryWithContentsOfFile:items_at] ?: @{}];
  later = dispatch_queue_create("host", DISPATCH_QUEUE_SERIAL);
}
static void did(const char *format, ...) {
  char line[512];
  va_list a;
  va_start(a, format);
  vsnprintf(line, sizeof line, format, a);
  va_end(a);
  [lock lock];
  size_t n = strlen(host_did), more = strlen(line) + 1;
  while (n + more >= sizeof host_did) {                       // the oldest go
    char *end = strchr(host_did, '\n');
    size_t gone = end ? (size_t)(end + 1 - host_did) : n;
    memmove(host_did, host_did + gone, n - gone + 1);
    n -= gone;
  }
  snprintf(host_did + n, sizeof host_did - n, "%s\n", line);
  [lock unlock];
}
static void answer(dispatch_block_t f) {
  dispatch_async(later, ^{
    az_lock();
    f();
    az_unlock();
    az_wake();
  });
}
void host_forget_all(void) {
  [lock lock];
  *host_did = 0;
  [lock unlock];
}
void host_settle(void) { dispatch_sync(later, ^{}); }
#define OR(s) ((s) ? (s) : "-")

// What a picker gives is the app's to delete: a copy of what the test has.
static NSString *copy_of(const char *path) {
  if (!path) return nil;
  NSString *from = @(path), *folder = [NSTemporaryDirectory() stringByAppendingPathComponent:NSUUID.UUID.UUIDString], *to = [folder stringByAppendingPathComponent:from.lastPathComponent];
  NSFileManager *m = NSFileManager.defaultManager;
  return [m createDirectoryAtPath:folder withIntermediateDirectories:YES attributes:nil error:NULL] && [m copyItemAtPath:from toPath:to error:NULL] ? to : nil;
}
static void give(int most, void (*each)(void *, const char *, const char *, bool), void *of) {
  answer(^{
    int n = host_gives_count < most ? host_gives_count : most;
    if (!n) each(of, NULL, NULL, true);
    for (int i = 0; i < n; i++) each(of, copy_of(host_gives[i]).UTF8String, host_gives[i] ? @(host_gives[i]).lastPathComponent.UTF8String : "lost.jpg", i + 1 == n);
  });
}

void host_open(const char *url) { did("open %s", OR(url)); }
void host_copy(const char *text) { did("copy %s", OR(text)); }
void host_copy_secret(const char *text) { did("copy secret"); }
void host_copy_picture(const char *source) { did("copy picture %s", OR(source)); }
void host_share(const char *what) { did("share %s", OR(what)); }
void host_save(const char *source, bool video, const char *name) { did("save %s %s %s", video ? "video" : "photo", OR(source), OR(name)); }
void host_look(const char *source, const char *name, const char *mime) { did("look %s %s %s", OR(source), OR(name), OR(mime)); }
void host_pick_photos(int most, void (*each)(void *, const char *, const char *, bool), void *of) {
  did("pick photos %d", most);
  give(most, each, of);
}
void host_pick_files(void (*each)(void *, const char *, const char *, bool), void *of) {
  did("pick files");
  give(16, each, of);
}
void host_pick_picture(void (*got)(void *, const char *), void *of) {
  did("pick picture");
  answer(^{ got(of, host_gives_count ? copy_of(host_gives[0]).UTF8String : NULL); });
}
void host_scan(void (*got)(void *, const void *, size_t), void *of) {
  did("scan");
  answer(^{ got(of, host_scans, !host_scans ? 0 : host_scans_length ? host_scans_length : strlen(host_scans)); });
}
bool host_signs_there;
@interface Leads : NSObject <NSURLSessionTaskDelegate>
@end
@implementation Leads
- (void)URLSession:(NSURLSession *)s task:(NSURLSessionTask *)t willPerformHTTPRedirection:(NSHTTPURLResponse *)r newRequest:(NSURLRequest *)q completionHandler:(void (^)(NSURLRequest *))go { go(nil); }
@end
void host_web_sign_in(const char *url, const char *scheme, void (*got)(void *, const char *, const char *), void *of) {
  did("sign in %s", OR(url));
  if (!host_signs_there) return answer(^{ got(of, host_signs, host_signs ? NULL : ""); });
  NSURL *page = [NSURL URLWithString:@(url)];
  NSString *own = @(scheme);
  [[[NSURLSession sessionWithConfiguration:NSURLSessionConfiguration.ephemeralSessionConfiguration delegate:[Leads new] delegateQueue:nil]
      dataTaskWithURL:page completionHandler:^(NSData *d, NSURLResponse *r, NSError *e) {
    NSString *to = [(NSHTTPURLResponse *)r valueForHTTPHeaderField:@"Location"];
    bool back = [to.lowercaseString hasPrefix:[own stringByAppendingString:@":"]];
    answer(^{ got(of, back ? to.UTF8String : NULL, back ? NULL : ""); });   // it led nowhere: closed by hand
  }] resume];
}
void host_web_page(const char *url) { did("page %s", OR(url)); }
void host_badge(int unread) { did("badge %d", unread); }
void host_ask_to_notify(void (*token)(const char *)) { did("ask to notify"); }
int host_may_notify(void) { return host_may; }
void host_open_settings(void) { did("open settings"); }
static const char *icon;
void host_icon(const char *name) {
  did("icon %s", OR(name));
  icon = name ? strdup(name) : NULL;
}
const char *host_icon_now(void) { return icon; }
void host_light(int which) { did("light %d", which); }
void host_clock(bool shown) { did("clock %d", shown); }
bool host_television;
static bool looks_for;
void host_routes(bool look) { looks_for = look, did("routes %d", look); }
bool host_route(void) { return looks_for && host_television; }
void host_route_button(float x, float y, float size, float wide, void (*opens)(void)) { did("route button %g %g %g", x, y, size); }
void host_route_ask(void) { did("route ask"); }
void host_suggest(const char *room, const char *name, const char *face, bool dm) { did("suggest %s", OR(room)); }
void host_forget(const char *room) { did("forget %s", OR(room)); }
void host_clear(const char *room) { did("clear %s", OR(room)); }
bool host_push_sandbox(void) { return true; }

void host_recent_photos(int most, void (*got)(void *, const char *const *, int), void *of) {
  did("recent photos %d", most);
  answer(^{ got(of, host_gives, host_may < 0 ? -1 : host_gives_count < most ? host_gives_count : most); });
}
void host_ask_photos(void (*may)(void *, bool), void *of) {
  did("ask photos");
  answer(^{ may(of, host_may > 0); });
}
void host_take_recent(const char *id, void (*got)(void *, const char *, const char *), void *of) {
  did("take recent %s", OR(id));
  NSString *path = copy_of(id);
  answer(^{ got(of, path.UTF8String, path.lastPathComponent.UTF8String); });
}
void host_camera(void (*got)(void *, const char *, const char *), void *of) {
  did("camera");
  answer(^{
    NSString *path = host_gives_count ? copy_of(host_gives[0]) : nil;
    got(of, path.UTF8String, path.lastPathComponent.UTF8String);
  });
}
void host_pick_color(const char *was, void (*got)(void *, const char *, bool), void *of) {
  did("pick color %s", OR(was));
  answer(^{ got(of, host_colors, true); });
}

Keychain keychain_get(const char *name, char **json) {
  [lock lock];
  NSString *is = items[@(name)];
  *json = is ? strdup(is.UTF8String) : NULL;
  [lock unlock];
  return is ? KEYCHAIN_OK : KEYCHAIN_NONE;
}
Keychain keychain_set(const char *name, const char *json) {
  [lock lock];
  items[@(name)] = @(json);
  if (items_at) [items writeToFile:items_at atomically:YES];
  [lock unlock];
  return KEYCHAIN_OK;
}
Keychain keychain_delete(const char *name) {
  [lock lock];
  [items removeObjectForKey:@(name)];
  if (items_at) [items writeToFile:items_at atomically:YES];
  [lock unlock];
  return KEYCHAIN_OK;
}
void host_when_unlocked(void (*f)(void)) { answer(^{ f(); }); }
const char *host_folder(void) {
  static const char *folder;
  static dispatch_once_t once;
  dispatch_once(&once, ^{
    if (getenv("CHAT_STORE")) return (void)(folder = getenv("CHAT_STORE"));
    NSString *f = [NSTemporaryDirectory() stringByAppendingFormat:@"chat-test-%d", getpid()];
    [NSFileManager.defaultManager createDirectoryAtPath:f withIntermediateDirectories:YES attributes:nil error:NULL];
    folder = strdup(f.UTF8String);
  });
  return folder;
}
const char *host_device_name(void) { return "Test iPhone"; }
void host_hold_awake(void) { did("hold awake"); }
void host_let_sleep(void) { did("let sleep"); }
double host_time_left(void) { return host_left; }
