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
// In a window with a mouse the list stands beside the conversation wherever there is room for both, and what is told about a chat on the other side of it.
extern bool ui_mouse;                                         // the host has one: said before ui_open
extern void (*ui_call)(const char *room);                     // begins a call there, or joins it: the host's, NULL where it can't
extern void (*ui_call_at)(Rect r, float round);               // while there is one: where it stands. A width of 0: nowhere just now
void ui_calls(const char *room);                              // one goes on in that chat; NULL: none any more
typedef enum { KEY_SEEK, KEY_FIND, KEY_NEW, KEY_SETTINGS, KEY_DETAILS, KEY_NEXT, KEY_BEFORE } UiKey;
bool ui_key(UiKey k);                                         // of a keyboard; false: not now
void ui_drops(bool on);                                       // files are held over the window, to be let go of
bool ui_beside(void);                                         // the list and a conversation are both there just now
int ui_points(const AzHot *h);                                // what the mouse looks like there: 0 an arrow, 1 a hand, 2 what stands in words, 4 what pulls to the sides
void ui_close(void);

// ==== colours (theme.c) ============================================================================
// The web app's themes under their own names.
// The system's text size (up to Accessibility Medium, as before): every size of text goes through `sized`, and what holds text is as high as its text wants. The
// rest, margins, faces, icons, buttons, stays. The host sets text_scale (1 is the usual); layouts are made anew when it changes, as with another width.
extern float text_scale;
extern bool text_right;                                       // the phone's language runs from the right; the host sets it with text_scale
static inline float sized(float points) { return points * text_scale; }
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
// Your own words have one colour for the whole screen, deeper further down: a bubble has what is there where it stands. `y` is on the screen.
Color mine_at(float y);
extern float screen_high;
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
  int (*actions)(int what, int n, const char **names, int most);   // VoiceOver's own on a thing: what holding or swiping it offers
  void (*acted)(int what, int n, int i);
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
void go_here(const char *event);                              // to that message in the conversation on the screen, a chat or a thread, which stays as it is
bool my_face(Rect *r);                                        // where your picture stands on the home screen; false: it isn't there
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
typedef struct { bool rows; float width, text; bool right; } BubbleLook;   // text: text_scale; right: the phone's language runs from the right, and all stands on its other side
// Not in a frame for a message of more than WORDS_AT_ONCE bytes: those are laid out on another thread before their row comes in. An ordinary one takes microseconds; a long one
// whose words the system sets for the first time, slanted or in Arabic or Thai, takes several frames, though it is cut.
enum { WORDS_AT_ONCE = 1 << 10 };
Bubble *bubble_new(const Line *l, BubbleLook k);
void bubble_news(const Bubble *was, const Bubble *is);        // it is drawn in its place from now on: reactions there were none of before swell for a moment
Bubble *bubble_hold(Bubble *b);                               // counted: so many drops
void bubble_drop(Bubble *b);
float bubble_high(const Bubble *b);
float bubble_guess(const PageTall *p, BubbleLook k, bool dm);
void bubble_look_name(BubbleLook k, char out[32]);
// What in it can be touched: IN_TALK + one of these, n being the row's number on the screen. bubble_part says which reaction, photo or link it was.
enum { HIT_ROW = IN_TALK, HIT_QUOTE, HIT_MEDIA, HIT_FILE, HIT_CARD, HIT_THREAD, HIT_RETRY, HIT_READERS, HIT_RUN, HIT_REACTION, HIT_LINK, HIT_FACE, HIT_VOICE, HIT_WAVE, HIT_SPEED, HIT_ALL };   // ALL: it is longer than is shown
void bubble_draw(const Bubble *b, float x, float y, float alpha, int n);
void bubble_soon(const Bubble *b);                             // it comes into sight in a moment: its pictures and emoji are got ready
int bubble_part(const Bubble *b, int what, float x, float y);  // within it; -1: none
Rect bubble_lift(const Bubble *b, AzCorners *round);          // what comes up when it is held
void bubble_draw_lifted(const Bubble *b, Rect r, float alpha);
Rect bubble_photo(const Bubble *b, AzCorners *round);
bool bubble_reaction(const Bubble *b, const char *key, Rect *r);   // where its emoji is in it, as bubble_photo; false: nobody gave that one
AzRich *bubble_words(const Bubble *b, Vec2 *at);              // what of it can be chosen among, or NULL
const char *bubble_link(const Bubble *b, int part);           // where HIT_LINK goes; NULL: it was a spoiler, and is uncovered now
const char *bubble_spoken(const Bubble *b);
AzRich *rich_of(const char *text, const char *html, const char *prefix, AzSet s);   // html.c: a message's words
// The same, but no more than so many bytes of words: then it ends in … and `more` is true. More than 2^14 take longer than a frame has.
AzRich *rich_most(const char *text, const char *html, const char *prefix, AzSet s, size_t most, bool *more);
enum { WORDS_SHOWN = 1 << 14 };
// All of a long message, on a sheet (whole.c). `goes`: a link or a name in it was touched. `width`: the screen's.
void open_whole(const Item *i, float width, void (*goes)(void *of, const char *url), void *of);
bool rich_only_emotes(const char *html);                      // nothing but custom emoji, and few enough to be shown large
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
// Where a bar at the foot stands over `edge`, the keyboard's or the safe area's: as far from the foot of the screen as from its sides, and closer to a keyboard.
typedef struct { float side, over; } Stands;
Stands kit_stands(float edge, float safe_foot);
extern float bar_tall;                                        // how high the bar at the foot is just now
void kit_melt(Rect r, float whole, Color c, bool up);                      // what scrolls under a bar at the screen's edge: softer and paler towards it, without an edge
void kit_fade(Rect r, Color c, bool up);                      // a page's ground behind a bar, and out of it
float kit_empty(float w, float y, AzIcon icon, const char *title, const char *text);
typedef struct { const char *title, *done; bool can; int what; } KitBar;   // of a sheet; what: done
float kit_bar(float w, const KitBar *b, float alpha);
void kit_grabber(float w);                                    // of a sheet: what says that it can be taken away by hand
typedef struct { AzIcon icon; const char *title, *detail, *value; bool on, toggle, go, red, off, last; int what, n; const char *face, *face_id; } KitRow;   // icon AZ_NONE: none
float kit_row(float x, float y, float w, const KitRow *r, float alpha);
extern Color kit_ground;                                      // of the groups on a page that has light behind it; a 0: as ever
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

// ---- between the conversation (talk_page.c, held.c, lists.c) and the rest
void open_forward_many(const char *room, const Item *const *items, int n);   // pick.c: one choice of chats, all of them go there in their order. Held by whoever keeps them
void write_focus(bool on);                                    // write.c: the field of the chat that is on the screen is written in, or no more
bool write_enter(void);  // sends what waits in the chat that is open; false: nothing does
bool write_words_at(Rect *r);                                 // write.c: where the words of the field stand on the screen, from their first line's top; what is sent flies out of there
void chat_results(const char *room, Search *s, int at);       // the chat takes the search over (and frees it) and goes to its hit `at`, then on to the next and the one before
bool talk_flies(void);                                        // what was sent has just left the field: no hint stands under its words yet
void open_days(Talk *t, int64_t at, void (*went)(void *of, int64_t day), void *of);   // lists.c: a calendar of the days that have messages

// ==== between ui.c, theme.c and kit.c ==============================================================
void theme_start(void);                                       // reads what was chosen, before the first frame
bool theme_step(float dt);
void theme_again(void);                                       // the same colours, but something else that is drawn with them changed: the size of text
Theme theme_with(const Looks *l, bool dark);                  // what those looks would be, for a picture of them
bool theme_color(const Theme *t, const char *choice, Color *out);   // "p:red" or "#rrggbb" as it is in that theme; false: it has none of its own ("theme", NULL). A Swatch's id is "red"

// ---- from the list of chats (chats.c, newchat.c, pick.c)
void open_add_people(const char *room);                       // newchat.c: people to ask into a chat there is
void open_address(const char *typed);                         // newchat.c: an address or a link that was touched: the chat if you are in it, else what it is and whether to join
void ask_leave(const char *room, void (*left)(void *of), void *of);   // chats.c: "Leave …?", and leaves; `left` (may be NULL) once it has
void share_to(const char *room);                              // ui.c: what was shared goes into that chat's draft, which opens; NULL: it is thrown away

// ---- more parts (kit.c)
typedef enum { PILL, PILL_FIRST, PILL_RED, PILL_RED_FIRST } PillKind;   // FIRST: the one most will want, in the accent
void kit_pill(Rect r, int icon, const char *text, PillKind kind, bool can, float alpha, int what, int n);   // 44 high; az_pill_wide says how wide. icon AZ_NONE: none
float kit_row_high(float w, const KitRow *r);                 // how high kit_row makes it, for the ground that is drawn before
float kit_note(float x, float y, float w, const char *text, float alpha);   // under a group: what it means. Gives back how high that is
float kit_note_high(float w, const char *text);
float kit_words(float x, float y, float w, const char *text, float size, float weight, Color c, bool middle);   // a paragraph from its top; gives back its height. c.a 0: only that
float kit_head(float w, float y, AzIcon icon, const char *title, const char *text, Color tint, float alpha);   // of a sheet with one thing to decide: gives back where it ends
void kit_space_badge(float right, float top, int mentions, int chats, float alpha);
void kit_still(Rect r, const char *source, bool video, float round, float alpha);   // a message's picture, small, where the message is a line
void kit_switch(float x, float y, bool on, float alpha, int what, int n);           // it goes over by itself when `on` changes
Color name_tint(const char *id, bool dark);                  // for their name in a chat
Color face_tint(const char *id);                              // whose picture is a letter: the colour of it

// ---- over everything but what is held, the menus and what is said (ui.c): a photo that fills the screen, also over a sheet. One at a time; it says az_cover itself.
typedef struct {
  const char *name;                                           // for a screen reader and the robot
  void (*draw)(float w, float h, Rect safe);
  void (*back)(void);                                         // it is to go: when it has, ui_over(NULL)
  void (*pinch)(AzPhase phase, float scale, float x, float y);   // or NULL
  bool (*key)(int key);                                       // of a keyboard; or NULL. True: it was its
  bool light;                                                 // the clock over it is white: its own ground is black, whatever the theme
} Over;
void ui_over(const Over *o);                                  // copied
void over_away(void);                                         // it goes, if there is one: something comes that is to be seen

// ---- a page of its own over the conversation (detail.c), under the sheets
void detail_draw(float w, float h, Rect safe);
int detail_layers(AzLayer *out, int most);
AzGrab detail_grab(const AzHand *h);
bool detail_step(float dt);
bool detail_out(const char *room);                            // the picture and the name of that chat's head are out of it: whoever draws it leaves their place empty
typedef struct { Rect face, pill; float mid, wide; } HeadAt;  // the name on its glass: where its middle is, how wide it is
bool head_at(const char *room, HeadAt *at);                   // head.c: where they stand on the screen; false: they aren't there
// What was touched last, and where that stands by now: something comes out of it, and goes back.
typedef struct { int what; uint64_t which; Rect r; } Touched;
extern Touched ui_touched;
bool ui_finds(Touched *t);                                    // false: it isn't on the screen any more

// ---- the viewer (viewer.c)
bool viewer_out(const Message *m);                            // that picture is out of its place, over everything: whoever draws the place leaves it empty
bool viewer_has(const char *event);                           // the same, by its event
