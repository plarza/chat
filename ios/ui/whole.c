// All of a message that is too long to be shown whole among the others, on a sheet. It is laid out on a thread of its own, while the sheet comes up.
#include "sheet.h"
#include <pthread.h>
#include <stdlib.h>

enum { IN_WHOLE = IN_TALK + 512, WHOLE_CLOSE = IN_WHOLE, WHOLE_COPY, WHOLE_LINK };

typedef struct {
  const Item *item;
  void (*goes)(void *of, const char *url);
  void *of;
  AzRich *words;
  float width, text;                                          // what `words` are made for, or being made
  double since;                                               // they came
  bool making, gone;
  AzScroll scroll;
} Whole;
static Whole *shown;

static const char *who(const Message *m) { return m->name && *m->name ? m->name : m->who; }
static void ends(Whole *w) {                                  // with the lock, once the sheet is gone and nobody works on it
  az_rich_drop(w->words);
  aza_snap_drop(w->item);
  free(w);
}
static void *makes(void *of) {
  Whole *w = of;
  const Message *m = &w->item->m;
  AzRich *r = rich_of(m->text, m->html, m->said == SAID_EMOTE ? say("* %s ", who(m)) : NULL, (AzSet){.size = 17 * w->text, .weight = 400, .width = w->width - 2 * MARGIN});
  az_lock();
  w->making = false;
  if (!w->words) w->since = az_time();
  az_rich_drop(w->words), w->words = r;
  if (w->gone) ends(w);
  az_unlock();
  az_wake();
  return NULL;
}
static void make(Whole *w, float width) {
  if (w->making || (w->width == width && w->text == text_scale)) return;
  w->making = true, w->width = width, w->text = text_scale;
  pthread_t t;
  pthread_attr_t how;
  pthread_attr_init(&how);
  pthread_attr_setdetachstate(&how, PTHREAD_CREATE_DETACHED);
  pthread_attr_setstacksize(&how, 1 << 20);
  pthread_attr_set_qos_class_np(&how, QOS_CLASS_USER_INTERACTIVE, 0);
  if (pthread_create(&t, &how, makes, w)) w->making = false, w->width = 0;   // the next frame tries again
  pthread_attr_destroy(&how);
}

static void draw(void *of, float w, float h, Rect safe) {
  Whole *a = of;
  sheet_begin(w, h);
  make(a, w);
  float top = 16 + BAR + 12, high = a->words ? az_rich_size(a->words).y : 0, bottom = h - safe.y - safe.h + 24;
  if (a->words) {
    float in = az_still ? 1 : ease((float)(az_time() - a->since), 0, .125f), y = top + 4 - a->scroll.at, x = text_right ? w - MARGIN - az_rich_size(a->words).x : MARGIN;
    if (in < 1) az_more();
    AzInk ink = ink_of(false);
    ink.ink = ink.code = theme.fg, ink.code_ground = fade(theme.fg, .12f);
    az_clip((Rect){0, 0, w, h});
    az_rich_draw(a->words, x, y, &ink, in);
    az_rich_hots(a->words, x, y, WHOLE_LINK);
    az_unclip();
  }
  az_scroll_area(&a->scroll, (Rect){0, top, w, h - top}, maxf(top + 4 + high + bottom - h, 0));
  sheet_bar(w, who(&a->item->m), 1, 0, a->scroll.at, WHOLE_CLOSE);
  az_behind(flip((Rect){w - MARGIN - BAR - 8, SHEET_PAD - 8, BAR + 16, BAR + 16}));
  az_glass_button(flip_x(w - MARGIN - 22), SHEET_PAD + 22, 22, AZ_COPY, 18, 1, WHOLE_COPY, "Copy");
}
static void gone(void *of) {
  Whole *w = of;
  if (shown == w) shown = NULL;
  az_scroll_forget(w, sizeof *w);
  w->gone = true;
  if (!w->making) ends(w);
}
static void act(AzHot h, float x, float y) {
  if (h.what == WHOLE_CLOSE) return az_sheet_close();
  if (!shown) return;
  if (h.what == WHOLE_COPY) return shown->item->m.text ? (host_copy(shown->item->m.text), az_felt(AZ_DONE), az_say("Message copied", NULL, NULL)) : (void)0;
  if (h.what != WHOLE_LINK || !shown->words) return;
  const char *to = az_rich_link(shown->words, h.n);
  if (to) shown->goes(shown->of, to);
  else az_rich_show(shown->words, h.n), az_wake();            // a spoiler
}
void open_whole(const Item *i, float width, void (*goes)(void *of, const char *url), void *of) {
  ui_part(&(Part){.from = IN_WHOLE, .act = act});
  Whole *w = calloc(1, sizeof *w);
  if (!w) return;
  w->item = aza_snap_hold(i), w->goes = goes, w->of = of;
  shown = w;
  make(w, width);
  az_sheet_open((AzSheetPage){.name = "Message", .draw = draw, .gone = gone, .of = w});
}
