// Videos before they are sent: read, and made AV1. Decoded upright, SDR and at most 1080 on the short side, encoded by SVT-AV1 (Apple's chips decode AV1 but none
// encodes it) at 10 bits, and written as MP4 with its sound as it was. As the web app's video.ts.
//
// 10 bits even for an 8-bit picture: at 8 a dark, smooth gradient, a wall at night, breaks into blocks at any bitrate worth sending.
#import <AVFoundation/AVFoundation.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#define Rect AzRect
#include "make.h"
#undef Rect
#include <arm_neon.h>
#include <stdatomic.h>
#include <unistd.h>
#if __has_include(<EbSvtAv1Enc.h>)
#include <EbSvtAv1Enc.h>
#define HAS_AV1 1
#endif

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

#ifndef HAS_AV1
bool film_make(const char *path, const char *to, int *w, int *h, bool (*goes_on)(void *, double), void *of, char problem[static 256]) {
  (void)path, (void)to, (void)w, (void)h, (void)goes_on, (void)of;
  strlcpy(problem, "there is no AV1 encoder in this build", 256);
  return false;
}
#else

// ---- the av1C box (AV1 in ISOBMFF, 2.3), from the stream's sequence header

typedef struct { const uint8_t *at; size_t length, pos; } Bits;
static uint32_t bits(Bits *b, int n) {
  uint32_t v = 0;
  for (; n--; b->pos++) v = v << 1 | (b->pos / 8 < b->length ? b->at[b->pos / 8] >> (7 - b->pos % 8) & 1 : 0);
  return v;
}
static Bits sequence_header(const uint8_t *b, size_t n) {
  for (size_t i = 0; i < n;) {
    uint8_t head = b[i];
    i += head & 4 ? 2 : 1;
    size_t size = i < n ? n - i : 0;
    if (head & 2) {
      size = 0;
      for (int shift = 0; i < n && shift < 56; shift += 7) {
        uint8_t byte = b[i++];
        size |= (size_t)(byte & 0x7f) << shift;
        if (!(byte & 0x80)) break;
      }
    }
    if (i > n) break;
    if ((head >> 3 & 15) == 1) return (Bits){b + i, MIN(size, n - i), 0};
    if (size > n - i) break;
    i += size;
  }
  return (Bits){};
}
static NSData *av1c(const uint8_t *obus, size_t n) {
  uint32_t profile = 0, level = 0, tier = 0;
  Bits r = sequence_header(obus, n);
  if (r.at) {
    profile = bits(&r, 3);
    bits(&r, 1);                                              // a still picture
    if (bits(&r, 1)) level = bits(&r, 5);
    else {
      bool model = false;
      if (bits(&r, 1)) {                                      // timing
        bits(&r, 32), bits(&r, 32);
        if (bits(&r, 1)) {
          int zeros = 0;
          while (zeros < 32 && !bits(&r, 1)) zeros++;
          if (zeros < 32) bits(&r, zeros);
        }
        if ((model = bits(&r, 1))) bits(&r, 5), bits(&r, 32), bits(&r, 5), bits(&r, 5);
      }
      bits(&r, 1), bits(&r, 5), bits(&r, 12);                 // the first operating point is the whole stream
      level = bits(&r, 5);
      if (level > 7) tier = bits(&r, 1);
      (void)model;
    }
  }
  // Main profile, 4:2:0, 10 bits: as the encoder was told.
  uint8_t box[4] = {0x81, (uint8_t)(profile << 5 | (level & 31)), (uint8_t)(tier << 7 | 0x40 | 0x08 | 0x04), 0};
  NSMutableData *d = [NSMutableData dataWithBytes:box length:4];
  [d appendBytes:obus length:n];
  return d;
}

// ---- SVT-AV1, a picture at a time

typedef struct {
  EbComponentType *svt;
  int w, h;
  uint16_t *y, *u, *v;                                        // planar 4:2:0, 10 bits in the low end of each 16
  CMFormatDescriptionRef format;
} Encoder;
enum { TICKS = 1000000 };

static void encoder_free(Encoder *e) {
  if (e->svt) svt_av1_enc_deinit(e->svt), svt_av1_enc_deinit_handle(e->svt);
  if (e->format) CFRelease(e->format);
  free(e->y), free(e->u), free(e->v);
  *e = (Encoder){};
}
static void unsaid(void *of, SvtAv1LogLevel level, const char *tag, const char *format, va_list args) { (void)of, (void)level, (void)tag, (void)format, (void)args; }
static const char *encoder_new(Encoder *e, int w, int h, double fps) {
  *e = (Encoder){.w = w, .h = h};
  svt_av1_set_log_callback(unsaid, NULL);
  EbSvtAv1EncConfiguration how = {};
  EbComponentType *svt = NULL;
  if (svt_av1_enc_init_handle(&svt, &how) != EB_ErrorNone || !svt) return "init_handle";
  char width[16], height[16], rate[16], key[16];
  snprintf(width, sizeof width, "%d", w), snprintf(height, sizeof height, "%d", h), snprintf(rate, sizeof rate, "%d", (int)round(fps * 1000));
  snprintf(key, sizeof key, "%d", MAX(1, (int)(fps * 2)));
  // A phone's: quick (preset 9; 10 and up are, SVT-AV1 says, for tools, with artefacts), tuned for the eye rather than PSNR, a key picture every 2 seconds.
  const char *const all[][2] = {{"width", width}, {"height", height}, {"fps-num", rate}, {"fps-denom", "1000"}, {"preset", "9"}, {"tune", "0"}, {"crf", "35"}, {"keyint", key}, {"input-depth", "10"},
                                {"color-primaries", "bt709"}, {"transfer-characteristics", "bt709"}, {"matrix-coefficients", "bt709"}, {"color-range", "studio"}};
  for (size_t i = 0; i < sizeof all / sizeof *all; i++)
    if (svt_av1_enc_parse_parameter(&how, all[i][0], all[i][1]) != EB_ErrorNone) return svt_av1_enc_deinit_handle(svt), "parameter";
  if (svt_av1_enc_set_parameter(svt, &how) != EB_ErrorNone) return svt_av1_enc_deinit_handle(svt), "set_parameter";
  if (svt_av1_enc_init(svt) != EB_ErrorNone) return svt_av1_enc_deinit_handle(svt), "init";
  e->svt = svt;
  size_t n = (size_t)w * h;
  e->y = aza_alloc(n * 2), e->u = aza_alloc(n / 2), e->v = aza_alloc(n / 2);
  EbBufferHeaderType *head = NULL;
  if (svt_av1_enc_stream_header(svt, &head) != EB_ErrorNone || !head) return "stream_header";
  NSDictionary *more = @{(id)kCMFormatDescriptionExtension_SampleDescriptionExtensionAtoms: @{@"av1C": av1c(head->p_buffer, head->n_filled_len)},
                         (id)kCMFormatDescriptionExtension_ColorPrimaries: (id)kCMFormatDescriptionColorPrimaries_ITU_R_709_2,
                         (id)kCMFormatDescriptionExtension_TransferFunction: (id)kCMFormatDescriptionTransferFunction_ITU_R_709_2,
                         (id)kCMFormatDescriptionExtension_YCbCrMatrix: (id)kCMFormatDescriptionYCbCrMatrix_ITU_R_709_2};
  svt_av1_enc_stream_header_release(head);
  return CMVideoFormatDescriptionCreate(NULL, kCMVideoCodecType_AV1, w, h, (__bridge CFDictionaryRef)more, &e->format) ? "format" : NULL;
}

static bool encoder_send(Encoder *e, CVPixelBufferRef p, CMTime at) {
  int w = e->w, h = e->h, cw = w / 2, ch = h / 2;
  if (!p || CVPixelBufferGetPixelFormatType(p) != kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange || CVPixelBufferGetPlaneCount(p) != 2) return false;
  if ((int)CVPixelBufferGetWidthOfPlane(p, 0) < w || (int)CVPixelBufferGetHeightOfPlane(p, 0) < h || (int)CVPixelBufferGetWidthOfPlane(p, 1) < cw || (int)CVPixelBufferGetHeightOfPlane(p, 1) < ch) return false;
  if (CVPixelBufferLockBaseAddress(p, kCVPixelBufferLock_ReadOnly)) return false;
  size_t ys = CVPixelBufferGetBytesPerRowOfPlane(p, 0) / 2, cs = CVPixelBufferGetBytesPerRowOfPlane(p, 1) / 2;
  const uint16_t *yp = CVPixelBufferGetBaseAddressOfPlane(p, 0), *cp = CVPixelBufferGetBaseAddressOfPlane(p, 1);
  // Each sample is in the high 10 of its 16; the encoder wants them in the low ones, and the two colours apart.
  if (yp && cp) {
    for (int r = 0; r < h; r++) {
      const uint16_t *from = yp + r * ys;
      uint16_t *to = e->y + (size_t)r * w;
      int i = 0;
      for (; i + 16 <= w; i += 16) vst1q_u16(to + i, vshrq_n_u16(vld1q_u16(from + i), 6)), vst1q_u16(to + i + 8, vshrq_n_u16(vld1q_u16(from + i + 8), 6));
      for (; i < w; i++) to[i] = from[i] >> 6;
    }
    for (int r = 0; r < ch; r++) {
      const uint16_t *from = cp + r * cs;
      uint16_t *u = e->u + (size_t)r * cw, *v = e->v + (size_t)r * cw;
      int i = 0;
      for (; i + 8 <= cw; i += 8) {
        uint16x8x2_t c = vld2q_u16(from + i * 2);
        vst1q_u16(u + i, vshrq_n_u16(c.val[0], 6)), vst1q_u16(v + i, vshrq_n_u16(c.val[1], 6));
      }
      for (; i < cw; i++) u[i] = from[i * 2] >> 6, v[i] = from[i * 2 + 1] >> 6;
    }
  }
  CVPixelBufferUnlockBaseAddress(p, kCVPixelBufferLock_ReadOnly);
  if (!yp || !cp) return false;
  EbSvtIOFormat io = {.luma = (uint8_t *)e->y, .cb = (uint8_t *)e->u, .cr = (uint8_t *)e->v, .y_stride = (uint32_t)w, .cr_stride = (uint32_t)cw, .cb_stride = (uint32_t)cw};
  EbBufferHeaderType b = {.size = sizeof b, .p_buffer = (uint8_t *)&io, .n_filled_len = (uint32_t)w * h * 3, .pic_type = EB_AV1_INVALID_PICTURE,
                          .pts = CMTimeConvertScale(at, TICKS, kCMTimeRoundingMethod_RoundHalfAwayFromZero).value};
  EbErrorType r = svt_av1_enc_send_picture(e->svt, &b);
  return r == EB_ErrorNone || r == EB_NoErrorFrameSkipped;
}

static CMSampleBufferRef sample_of(const Encoder *e, const EbBufferHeaderType *p, CMTime lasts) CF_RETURNS_RETAINED;
static CMSampleBufferRef sample_of(const Encoder *e, const EbBufferHeaderType *p, CMTime lasts) {
  CMBlockBufferRef block = NULL;
  CMSampleBufferRef s = NULL;
  size_t n = p->n_filled_len;
  if (CMBlockBufferCreateWithMemoryBlock(NULL, NULL, n, NULL, NULL, 0, n, 0, &block)) return NULL;
  CMTime at = CMTimeMake(p->pts, TICKS);
  bool ok = !CMBlockBufferReplaceDataBytes(p->p_buffer, block, 0, n) &&
            !CMSampleBufferCreateReady(NULL, block, e->format, 1, 1, &(CMSampleTimingInfo){lasts, at, at}, 1, &n, &s);
  CFRelease(block);
  if (!ok) return NULL;
  if (p->pic_type != EB_AV1_KEY_PICTURE && p->pic_type != EB_AV1_INTRA_ONLY_PICTURE) {
    CFArrayRef about = CMSampleBufferGetSampleAttachmentsArray(s, true);
    if (about && CFArrayGetCount(about)) CFDictionarySetValue((CFMutableDictionaryRef)CFArrayGetValueAtIndex(about, 0), kCMSampleAttachmentKey_NotSync, kCFBooleanTrue);
  }
  return s;
}
// The next picture that is ready: 1, 0 none yet, -1 all of them were, -2 it broke. `wait`: no more are sent, so there will be one.
static int encoder_take(Encoder *e, bool wait, CMTime lasts, CMSampleBufferRef *out) {
  EbBufferHeaderType *p = NULL;
  *out = NULL;
  EbErrorType r = svt_av1_enc_get_packet(e->svt, &p, wait);
  if (r == EB_NoErrorEmptyQueue) return wait ? -1 : 0;
  if (r != EB_ErrorNone || !p) return -2;
  bool last = p->flags & EB_BUFFERFLAG_EOS;
  int got = last ? -1 : 1;
  if (p->n_filled_len) *out = sample_of(e, p, lasts), got = *out ? got : -2;
  svt_av1_enc_release_out_buffer(&p);
  return got;
}

bool film_make(const char *path, const char *to, int *out_w, int *out_h, bool (*goes_on)(void *, double), void *of, char problem[static 256]) {
#define GIVE_UP(...) do { snprintf(problem, 256, __VA_ARGS__); return false; } while (0)
  @autoreleasepool {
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

    // Decoded upright and to size by AVFoundation's own compositor, which also takes HDR to the SDR that is written in the stream.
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
    AVAssetReaderVideoCompositionOutput *pictures = [AVAssetReaderVideoCompositionOutput
        assetReaderVideoCompositionOutputWithVideoTracks:@[track] videoSettings:@{(id)kCVPixelBufferPixelFormatTypeKey: @(kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange)}];
    pictures.videoComposition = composed;
    pictures.alwaysCopiesSampleData = NO;
    if (!reader || ![reader canAddOutput:pictures]) GIVE_UP("it can't be read");
    [reader addOutput:pictures];

    unlink(to);
    AVAssetWriter *writer = [AVAssetWriter assetWriterWithURL:[NSURL fileURLWithFileSystemRepresentation:to isDirectory:NO relativeToURL:nil] fileType:AVFileTypeMPEG4 error:&why];
    if (!writer) GIVE_UP("no file to write");
    writer.shouldOptimizeForNetworkUse = YES;                 // its index first: it can be played while it still arrives
    AVAssetReaderTrackOutput *heard = nil;
    AVAssetWriterInput *hear = nil;
    if (sound) {
      heard = [AVAssetReaderTrackOutput assetReaderTrackOutputWithTrack:sound outputSettings:nil];
      heard.alwaysCopiesSampleData = NO;
      if (!sound.formatDescriptions.count || ![reader canAddOutput:heard]) GIVE_UP("its sound can't be read");
      [reader addOutput:heard];
      hear = [AVAssetWriterInput assetWriterInputWithMediaType:AVMediaTypeAudio outputSettings:nil sourceFormatHint:(__bridge CMFormatDescriptionRef)sound.formatDescriptions.firstObject];
      if (![writer canAddInput:hear]) GIVE_UP("its sound doesn't go into an MP4");
    }
    __block Encoder e;
    const char *broke = encoder_new(&e, w, h, rate);
    AVAssetWriterInput *see = broke ? nil : [AVAssetWriterInput assetWriterInputWithMediaType:AVMediaTypeVideo outputSettings:nil sourceFormatHint:e.format];
    if (broke || ![writer canAddInput:see]) {
      encoder_free(&e);
      GIVE_UP("encoder: %s", broke ?: "MP4 won't take AV1");
    }
    see.mediaTimeScale = writer.movieTimeScale = scale;       // else each picture's end is rounded to the writer's own 600 a second
    [writer addInput:see];
    if (hear) [writer addInput:hear];
    if (![reader startReading] || ![writer startWriting]) {
      encoder_free(&e);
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
    __block bool ended = false, sent_all = false, any = false;
    __block const char *what = NULL;
    [see requestMediaDataWhenReadyOnQueue:dispatch_queue_create("film.pictures", haste) usingBlock:^{
      while (!ended && see.readyForMoreMediaData) @autoreleasepool {
        CMSampleBufferRef made;
        int got = encoder_take(&e, sent_all, each, &made);
        if (made) {
          if (![see appendSampleBuffer:made]) what = "the file broke off";
          CFRelease(made);
        }
        if (got == -2) what = "the encoder broke off";
        if (!got) {                                           // it wants more first
          CMSampleBufferRef s = [pictures copyNextSampleBuffer];
          if (s) {
            CMTime at = CMSampleBufferGetPresentationTimeStamp(s);
            if (!CMTIME_IS_NUMERIC(at) || !encoder_send(&e, CMSampleBufferGetImageBuffer(s), at)) what = "a picture couldn't be read";
            any = true;
            if (goes_on && !goes_on(of, fmin(.99, CMTimeGetSeconds(at) / lasts))) what = "given up";
            CFRelease(s);
          } else if (!any) what = "there is no video in it";
          else {
            EbBufferHeaderType end = {.size = sizeof end, .flags = EB_BUFFERFLAG_EOS, .pic_type = EB_AV1_INVALID_PICTURE};
            if (svt_av1_enc_send_picture(e.svt, &end) != EB_ErrorNone) what = "the encoder broke off";
            sent_all = true;
          }
        }
        if (what || got == -1) {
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
    encoder_free(&e);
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
#endif
