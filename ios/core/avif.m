// Pictures before they are sent, as the web app has them (src/lib/client/image.ts): made small, read for what they say about themselves, and rid of it without
// touching a pixel.
#import <Foundation/Foundation.h>
#import <ImageIO/ImageIO.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#define Rect AzRect
#include "make.h"
#undef Rect
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

Mapped mapped(const char *path) {
  int f = open(path, O_RDONLY | O_CLOEXEC);
  if (f < 0) return (Mapped){};
  struct stat s;
  void *at = !fstat(f, &s) && s.st_size > 0 ? mmap(NULL, (size_t)s.st_size, PROT_READ, MAP_PRIVATE, f, 0) : MAP_FAILED;
  close(f);
  return at == MAP_FAILED ? (Mapped){} : (Mapped){at, (size_t)s.st_size};
}
void unmapped(Mapped m) {
  if (m.at) munmap((void *)m.at, m.length);
}

static NSURL *url_of(const char *path) { return [NSURL fileURLWithFileSystemRepresentation:path isDirectory:NO relativeToURL:nil]; }
static CGImageSourceRef opened(const char *path) CF_RETURNS_RETAINED;
static CGImageSourceRef opened(const char *path) {
  CGImageSourceRef s = CGImageSourceCreateWithURL((__bridge CFURLRef)url_of(path), (__bridge CFDictionaryRef)@{(id)kCGImageSourceShouldCache: @NO});
  if (s && (!CGImageSourceGetType(s) || !CGImageSourceGetCount(s))) CFRelease(s), s = NULL;
  return s;
}
static const char *for_good(NSString *s) {                    // a few names, over and over
  static NSMutableDictionary<NSString *, NSValue *> *all;
  if (!s) return NULL;
  @synchronized(UTType.class) {
    if (!all) all = [NSMutableDictionary new];
    if (!all[s]) all[s] = [NSValue valueWithPointer:strdup(s.UTF8String)];
    return all[s].pointerValue;
  }
}

bool picture_read(const char *path, Pictured *out) {
  @autoreleasepool {
    CGImageSourceRef s = opened(path);
    if (!s) return false;
    NSDictionary *p = CFBridgingRelease(CGImageSourceCopyPropertiesAtIndex(s, 0, NULL));
    NSString *type = (__bridge NSString *)CGImageSourceGetType(s);
    UTType *t = [UTType typeWithIdentifier:type];
    int w = [p[(id)kCGImagePropertyPixelWidth] intValue], h = [p[(id)kCGImagePropertyPixelHeight] intValue], turned = [p[(id)kCGImagePropertyOrientation] intValue];
    bool on_its_side = turned >= 5 && turned <= 8;
    *out = (Pictured){.w = on_its_side ? h : w, .h = on_its_side ? w : h, .frames = (int)CGImageSourceGetCount(s),
                      .mime = for_good(t.preferredMIMEType ?: @"image/jpeg"), .ext = for_good(t.preferredFilenameExtension ?: @"jpg")};
    out->moves = out->frames > 1 || [type isEqualToString:UTTypeGIF.identifier];
    CFRelease(s);
    return w > 0 && h > 0;
  }
}

void picture_fits(int w, int h, int side, int *out_w, int *out_h) {
  double k = fmin(1, (double)side / fmax(1, fmax(w, h)));
  *out_w = (int)fmax(1, round(w * k)), *out_h = (int)fmax(1, round(h * k));
}

static CGImageRef made_small(const char *path, int side) CF_RETURNS_RETAINED;
static CGImageRef made_small(const char *path, int side) {    // decoded straight to that size, where the format can
  CGImageSourceRef s = opened(path);
  if (!s) return NULL;
  CGImageRef i = CGImageSourceCreateThumbnailAtIndex(s, 0, (__bridge CFDictionaryRef)@{
    (id)kCGImageSourceCreateThumbnailFromImageAlways: @YES, (id)kCGImageSourceCreateThumbnailWithTransform: @YES,
    (id)kCGImageSourceThumbnailMaxPixelSize: @(side), (id)kCGImageSourceShouldCacheImmediately: @YES});
  CFRelease(s);
  return i;
}
bool image_write(CGImageRef image, MadeAs as, double quality, const char *to) {
  CFStringRef type = as == MADE_AVIF ? CFSTR("public.avif") : (__bridge CFStringRef)UTTypeJPEG.identifier;
  CGImageDestinationRef d = CGImageDestinationCreateWithURL((__bridge CFURLRef)url_of(to), type, 1, NULL);
  if (!d) return false;
  CGImageDestinationAddImage(d, image, (__bridge CFDictionaryRef)@{(id)kCGImageDestinationLossyCompressionQuality: @(quality)});
  bool ok = CGImageDestinationFinalize(d);
  CFRelease(d);
  if (!ok) unlink(to);
  return ok;
}
bool picture_make(const char *path, int side, MadeAs as, double quality, const char *to, int *w, int *h) {
  @autoreleasepool {
    CGImageRef i = made_small(path, side);
    if (!i) return false;
    *w = (int)CGImageGetWidth(i), *h = (int)CGImageGetHeight(i);
    bool ok = image_write(i, as, quality, to);
    CGImageRelease(i);
    return ok;
  }
}

// ImageIO, asked to leave everything out, still writes the day it was taken and what made it into an XMP packet of its own in a HEIC. Blanked where it lies nothing in the
// file moves.
static bool blanked(const char *path) {
  int f = open(path, O_RDWR | O_CLOEXEC);
  struct stat s;
  if (f < 0) return false;
  void *map = !fstat(f, &s) && s.st_size > 0 ? mmap(NULL, (size_t)s.st_size, PROT_READ | PROT_WRITE, MAP_SHARED, f, 0) : MAP_FAILED;
  close(f);
  if (map == MAP_FAILED) return false;
  static const char BEGINS[] = "<x:xmpmeta", ENDS[] = "</x:xmpmeta>";
  char *at = map, *end = at + s.st_size;
  while ((at = memmem(at, (size_t)(end - at), BEGINS, sizeof BEGINS - 1))) {
    char *to = memmem(at, (size_t)(end - at), ENDS, sizeof ENDS - 1);
    if (!to) break;
    to += sizeof ENDS - 1;
    memset(at, ' ', (size_t)(to - at)), at = to;
  }
  munmap(map, (size_t)s.st_size);
  return true;
}
static size_t nowhere(void *, const void *, size_t n) { return n; }
bool picture_strip(const char *path, const char *to) {
  @autoreleasepool {
    CGImageSourceRef s = opened(path);
    if (!s) return false;
    NSDictionary *p = CFBridgingRelease(CGImageSourceCopyPropertiesAtIndex(s, 0, NULL));
    CGMutableImageMetadataRef kept = CGImageMetadataCreateMutable();
    // Only which way up it is stays, so that it isn't shown on its side.
    id turned = p[(id)kCGImagePropertyOrientation];
    if (turned) CGImageMetadataSetValueMatchingImageProperty(kept, kCGImagePropertyTIFFDictionary, kCGImagePropertyOrientation, (__bridge CFTypeRef)turned);
    CGImageDestinationRef d;
    if (to) d = CGImageDestinationCreateWithURL((__bridge CFURLRef)url_of(to), CGImageSourceGetType(s), 1, NULL);
    else {                                                    // whether it can be is found out by doing it, and keeping nothing
      CGDataConsumerRef sink = CGDataConsumerCreate(NULL, &(CGDataConsumerCallbacks){nowhere, NULL});
      d = CGImageDestinationCreateWithDataConsumer(sink, CGImageSourceGetType(s), 1, NULL);
      CGDataConsumerRelease(sink);
    }
    CFErrorRef why = NULL;
    bool ok = d && CGImageDestinationCopyImageSource(d, s, (__bridge CFDictionaryRef)@{
      (id)kCGImageDestinationMetadata: (__bridge id)kept, (id)kCGImageDestinationMergeMetadata: @NO,
      (id)kCGImageMetadataShouldExcludeXMP: @YES, (id)kCGImageMetadataShouldExcludeGPS: @YES}, &why);
    if (why) CFRelease(why);
    if (d) CFRelease(d);
    CFStringRef type = CGImageSourceGetType(s);
    bool heic = CFEqual(type, CFSTR("public.heic")) || CFEqual(type, CFSTR("public.heif")) || CFEqual(type, CFSTR("public.avif"));
    CFRelease(kept), CFRelease(s);
    if (ok && to) {                                           // it isn't said to be rid of it before it was looked at again
      AzaArena arena = {};
      if (heic) ok = blanked(to);
      ok = ok && !picture_says(to, &arena).count;
      aza_arena_free(&arena);
    }
    if (!ok && to) unlink(to);
    return ok;
  }
}

bool picture_blur(const char *path, char out[static 128]) {
  @autoreleasepool {
    *out = 0;
    CGImageRef i = made_small(path, 32);
    if (!i) return false;
    size_t w = CGImageGetWidth(i), h = CGImageGetHeight(i);
    uint8_t *p = aza_alloc(w * h * 4);
    CGColorSpaceRef rgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef c = CGBitmapContextCreate(p, w, h, 8, w * 4, rgb, (CGBitmapInfo)kCGImageAlphaNoneSkipLast);
    if (c) CGContextDrawImage(c, CGRectMake(0, 0, w, h), i), CGContextRelease(c);
    CGColorSpaceRelease(rgb), CGImageRelease(i);
    bool ok = c && chat_blurhash(p, (uint32_t)w, (uint32_t)h, out);
    free(p);
    return ok;
  }
}

// ---- what it says about itself

static NSString *without(NSString *s, NSString *pattern) { return [s stringByReplacingOccurrencesOfString:pattern withString:@"" options:NSRegularExpressionSearch range:NSMakeRange(0, s.length)]; }
// A lens as it reads beside the camera and its exposure, without what those say already: "iPhone 17 Pro back triple camera 6.86mm f/1.78" is "Back triple camera".
// A mounted lens's "24-70mm f/2.8L" is its name, and stays.
static NSString *lens_name(NSString *lens, NSString *model) {
  NSString *s = lens;
  if (model && [s.lowercaseString hasPrefix:[model.lowercaseString stringByAppendingString:@" "]]) s = [s substringFromIndex:model.length + 1];
  s = without(without(s, @"\\s+\\d+(?:\\.\\d+)?\\s?mm(?=\\s|$)"), @"\\s+[fƒ]/\\d+(?:\\.\\d+)?(?=\\s|$)");
  s = [s stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceCharacterSet];
  if (!s.length) return lens;
  NSRange first = [s rangeOfComposedCharacterSequenceAtIndex:0];
  return [[s substringWithRange:first].uppercaseString stringByAppendingString:[s substringFromIndex:NSMaxRange(first)]];
}
// A bare version from a phone's camera ("27.2") is its system's, and named so.
static NSString *software_name(NSString *software, NSString *make, NSString *model) {
  NSString *v = [software stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceCharacterSet];
  if (![make isEqualToString:@"Apple"] || [v rangeOfString:@"^\\d+(\\.\\d+)*$" options:NSRegularExpressionSearch].location == NSNotFound) return software;
  return [model hasPrefix:@"iPad"] ? [@"iPadOS " stringByAppendingString:v] : [model hasPrefix:@"iPhone"] ? [@"iOS " stringByAppendingString:v] : software;
}
static NSString *a_text(id v) { return [v isKindOfClass:NSString.class] && [v length] ? v : nil; }
static NSNumber *a_number(id v) { return [v isKindOfClass:NSNumber.class] ? v : nil; }
static NSDictionary *a_group(NSDictionary *p, CFStringRef name) { return [p[(__bridge id)name] isKindOfClass:NSDictionary.class] ? p[(__bridge id)name] : @{}; }
static NSString *plain(id v) {                                // a tag's value in one line
  NSString *s = [v isKindOfClass:NSArray.class] ? [[v valueForKey:@"description"] componentsJoinedByString:@", "] : [v description];
  s = [s stringByReplacingOccurrencesOfString:@"\n" withString:@" "];
  return s.length > 256 ? [s substringToIndex:[s rangeOfComposedCharacterSequenceAtIndex:256].location] : s;
}

Says picture_says(const char *path, AzaArena *arena) {
  @autoreleasepool {
    Says out = {};
    CGImageSourceRef src = opened(path);
    if (!src) return out;
    NSDictionary *p = CFBridgingRelease(CGImageSourceCopyPropertiesAtIndex(src, 0, NULL));
    CFRelease(src);
    NSDictionary *tiff = a_group(p, kCGImagePropertyTIFFDictionary), *exif = a_group(p, kCGImagePropertyExifDictionary), *gps = a_group(p, kCGImagePropertyGPSDictionary);
    out.facts = AZA_PUTS(arena, Fact, 8);
#define SAYS(label_, ...) do { NSString *v_ = (__VA_ARGS__); if (v_) out.facts[out.count++] = (Fact){label_, aza_put_text(arena, aza_str(v_.UTF8String))}; } while (0)
    NSString *make = a_text(tiff[(id)kCGImagePropertyTIFFMake]), *model = a_text(tiff[(id)kCGImagePropertyTIFFModel]);
    SAYS("Camera", !make ? model : !model ? make : [model hasPrefix:make] ? model : [NSString stringWithFormat:@"%@ %@", make, model]);
    NSString *lens = a_text(exif[(id)kCGImagePropertyExifLensModel]);
    SAYS("Lens", lens ? lens_name(lens, model) : nil);
    NSMutableArray<NSString *> *how = [NSMutableArray new];
    NSNumber *t = a_number(exif[(id)kCGImagePropertyExifExposureTime]), *f = a_number(exif[(id)kCGImagePropertyExifFNumber]);
    if (t.doubleValue > 0) [how addObject:t.doubleValue >= 1 ? [NSString stringWithFormat:@"%g s", t.doubleValue] : [NSString stringWithFormat:@"1/%d s", (int)round(1 / t.doubleValue)]];
    if (f) {
      NSNumberFormatter *two = [NSNumberFormatter new];
      two.numberStyle = NSNumberFormatterDecimalStyle, two.maximumFractionDigits = 2;
      [how addObject:[@"ƒ/" stringByAppendingString:[two stringFromNumber:f]]];
    }
    id iso = exif[(id)kCGImagePropertyExifISOSpeedRatings];
    iso = a_number([iso isKindOfClass:NSArray.class] ? [iso firstObject] : iso);
    if (iso) [how addObject:[NSString stringWithFormat:@"ISO %d", [iso intValue]]];
    // As a camera says it: what it would be on 35 mm film (24 mm for an iPhone's main camera), not the sensor's own.
    NSNumber *film = a_number(exif[(id)kCGImagePropertyExifFocalLenIn35mmFilm]), *own = a_number(exif[(id)kCGImagePropertyExifFocalLength]);
    if (film.intValue > 0) [how addObject:[NSString stringWithFormat:@"%d mm", film.intValue]];
    else if (own) [how addObject:[NSString stringWithFormat:@"%d mm", (int)round(own.doubleValue)]];
    SAYS("Exposure", how.count ? [how componentsJoinedByString:@" · "] : nil);
    NSString *taken = a_text(exif[(id)kCGImagePropertyExifDateTimeOriginal]);
    if (taken) {
      NSDateFormatter *d = [NSDateFormatter new];
      d.locale = [NSLocale localeWithLocaleIdentifier:@"en_US_POSIX"], d.dateFormat = @"yyyy:MM:dd HH:mm:ss";
      NSDate *when = [d dateFromString:taken];
      SAYS("Taken", when ? [NSDateFormatter localizedStringFromDate:when dateStyle:NSDateFormatterMediumStyle timeStyle:NSDateFormatterShortStyle] : taken);
    }
    NSNumber *lat = a_number(gps[(id)kCGImagePropertyGPSLatitude]), *lon = a_number(gps[(id)kCGImagePropertyGPSLongitude]);
    if (lat && lon) {
      bool south = [gps[(id)kCGImagePropertyGPSLatitudeRef] isEqual:@"S"], west = [gps[(id)kCGImagePropertyGPSLongitudeRef] isEqual:@"W"];
      out.lat = south ? -lat.doubleValue : lat.doubleValue, out.lon = west ? -lon.doubleValue : lon.doubleValue;
      out.placed = fabs(out.lat) <= 90 && fabs(out.lon) <= 180;
      if (out.placed) SAYS("Location", ([NSString stringWithFormat:@"%.5f° %s, %.5f° %s", fabs(out.lat), out.lat < 0 ? "S" : "N", fabs(out.lon), out.lon < 0 ? "W" : "E"]));
    }
    NSString *software = a_text(tiff[(id)kCGImagePropertyTIFFSoftware]);
    SAYS("Software", software ? software_name(software, make, model) : nil);
#undef SAYS
    out.all = AZA_PUTS(arena, Fact, tiff.count + exif.count + gps.count + 1);
    struct { const char *name; NSDictionary *of; } groups[] = {{"TIFF", tiff}, {"Exif", exif}, {"GPS", gps}};
    for (int g = 0; g < 3; g++)
      for (NSString *k in [groups[g].of.allKeys sortedArrayUsingSelector:@selector(compare:)])
        out.all[out.all_count++] = (Fact){aza_put_format(arena, "%s %s", groups[g].name, k.UTF8String).at, aza_put_text(arena, aza_str(plain(groups[g].of[k]).UTF8String))};
    return out;
  }
}
