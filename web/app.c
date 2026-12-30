#include "app.h"
#include "chat.h"
#include "chat_engine.h"
#ifdef WEB_FAKE
#include "host.h"
#endif

void web_pictured(int layer, const char *art, const Color *c) {}   // no covers here
AzApp web_app(bool wide) {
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
