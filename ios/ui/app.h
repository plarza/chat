// Chat's interface: what its files share. Each screen is a file of its own; ui.c puts them together.
#pragma once
#include "chat.h"
#include "attach.h"
#include "host.h"
#include "stage.h"
#include "feel.h"
#include "skin.h"
#include "rich.h"
#include "photo.h"
#include "long.h"
#include "pages.h"
#include "editor.h"
#include "lift.h"

AzApp ui_open(void);                                          // what the host shows
void ui_close(void);

// ==== colours (theme.c) ============================================================================
// The web app's themes under their own names. Sizes are the design's: the system's text size makes all of it larger together (the host's zoom).
typedef struct {
  const char *id, *name;
  bool dark;
  Color main, raised, floating, sunken, hover, active, line, line_strong, fg, muted, subtle, accent, accent_fg, mention, danger, success, warning, mine, mine_fg, theirs, theirs_fg;
} Theme;
extern Theme theme;                                           // the one on the screen, with the accent and the bubbles that were chosen
extern uint64_t theme_turn;                                   // another number: another theme
typedef enum { LOOK_SYSTEM, LOOK_LIGHT, LOOK_DARK } LookMode;
typedef struct { LookMode mode; char light[32], dark[32], accent[16], mine[16], theirs[16]; bool rows; } Looks;   // "theme", "p:red" or "#rrggbb"
extern Looks looks;
void looks_set(const Looks *l);
void looks_system(bool dark);
const Theme *themes(bool dark, int *count);
typedef struct { const char *id, *name; Color color; } Swatch;
int swatches(const Theme *t, Swatch out[16]);
Color on_color(Color c, float least);                         // white or near black, whichever reads
Color mix(Color a, float k, Color b);

enum { MARGIN = 16, GAP = 8, CORNER = 26, BAR = 44 };

// ==== who is told of a touch =======================================================================
// Every file has a range of `what` of its own and says once what it does with it. Order: the last that was drawn is on top, as everywhere.
enum { IN_KIT = 1000, IN_ROOT = 1500, IN_CHATS = 2000, IN_TALK = 3000, IN_WRITE = 4000, IN_HEAD = 4500, IN_INFO = 5000, IN_EMOJI = 6000, IN_VIEWER = 6500, IN_SETTINGS = 7000, IN_SIGN = 8000, IN_VERIFY = 8500, IN_END = 9000 };
typedef struct {
  int from;                                                   // the range's
  void (*act)(AzHot h, float x, float y);
  bool (*hold)(AzHot h);
  AzGrab (*grab)(const AzHand *h);
  uint64_t (*which)(int what, int n);
  AzValue (*value)(int what, int n);
  void (*nudge)(int what, int n, int by);
  bool (*step)(float dt, double now);                         // always; true while something moves that isn't on a page or a sheet
} Part;
void ui_part(const Part *p);                                  // from x_start(), copied
void chats_start(void), talk_start(void), write_start(void), head_start(void), info_start(void), emoji_start(void), viewer_start(void), settings_start(void), sign_start(void), verify_start(void);
// A field of one line, by its id: told of each letter, and at the end.
void ui_typed(const char *id, void (*typed)(const char *text, bool done));

// ==== going places =================================================================================
AzPage chats_page(void);
void go_chat(const char *room, const char *event);            // over whatever is there; `event`: to that message. NULL: the latest
void go_thread(const char *room, const char *root);
void go_back(void);
const char *at_chat(void);                                    // the one that is open, or NULL
const char *at_space(void);                                   // NULL: all chats
void go_space(const char *id);
void open_info(const char *room);
void open_member(const char *room, const char *user);
void open_room_search(const char *room);
void open_pinned(const char *room);
void open_new_chat(void);
void open_add_to_space(const char *space);
void open_share_picker(void);                                 // what was shared to Chat itself: to whom?
void open_forward(const char *room, const Item *i);
void open_readers(const Reader *who, int n);
void open_reactors(const char *room, const Reaction *r);
void open_settings(const char *page);                         // NULL: the first
void open_recovery(void);
void open_verification(void);
void open_attachment(Draft *d, int i);
typedef enum { PICK_EMOJI, PICK_ANY } Picks;                  // ANY: stickers and GIFs too
typedef struct { enum { PICKED_EMOJI, PICKED_CUSTOM, PICKED_STICKER, PICKED_GIF } kind; const char *text, *address, *body, *mime; int w, h; int64_t bytes; } Picked;   // text: the emoji, or a shortcode
void open_emoji(const char *room, Picks picks, void (*picked)(void *of, const Picked *p), void *of);
// Out of `from` on the screen, and back into where `where` says it is by then.
void open_viewer(Talk *t, const Item *i, Rect from, AzCorners round, bool (*where)(void *of, const Item *i, Rect *r), void *of);
void sign_draw(float w, float h, Rect safe);
bool sign_step(float dt);

// ==== the conversation's parts =====================================================================
// A line laid out (bubble.c): made on any thread, never changes, drawn in whatever the theme is then.
typedef struct Bubble Bubble;
typedef struct { bool rows; float width; } BubbleLook;
Bubble *bubble_new(const Line *l, BubbleLook k);
void bubble_drop(Bubble *b);
float bubble_high(const Bubble *b);
float bubble_guess(const PageTall *p, BubbleLook k, bool dm);
void bubble_look_name(BubbleLook k, char out[32]);
// What in it can be touched: IN_TALK + one of these, n being the row's number on the screen. bubble_part says which reaction, photo or link it was.
enum { HIT_ROW = IN_TALK, HIT_QUOTE, HIT_MEDIA, HIT_FILE, HIT_CARD, HIT_THREAD, HIT_RETRY, HIT_READERS, HIT_RUN, HIT_REACTION, HIT_LINK, HIT_FACE, HIT_VOICE, HIT_WAVE, HIT_SPEED };
void bubble_draw(const Bubble *b, float x, float y, float alpha, int n);
int bubble_part(const Bubble *b, int what, float x, float y);  // within it; -1: none
Rect bubble_lift(const Bubble *b, AzCorners *round);          // what comes up when it is held
void bubble_draw_lifted(const Bubble *b, Rect r, float alpha);
Rect bubble_photo(const Bubble *b, int i, AzCorners *round);
AzRich *bubble_words(const Bubble *b, Vec2 *at);              // what of it can be chosen among, or NULL
const char *bubble_link(const Bubble *b, int part);
const char *bubble_spoken(const Bubble *b);
AzRich *rich_of(const char *text, const char *html, const char *prefix, AzSet s);   // html.c: a message's words
AzInk ink_of(bool mine);

// The bar at the head of a conversation and what is written at its foot. Each says how high it is.
float head_draw(Talk *t, float w, Rect safe, float alpha);
float write_draw(Talk *t, Draft *d, float w, float h, Rect safe, float alpha);
bool write_step(float dt);

// ==== parts (kit.c) ================================================================================
void kit_text(float x, float baseline, const char *s, float size, float weight, Color c, float max);
void avatar(Rect r, const char *face, const char *name, const char *id, float alpha);   // round; a square with round corners for a space: avatar_space
void avatar_space(Rect r, const char *face, const char *name, const char *id, float alpha);
void avatar_here(Rect r, const char *user, Color ground, float alpha);   // the dot
void kit_badge(float right, float y, Badge b, float alpha);
void kit_play(float x, float y, float size, float alpha);
void kit_ring(float x, float y, float size, float part, float alpha);    // of an upload
void kit_emoji(const char *key, float x, float y, float size, float alpha);   // in the middle: an emoji, or a picture by its mxc://
void kit_fade(Rect r, Color c, bool up);                      // a page's ground behind a bar, and out of it
float kit_empty(float w, float y, AzIcon icon, const char *title, const char *text);
typedef struct { const char *title; bool close, back; const char *done; bool can; int what; } KitBar;   // of a sheet: what, what + 1, what + 2: close, back, done
float kit_bar(float w, const KitBar *b, float alpha);
typedef struct { AzIcon icon; const char *title, *detail, *value; bool on, toggle, go, red, off, last; int what, n; const char *face, *face_id; } KitRow;   // icon AZ_NONE: none
float kit_row(float x, float y, float w, const KitRow *r, float alpha);
float kit_group(float x, float y, float w, const char *title, float high, float alpha);   // the ground its rows stand on; gives back where they begin
AzIcon file_icon(const char *name);
void open_choices(const AzChoices *c);

// ==== emoji (emoji.c, emotes.c, gifs.c) ============================================================
typedef struct { const char *code, *url, *body, *mime; int w, h; int64_t bytes; bool emoji, sticker; } Emote;
typedef struct { const char *id, *name; const Emote *emotes; int count; } EmotePack;
int emote_packs(const char *room, const EmotePack **out);
void emotes_want(const char *room);
const char *emote_named(const char *room, const char *code, int length);   // its address, or NULL
int emoji_find(const char *words, const char **out, int most);
