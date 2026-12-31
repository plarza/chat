// A reaction leaps out of its place under the message and falls back into it: what is seen in the air is the one that is there in the end.
#include "talk_page.h"

enum { AT_ONCE = 4 };
static const float LARGE = 48, RISES = 40, SMALL = 17;        // drawn at one size and made smaller: a letter of another size in each frame would be cut anew each time
static struct { char key[256]; uint64_t talk, row; Vec2 at; float t; Spring out; bool on, lands; } all[AT_ONCE];
static int next;

void burst(uint64_t talk, uint64_t row, const char *key, float x, float y) {
  if (az_still || !key || strlen(key) >= sizeof all->key) return;
  typeof(*all) *b = all + next++ % AT_ONCE;
  *b = (typeof(*all)){.talk = talk, .row = row, .at = {x, y}, .on = true};
  az_copy_text(b->key, sizeof b->key, key);
  az_wake();
}
bool burst_step(float dt) {
  float up = az_feels[AZ_FEEL_LIVELY].seconds, least = az_feels[AZ_FEEL_TOUCH].seconds;
  bool moving = false;
  for (int i = 0; i < AT_ONCE; i++) {
    typeof(*all) *b = all + i;
    if (!b->on) continue;
    moving = true;
    b->t += dt;
    if (!b->lands && !b->out.to && b->t < least) continue;    // its place is there in a frame or two; if it isn't on the screen, it leaps from the message
    b->out.to = b->t < up;
    az_moves(&b->out, dt, b->out.to ? AZ_FEEL_LIVELY : AZ_FEEL_ZOOM_BACK);
    b->on = b->out.to || b->out.at > .01f;
  }
  return moving;
}
// Its place under its own message, wherever that is by now: the one beside it may have the same reaction.
static void looks_where(typeof(*all) *b) {
  Rect r;
  if (reaction_place(b->talk, b->row, b->key, &r)) b->at = (Vec2){r.x + r.w / 2, r.y + r.h / 2}, b->lands = true;
}
void burst_draw(void) {
  for (int i = 0; i < AT_ONCE; i++) {
    typeof(*all) *b = all + i;
    if (!b->on) continue;
    looks_where(b);
    float out = b->out.at, scale = mixf(b->lands ? sized(SMALL) / LARGE : 0, 1, out), y = b->at.y - RISES * out;
    if (out < .01f || scale < .01f) continue;
    int card = az_card_begin();
    kit_emoji(b->key, 0, 0, LARGE, 1);
    az_card_end(card, (Rect){b->at.x - LARGE, y - LARGE, 2 * LARGE, 2 * LARGE}, 0, scale, (Vec2){b->at.x, y});
  }
}
