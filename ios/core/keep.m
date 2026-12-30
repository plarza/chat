// What is kept on this phone, in NSUserDefaults under the names and as the types the SwiftUI app used, so that nothing has to be set again:
//
//   swipeToReply, doubleTapToReact, swipeBackAnywhere, haptics, showDeleted, showUpdates, linkPreviews, linkPreviewsEncrypted   bool; on, but for the last
//   replyDirection                            text   "left" or "right"
//   mode, layout                              text   "system" "light" "dark"; "bubbles" "rows"
//   theme.light, theme.dark                   text   a theme's id, "default"
//   theme.accent, bubble.mine, bubble.theirs  text   "theme", "p:red" or "#rrggbb"
//   place                                     text   the space that is open; none: every chat
//   drafts                                    {"!room" or "!room|$root": text}
//   login.server                              text   "matrix.aza.network"
//   emoji.usage, emoji.recent                 {emoji: count}, [emoji]
//
// On a Mac, where only tests run, it is kept in memory and nowhere else.
#define Rect AzRect                                          // Apple has a Rect of its own
#include "chat.h"
#undef Rect
#import <Foundation/Foundation.h>
#include <TargetConditionals.h>
#include <os/lock.h>

static os_unfair_lock lock = OS_UNFAIR_LOCK_INIT;
static NSMutableDictionary *said;                             // texts that were given out: NSValue of a char *, so that a pointer stays good until its name is set again

#if TARGET_OS_IPHONE || defined(TEST_KEEP)
#ifdef TEST_KEEP
static NSUserDefaults *testing;
static id kept(void) { return testing; }
#else
static id kept(void) { return NSUserDefaults.standardUserDefaults; }
#endif
#else
static id kept(void) {
  static NSMutableDictionary *all;
  static dispatch_once_t once;
  dispatch_once(&once, ^{ all = [NSMutableDictionary dictionary]; });
  return all;
}
#endif

static id get(const char *name) {
#if !TARGET_OS_IPHONE
  @synchronized(kept()) { return [kept() objectForKey:@(name)]; }
#else
  return [kept() objectForKey:@(name)];
#endif
}
static void set(const char *name, id value) {
#if !TARGET_OS_IPHONE
  @synchronized(kept())
#endif
  {
    if (value) [kept() setObject:value forKey:@(name)];
    else [kept() removeObjectForKey:@(name)];
  }
}

bool keep_bool(const char *name, bool otherwise) {
  @autoreleasepool {
    id v = get(name);
    return [v respondsToSelector:@selector(boolValue)] ? [v boolValue] : otherwise;
  }
}
void keep_set_bool(const char *name, bool on) {
  @autoreleasepool { set(name, @(on)); }
}

// With `lock`.
static void unsay(NSString *name) {
  free([said[name] pointerValue]);
  [said removeObjectForKey:name];
}

const char *keep_text(const char *name) {
  @autoreleasepool {
    NSString *n = @(name);
    os_unfair_lock_lock(&lock);
    NSValue *was = said[n];
    const char *text = was.pointerValue;
    if (!was) {
      id v = get(name);
      text = [v isKindOfClass:NSString.class] ? strdup([v UTF8String]) : NULL;
      said = said ?: [NSMutableDictionary dictionary];
      said[n] = [NSValue valueWithPointer:text];
    }
    os_unfair_lock_unlock(&lock);
    return text;
  }
}
void keep_set_text(const char *name, const char *text) {
  @autoreleasepool {
    NSString *t = text ? [NSString stringWithUTF8String:text] : nil;   // before the old one goes: it may be the very same
    os_unfair_lock_lock(&lock);
    unsay(@(name));
    set(name, t);
    os_unfair_lock_unlock(&lock);
  }
}

const AzaJson *keep_json(AzaArena *arena, const char *name) {
  @autoreleasepool {
    id v = get(name);
    if (![v isKindOfClass:NSDictionary.class] && ![v isKindOfClass:NSArray.class]) return NULL;
    if (![NSJSONSerialization isValidJSONObject:v]) return NULL;
    NSData *d = [NSJSONSerialization dataWithJSONObject:v options:NSJSONWritingWithoutEscapingSlashes error:NULL];
    return d ? aza_json_read(arena, aza_put_str(arena, aza_bytes(d.bytes, d.length)), NULL) : NULL;
  }
}
void keep_set_json(const char *name, const char *json) {
  @autoreleasepool {
    id v = json ? [NSJSONSerialization JSONObjectWithData:[NSData dataWithBytes:json length:strlen(json)] options:0 error:NULL] : nil;
    // Not JSON, or with a null in it, which NSUserDefaults ends the app over: what was there is better than nothing.
    if (json && ![NSPropertyListSerialization propertyList:v isValidForFormat:NSPropertyListBinaryFormat_v1_0]) return;
    set(name, v);
  }
}

// ---- how the app behaves

Prefs prefs = {.swipe_to_reply = true, .reply_rightwards = true, .double_tap = true, .swipe_back = true, .haptics = true, .deleted = true, .updates = true, .previews = true};

static const struct { const char *name; size_t at; } switches[] = {
  {"swipeToReply", offsetof(Prefs, swipe_to_reply)}, {"doubleTapToReact", offsetof(Prefs, double_tap)}, {"swipeBackAnywhere", offsetof(Prefs, swipe_back)},
  {"haptics", offsetof(Prefs, haptics)}, {"showDeleted", offsetof(Prefs, deleted)}, {"showUpdates", offsetof(Prefs, updates)},
  {"linkPreviews", offsetof(Prefs, previews)}, {"linkPreviewsEncrypted", offsetof(Prefs, previews_encrypted)},
};
static Prefs saved = {.swipe_to_reply = true, .double_tap = true, .swipe_back = true, .haptics = true, .deleted = true, .updates = true, .previews = true};
static bool *in(Prefs *p, size_t i) { return (bool *)((char *)p + switches[i].at); }

void prefs_load(void) {
  for (size_t i = 0; i < sizeof switches / sizeof *switches; i++) *in(&prefs, i) = keep_bool(switches[i].name, *in(&prefs, i));
  const char *way = keep_text("replyDirection");
  prefs.reply_rightwards = !way || !strcmp(way, "right");
  saved = prefs;
}

void prefs_save(void) {
  for (size_t i = 0; i < sizeof switches / sizeof *switches; i++) {
    if (*in(&prefs, i) != *in(&saved, i)) keep_set_bool(switches[i].name, *in(&prefs, i));
  }
  if (prefs.reply_rightwards != saved.reply_rightwards) keep_set_text("replyDirection", prefs.reply_rightwards ? "right" : "left");
  saved = prefs;
}

#ifdef TEST_KEEP
// clang -std=gnu23 -fobjc-arc -fsanitize=address,undefined -DTEST_KEEP -Icore -I../sdk/include -I../.deps/protocol/c/base -I../.deps/ui/engine/src core/keep.m ../.deps/protocol/c/base/{base,json}.c -framework Foundation
#include <assert.h>
int main(void) {
  @autoreleasepool {
    NSString *name = [NSString stringWithFormat:@"network.aza.chat.keep-test.%d", getpid()];
    testing = [[NSUserDefaults alloc] initWithSuiteName:name];
    // As the SwiftUI app left them.
    [testing setObject:@NO forKey:@"swipeToReply"];
    [testing setObject:@"right" forKey:@"replyDirection"];
    [testing setObject:@YES forKey:@"linkPreviewsEncrypted"];
    [testing setObject:@{@"!a:b|$c": @"half “written” \\ / 👍🏽\nthing"} forKey:@"drafts"];
    [testing setObject:@{@"👍": @12} forKey:@"emoji.usage"];
    [testing setObject:@[@"👍", @"❤️"] forKey:@"emoji.recent"];
    prefs_load();
    assert(!prefs.swipe_to_reply && prefs.reply_rightwards && prefs.previews_encrypted && prefs.haptics && prefs.double_tap && prefs.previews);
    // Only what is changed is written: the rest goes on following what is usual.
    prefs.haptics = false, prefs.reply_rightwards = false;
    prefs_save();
    assert([[testing objectForKey:@"haptics"] isEqual:@NO] && [[testing objectForKey:@"replyDirection"] isEqual:@"left"] && ![testing objectForKey:@"showDeleted"]);

    AzaArena arena = {};
    const AzaJson *drafts = keep_json(&arena, "drafts");
    assert(drafts && aza_same(aza_json_str(aza_json_get(drafts, "!a:b|$c")), AZA_STR("half “written” \\ / 👍🏽\nthing")));
    assert(aza_json_int(aza_json_get(keep_json(&arena, "emoji.usage"), "👍"), 0) == 12);
    assert(aza_same(aza_json_str(aza_json_at(keep_json(&arena, "emoji.recent"), 1)), AZA_STR("❤️")));
    assert(!keep_json(&arena, "replyDirection") && !keep_json(&arena, "nothing"));
    aza_arena_free(&arena);

    // What the SwiftUI app would read back, by its own casts.
    keep_set_json("emoji.usage", "{\"👍\":13,\"❤️\":1}");
    NSDictionary *usage = [testing dictionaryForKey:@"emoji.usage"];
    assert(usage.count == 2 && [usage[@"👍"] integerValue] == 13);
    keep_set_json("emoji.recent", "[\"a\"]");
    assert([[testing stringArrayForKey:@"emoji.recent"] isEqual:@[@"a"]]);
    keep_set_json("emoji.recent", "[broken");
    assert([[testing stringArrayForKey:@"emoji.recent"] isEqual:@[@"a"]]);
    keep_set_json("drafts", "{\"a\":null}");
    assert([[testing dictionaryForKey:@"drafts"] count] == 1 && [testing dictionaryForKey:@"drafts"][@"!a:b|$c"]);
    keep_set_json("drafts", NULL);
    assert(![testing objectForKey:@"drafts"]);

    assert(!keep_text("place"));
    keep_set_text("place", "!space");
    const char *place = keep_text("place");
    assert(!strcmp(place, "!space") && keep_text("place") == place);
    keep_set_text("place", place);                            // itself
    assert(!strcmp(keep_text("place"), "!space"));
    keep_set_text("place", NULL);
    assert(!keep_text("place") && ![testing objectForKey:@"place"]);
    assert(keep_bool("nothing", true) && !keep_bool("nothing", false));
    keep_set_bool("nothing", false);
    assert(!keep_bool("nothing", true));
    [testing removePersistentDomainForName:name];
    [testing synchronize];
    unlink([NSHomeDirectory() stringByAppendingFormat:@"/Library/Preferences/%@.plist", name].UTF8String);
    puts("keep: good");
  }
}
#endif
