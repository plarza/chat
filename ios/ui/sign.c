// The first thing anybody sees: what this is, and one button. Where to is said small under it, and can be changed; then comes the web's own sign-in, or a name and a password where that is
// all the server has. What is typed stands in one card over the button, which the keyboard lifts.
#include "sheet.h"
#include "settings.h"
#include "editor.h"
#include <stdio.h>
#include <stdlib.h>

enum { SIGN_SERVER = IN_SIGN, SIGN_USER, SIGN_PASSWORD, SIGN_GO, SIGN_READ, SIGN_FORGET, SIGN_WHY };
static const char USUAL[] = "matrix.aza.network";
static const float SIDE = MARGIN + 12;

static char server[256], user[256], password[1024], asked[256];
static char again[256];                                       // whose session is over, once the fields are filled in for them
static char *problem;                                         // stays while it goes
static bool begun, goes, by_password;
static double since;                                          // it goes
static Spring more, place, wrong;                             // the two fields for a password; the one for the server; what went wrong

static const char *trimmed(char *room, size_t size, const char *s) {
  AzaStr t = aza_trim(aza_str(s));
  snprintf(room, size, "%.*s", AZA_ARG(t));
  return room;
}
static void says(const char *what) {
  wrong.to = what && *what;
  if (wrong.to) {
    free(problem);
    problem = strdup(what);
    az_felt(AZ_NO);
  }
  az_wake();
}
static void begin(void) {
  if (begun) return;
  begun = true;
  const char *last = keep_text("login.server");
  az_copy_text(server, sizeof server, last && *last ? last : USUAL);
}
// Somebody's session is over, and all that is theirs still here: their server and name stand there already. Another's can be written over them.
static void fills(void) {
  const char *id = you()->again ? you()->again : "", *at = you()->again_server;
  if (!strcmp(id, again)) return;
  az_copy_text(again, sizeof again, id);
  by_password = goes = false;
  more.to = place.to = 0;
  *user = 0;
  if (!*id) return;
  if (at && *at) {
    if (!strncmp(at, "https://", 8)) at += 8;                 // http:// stays: without it the server wouldn't be found
    size_t n = strlen(at);
    snprintf(server, sizeof server, "%.*s", (int)(n && at[n - 1] == '/' ? n - 1 : n), at);
  }
  az_copy_text(user, sizeof user, short_name(id));
}
static void forget(void) {
  aza_wipe(password, sizeof password);
  if (!az_typing()) az_text_changed("");
}

// ==== signing in ===================================================================================

static bool can(void) {
  char s[256];
  return !goes && you()->are != YOU_SIGNING_IN && *trimmed(s, sizeof s, server) && (!by_password || (*user && *password));
}
static void done(void *of, const char *why) {
  goes = false;
  says(why);                                                  // "": given up by hand, and there is nothing to say about that
}
static void found(void *of, const char *why, HowToSignIn how) {
  if (!goes || strcmp(asked, server)) return;                 // another server was typed meanwhile
  if (why) return done(NULL, why);
  if (how.oauth) return sign_in_web(done, NULL);
  goes = false;
  if (!how.password) return says(say("%s has no sign-in this app supports", asked));
  by_password = true;
  more.to = 1, place.to = 0;
  if (*user) az_type_as("sign.password", password, true, AZ_FIELD_PASSWORD);   // they are known: only that is missing
  else az_type_as("sign.user", user, false, AZ_FIELD_USER);
  az_wake();
}
static void go(void) {
  if (!can()) return;
  az_type_end();
  goes = true, since = az_time();
  says(NULL);
  if (by_password) {
    sign_in_password(user, password, done, NULL);
    return;
  }
  memcpy(asked, server, sizeof asked);
  char s[256];
  sign_in_find(trimmed(s, sizeof s, server), found, NULL);
}

static void server_typed(void) {                              // its field comes, in the place of what else is asked
  by_password = goes = false;
  place.to = 1, more.to = 0;
  says(NULL);
  az_type_as("sign.server", server, false, AZ_FIELD_WEB);
}
static void typed_server(const char *text, bool end) {
  if (strcmp(text, server)) {
    az_copy_text(server, sizeof server, text);
    keep_set_text("login.server", server);
    by_password = goes = false;                               // what was found out was about the other one
    more.to = 0;
    *user = 0;
    aza_wipe(password, sizeof password);
    says(NULL);
  }
  if (end && az_returned) go();
}
static void typed_user(const char *text, bool end) {
  az_copy_text(user, sizeof user, text);
  if (end && az_returned) az_type_as("sign.password", password, true, AZ_FIELD_PASSWORD);
}
static void typed_password(const char *text, bool end) {
  az_copy_text(password, sizeof password, text);
  if (end && az_returned) go();
}

// ==== drawn ========================================================================================

static float row_high(void) { return maxf(52, sized(17) + 32); }
static void field(Rect r, const char *id, const char *text, const char *hint, bool secret, bool first, float a, int what) {
  bool typing = az_typing_is(id), live = a > .9f && !goes;
  float x = r.x + SHEET_PAD, base = r.y + r.h / 2 + sized(17) * .355f;
  char dots[512];
  if (!first) az_fill((Rect){x, r.y, r.w - 2 * SHEET_PAD, .5f}, 0, fade(theme.line, a));
  if (typing) text = az_typed();
  if (secret && *text) {
    size_t n = 0;
    for (const char *c = text; *c && n < sizeof dots - 4; c++)
      if ((*c & 0xc0) != 0x80) memcpy(dots + n, "•", 3), n += 3;
    dots[n] = 0;
    text = dots;
  }
  TextStyle t = {.size = sized(17), .weight = 400, .color = fade(theme.fg, a * (goes ? .6f : 1)), .max = r.w - 2 * SHEET_PAD}, empty = t;
  empty.color = fade(theme.subtle, a);
  if (!*text) az_text(x, base, hint, empty);
  if (typing) az_field(x, base, text, t);
  else if (*text) az_text(x, base, text, t);
  if (live) az_hot(r, what, 0, hint);
}
// Words alone, to be touched: where to, and what there is no way back from.
static void quiet(float x, float y, float wide, float high, const char *grey, const char *does, Color c, bool can, float a, int what, const char *said) {
  if (a <= .004f) return;
  float dim = a * (can ? 1 - .5f * az_press(what, 0) : .4f);
  TextStyle t = {.size = sized(15), .weight = 400, .color = fade(theme.muted, dim)}, u = t;
  u.color = fade(c, dim), u.weight = 500;
  float gap = *grey ? sized(6) : 0, w = az_text_width(does, u), g = 0;
  while (t.size > 12 && (g = az_text_width(grey, t)) + gap + w > wide) t.size -= .5f, u.size = t.size, w = az_text_width(does, u);
  g = minf(g, wide - gap - w), t.max = g + 1;
  float from = x + (wide - g - gap - w) / 2, base = y + high / 2 + t.size * .355f;
  if (*grey) az_text(from, base, grey, t);
  az_text(from + g + gap, base, does, u);
  if (can && a > .5f) az_hot((Rect){x, y, wide, high}, what, 0, said);
}

void sign_draw(float w, float h, Rect safe) {
  YouAre are = you()->are;
  if (are != YOU_SIGNED_OUT && are != YOU_SIGNING_IN) return;   // on its way to the chats: they are there already
  begin();
  fills();
  static float rests;
  float below = h - safe.y - safe.h;
  if (az_keyboard() <= 0) rests = below;
  bool now = goes || are == YOU_SIGNING_IN;
  float wide = minf(w - 2 * SIDE, 400), x = (w - wide) / 2, row = row_high(), pill = sheet_pill_high(), line = maxf(BAR, sized(15) + 24);
  float q = clampf(more.at, 0, 1), p = clampf(place.at, 0, 1), e = clampf(wrong.at, 0, 1), last = *again ? line : 0;
  // From the foot: what there is no way back from, where to, the button, and over it the card with what is typed.
  float foot = h - maxf(rests, az_keyboard() + 8), under = line * (1 - p) + 8 * p + last, y = foot - under - 4 * (1 - p) - pill, button = y;
  float card = p * row + q * 2 * row, said = problem ? sheet_words(0, 0, wide, problem, 15, 400, (Color){}) + 16 : 0;
  if (card > .5f) {
    Rect r = {x, y - 12 - card, wide, card};
    az_fill(r, minf(CORNER, card / 2), fade(theme.sunken, clampf((p + q) * 3, 0, 1)));
    az_clip(r);
    // One goes before the other comes: neither is read through the other.
    if (p > .01f) field((Rect){x, r.y, wide, row}, "sign.server", server, "Server", false, true, clampf(p * 2 - 1, 0, 1), SIGN_SERVER);
    if (q > .01f) {
      float a = clampf(q * 2 - 1, 0, 1);
      field((Rect){x, r.y + r.h - 2 * row, wide, row}, "sign.user", user, "Username", false, true, a, SIGN_USER);
      field((Rect){x, r.y + r.h - row, wide, row}, "sign.password", password, "Password", true, false, a, SIGN_PASSWORD);
    }
    az_unclip();
    y = r.y - 4 * clampf(p + q, 0, 1);
  }
  if (e > .01f && problem) {                                  // over what is typed: nothing one is about to touch moves for it
    float top = y - said * e;
    sheet_words(x, top + 4, wide, problem, 15, 400, fade(theme.fg, clampf(e * 2 - 1, 0, 1)));
    az_hot((Rect){x, top, wide, said}, SIGN_READ, 0, problem);   // to be read out: touched, it does nothing
    y = top;
  }

  // What it is, in the middle of what that leaves; smaller where it is little, and without what can be missed first.
  static const char TITLE[] = "Chat", ABOUT[] = "Private messages with anybody on Matrix";
  const char *title = TITLE, *about = ABOUT;
  float size = 34, small = 17, most = 96;
  if (*again) {                                               // nobody signed out here: why this is asked, and that nothing is lost
    title = "Sign in again", size = 28, most = 80;
    about = you()->ended ? say("Your server signed this " DEVICE " out for good. Some keys may not be in your backup. Sign in as %s to keep them.", again)
                         : say("Your server signed you out. Your messages and keys are still here. Sign in as %s to go on.", again);
  }
  float room = y - safe.y - 16, words = sheet_words(0, 0, wide, title, size, 700, (Color){}), more_ = 8 + sheet_words(0, 0, wide, about, small, 400, (Color){});
  while (*again && small > 9 && words + more_ > room) small -= .5f, size = maxf(size - 1, small + 3), words = sheet_words(0, 0, wide, title, size, 700, (Color){}), more_ = 8 + sheet_words(0, 0, wide, about, small, 400, (Color){});
  float told = *again ? 1 : clampf((room - words - more_ - 56) / 24, 0, 1), icon = clampf(room - words - more_ * told - 24, 0, most), seen = clampf((icon - 32) / 24, 0, 1);
  float named = *again ? 1 : clampf((room - words) / 16, 0, 1), all = words + more_ * told + (icon + 20) * seen, top = safe.y + 8 + maxf(room - all, 0) * .5f;
  float shows = clampf(seen * 2 - 1, 0, 1);                   // once there is room for it
  if (shows > 0) {
    Rect at = {(w - icon) / 2, top, icon, icon};
    az_shadow((Rect){at.x, at.y + 6, at.w, at.h}, icon * .2237f, 24, fade(BLACK, (theme.dark ? .4f : .14f) * shows));
    az_photo(icon_picture(0), at, &(AzPhoto){.round = AZ_ROUND(icon * .2237f), .alpha = shows, .ground = theme.raised});
  }
  top += (icon + 20) * seen;
  sheet_words(x, top, wide, title, size, 700, fade(theme.fg, named));
  if (told > .01f) sheet_words(x, top + words + 8, wide, about, small, 400, fade(theme.muted, told));
  if (*again) az_hot((Rect){x, top, wide, words + more_}, SIGN_WHY, 0, say("%s. %s", title, about));   // to be read out
  else if (named > .5f) az_head((Rect){x, top, wide, words}, title);

  char s[256];
  trimmed(s, sizeof s, server);
  const char *host = strncmp(s, "https://", 8) ? s : s + 8;
  static const float SOON = .512f;                            // an answer that comes at once changes no words
  bool waits = now && az_time() - since > SOON;
  if (now && !waits) az_wake_in(SOON - (float)(az_time() - since) + .01f);
  const char *does = !waits ? "Sign in" : by_password || are == YOU_SIGNING_IN ? "Signing in" : say("Looking for %s", host);
  kit_pill((Rect){x, button, wide, pill}, AZ_NONE, does, PILL_FIRST, can(), 1, SIGN_GO, 0);
  quiet(x, button + pill + 4, wide, line, say("on %s", *host ? host : "no server"), "Change", theme.accent, !now, clampf(1 - 2 * p, 0, 1), SIGN_SERVER, "Server");
  if (*again) quiet(x, foot - line, wide, line, "", "Delete everything from this " DEVICE , theme.danger, !now, 1, SIGN_FORGET, "Delete everything from this " DEVICE );
}

bool sign_step(float dt) {
  bool on = az_moves(&more, dt, AZ_FEEL_ROW);
  on |= az_moves(&place, dt, AZ_FEEL_ROW);
  on |= az_moves(&wrong, dt, AZ_FEEL_ROW);
  return on | az_keyboard_moves();
}

static void forgets(void *of, bool yes) {
  if (yes && you()->again && !strcmp(you()->again, again)) you_forget();
}
static void act(AzHot h, float x, float y) {
  if (h.what == SIGN_SERVER && !az_typing_is("sign.server")) server_typed();
  if (h.what == SIGN_USER && !az_typing_is("sign.user")) az_type_as("sign.user", user, false, AZ_FIELD_USER);
  if (h.what == SIGN_PASSWORD && !az_typing_is("sign.password")) az_type_as("sign.password", password, true, AZ_FIELD_PASSWORD);
  if (h.what == SIGN_GO) go();
  if (h.what == SIGN_FORGET) {
    az_type_end();
    az_ask(&(AzAsk){.title = say("Delete everything of %s?", again), .text = "Their messages and keys go from this " DEVICE ". What isn’t in a backup can’t be read by anybody any more.", .yes = "Delete", .no = "Cancel", .red = true, .did = forgets});
  }
}
static void opened(void) {                                    // in: nothing of it is needed any more
  goes = by_password = false;
  more = place = wrong = (Spring){};
  *user = *again = 0;
  forget();
}
void sign_start(void) {
  when_open(opened);
  ui_part(&(Part){.from = IN_SIGN, .act = act});
  ui_typed("sign.server", typed_server);
  ui_typed("sign.user", typed_user);
  ui_typed("sign.password", typed_password);
}
