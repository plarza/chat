#include "app.h"
#include "stage.h"
#include "chat.h"
#include "chat_engine.h"
#ifdef WEB_FAKE
#include "host.h"
#endif

void web_pictured(int layer, const char *art, const Color *c) {}   // no covers here
JS_CALL(call) void js_call(const char *room, bool joins);
JS_CALL(call_at) void js_call_at(float x, float y, float w, float h, float round);
static void calls(const char *id) { const Chat *r = room(id); js_call(id, r && r->call); }
static void call_at(Rect r, float round) { js_call_at(r.x, r.y, r.w, r.h, round); }
__attribute__((export_name("web_calls"))) void web_calls(const char *id) { ui_calls(id); }
__attribute__((export_name("web_depth"))) int web_depth(void) { AzLayer all[32]; return az_layers(all, 32); }   // so many ways back there are
AzApp web_app(bool wide) {
  ui_call = wide ? calls : NULL, ui_call_at = call_at;
  ui_mouse = wide;
  chat_start();
  prefs_load();
#ifdef WEB_FAKE
  keychain_set("account", "{\"folder\":\"chat/made-up\",\"key\":\"AAECAwQFBgcICQoLDA0ODxAREhMUFRYXGBkaGxwdHh8=\"}");
#endif
  AzApp app = ui_open();
  you_boot();
  you_front(true);
  return app;
}
__attribute__((export_name("web_shortcut"))) int web_shortcut(int k) { return ui_key((UiKey)k); }
int web_points(const AzHot *h) { return h ? ui_points(h) : 0; }
__attribute__((export_name("web_dark"))) void web_dark(bool dark) { looks_system(dark); }
