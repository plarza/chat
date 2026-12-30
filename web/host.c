// What the phone's own parts do (host/*.m, core/*.m), done by the page. What Chrome has no way to do answers that there is none.
#include "chat.h"
#include "color.h"
#include "engine.h"
#include "host.h"
#include "make.h"
#include "media.h"
#include "photo.h"
#include "voice.h"
#include "yours.h"
#include <errno.h>

JS_CALL(open) void js_open(const char *url);
JS_CALL(copy) void js_copy(const char *text);
JS_CALL(share) void js_share(const char *what);
JS_CALL(badge) void js_badge(int n);
JS_CALL(light) void js_light(int which);
JS_CALL(kept) int js_kept(const char *name, char *to, int size);   // how long it is, or -1
JS_CALL(keep) void js_keep(const char *name, const char *value);   // NULL: gone
JS_CALL(device) void js_device(char *to, int size);

void (*host_shared)(const HostShared *);
void (*host_opened)(const char *, const char *);
const char *(*host_on_screen)(void);

void host_open(const char *url) { js_open(url); }
void host_web_page(const char *url) { js_open(url); }
void host_copy(const char *text) { js_copy(text); }
void host_copy_secret(const char *text) { js_copy(text); }
void host_share(const char *what) { js_share(what); }
void host_badge(int n) { js_badge(n); }
void host_open_settings(void) {}
void host_icon(const char *name) {}
const char *host_icon_now(void) { return NULL; }
void host_light(int which) { js_light(which); }
void host_suggest(const char *room, const char *name, const char *face, bool dm) {}
void host_forget(const char *room) {}
void host_recent_photos(int most, void (*got)(void *, const char *const *, int), void *of) { got(of, NULL, 0); }
void host_take_recent(const char *id, void (*got)(void *, const char *, const char *), void *of) { got(of, NULL, NULL); }
void host_camera(void (*got)(void *, const char *, const char *), void *of) { got(of, NULL, NULL); }
void host_scan(void (*got)(void *, const void *, size_t), void *of) { got(of, NULL, 0); }
void host_pick_color(const char *now, void (*got)(void *, const char *, bool), void *of) {}
void host_ask_photos(void (*may)(void *, bool), void *of) { may(of, false); }
void host_clear(const char *room) {}
void host_clock(bool shown) {}
bool host_push_sandbox(void) { return false; }
void host_routes(bool look) {}
bool host_route(void) { return false; }
void host_route_button(float x, float y, float size, float wide, void (*opens)(void)) {}
void host_route_ask(void) {}
void host_when_unlocked(void (*f)(void)) { f(); }
const char *host_folder(void) { return "/chat"; }
const char *host_device_name(void) {
  static char name[128];
  if (!*name) js_device(name, sizeof name);
  return name;
}
void host_hold_awake(void) {}
void host_let_sleep(void) {}
double host_time_left(void) { return 1e9; }

// ---- what is kept: a letter for what it is, and then the value
static char *kept(const char *name, char kind) {              // from malloc, or NULL
  char some[256], *s = some;
  int n = js_kept(name, some, sizeof some);
  if (n >= (int)sizeof some) s = malloc((size_t)n + 1), js_kept(name, s, n + 1);
  char *out = n > 0 && *s == kind ? strdup(s + 1) : NULL;
  if (s != some) free(s);
  return out;
}
static void keeps(const char *name, char kind, const char *value) {
  if (!value) return js_keep(name, NULL);
  char *s = malloc(strlen(value) + 2);
  *s = kind, strcpy(s + 1, value);
  js_keep(name, s);
  free(s);
}
bool keep_bool(const char *name, bool otherwise) {
  char *s = kept(name, 'b');
  bool is = s ? *s == '1' : otherwise;
  free(s);
  return is;
}
void keep_set_bool(const char *name, bool on) { keeps(name, 'b', on ? "1" : "0"); }
static struct { char *name, *text; } said[64];                // given out until it is set again
const char *keep_text(const char *name) {
  int i = 0;
  while (i < 63 && said[i].name && strcmp(said[i].name, name)) i++;
  if (!said[i].name) said[i].name = strdup(name), said[i].text = kept(name, 't');
  return said[i].text;
}
void keep_set_text(const char *name, const char *text) {
  keep_text(name);
  int i = 0;
  while (i < 63 && strcmp(said[i].name, name)) i++;
  char *now = text ? strdup(text) : NULL;
  keeps(name, 't', now);
  free(said[i].text);
  said[i].text = now;
}
const AzaJson *keep_json(AzaArena *arena, const char *name) {
  char *s = kept(name, 'j');
  const AzaJson *j = s ? aza_json_read(arena, aza_put_str(arena, aza_str(s)), NULL) : NULL;
  free(s);
  return j;
}
void keep_set_json(const char *name, const char *json) { keeps(name, 'j', json); }
Keychain keychain_get(const char *name, char **json) { return (*json = kept(name, 'k')) ? KEYCHAIN_OK : KEYCHAIN_NONE; }
Keychain keychain_set(const char *name, const char *json) { return keeps(name, 'k', json), KEYCHAIN_OK; }
Keychain keychain_delete(const char *name) { return js_keep(name, NULL), KEYCHAIN_OK; }

Prefs prefs = {.swipe_to_reply = true, .double_tap = true, .swipe_back = true, .haptics = true, .deleted = true, .updates = true, .previews = true};
#define EACH(f) f(swipe_to_reply, "swipeToReply") f(double_tap, "doubleTapToReact") f(swipe_back, "swipeBackAnywhere") f(haptics, "haptics") f(deleted, "showDeleted") f(updates, "showUpdates") f(previews, "linkPreviews") f(previews_encrypted, "linkPreviewsEncrypted")
void prefs_load(void) {
#define LOADS(is, name) prefs.is = keep_bool(name, prefs.is);
  EACH(LOADS)
  const char *way = keep_text("replyWay");
  prefs.reply_rightwards = way && !strcmp(way, "right");
}
void prefs_save(void) {
#define SAVES(is, name) keep_set_bool(name, prefs.is);
  EACH(SAVES)
  keep_set_text("replyWay", prefs.reply_rightwards ? "right" : "left");
}
