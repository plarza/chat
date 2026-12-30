// Which chat: to put in a space, or for what was shared to Chat itself: a touch is all. To send a message on they are picked first, and one button sends it to all of them: a touch that
// went beside its row sends nothing to anybody.
#include "sheet.h"
#include <stdio.h>
#include <stdlib.h>

static const char *const FIELD = "pick";
// A chat something is sent on to. It stays picked if it didn't go.
typedef struct { uint64_t chat; char **left; int left_count; bool went; } Sent;      // left: the messages that didn't; they are what is sent the next time
typedef enum { PICK_NONE, PICK_SHARE, PICK_FORWARD, PICK_SPACE } Why;
static struct {
  Why why;
  char *of;                                                   // the chat it comes from, or the space
  const Item **items;
  int item_count;
  char query[256];
  AZA_LIST(Sent) sent;
  AZA_LIST(const Chat *) to;                                  // those that are picked, held, in that order
  int out;                                                    // so many are being sent to
  bool failed;                                                // to one of them it didn't go
  char does[256], sent_to[256];                               // what the button says; and what is said once all went
  Spring rise;
  const Chat **is;                                            // those that are shown, held
  int count, room;
  uint64_t turn;
  char words[256];
  bool laid, chosen, leaves;                                  // leaves: it is on its way out, and another may be opened already
  uint64_t nth;                                               // another number for each time it is opened
  AzScroll scroll;
} at;

static void let_go(void) {
  for (int i = 0; i < at.count; i++) aza_snap_drop(at.is[i]);
  at.count = 0;
}
static void left_none(Sent *s) {
  for (int i = 0; i < s->left_count; i++) free(s->left[i]);
  free(s->left);
  s->left = NULL, s->left_count = 0;
}
static void leaves(void *of) {
  if ((uint64_t)(uintptr_t)of == at.nth) at.leaves = true;
}
static void gone(void *of) {
  if ((uint64_t)(uintptr_t)of != at.nth) return;
  if (az_typing_is(FIELD)) az_type_end();
  if (at.why == PICK_SHARE && !at.chosen) share_to(NULL);
  for (int i = 0; i < at.item_count; i++) aza_snap_drop(at.items[i]);
  for (size_t i = 0; i < at.sent.count; i++) left_none(at.sent.items + i);
  let_go();
  for (size_t i = 0; i < at.to.count; i++) aza_snap_drop(at.to.items[i]);
  free(at.to.items);
  free(at.items), free(at.of), free(at.sent.items), free(at.is);
  az_scroll_forget(&at, sizeof at);
  at = (typeof(at)){};
}
static const Space *space(void) {
  const Space *const *all;
  for (int i = 0, n = spaces(&all); at.of && i < n; i++)
    if (!strcmp(all[i]->id, at.of)) return all[i];
  return NULL;
}
static bool in_space(const Space *s, const char *id) {
  for (int i = 0; s && i < s->inside_count; i++)
    if (!strcmp(s->inside[i], id)) return true;
  return false;
}
static Sent *sent_to(uint64_t chat) {
  for (size_t i = 0; i < at.sent.count; i++)
    if (at.sent.items[i].chat == chat) return at.sent.items + i;
  return NULL;
}
static int picked(const char *id) {
  for (size_t i = 0; i < at.to.count; i++)
    if (!strcmp(at.to.items[i]->id, id)) return (int)i;
  return -1;
}
static void unpick(int i) {
  aza_snap_drop(at.to.items[i]);
  memmove(at.to.items + i, at.to.items + i + 1, (--at.to.count - (size_t)i) * sizeof *at.to.items);
}

// Which of them it was, by how it begins: a photo of several by all of them.
typedef struct { uint64_t nth, chat; char *id, *name; const Item **items; int item_count; } Going;
static const Item *item_with(const Going *g, const char *event) {
  for (int i = 0; i < g->item_count; i++)
    if (g->items[i]->m.event && !strcmp(g->items[i]->m.event, event)) return g->items[i];
  return NULL;
}
static void answered(void) {                                  // all of them: what stays picked is what the button is still for
  if (at.failed) {
    for (size_t i = at.to.count; i--;) {
      const Sent *s = sent_to(key_of(at.to.items[i]->id));
      if (s && s->went) unpick((int)i);
    }
    return;
  }
  az_felt(AZ_DONE), az_say(at.sent_to, NULL, NULL);
  if (!at.leaves) az_sheet_close();                           // as it is: nothing on it moves while it goes
}
static void went(void *of, const char *problem, const char *const *left, int left_count) {
  Going *g = of;
  Sent *s = g->nth == at.nth ? sent_to(g->chat) : NULL;       // the picker may be closed by now, or another
  if (s) {
    left_none(s);
    if (left_count) s->left = AZA_ARRAY(char *, (size_t)left_count);
    for (int i = 0; i < left_count; i++) s->left[s->left_count++] = strdup(left[i]);
    s->went = !problem;
    if (problem && !left_count) *s = at.sent.items[--at.sent.count];   // there was nothing to send
    at.failed |= problem != NULL;
    if (!--at.out) answered();
  }
  if (problem) {
    char which[256] = "", words[64], cut[64], name[64];
    int named = 0;
    for (int i = 0; i < left_count && named < 2 && g->item_count > 1; i++) {
      const Item *it = item_with(g, left[i]);
      if (!it || !*message_words(&it->m, words, sizeof words)) continue;
      az_copy_text(cut, 21, words);
      for (size_t k = strlen(cut); k && cut[k - 1] == ' ';) cut[--k] = 0;
      size_t n = strlen(which);
      snprintf(which + n, sizeof which - n, "%s“%s%s”", named++ ? ", " : ": ", cut, strlen(cut) < strlen(words) ? "…" : "");
    }
    if (named && named < left_count) {
      size_t n = strlen(which);
      snprintf(which + n, sizeof which - n, " and %d more", left_count - named);
    }
    az_copy_text(name, 33, g->name);
    say_problem(say("Not sent to %s%s%s%s", name, which, named ? ". " : ": ", problem));
  }
  for (int i = 0; i < g->item_count; i++) aza_snap_drop(g->items[i]);
  free(g->items), free(g->id), free(g->name), free(g);
  az_wake();
}
static void sends(const Chat *to) {
  Going *g = AZA_NEW(Going);
  *g = (Going){at.nth, key_of(to->id), strdup(to->id), strdup(to->name), AZA_ARRAY(const Item *, (size_t)at.item_count + 1), at.item_count};
  for (int i = 0; i < at.item_count; i++) g->items[i] = aza_snap_hold(at.items[i]);
  Sent *s = sent_to(g->chat);
  if (!s) {
    AZA_PUSH(&at.sent, ((Sent){.chat = g->chat}));
    return talk_forward_told(at.of, at.items, at.item_count, to->id, went, g);
  }
  Sent was = *s;
  s->left = NULL, s->left_count = 0;
  if (!was.left_count) return talk_forward_told(at.of, at.items, at.item_count, to->id, went, g);
  talk_forward_again(at.of, (const char *const *)was.left, was.left_count, to->id, went, g);
  left_none(&was);
}
static void send_all(void) {
  size_t n = at.to.count;
  if (at.out || !n) return;
  az_type_end();
  az_copy_text(at.sent_to, sizeof at.sent_to, n == 1 ? say("Sent to %s", at.to.items[0]->name) : say("Sent to %d chats", (int)n));
  at.out = (int)n, at.failed = false;
  const Chat **to = aza_alloc_many(n, sizeof *to);            // an answer may come at once, and take one of them away
  for (size_t i = 0; i < n; i++) to[i] = aza_snap_hold(at.to.items[i]);
  for (size_t i = 0; i < n; i++) sends(to[i]), aza_snap_drop(to[i]);
  free(to);
}
static void look(void) {
  bool words = strcmp(at.words, at.query);
  if (at.leaves && at.laid) return;
  if (at.laid && !words && (at.turn == rooms_turn() || az_hand_down())) return;
  if (at.laid && !words && at.why == PICK_FORWARD && (at.to.count || at.out)) return;   // what comes in moves its chat to the top: not while they are picked
  let_go();
  at.laid = true;
  at.turn = rooms_turn();
  az_copy_text(at.words, sizeof at.words, at.query);
  const Space *s = at.why == PICK_SPACE ? space() : NULL;
  AzaStr typed = aza_trim(aza_str(at.query));
  Section all[4];
  int n = rooms_sections(NULL, all), most = 0;
  for (int i = 0; i < n; i++) most += all[i].count;
  if (most > at.room) at.is = aza_grow(at.is, aza_times((size_t)(at.room = most), sizeof *at.is));
  for (int i = 0; i < n; i++)
    for (int k = 0; k < all[i].count && all[i].group != GROUP_INVITES; k++) {
      const Chat *r = all[i].rooms[k];
      if (!in_space(s, r->id) && (!typed.length || words_find(r->name, at.query))) at.is[at.count++] = aza_snap_hold(r);
    }
}

static bool step(void *of, float dt) {
  if ((uint64_t)(uintptr_t)of != at.nth) return false;
  at.rise.to = at.to.count > 0;
  return az_moves(&at.rise, dt, AZ_FEEL_SHEET);
}
static void draw(void *of, float w, float h, Rect safe) {
  sheet_begin(w, h);
  if (!at.why || (uint64_t)(uintptr_t)of != at.nth) return;
  look();
  const Space *s = at.why == PICK_SPACE ? space() : NULL;
  float row = who_high(), top = sheet_top(), up = clampf(at.rise.at, 0, 1), foot = mixf(maxf(az_keyboard(), h - safe.y - safe.h) + 16, sheet_foot(h, safe) + 24, up), x = MARGIN, wide = w - 2 * MARGIN, y0 = top - at.scroll.at;
  Rect view = {0, top, w, h - top};
  if (at.count) sheet_ground_of(x, y0, wide, at.count * row, 1);
  for (int i = (int)maxf((at.scroll.at - top) / row, 0); i < at.count; i++) {
    Rect r = {x, y0 + i * row, wide, row};
    if (r.y > h) break;
    const Chat *c = at.is[i];
    const Space *from = at.why == PICK_SPACE ? space_of(c->id) : NULL;
    bool on = picked(c->id) >= 0;
    Who who = {.name = c->name, .face = c->face, .id = c->with ? c->with : c->id, .words = at.query, .first = !i, .end = from ? from->name : NULL,
               .marks = at.why == PICK_FORWARD, .on = at.why == PICK_FORWARD ? az_raised(PK_ROW, (int)(key_of(c->id) & 0x3fffffff), on) : 0};
    who_row(r, &who, 1, PK_ROW, i, on ? say("%s, Selected", c->name) : from ? say("%s, in %s", c->name, from->name) : c->name);
  }
  if (!at.count && rooms_loaded()) {
    AzaStr typed = aza_trim(aza_str(at.query));
    kit_empty(w, top + 32, AZ_SEARCH, typed.length ? "No results" : "No chats yet", typed.length ? say("No chat is called “%.*s”.", AZA_ARG(typed)) : NULL);
  }
  az_scroll_area(&at.scroll, view, at.count * row + foot - view.h);
  az_keyboard_follows(view);
  sheet_melt(w, top - 8, at.scroll.at);
  sheet_find(w, FIELD, at.query, "Search", PK_FIELD, PK_CLEAR);
  sheet_bar(w, at.why == PICK_SHARE ? "Share to" : at.why == PICK_FORWARD ? at.item_count > 1 ? say("Forward %d messages", at.item_count) : "Forward to" : say("Add to %s", s ? s->name : "space"), 1, 0, 0, PK_BAR);
  size_t n = at.to.count;
  if (n) az_copy_text(at.does, sizeof at.does, n == 1 ? say("Send to %s", at.to.items[0]->name) : say("Send to %d chats", (int)n));   // as it goes down it says what it said
  sheet_do(w, h, safe, at.does, n && !at.out, at.rise.at, PK_BAR + 2);
}

static bool open_why(Why why, const char *of) {
  static uint64_t times;
  if (at.why && !at.leaves) return false;
  if (at.why) gone((void *)(uintptr_t)at.nth);
  at.nth = ++times;
  at.why = why;
  at.of = of ? strdup(of) : NULL;
  az_sheet_open((AzSheetPage){.name = why == PICK_SHARE ? "Share to" : why == PICK_FORWARD ? "Forward to" : "Add to space", .draw = draw, .step = step, .gone = gone, .back = leaves, .of = (void *)(uintptr_t)at.nth});
  return true;
}
void open_share_picker(void) { open_why(PICK_SHARE, NULL); }
void open_add_to_space(const char *id) { open_why(PICK_SPACE, id); }
void open_forward_many(const char *from, const Item *const *items, int n) {
  if (n < 1 || !open_why(PICK_FORWARD, from)) return;
  at.items = aza_alloc_many((size_t)n, sizeof *at.items);
  for (int i = 0; i < n; i++) at.items[at.item_count++] = aza_snap_hold(items[i]);
}
void open_forward(const char *from, const Item *i) { open_forward_many(from, &i, 1); }

static void searches(const char *text) {
  az_copy_text(at.query, sizeof at.query, text);
  az_scroll_reset(&at.scroll);
  az_wake();
}
static void picks(int n) {
  if (n < 0 || n >= at.count) return;
  const char *id = at.is[n]->id;
  switch (at.why) {
  case PICK_SHARE: {
    char *to = strdup(id);
    at.chosen = true;
    az_sheet_close();
    share_to(to);
    free(to);
    break;
  }
  case PICK_SPACE:
    room_to_space(id, at.of);
    az_felt(AZ_DONE);
    az_sheet_close();
    break;
  case PICK_FORWARD:
    if (at.out) break;
    az_felt(AZ_TICK);
    if (picked(id) >= 0) unpick(picked(id));
    else AZA_PUSH(&at.to, (const Chat *)aza_snap_hold(at.is[n]));
    if (*at.query) {                                          // free for the next name
      searches("");
      if (az_typing_is(FIELD)) az_type_as(FIELD, "", false, AZ_FIELD_SEARCH);
    }
    break;
  case PICK_NONE: break;
  }
}
void pick_act(AzHot h) {
  if (!at.why) return;
  switch (h.what) {
  case PK_BAR: az_sheet_close(); break;
  case PK_BAR + 2: send_all(); break;
  case PK_FIELD: az_type_as(FIELD, at.query, false, AZ_FIELD_SEARCH); break;
  case PK_CLEAR:
    searches("");
    if (az_typing_is(FIELD)) az_type_as(FIELD, "", false, AZ_FIELD_SEARCH);
    break;
  case PK_ROW: picks(h.n); break;
  }
}
uint64_t pick_which(int what, int n) { return what == PK_ROW && n < at.count ? key_of(at.is[n]->id) : 0; }
static void typed(const char *text, bool done) {
  if (at.why && strcmp(text, at.query)) searches(text);
  if (at.why && done && az_returned && *at.query) look(), picks(0);
}
static void account_ended(void) {
  if (at.why) at.chosen = true, az_sheet_close();             // what was shared went with the account
}
void pick_start(void) {
  ui_typed(FIELD, typed);
  when_ended(account_ended);
}
