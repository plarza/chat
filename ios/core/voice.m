// Voice messages: one plays at a time, one is recorded.
//
// What is seen of it, where it stands and whether it goes, is a few numbers and the clock, read with the lock in any frame. The system's sound has a thread of its own
// here (`its`), for it may take its time, and has been seen to never answer; it is told what to do and only ever says that it is through, or was cut off. Nothing is
// asked of it with the lock held.
#import <AVFoundation/AVFoundation.h>
#import <MediaPlayer/MediaPlayer.h>
#if TARGET_OS_IPHONE
#import <UIKit/UIKit.h>
#endif
#define Rect AzRect
#include "make.h"
#include "media.h"
#include "voice.h"
#undef Rect
#include <Accelerate/Accelerate.h>
#include <unistd.h>
asm(".linker_option \"-framework\", \"MediaPlayer\"");
asm(".linker_option \"-framework\", \"AudioToolbox\"");

static dispatch_queue_t its(void) {
  static dispatch_queue_t q;
  static dispatch_once_t once;
  dispatch_once(&once, ^{ q = dispatch_queue_create("voice", dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_USER_INITIATED, 0)); });
  return q;
}
static double clock_now(void) { return aza_ticks_ms() / 1e3; }

// ==== Ogg ==========================================================================================

enum { RATE = 48000, FRAME = 960, PACKETS = 50 };             // 20 ms a packet, a second a page
struct Ogg {
  FILE *f;
  AudioConverterRef opus;
  float part[FRAME];
  int in_part, given;
  bool ends, broke;
  uint32_t serial, page, before;                              // before: what comes out ahead of the first sound, to be skipped
  int64_t heard, written;                                     // samples in; samples in the packets that came out
  uint8_t body[PACKETS * 1280], sizes[256];
  int length, size_count, packets;
};
static uint32_t ogg_sum(const uint8_t *p, size_t n, uint32_t c) {
  static uint32_t table[256];
  static dispatch_once_t once;
  dispatch_once(&once, ^{
    for (uint32_t i = 0; i < 256; i++) {
      uint32_t r = i << 24;
      for (int k = 0; k < 8; k++) r = r << 1 ^ (r >> 31 ? 0x04c11db7 : 0);
      table[i] = r;
    }
  });
  while (n--) c = c << 8 ^ table[c >> 24 ^ *p++];
  return c;
}
static void ogg_page(Ogg *o, int flags, int64_t at) {
  uint8_t h[27] = {'O', 'g', 'g', 'S', 0, (uint8_t)flags};
  aza_put_le64(h + 6, (uint64_t)at), aza_put_le32(h + 14, o->serial), aza_put_le32(h + 18, o->page++);
  h[26] = (uint8_t)o->size_count;
  uint32_t sum = ogg_sum(o->body, (size_t)o->length, ogg_sum(o->sizes, (size_t)o->size_count, ogg_sum(h, sizeof h, 0)));
  aza_put_le32(h + 22, sum);
  o->broke |= fwrite(h, 1, sizeof h, o->f) != sizeof h || fwrite(o->sizes, 1, (size_t)o->size_count, o->f) != (size_t)o->size_count ||
              fwrite(o->body, 1, (size_t)o->length, o->f) != (size_t)o->length;
  o->length = o->size_count = o->packets = 0;
}
static void ogg_packet(Ogg *o, const uint8_t *p, int n) {
  if (o->size_count + n / 255 + 1 > 255 || o->length + n > (int)sizeof o->body) ogg_page(o, 0, o->written);
  memcpy(o->body + o->length, p, (size_t)n), o->length += n;
  for (int left = n;; left -= 255) {
    o->sizes[o->size_count++] = (uint8_t)MIN(left, 255);
    if (left < 255) break;
  }
  o->packets++;
}
static OSStatus ogg_feeds(AudioConverterRef c, UInt32 *count, AudioBufferList *out, AudioStreamPacketDescription **d, void *of) {
  (void)c, (void)d;
  Ogg *o = of;
  if (o->given) return *count = 0, o->ends ? noErr : 'wait';   // no error and nothing: that was all of it
  o->given = 1;
  *count = FRAME;
  out->mBuffers[0] = (AudioBuffer){1, sizeof o->part, o->part};
  return noErr;
}
static bool ogg_drain(Ogg *o) {                               // true: a packet came out
  uint8_t p[1280];
  AudioBufferList list = {1, {{1, sizeof p, p}}};
  AudioStreamPacketDescription d = {};
  UInt32 n = 1;
  OSStatus r = AudioConverterFillComplexBuffer(o->opus, ogg_feeds, o, &n, &list, &d);
  if (r && r != 'wait') return o->broke = true, false;
  int size = (int)(d.mDataByteSize ?: list.mBuffers[0].mDataByteSize);
  if (!n || size <= 0) return false;
  if (o->packets == PACKETS) ogg_page(o, 0, o->written);      // not sooner: the last page is told apart from the others
  ogg_packet(o, p, size);
  o->written += FRAME;
  return true;
}
Ogg *ogg_new(const char *path) {
  Ogg *o = AZA_NEW(Ogg);
  AudioStreamBasicDescription in = {.mSampleRate = RATE, .mFormatID = kAudioFormatLinearPCM, .mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked,
                                    .mBytesPerPacket = 4, .mFramesPerPacket = 1, .mBytesPerFrame = 4, .mChannelsPerFrame = 1, .mBitsPerChannel = 32},
                              out = {.mSampleRate = RATE, .mFormatID = kAudioFormatOpus, .mFramesPerPacket = FRAME, .mChannelsPerFrame = 1};
  if (AudioConverterNew(&in, &out, &o->opus) || !(o->f = fopen(path, "wb"))) {
    if (o->opus) AudioConverterDispose(o->opus);
    return free(o), NULL;
  }
  AudioConverterSetProperty(o->opus, kAudioConverterEncodeBitRate, sizeof(UInt32), &(UInt32){32000});
  AudioConverterPrimeInfo ahead = {};
  UInt32 size = sizeof ahead;
  o->before = !AudioConverterGetProperty(o->opus, kAudioConverterPrimeInfo, &size, &ahead) && ahead.leadingFrames ? ahead.leadingFrames : 312;   // 312: libopus's own
  aza_random(&o->serial, sizeof o->serial);
  uint8_t head[19] = {'O', 'p', 'u', 's', 'H', 'e', 'a', 'd', 1, 1, (uint8_t)o->before, (uint8_t)(o->before >> 8)};
  aza_put_le32(head + 12, RATE);
  ogg_packet(o, head, sizeof head), ogg_page(o, 2, 0);
  uint8_t tags[20] = {'O', 'p', 'u', 's', 'T', 'a', 'g', 's', 4, 0, 0, 0, 'c', 'h', 'a', 't'};
  ogg_packet(o, tags, sizeof tags), ogg_page(o, 0, 0);
  return o;
}
void ogg_hear(Ogg *o, const float *sound, int count) {
  o->heard += count;
  while (count > 0 && !o->broke) {
    int n = MIN(count, FRAME - o->in_part);
    memcpy(o->part + o->in_part, sound, (size_t)n * 4);
    o->in_part += n, sound += n, count -= n;
    if (o->in_part < FRAME) return;
    o->in_part = o->given = 0;
    while (ogg_drain(o) && !o->given) {}
  }
}
bool ogg_end(Ogg *o) {
  int64_t whole = o->heard + o->before;
  // Silence until all that was said has come out, then a last page that says how much of it counts.
  for (int most = 8; most-- && !o->broke && (o->in_part || o->written < whole);) {
    memset(o->part + o->in_part, 0, (size_t)(FRAME - o->in_part) * 4);
    o->in_part = o->given = 0;
    ogg_drain(o);
  }
  o->ends = true;
  bool ok = !o->broke && o->written >= whole;
  ogg_page(o, 4, MIN(whole, o->written));
  ok &= !o->broke && !fclose(o->f);
  AudioConverterDispose(o->opus);
  free(o);
  return ok;
}

// ==== playing ======================================================================================

static struct {
  char *source, *room, *event;
  MediaFile *file;
  bool playing, ready;
  double from, since, length;                                 // it stood at `from` when the clock said `since`
  float speed;
  unsigned turn;                                              // another number: another one plays, or none, and what comes of the last is too late
} v = {.speed = 1};
enum { LEFT = 64 };
static struct { uint64_t of; double part; } left[LEFT];       // where others were left
static int left_at;

static double at_now(void) {
  double at = v.from + (v.playing && v.ready ? (clock_now() - v.since) * v.speed : 0);
  return fmin(fmax(at, 0), v.length);
}
VoiceNow voice_now(void) { return (VoiceNow){v.source, v.playing, v.ready, at_now(), v.length, v.speed}; }
static double *left_of(const char *source, bool make) {
  uint64_t k = aza_hash(aza_str(source)) | 1;
  for (int i = 0; i < LEFT; i++)
    if (left[i].of == k) return &left[i].part;
  if (!make) return NULL;
  int i = left_at++ % LEFT;
  left[i].of = k;
  return &left[i].part;
}
double voice_left(const char *source) {
  if (v.source && source && !strcmp(v.source, source) && v.ready) return v.length > 0 ? at_now() / v.length : 0;
  double *p = source ? left_of(source, false) : NULL;
  return p ? *p : 0;
}

static void plays(void), rests(void), told(void);
static void says_end(unsigned turn);
@interface Voice : NSObject <AVAudioPlayerDelegate>
@end
static AVAudioPlayer *player;                                 // on `its`
static Voice *ear;
@implementation Voice
- (void)audioPlayerDidFinishPlaying:(AVAudioPlayer *)p successfully:(BOOL)ok {
  (void)ok;
  dispatch_async(its(), ^{
    if (p != player) return;
    az_lock();
    unsigned turn = v.turn;
    az_unlock();
    says_end(turn);
  });
}
#if TARGET_OS_IPHONE
static bool was_cut;                                          // with the lock: it played as something else came
- (void)cut:(NSNotification *)n {                             // a call, an alarm
  if (((AVAudioSessionDeactivationContext *)n.userInfo[AVAudioSessionDeactivationContextKey]).source != AVAudioSessionDeactivationSourceSystem) return;
  az_lock(), was_cut = v.playing, rests(), az_unlock(), az_wake();
}
- (void)over:(NSNotification *)n {
  bool again = ((AVAudioSessionResumptionContext *)n.userInfo[AVAudioSessionResumptionContextKey]).recommendation == AVAudioSessionResumptionRecommendationShouldResume;
  az_lock();
  if (was_cut && again && v.source) plays();
  was_cut = false;
  az_unlock();
  az_wake();
}
- (void)route:(NSNotification *)n {                           // the headphones were pulled out: not on to the whole room
  if ([n.userInfo[AVAudioSessionRouteChangeReasonKey] unsignedIntegerValue] != AVAudioSessionRouteChangeReasonOldDeviceUnavailable) return;
  az_lock(), rests(), az_unlock(), az_wake();
}
- (void)near:(NSNotification *)n {                            // held to the ear it speaks there
  (void)n;
  bool near = UIDevice.currentDevice.proximityState;
  dispatch_async(its(), ^{
    AVAudioSession *s = AVAudioSession.sharedInstance;
    NSString *to = s.currentRoute.outputs.firstObject.portType;
    bool own = [to isEqualToString:AVAudioSessionPortBuiltInSpeaker] || [to isEqualToString:AVAudioSessionPortBuiltInReceiver];
    if (!player.playing || !own) return;
    if (near) [s setCategory:AVAudioSessionCategoryPlayAndRecord mode:AVAudioSessionModeSpokenAudio options:0 error:NULL];
    else [s setCategory:AVAudioSessionCategoryPlayback mode:AVAudioSessionModeSpokenAudio options:0 error:NULL];
  });
}
#endif
@end

// The system's side of it: does what the numbers say. On `its`.
static void sounds(bool on, double at, float speed, unsigned turn) {
#if TARGET_OS_IPHONE
  static dispatch_once_t once;
  dispatch_once(&once, ^{
    NSNotificationCenter *c = NSNotificationCenter.defaultCenter;
    [c addObserver:ear selector:@selector(cut:) name:AVAudioSessionDidBecomeInactiveNotification object:nil];
    [c addObserver:ear selector:@selector(over:) name:AVAudioSessionResumptionRecommendationNotification object:nil];
    [c addObserver:ear selector:@selector(route:) name:AVAudioSessionRouteChangeNotification object:nil];
    [c addObserver:ear selector:@selector(near:) name:UIDeviceProximityStateDidChangeNotification object:nil];
  });
  if (on) {
    AVAudioSession *s = AVAudioSession.sharedInstance;
    if (![s.category isEqualToString:AVAudioSessionCategoryPlayAndRecord]) [s setCategory:AVAudioSessionCategoryPlayback mode:AVAudioSessionModeSpokenAudio options:0 error:NULL];
    [s setActive:YES error:NULL];
    player.rate = speed;
    player.currentTime = at;
    if (![player play]) says_end(turn);
  } else [player pause];
  dispatch_async(dispatch_get_main_queue(), ^{ UIDevice.currentDevice.proximityMonitoringEnabled = on; });
  az_lock();
  if (turn == v.turn && v.playing && on) v.since = clock_now();   // it began now, not when it was asked to
  az_unlock();
#else
  // On a Mac there are only tests, and they make no sound: the clock ends it.
  if (on) dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(fmax(0, player.duration - at) / speed * NSEC_PER_SEC)), its(), ^{ says_end(turn); });
#endif
}
static void hushed(void) {                                    // whoever played before may go on
  player = nil;
#if TARGET_OS_IPHONE
  [AVAudioSession.sharedInstance setActive:NO withOptions:AVAudioSessionSetActiveOptionNotifyOthersOnDeactivation error:NULL];
  [AVAudioSession.sharedInstance setCategory:AVAudioSessionCategoryAmbient error:NULL];   // else a silent GIF would stop somebody's music
  dispatch_async(dispatch_get_main_queue(), ^{ UIDevice.currentDevice.proximityMonitoringEnabled = NO; });
#endif
}

static void plays(void) {                                     // with the lock, all of these
  if (v.ready && at_now() >= v.length - .05) v.from = 0;
  else v.from = at_now();
  v.playing = true, v.since = clock_now();
  if (!v.ready) return;
  unsigned turn = ++v.turn;
  double at = v.from;
  float speed = v.speed;
  dispatch_async(its(), ^{ sounds(true, at, speed, turn); });
  told();
}
static void rests(void) {
  if (!v.source) return;
  v.from = at_now(), v.playing = false;
  if (!v.ready) return;                                       // it is still on its way here, and is to come all the same
  unsigned turn = ++v.turn;
  dispatch_async(its(), ^{ sounds(false, 0, 1, turn); });
  told();
}
static void leaves(void) {                                    // another one, or none
  if (!v.source) return;
  if (v.ready && v.length > 0) *left_of(v.source, true) = at_now() >= v.length - .05 ? 0 : at_now() / v.length;
  media_file_drop(v.file);
  free(v.source), free(v.room), free(v.event);
  v = (typeof(v)){.speed = v.speed, .turn = v.turn + 1};
}

typedef struct { unsigned turn; MediaFile *file; } Came;
static void came(void *of, const char *problem, MediaFile *file) {
  Came c = *(Came *)of;
  free(of);
  if (c.turn != v.turn || !v.source) return media_file_drop(file);
  if (problem) return leaves(), told(), say_problem("Couldn’t download the voice message");
  v.file = file;
  NSString *path = @(media_file_path(file));
  dispatch_async(its(), ^{
    AVAudioPlayer *p = [[AVAudioPlayer alloc] initWithContentsOfURL:[NSURL fileURLWithPath:path] error:NULL];
    p.enableRate = YES;
    p.delegate = ear;
#if TARGET_OS_IPHONE
    [p prepareToPlay];                                        // on a Mac there are only tests, and this alone waits for its sound
#endif
    double lasts = p.duration;
    AVAudioPlayer *was = nil;
    az_lock();
    if (c.turn == v.turn && v.source) {
      if (lasts > 0) {
        was = player, player = p;
        double *part = left_of(v.source, false);
        v.length = lasts, v.ready = true, v.from = part ? *part * lasts : 0, v.since = clock_now();
        if (v.playing) plays();
      } else leaves(), told(), say_problem("This voice message can’t be played");
    }
    az_unlock();
    [was stop];
    az_wake();
  });
}
void voice_play(const char *source, const char *room, const char *event) {
  static bool once;
  if (!once) {
    once = true;
    ear = [Voice new];
    const char *kept = keep_text("voiceSpeed");
    float speed = kept ? strtof(kept, NULL) : 1;
    v.speed = speed >= .5f && speed <= 3 ? speed : 1;
  }
  if (voice_made().on) return;
  if (v.source && !strcmp(v.source, source)) {
    if (!v.playing) plays();
    return az_wake();
  }
  leaves();
  dispatch_async(its(), ^{ [player stop], player = nil; });
  v.source = strdup(source), v.room = room ? strdup(room) : NULL, v.event = event ? strdup(event) : NULL;
  v.playing = true;
  Came *c = AZA_NEW(Came);
  c->turn = v.turn;
  media_file(source, "voice.ogg", "audio/ogg", false, came, c);
  az_wake();
}
void voice_pause(void) { rests(), az_wake(); }
void voice_seek(const char *source, double part) {
  part = fmin(fmax(part, 0), 1);
  if (v.source && !strcmp(v.source, source) && v.ready) {
    v.from = part * v.length, v.since = clock_now();
    if (v.playing) {
      if (part < 1) plays();
      else rests(), v.from = v.length;
    } else told();
  } else *left_of(source, true) = part;
  az_wake();
}
void voice_speed(float by) {
  v.from = at_now(), v.since = clock_now(), v.speed = by;
  char s[16];
  snprintf(s, sizeof s, "%g", by);
  keep_set_text("voiceSpeed", s);
  if (v.playing && v.ready) plays();
  az_wake();
}

// The next one of that chat, from what is on this phone: the pages after it, a few of them.
static bool next_of(char **source, char **event) {
  if (!v.room || !v.event) return false;
  Talk *t = talk_open(v.room, TALK_ROOM, NULL);
  int64_t page;
  uint64_t key;
  bool found = false, past = false;
  if (talk_find(t, v.event, 0, &page, &key)) {
    int n = talk_pages(t), i = 0;
    while (i < n && talk_page(t, i) != page) i++;
    for (int most = 8; i < n && most-- && !found; i++) {
      int count = 0;
      const Line *const *lines = talk_lines(t, talk_page(t, i), &count);
      for (int k = 0; k < count && !found; k++) {
        const Item *it = lines[k]->kind == LINE_MESSAGE ? lines[k]->item : NULL;
        if (!it || !it->m.event) continue;
        if (!past) past = !strcmp(it->m.event, v.event);
        else if (it->m.said == SAID_VOICE && it->m.media.source) *source = strdup(it->m.media.source), *event = strdup(it->m.event), found = true;
      }
    }
  }
  talk_close(t);
  return found;
}
static void says_end(unsigned turn) {                         // on `its`
  bool over = false;
  az_lock();
  if (turn == v.turn && v.source && v.playing) {
    char *source = NULL, *event = NULL, *chat = v.room ? strdup(v.room) : NULL;
    bool more = next_of(&source, &event);
    v.from = 0, v.since = clock_now(), v.playing = false;     // heard to its end it stands at its beginning again
    leaves();
    if (more) *left_of(source, true) = 0, voice_play(source, chat, event);
    else over = true, told();
    free(source), free(event), free(chat);
  }
  az_unlock();
  if (over) hushed();
  az_wake();
}

// What the lock screen shows, and what can be done there.
static void told(void) {
#if TARGET_OS_IPHONE
  static dispatch_once_t once;
  dispatch_once(&once, ^{ dispatch_async(its(), ^{
    MPRemoteCommandCenter *c = MPRemoteCommandCenter.sharedCommandCenter;
    MPRemoteCommandHandlerStatus (^does)(void (^)(void)) = ^(void (^what)(void)) {
      az_lock();
      bool any = v.source;
      if (any) what();
      az_unlock();
      az_wake();
      return any ? MPRemoteCommandHandlerStatusSuccess : MPRemoteCommandHandlerStatusNoSuchContent;
    };
    void (^skip)(double) = ^(double by) { if (v.length > 0) voice_seek(v.source, (at_now() + by) / v.length); };
    c.skipForwardCommand.preferredIntervals = c.skipBackwardCommand.preferredIntervals = @[@15];
    c.changePlaybackRateCommand.supportedPlaybackRates = @[@1, @1.5, @2];
    [c.playCommand addTargetWithHandler:^(MPRemoteCommandEvent *e) { return (void)e, does(^{ plays(); }); }];
    [c.pauseCommand addTargetWithHandler:^(MPRemoteCommandEvent *e) { return (void)e, does(^{ rests(); }); }];
    [c.togglePlayPauseCommand addTargetWithHandler:^(MPRemoteCommandEvent *e) { return (void)e, does(^{ v.playing ? rests() : plays(); }); }];
    [c.skipForwardCommand addTargetWithHandler:^(MPRemoteCommandEvent *e) { return (void)e, does(^{ skip(15); }); }];
    [c.skipBackwardCommand addTargetWithHandler:^(MPRemoteCommandEvent *e) { return (void)e, does(^{ skip(-15); }); }];
    [c.changePlaybackPositionCommand addTargetWithHandler:^(MPRemoteCommandEvent *e) {
      double to = ((MPChangePlaybackPositionCommandEvent *)e).positionTime;
      return does(^{ if (v.length > 0) voice_seek(v.source, to / v.length); });
    }];
    [c.changePlaybackRateCommand addTargetWithHandler:^(MPRemoteCommandEvent *e) {
      float by = ((MPChangePlaybackRateCommandEvent *)e).playbackRate;
      return does(^{ voice_speed(by); });
    }];
  }); });
  NSDictionary *info = nil;
  if (v.source && v.ready) {
    const Chat *in = v.room ? room(v.room) : NULL;
    info = @{MPMediaItemPropertyTitle: @"Voice message", MPMediaItemPropertyArtist: @(in && in->name ? in->name : ""), MPMediaItemPropertyPlaybackDuration: @(v.length),
             MPNowPlayingInfoPropertyElapsedPlaybackTime: @(at_now()), MPNowPlayingInfoPropertyPlaybackRate: @(v.playing ? v.speed : 0), MPNowPlayingInfoPropertyDefaultPlaybackRate: @(v.speed)};
  }
  dispatch_async(its(), ^{ MPNowPlayingInfoCenter.defaultCenter.nowPlayingInfo = info; });
#endif
}

// ==== recording ====================================================================================

enum { STEP = RATE / 16, WAVE = 128 };                        // its loudness is taken sixteen times a second; so many of them go with it
static struct {
  bool on, refused;
  unsigned turn;
  double lasts;
  float loud;
  AZA_LIST(uint8_t) wave;
} m;                                                          // with the lock
static struct {
  Ogg *ogg;
  char path[1024];
  double sum;                                                 // of the squares of what was heard since the last step
  int count;
} r;                                                          // on `its`

VoiceMade voice_made(void) { return (VoiceMade){m.on, m.refused, m.lasts, m.loud, m.wave.items, (int)m.wave.count}; }

static void heard(const float *sound, int count) {            // on `its`
  if (!r.ogg) return;
  ogg_hear(r.ogg, sound, count);
  while (count > 0) {
    int n = MIN(count, STEP - r.count);
    float sum;
    vDSP_svesq(sound, 1, &sum, (vDSP_Length)n);
    r.sum += sum, r.count += n, sound += n, count -= n;
    if (r.count < STEP) return;
    // From silence at -50 dB to as loud as it gets, as an ear has it.
    double loud = fmin(fmax((10 * log10(r.sum / STEP + 1e-12) + 50) / 44, 0), 1);
    r.sum = r.count = 0;
    az_lock();
    if (m.on) {
      AZA_PUSH(&m.wave, (uint8_t)round(loud * 255));
      m.loud = (float)loud, m.lasts += 1 / 16.;
    }
    az_unlock();
    az_wake();
  }
}

#if TARGET_OS_IPHONE
static AVAudioEngine *mic;
static bool listens(void) {
  AVAudioSession *s = AVAudioSession.sharedInstance;
  if (![s setCategory:AVAudioSessionCategoryPlayAndRecord mode:AVAudioSessionModeDefault options:AVAudioSessionCategoryOptionAllowBluetoothHFP | AVAudioSessionCategoryOptionDefaultToSpeaker error:NULL] || ![s setActive:YES error:NULL]) return false;
  mic = [AVAudioEngine new];
  AVAudioInputNode *in = mic.inputNode;
  AVAudioFormat *has = [in outputFormatForBus:0], *want = [[AVAudioFormat alloc] initWithCommonFormat:AVAudioPCMFormatFloat32 sampleRate:RATE channels:1 interleaved:NO];
  if (has.sampleRate <= 0 || !has.channelCount) return false;
  AVAudioConverter *to = [[AVAudioConverter alloc] initFromFormat:has toFormat:want];
  bool ok = [in installTapOnBus:0 bufferSize:(AVAudioFrameCount)(has.sampleRate / 8) format:has error:NULL block:^(AVAudioPCMBuffer *b, AVAudioTime *at) {
    (void)at;
    AVAudioPCMBuffer *out = [[AVAudioPCMBuffer alloc] initWithPCMFormat:want frameCapacity:(AVAudioFrameCount)(b.frameLength * RATE / has.sampleRate) + 64];
    __block bool given = false;
    [to convertToBuffer:out error:NULL withInputFromBlock:^AVAudioBuffer *(AVAudioPacketCount n, AVAudioConverterInputStatus *is) {
      (void)n;
      *is = given ? AVAudioConverterInputStatus_NoDataNow : AVAudioConverterInputStatus_HaveData;
      given = true;
      return *is == AVAudioConverterInputStatus_HaveData ? b : nil;
    }];
    dispatch_async(its(), ^{ heard(out.floatChannelData[0], (int)out.frameLength); });
  }];
  return ok && [mic startAndReturnError:NULL];
}
static void listens_no_more(void) {
  [mic.inputNode removeTapOnBus:0];
  [mic stop];
  mic = nil;
  [AVAudioSession.sharedInstance setActive:NO withOptions:AVAudioSessionSetActiveOptionNotifyOthersOnDeactivation error:NULL];
  [AVAudioSession.sharedInstance setCategory:AVAudioSessionCategoryAmbient error:NULL];
}
#else
// On a Mac there are only tests: a made-up voice, never a microphone.
static dispatch_source_t mic;
static bool listens(void) {
  static int64_t at;
  at = 0;
  mic = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, its());
  dispatch_source_set_timer(mic, dispatch_time(DISPATCH_TIME_NOW, 0), NSEC_PER_SEC / 16, NSEC_PER_MSEC);
  dispatch_source_set_event_handler(mic, ^{
    float s[STEP];
    for (int i = 0; i < STEP; i++, at++) {
      double t = at / (double)RATE, word = fmax(0, sin(t * 5.1)) * (.6 + .4 * sin(t * 1.3));
      s[i] = (float)(.4 * word * (sin(2 * M_PI * 140 * t) + .5 * sin(2 * M_PI * 280 * t) + .3 * sin(2 * M_PI * 900 * t)) / 1.8);
    }
    heard(s, STEP);
  });
  dispatch_resume(mic);
  return true;
}
static void listens_no_more(void) {
  dispatch_source_cancel(mic);
  mic = nil;
}
#endif

static void records(unsigned turn) {                          // on `its`
  az_lock();
  bool still = m.on && m.turn == turn;
  az_unlock();
  if (!still) return;
  bool ok = file_place("attach", "voice.ogg", NULL, r.path) && (r.ogg = ogg_new(r.path)) && listens();
  r.sum = r.count = 0;
  if (ok) return;
  if (r.ogg) ogg_end(r.ogg), r.ogg = NULL;
  if (*r.path) file_gone(r.path);
  az_lock();
  if (m.turn == turn) m.on = false;
  say_problem("Couldn’t use the microphone");
  az_unlock();
  az_wake();
}
void voice_record(void) {
  if (m.on) return;
  rests();
  m.wave.count = 0;
  m.on = true, m.refused = false, m.lasts = 0, m.loud = 0;
  unsigned turn = ++m.turn;
#if TARGET_OS_IPHONE
  dispatch_async(its(), ^{ [AVAudioApplication requestRecordPermissionWithCompletionHandler:^(BOOL granted) {
    if (granted) return dispatch_async(its(), ^{ records(turn); });
    az_lock();
    if (m.turn == turn) m.on = false, m.refused = true;
    say_problem("Allow Chat to use the microphone in Settings");
    az_unlock();
    az_wake();
  }]; });
#else
  dispatch_async(its(), ^{ records(turn); });
#endif
  az_wake();
}
void voice_record_end(bool keep, void (*made)(void *of, Attachment *a), void *of) {
  bool was = m.on;
  m.on = false, m.loud = 0, m.turn++;
  dispatch_async(its(), ^{
    Attachment *a = NULL;
    if (was && r.ogg) {
      listens_no_more();
      int64_t samples = r.ogg->heard;
      bool whole = ogg_end(r.ogg);
      r.ogg = NULL;
      az_lock();
      if (keep && whole && samples >= RATE / 4) {             // shorter it was a slip of the finger
        // As many steps as a bubble shows, each as loud as its loudest moment, and all of it as loud as it gets: whoever speaks softly has a wave too.
        uint8_t wave[WAVE];
        int n = (int)MIN(m.wave.count, WAVE), most = 1;
        for (int i = 0; i < n; i++) {
          wave[i] = 0;
          for (size_t k = i * m.wave.count / n; k < (i + 1) * m.wave.count / n; k++) wave[i] = MAX(wave[i], m.wave.items[k]);
          most = MAX(most, wave[i]);
        }
        for (int i = 0; i < n; i++) wave[i] = (uint8_t)(wave[i] * 255 / most);
        a = attach_voice(r.path, samples * 1000 / RATE, wave, n);
      }
      az_unlock();
      file_gone(r.path);
      *r.path = 0;
    }
    az_lock();
    if (made) made(of, a);
    else if (a) attach_free(a);
    az_unlock();
    az_wake();
  });
}
