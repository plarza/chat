#import "inbox.h"

@implementation Shared
@end

NSURL *inbox_root;
static NSURL *root(void) {
  return inbox_root ?: [[NSFileManager.defaultManager containerURLForSecurityApplicationGroupIdentifier:@"group.network.aza.chat"] URLByAppendingPathComponent:@"Library/Caches/Shared" isDirectory:YES];
}

NSURL *inbox_folder(void) {
  NSURL *f = [root() URLByAppendingPathComponent:NSUUID.UUID.UUIDString isDirectory:YES];
  return f && [NSFileManager.defaultManager createDirectoryAtURL:f withIntermediateDirectories:YES attributes:nil error:NULL] ? f : nil;
}

bool inbox_finish(Shared *s) {
  NSMutableDictionary *all = [@{@"text": s.text ?: @"", @"files": s.files ?: @[], @"date": @(s.date.timeIntervalSinceReferenceDate)} mutableCopy];
  all[@"room"] = s.room;
  NSData *json = [NSJSONSerialization dataWithJSONObject:all options:0 error:NULL];
  return [json writeToURL:[s.folder URLByAppendingPathComponent:@"share.json"] options:NSDataWritingAtomic error:NULL];
}

static Shared *read_it(NSURL *folder) {
  NSData *json = [NSData dataWithContentsOfURL:[folder URLByAppendingPathComponent:@"share.json"]];
  NSDictionary *all = json ? [NSJSONSerialization JSONObjectWithData:json options:0 error:NULL] : nil;
  if (![all isKindOfClass:NSDictionary.class] || ![all[@"text"] isKindOfClass:NSString.class] || ![all[@"files"] isKindOfClass:NSArray.class] || ![all[@"date"] isKindOfClass:NSNumber.class]) return nil;
  for (id name in all[@"files"]) if (![name isKindOfClass:NSString.class] || [name containsString:@"/"]) return nil;
  Shared *s = [Shared new];
  s.room = [all[@"room"] isKindOfClass:NSString.class] ? all[@"room"] : nil;
  s.text = all[@"text"];
  s.files = all[@"files"];
  s.date = [NSDate dateWithTimeIntervalSinceReferenceDate:[all[@"date"] doubleValue]];
  s.folder = folder;
  return s;
}

NSArray<Shared *> *inbox_waiting(void) {
  NSFileManager *m = NSFileManager.defaultManager;
  NSMutableArray<Shared *> *out = [NSMutableArray array];
  NSURL *at = root();
  for (NSURL *folder in at ? [m contentsOfDirectoryAtURL:at includingPropertiesForKeys:@[NSURLCreationDateKey] options:0 error:NULL] : @[]) {
    NSDate *made = nil;
    [folder getResourceValue:&made forKey:NSURLCreationDateKey error:NULL];
    if (!made || -made.timeIntervalSinceNow > 3600) {
      [m removeItemAtURL:folder error:NULL];
      continue;
    }
    Shared *s = read_it(folder);
    if (s) [out addObject:s];
  }
  [out sortUsingComparator:^(Shared *a, Shared *b) { return [a.date compare:b.date]; }];
  return out;
}

static NSMutableSet<NSString *> *given;
NSArray<Shared *> *inbox_new(void) {
  NSMutableArray<Shared *> *out = [NSMutableArray array];
  @synchronized(Shared.class) {
    given = given ?: [NSMutableSet set];
    for (Shared *s in inbox_waiting()) {
      if ([given containsObject:s.folder.lastPathComponent]) continue;
      [given addObject:s.folder.lastPathComponent];
      [out addObject:s];
    }
  }
  return out;
}
void inbox_back(Shared *s) {
  @synchronized(Shared.class) { [given removeObject:s.folder.lastPathComponent]; }
}
void inbox_done(Shared *s) { [NSFileManager.defaultManager removeItemAtURL:s.folder error:NULL]; }

NSString *inbox_name(NSString *kept) {
  NSRange dash = [kept rangeOfString:@"-"];
  return dash.length ? [kept substringFromIndex:NSMaxRange(dash)] : @"";
}

void inbox_discard(void) {
  NSURL *at = root();
  if (at) [NSFileManager.defaultManager removeItemAtURL:at error:NULL];
}
