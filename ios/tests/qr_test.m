// What qr.c makes, read again by the system's own reader, bytes and all: clang … -DTEST_QR; see the end of settings_test.m's build line.
#ifdef TEST_QR
#import <CoreImage/CoreImage.h>
#import <Foundation/Foundation.h>
#define Rect AzRect
#include "yours.h"
#undef Rect
#include <assert.h>
int main(void) {
  @autoreleasepool {
    CIContext *context = [CIContext context];
    CIDetector *d = [CIDetector detectorOfType:CIDetectorTypeQRCode context:context options:@{CIDetectorAccuracy: CIDetectorAccuracyHigh}];
    int bad = 0;
    uint8_t *code = malloc(QR_SIDE * QR_SIDE), data[600];
    for (int n = 1; n <= 586; n += n < 300 ? 7 : 31) {
      for (int i = 0; i < n; i++) data[i] = (uint8_t)arc4random();
      memcpy(data, "MATRIX", (size_t)MIN(n, 6));
      int s = qr_make(data, n, code), k = 8, w = (s + 8) * k;
      if (!s) { printf("%d bytes: none\n", n); bad++; continue; }
      uint8_t *p = malloc((size_t)w * w);
      memset(p, 255, (size_t)w * w);
      for (int y = 0; y < s * k; y++)
        for (int x = 0; x < s * k; x++)
          if (code[y / k * s + x / k]) p[(y + 4 * k) * w + x + 4 * k] = 0;
      CGColorSpaceRef grey = CGColorSpaceCreateDeviceGray();
      CGContextRef c = CGBitmapContextCreate(p, w, w, 8, w, grey, (CGBitmapInfo)kCGImageAlphaNone);
      CGImageRef image = CGBitmapContextCreateImage(c);
      CIQRCodeFeature *f = (CIQRCodeFeature *)[d featuresInImage:[CIImage imageWithCGImage:image]].firstObject;
      NSData *payload = f.symbolDescriptor.errorCorrectedPayload;
      // Behind four bits of kind, and eight or sixteen of how many.
      const uint8_t *q = payload.bytes;
      int wide = f.symbolDescriptor.symbolVersion < 10 ? 1 : 2, same = f && (int)payload.length >= n + wide + 1 && q[0] >> 4 == 4;
      for (int i = 0; i < n && same; i++) same = (uint8_t)(q[i + wide] << 4 | q[i + wide + 1] >> 4) == data[i];
      if (!same || f.symbolDescriptor.errorCorrectionLevel != CIQRCodeErrorCorrectionLevelL) printf("%d bytes, %d squares: not read as it was written\n", n, s), bad++;
      CGImageRelease(image); CGContextRelease(c); CGColorSpaceRelease(grey); free(p);
    }
    assert(!qr_make(data, 0, code) && !qr_make(data, 5000, code));
    printf(bad ? "%d wrong\n" : "qr: all read again\n", bad);
    return bad != 0;
  }
}
#endif
