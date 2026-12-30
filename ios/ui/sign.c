// The first thing anybody sees: which server, and then the web's own sign-in, or a name and a password where that is all the server has.
#include "settings.h"
#include "editor.h"
#include <stdio.h>
#include <stdlib.h>

enum { SIGN_SERVER = IN_SIGN, SIGN_USER, SIGN_PASSWORD, SIGN_GO, SIGN_READ };
static const char USUAL[] = "matrix.aza.network";
static const float FIELD = 50, BETWEEN = 10, SIDE = 24;

static char server[256], user[256], password[1024], asked[256];
static char *problem;                                         // stays while it goes
static bool begun, goes, by_password;
static Spring more, wrong;                                    // the two fields for a password; what went wrong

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
  more.to = 1;
  az_type("sign.user", user, false);
  az_wake();
}
static void go(void) {
  if (!can()) return;
  az_type_end();
  goes = true;
  says(NULL);
  if (by_password) {
    sign_in_password(user, password, done, NULL);
    return;
  }
  memcpy(asked, server, sizeof asked);
  char s[256];
  sign_in_find(trimmed(s, sizeof s, server), found, NULL);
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
  if (end && az_returned) az_type("sign.password", password, true);
}
static void typed_password(const char *text, bool end) {
  az_copy_text(password, sizeof password, text);
  if (end && az_returned) go();
}

// ==== drawn ========================================================================================

static void field(Rect r, AzIcon icon, const char *id, const char *text, const char *hint, bool secret, float a, int what) {
  bool typing = az_typing_is(id), live = a > .9f && !goes;
  float m = r.y + r.h / 2, x = r.x + 18 + 28, base = m + sized(5.8f), on = az_raised(what, 0, typing);
  char dots[512];
  az_fill(r, r.h / 2, fade(theme.sunken, a));
  if (on > .01f) az_stroke(r, r.h / 2, 1.5f, fade(theme.accent, .55f * clampf(on, 0, 1) * a));
  az_icon(icon, r.x + 27, m, 16, fade(theme.subtle, a));
  if (typing) text = az_typed();
  if (secret && *text) {
    size_t n = 0;
    for (const char *c = text; *c && n < sizeof dots - 4; c++)
      if ((*c & 0xc0) != 0x80) memcpy(dots + n, "•", 3), n += 3;
    dots[n] = 0;
    text = dots;
  }
  TextStyle t = {.size = sized(16), .weight = 450, .color = fade(theme.fg, a * (goes ? .6f : 1)), .max = r.x + r.w - 18 - x};
  if (!*text) az_text(x, base, hint, (TextStyle){.size = t.size, .weight = t.weight, .max = t.max, .color = fade(theme.subtle, a)});
  if (typing) az_field(x, base, text, t);
  else if (*text) az_text(x, base, text, t);
  if (live) az_hot(r, what, 0, hint);
}

void sign_draw(float w, float h, Rect safe) {
  YouAre are = you()->are;
  if (are != YOU_SIGNED_OUT && are != YOU_SIGNING_IN) return;   // on its way to the chats: they are there already
  begin();
  bool now = goes || are == YOU_SIGNING_IN;
  float wide = minf(w, 440) - 2 * SIDE, x = (w - wide) / 2, high = maxf(FIELD, sized(30) + 20), q = clampf(more.at, 0, 1), e = clampf(wrong.at, 0, 1);
  float said = problem ? kit_words(0, 0, wide, problem, 13.5f, 450, (Color){}, true) + 14 : 0;
  float rest = maxf(h - safe.y - safe.h, 0) + SIDE, foot = h - maxf(rest, az_keyboard() + 16);
  float fields = high + q * 2 * (high + BETWEEN) + BETWEEN + 48 + e * said, top = foot - fields;

  // What it is, in the middle of what the fields leave; smaller where that is little.
  float room = top - safe.y, k = clampf((room - 24) / 180, .4f, 1), icon = 88 * k, name = sized(30) * k, all = icon + 20 * k + name, y = safe.y + (room - all) / 2;
  Rect at = {(w - icon) / 2, y, icon, icon};
  float seen = clampf((room - 70) / 30, 0, 1);
  if (seen > 0) {
    az_shadow((Rect){at.x, at.y + 6, at.w, at.h}, icon * .2237f, 24, fade(BLACK, (theme.dark ? .4f : .14f) * seen));
    az_photo(icon_picture(0), at, &(AzPhoto){.round = AZ_ROUND(icon * .2237f), .alpha = seen, .ground = theme.raised});
    az_text(w / 2, y + icon + 20 * k + name * .8f, "Chat", (TextStyle){.size = name, .weight = 740, .color = fade(theme.fg, seen), .flags = TEXT_CENTER, .track = -.6f});
  }

  y = top;
  field((Rect){x, y, wide, high}, AZ_SERVER, "sign.server", server, "Server", false, 1, SIGN_SERVER);
  if (q > .01f) {
    float a = clampf(q * 2 - 1, 0, 1), step = q * (high + BETWEEN);
    field((Rect){x, y + step, wide, high}, AZ_USER, "sign.user", user, "Username", false, a, SIGN_USER);
    field((Rect){x, y + 2 * step, wide, high}, AZ_KEY, "sign.password", password, "Password", true, a, SIGN_PASSWORD);
    y += 2 * step;
  }
  y += high + BETWEEN;
  char s[256];
  const char *does = !now ? by_password ? "Sign in" : "Continue" : by_password || are == YOU_SIGNING_IN ? "Signing in" : say("Looking for %s", trimmed(s, sizeof s, server));
  kit_pill((Rect){x, y, wide, 48}, AZ_NONE, does, PILL_FIRST, can(), 1, SIGN_GO, 0);
  if (e > .01f && problem) {
    kit_words(x, y + 48 + 10, wide, problem, 13.5f, 450, fade(theme.danger, e), true);
    az_hot((Rect){x, y + 48 + 4, wide, said}, SIGN_READ, 0, problem);   // to be read out: touched, it does nothing
  }
}

bool sign_step(float dt) {
  bool on = az_moves(&more, dt, AZ_FEEL_ROW);
  on |= az_moves(&wrong, dt, AZ_FEEL_ROW);
  return on | az_keyboard_moves();
}

static void act(AzHot h, float x, float y) {
  if (h.what == SIGN_SERVER && !az_typing_is("sign.server")) az_type("sign.server", server, false);
  if (h.what == SIGN_USER && !az_typing_is("sign.user")) az_type("sign.user", user, false);
  if (h.what == SIGN_PASSWORD && !az_typing_is("sign.password")) az_type("sign.password", password, true);
  if (h.what == SIGN_GO) go();
}
static void opened(void) {                                    // in: nothing of it is needed any more
  goes = by_password = false;
  more = wrong = (Spring){};
  *user = 0;
  forget();
}
void sign_start(void) {
  when_open(opened);
  ui_part(&(Part){.from = IN_SIGN, .act = act});
  ui_typed("sign.server", typed_server);
  ui_typed("sign.user", typed_user);
  ui_typed("sign.password", typed_password);
}
