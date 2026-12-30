// Which chat: to send a message on to, or several; to put in a space; for what was shared to Chat itself.
#include "chats.h"
#include <stdio.h>
#include <stdlib.h>

static const char *const FIELD = "pick";
// A chat something was sent on to: it says so at once, and takes that back when it didn't go.
typedef struct { uint64_t chat; char **left; int left_count; } Sent;                 // left: the messages that didn't; they are what is sent the next time
typedef enum { PICK_NONE, PICK_SHARE, PICK_FORWARD, PICK_SPACE } Why;
static struct {
  Why why;
  char *of;                                                   // the chat it comes from, or the space
  const Item **items;
  int item_count;
  char query[256];
  AZA_LIST(Sent) sent;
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
static bool was_sent(const char *id) {
  const Sent *s = sent_to(key_of(id));
  return s && !s->left_count;
}
static bool any_sent(void) {
  for (size_t i = 0; i < at.sent.count; i++)
    if (!at.sent.items[i].left_count) return true;
  return false;
}

// Which of them it was, by how it begins: a photo of several by all of them.
typedef struct { uint64_t nth, chat; char *name; const Item **items; int item_count; } Going;
static const Item *item_with(const Going *g, const char *event) {
  for (int i = 0; i < g->item_count; i++)
    if (g->items[i]->m.event && !strcmp(g->items[i]->m.event, event)) return g->items[i];
  return NULL;
}
static void went(void *of, const char *problem, const char *const *left, int left_count) {
  Going *g = of;
  Sent *s = g->nth == at.nth ? sent_to(g->chat) : NULL;       // the picker may be closed by now, or another
  if (s) {
    left_none(s);
    if (left_count) s->left = AZA_ARRAY(char *, (size_t)left_count);
    for (int i = 0; i < left_count; i++) s->left[s->left_count++] = strdup(left[i]);
    if (problem && !left_count) *s = at.sent.items[--at.sent.count];   // there was nothing to send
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
  free(g->items), free(g->name), free(g);
  az_wake();
}
static void sends(const Chat *to) {
  Going *g = AZA_NEW(Going);
  *g = (Going){at.nth, key_of(to->id), strdup(to->name), AZA_ARRAY(const Item *, (size_t)at.item_count + 1), at.item_count};
  for (int i = 0; i < at.item_count; i++) g->items[i] = aza_snap_hold(at.items[i]);
  Sent *s = sent_to(g->chat);
  if (!s) {
    AZA_PUSH(&at.sent, ((Sent){.chat = g->chat}));
    return talk_forward_told(at.of, at.items, at.item_count, to->id, went, g);
  }
  Sent was = *s;
  s->left = NULL, s->left_count = 0;                          // it says "Sent" again
  talk_forward_again(at.of, (const char *const *)was.left, was.left_count, to->id, went, g);
  left_none(&was);
}
static void look(void) {
  bool words = strcmp(at.words, at.query);
  if (at.laid && !words && (at.turn == rooms_turn() || az_hand_down())) return;
  if (at.laid && !words && at.why == PICK_FORWARD && at.sent.count) return;   // what went out moves its chat to the top: not while the next one is picked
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

static void draw(void *of, float w, float h, Rect safe) {
  put_fill((Rect){0, 0, w, h}, 0, theme.main);
  if (!at.why || (uint64_t)(uintptr_t)of != at.nth) return;
  look();
  mirror_wide = w;
  const Space *s = at.why == PICK_SPACE ? space() : NULL;
  KitBar bar = {.close = true, .what = PK_BAR, .title = at.why == PICK_SHARE ? "Send to" : at.why == PICK_FORWARD ? at.item_count > 1 ? say("Forward %d messages", at.item_count) : "Forward to" : say("Add to %s", s ? s->name : "space")};
  if (at.why == PICK_FORWARD) bar.close = false, bar.done = any_sent() ? "Done" : "Cancel", bar.can = true;
  float field = maxf(BAR, sized(16) + 26), head = kit_bar(w, &bar, 1), top = head + field + 16, below = maxf(az_keyboard(), h - safe.y - safe.h), row = chat_line_high() + 2;
  Rect view = {0, top, w, h - top};
  az_clip_soft(view, at.scroll.at);
  float y0 = top - at.scroll.at;
  for (int i = (int)maxf(at.scroll.at / row, 0); i < at.count; i++) {
    Rect r = {8, y0 + i * row, w - 16, row - 2};
    if (r.y > h) break;
    const Chat *c = at.is[i];
    float right = 0, m = r.y + r.h / 2, edge = w - MARGIN;
    const char *said = c->name;
    if (at.why == PICK_FORWARD) {
      bool went = was_sent(c->id);
      TextStyle t = set(14, 600, went ? theme.muted : theme.accent_fg);
      t.flags = TEXT_CENTER;
      float wide = az_text_width("Send", t) + 28, high = maxf(32, sized(14) + 16);
      put_fill((Rect){edge - wide, m - high / 2, wide, high}, high / 2, went ? theme.sunken : theme.accent);
      put_text(edge - wide / 2, m + t.size * .352f, went ? "Sent" : "Send", t);
      right = wide + 10;
      said = say(went ? "Sent to %s" : "Send to %s", c->name);
    } else if (at.why == PICK_SPACE) {
      const Space *from = space_of(c->id);
      if (from) {
        TextStyle t = set(13, 430, theme.subtle);
        right = minf(az_text_width(from->name, t), w * .3f);
        t.max = right;
        put_text(edge - right, m + t.size * .352f, from->name, t);
        right += 10;
        said = say("%s, in %s", c->name, from->name);
      }
    }
    chat_line(c, at.query, right, r, 1, PK_ROW, i);
    put_hot(r, PK_ROW, i, said);
  }
  if (!at.count && rooms_loaded()) {
    AzaStr typed = aza_trim(aza_str(at.query));
    kit_empty(w, top + 40, AZ_SEARCH, typed.length ? "No results" : "No chats yet", typed.length ? say("No chats match “%.*s”.", AZA_ARG(typed)) : NULL);
  }
  az_unclip();
  az_scroll_area(&at.scroll, view, at.count * row + 24 + below - view.h);
  az_keyboard_follows(view);
  az_behind((Rect){0, head + 4, w, field});                          // the sheet itself, and not what lies under it
  look_field((Rect){MARGIN, head + 4, w - 2 * MARGIN, field}, FIELD, at.query, "Search", 1, PK_FIELD, PK_CLEAR);
}

static bool open_why(Why why, const char *of) {
  static uint64_t times;
  if (at.why && !at.leaves) return false;
  if (at.why) gone((void *)(uintptr_t)at.nth);
  at.nth = ++times;
  at.why = why;
  at.of = of ? strdup(of) : NULL;
  az_sheet_open((AzSheetPage){.name = why == PICK_SHARE ? "Send to" : why == PICK_FORWARD ? "Forward to" : "Add to space", .draw = draw, .gone = gone, .back = leaves, .of = (void *)(uintptr_t)at.nth});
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
    if (was_sent(id)) break;
    az_felt(AZ_TICK);
    sends(at.is[n]);
    break;
  case PICK_NONE: break;
  }
}
void pick_act(AzHot h) {
  if (!at.why) return;
  switch (h.what) {
  case PK_BAR: case PK_BAR + 2: az_sheet_close(); break;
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
