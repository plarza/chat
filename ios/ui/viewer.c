// A photo or a video over the whole screen. It grows out of its place in the conversation and goes back into it, wherever that is by then. Between the two it is a card
// (feel.h) whose cut is the picture itself: what the bubble cuts off comes in as it grows.
//
// It is looked at in the dark whatever the theme is, as everywhere: black and white here are the room's, not the app's.
#include "app.h"
#include "media.h"
#include "voice.h"
#include <TargetConditionals.h>
#include <stdio.h>
#include <stdlib.h>

enum { PICTURE = IN_VIEWER, GO_TO, SHARE, COPY, SAVE, SOUND, PLAY, LINE, AGAIN, MORE, AIR };
static const float BETWEEN = 24;                              // two pictures beside each other
static const float TWICE = .30f, NEAR = 44;                   // two touches are one, so soon and so near
static const float MOST = 4, STEP = 2.5f;                     // how large it gets, or as large as its file is; what two touches make it, or as large as fills the screen
static const float LETS = .75f;                               // pinched to less than this it is let go of
static const float LEAP = 10, LEAPS = .6f;                    // seconds two touches at a side go; and in which another touch goes on
static const float AWAY = 4;                                  // seconds until a video plays without anything over it

typedef struct { float z, x, y; } Look;                       // how many times as large as it fits, and where its middle is, from the screen's
static struct {
  bool on, going;
  Talk *talk;
  const Item **items;
  int count, at;
  const char *asked;                                          // round which picture the others were asked for last
  AzCard card;
  Rect from;
  AzCorners round;
  bool (*where)(void *of, const Item *i, Rect *r);
  void *of;
  Spring side;                                                // how far the pages are pulled aside
  Spring z, x, y;                                             // together, in this order: they move as one
  struct { int i; Look look; } last;                          // the one that goes off, as it was
  float raw_x, raw_y, raw_side;                               // where the hand is, beyond what gives
  struct { float z; Vec2 on; } pinch;
  bool pinched, caught, soon;
  bool chrome, chrome_was;
  Spring shown;
  double tapped, since;
  Vec2 tapped_at;
  // The video on the page that is seen
  AzFilm *film;
  MediaFile *file;
  bool failed, quiet, plays, scrubs, moved;
  double to;
  float fine;
  Rect line;
  float speed;                                                // stays while the viewer does, as `quiet` does
  bool fast;                                                  // twice as fast, for as long as it is held
  Spring fasts, leaps;
  struct { int way, by; double at; } leap;                    // the last: to which side, how far with those before it, when
  bool arriving;                                              // it was begun before all of it was here
  Rect air, air_told;                                         // where the button for a television is drawn, and what the host was told of that
  bool looks;                                                 // for one
  float foot;                                                 // where what stands at the foot begins
} v;
static float W, H;
static MediaFile *shared;                                     // what the share sheet still reads from: until the next

static const Message *now_(void) { return &v.items[v.at]->m; }
static const char *event_of(const Message *m) { return m->event ? m->event : m->txn; }
static const char *id_of(const Item *i) { return event_of(&i->m) ? event_of(&i->m) : i->id; }
static bool is_video(const Message *m) { return m->said == SAID_VIDEO; }
static const char *still_of(const Message *m) { return m->thumb.source ? m->thumb.source : is_video(m) ? NULL : m->media.source; }
static const char *whole_of(const Message *m) { return is_video(m) || !m->media.source ? NULL : say("whole:%s", m->media.source); }

// ---- where it is

static Vec2 size_of_(const Message *m) {
  Vec2 s = {m->media.w ? m->media.w : m->thumb.w, m->media.h ? m->media.h : m->thumb.h};
  const char *key = whole_of(m);
  if ((s.x < 1 || s.y < 1) && key) s = az_photo_size(key);
  if ((s.x < 1 || s.y < 1) && still_of(m)) s = az_photo_size(say("media:%s", still_of(m)));
  return s.x < 1 || s.y < 1 ? (Vec2){300, 200} : s;
}
static Vec2 fitted(const Message *m) {
  Vec2 s = size_of_(m);
  float k = minf(W / s.x, H / s.y);
  return (Vec2){s.x * k, s.y * k};
}
static float most_of(const Message *m) { return maxf(MOST, size_of_(m).x / maxf(fitted(m).x * 3, 1)); }   // 3: pixels a point
static Rect rect_of(const Message *m, Look l, float aside) {
  Vec2 f = fitted(m);
  return (Rect){W / 2 + l.x + aside - f.x * l.z / 2, H / 2 + l.y - f.y * l.z / 2, f.x * l.z, f.y * l.z};
}
static Vec2 bounds(float z) {                                 // so far its middle may be from the screen's
  Vec2 f = fitted(now_());
  return (Vec2){maxf(0, (f.x * z - W) / 2), maxf(0, (f.y * z - H) / 2)};
}
static float within(float v_, float most) { return clampf(v_, -most, most); }
static float gives(float raw, float most, float view) {
  float in = within(raw, most), past = raw - in;
  return in + copysignf(az_give(fabsf(past), view), past);
}
static void looks_at(float z, float x, float y) {             // goes there by itself, from any speed it has
  Vec2 b = bounds(z);
  v.z.to = z, v.x.to = within(x, b.x), v.y.to = within(y, b.y);
}
static bool zoomed(void) { return v.z.to > 1.01f; }
static bool settled(void) { return !v.going && v.card.in.at > .99f; }

// ---- the video

static void film_ends(void) {
  az_film_free(v.film), v.film = NULL;
  media_file_drop(v.file), v.file = NULL;
  v.failed = v.scrubs = v.fast = v.arriving = false;
  v.leap.way = 0;
}
static bool heard(void) { return (TARGET_OS_IPHONE || az_window()) && !v.quiet; }   // on a Mac there are only tests, and they make no sound
static void film_starts(bool again) {
  film_ends();
  const Message *m = now_();
  if (!is_video(m) || !m->media.source) return;
  v.file = media_film(m->media.source, m->file, "video/mp4", again);
  const char *key = media_film_key(v.file);
  v.arriving = !media_film_coming(v.file).whole;
  v.film = az_film(key, false, !heard());
  az_film_speed(v.film, v.speed);
  v.plays = true;
  if (heard()) voice_pause();
  az_film_play(v.film, true);
}
static void film_plays(bool on) {
  if (!v.film) return;
  v.plays = on, v.since = az_time();
  if (on && heard()) voice_pause();
  az_film_play(v.film, on);
}

// A television fetches it by itself, and can't from what the player here is handed piece by piece: once it is all here it goes on from the file.
static void film_from_file(void) {
  if (!v.film || !v.arriving || !media_film_coming(v.file).whole) return;
  double at = az_film_now(v.film).at;
  az_film_free(v.film);
  v.arriving = false;
  v.film = az_film(media_film_key(v.file), false, !heard());
  az_film_speed(v.film, v.speed);
  az_film_seek(v.film, at, true);
  az_film_play(v.film, v.plays);
}
static void film_leaps(int way) {
  AzFilmNow f = az_film_now(v.film);
  if (!(f.length > 0)) return;
  double t = az_time();
  v.leap.by = v.leap.way == way && t - v.leap.at < LEAPS ? v.leap.by + (int)LEAP : (int)LEAP;
  v.leap.way = way, v.leap.at = v.since = t;
  az_film_seek(v.film, fmin(fmax(f.at + way * LEAP, 0), f.length), false);
  if (v.plays) az_film_play(v.film, true);
  az_felt(AZ_TICK);
}

// What there is to choose of a video, in one list: how fast, and of what it has several.
static const float SPEEDS[] = {.5f, 1, 1.25f, 1.5f, 2};
enum { SPEEDS_N = sizeof SPEEDS / sizeof *SPEEDS, TRACKS = 16 };
static AzTracks tracks_of;
static bool sound_in_list;                                    // on a narrow screen a television's button stands in its place
static void sound_turns(void) {
  v.quiet = !v.quiet, az_film_quiet(v.film, !heard());
  if (heard() && v.plays) voice_pause();
}
static AzChoice track_at(int i) {
  char names[TRACKS][48];
  int on, n = az_film_tracks(v.film, tracks_of, names, TRACKS, &on), k = tracks_of == AZ_WORDS ? i - 1 : i;
  return (AzChoice){.icon = AZ_NONE, .title = k < 0 || k >= n ? "Off" : say("%s", names[k]), .ticked = k == on};
}
static void track_did(int i) { az_film_track(v.film, tracks_of, tracks_of == AZ_WORDS ? i - 1 : i); }
static int more_kind(int i) {                                 // of what stands after the speeds: 0 sounds, 1 words, 2 sound on and off, -1 nothing
  for (int k = 0; k < 3; k++)
    if ((k < 2 ? az_film_tracks(v.film, (AzTracks)k, NULL, 0, NULL) > 0 : sound_in_list) && !i--) return k;
  return -1;
}
static AzChoice more_at(int i) {
  if (i < SPEEDS_N) return (AzChoice){.icon = AZ_NONE, .title = SPEEDS[i] == 1 ? "Normal speed" : say("%g×", SPEEDS[i]), .ticked = SPEEDS[i] == v.speed};
  int k = more_kind(i - SPEEDS_N);
  if (k == 2) return (AzChoice){.icon = v.quiet ? AZ_LOUD : AZ_MUTE, .title = v.quiet ? "Sound on" : "Sound off"};
  char names[TRACKS][48];
  int on, n = az_film_tracks(v.film, k == 1 ? AZ_WORDS : AZ_SOUNDS, names, TRACKS, &on);
  return (AzChoice){.icon = k == 1 ? AZ_MESSAGE_SQUARE_TEXT : AZ_AUDIO_LINES, .title = say("%s: %s", k == 1 ? "Subtitles" : "Language", on >= 0 && on < n ? names[on] : "Off")};
}
static void opens_more(void);
static void more_did(int i) {
  if (i < SPEEDS_N) return v.speed = SPEEDS[i], az_film_speed(v.film, v.speed);
  int k = more_kind(i - SPEEDS_N);
  if (k == 2) sound_turns();
  if (k != 0 && k != 1) return;
  tracks_of = k ? AZ_WORDS : AZ_SOUNDS;
  open_choices(&(AzChoices){.title = k ? "Subtitles" : "Language", .count = (int)minf(az_film_tracks(v.film, tracks_of, NULL, 0, NULL), TRACKS) + k, .at = track_at, .did = track_did, .back = opens_more});
}
static void opens_more(void) {
  int n = SPEEDS_N;
  while (more_kind(n - SPEEDS_N) >= 0) n++;
  open_choices(&(AzChoices){.title = "Playback", .count = n, .at = more_at, .did = more_did});
}

// ---- which one

static void lets_go(void) {
  for (int i = 0; i < v.count; i++) aza_snap_drop(v.items[i]);
  free(v.items);
  v.items = NULL, v.count = 0;
}
// All pictures there are near the one that is seen: asked again as the last of them comes close.
static void asks_for_more(void) {
  const char *id = id_of(v.items[v.at]);
  if (v.asked && !strcmp(v.asked, id)) return;
  if (v.asked && v.at > 1 && v.at < v.count - 2) return;
  const Item **near;
  int at, n = talk_photos(v.talk, id, &near, &at);
  v.asked = id;
  if (n > 0 && at < n && !strcmp(id_of(near[at]), id)) {
    for (int i = 0; i < n; i++) aza_snap_hold(near[i]);
    aza_snap_hold(v.items[v.at]);                             // `id` is its
    const Item *was = v.items[v.at];
    lets_go();
    v.items = near, v.count = n, v.at = at;
    v.asked = id_of(near[at]);
    aza_snap_drop(was);
  } else free(near);
}
static void arrives(void) {                                   // another one is seen
  asks_for_more();
  v.soon = true;
  film_starts(false);
  v.since = az_time();
}
static void turns(int by) {
  v.last.i = by > 0 ? -1 : 1, v.last.look = (Look){v.z.at, v.x.at, v.y.at};   // from where the new one stands
  v.at += by;
  v.side.at += by * (W + BETWEEN);
  v.z = (Spring){1, 1, 0}, v.x = v.y = (Spring){};
  az_felt(AZ_TICK);
  arrives();
}
static void side_let_go(const AzHand *h) {
  float to = h->phase == AZ_UP ? az_rest(v.side.at, h->speed.x) : 0;
  int by = to < -W / 2 && v.at < v.count - 1 ? 1 : to > W / 2 && v.at > 0 ? -1 : 0;
  v.side.speed = h->phase == AZ_UP ? h->speed.x : 0;
  if (by) turns(by);
  v.side.to = 0;
}

// ---- in and out

static void shut(void) {
  if (!v.on) return;
  film_ends();
  lets_go();
  talk_close(v.talk);
  host_clock(true);
  if (v.air_told.w > 0) host_route_button(0, 0, 0, W, NULL);
  if (v.looks) host_routes(false);
  bool quiet = v.quiet;
  memset(&v, 0, sizeof v);
  v.quiet = quiet, v.speed = 1;
  ui_over(NULL);
  az_wake();
}
static void goes_back(void) {
  if (!v.on || v.going) return;
  v.going = true;
  if (v.film) az_film_play(v.film, false);
  az_card_back(&v.card);
  az_wake();
}

bool viewer_has(const char *event) { return v.on && !az_still && event && v.count && event_of(now_()) && !strcmp(event, event_of(now_())); }
bool viewer_out(const Message *m) { return m && viewer_has(event_of(m)); }

// ---- drawing

static void picture(const Message *m, Rect r, const AzPhoto *how) {
  AzPhoto p = *how;
  const char *still = still_of(m);
  p.blur = m->thumb.blur ? m->thumb.blur : m->media.blur;
  if (is_video(m)) {
    if (m == now_() && v.film && !az_film_now(v.film).elsewhere && az_film_draw(v.film, r, how)) return;
    if (!still) return (void)(p.blur ? az_photo("", r, &p) : false);
    p.small = say("still:%s", still);
    az_photo(say("media:%s", still), r, &p);
    return;
  }
  // The one the bubble has shown stands there until the file itself is here.
  if (still) p.small = say("media:%s", still);
  az_photo(whole_of(m) ? whole_of(m) : "", r, &p);
}

static const char *whose(const Message *m) { return m->name ? m->name : short_name(m->who); }
static const char *when_(const Message *m) {
  const char *at = moment_of(m->at);
  return v.count > 1 ? say("%s · %d of %d", at, v.at + 1, v.count) : at;
}
static void line_draws(float y, float a) {
  AzFilmNow f = az_film_now(v.film);
  double at = v.scrubs ? v.to : f.at;
  float up = az_raised(LINE, 0, v.scrubs), side = maxf(44, sized(12) * 3.4f), high = 4 + 4 * up;
  v.line = (Rect){MARGIN + side, y, W - 2 * (MARGIN + side), 44};
  Rect r = {v.line.x, y + 22 - high / 2, v.line.w, high};
  float part = f.length > 0 ? clampf((float)(at / f.length), 0, 1) : 0;
  az_fill(r, high / 2, fade(WHITE, .32f * a));
  if (part > 0) az_fill((Rect){r.x, r.y, maxf(high, r.w * part), high}, high / 2, fade(WHITE, a));
  float knob = 5 + 5 * up;
  az_fill((Rect){r.x + r.w * part - knob, y + 22 - knob, knob * 2, knob * 2}, knob, fade(WHITE, a));
  TextStyle t = {.size = sized(12), .weight = 500, .color = fade(WHITE, .85f * a), .flags = TEXT_DIGITS};
  az_text(MARGIN, y + 22 + t.size * .355f, lasts_of((int64_t)(at * 1000)), t);
  t.flags |= TEXT_RIGHT;
  if (f.length > 0) az_text(W - MARGIN, y + 22 + t.size * .355f, say("-%s", lasts_of((int64_t)(maxf(0, (float)(f.length - at)) * 1000))), t);
  if (up > .01f && v.fine < 1) {
    t.flags = TEXT_CENTER, t.color = fade(WHITE, up * a);
    az_text(W / 2, y - 6, v.fine > .4f ? "Half as fast" : v.fine > .2f ? "A quarter as fast" : "Frame by frame", t);
  }
  az_hot((Rect){MARGIN, y, W - 2 * MARGIN, 44}, LINE, 0, "Position");
}
static void chrome_draws(Rect safe, float a) {
  const Message *m = now_();
  bool video = is_video(m), can = a > .5f;
  AzMark mark = az_mark();
  float top = safe.y + 4, foot = H - safe.y - safe.h;
  az_gradient((Rect){0, 0, W, safe.y + 78}, 0, fade(BLACK, .55f * a), fade(BLACK, 0), 0, 1);
  float room = W - 2 * MARGIN;
  TextStyle name = {.size = sized(15), .weight = 600, .color = fade(WHITE, a), .flags = TEXT_CENTER, .max = room}, when = {.size = sized(12), .weight = 400, .color = fade(WHITE, .7f * a), .flags = TEXT_CENTER | TEXT_DIGITS, .max = room};
  az_text(W / 2, top + 19, m->name ? m->name : short_name(m->who), name);
  az_text(W / 2, top + 19 + sized(12) + 5, when_(m), when);
  if (m->event) az_glass_button(MARGIN + 22, top + 22, 22, AZ_MESSAGE_SQUARE_TEXT, 18, a, GO_TO, "Go to message");

  // From the foot up: what can be done with it, the video's line, what is written with it.
  Stands at_ = kit_stands(foot, foot);
  float y = H - foot - at_.over - 44, words = 0;
  TextStyle say_ = {.size = sized(15), .weight = 400, .color = fade(WHITE, a)};
  float step = roundf(say_.size * 1.35f);
  if (m->text && *m->text) words = minf(az_paragraph(MARGIN, 0, W - 2 * MARGIN, m->text, say_, step, false), 4 * step) + 12;
  float high = H - y + (video ? 48 : 0) + words + 24;
  az_gradient((Rect){0, H - high, W, high}, 0, fade(BLACK, 0), fade(BLACK, .6f * a), 0, 1);
  if (words > 0) az_paragraph_short(MARGIN, y - (video ? 48 : 0) - words, W - 2 * MARGIN, m->text, say_, step, 4);
  if (video && v.film) line_draws(y - 46, a);
  v.foot = H - high + 24;
  float x = at_.side + 22, m_ = y + 22;
  az_glass_button(x, m_, 22, AZ_SHARE, 18, a, SHARE, "Share");
  az_glass_button(W - x, m_, 22, AZ_DOWNLOAD, 18, a, SAVE, SAVES_IT);
  if (video) {
    // A television's button is only there where one is, and then the others stand closer, or, on a narrow screen, the sound goes into the list.
    bool air = v.film && host_route() && media_film_coming(v.file).whole;
    float apart = air ? 48 : 56, at = W - x - apart;
    sound_in_list = air && at - apart - 22 < W / 2 + 26;
    if (!sound_in_list) az_glass_button(at, m_, 22, v.quiet ? AZ_MUTE : AZ_LOUD, 18, a, SOUND, v.quiet ? "Sound on" : "Sound off"), at -= apart;
    if (air) {
      az_glass_button(at, m_, 22, AZ_AIRPLAY, 18, a, AIR, "AirPlay");
      if (can) v.air = (Rect){at - 22, y, 44, 44};
    }
    if (v.speed == 1) az_glass_button(x + 56, m_, 22, AZ_MORE, 18, a, MORE, "Playback");
    else {                                                    // what is unlike usual is seen
      Rect r = {x + 56 - 22, y, 44, 44};
      TextStyle by = {.size = 13, .weight = 650, .color = fade(WHITE, a * (1 - .3f * az_press(MORE, 0))), .flags = TEXT_CENTER | TEXT_DIGITS};
      az_panel(r, 22, a);
      az_text(x + 56, m_ + by.size * .355f, say("%g×", v.speed), by);
      az_hot(r, MORE, 0, say("Playback, %g times as fast", v.speed));
    }
    bool on = v.plays && !az_film_now(v.film).ended;
    float in = az_press(PLAY, 0);
    az_play_or_pause(on, W / 2, m_, 26 * (1 - .12f * in), fade(WHITE, a * (1 - .3f * in)));
    az_hot((Rect){W / 2 - 26, y, 52, 44}, PLAY, 0, on ? "Pause" : "Play");
  } else az_glass_button(W - x - 44 - 12, m_, 22, AZ_COPY, 18, a, COPY, "Copy");
  if (!can) az_unmark(mark);
}

// What a video says of itself while it plays: its words, that it is held to go faster, how far it leapt, and that it plays elsewhere.
static void film_says(Rect safe, float a) {
  AzFilmNow f = az_film_now(v.film);
  char words[512];
  float foot = mixf(H - maxf(H - safe.y - safe.h, 24), v.foot - 8, clampf(v.shown.at, 0, 1));
  if (az_film_words(v.film, words, sizeof words)) {
    float wide = minf(W - 2 * MARGIN - 24, 480), high = kit_words(0, 0, wide, words, 17, 600, (Color){}, true), widest = 0;
    for (const char *l = words; *l;) {                        // its ground is as wide as what is written on it
      char line[512];
      size_t n = strcspn(l, "\n");
      snprintf(line, sizeof line, "%.*s", (int)n, l);
      widest = maxf(widest, az_text_width(line, (TextStyle){.size = sized(17), .weight = 600}));
      l += n + (l[n] == '\n');
    }
    widest = minf(widest, wide);
    az_fill((Rect){(W - widest) / 2 - 12, foot - high - 12, widest + 24, high + 12}, 12, fade(BLACK, .6f * a));
    kit_words((W - wide) / 2, foot - high - 6, wide, words, 17, 600, fade(WHITE, a), true);
  }
  if (f.elsewhere) {
    az_icon(AZ_AIRPLAY, W / 2, H / 2 - 16, 36, fade(WHITE, a));
    az_text(W / 2, H / 2 + 28, "Playing on the television", (TextStyle){.size = sized(15), .weight = 600, .color = fade(WHITE, a), .flags = TEXT_CENTER});
  }
  float fast = clampf(v.fasts.at, 0, 1) * a, leap = clampf(v.leaps.at, 0, 1) * a;
  if (fast > .004f) {
    az_panel((Rect){W / 2 - 28, safe.y + 68, 56, 32}, 16, fast);
    az_text(W / 2, safe.y + 84 + 5, say("%g×", maxf(2, v.speed)), (TextStyle){.size = 15, .weight = 650, .color = fade(WHITE, fast), .flags = TEXT_CENTER});
  }
  if (leap > .004f) {
    float x = v.leap.way < 0 ? W / 6 : W * 5 / 6;
    x = clampf(x, MARGIN + 36, W - MARGIN - 36);
    az_panel((Rect){x - 36, H / 2 - 36, 72, 72}, 36, leap);
    az_icon(v.leap.way < 0 ? AZ_ROTATE_CCW : AZ_ROTATE_CW, x, H / 2 - 10, 22, fade(WHITE, leap));
    az_text(x, H / 2 + 18, say("%d s", v.leap.by), (TextStyle){.size = 13, .weight = 600, .color = fade(WHITE, leap), .flags = TEXT_CENTER | TEXT_DIGITS});
  }
}

// Those beside it are here before they are swiped to.
static void wants_beside(void) {
  if (!v.soon) return;
  v.soon = false;
  for (int d = -2; d <= 2; d++) {
    int i = v.at + d;
    if (!d || i < 0 || i >= v.count || !still_of(&v.items[i]->m)) continue;
    Vec2 f = fitted(&v.items[i]->m);
    az_photo_soon(say("media:%s", still_of(&v.items[i]->m)), f.x, f.y);
  }
}
static void draws(float w, float h, Rect safe) {
  if (W != w || H != h) W = w, H = h, looks_at(v.z.to, v.x.to, v.y.to);
  v.air = (Rect){};
  if (!v.on) return;
  AzMark mark = az_mark();
  if (!v.going) az_cover(false);
  wants_beside();
  const Message *m = now_();
  float in = clampf(v.card.in.at, 0, 1), away = az_card_away(&v.card, h), small = v.z.at < 1 ? clampf((1 - v.z.at) * 2, 0, 1) : 0;
  float dark = in * (1 - clampf(away * 2.5f, 0, 1) * .8f) * (1 - small * .8f);
  az_fill((Rect){0, 0, w, h}, 0, fade(BLACK, dark));

  // The one beside it, while it is pulled in or goes off.
  Look look = {v.z.at, v.x.at, v.y.at};
  for (int d = -1; d <= 1; d += 2) {
    int i = v.at + d;
    float aside = v.side.at + d * (W + BETWEEN);
    if (i < 0 || i >= v.count || fabsf(aside) >= W + BETWEEN || !settled()) continue;
    Look its = v.last.i == d ? v.last.look : (Look){1, 0, 0};
    picture(&v.items[i]->m, rect_of(&v.items[i]->m, its, aside), &(AzPhoto){.alpha = 1});
  }

  Rect p = rect_of(m, look, v.side.at), of = {};
  AzPhoto how = {.alpha = 1};
  if (az_still) how.alpha = in;
  else {
    // Under the finger that pulls it, and smaller the further it is pulled.
    float k = 1 - .40f * away;
    Rect r = {v.card.fx + v.card.x.at + k * (p.x - v.card.fx), v.card.fy + v.card.y.at + k * (p.y - v.card.fy), p.w * k, p.h * k};
    if (v.card.in.at < .9995f || v.card.tall.at < .9995f || v.going) {
      Rect to = v.from;
      bool there = v.where && v.where(v.of, v.items[v.at], &to);
      if (there) v.from = to;
      else if (v.going) to = (Rect){r.x + r.w * .1f, r.y + r.h * .1f, r.w * .8f, r.h * .8f}, how.alpha = in;   // its place isn't on the screen any more
      // Its place shows the middle of it: what is cut off there comes in.
      float fill = there || !v.going ? maxf(to.w / p.w, to.h / p.h) : 1, cw = there || !v.going ? to.w / (p.w * fill) : 1, ch = there || !v.going ? to.h / (p.h * fill) : 1;
      float a = v.card.in.at, b = v.card.tall.at;
      of = (Rect){mixf((1 - cw) / 2, 0, clampf(a, 0, 1)), mixf((1 - ch) / 2, 0, clampf(b, 0, 1)), mixf(cw, 1, clampf(a, 0, 1)), mixf(ch, 1, clampf(b, 0, 1))};
      r = (Rect){mixf(to.x, r.x, a), mixf(to.y, r.y, b), mixf(to.w, r.w, a), mixf(to.h, r.h, b)};
      float left = 1 - clampf(a, 0, 1);
      how.round = (AzCorners){v.round.tl * left, v.round.tr * left, v.round.br * left, v.round.bl * left};
    }
    p = r;
  }
  how.of = of;
  picture(m, p, &how);
  // What stands over it comes once all under it is dark, on its own time, and is gone before it leaves: it crosses nothing.
  float a = clampf(v.shown.at, 0, 1) * (v.going ? ease(v.card.in.at, .9f, 1) : 1) * (1 - clampf(away * 8, 0, 1)) * (1 - small);
  if (v.going) {                                              // what lies under it can be touched already
    if (a > .004f) chrome_draws(safe, a);
    return az_unmark(mark);
  }
  az_hot((Rect){0, 0, w, h}, PICTURE, 0, say("%s from %s, %s", is_video(m) ? "Video" : "Photo", whose(m), moment_of(m->at)));   // which of how many is its value
  const char *whole = whole_of(m);
  bool broke = is_video(m) ? v.failed : whole && az_photo_failed(whole);
  if (settled() && broke) {
    float wide = az_pill_wide("Try again", AZ_REFRESH_CW);
    az_pill((Rect){(w - wide) / 2, h / 2 - 22, wide, 44}, AZ_REFRESH_CW, "Try again", false, 1, AGAIN, 0);
  } else if (settled() && v.film && !az_film_now(v.film).ready) {   // how much of it is here
    MediaComing c = media_film_coming(v.file);
    if (!c.whole && c.length) kit_ring(w / 2, h / 2, 44, (float)((double)c.so_far / (double)c.length), 1);
  }
  if (a > .004f) chrome_draws(safe, a);
  else v.foot = H - maxf(h - safe.y - safe.h, 24);
  if (v.film && settled()) film_says(safe, in * (1 - clampf(away * 8, 0, 1)));
}

static void draw(float w, float h, Rect safe) {
  AzSkin was = az_skin;                                       // glass and signs over the dark, in a light theme too
  az_skin_set(NULL);
  az_skin.text = was.text;
  draws(w, h, safe);
  az_skin_set(&was);
}

static bool step(float dt, double t) {
  if (!v.on) return false;
  if (v.caught && !az_hand_down()) {                          // held for a moment on its way, and let go of there
    v.caught = false;
    v.side.to = 0;
    if (!v.pinched) looks_at(clampf(v.z.at, 1, most_of(now_())), v.x.at, v.y.at);
  }
  bool moving = az_card_step(&v.card, dt);
  if (!v.caught) {
    moving |= az_moves(&v.side, dt, AZ_FEEL_SHEET);
    for (Spring *s = &v.z; !v.pinched && s <= &v.y; s++) moving |= az_moves(s, dt, AZ_FEEL_ROW);   // z, x, y: one after the other
  }
  if (v.fast && !az_hand_down()) v.fast = false, az_film_speed(v.film, v.speed), v.since = t;
  v.fasts.to = v.fast;
  v.leaps.to = v.leap.way && t - v.leap.at < LEAPS;
  if (v.leaps.to > 0) az_wake_in((float)(LEAPS - (t - v.leap.at)) + .01f);
  moving |= az_moves(&v.fasts, dt, AZ_FEEL_QUICK), moving |= az_moves(&v.leaps, dt, AZ_FEEL_QUICK);
  if (az_choices_are_open()) v.since = t;
  if (v.looks != (v.film && !v.going)) v.looks = !v.looks, host_routes(v.looks);
  Rect air = v.going || az_choices_are_open() || az_card_away(&v.card, H) > .01f ? (Rect){} : v.air;
  if (memcmp(&air, &v.air_told, sizeof air)) v.air_told = air, host_route_button(air.x, air.y, air.w, W, film_from_file);
  if (v.film) {
    AzFilmNow f = az_film_now(v.film);
    if (f.failed || media_film_coming(v.file).problem) v.failed = true;
    // It plays with nothing over it once nobody has touched it for a while.
    if (v.chrome && v.plays && f.ready && !f.ended && !v.scrubs && !az_hand_down()) {
      if (t - v.since > AWAY) v.chrome = false;
      else az_wake_in((float)(AWAY - (t - v.since)) + .01f);
    }
    if (f.ended && !v.chrome && v.plays) v.chrome = true, v.plays = false;
  }
  v.shown.to = v.chrome && (v.card.in.at > .985f || v.shown.at > 0 || az_still);
  static bool clock = true;                                   // the phone's, over it: comes and goes with the rest
  if (clock != (v.chrome || v.going)) clock = v.chrome || v.going, host_clock(clock);
  moving |= az_moves(&v.shown, dt, AZ_FEEL_QUICK);
  if (v.going && !moving) return shut(), true;
  return moving;
}

// ---- a hand

static void pulls(const AzHand *h) {
  if (h->phase == AZ_TOUCH) v.caught = false;
  if (az_card_hand(&v.card, h, W, H)) goes_back();
}
static void sides(const AzHand *h) {
  if (h->phase == AZ_TOUCH) v.caught = false, v.raw_side = v.side.at;
  v.raw_side += h->dx;
  bool end = v.raw_side > 0 ? v.at == 0 : v.at == v.count - 1;
  v.side = (Spring){end ? copysignf(az_give(fabsf(v.raw_side), W), v.raw_side) : v.raw_side, 0, 0};
  v.side.to = v.side.at;                                      // it stays under the finger
  if (h->phase >= AZ_UP) side_let_go(h);
}
// Larger than the screen it is moved about; past its side the next one comes in.
static void pans(const AzHand *h) {
  if (h->phase == AZ_TOUCH) v.caught = false, v.raw_x = v.x.at + v.side.at, v.raw_y = v.y.at;
  v.raw_x += h->dx, v.raw_y += h->dy;
  Vec2 b = bounds(v.z.at);
  float past = v.raw_x - within(v.raw_x, b.x);
  bool end = past > 0 ? v.at == 0 : v.at == v.count - 1;
  v.side = (Spring){end ? 0 : past, end ? 0 : past, 0};
  float x = end ? gives(v.raw_x, b.x, W) : within(v.raw_x, b.x), y = gives(v.raw_y, b.y, H);
  v.x = (Spring){x, x, 0}, v.y = (Spring){y, y, 0};
  if (h->phase < AZ_UP) return;
  Vec2 speed = h->phase == AZ_UP ? h->speed : (Vec2){};
  if (v.side.at) {
    looks_at(v.z.at, v.x.at, v.y.at);
    return side_let_go(h);
  }
  v.x.speed = speed.x, v.y.speed = speed.y;
  looks_at(v.z.at, az_rest(x, speed.x), az_rest(y, speed.y));
}
static void scrubs(const AzHand *h) {
  if (!v.film) return;
  AzFilmNow f = az_film_now(v.film);
  if (h->phase == AZ_TOUCH) {
    v.scrubs = true, v.moved = false, v.to = f.at, v.fine = 1;
    az_film_play(v.film, false);
  }
  v.since = az_time();
  if (f.length > 0) {
    // The further the finger is from the line, the finer it goes, down to one picture after the other.
    float far = fabsf(h->y - (v.line.y + 22)), fine = far < 64 ? 1 : far < 128 ? .5f : far < 192 ? .25f : .125f;
    if (fine != v.fine) v.fine = fine, az_felt(AZ_TICK);
    v.moved |= hypotf(h->x - h->x0, h->y - h->y0) > 4;
    double was = v.to;
    if (v.moved) v.to += h->dx / maxf(v.line.w, 1) * f.length * fine;
    else if (h->phase == AZ_UP) v.to = (h->x - v.line.x) / maxf(v.line.w, 1) * f.length;   // touched: there
    v.to = fmin(fmax(v.to, 0), f.length);
    if (v.to != was) az_film_seek(v.film, v.to, true);
  }
  if (h->phase < AZ_UP) return;
  v.scrubs = false;
  if (v.plays) az_film_play(v.film, true);
}
static AzGrab grab(const AzHand *h) {
  if (!v.on || v.going) return NULL;
  if (h->on.what == LINE) return h->way == AZ_AT_ONCE ? scrubs : NULL;
  v.since = az_time();
  if (h->on.what != PICTURE) return NULL;
  if (h->way == AZ_AT_ONCE) {                                 // whatever is on its way stands still under a finger
    bool moves = fabsf(v.side.at) > .5f || fabsf(v.x.at - v.x.to) > .5f || fabsf(v.y.at - v.y.to) > .5f || fabsf(v.z.at - v.z.to) > .005f;
    if (moves) v.caught = true, v.side.speed = v.x.speed = v.y.speed = v.z.speed = 0, v.x.to = v.x.at, v.y.to = v.y.at;
    return NULL;
  }
  if (h->way > AZ_PULLED) return NULL;
  if (zoomed()) return pans;
  if (h->way == AZ_LEFTWARD || h->way == AZ_RIGHTWARD || fabsf(v.side.at) > .5f) return sides;
  return pulls;
}
static void pinch(AzPhase phase, float scale, float x, float y) {
  if (!v.on || v.going || !settled()) return;
  if (phase == AZ_TOUCH) {
    v.pinched = true, v.caught = false, v.side = (Spring){};
    v.pinch.z = v.z.at;
    v.pinch.on = (Vec2){(x - W / 2 - v.x.at) / v.z.at, (y - H / 2 - v.y.at) / v.z.at};
    v.chrome_was = v.chrome;
  }
  if (!v.pinched) return;
  float most = most_of(now_()), raw = v.pinch.z * scale;
  float z = raw > most ? most * sqrtf(raw / most) : raw < 1 ? 1 - (1 - raw) * LETS : raw;
  if (phase <= AZ_MOVE) {
    v.z = (Spring){z, z, 0}, v.x = (Spring){x - W / 2 - v.pinch.on.x * z, 0, 0}, v.y = (Spring){y - H / 2 - v.pinch.on.y * z, 0, 0};
    v.x.to = v.x.at, v.y.to = v.y.at;
    if (z > 1.01f && v.chrome && !is_video(now_())) v.chrome = false;
    return;
  }
  v.pinched = false;
  if (phase == AZ_UP && v.pinch.z <= 1.01f && raw < LETS) return goes_back();
  float to = clampf(z, 1, most);
  looks_at(to, x - W / 2 - v.pinch.on.x * to, y - H / 2 - v.pinch.on.y * to);
  if (to <= 1.01f && v.chrome_was) v.chrome = true;
}

static void shares(void *of, const char *problem, MediaFile *file) {
  (void)of;
  if (problem) return say_problem(problem);
  media_file_drop(shared), shared = file;
  host_share(media_file_path(file));
}
bool attachment_act(int what);                                // attachment.c: it has the range from 64 on
AzValue attachment_value(int what);
static void act(AzHot h, float x, float y) {
  if (attachment_act(h.what)) return;
  if (!v.on || v.going) return;
  const Message *m = now_();
  v.since = az_time();
  switch (h.what) {
  case PICTURE: {
    if (v.fast) break;                                        // it was held, and is let go of
    int side = !is_video(m) || !v.film ? 0 : x < W / 3 ? -1 : x > W * 2 / 3 ? 1 : 0;
    bool goes_on = side && v.leap.way == side && az_time() - v.leap.at < LEAPS;
    bool twice = az_time() - v.tapped < TWICE && hypotf(x - v.tapped_at.x, y - v.tapped_at.y) < NEAR;
    v.tapped = twice || goes_on ? 0 : az_time(), v.tapped_at = (Vec2){x, y};
    if (side && (twice || goes_on)) {                         // at a side of a video they go back and on, each further touch as far again
      if (!goes_on) v.chrome = v.chrome_was;
      film_leaps(side);
      break;
    }
    if (!twice) {                                             // it answers at once, and is taken back if another touch follows
      v.chrome_was = v.chrome, v.chrome = !v.chrome;
      break;
    }
    az_felt(AZ_TICK);
    if (zoomed()) {
      looks_at(1, 0, 0), v.chrome = true;
      break;
    }
    Vec2 f = fitted(m);
    float z = minf(maxf(STEP, maxf(W / f.x, H / f.y)), most_of(m));
    looks_at(z, x - W / 2 - (x - W / 2 - v.x.at) / v.z.at * z, y - H / 2 - (y - H / 2 - v.y.at) / v.z.at * z);
    v.chrome = false;
    break;
  }
  case GO_TO: {
    char *room_ = strdup(talk_room(v.talk)), *event = strdup(m->event);
    goes_back();
    if (!talk_root(v.talk)) go_chat(room_, event);
    free(room_), free(event);
    break;
  }
  case SHARE: media_file(m->media.source, m->file, is_video(m) ? "video/mp4" : NULL, false, shares, NULL); break;
  case COPY: host_copy_picture(m->media.source); break;
  case SAVE: host_save(m->media.source, is_video(m), m->file); break;
  case SOUND: sound_turns(); break;
  case MORE: opens_more(); break;
  case AIR: host_route_ask(); break;
  case PLAY: film_plays(!(v.plays && !az_film_now(v.film).ended)); break;
  case AGAIN:
    if (is_video(m)) film_starts(true);
    else media_again(whole_of(m));
    break;
  }
}
static AzValue value(int what, int n) {
  (void)n;
  AzValue out = {};
  if (what == PICTURE) {                                      // the next and the one before, as a finger that swipes goes to
    if (!v.on || v.count < 2) return out;
    out.kind = AZ_SLIDER;
    az_copy_text(out.text, sizeof out.text, say("%s %d of %d", is_video(now_()) ? "Video" : "Photo", v.at + 1, v.count));
    return out;
  }
  if (what != LINE) return attachment_value(what);
  AzFilmNow f = az_film_now(v.film);
  out.kind = AZ_SLIDER;
  az_copy_text(out.text, sizeof out.text, say("%s of %s", lasts_of((int64_t)(f.at * 1000)), lasts_of((int64_t)(f.length * 1000))));
  return out;
}
static void nudge(int what, int n, int by) {
  (void)n;
  if (what == LINE && v.film) az_film_seek(v.film, fmin(fmax(az_film_now(v.film).at + by * LEAP, 0), az_film_now(v.film).length), true);
  if (what == PICTURE && settled() && v.at + by >= 0 && v.at + by < v.count) turns(by), v.side = (Spring){};
}
static bool hold(AzHot h) {
  if (h.what != PICTURE || !v.film || !settled() || !v.plays || az_film_now(v.film).ended || !az_film_now(v.film).ready) return false;
  v.fast = true;
  az_film_speed(v.film, maxf(2, v.speed));
  az_felt(AZ_TICK);
  return true;
}
static int actions(int what, int n, const char **names, int most) {
  if (what != PICTURE || !v.film || most < 2) return 0;
  names[0] = "10 seconds back", names[1] = "10 seconds on";
  return 2;
}
static void acted(int what, int n, int i) {
  if (what == PICTURE && v.film) film_leaps(i ? 1 : -1);
}
static uint64_t which(int what, int n) { return (void)what, (void)n, v.on && v.count ? aza_hash(aza_str(id_of(v.items[v.at]))) : 0; }

static bool key(int k) {                                      // to the next picture and the one before; a space stops a video and lets it go on
  if (k == 'l' || k == 'r') {
    int by = (k == 'r') != text_right ? 1 : -1;
    if (settled() && v.at + by >= 0 && v.at + by < v.count) turns(by), v.side.to = 0;
    return az_wake(), true;
  }
  if (k == ' ' && v.film) return film_plays(!v.plays), az_wake(), true;
  return false;
}
void open_viewer(Talk *t, const Item *i, Rect from, AzCorners round, bool (*where)(void *of, const Item *i, Rect *r), void *of) {
  if (!i || (i->m.said != SAID_IMAGE && i->m.said != SAID_VIDEO)) return;
  shut();
  az_type_end(), write_focus(false);                          // the keyboard goes as it opens
  v.on = true;
  const char *root = talk_root(t);
  v.talk = talk_open(talk_room(t), root ? TALK_THREAD : TALK_ROOM, root);
  v.items = malloc(sizeof *v.items);
  v.items[0] = aza_snap_hold(i), v.count = 1;
  v.from = from, v.round = round, v.where = where, v.of = of;
  v.z = (Spring){1, 1, 0};
  v.chrome = true;
  az_card_open(&v.card);
  ui_over(&(Over){.key = key, .name = "Photo", .draw = draw, .back = goes_back, .pinch = pinch, .light = true});
  arrives();
  az_wake();
}
void viewer_start(void) {
  ui_part(&(Part){.from = IN_VIEWER, .act = act, .hold = hold, .grab = grab, .which = which, .value = value, .nudge = nudge, .step = step, .actions = actions, .acted = acted});
  v.speed = 1;
  when_ended(shut);
}
