// What chat-real can beside main.m's commands: it lives on between them, as a phone in a hand does, and says what is on its screen and what it knows.
#include <execinfo.h>
#include <poll.h>
#include <signal.h>
#include "voice.h"
static void does(NSString *line), begin(void);
static const char *real_commands =
    "until S WORDS (they are on the screen) | gone S WORDS | words | home | draft ROOM | you | trust | key | chats | talk ROOM [ROOT] (what is in it) | engine METHOD JSON | front on|off | scans HEX | signs page|no|ADDRESS (what the sign-in page comes back with) | voice | hostdid | watch S WORDS (where they stand, frame by frame) | left S (that the background has) | floods ROOM FROM TO WORDS | opens ROOM S (as it is opened, frame by frame) | thrown N (how much of the chat is there while it is)\n"
    "Each answer ends with a line that is only a dot; what went wrong begins with “!”.";

static void __unused fell(int why) {                                   // real.ts says where
  void *at_[48];
  signal(why, SIG_DFL);
  backtrace_symbols_fd(at_, backtrace(at_, 48), 2);
  raise(why);
}
#if !__has_feature(address_sanitizer)
__attribute__((constructor)) static void falls(void) { for (int i = 0; i < 5; i++) signal((const int[]){SIGTRAP, SIGSEGV, SIGBUS, SIGABRT, SIGILL}[i], fell); }
#endif

// ---- what can be read on the screen now: what is written, and what everything there is called
static NSMutableArray<NSString *> *written;
static NSMutableArray<NSValue *> *written_at;
static void was_written(const char *s, AzRect r, TextStyle t) {
  NSRect at = NSMakeRect(r.x, r.y, r.w, r.h);
  if (!s) {                                                   // covered from here on
    for (NSUInteger i = written.count; i--;)
      if (NSContainsRect(at, written_at[i].rectValue)) [written removeObjectAtIndex:i], [written_at removeObjectAtIndex:i];
    return;
  }
  if (r.w <= 0 || r.h <= 0 || t.color.a < .1f) return;
  NSString *w = [NSString stringWithUTF8String:s];
  if (w.length) [written addObject:w], [written_at addObject:[NSValue valueWithRect:at]];
}
static void reads(void) {
  written = [NSMutableArray new], written_at = [NSMutableArray new];
  az_text_seen = was_written;
  frame(1 / 120.f, false, nil, NULL, NULL);
  az_text_seen = NULL;
  int n;
  az_lock();
  const AzHot *all = az_hots(&n);
  for (int i = az_hots_above(); i < n; i++) {
    NSString *l = all[i].label ? [NSString stringWithUTF8String:all[i].label] : nil;
    if (l.length) [written addObject:l], [written_at addObject:[NSValue valueWithRect:NSMakeRect(all[i].r.x, all[i].r.y, all[i].r.w, all[i].r.h)]];
  }
  az_unlock();
}
static NSInteger reads_of(NSString *what) {
  reads();
  NSString *all = [written componentsJoinedByString:@" "];    // a paragraph is written line by line
  NSUInteger n = [all rangeOfString:what].location, i = 0;
  if (n != NSNotFound) for (NSUInteger to = 0; i < written.count && (to += written[i].length + 1) <= n;) i++;
  return n == NSNotFound ? NSNotFound : (NSInteger)i;
}

// ---- what the core knows, as JSON
static NSString *json(id of) { return [[NSString alloc] initWithData:[NSJSONSerialization dataWithJSONObject:of options:NSJSONWritingSortedKeys error:NULL] encoding:NSUTF8StringEncoding]; }
static id text(const char *s) { return s ? ([NSString stringWithUTF8String:s] ?: @"(not UTF-8)") : NSNull.null; }
static id message(const Message *m) {
  static const char *const kinds[] = {"text", "quiet", "emote", "image", "video", "audio", "voice", "file", "sticker", "location", "poll", "deleted", "locked", "event", "call", "unknown"};
  NSMutableArray *reactions = [NSMutableArray new], *readers = [NSMutableArray new], *mentions = [NSMutableArray new];
  for (int i = 0; i < m->reaction_count; i++) [reactions addObject:@{@"key": text(m->reactions[i].key), @"count": @(m->reactions[i].count), @"mine": @(m->reactions[i].mine)}];
  for (int i = 0; i < m->reader_count; i++) [readers addObject:text(m->readers[i].who)];
  for (int i = 0; i < m->mention_count; i++) [mentions addObject:text(m->mentions[i])];
  return @{@"event": text(m->event), @"who": text(m->who), @"at": @(m->at), @"said": @(kinds[m->said]), @"text": text(m->text), @"file": text(m->file), @"bytes": @(m->bytes), @"lasts": @(m->lasts), @"media": text(m->media.source),
           @"mine": @(m->mine), @"edited": @(m->edited), @"sending": @(m->sending), @"failed": @(m->failed), @"reply": m->reply ? text(m->reply->text) : NSNull.null, @"thread": @(m->thread_count), @"reactions": reactions,
           @"readers": readers, @"mentions": mentions};
}
static void tells_talk(NSString *room_, NSString *root) {
  az_lock();
  Talk *t = talk_open(room_.UTF8String, root ? TALK_THREAD : TALK_ROOM, root.UTF8String);
  az_unlock();
  for (int i = 0; i < 1200; i++) {
    az_lock();
    bool ready = talk_ready(t);
    az_unlock();
    if (ready) break;
    run(1 / 120.);
  }
  az_lock();
  int n = 0;
  const Item *const *all = talk_items(t, &n);
  NSMutableArray *said = [NSMutableArray new];
  for (int i = 0; i < n; i++)
    if (all[i]->kind == ITEM_MESSAGE) [said addObject:message(&all[i]->m)];
  printf("%s\n", json(@{@"ready": @(talk_ready(t)), @"whole": @(talk_whole(t)), @"pages": @(talk_pages(t)), @"items": said}).UTF8String);
  talk_close(t);
  az_unlock();
}
static void tells_you(void) {
  static const char *const are[] = {"booting", "signed out", "signing in", "opening", "ready", "failed"}, *const how[] = {"unknown", "on", "off", "incomplete"};
  az_lock();
  const You *y = you();
  NSString *s = json(@{@"are": @(are[y->are]), @"why": text(y->why), @"id": text(y->id), @"device": text(y->device), @"name": text(y->name), @"face": text(y->face), @"syncing": @(y->syncing), @"offline": @(y->offline), @"verified": @(y->verified),
                       @"others": @(y->other_devices), @"recovery": @(how[y->recovery]), @"again": text(y->again), @"ended": @(y->ended)});
  az_unlock();
  printf("%s\n", s.UTF8String);
}
static void tells_trust(void) {
  static const char *const steps[] = {"none", "asked", "asking", "ready", "waits", "emoji", "numbers", "scanned", "done", "cancelled", "late", "differs", "failed"};
  az_lock();
  const Trust *t = trust();
  NSMutableArray *emoji = [NSMutableArray new];
  for (int i = 0; t->step == TRUST_EMOJI && i < t->emoji_count; i++) [emoji addObject:text(t->emoji[i].symbol)];
  NSMutableString *qr = [NSMutableString new];
  for (int i = 0; i < t->qr_length; i++) [qr appendFormat:@"%02x", t->qr[i]];
  NSString *s = json(@{@"step": @(steps[t->step]), @"asker": text(t->asker), @"person": @(t->person), @"emoji": emoji, @"qr": qr, @"reset": @((int)reset_step())});
  az_unlock();
  printf("%s\n", s.UTF8String);
}
static void tells_chats(void) {
  az_lock();
  Section parts[4];
  NSMutableArray *all = [NSMutableArray new];
  for (int i = 0, n = rooms_sections(NULL, parts); i < n; i++)
    for (int k = 0; k < parts[i].count; k++) {
      const Chat *r = parts[i].rooms[k];
      [all addObject:@{@"id": text(r->id), @"name": text(r->name), @"dm": @(r->dm), @"encrypted": @(r->encrypted), @"invite": @(r->invite), @"unread": @(r->unread), @"mentions": @(r->mentions), @"members": @(r->members), @"latest": text(r->latest.text)}];
    }
  az_unlock();
  printf("%s\n", json(all).UTF8String);
}

// ---- the engine itself, for what others do
static void was_answered(void *of, const char *problem, const AzaJson *a) {
  AzaBuf b = {};
  AzaJsonOut o = {.buf = &b};
  if (a) aza_json_put(&o, a);
  char **to = of;
  asprintf(to, "%s%s", problem ? "!" : "", problem ? problem : a ? b.at : "null");
  aza_free(&b);
}
static void asks(const char *method, const char *with) {
  char **answer = calloc(1, sizeof *answer);                  // never freed: an answer may come after nobody waits for it
  az_lock(), ask(method, *with ? with : NULL, was_answered, answer), az_unlock();
  for (int i = 0; i < 120 * 60; i++) {
    az_lock();
    char *is = *answer;
    az_unlock();
    if (is) return (void)printf("%s\n", is);
    run(1 / 120.);
  }
  printf("!%s was never answered\n", method), wrong++;
}

// Many messages, one after the other without waiting for each, and then until all are gone.
static _Atomic int flood_left, flood_bad;
static void flood_done(void *of, const char *problem, const AzaJson *a) { flood_left--, flood_bad += problem != NULL; }
static void floods(const char *room_, int from, int to, const char *said) {
  flood_left = flood_bad = 0;
  for (int i = from; i < to; i++) {
    char text[512];
    snprintf(text, sizeof text, "%s %d", said, i);
    char *with = json_of("{s:s,s:s}", "roomId", room_, "body", text);
    flood_left++;
    az_lock(), ask("send", with, flood_done, NULL), az_unlock();
    free(with);
    if (i % 64 == 63) run(1 / 60.);
  }
  while (flood_left) run(.05);
  if (flood_bad) printf("!%d didn't go\n", (int)flood_bad), wrong++;
}
// The rows of the conversation on the screen now, by what they say, and the largest hole between them.
static NSDictionary<NSString *, NSNumber *> *rows_now(double *hole) {
  int count;
  NSMutableDictionary *at_ = [NSMutableDictionary new];
  NSMutableArray<NSValue *> *rows = [NSMutableArray new];
  az_lock();
  const AzHot *all = az_hots(&count);
  for (int j = az_hots_above(); j < count; j++)
    if (all[j].what >= IN_TALK && all[j].what < IN_WRITE) {
      [rows addObject:[NSValue valueWithRect:NSMakeRect(0, all[j].r.y, 10, all[j].r.h)]];
      if (all[j].what == HIT_ROW && all[j].label && all[j].r.y > 130) at_[@(all[j].label)] = @(NSMaxY(rows.lastObject.rectValue));   // its foot: its head may be cut by the bar
    }
  az_unlock();
  [rows sortUsingComparator:^(NSValue *a, NSValue *b) { return a.rectValue.origin.y < b.rectValue.origin.y ? NSOrderedAscending : NSOrderedDescending; }];
  double to = 110;                                            // from the head to the field
  *hole = 0;
  for (NSValue *v in rows) *hole = MAX(*hole, v.rectValue.origin.y - to), to = MAX(to, NSMaxY(v.rectValue));
  *hole = MAX(*hole, H - 100 - to);
  return at_;
}
// A chat opened: in which frame its messages are there, whether something is missing after that, and how often one of them moves from its place.
static void opens(const char *room_, double seconds) {
  int first = -1, holes = 0, jumps = 0, most = 0;
  NSDictionary<NSString *, NSNumber *> *was = @{};
  az_lock(), go_chat(room_, NULL), az_unlock();
  for (int i = 0; i < seconds * 120; i++) {
    double hole;
    frame(1 / 120.f, true, nil, NULL, NULL), PACE();
    NSDictionary<NSString *, NSNumber *> *is = rows_now(&hole);
    most = MAX(most, (int)is.count);
    if (first < 0 && is.count) first = i;
    if (first >= 0) holes += hole > 160;
    int moved = 0;
    for (NSString *k in is) moved += was[k] && fabs(was[k].doubleValue - is[k].doubleValue) > .5;
    jumps += moved > 0;
    was = is;
  }
  printf("{\"first\":%d,\"holes\":%d,\"jumps\":%d,\"rows\":%d}\n", first, holes, jumps, most);
}
// The chat on the screen thrown up and down as by a thumb: in how many frames there was a hole where messages should be, and how long the longest frame took.
static void thrown(int n) {
  int holes = 0, frames = 0;
  double worst = 0, widest = 0;
  for (int k = 0; k < n; k++) {
    bool up = k % 4 != 3;
    float y = up ? 250 : 700;
    touch(AZ_TOUCH, 200, y);
    for (int i = 0; i < 90; i++, frames++) {
      if (i > 0 && i < 9) touch(AZ_MOVE, 200, y + (up ? 50 : -50) * i);
      if (i == 9) touch(AZ_UP, 200, y + (up ? 50 : -50) * 9);
      double cpu;
      frame(1 / 120.f, i % 8 == 0, nil, &cpu, NULL), PACE();
      worst = MAX(worst, cpu);
      double hole;
      rows_now(&hole);
      widest = MAX(widest, hole), holes += hole > 160;        // a day between two messages is no hole
    }
  }
  printf("{\"frames\":%d,\"holes\":%d,\"widest\":%.0f,\"worst\":%.2f}\n", frames, holes, widest, worst);
}

static bool real_does(const char *c, NSArray<NSString *> *w, NSString *(^from)(NSUInteger)) {
  if (!strcmp(c, "until") || !strcmp(c, "gone")) {
    bool there = *c == 'u';
    double until = now + w[1].doubleValue;
    while ((reads_of(from(2)) != NSNotFound) != there) {
      if (now > until) return printf("!%s “%s” after %s s\n", there ? "nothing says" : "still there:", from(2).UTF8String, w[1].UTF8String), true;
      run(1 / 30.);
    }
  } else if (!strcmp(c, "words")) {
    reads();
    for (NSUInteger i = 0; i < written.count; i++) printf("%4.0f %4.0f  %s\n", written_at[i].rectValue.origin.x, written_at[i].rectValue.origin.y, [written[i] stringByReplacingOccurrencesOfString:@"\n" withString:@"⏎"].UTF8String);
  } else if (!strcmp(c, "you")) tells_you();
  else if (!strcmp(c, "trust")) tells_trust();
  else if (!strcmp(c, "draft")) {
    az_lock();
    Draft *d = draft(w[1].UTF8String, NULL);
    NSMutableArray *files = [NSMutableArray new];
    for (int i = 0; i < d->file_count; i++) [files addObject:text(d->files[i]->name)];
    printf("%s\n", json(@{@"text": text(draft_text(d)), @"files": files, @"reading": @(d->reading)}).UTF8String);
    az_unlock();
  }
  else if (!strcmp(c, "key")) { az_lock(); printf("%s\n", key_made()->key ?: ""); az_unlock(); }   // of a made-up account
  else if (!strcmp(c, "chats")) tells_chats();
  else if (!strcmp(c, "talk")) tells_talk(w[1], w.count > 2 ? w[2] : nil);
  else if (!strcmp(c, "engine")) asks(w[1].UTF8String, from(2).UTF8String);
  else if (!strcmp(c, "front")) az_lock(), you_front([w[1] isEqual:@"on"]), az_unlock(), run(.1);
  else if (!strcmp(c, "scans")) {
    NSMutableData *d = [NSMutableData new];
    for (NSUInteger i = 0; w.count > 1 && i + 1 < w[1].length; i += 2) { uint8_t b = (uint8_t)strtoul([w[1] substringWithRange:NSMakeRange(i, 2)].UTF8String, NULL, 16); [d appendBytes:&b length:1]; }
    host_scans_length = d.length, host_scans = d.length ? memcpy(malloc(d.length), d.bytes, d.length) : NULL;
  } else if (!strcmp(c, "signs")) {
    host_signs_there = [w[1] isEqual:@"page"];
    host_signs = [w[1] isEqual:@"no"] ? NULL : strdup(from(1).UTF8String);
  } else if (!strcmp(c, "voice")) {
    az_lock();
    VoiceNow v = voice_now();
    printf("%s\n", json(@{@"source": text(v.source), @"playing": @(v.playing), @"ready": @(v.ready), @"at": @(v.at), @"length": @(v.length), @"speed": @(v.speed)}).UTF8String);
    az_unlock();
  } else if (!strcmp(c, "hostdid")) printf("%s", host_did), host_forget_all();
  else if (!strcmp(c, "left")) host_left = w[1].doubleValue;
  else if (!strcmp(c, "floods")) floods(w[1].UTF8String, w[2].intValue, w[3].intValue, from(4).UTF8String);
  else if (!strcmp(c, "opens")) opens(w[1].UTF8String, w[2].doubleValue);
  else if (!strcmp(c, "thrown")) thrown(w[1].intValue);
  else if (!strcmp(c, "home")) {                              // back, until there is nowhere to go back to
    for (int i = 0; i < 32; i++) {
      az_lock();
      bool more = az_back();
      az_unlock(), rest(1);
      if (!more) break;
    }
  }
  else if (!strcmp(c, "watch")) {                             // how often it jumped, and in how many frames it wasn't there
    int away = 0, moved = 0, frames = 0;
    double was = NAN, until = now + w[1].doubleValue;
    for (; now < until; frames++) {
      NSInteger i = reads_of(from(2));
      double y = i == NSNotFound ? NAN : written_at[(NSUInteger)i].rectValue.origin.y;
      if (isnan(y)) away++;
      else if (!isnan(was) && fabs(y - was) > .5) moved++;
      if (!isnan(y)) was = y;
      PACE();
    }
    printf("{\"frames\":%d,\"away\":%d,\"moved\":%d,\"y\":%.1f}\n", frames, away, moved, isnan(was) ? -1 : was);
  } else return false;
  return true;
}

// Told line by line, and alive in between: what others do goes on being shown.
static void serves(void) {
  begin();
  printf(".\n"), fflush(stdout);
  NSMutableData *in = [NSMutableData new];
  for (;;) {
    struct pollfd p = {.fd = 0, .events = POLLIN};
    if (poll(&p, 1, 0) > 0) {
      char some[65536];
      ssize_t n = read(0, some, sizeof some);
      if (n <= 0) break;                                      // whoever told it is gone
      [in appendBytes:some length:(NSUInteger)n];
    }
    const char *end = memchr(in.bytes, '\n', in.length);
    if (!end) {
      run(1 / 120.);
      continue;
    }
    @autoreleasepool {
      NSUInteger n = (NSUInteger)(end - (const char *)in.bytes);
      NSString *line = [[NSString alloc] initWithBytes:in.bytes length:n encoding:NSUTF8StringEncoding];
      [in replaceBytesInRange:NSMakeRange(0, n + 1) withBytes:NULL length:0];
      if ([line isEqual:@"quit"]) break;
      if (line.length) does(line);
      printf(".\n"), fflush(stdout);
    }
  }
}
