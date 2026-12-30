// The share sheet's folder (host/inbox.m) both ways with the SwiftUI app's own Codable, and a QR code of bytes through what iOS gives a scanner (host/qr_read.c).
//   tests/host.sh
#ifdef TEST_INBOX
#import "inbox.h"
#include "qr_read.h"
#import <CoreImage/CoreImage.h>
#include <assert.h>

static NSURL *put(NSString *json) {
  NSURL *f = inbox_folder();
  [json writeToURL:[f URLByAppendingPathComponent:@"share.json"] atomically:YES encoding:NSUTF8StringEncoding error:NULL];
  return f;
}
int main(int argc, char **argv) {
  @autoreleasepool {
    NSFileManager *m = NSFileManager.defaultManager;
    if (argc == 3 && !strcmp(argv[1], "write")) {             // for the Swift side to read
      inbox_root = [NSURL fileURLWithPath:@(argv[2]) isDirectory:YES];
      Shared *s = [Shared new];
      s.room = @"!a/b:example.org", s.text = @"two\nlines “and” 👍🏽", s.files = @[@"1-a b.jpg", @"2-ü.pdf"], s.date = [NSDate dateWithTimeIntervalSinceReferenceDate:800000000.25], s.folder = inbox_folder();
      return !inbox_finish(s);
    }
    if (argc == 3) {                                          // what the Swift side wrote
      inbox_root = [NSURL fileURLWithPath:@(argv[2]) isDirectory:YES];
      NSArray<Shared *> *all = inbox_waiting();
      assert(all.count == 2);
      assert(!all[0].room && [all[0].text isEqual:@"first"] && !all[0].files.count);
      assert([all[1].room isEqual:@"!a/b:example.org"] && [all[1].text isEqual:@"two\nlines “and” 👍🏽"] && [all[1].files isEqual:(@[@"1-a b.jpg", @"2-ü.pdf"])] && all[1].date.timeIntervalSinceReferenceDate == 800000000.25);
      puts("inbox: reads Swift's");
      return 0;
    }
    inbox_root = [NSURL fileURLWithPath:[NSTemporaryDirectory() stringByAppendingPathComponent:NSUUID.UUID.UUIDString] isDirectory:YES];
    assert(!inbox_waiting().count);
    NSURL *late = put(@"{\"text\":\"late\",\"files\":[],\"date\":2}"), *early = put(@"{\"text\":\"early\",\"files\":[],\"date\":1}");
    inbox_folder();                                           // not finished
    put(@"{\"text\":\"broken");
    put(@"[]");
    put(@"{\"text\":\"x\",\"files\":[\"../../out\"],\"date\":3}");   // out of its folder
    put(@"{\"text\":\"x\",\"files\":[1],\"date\":3}");
    NSURL *old = put(@"{\"text\":\"old\",\"files\":[],\"date\":0}");
    [m setAttributes:@{NSFileCreationDate: [NSDate dateWithTimeIntervalSinceNow:-3700]} ofItemAtPath:old.path error:NULL];
    NSArray<Shared *> *all = inbox_waiting();
    assert(all.count == 2 && [all[0].text isEqual:@"early"] && [all[1].text isEqual:@"late"]);
    assert([all[0].folder.lastPathComponent isEqual:early.lastPathComponent] && [all[1].folder.lastPathComponent isEqual:late.lastPathComponent]);
    assert(![m fileExistsAtPath:old.path]);
    assert([inbox_name(@"1-a-b.jpg") isEqual:@"a-b.jpg"] && [inbox_name(@"12-x") isEqual:@"x"] && [inbox_name(@"x") isEqual:@""]);
    // Given out once, and there until it is in a draft: the next start finds it again.
    NSArray<Shared *> *new = inbox_new();
    assert(new.count == 2 && !inbox_new().count && inbox_waiting().count == 2);
    inbox_back(new[1]);
    assert(inbox_new().count == 1);
    inbox_done(new[0]);
    all = inbox_waiting();
    assert(all.count == 1 && [all[0].text isEqual:@"late"]);
    inbox_discard();
    assert(![m fileExistsAtPath:inbox_root.path]);
    puts("inbox: good");

    for (int size = 1; size < 600; size += 37) {
      uint8_t bytes[600], back[4096];
      for (int i = 0; i < size; i++) bytes[i] = (uint8_t)(i * 151 + 7 * size);
      memcpy(bytes, "MATRIX\x02", size < 7 ? (size_t)size : 7);
      CIFilter *f = [CIFilter filterWithName:@"CIQRCodeGenerator" withInputParameters:@{@"inputMessage": [NSData dataWithBytes:bytes length:(NSUInteger)size], @"inputCorrectionLevel": @"L"}];
      CIImage *drawn = [f.outputImage imageByApplyingTransform:CGAffineTransformMakeScale(8, 8)];
      CIDetector *d = [CIDetector detectorOfType:CIDetectorTypeQRCode context:nil options:nil];
      CIQRCodeFeature *found = (CIQRCodeFeature *)[d featuresInImage:drawn].firstObject;
      CIQRCodeDescriptor *q = found.symbolDescriptor;
      size_t n = q ? qr_read(q.errorCorrectedPayload.bytes, q.errorCorrectedPayload.length, (int)q.symbolVersion, back, sizeof back) : 0;
      if (n != (size_t)size || memcmp(back, bytes, n)) printf("qr: %d bytes came back as %zu, version %d\n", size, n, (int)q.symbolVersion), exit(1);
    }
    puts("qr: good");
  }
}
#endif
