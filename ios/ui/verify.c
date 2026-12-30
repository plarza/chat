// Verifying: asked, asking, a code to show and one to read, seven emoji, and how it ended. The steps of one sheet, as high as the tallest of them: a picture above, one title, what it means
// under it, and what can be done at the foot, each always in the same place. What goes fades where it stands, then what comes takes its place; what is in both stays.
//
// What says yes to another device is dead for a moment after it appears, and so is what says no where something else stood there before: a second touch meant for that does nothing.
#include "sheet.h"
#include "yours.h"
#include <stdio.h>
#include <stdlib.h>

enum { VER_CLOSE = IN_VERIFY, VER_DO = IN_VERIFY + 4, VER_ELSE, VER_READ };
static const float SETTLES = 1.024f, ART = 232;               // seconds; how high the picture's place is

// ---- a step, as it is drawn: copied, for it is still seen while the next one is there already
typedef enum { ART_SIGN, ART_FACE, ART_CODE, ART_EMOJI, ART_NUMBERS } Art;
typedef struct {
  TrustStep step;
  Art art;
  AzIcon sign;
  bool good, waits;                                           // good: it ended well; waits: what can be done only after a moment
  char title[256], text[512], first[96], second[96];          // first: the button; second: the other way, words alone
  char name[128], face[256];
  typeof(((Trust *)0)->emoji) emoji;
  int emoji_count, numbers[3];
} Step;
static Step now, was;
static Spring in = {1, 1, 0}, pops = {1, 1, 0};               // in: from `was` to `now`; pops: the sign of what went well
static TrustStep from;                                        // what was done before it waits, or before it ended
static uint64_t turn, opens;
static double since;
static bool up;
static struct { int side, length; uint64_t of; uint8_t dark[QR_SIDE * QR_SIDE]; } code;

static AzIcon sign_of(const char *device) {                   // by what they are usually called
  static const struct { const char *part; AzIcon icon; } kinds[] = {{"ipad", AZ_TABLET}, {"tablet", AZ_TABLET}, {"phone", AZ_SMARTPHONE}, {"android", AZ_SMARTPHONE}, {"pixel", AZ_SMARTPHONE}, {"galaxy", AZ_SMARTPHONE}, {"mobile", AZ_SMARTPHONE}};
  for (size_t i = 0; i < sizeof kinds / sizeof *kinds; i++)
    if (strcasestr(device, kinds[i].part)) return kinds[i].icon;
  return AZ_LAPTOP;
}
static void face_of(Step *s) {                                // from the chat you have with them
  Section all[4];
  for (int i = 0, n = rooms_sections(NULL, all); i < n; i++)
    for (int k = 0; k < all[i].count; k++) {
      const Chat *c = all[i].rooms[k];
      if (!c->with || strcmp(short_name(c->with), s->name)) continue;
      if (c->face) az_copy_text(s->face, sizeof s->face, c->face);
      return;
    }
}
static void says(Step *s, Art art, AzIcon sign, const char *title, const char *text, const char *first, const char *second) {
  s->art = art, s->sign = sign;
  az_copy_text(s->title, sizeof s->title, title), az_copy_text(s->text, sizeof s->text, text);
  az_copy_text(s->first, sizeof s->first, first ? first : ""), az_copy_text(s->second, sizeof s->second, second ? second : "");
}
static Step step_of(const Trust *t) {
  Step s = {.step = t->step, .emoji_count = t->emoji_count};
  memcpy(s.emoji, t->emoji, sizeof s.emoji), memcpy(s.numbers, t->numbers, sizeof s.numbers);
  az_copy_text(s.name, sizeof s.name, t->asker);
  bool person = t->person, theirs = *t->asker;                // theirs: it began over there
  const char *who = t->asker;
  Art art = person ? ART_FACE : ART_SIGN;
  AzIcon device = theirs ? sign_of(who) : AZ_MONITOR_SMARTPHONE;
  if (person) face_of(&s);
  switch (t->step) {
  case TRUST_ASKED:
    s.waits = true;
    if (person) says(&s, art, device, say("Verify %s?", who), "You both compare a few emoji, so that you know who you’re writing to. It’s best done in person or on a call.", "Continue", "Ignore");
    else says(&s, art, device, say("Is %s yours?", who), "Continue only if you’re signing in on it now: it will be able to read your encrypted messages.", "Continue", "Ignore");
    break;
  case TRUST_ASKING: says(&s, ART_SIGN, device, "Open Chat on your other device", "Accept the request there, and this goes on by itself.", NULL, NULL); break;
  case TRUST_READY:
    if (t->qr_length) says(&s, ART_CODE, AZ_QR, person ? say("Let %s scan this", who) : "Scan this with your other device", person ? "Or scan the code on their screen with this iPhone." : "Or scan the code on its screen with this iPhone.", person ? "Scan their code" : "Scan its code", "Compare emoji instead");
    else says(&s, art, device, person ? say("Make sure it’s %s", who) : "Make sure it’s your device", person ? "When nobody is in between, you both see the same emoji." : "When nobody is in between, both devices show the same emoji.", "Compare emoji", person ? "Scan their code instead" : "Scan its code instead");
    break;
  case TRUST_EMOJI:
    s.waits = true;
    says(&s, ART_EMOJI, AZ_NONE, "Do these match?", person ? say("%s should see the same emoji in the same order.", who) : "Your other device should show the same emoji in the same order.", "They match", "They don’t match");
    break;
  case TRUST_NUMBERS:
    s.waits = true;
    says(&s, ART_NUMBERS, AZ_NONE, "Do these numbers match?", person ? say("%s should see the same three numbers.", who) : "Your other device should show the same three numbers.", "They match", "They don’t match");
    break;
  case TRUST_SCANNED:
    s.waits = true;
    says(&s, art, AZ_QR, person ? say("Did %s just scan this?", who) : "Did you just scan this?", person ? "Somebody read the code on this screen. Confirm only if they say that it worked." : "Something read the code on this screen. Confirm only if your other device says that it worked.", person ? "Yes, it was them" : "Yes, it was me", person ? "It wasn’t them" : "It wasn’t me");
    break;
  case TRUST_DONE:
    s.good = true;
    says(&s, ART_SIGN, AZ_BADGE_CHECK, "Verified", person ? say("You’re writing to the real %s. You’ll be told if that ever changes.", who) : theirs ? say("%s can now read your encrypted messages.", who) : "This iPhone can now read your encrypted messages.", "Done", NULL);
    break;
  case TRUST_CANCELLED: says(&s, ART_SIGN, AZ_SHIELD, "Verification stopped", theirs ? say("Nothing changed. You can start again from %s.", person ? "their profile" : "the other device") : "Nothing changed.", theirs ? "Close" : "Try again", NULL); break;
  case TRUST_LATE: says(&s, ART_SIGN, AZ_CLOCK, "Nobody answered", theirs ? "Nothing changed." : "Open Chat on your other device first, then try again.", theirs ? "Close" : "Try again", NULL); break;
  case TRUST_DIFFERS:
    says(&s, ART_SIGN, AZ_SHIELD_ALERT, from == TRUST_EMOJI || from == TRUST_NUMBERS ? "They didn’t match" : "Not verified", person ? "Nothing was verified. Somebody may be in between, so try again in person." : "Nothing was verified. Look through your devices in Settings for one that isn’t yours.", "Close", NULL);
    break;
  case TRUST_FAILED: says(&s, ART_SIGN, AZ_SHIELD_ALERT, "That didn’t work", "Nothing changed. Check that both devices are online.", theirs ? "Close" : "Try again", NULL); break;
  default:                                                    // it waits for the other one. What was compared stays to be seen: they may still be looking at theirs
    if (from == TRUST_EMOJI || from == TRUST_NUMBERS) says(&s, from == TRUST_EMOJI ? ART_EMOJI : ART_NUMBERS, AZ_NONE, person ? say("Waiting for %s", who) : theirs ? say("Confirm on %s", who) : "Confirm on your other device", person ? "They have to say that these match, too." : "Say there that these match, too.", NULL, NULL);
    else if (from == TRUST_SCANNED) says(&s, art, device, "Almost done", say("%s is finishing.", theirs ? who : "Your other device"), NULL, NULL);
    else if (from == TRUST_READY) says(&s, art, device, person ? say("Waiting for %s", who) : theirs ? say("Continue on %s", who) : "Continue on your other device", person ? "They have to choose to compare emoji, too." : "If it asks how, choose to compare emoji.", NULL, NULL);
    else says(&s, art, device, person ? say("Waiting for %s", who) : "Keep both devices open", "The next step comes by itself.", NULL, NULL);
  }
  return s;
}

// ---- the code: only the theme's two furthest colours, always dark on light: not every camera reads the other way
static void read_code(const Trust *t) {
  if (!t->qr_length || (code.of == t->turn && code.length == t->qr_length)) return;
  code.of = t->turn;
  code.length = t->qr_length;
  code.side = qr_make(t->qr, t->qr_length, code.dark);
}
static void code_draw(float x, float y, float size, float a) {
  if (!code.side) return;
  Color light = theme.dark ? theme.fg : theme.main, dark = theme.dark ? BLACK : theme.fg;
  float each = floorf((size - 28) / code.side * 3) / 3, all = each * code.side, x0 = roundf((x + (size - all) / 2) * 3) / 3, y0 = roundf((y + (size - all) / 2) * 3) / 3;
  az_fill((Rect){x, y, size, size}, CORNER, fade(light, a));
  for (int j = 0; j < code.side; j++)
    for (int i = 0, begins = -1; i <= code.side; i++) {
      bool on = i < code.side && code.dark[j * code.side + i];
      if (on && begins < 0) begins = i;
      if (!on && begins >= 0) az_fill((Rect){x0 + begins * each, y0 + j * each, (i - begins) * each, each}, 0, fade(dark, a)), begins = -1;
    }
}

// ---- drawn
static bool same_art(const Step *a, const Step *b) {          // it stays, whatever is said under it
  if (a->art != b->art) return false;
  return a->art == ART_FACE || a->art == ART_CODE || (a->art == ART_SIGN ? a->sign == b->sign : a->art == ART_EMOJI ? !memcmp(a->emoji, b->emoji, sizeof a->emoji) : !memcmp(a->numbers, b->numbers, sizeof a->numbers));
}
static void art_draw(const Step *s, float w, float y, float high, float a, bool live) {
  float mid = w / 2, m = y + high / 2;
  if (a <= .004f) return;
  switch (s->art) {
  case ART_SIGN: {
    float size = minf(112, high) * (s->good ? pops.at : 1);
    az_fill((Rect){mid - size / 2, m - size / 2, size, size}, size / 2, fade(s->good ? RGB(theme.dark ? 0x30d158 : 0x34c759) : sheet_card(), a));
    az_icon(s->good ? AZ_CHECK : s->sign, mid, m, size * (s->good ? .46f : .43f), fade(s->good ? WHITE : theme.fg, a));
    break;
  }
  case ART_FACE: {
    float size = minf(112, high);
    avatar((Rect){mid - size / 2, m - size / 2, size, size}, *s->face ? s->face : NULL, s->name, s->name, a);
    break;
  }
  case ART_CODE:
    code_draw(mid - high / 2, y, high, a);
    if (live) az_hot((Rect){mid - high / 2, y, high, high}, VER_READ, 100, "Verification QR code");
    break;
  case ART_EMOJI: {                                           // rows of four, the last centred under them
    float cell = minf(84, (w - 32) / 4), size = minf(48, high * .2f), row = high / 2 - 8, name = minf(sized(13), maxf(row - size - 14, 12));
    for (int i = 0; i < s->emoji_count; i++) {
      int line = i / 4, in_line = s->emoji_count - line * 4 > 4 ? 4 : s->emoji_count - line * 4;
      float x = mid + (i % 4 - (in_line - 1) / 2.f) * cell, top = y + 8 + line * row + (row - size - 10 - name) / 2;
      kit_emoji(s->emoji[i].symbol, x, top + size / 2, size, a);
      TextStyle u = {.size = name, .weight = 400, .color = fade(theme.muted, a), .flags = TEXT_CENTER};
      while (u.size > 9 && az_text_width(s->emoji[i].name, u) > cell - 4) u.size -= .5f;
      u.max = cell - 2;
      az_text(x, top + size + 8 + name * .95f, s->emoji[i].name, u);
      if (live) az_hot((Rect){x - cell / 2, top - 4, cell, row - 4}, VER_READ, i, say("%d, %s", i + 1, s->emoji[i].name));
    }
    break;
  }
  case ART_NUMBERS: {
    float wide = minf(104, (w - 32 - 2 * 12) / 3), tall = minf(80, high);
    for (int i = 0; i < 3; i++) {
      Rect r = {mid + (i - 1) * (wide + 12) - wide / 2, m - tall / 2, wide, tall};
      TextStyle u = {.size = minf(sized(28), wide * .3f), .weight = 600, .color = fade(theme.fg, a), .flags = TEXT_CENTER | TEXT_DIGITS};
      az_fill(r, 20, fade(sheet_card(), a));
      az_text(r.x + wide / 2, m + u.size * .355f, say("%d", s->numbers[i]), u);
    }
    if (live) az_hot((Rect){mid - wide * 1.5f - 12, m - tall / 2, wide * 3 + 24, tall}, VER_READ, 102, say("%d  %d  %d", s->numbers[0], s->numbers[1], s->numbers[2]));
  }
  }
}
static float words_draw(const Step *s, float w, float y, float k, float a, bool live) {   // k: smaller than usual, where there is little room
  float side = 28, wide = w - 2 * side, top = y;
  y += sheet_words(side, y, wide, s->title, 22 * k, 700, fade(theme.fg, a)) + 8 * k;
  y += sheet_words(side, y, wide, s->text, 17 * k, 400, fade(theme.muted, a));
  if (live) az_hot((Rect){side, top, wide, y - top}, VER_READ, 101, say("%s. %s", s->title, s->text));   // to be read out: touched, it does nothing
  return y - top;
}
static float line_high(void) { return maxf(BAR, sized(17) + 24); }   // of the words under the button
static float foot_high(void) { return sheet_pill_high() + 4 + line_high() + 4; }
static void foot_draw(float w, float y, float k, bool live) { // `y`: where it begins. The button's ground stays where both steps have one
  float side = MARGIN + 12, high = sheet_pill_high(), wide = w - 2 * side, gone = clampf(1 - 2 * k, 0, 1), come = clampf(2 * k - 1, 0, 1);
  bool settled = !now.waits || az_time() - since > SETTLES, can = live && settled, other = live && (settled || now.step == TRUST_ASKED);   // nothing stood where it can be ignored
  float ready = !now.waits ? 1 : clampf((float)(az_time() - since - SETTLES) / az_feels[AZ_FEEL_QUICK].seconds + 1, 0, 1);   // it lights up as it can be touched
  if (now.waits && ready < 1) az_more();
  float ground = *now.first && *was.first ? 1 : *now.first ? come : *was.first ? gone : 0, pressed = can ? az_press(VER_DO, 0) : 0, small = high * .03f * (can ? az_sprung(VER_DO, 0) : 0);
  if (ground > 0) {
    Rect at = {side + small, y + small, wide - 2 * small, high - 2 * small};
    az_fill(at, at.h / 2, fade(theme.accent, ground * mixf(.4f, 1, mixf(*was.first ? 1 : ready, ready, k))));
    if (pressed > .004f) az_fill(at, at.h / 2, fade(theme.accent_fg, .12f * pressed));
  }
  for (int i = 0; i < 2; i++) {
    const Step *s = i ? &now : &was;
    float a = i ? come : gone;
    if (a <= 0) continue;
    TextStyle t = {.size = sized(17), .weight = 600, .color = fade(theme.accent_fg, a * (i ? mixf(.7f, 1, ready) : 1)), .flags = TEXT_CENTER};
    while (t.size > 13 && az_text_width(s->first, t) > wide - 32) t.size -= .5f;
    if (*s->first) az_text(w / 2, y + high / 2 + t.size * .355f, s->first, t);
    t = (TextStyle){.size = sized(17), .weight = 400, .color = fade(theme.accent, a * (i ? mixf(.4f, 1, now.step == TRUST_ASKED ? 1 : ready) * (1 - .5f * (other ? az_press(VER_ELSE, 0) : 0)) : 1)), .flags = TEXT_CENTER};
    while (t.size > 13 && az_text_width(s->second, t) > wide) t.size -= .5f;
    if (*s->second) az_text(w / 2, y + high + 4 + line_high() / 2 + t.size * .355f, s->second, t);
  }
  if (!live || come < .5f) return;
  if (*now.first && can) az_hot((Rect){side, y, wide, high}, VER_DO, 0, now.first);
  if (*now.second && other) az_hot((Rect){side, y + high + 4, wide, line_high()}, VER_ELSE, 0, now.second);
}
static float words_most(float w) { return sheet_words(0, 0, w - 56, "Title", 22, 700, (Color){}) + 8 + 3 * roundf(sized(17) * 1.3f); }   // a title of one line, and three under it
static float high(void *of, float w) { return SHEET_HEAD + ART + 24 + words_most(w) + 24 + foot_high(); }   // the same for every step, so that none of them moves it
static void draw(void *of, float w, float h, Rect safe) {
  sheet_begin(w, h);
  float k = clampf(in.at, 0, 1), gone = clampf(1 - 2 * k, 0, 1), come = clampf(2 * k - 1, 0, 1), below = h - safe.y - safe.h, foot = h - below - foot_high();
  bool live = (uint64_t)(uintptr_t)of == opens && up;
  // Where a phone is low or the text large, the picture is smaller first; then the words can be moved.
  static const float LEAST = 112;
  float room = foot - SHEET_HEAD - 24 - 16, fit = 1, said, y = SHEET_HEAD;
  while ((said = maxf(words_draw(&now, w, 0, fit, 0, false), k < 1 ? words_draw(&was, w, 0, fit, 0, false) : 0)) > room - LEAST && fit > .76f) fit -= .04f;
  float art = clampf(room - (fit < 1 ? said : maxf(said, words_most(w))), LEAST, ART);
  static AzScroll scroll;
  float over = maxf(art + 24 + said + 16 - (foot - SHEET_HEAD), 0);
  y -= scroll.at;
  az_clip_soft((Rect){0, SHEET_HEAD - 8, w, foot - SHEET_HEAD + 8}, scroll.at);
  if (same_art(&was, &now)) art_draw(&now, w, y, art, 1, live);
  else art_draw(&was, w, y, art, gone, false), art_draw(&now, w, y, art, come, live && come > .5f);
  words_draw(&was, w, y + art + 24, fit, gone, false);
  words_draw(&now, w, y + art + 24, fit, come, live && come > .5f);
  az_unclip();
  az_scroll_area(&scroll, (Rect){0, SHEET_HEAD - 8, w, foot - SHEET_HEAD + 8}, over);
  if (over > scroll.at) az_wash_out((Rect){0, foot - 32, w, 32}, 4, sheet_ground(), clampf((over - scroll.at) / 16, 0, 1), true);
  foot_draw(w, foot, k, live);
  sheet_bar(w, NULL, 0, 0, scroll.at, VER_CLOSE);
}

// ==== what is done =================================================================================

static void leaves(void *of), gone(void *of);
static void rises(void) {
  over_away();                                                // a photo that fills the screen would lie over it
  az_hand_ends();
  az_type_end();
  write_focus(false);
  up = true;
  opens++;
  since = az_time();
  az_sheet_open((AzSheetPage){.name = "Verification", .draw = draw, .high = high, .back = leaves, .gone = gone, .of = (void *)(uintptr_t)opens});
}
static void stops(void *of, bool yes) {
  if (yes) trust_end();
  else if (trust()->step != TRUST_NONE && !up) rises();       // it comes back as it was, and goes on to wherever it is by now
}
// Leaving it ends it on the other device too: that is asked, if it wasn't a button that said so. The sheet goes with the finger all the same, and comes back if it is to go on.
static bool sure;
static void leaves(void *of) {
  if ((uint64_t)(uintptr_t)of != opens || !up) return;
  up = false;
  if (sure || !trust_goes() || trust()->step == TRUST_ASKED || you()->are != YOU_READY) return trust_end();
  az_ask(&(AzAsk){.title = "Stop verifying?", .text = "Your other device is told, and nothing is verified.", .yes = "Stop", .no = "Go on", .red = true, .did = stops});
}
static void gone(void *of) {
  if ((uint64_t)(uintptr_t)of != opens || up) return;
  code.of = 0, code.length = code.side = 0;
  aza_wipe(code.dark, sizeof code.dark);
}
static void closes(void) {
  sure = true;
  az_sheet_close();
  sure = false;
}

static void scanned(void *of, const void *bytes, size_t length) {
  if (bytes) trust_scan(bytes, length);
}
static void scans(void) { host_scan(scanned, NULL); }
static void act(AzHot h, float x, float y) {
  const Trust *t = trust();
  if (h.what == VER_CLOSE) return az_sheet_close();
  if ((h.what != VER_DO && h.what != VER_ELSE) || !up) return;
  bool first = h.what == VER_DO;
  if (now.step != t->step || (now.waits && az_time() - since < SETTLES && (first || t->step != TRUST_ASKED))) return;
  switch (t->step) {
  case TRUST_ASKED:
    if (first) return trust_accept();
    break;
  case TRUST_READY: return first == !!t->qr_length ? scans() : trust_emoji();
  case TRUST_EMOJI:
  case TRUST_NUMBERS: return trust_matches(first);
  case TRUST_SCANNED: return trust_scanned(first);
  case TRUST_CANCELLED:
  case TRUST_LATE:
  case TRUST_FAILED:
    if (!*t->asker) return trust_ask();
    break;
  default: break;
  }
  closes();
}
static void takes(const Trust *t) {                           // what it is at now
  turn = t->turn;
  if (t->step != TRUST_WAITS && t->step != TRUST_DIFFERS) from = TRUST_NONE;
  else if (now.step != TRUST_WAITS && now.step != t->step) from = now.step;
  Step next = step_of(t);
  read_code(t);
  if (next.step == now.step && !strcmp(next.title, now.title) && same_art(&next, &now) && !strcmp(next.first, now.first)) return (void)(now = next);
  if (next.good) pops = (Spring){.6f, 1, 0};
  was = now, now = next;
  since = az_time();
  in = (Spring){0, 1, 0};
}
static bool step(float dt, double t) {
  if (!up) return false;
  if (trust()->step == TRUST_NONE) return closes(), true;     // the account ended, or it was ended somewhere else
  if (trust()->turn != turn) takes(trust());
  bool moves = az_moves(&in, dt, AZ_FEEL_ROW);
  if (in.at > .5f) moves |= az_moves(&pops, dt, AZ_FEEL_LIVELY);
  return moves;
}
static void shows(void) {
  if (up) return;
  from = TRUST_NONE;
  now = step_of(trust()), was = now, turn = trust()->turn;
  read_code(trust());
  in = pops = (Spring){1, 1, 0};
  rises();
}
void open_verification(void) {
  if (trust()->step == TRUST_NONE) trust_ask();
  else shows();
}
void verify_start(void) {
  trust_shows = shows;
  ui_part(&(Part){.from = IN_VERIFY, .act = act, .step = step});
}
