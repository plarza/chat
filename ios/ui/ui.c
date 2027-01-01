// The whole of it: which screen there is, the pages on each other with the list of chats first, what lies over them, and who is told of a touch.
#include "talk_page.h"
#include "info.h"
#include "chats.h"
#include "media.h"
#include <stdio.h>
#include <stdlib.h>

#define COUNT(a) (int)(sizeof(a) / sizeof *(a))
enum { AGAIN = IN_ROOT, LEAVE, DIVIDES };

float text_scale = 1;
bool text_right;

// ==== the parts ====================================================================================

static Part parts[32];                                        // by where their ranges begin
static int part_n;
void ui_part(const Part *p) {
  int i = part_n;
  for (int k = 0; k < part_n; k++)
    if (parts[k].from == p->from) return (void)(parts[k] = *p);
  if (part_n == COUNT(parts)) return;
  for (part_n++; i && parts[i - 1].from > p->from; i--) parts[i] = parts[i - 1];
  parts[i] = *p;
}
static const Part *part_of(int what) {
  if (what < IN_KIT || what >= IN_END) return NULL;
  for (int i = part_n; i--;)
    if (parts[i].from <= what) return parts + i;
  return NULL;
}

typedef struct { char id[64]; void (*typed)(const char *text, bool done); } Typed;
static Typed typed[64];
static int typed_n;
void ui_typed(const char *id, void (*to)(const char *, bool)) {
  int i = 0;
  while (i < typed_n && strcmp(typed[i].id, id)) i++;
  if (i == COUNT(typed)) return;
  if (i == typed_n) typed_n++, az_copy_text(typed[i].id, sizeof typed[i].id, id);
  typed[i].typed = to;
}
static void on_text(const char *id, const char *text, bool done) {
  for (int i = 0; i < typed_n; i++)
    if (!strcmp(typed[i].id, id)) return typed[i].typed(text, done);
}

// ==== the pages ====================================================================================

static AzStack *stack;
static float W;
static Over over;
static char *place, *waits_room, *waits_event;                // waits: a notification that was touched before there was an account to show it in
static char *own(char **to, const char *text) {
  char *was = *to;
  *to = text ? strdup(text) : NULL;                           // `text` may be what was there
  free(was);
  return *to;
}

typedef struct { AzPage p; bool first; } Went;                // a page as its file made it, on the ground they all stand on
static void went_draw(void *of, float w, float h, Rect safe) {
  Went *g = of;
  az_fill((Rect){0, 0, w, h}, 0, theme.main);
  g->p.draw(g->p.of, w, h, safe);
}
static bool went_step(void *of, float dt) {
  Went *g = of;
  return g->p.step && g->p.step(g->p.of, dt);
}
static void went_gone(void *of) {
  Went *g = of;
  if (g->p.gone) g->p.gone(g->p.of);
  free(g);
}
// ---- side by side
static const float ROOM = 760, LIST = 320, LIST_LEAST = 264, LIST_MOST = 448, TALK_LEAST = 408;   // from ROOM on there is room for both
static float list_wide, side;                                 // as it was pulled to, 0: never; and as wide as it stands now, 0: they lie on each other
bool ui_beside(void) { return side > 0; }
static float side_in(float w) { return ui_mouse && w >= ROOM ? clampf(list_wide > 0 ? list_wide : LIST, LIST_LEAST, minf(LIST_MOST, w - TALK_LEAST)) : 0; }
// ---- a call, which is the host's to show: over the conversation it is in, and small in a corner while another is looked at
void (*ui_call)(const char *);
void (*ui_call_at)(Rect, float);
static char call_room[256];
static Spring call_in, call_docked;
void ui_calls(const char *id) {
  az_copy_text(call_room, sizeof call_room, id ? id : "");
  call_in.to = *call_room != 0;
  if (*call_room) call_docked.at = 1;
  az_wake();
}
static float call_high(float h) { return minf(h * .62f, 600) * clampf(call_in.at, 0, 1) * clampf(call_docked.at, 0, 1); }
static void call_draw(Rect r) {                               // r: the conversation's pane
  if (!ui_call_at || call_in.at < .001f) return;
  static const float SMALL = 320;
  float in = clampf(call_in.at, 0, 1), k = call_docked.at, high = minf(r.h * .62f, 600) - 12;
  Rect full = {r.x + 12, 12 - (1 - in) * (high + 12), r.w - 24, high}, corner = {r.x + r.w - SMALL - 16, 80, SMALL, SMALL * .625f};
  ui_call_at((Rect){mixf(corner.x, full.x, k), mixf(corner.y, full.y, k), mixf(corner.w, full.w, k), mixf(corner.h, full.h, k)}, 20);
}
static bool drops;
static Spring dropping;
void ui_drops(bool on) { drops = on && at_chat(); }
static void drops_draw(Rect r) {                              // round the conversation that will have them
  float in = clampf(dropping.at, 0, 1);
  if (in < .01f) return;
  az_cover(false);
  az_fill((Rect){r.x + 8, r.y + 8, r.w - 16, r.h - 16}, 28, fade(mix(theme.main, .12f, theme.accent), .92f * in));
  az_stroke((Rect){r.x + 8, r.y + 8, r.w - 16, r.h - 16}, 28, 2, fade(theme.accent, in));
  az_icon(AZ_ARROW_DOWN_TO_LINE, r.x + r.w / 2, r.y + r.h / 2 - 16, 32, fade(theme.accent, in));
  az_text(r.x + r.w / 2, r.y + r.h / 2 + 28, "Drop to add", (TextStyle){.size = sized(17), .weight = 600, .color = fade(theme.accent, in), .flags = TEXT_CENTER});
}
static void nothing_draw(float w, float h, Rect safe) {
  az_fill((Rect){0, 0, w, h}, 0, theme.main);
  if (rooms_loaded()) az_icon(AZ_MESSAGES_SQUARE, w / 2, h / 2, 56, fade(theme.subtle, .35f));
}
static void divides(const AzHand *h) {
  list_wide = clampf(h->x, LIST_LEAST, LIST_MOST);
  if (h->phase == AZ_UP) keep_set_text("listWide", say("%d", (int)list_wide));
  az_wake();
}

static AzPage went(AzPage p, bool first) {
  Went *g = aza_alloc(sizeof *g);
  *g = (Went){p, first};
  return (AzPage){p.name, went_draw, went_step, went_gone, g};
}
static void *on_top(void) {                                   // the conversation that is, or NULL
  const Went *g = stack ? az_stack_top(stack) : NULL;
  return g && !g->first ? g->p.of : NULL;
}

static bool app_there(void) {
  YouAre are = you()->are;
  return are == YOU_READY || are == YOU_OPENING || (are == YOU_FAILED && engine_now());
}
static void all_away(void) {                                  // whatever lies over the pages
  az_hand_ends();
  az_type_end();
  az_choices_close();
  az_menu_close();
  az_lift_back();
  az_sheet_close_all(false);
  detail_close();
  if (over.back) over.back();
}
static void waits_for(const char *room, const char *event) { own(&waits_room, room), own(&waits_event, event); }

void go_chat(const char *room_, const char *event) {
  if (!room_ || !stack) return;
  if (!app_there()) return waits_for(room_, event);
  char *id = strdup(room_), *at = event ? strdup(event) : NULL;   // they may lie in what goes away now
  bool tells = ui_beside() && detail_beside();                // what stands beside a chat is of the one that is there
  if (tells) detail_shut();
  all_away();
  void *top = on_top();
  if (top && !talk_page_root(top) && !strcmp(talk_page_room(top), id)) {
    if (at) talk_page_go(top, at);
  } else {
    // Out of another conversation it stands there at once; from the list it comes in.
    bool quiet = az_stack_count(stack) > 1;
    drafts_flush();
    az_stack_pop(stack, 1, true);
    az_stack_push(stack, went(talk_page_new(id, NULL, at), false), quiet);
  }
  if (tells) open_info(id), detail_quiet();
  free(id), free(at);
  az_wake();
}
void go_thread(const char *room_, const char *root) {
  if (!room_ || !root || !stack || !app_there()) return;
  void *top = on_top();
  if (top && talk_page_root(top) && !strcmp(talk_page_root(top), root)) return;
  char *id = strdup(room_), *first = strdup(root);
  if (!top || strcmp(talk_page_room(top), id)) go_chat(id, first);   // it goes back to where it began
  else all_away();
  if (talk_page_root(on_top())) az_stack_pop(stack, az_stack_count(stack) - 1, true);
  drafts_flush();
  az_stack_push(stack, went(talk_page_new(id, first, NULL), false), false);
  free(id), free(first);
  az_wake();
}
void go_here(const char *event) {
  void *top = on_top();
  if (top && event) talk_page_go(top, event);
}
static void one_back(void) {
  if (!stack || az_stack_count(stack) < 2) return;
  az_type_end();
  drafts_flush();
  az_stack_pop(stack, az_stack_count(stack) - 1, false);
  az_wake();
}
void go_back(void) { one_back(); }
const char *at_chat(void) {
  void *top = on_top();
  return top ? talk_page_room(top) : NULL;
}
const char *at_space(void) { return place; }
void go_space(const char *id) {
  if (id && !*id) id = NULL;
  if (id == place || (id && place && !strcmp(id, place))) return;
  own(&place, id);
  keep_set_text("place", place);
  az_wake();
}
void ui_over(const Over *o) {
  over = o ? *o : (Over){};
  az_wake();
}
void over_away(void) {
  if (over.back) over.back();
}

// ==== what the share sheet left ====================================================================

typedef struct { char *room, *text; Attachment **files; int count, waits; bool over; void (*taken)(void *of); void *of; } Arrival;   // over: the account it came for has ended
typedef struct { Arrival *of; int at; char *name; } Coming;
static AZA_LIST(Arrival *) reading, unaddressed;

static void arrival_free(Arrival *a) {
  for (int i = 0; i < a->count; i++)
    if (a->files[i]) attach_free(a->files[i]);
  if (a->taken) a->taken(a->of);
  free(a->room), free(a->text), free(a->files), free(a);
}
static void puts_in(Arrival *a, const char *room_) {
  Draft *d = draft(room_, NULL);
  if (!d) return arrival_free(a);
  if (d->edit) draft_edit(d, NULL);                           // it is for a new message, not the one that is corrected
  for (int i = 0; i < a->count; i++)
    if (a->files[i]) draft_attach(d, a->files[i]), a->files[i] = NULL;
  if (a->text && *a->text) {
    const char *was = draft_text(d);
    size_t n = was ? strlen(was) : 0, size = n + strlen(a->text) + 2;
    char *all = aza_alloc(size);
    snprintf(all, size, "%s%s%s", n ? was : "", n ? "\n" : "", a->text);
    draft_set(d, all, (int)strlen(all), (int)strlen(all));
    free(all);
  }
  drafts_flush();                                             // kept there, before it is gone from where it lay
  arrival_free(a);
}
static void arrived(Arrival *a) {
  for (size_t i = 0; i < reading.count; i++)
    if (reading.items[i] == a) memmove(reading.items + i, reading.items + i + 1, (--reading.count - i) * sizeof *reading.items);
  bool any = a->text && *a->text;
  for (int i = 0; i < a->count; i++) any |= a->files[i] != NULL;
  if (a->over || !any) return arrival_free(a);
  if (a->room) {
    char *id = strdup(a->room);
    puts_in(a, id);
    go_chat(id, NULL);
    return free(id);
  }
  bool asks = unaddressed.count;                              // it is being asked already: this goes along
  AZA_PUSH(&unaddressed, a);
  if (asks) return;
  all_away();
  if (az_stack_count(stack) > 1) drafts_flush(), az_stack_pop(stack, 1, false);
  open_share_picker();
}
static void file_read(void *of, Attachment *file) {
  Coming *c = of;
  Arrival *a = c->of;
  a->files[c->at] = file;
  if (!file && !a->over) say_problem(say("Couldn’t read %s", c->name));
  free(c->name), free(c);
  if (!--a->waits) arrived(a);
  az_wake();
}
static void shared(const HostShared *s) {
  Arrival *a = aza_alloc(sizeof *a);
  *a = (Arrival){.room = s->room && *s->room ? strdup(s->room) : NULL, .text = s->text ? strdup(s->text) : NULL, .count = s->file_count, .waits = s->file_count + 1, .taken = s->taken, .of = s->of};
  a->files = AZA_ARRAY(Attachment *, s->file_count + 1);
  AZA_PUSH(&reading, a);
  for (int i = 0; i < s->file_count; i++) {
    const char *slash = strrchr(s->files[i], '/');
    Coming *c = aza_alloc(sizeof *c);
    *c = (Coming){a, i, strdup(slash ? slash + 1 : s->files[i])};
    attach_file(s->files[i], c->name, true, file_read, c);
  }
  if (!--a->waits) arrived(a);
}
void share_to(const char *room_) {
  char *id = room_ ? strdup(room_) : NULL;
  Arrival **all = unaddressed.items;
  size_t n = unaddressed.count;
  unaddressed = (typeof(unaddressed)){};
  for (size_t i = 0; i < n; i++) id ? puts_in(all[i], id) : arrival_free(all[i]);
  free(all);
  if (id) go_chat(id, NULL);
  free(id);
}

// ==== an account begins and ends ===================================================================

static void opened(const char *room_, const char *event) { go_chat(room_, event); }
static const char *on_screen(void) { return at_chat(); }
static void began(void) {
  if (!waits_room) return;
  char *id = waits_room, *event = waits_event;
  waits_room = waits_event = NULL;
  go_chat(id, event);
  free(id), free(event);
}
static void ended(void) {                                     // nothing of it is seen any more, not even on its way out
  az_hand_ends();
  az_type_end();
  az_choices_reset();
  az_menu_close();
  az_lift_back();
  az_sheet_close_all(true);
  detail_shut();
  if (over.back) over.back(), over = (Over){};
  if (stack) az_stack_pop(stack, 1, true);
  waits_for(NULL, NULL);
  go_space(NULL);
  for (size_t i = 0; i < reading.count; i++) reading.items[i]->over = true;
  share_to(NULL);
  az_photo_gone(NULL);
}

// ==== a frame ======================================================================================

typedef enum { NOTHING, SIGN, FAILURE, CHATS } Screen;
static Screen shows, goes_to;
static float veil;                                            // the page's own ground over the one that goes and then over the one that comes
static Screen screen_now(void) {
  if (app_there()) return CHATS;
  YouAre are = you()->are;
  return are == YOU_BOOTING ? NOTHING : are == YOU_FAILED ? FAILURE : SIGN;
}

static void failure_draw(float w, float h) {
  static const char MORE[] = "Your messages are still on this " DEVICE ".";
  const char *why = you()->why ? you()->why : "Something went wrong";
  float high = 40 + 14 + kit_words(0, 0, w - 80, why, 17, 600, (Color){}, true) + 6 + kit_words(0, 0, w - 80, MORE, 14.5f, 400, (Color){}, true) + 18 + 44 * 2 + GAP, wide = minf(w - 64, 280);
  float y = kit_empty(w, (h - high) / 2, AZ_CIRCLE_ALERT, why, MORE);
  kit_pill((Rect){(w - wide) / 2, y, wide, 44}, AZ_NONE, "Try again", PILL_FIRST, true, 1, AGAIN, 0);
  kit_pill((Rect){(w - wide) / 2, y + 44 + GAP, wide, 44}, AZ_NONE, "Sign out", PILL_RED, true, 1, LEAVE, 0);
}
static void draw(float w, float h, float scale, double now, Rect safe) {
  screen_high = h;
  W = w;
  az_fill((Rect){0, 0, w, h}, 0, theme.main);
  switch (shows) {
  case NOTHING: break;
  case SIGN: sign_draw(w, h, safe); break;
  case FAILURE: failure_draw(w, h); break;
  case CHATS:
    side = side_in(w);
    if (side > 0) safe.y += 12, safe.h -= 12;                 // a window has no clock over what it shows
    az_stack_beside(stack, side, nothing_draw);
    call_docked.to = side <= 0 || (at_chat() && !strcmp(at_chat(), call_room));
    az_stack_lower(stack, call_high(h));
    az_stack_draw(stack, w - (side > 0 ? detail_takes(w - side - TALK_LEAST) : 0), h, safe);
    call_draw((Rect){side, 0, w - side - (side > 0 ? detail_takes(w - side - TALK_LEAST) : 0), h});
    if (side <= 0) break;
    az_fill((Rect){side - .5f, 0, .5f, h}, 0, theme.line_strong);
    az_hot((Rect){side - 4, 0, 8, h}, DIVIDES, 0, "");
    break;
  }
  detail_draw(w, h, safe);
  drops_draw((Rect){side, 0, w - side, h});
  az_sheets_draw(w, h, safe);
  if (over.draw) over.draw(w, h, safe);
  az_lift_draw(w, h, safe);
  if (veil > .002f) az_fill((Rect){0, 0, w, h}, 0, fade(theme.main, ease(veil, 0, 1)));
  float low = h - safe.y - safe.h, edge = maxf(az_keyboard(), low);
  az_say_over(w / 2, h - edge - kit_stands(edge, low).over - maxf(bar_tall, BAR) - 12, false);   // over what stands at the foot: the way back is never covered
}

static bool screen_step(float dt) {
  Screen to = screen_now();
  if (to != goes_to) {
    goes_to = to;
    if (shows == NOTHING) shows = to, veil = 0;               // what is there first was never anything else
    else if (shows != to) az_hand_ends(), az_type_end();
  }
  float half = az_feels[AZ_FEEL_QUICK].seconds / 2;
  if (shows != goes_to) {
    veil = minf(veil + dt / half, 1);
    if (veil >= 1) shows = goes_to;
    return true;
  }
  if (veil <= 0) return false;
  veil = maxf(veil - dt / half, 0);
  return true;
}
static bool step(float dt, double now) {
  static float text;
  static uint64_t spaces_seen;
  static const void *was;
  static int light = -1;
  bool moving = screen_step(dt);
  if (text != text_scale) text = text_scale, theme_again();
  moving |= theme_step(dt);
  if (place && rooms_loaded() && spaces_seen != rooms_turn()) {   // a space that was left has no chats to show
    spaces_seen = rooms_turn();
    const Space *const *all;
    int n = spaces(&all), i = 0;
    while (i < n && strcmp(all[i]->id, place)) i++;
    if (n && i == n) go_space(NULL);
  }
  moving |= az_stack_step(stack, dt);
  moving |= az_moves(&call_in, dt, AZ_FEEL_SHEET), moving |= az_moves(&call_docked, dt, AZ_FEEL_SHEET);
  dropping.to = drops, moving |= az_moves(&dropping, dt, AZ_FEEL_QUICK);
  const void *top = az_stack_top(stack);
  if (top != was) was = top, drafts_flush();                  // also by a finger that swiped it away
  if (light != (over.draw && over.light)) light = over.draw && over.light, host_light(light ? 2 : looks.mode);
  if (shows == SIGN) moving |= sign_step(dt);
  for (int i = 0; i < part_n; i++)
    if (parts[i].step) moving |= parts[i].step(dt, now);
  return moving;
}

// ==== a hand =======================================================================================

static int layers(AzLayer *out, int most) {
  int n = 0;
  if (shows == CHATS && ui_beside() && chats_seeks() && n < most) out[n++] = (AzLayer){"Search", chats_seek_ends, NULL, false};
  for (int k = ui_beside() ? 2 : 1; shows == CHATS && k < az_stack_count(stack) && n < most; k++)   // beside the list a chat isn't over anything
    out[n++] = (AzLayer){"Chat", one_back, NULL, false};
  n += detail_layers(out + n, most - n);
  n += az_sheets_layers(out + n, most - n);
  if (over.back && n < most) out[n++] = (AzLayer){over.name, over.back, NULL, false};
  return n + az_lift_layers(out + n, most - n);
}
Touched ui_touched;
static void leaves(void *of, bool yes) {
  if (yes) you_sign_out();
}
static void act(AzHot h, float x, float y) {
  if (h.what == AGAIN) return you_boot();
  if (h.what == LEAVE) return az_ask(&(AzAsk){.title = "Sign out?", .yes = "Sign out", .no = "Cancel", .red = true, .did = leaves});
  const Part *p = part_of(h.what);
  ui_touched = (Touched){h.what, p && p->which ? p->which(h.what, h.n) : 0, h.r};
  if (p && p->act) p->act(h, x, y);
}
bool ui_finds(Touched *t) {
  const Part *p = part_of(t->what);
  int n;
  const AzHot *all = az_hots(&n);
  for (int i = 0; p && p->which && t->which && i < n; i++)
    if (all[i].what == t->what && p->which(t->what, all[i].n) == t->which) return t->r = all[i].r, true;
  return false;
}
static bool hold(AzHot h) {
  const Part *p = part_of(h.what);
  return p && p->hold && p->hold(h);
}
static AzGrab grab(const AzHand *h) {
  if (h->on.what == DIVIDES) return divides;
  AzGrab over_it = over.draw ? NULL : detail_grab(h);
  if (over_it) return over_it;
  bool pages = shows == CHATS && !over.draw && !az_sheets() && !detail_is_open() && az_stack_count(stack) > 1;
  AzGrab g = pages ? az_stack_grab(stack, h, false) : NULL;   // the edge is for going back, whatever lies there
  if (g) return g;
  const Part *p = part_of(h->on.what);
  if (p && p->grab && (g = p->grab(h))) return g;
  bool anywhere = prefs.swipe_back && !(prefs.swipe_to_reply && prefs.reply_rightwards);
  return pages && anywhere && !az_list_across(h->x0, h->y0) ? az_stack_grab(stack, h, true) : NULL;
}
static uint64_t which(int what, int n) {
  const Part *p = part_of(what);
  return p && p->which ? p->which(what, n) : 0;
}
static AzValue value(int what, int n) {
  const Part *p = part_of(what);
  return p && p->value ? p->value(what, n) : (AzValue){};
}
static void nudge(int what, int n, int by) {
  const Part *p = part_of(what);
  if (p && p->nudge) p->nudge(what, n, by);
}
static int actions(int what, int n, const char **names, int most) {
  const Part *p = part_of(what);
  return p && p->actions && p->acted ? p->actions(what, n, names, most) : 0;
}
static void acted(int what, int n, int i) {
  const Part *p = part_of(what);
  if (p && p->acted) p->acted(what, n, i);
}
static void pinch(AzPhase phase, float scale, float x, float y) {
  if (over.pinch) over.pinch(phase, scale, x, y);
}

// The keys, where there are any. Letters typed anywhere are written into the chat that is open, and Enter sends what waits there.
static bool key(int k, bool command) {
  if (over.draw) return !command && over.key && over.key(k);
  AzLayer all[32];
  int pages = az_stack_count(stack) - (ui_beside() ? 2 : 1) + (detail_beside() ? 1 : 0) + (ui_beside() && chats_seeks());
  if ((k != '?' && k != '\n') || command || shows != CHATS || !on_top() || az_layers(all, COUNT(all)) > pages) return false;
  if (k == '\n' && !write_enter()) return false;
  write_focus(true);
  return true;
}
bool ui_key(UiKey k) {
  if (shows != CHATS || over.draw) return false;
  if (k == KEY_SETTINGS) return az_menu_is_open() ? az_menu_close() : (all_away(), open_settings(NULL)), true;
  AzLayer all[32];
  bool under = az_layers(all, COUNT(all)) > az_stack_count(stack) - (ui_beside() ? 2 : 1) + (detail_beside() ? 1 : 0) + (ui_beside() && chats_seeks());
  if (under && k != KEY_SEEK) return false;
  void *top = on_top();
  switch (k) {
  case KEY_SEEK:
    all_away();
    if (!ui_beside()) while (az_stack_count(stack) > 1) one_back();
    chats_seek();
    break;
  case KEY_FIND: if (!top) return false; open_room_search(talk_page_room(top)); break;
  case KEY_NEW: open_new_chat(); break;
  case KEY_DETAILS: if (!top) return false; detail_is_open() ? detail_close() : open_info(talk_page_room(top)); break;
  case KEY_NEXT: chats_step(1); break;
  case KEY_BEFORE: chats_step(-1); break;
  case KEY_SETTINGS: break;
  }
  az_wake();
  return true;
}
int ui_points(const AzHot *h) {
  if (side > 0 && h && h->what == DIVIDES) return 4;
  return h && h->what == HIT_LINK ? 1 : h && (h->what == CH_FIELD) ? 2 : 0;
}

// ==== all of it ====================================================================================

AzApp ui_open(void) {
  static bool once;
  if (!once) {
    once = true;
    format_start();
    media_start();
    az_on_text = on_text;
    host_opened = opened, host_shared = shared, host_on_screen = on_screen;
    when_open(began);
    when_ended(ended);
    chats_start(), talk_start(), write_start(), head_start(), info_start(), emoji_start(), viewer_start(), settings_start(), sign_start(), verify_start();
  }
  ui_close();
  theme_start();
  own(&place, keep_text("place"));
  list_wide = keep_text("listWide") ? (float)atoi(keep_text("listWide")) : 0;
  stack = az_stack_new(went(chats_page(), true));
  return az_stage((AzStage){.step = step, .draw = draw, .layers = layers, .act = act, .hold = hold, .grab = grab, .which = which, .value = value, .nudge = nudge, .actions = actions, .acted = acted, .pinch = pinch, .key = key, .wide = ui_mouse, .held = .256f});   // it shows after half of that
}
void ui_close(void) {
  if (!stack) return;
  az_stage_reset();
  az_sheet_close_all(true);
  detail_shut();
  az_choices_reset();
  az_menu_close();
  if (over.back) over.back();
  over = (Over){};
  az_stack_pop(stack, 1, true);                               // the first of them stays: the stack has no end
  stack = NULL;
  shows = goes_to = NOTHING;
  veil = 0;
}
