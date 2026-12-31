// Videos before they are sent: read, and made small. Decoded upright, SDR and at most 1080 on the short side, encoded by the phone's own chip as HEVC at 10
// bits, and written as MP4 with its sound as it was.
//
// 10 bits even for an 8-bit picture: at 8 a dark, smooth gradient, a wall at night, breaks into blocks at any bitrate worth sending.
#import <AVFoundation/AVFoundation.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#import <VideoToolbox/VideoToolbox.h>
#define Rect AzRect
#include "make.h"
#undef Rect
#include "../../.deps/protocol/c/av1/av1.h"
#include "../../.deps/protocol/c/film/flow.h"
#include "../../.deps/protocol/c/film/mp4.h"
#include "../../.deps/protocol/c/film/pace.h"
#include <os/lock.h>
#include <stdatomic.h>
#include <time.h>
#include <unistd.h>

static AVURLAsset *asset_of(const char *path) {
  return [AVURLAsset URLAssetWithURL:[NSURL fileURLWithFileSystemRepresentation:path isDirectory:NO relativeToURL:nil] options:@{AVURLAssetPreferPreciseDurationAndTimingKey: @NO}];
}
static void loads(id<AVAsynchronousKeyValueLoading> of, NSArray<NSString *> *keys) {
  dispatch_semaphore_t there = dispatch_semaphore_create(0);
  [of loadValuesAsynchronouslyForKeys:keys completionHandler:^{ dispatch_semaphore_signal(there); }];
  dispatch_semaphore_wait(there, DISPATCH_TIME_FOREVER);
}
static AVAssetTrack *track_of(AVAsset *a, AVMediaType type) {
  __block AVAssetTrack *t;
  dispatch_semaphore_t there = dispatch_semaphore_create(0);
  [a loadTracksWithMediaType:type completionHandler:^(NSArray<AVAssetTrack *> *all, NSError *error) {
    (void)error;
    t = all.firstObject;
    dispatch_semaphore_signal(there);
  }];
  dispatch_semaphore_wait(there, DISPATCH_TIME_FOREVER);
  if (t) loads(t, @[@"naturalSize", @"preferredTransform", @"nominalFrameRate", @"formatDescriptions"]);
  return t;
}
static FourCharCode codec_of(AVAssetTrack *t) { return t.formatDescriptions.count ? CMFormatDescriptionGetMediaSubType((__bridge CMFormatDescriptionRef)t.formatDescriptions.firstObject) : 0; }
static int64_t lasts_of_asset(AVAsset *a) {
  loads(a, @[@"duration"]);
  double s = CMTimeGetSeconds(a.duration);
  return isfinite(s) && s >= 0 ? llround(s * 1000) : -1;
}
int64_t sound_lasts(const char *path) {
  @autoreleasepool { return lasts_of_asset(asset_of(path)); }
}

bool film_read(const char *path, const char *name, Filmed *out, const char *still, int *still_w, int *still_h) {
  @autoreleasepool {
    AVURLAsset *a = asset_of(path);
    *out = (Filmed){.lasts = lasts_of_asset(a)};
    *still_w = *still_h = 0;
    AVAssetTrack *v = track_of(a, AVMediaTypeVideo);
    if (!v) return false;
    CGSize s = CGRectApplyAffineTransform((CGRect){.size = v.naturalSize}, v.preferredTransform).size;
    if (s.width > 0 && s.height > 0) out->w = (int)round(s.width), out->h = (int)round(s.height);
    if ([[UTType typeWithFilenameExtension:@(name).pathExtension] isEqual:UTTypeMPEG4Movie] && codec_of(v) == kCMVideoCodecType_H264) {
      AVAssetTrack *sound = track_of(a, AVMediaTypeAudio);
      out->compatible = !sound || codec_of(sound) == kAudioFormatMPEG4AAC;
    }
    // Decoded to the size it is shown at, and encoded once.
    AVAssetImageGenerator *frames = [AVAssetImageGenerator assetImageGeneratorWithAsset:a];
    frames.appliesPreferredTrackTransform = YES;
    frames.maximumSize = CGSizeMake(800, 800);
    dispatch_semaphore_t there = dispatch_semaphore_create(0);
    __block int w = 0, h = 0;
    NSString *to = @(still);
    [frames generateCGImageAsynchronouslyForTime:kCMTimeZero completionHandler:^(CGImageRef i, CMTime at, NSError *error) {
      (void)at, (void)error;
      if (i && image_write(i, MADE_JPEG, JPEG_QUALITY, to.fileSystemRepresentation)) w = (int)CGImageGetWidth(i), h = (int)CGImageGetHeight(i);
      dispatch_semaphore_signal(there);
    }];
    dispatch_semaphore_wait(there, DISPATCH_TIME_FOREVER);
    *still_w = w, *still_h = h;
    if (!out->w) out->w = w, out->h = h;
    return true;
  }
}

// ==== read, for whoever makes it anew ==============================================================

typedef struct {
  AVURLAsset *asset;
  AVAssetTrack *track, *sound;
  AVAssetReader *reader;
  AVAssetReaderOutput *pictures;
  AVAssetReaderTrackOutput *heard;
  double lasts, rate;
  int w, h, stored_w, stored_h;                               // as it's shown, and as it's stored: on its side, where the file says that
  bool hdr;
} Source;
static bool source_open(Source *s, const char *path, bool sized, char problem[static 256]) {
#define GIVE_UP(...) do { snprintf(problem, 256, __VA_ARGS__); return false; } while (0)
  AVURLAsset *a = asset_of(path);
  AVAssetTrack *track = track_of(a, AVMediaTypeVideo), *sound = track_of(a, AVMediaTypeAudio);
  if (!track) GIVE_UP("there is no video in it");
  loads(a, @[@"duration"]);
  double lasts = CMTimeGetSeconds(a.duration);
  CGRect turned = CGRectApplyAffineTransform((CGRect){.size = track.naturalSize}, track.preferredTransform);
  if (!isfinite(lasts) || lasts <= 0 || !isfinite(turned.origin.x) || !isfinite(turned.origin.y) || !(turned.size.width > 0) || !(turned.size.height > 0)) GIVE_UP("it has no size or no length");
  double k = fmin(1, 1080 / fmin(turned.size.width, turned.size.height));
  double half_w = round(turned.size.width * k / 2), half_h = round(turned.size.height * k / 2);   // even sides, as 4:2:0 needs
  if (!(half_w >= 1 && half_w <= 8192 && half_h >= 1 && half_h <= 4352)) GIVE_UP("it is too large");
  int w = (int)half_w * 2, h = (int)half_h * 2;
  double rate = track.nominalFrameRate > 0 ? track.nominalFrameRate : 30;
  if (rate > 240 || round(rate * 1000) < 1) GIVE_UP("it has too many pictures a second");
  CMTimeScale scale = (CMTimeScale)round(rate * 1000);
  CMTime each = CMTimeMake(1000, scale);

  // HDR is taken to the SDR that is written in the stream by AVFoundation's own compositor, which also turns it and brings it to size. All else goes from
  // the decoder to the encoder as it is, which bring it to size themselves; that it lies on its side is said in the file.
  bool hdr = [track hasMediaCharacteristic:AVMediaCharacteristicContainsHDRVideo];
  int stored_w = hdr ? w : MAX(1, (int)round(track.naturalSize.width * k / 2)) * 2, stored_h = hdr ? h : MAX(1, (int)round(track.naturalSize.height * k / 2)) * 2;
  AVMutableVideoCompositionLayerInstruction *layer = [AVMutableVideoCompositionLayerInstruction videoCompositionLayerInstructionWithAssetTrack:track];
  CGAffineTransform turn = CGAffineTransformConcat(track.preferredTransform, CGAffineTransformMakeTranslation(-turned.origin.x, -turned.origin.y));
  [layer setTransform:CGAffineTransformConcat(turn, CGAffineTransformMakeScale(k, k)) atTime:kCMTimeZero];
  AVMutableVideoCompositionInstruction *all = [AVMutableVideoCompositionInstruction videoCompositionInstruction];
  all.timeRange = CMTimeRangeMake(kCMTimeZero, a.duration);
  all.layerInstructions = @[layer];
  AVMutableVideoComposition *composed = [AVMutableVideoComposition videoComposition];
  composed.colorPrimaries = AVVideoColorPrimaries_ITU_R_709_2;
  composed.colorTransferFunction = AVVideoTransferFunction_ITU_R_709_2;
  composed.colorYCbCrMatrix = AVVideoYCbCrMatrix_ITU_R_709_2;
  composed.frameDuration = each;
  composed.instructions = @[all];
  composed.renderSize = CGSizeMake(w, h);

  NSError *why = nil;
  AVAssetReader *reader = [AVAssetReader assetReaderWithAsset:a error:&why];
  NSDictionary *ten = @{(id)kCVPixelBufferPixelFormatTypeKey: @(kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange)};
  AVAssetReaderOutput *pictures;
  if (hdr) {
    AVAssetReaderVideoCompositionOutput *through = [AVAssetReaderVideoCompositionOutput assetReaderVideoCompositionOutputWithVideoTracks:@[track] videoSettings:ten];
    through.videoComposition = composed, pictures = through;
  } else {
    // Smaller already as it comes, for an encoder of our own; the chip's does that itself.
    NSDictionary *small = @{(id)kCVPixelBufferPixelFormatTypeKey: @(kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange), (id)kCVPixelBufferWidthKey: @(stored_w), (id)kCVPixelBufferHeightKey: @(stored_h)};
    pictures = [AVAssetReaderTrackOutput assetReaderTrackOutputWithTrack:track outputSettings:sized ? small : ten];
  }
  pictures.alwaysCopiesSampleData = NO;
  if (!reader || ![reader canAddOutput:pictures]) GIVE_UP("it can't be read");
  [reader addOutput:pictures];
  AVAssetReaderTrackOutput *heard = nil;
  if (sound) {
    heard = [AVAssetReaderTrackOutput assetReaderTrackOutputWithTrack:sound outputSettings:nil];
    heard.alwaysCopiesSampleData = NO;
    if (!sound.formatDescriptions.count || ![reader canAddOutput:heard]) GIVE_UP("its sound can't be read");
    [reader addOutput:heard];
  }
  *s = (Source){a, track, sound, reader, pictures, heard, lasts, rate, w, h, stored_w, stored_h, hdr};
  return true;
#undef GIVE_UP
}

bool film_make(const char *path, const char *to, int *out_w, int *out_h, bool (*goes_on)(void *, double), void *of, char problem[static 256]) {
#define GIVE_UP(...) do { snprintf(problem, 256, __VA_ARGS__); return false; } while (0)
  @autoreleasepool {
    Source src;
    if (!source_open(&src, path, false, problem)) return false;
    AVAssetTrack *track = src.track, *sound = src.sound;
    AVAssetReader *reader = src.reader;
    AVAssetReaderOutput *pictures = src.pictures;
    AVAssetReaderTrackOutput *heard = src.heard;
    const double lasts = src.lasts, rate = src.rate;
    const int w = src.w, h = src.h, stored_w = src.stored_w, stored_h = src.stored_h;
    const bool hdr = src.hdr;
    CMTimeScale scale = (CMTimeScale)round(rate * 1000);
    NSError *why = nil;

    unlink(to);
    AVAssetWriter *writer = [AVAssetWriter assetWriterWithURL:[NSURL fileURLWithFileSystemRepresentation:to isDirectory:NO relativeToURL:nil] fileType:AVFileTypeMPEG4 error:&why];
    if (!writer) GIVE_UP("no file to write");
    writer.shouldOptimizeForNetworkUse = YES;                 // its index first: it can be played while it still arrives
    AVAssetWriterInput *hear = nil;
    if (sound) {
      hear = [AVAssetWriterInput assetWriterInputWithMediaType:AVMediaTypeAudio outputSettings:nil sourceFormatHint:(__bridge CMFormatDescriptionRef)sound.formatDescriptions.firstObject];
      if (![writer canAddInput:hear]) GIVE_UP("its sound doesn't go into an MP4");
    }
    NSDictionary *how = @{
      AVVideoCodecKey: AVVideoCodecTypeHEVC, AVVideoWidthKey: @(stored_w), AVVideoHeightKey: @(stored_h),
      AVVideoColorPropertiesKey: @{AVVideoColorPrimariesKey: AVVideoColorPrimaries_ITU_R_709_2, AVVideoTransferFunctionKey: AVVideoTransferFunction_ITU_R_709_2, AVVideoYCbCrMatrixKey: AVVideoYCbCrMatrix_ITU_R_709_2},
      // As sharp wherever it is: a quiet scene takes little, a busy one more. A key picture every 2 seconds.
      AVVideoCompressionPropertiesKey: @{AVVideoQualityKey: @.55, AVVideoProfileLevelKey: (__bridge NSString *)kVTProfileLevel_HEVC_Main10_AutoLevel, AVVideoAllowFrameReorderingKey: @YES, AVVideoExpectedSourceFrameRateKey: @(MAX(1, (int)round(rate))), AVVideoMaxKeyFrameIntervalKey: @(MAX(1, (int)(rate * 2)))},
    };
    if (![writer canApplyOutputSettings:how forMediaType:AVMediaTypeVideo]) GIVE_UP("the chip doesn't make it");
    AVAssetWriterInput *see = [AVAssetWriterInput assetWriterInputWithMediaType:AVMediaTypeVideo outputSettings:how];
    if (![writer canAddInput:see]) GIVE_UP("MP4 won't take it");
    if (!hdr) see.transform = CGAffineTransformMake(track.preferredTransform.a, track.preferredTransform.b, track.preferredTransform.c, track.preferredTransform.d, 0, 0);
    see.mediaTimeScale = writer.movieTimeScale = scale;       // else each picture's end is rounded to the writer's own 600 a second
    [writer addInput:see];
    if (hear) [writer addInput:hear];
    if (![reader startReading] || ![writer startWriting]) {
      [reader cancelReading];
      if (writer.status == AVAssetWriterStatusWriting) [writer cancelWriting];
      GIVE_UP("%s", (reader.error ?: writer.error).localizedDescription.UTF8String ?: "it can't be read");
    }
    [writer startSessionAtSourceTime:kCMTimeZero];

    // Each track waits for its own room in the file. One that ends must let the other go on, whenever that ends.
    dispatch_group_t both = dispatch_group_create();
    __block atomic_bool over = false;
    dispatch_queue_attr_t haste = dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_USER_INITIATED, 0);
    if (hear) {
      dispatch_group_enter(both);
      __block bool left = false;
      [hear requestMediaDataWhenReadyOnQueue:dispatch_queue_create("film.sound", haste) usingBlock:^{
        while (!left && hear.readyForMoreMediaData) {
          CMSampleBufferRef s = atomic_load(&over) ? NULL : [heard copyNextSampleBuffer];
          bool ok = s && [hear appendSampleBuffer:s];
          if (s) CFRelease(s);
          if (!ok) left = true, [hear markAsFinished], dispatch_group_leave(both);
        }
      }];
    }
    dispatch_group_enter(both);
    __block bool ended = false, any = false;
    __block const char *what = NULL;
    [see requestMediaDataWhenReadyOnQueue:dispatch_queue_create("film.pictures", haste) usingBlock:^{
      while (!ended && see.readyForMoreMediaData) @autoreleasepool {
        CMSampleBufferRef s = [pictures copyNextSampleBuffer];
        if (s) {
          CMTime at = CMSampleBufferGetPresentationTimeStamp(s);
          if (!CMTIME_IS_NUMERIC(at) || !CMSampleBufferGetImageBuffer(s)) what = "a picture couldn't be read";
          else if (![see appendSampleBuffer:s]) what = "the file broke off";
          any = true;
          if (goes_on && !goes_on(of, fmin(.99, CMTimeGetSeconds(at) / lasts))) what = "given up";
          CFRelease(s);
        } else if (!any) what = "there is no video in it";
        if (what || !s) {
          ended = true;
          if (what) atomic_store(&over, true);
          [see markAsFinished];
          dispatch_group_leave(both);
        }
      }
    }];
    dispatch_group_wait(both, DISPATCH_TIME_FOREVER);
    if (!what && reader.status != AVAssetReaderStatusCompleted) what = reader.error.localizedDescription.UTF8String ?: "it couldn't be read to its end";
    if (reader.status == AVAssetReaderStatusReading) [reader cancelReading];
    if (what) [writer cancelWriting];
    else {
      dispatch_semaphore_t written = dispatch_semaphore_create(0);
      [writer finishWritingWithCompletionHandler:^{ dispatch_semaphore_signal(written); }];
      dispatch_semaphore_wait(written, DISPATCH_TIME_FOREVER);
      if (writer.status != AVAssetWriterStatusCompleted) what = writer.error.localizedDescription.UTF8String ?: "the file couldn't be finished";
    }
    if (what) {
      unlink(to);
      GIVE_UP("%s", what);
    }
    *out_w = w, *out_h = h;
    if (goes_on) goes_on(of, 1);
    return true;
  }
#undef GIVE_UP
}

// ==== our own, while it goes out ====================================================================

typedef struct { FilmPace pace; FilmFlow *to; double since; os_unfair_lock lock; } Paced;
static double seconds_now(void) { return (double)clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1e9; }
static void choose_next(void *of, int *quality, int *effort) {
  Paced *p = of;
  os_unfair_lock_lock(&p->lock);
  film_pace_sent(&p->pace, (double)film_flow_read(p->to), seconds_now() - p->since);
  FilmChoice c = film_pace_next(&p->pace);
  *quality = c.quality, *effort = c.effort;
  os_unfair_lock_unlock(&p->lock);
}
static void made_one(void *of, int quality, int effort, size_t bytes) {
  Paced *p = of;
  os_unfair_lock_lock(&p->lock);
  film_pace_made(&p->pace, effort, quality, (double)bytes, seconds_now() - p->since);
  os_unfair_lock_unlock(&p->lock);
}

typedef struct { AzaBuf bytes; uint32_t *sizes, *lasts; size_t count, room; int64_t time; CMSampleBufferRef first; } Sounds;   // what of the sound waits for its pictures
// The sound up to `until`, in its own ticks: it's AAC as it was, and lies beside the pictures it belongs to.
static void sounds_upto(Sounds *s, AVAssetReaderTrackOutput *heard, int32_t scale, int64_t until, bool *over) {
  while (!*over && s->time < until) @autoreleasepool {
    CMSampleBufferRef b = s->first ?: [heard copyNextSampleBuffer];
    s->first = NULL;
    if (!b) { *over = true; return; }
    CMItemCount n = CMSampleBufferGetNumSamples(b);
    CMBlockBufferRef data = CMSampleBufferGetDataBuffer(b);
    size_t at = 0;
    for (CMItemCount i = 0; data && i < n; i++) {
      CMSampleTimingInfo t;
      size_t size = CMSampleBufferGetSampleSize(b, i);
      if (CMSampleBufferGetSampleTimingInfo(b, i, &t)) t.duration = kCMTimeInvalid;
      uint32_t lasts = CMTIME_IS_NUMERIC(t.duration) ? (uint32_t)CMTimeConvertScale(t.duration, scale, kCMTimeRoundingMethod_RoundHalfAwayFromZero).value : 1024;
      if (s->count == s->room) s->room = s->room ? 2 * s->room : 256, s->sizes = realloc(s->sizes, s->room * sizeof *s->sizes), s->lasts = realloc(s->lasts, s->room * sizeof *s->lasts);
      CMBlockBufferCopyDataBytes(data, at, size, aza_add_space(&s->bytes, size));
      s->sizes[s->count] = (uint32_t)size, s->lasts[s->count++] = lasts, s->time += lasts, at += size;
    }
    CFRelease(b);
  }
}

bool film_grow(const char *path, FilmFlow *to, void (*begins)(void *of, int w, int h), bool (*goes_on)(void *of, double part), void *of, char problem[static 256]) {
#define GIVE_UP(...) do { snprintf(problem, 256, __VA_ARGS__); film_flow_end(to, false); return false; } while (0)
  @autoreleasepool {
    Source src;
    if (!source_open(&src, path, true, problem)) return film_flow_end(to, false), false;
    if (![src.reader startReading]) GIVE_UP("%s", src.reader.error.localizedDescription.UTF8String ?: "it can't be read");
    enum { SCALE = 90000, PIECE = 128 };                      // ticks a second; pictures in a piece, at most
    // How it lies: quarters to the right.
    CGAffineTransform t = src.track.preferredTransform;
    int turned = src.hdr ? 0 : t.a > .5 ? 0 : t.b > .5 ? 1 : t.a < -.5 ? 2 : 3;
    int32_t sound_scale = 0;
    AzaBuf entry = {}, config = {}, piece = {}, held = {};
    if (src.sound) {
      CMAudioFormatDescriptionRef is = (__bridge CMAudioFormatDescriptionRef)src.sound.formatDescriptions.firstObject;
      CMBlockBufferRef said = NULL;
      sound_scale = (int32_t)CMAudioFormatDescriptionGetStreamBasicDescription(is)->mSampleRate;
      if (CMAudioFormatDescriptionCopyAsBigEndianSoundDescriptionBlockBuffer(NULL, is, kCMSoundDescriptionFlavor_ISOFamily, &said)) GIVE_UP("its sound doesn't go into an MP4");
      CMBlockBufferCopyDataBytes(said, 0, CMBlockBufferGetDataLength(said), aza_add_space(&entry, CMBlockBufferGetDataLength(said)));
      CFRelease(said);
    }
    int expected = MAX(1, (int)round(src.lasts * src.rate));
    Paced paced = {.to = to, .since = seconds_now(), .lock = OS_UNFAIR_LOCK_INIT};
    static _Atomic double last_link;                          // as fast as it went with the one before: it may be another by now, but it's a beginning
    film_pace_begin(&paced.pace, expected, 110, 110 + 24, atomic_load(&last_link), 0);
    Av1How how = {.wide = src.stored_w, .high = src.stored_h, .rate = (uint32_t)round(src.rate * 1000), .per = 1000, .threads = (int)NSProcessInfo.processInfo.activeProcessorCount, .quality = 110,
                  .key_each = 127, .matrix = 1, .choose = choose_next, .made = made_one, .of = &paced};
    Av1 *a = NULL;
    Sounds sounds = {};
    int64_t skips = 0;                                        // of its sound: what the encoder that made it needed to get going
    if (src.sound && (sounds.first = [src.heard copyNextSampleBuffer])) {
      CFDictionaryRef trim = CMGetAttachment(sounds.first, kCMSampleBufferAttachmentKey_TrimDurationAtStart, NULL);
      CMTime d = trim ? CMTimeMakeFromDictionary(trim) : kCMTimeZero;
      if (CMTIME_IS_NUMERIC(d)) skips = CMTimeConvertScale(d, sound_scale, kCMTimeRoundingMethod_RoundHalfAwayFromZero).value;
    }
    size_t sizes[PIECE];
    int64_t *times = NULL, last = -1;                         // when each picture is shown
    size_t given = 0, room = 0, shown = 0, waiting = 0;
    uint32_t number = 0;
    bool keys[PIECE], over = false, silent = !src.sound;
    const char *what = NULL;
    while (!what && (!over || shown + waiting < given)) @autoreleasepool {
      CMSampleBufferRef s = over ? NULL : [src.pictures copyNextSampleBuffer];
      CVPixelBufferRef px = s ? CMSampleBufferGetImageBuffer(s) : NULL;
      if (px) {
        CMTime when = CMSampleBufferGetPresentationTimeStamp(s);
        int64_t at = CMTIME_IS_NUMERIC(when) ? CMTimeConvertScale(when, SCALE, kCMTimeRoundingMethod_RoundHalfAwayFromZero).value : last + 1;
        if (!a) {
          CFStringRef m = CVBufferCopyAttachment(px, kCVImageBufferYCbCrMatrixKey, NULL);
          if (m) how.matrix = CFEqual(m, kCVImageBufferYCbCrMatrix_ITU_R_601_4) ? 6 : 1, CFRelease(m);
          uint8_t head[64];
          a = av1_new(&how);
          film_av1_config(&config, aza_bytes(head, av1_head(&how, head)));
          film_mp4_begin(&piece, &(FilmMovie){.wide = src.stored_w, .high = src.stored_h, .is = "av01", .config_is = "av1C", .config = aza_all(&config), .scale = SCALE, .lasts = llround(src.lasts * SCALE), .primaries = 1, .transfer = 1, .matrix = how.matrix, .sound = aza_all(&entry), .sound_scale = (uint32_t)sound_scale, .sound_skips = skips, .turned = turned});
          begins(of, src.w, src.h);
          film_flow_add(to, aza_all(&piece));
        }
        if (at > last && at >= 0) {                           // each once, and in order
          if (given == room) room = room ? 2 * room : 1024, times = realloc(times, room * sizeof *times);
          times[given] = last = at;
          CVPixelBufferLockBaseAddress(px, kCVPixelBufferLock_ReadOnly);
          const uint8_t *y = CVPixelBufferGetBaseAddressOfPlane(px, 0), *uv = CVPixelBufferGetBaseAddressOfPlane(px, 1);
          av1_give(a, (const void *const[3]){y, uv, uv + 2}, (const int[3]){(int)CVPixelBufferGetBytesPerRowOfPlane(px, 0), (int)CVPixelBufferGetBytesPerRowOfPlane(px, 1), (int)CVPixelBufferGetBytesPerRowOfPlane(px, 1)}, 2, 2, (int64_t)given);
          CVPixelBufferUnlockBaseAddress(px, kCVPixelBufferLock_ReadOnly);
          given++;
        }
      } else if (!over) {
        over = true;
        if (src.reader.status == AVAssetReaderStatusFailed) what = src.reader.error.localizedDescription.UTF8String ?: "it couldn't be read to its end";
        else if (!given) what = "there is no video in it";
        else av1_end(a);
      }
      if (s) CFRelease(s);
      if (what) break;
      if (goes_on && !goes_on(of, fmin(.99, (double)(shown + waiting) / expected))) { what = "given up"; break; }
      Av1Unit u;
      while (a && av1_take(a, &u, over)) {
        aza_add(&held, u.bytes), sizes[waiting] = u.bytes.length, keys[waiting++] = u.key;
        // Out at once while the link has nothing else to do; otherwise in larger pieces, which say less about themselves.
        bool hungry = film_flow_so_far(to) - film_flow_read(to) < 1 << 16, end = over && shown + waiting == given;
        if (!(hungry && waiting >= 8) && waiting < PIECE && !end) continue;
        FilmSample p[PIECE];
        size_t from = 0;
        for (size_t i = 0; i < waiting; i++) {
          size_t k = shown + i;
          p[i] = (FilmSample){aza_bytes(held.at + from, sizes[i]), (uint32_t)(k + 1 < given ? times[k + 1] - times[k] : llround(SCALE / src.rate)), keys[i]}, from += sizes[i];
        }
        size_t next = shown + waiting;
        int64_t until = end ? INT64_MAX : (next < given ? times[next] : last) * sound_scale / SCALE + skips, began = sounds.time;
        if (!silent) sounds_upto(&sounds, src.heard, sound_scale, until, &silent);
        FilmSample *q = calloc(sounds.count + 1, sizeof *q);
        for (size_t i = 0, z = 0; i < sounds.count; i++) q[i] = (FilmSample){aza_bytes(sounds.bytes.at + z, sounds.sizes[i]), sounds.lasts[i], true}, z += sounds.sizes[i];
        aza_clear(&piece), film_mp4_piece(&piece, ++number, p, waiting, times[shown], q, sounds.count, began);
        film_flow_add(to, aza_all(&piece));
        free(q), aza_clear(&held), aza_clear(&sounds.bytes), sounds.count = 0, shown = next, waiting = 0;
      }
    }
    if (sounds.first) CFRelease(sounds.first);
    if (paced.pace.link > 0) atomic_store(&last_link, paced.pace.link);
    if (src.reader.status == AVAssetReaderStatusReading) [src.reader cancelReading];
    av1_free(a), aza_free(&entry), aza_free(&config), aza_free(&piece), aza_free(&held), aza_free(&sounds.bytes), free(sounds.sizes), free(sounds.lasts), free(times);
    if (what) GIVE_UP("%s", what);
    film_flow_end(to, true);
    if (goes_on) goes_on(of, 1);
    return true;
  }
#undef GIVE_UP
}
