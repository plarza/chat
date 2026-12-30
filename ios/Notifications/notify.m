// Fills in a notification before it shows. The push names a chat and an event and nothing more (push/src/main.rs), so this opens the app's store with the engine, fetches
// the message and decrypts it. Until then, or if it can't, the push's own "New message" shows.
//
// iOS gives it 24 MB and 30 seconds. One message at a time, for each opens the account; and the store is closed before iOS hears the answer, as it puts the extension to
// sleep then, and kills it if it still holds a file of the app group's.
#include "chat_engine.h"
#include "host.h"
#include "words.h"
#import <Intents/Intents.h>
#import <UserNotifications/UserNotifications.h>
#import <mach/mach.h>
#import <os/log.h>

#ifndef LEAVE_S
#define LEAVE_S 16                                            // of iOS's thirty seconds. The rest is for closing the store
#endif
enum { FACE = 128, FACE_MS = 2048 };                          // a sender's picture: pixels a side, and how long is waited for one that isn't on the phone

@interface NotificationService : UNNotificationServiceExtension
@end

// One notification, from the push to what is shown. Everything in it is touched on `line` alone.
@interface Filling : NSObject
@property(nonatomic, copy) void (^show)(UNNotificationContent *);
@property(nonatomic, strong) UNMutableNotificationContent *content;
@property(nonatomic, copy) NSString *room, *event, *who, *whoID, *group, *text;
@property(nonatomic, strong) NSData *face;
@property(nonatomic) ChatEngine *engine;
@property(nonatomic) uint64_t began;
@property(nonatomic) bool filled, faced, shown, late, leaves;   // late: nothing is asked for any more; leaves: its store is being closed
@end
@implementation Filling
@end

static dispatch_queue_t line(void) {
  static dispatch_queue_t q;
  static dispatch_once_t once;
  dispatch_once(&once, ^{ q = dispatch_queue_create("filling", dispatch_queue_attr_make_with_qos_class(NULL, QOS_CLASS_USER_INITIATED, 0)); });
  return q;
}
static NSMutableArray<Filling *> *waiting;
static Filling *now;                                          // the one of them that is being filled
static void next(void);

static double most_memory(void) {                             // MB, at the worst
  task_vm_info_data_t i;
  mach_msg_type_number_t n = TASK_VM_INFO_COUNT;
  return task_info(mach_task_self(), TASK_VM_INFO, (task_info_t)&i, &n) ? 0 : i.ledger_phys_footprint_peak / 1048576.;
}

static NSString *string(AzaStr s) { return s.at ? [[NSString alloc] initWithBytes:s.at length:s.length encoding:NSUTF8StringEncoding] : nil; }

// As from a person, which iOS shows with their picture and lets through where they are let through. Who said it stands above, the group below that, and then the message
// alone: said here too, for what iOS gives back has only the group's name.
static UNNotificationContent *from_person(Filling *f) {
  if (!f.who.length || !f.whoID) return f.content;
  INImage *face = f.face ? [INImage imageWithImageData:f.face] : nil;
  INPerson *them = [[INPerson alloc] initWithPersonHandle:[[INPersonHandle alloc] initWithValue:f.whoID type:INPersonHandleTypeUnknown] nameComponents:nil displayName:f.who image:face contactIdentifier:nil customIdentifier:f.whoID];
  INSendMessageIntent *i = [[INSendMessageIntent alloc] initWithRecipients:nil outgoingMessageType:INOutgoingMessageTypeOutgoingMessageText content:nil
                                                        speakableGroupName:f.group ? [[INSpeakableString alloc] initWithSpokenPhrase:f.group] : nil
                                                    conversationIdentifier:f.room serviceName:nil sender:them attachments:nil];
  if (f.group && face) [i setImage:face forParameterNamed:@"speakableGroupName"];
  INInteraction *one = [[INInteraction alloc] initWithIntent:i response:nil];
  one.direction = INInteractionDirectionIncoming;
  one.groupIdentifier = f.room;                               // so that it goes with the chat (host/system.m, host_forget)
  [one donateInteractionWithCompletion:nil];
  UNMutableNotificationContent *plain = [f.content mutableCopy];
  plain.title = f.who;
  plain.subtitle = f.group ?: @"";
  plain.body = f.text;
  UNNotificationContent *made = [plain contentByUpdatingWithProvider:i error:NULL];
  return made ?: f.content;
}

static void show(Filling *f) {                                // once: what is there now is what is said
  if (f.shown) return;
  f.shown = true;
  f.show(f.filled ? from_person(f) : f.content);
  os_log(OS_LOG_DEFAULT, "a notification was %{public}s after %llu ms, with %.1f MB at most", f.filled ? "filled in" : "left as it came", (clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - f.began) / 1000000, most_memory());
  [waiting removeObject:f];
}
static void through(Filling *f) {                             // its store is closed, or never was open: only then may the next one open it
  show(f);
  if (now == f) now = nil;
  next();
}

static void closed(void *of, const ChatProblem *problem, ChatBytes *answer) {
  Filling *f = CFBridgingRelease(of);
  chat_bytes_drop(answer);
  dispatch_async(line(), ^{ through(f); });
}
static void leave(Filling *f) {                               // the files first, then the answer
  if (f.leaves) return;
  f.leaves = true;
  f.faced = true;
  ChatEngine *e = f.engine;
  f.engine = NULL;
  if (e) chat_close(e, closed, (void *)CFBridgingRetain(f));
  else through(f);
}

static void faced(void *of, const ChatProblem *problem, ChatBytes *bytes, const char *kind) {
  Filling *f = CFBridgingRelease(of);
  NSData *d = !problem && bytes ? [NSData dataWithBytes:chat_bytes_at(bytes) length:chat_bytes_length(bytes)] : nil;
  chat_bytes_drop(bytes);
  dispatch_async(line(), ^{
    if (f.faced) return;
    f.faced = true;
    f.face = d;
    leave(f);
  });
}

static void told(void *of, const ChatProblem *problem, ChatBytes *answer) {
  Filling *f = CFBridgingRelease(of);
  dispatch_async(line(), ^{
    AzaArena arena = {};
    const AzaJson *n = !problem && answer ? aza_json_read(&arena, aza_bytes(chat_bytes_at(answer), chat_bytes_length(answer)), NULL) : NULL;
    NSString *face = nil;
    if (aza_json_is(n, AZA_OBJECT)) {
      Words w = words_of(&arena, n);
      f.content.title = string(w.title);
      f.content.body = string(w.body);
      f.content.threadIdentifier = f.room;                    // together with the others of that chat
      if (w.known) f.content.categoryIdentifier = @"message"; // reply, react, mark as read: host/push.m
      f.who = string(w.who), f.whoID = string(w.id), f.group = string(w.group), f.text = string(w.text);
      f.filled = true;
      face = string(w.face);
    }
    aza_arena_free(&arena);
    chat_bytes_drop(answer);
    if (!face || f.late) return leave(f);
    ChatBytes *here = chat_preview(f.engine, face.UTF8String);   // most who write have one on the phone
    if (here) {
      f.face = [NSData dataWithBytes:chat_bytes_at(here) length:chat_bytes_length(here)];
      chat_bytes_drop(here);
      return leave(f);
    }
    ChatTicket t = chat_media(f.engine, face.UTF8String, FACE, false, false, faced, (void *)CFBridgingRetain(f));
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, FACE_MS * NSEC_PER_MSEC), line(), ^{
      if (f.faced) return;
      f.faced = true;
      chat_cancel(t);
      leave(f);
    });
  });
}

static void opened(void *of, const ChatProblem *problem, ChatEngine *engine) {
  Filling *f = CFBridgingRelease(of);
  dispatch_async(line(), ^{
    f.engine = engine;
    if (!engine || f.late) return leave(f);                   // too late: only closed again
    NSData *json = [NSJSONSerialization dataWithJSONObject:@{@"roomId": f.room, @"eventId": f.event} options:NSJSONWritingWithoutEscapingSlashes error:NULL];
    chat_call(engine, "notification", [[NSString alloc] initWithData:json encoding:NSUTF8StringEncoding].UTF8String, told, (void *)CFBridgingRetain(f));
  });
}

static bool begin(Filling *f) {                               // the account the app is signed in to
  char *json;
  if (keychain_get("account", &json) != KEYCHAIN_OK) return false;
  AzaArena arena = {};
  AzaBuf key = {}, folder = {};
  const AzaJson *all = aza_json_read(&arena, aza_str(json), NULL);
  AzaStr where = aza_json_str(aza_json_get(all, "folder"));
  bool ok = where.length && aza_from_base64(&key, aza_json_str(aza_json_get(all, "key")), AZA_BASE64) && key.length == 32;
  if (ok) {
    static dispatch_once_t once;
    dispatch_once(&once, ^{ chat_start(); });
    aza_add_format(&folder, "%s/%.*s", host_folder(), AZA_ARG(where));
    chat_open(folder.at, (const uint8_t *)key.at, false, opened, (void *)CFBridgingRetain(f));
  }
  if (key.at) aza_wipe(key.at, key.length);
  aza_wipe(json, strlen(json));
  free(json);
  aza_free(&key), aza_free(&folder);
  aza_arena_free(&arena);
  return ok;
}

static void next(void) {
  if (now || !waiting.count) return;
  now = waiting[0];
  if (!begin(now)) leave(now);
}

// Time to go: whatever is asked is left alone, and what is known by then is what is said. One whose turn never came says what the push said.
static void hurry(Filling *f) {
  if (f.shown || f.late) return;
  f.late = true;
  if (now != f) show(f);
  else if (f.engine) leave(f);                                // or it is being opened, or closed: then it goes on from there by itself
}

@implementation NotificationService {
  Filling *_filling;
}
- (void)didReceiveNotificationRequest:(UNNotificationRequest *)r withContentHandler:(void (^)(UNNotificationContent *))show_it {
  Filling *f = _filling = [Filling new];
  f.show = show_it;
  f.began = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
  f.content = [r.content mutableCopy] ?: [UNMutableNotificationContent new];
  f.room = r.content.userInfo[@"room_id"];
  f.event = r.content.userInfo[@"event_id"];
  if (![f.room isKindOfClass:NSString.class] || ![f.event isKindOfClass:NSString.class]) return show_it(f.content);
  dispatch_async(line(), ^{
    waiting = waiting ?: [NSMutableArray array];
    [waiting addObject:f];
    next();
  });
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, LEAVE_S * NSEC_PER_SEC), line(), ^{ hurry(f); });
}
// Out of time altogether: the closing took longer than all that was left for it. What is there now shows.
- (void)serviceExtensionTimeWillExpire {
  Filling *f = _filling;
  dispatch_sync(line(), ^{
    hurry(f);
    show(f);
  });
}
@end
