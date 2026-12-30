// A reaction leaps out of the message it was given to, and a few small ones with it.
#include "talk_page.h"

enum { AT_ONCE = 4, SPARKS = 8 };
static const float LARGE = 48, LASTS = .72f;                  // drawn at one size and made smaller: a letter of another size in each frame would be cut anew each time
static struct { char key[256]; float x, y, t; bool on; } all[AT_ONCE];
static int next;

void burst(const char *key, float x, float y) {
  if (az_still || !key || strlen(key) >= sizeof all->key) return;
  typeof(*all) *b = all + next++ % AT_ONCE;
  az_copy_text(b->key, sizeof b->key, key);
  b->x = x, b->y = y, b->t = 0, b->on = true;
  az_wake();
}
bool burst_step(float dt) {
  bool moving = false;
  for (int i = 0; i < AT_ONCE; i++) {
    if (!all[i].on) continue;
    all[i].t += dt;
    all[i].on = all[i].t < LASTS;
    moving = true;
  }
  return moving;
}
static float out(float t) { t = 1 - clampf(t, 0, 1); return 1 - t * t * t; }
static void one(const char *key, float x, float y, float scale, float alpha) {
  if (alpha < .01f || scale < .01f) return;
  int card = az_card_begin();
  kit_emoji(key, 0, 0, LARGE, alpha);
  az_card_end(card, (Rect){x - LARGE, y - LARGE, 2 * LARGE, 2 * LARGE}, 0, scale, (Vec2){x, y});
}
void burst_draw(void) {
  for (int i = 0; i < AT_ONCE; i++) {
    if (!all[i].on) continue;
    float t = all[i].t, x = all[i].x, y = all[i].y;
    for (int k = 0; k < SPARKS; k++) {
      float turn = -PI / 2 + (k - (SPARKS - 1) / 2.f) * .36f, far = out(t / .5f) * (k & 1 ? 56 : 40), falls = 72 * t * t;
      one(all[i].key, x + cosf(turn) * far, y - 12 + sinf(turn) * far + falls, (k & 1 ? .20f : .28f) * out(t / .16f), 1 - ease(t, .28f, .56f));
    }
    float scale = t < .22f ? mixf(.3f, 1.35f, out(t / .22f)) : t < .40f ? mixf(1.35f, 1, ease(t, .22f, .40f)) : mixf(1, .6f, (t - .40f) / .25f);
    float up = t < .30f ? 30 * out(t / .30f) : 30 + 16 * clampf((t - .30f) / .35f, 0, 1);
    one(all[i].key, x, y - up, scale * 34 / LARGE, clampf(t / .05f, 0, 1) * (1 - clampf((t - .45f) / .20f, 0, 1)));
  }
}
