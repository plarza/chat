// A conversation as a page: a chat, or a thread in it. ui.c puts it on the stack.
#pragma once
#include "app.h"

// `root`: a thread's first message, or NULL. `event`: a message to go to, or NULL. Copied; the chat is open once this returns.
AzPage talk_page_new(const char *room, const char *root, const char *event);   // (talk_page is chat.h's: the number of a page of messages)
void talk_page_go(void *of, const char *event);               // the page is there already: to that message. `of` is the page's; NULL event: to the end
const char *talk_page_room(const void *of);                   // of a page of this kind
const char *talk_page_root(const void *of);                   // NULL: it is no thread

// A chat's last messages, small and only to look at, while its row is held: nothing is marked as read.
typedef struct Peek Peek;
Peek *peek_new(const char *room);
void peek_draw(Peek *p, Rect r, float alpha);
bool peek_step(Peek *p, float dt);
void peek_free(Peek *p);

// ==== between talk_page.c, held.c, lists.c and burst.c =============================================
enum { HIT_CHOOSE = IN_TALK + 64, HIT_DOWN, HIT_DAY, HIT_CANCEL, HIT_MANY, HIT_FOUND, HIT_ANSWER, HIT_MORE, HIT_LISTED = IN_TALK + 128, HIT_CARD_OF, HIT_CALENDAR };

// ---- held.c: a message that is held, and what can be done with it
typedef enum { DO_REPLY, DO_THREAD, DO_COPY, DO_FORWARD, DO_EDIT, DO_SELECT, DO_COPY_PHOTO, DO_SAVE, DO_PIN, DO_UNPIN, DO_LINK, DO_SEVERAL, DO_RETRY, DO_DELETE, DO_REACT, DO_MORE, DO_OTHERS } Do;   // OTHERS: what is done seldom, asked for by itself
typedef struct {
  const Line *line;
  const Item *item;                                           // the message, or the photo of several
  int photo;                                                  // which; -1: all of it
  Bubble *bubble;                                             // of the line
  BubbleLook look;
  Rect at;                                                    // where it lies on the screen, and its corners
  AzCorners round;
  bool in_thread, can_pin;
  void (*did)(void *of, uint64_t key, const Item *item, Do what, const char *with);   // with: DO_REACT's
  bool (*where)(void *of, uint64_t key, int photo, Rect *r);  // where it is by now, to go back to; or NULL
  void *of;
} Held;
void held_open(const Held *h, const AzHand *hand);
bool held_step(float dt);
void held_act(int i);
uint64_t held_key(void);                                      // of the row that is up now, or 0
int held_choices(const Held *h, Do out[16]);
const char *do_title(Do what);

// ---- burst.c: a reaction that leaps out of where it was given
void burst(uint64_t talk, uint64_t row, const char *key, float x, float y);
bool reaction_place(uint64_t talk, uint64_t row, const char *key, Rect *r);   // where that row's reaction shows its emoji on the screen; false: it isn't there yet, or no more
bool burst_step(float dt);
void burst_draw(void);

// ---- lists.c
void lists_act(AzHot h, float x, float y);
bool lists_hold(AzHot h);
void open_seen(const char *title, const Reader *who, int n);
