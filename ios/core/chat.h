// All that Chat knows and can do, for whoever draws it: plain C, no Apple in it.
//
// One lock guards everything here: the engine's az_lock. Whoever draws has it already. What the engine answers comes on its own thread: `ask` and its kin take the
// lock before they call back; `follow` doesn't, so that a long list is read without holding up a frame, and takes it itself to put the result in place.
// Whoever changes something that can be seen calls az_wake().
//
// Things are counted and never change once made (aza_snap_…): a message that is edited is another one. Texts end in a 0, NULL is none. Times are Unix milliseconds.
#pragma once
#ifdef __wasm__                                               // what this is called, where the app speaks of itself
#define DEVICE "browser"
#define SIGNS_IN_AS "Chat in Chrome"
#define SAVES_IT "Download"
#else
#define DEVICE "iPhone"
#define SIGNS_IN_AS "Chat on iPhone"
#define SAVES_IT "Save to Photos"
#endif
#include "json.h"
#include "rows.h"
#include "snap.h"
#include "ui.h"                                               // az_lock, az_wake, az_say

// ==== the engine (engine.c) ========================================================================
// One account at a time, over the background, where its files are closed: what is asked meanwhile waits until it is open again.

// `problem`: in words for people, or NULL. `answer`: until this returns; NULL when there is none. With the lock. Once, whatever happens, also when the account ends.
typedef void (*Answered)(void *of, const char *problem, const AzaJson *answer);
void ask(const char *method, const char *json, Answered done, void *of);        // `done` may be NULL
void ask_quietly(const char *method, const char *json);
void ask_loudly(const char *method, const char *json);                          // what goes wrong is said (say_problem)
void ask_server(const char *verb, const char *path, const char *json, Answered done, void *of);   // the client-server API itself, as the session
typedef void (*Listed)(void *of, const char *problem, const ChatBytes *rows);   // without the lock
ChatTicket ask_list(const char *method, const char *json, Listed done, void *of);   // for ask_cancel (engine.h), which knows it also while it waits
// JSON for these: json_of("{s:s,s:b,s:i,s:j}", "roomId", room, "on", true, "count", n, "content", raw), to be freed. s text or null, b, i int64, d double, j JSON as it is, a a NULL-ended list of texts.
char *json_of(const char *shape, ...);
// Every whole number goes in as an int64_t, whatever it is written as: an `int` where `i` is would be read with whatever lies beside it.
// A list written on the spot stands in brackets of its own, ((const char *[]){"a", "b", NULL}): this is a macro.
#define JSON_ONE(x) _Generic((x), bool: (int64_t)(x), int: (int64_t)(x), unsigned: (int64_t)(x), long: (int64_t)(x), unsigned long: (int64_t)(x), long long: (int64_t)(x), \
  unsigned long long: (int64_t)(x), default: (x))
#define JSON_NEXT() JSON_REST
#define JSON_REST(x, ...) , JSON_ONE(x) __VA_OPT__(JSON_NEXT JSON_NOW (__VA_ARGS__))
#define JSON_NOW ()
#define JSON_1(...) JSON_2(JSON_2(JSON_2(JSON_2(__VA_ARGS__))))
#define JSON_2(...) JSON_3(JSON_3(JSON_3(JSON_3(__VA_ARGS__))))
#define JSON_3(...) __VA_ARGS__
#define json_of(shape, ...) json_of(shape __VA_OPT__(JSON_1(JSON_REST(__VA_ARGS__))))

// A topic from now until `unfollow`, over any number of openings; first: what was shown before goes. Without the lock, in order, never two at once.
typedef struct Follow Follow;
Follow *follow(const char *topic, void (*changed)(void *of, RowsUpdate update, bool first), void *of);
Follow *follow_state(const char *topic, void (*changed)(void *of, const AzaJson *state), void *of);   // one that is a single row of JSON; with the lock
// Nothing is called any more once this returns; not from its own callback. One of `follow` is let go of without the lock: its callback may be waiting for just that
// (session.h: unfollow_soon). One of `follow_state` with it or without.
void unfollow(Follow *f);
ChatEngine *engine_now(void);                                 // for what is read at once, with the lock; NULL while it is closed

// ==== you (session.c) ==============================================================================

typedef enum { YOU_BOOTING, YOU_SIGNED_OUT, YOU_SIGNING_IN, YOU_OPENING, YOU_READY, YOU_FAILED } YouAre;
typedef enum { RECOVERY_UNKNOWN, RECOVERY_ON, RECOVERY_OFF, RECOVERY_INCOMPLETE } Recovery;
typedef struct {
  YouAre are;
  const char *why;                                            // YOU_FAILED: in words
  const char *id, *device, *homeserver, *name, *face;
  bool syncing, offline;
  int verified, other_devices;                                // -1: not known yet
  Recovery recovery;
  bool known;                                                 // what follows was read from the account
  bool receipts, typing, presence;                            // what others may see
  // YOU_SIGNED_OUT, but nobody chose that: who is asked to sign in again, and where. Their messages, keys, drafts and what was to go out are all still here, and
  // go on when they do. NULL: nobody. `ended`: the server ended this device for good, and what is in no backup would go with it: theirs to say (you_forget).
  const char *again, *again_server;
  bool ended;
} You;
const You *you(void);
void you_boot(void);
void you_front(bool on);                                      // the app is in front, or away
void you_sign_out(void);
void you_forget(void);                                        // `again`: nothing of theirs stays on this phone, keys neither
void you_privacy(int receipts, int typing, int presence);     // -1: as it is
typedef struct { bool oauth, password; } HowToSignIn;
void sign_in_find(const char *server, void (*found)(void *of, const char *problem, HowToSignIn how), void *of);
void sign_in_web(void (*done)(void *of, const char *problem), void *of);       // problem "" is: given up by hand
void sign_in_password(const char *user, const char *password, void (*done)(void *of, const char *problem), void *of);
// Called with the lock when an account has opened, and when it has ended: every part forgets then what was the account's.
void when_open(void (*f)(void));
void when_ended(void (*f)(void));
bool you_keeps(void);                                         // asked while when_ended is told: only the session is over. What lies on the disk stays
void when_settings(void (*f)(const AzaJson *settings));       // the `settings` topic: reactions, spaceOrder, ignored, privacy
void busy(int by);                                            // +1, -1: something is on its way out; the app isn't put to sleep before it went

// ---- what is kept on this phone, under the names the app before used (NSUserDefaults), so nothing has to be set again
bool keep_bool(const char *name, bool otherwise);
void keep_set_bool(const char *name, bool on);
const char *keep_text(const char *name);                      // until it is set again
void keep_set_text(const char *name, const char *text);       // NULL: gone
const AzaJson *keep_json(AzaArena *arena, const char *name);  // dictionaries and lists
void keep_set_json(const char *name, const char *json);

typedef struct {
  bool swipe_to_reply, reply_rightwards, double_tap, swipe_back, haptics, deleted, updates, previews, previews_encrypted;
} Prefs;
extern Prefs prefs;
void prefs_save(void);

// ==== chats (rooms.c) ==============================================================================

typedef enum { TELLS_DEFAULT, TELLS_ALL, TELLS_MENTIONS, TELLS_NOTHING } Tells;
typedef struct {
  const char *who, *text, *still;                             // still: a picture's source, or NULL
  int64_t at;
  bool mine, sending, failed, update;                         // update: about the chat itself, and names who already
} Latest;
typedef struct {
  const char *id, *name, *face, *topic, *alias, *inviter, *with;   // with: the other one, in a chat of two
  bool dm, space, encrypted, favourite, low, invite, marked, call;
  int members, unread, notifications, mentions;
  Tells tells;
  Latest latest, message;                                     // message: the last that isn't an update; `at` 0: none
  const char *const *pinned, *const *typing;
  int pinned_count, typing_count;
} Chat;
typedef struct { int count; bool mention, dot, named; } Badge;   // named: a mention in a chat of more than two: "@ 3"
Badge room_badge(const Chat *r);
const Chat *room(const char *id);                             // or NULL. Until the lock is let go of; aza_snap_hold for longer
bool rooms_loaded(void);
uint64_t rooms_turn(void);                                    // another number: something about the list is another
typedef enum { GROUP_INVITES, GROUP_PINNED, GROUP_RECENT, GROUP_LOW } Group;
typedef struct { Group group; const Chat *const *rooms; int count; } Section;
int rooms_sections(const char *space, Section out[4]);        // space NULL: all. Without spaces themselves
int rooms_waiting(const char *besides);                       // chats with something for you
typedef struct { const char *id, *name, *face; int level; const char *const *inside; int inside_count; bool editable; } Space;
int spaces(const Space *const **out);                         // all levels
int spaces_top(const Space *const **out);                     // yours, in your order
const Space *space_of(const char *room);
void space_badge(const Space *s, int *mentions, int *chats);
// Each shows at once, and is taken back with a word if the server says no.
void room_tell(const char *id, Tells t);
void room_read(const char *id);
void room_unread(const char *id);
void room_favourite(const char *id, bool on);
void room_low(const char *id, bool on);
void room_to_space(const char *id, const char *space);
void room_from_space(const char *id, const char *space);
void space_move(const char *id, const char *before);          // NULL: last
void room_join(const char *id, Answered done, void *of);
void room_leave(const char *id, Answered done, void *of);
void room_wrote(const char *id);                              // something of yours went there: the share sheet and Siri know who you write to

// ---- people (people.c)
typedef struct { const char *id, *name, *face, *membership; int power; } Member;
void members(const char *room, void (*got)(void *of, const char *problem, const Member *m, int n), void *of);   // with the lock; until it returns
typedef enum { HERE_UNKNOWN, HERE_ONLINE, HERE_AWAY, HERE_OFFLINE } Here;
Here here(const char *user);                                  // asked while drawing: who is asked for is watched, and let go of once nobody asks
Color name_color(const char *user, bool dark, Color otherwise);
void name_color_set(const char *on_dark, const char *on_light);   // yours; NULL: none
const char *short_name(const char *user);                     // "@mira:aza.network" is mira. Until the next frame
extern const char *reactions[4];                              // yours, in your order
void reactions_set(int i, const char *key);
void reactions_move(int from, int to);

// ==== a conversation (talk.c, pages.c, send.c) =====================================================

typedef enum {                                                // as the engine numbers them
  SAID_TEXT, SAID_QUIET, SAID_EMOTE, SAID_IMAGE, SAID_VIDEO, SAID_AUDIO, SAID_VOICE, SAID_FILE, SAID_STICKER, SAID_LOCATION, SAID_POLL, SAID_DELETED, SAID_LOCKED, SAID_EVENT, SAID_CALL, SAID_UNKNOWN
} Said;
typedef struct { const char *source; int w, h; bool moves; const char *blur; } Media;   // source: what chat_media takes; NULL: none
typedef struct { const char *key; bool mine; const char *const *who; int count; } Reaction;
typedef struct { const char *who, *name, *face; int64_t at; } Reader;
typedef struct { const char *event, *who, *name, *text, *still, *face; int w, h; bool ready; } Quote;   // still: the picture it was, w by h where that is known
typedef struct Message {
  const char *event, *txn, *who, *name, *face;
  int64_t at;
  Said said;
  const char *text, *html, *file;                             // text of a picture or a file: what is written with it, or NULL. Whoever is named in it stands there as "@Mira"
  const char *typed;                                          // the same as it was sent, where that is something else: with an address behind each name. Else NULL
  Media media, thumb;
  int64_t bytes, lasts;                                       // of a file; of a recording, in milliseconds
  bool mine, edited, editable, can_reply, jumbo, sending, failed, update;
  double gone;                                                // of an upload, 0 to 1; below 0: it isn't one
  const Reaction *reactions;
  const Reader *readers;                                      // who read this far and no further, latest first
  const Quote *reply;                                         // or NULL
  const char *const *mentions, *const *answers;               // answers: a poll's
  int reaction_count, reader_count, mention_count, answer_count, thread_count;
  const char *thread_latest;
  const uint8_t *wave;                                        // a voice message's, 0 to 255; or NULL
  int wave_count;
  Reader thread_who;                                          // the last who replied there; `who` NULL: nobody
} Message;
typedef enum { ITEM_MESSAGE, ITEM_DAY, ITEM_READ, ITEM_START } ItemKind;
typedef struct { const char *id; ItemKind kind; int64_t at; Message m; } Item;   // counted
const char *message_words(const Message *m, char *room, size_t size);            // one line of it, for a list or a quote

typedef enum { LINE_MESSAGE, LINE_NOTICE, LINE_CALL, LINE_RUN, LINE_DAY, LINE_NEW, LINE_TYPING, LINE_REPLIES } LineKind;
typedef struct LinkInfo { const char *url, *title, *detail, *site, *image; int w, h; } LinkInfo;   // counted
// A row of the conversation, and all that its look hangs on. Counted. Two that are the same look the same.
typedef struct {
  uint64_t key;                                               // which row it is, for as long as it is there: a message's on its way is the same as once it has gone
  LineKind kind;
  const Item *item;                                           // LINE_MESSAGE
  const Item *const *photos;                                  // more than one: sent together, shown as one
  int photo_count;
  bool grouped, tail;                                         // it goes on from the one before; none goes on from it
  bool dm, in_thread, highlighted, pinned, for_you, latest_mine;
  int seen;                                                   // latest_mine: by how many
  const LinkInfo *link;
  const char *text;                                           // of the others: "Yesterday", "3 changes"
  const char *const *each;                                    // LINE_RUN that is open
  int each_count, more;                                       // more: LINE_REPLIES' number
  const Reader *typing;                                       // LINE_TYPING; and for latest_mine the last few who have seen it
  int typing_count;
} Line;
bool line_same(const Line *a, const Line *b);

typedef struct Talk Talk;
typedef enum { TALK_ROOM, TALK_THREAD, TALK_PINNED } TalkKind;
// Opens at once with what is known of it; the eight last used stay ready. Closing it is letting go of it.
Talk *talk_open(const char *room, TalkKind kind, const char *root);
void talk_close(Talk *t);
void talk_warm(void);                                         // the chats at the top of the list, one after the other, while nothing else is done
const char *talk_room(const Talk *t);
bool talk_ready(const Talk *t);
bool talk_whole(const Talk *t);                               // all of it is on this phone
const char *talk_read_to(const Talk *t);                      // the last you have read, when it was opened
uint64_t talk_turn(const Talk *t);
const Item *const *talk_items(const Talk *t, int *count);     // what is live
// What its lines are made with beside its messages. Another view makes other lines.
typedef struct { bool deleted, updates, previews; const char *highlighted, *revealed; } View;
void talk_view(Talk *t, const View *v);
void talk_unfold(Talk *t, uint64_t line);                     // a run: open, closed
// Pages for az_long: LIVE is the last. Rows of a page are read in the frame they are asked for in, and kept while they are near.
#define LIVE INT64_MAX
int talk_pages(Talk *t);
int64_t talk_page(Talk *t, int i);
const Line *const *talk_lines(Talk *t, int64_t page, int *count);
void talk_near(Talk *t, int64_t from, int64_t to);
int64_t talk_page_time(Talk *t, int64_t page);
typedef struct { bool known; float tall; int rows; double shape[18]; bool shaped; } PageTall;   // shape: core/archive_pages.c says what each is
PageTall talk_page_tall(Talk *t, int64_t page, const char *look);
void talk_measured(Talk *t, int64_t page, float tall, const char *look);
int talk_unmeasured(Talk *t, const char *look, int64_t below, int64_t *out, int most);   // for whoever lays them all out while nothing else is done
const Line **talk_lines_quietly(Talk *t, int64_t page, int *count);   // without the lock, from any thread; to be let go of with lines_free
void lines_free(const Line **lines, int count);
// Which of its lines changed since the last time this was asked: page numbers; -1 for all.
int talk_changes(Talk *t, int64_t *out, int most, bool *quiet);
bool talk_find(Talk *t, const char *event, int64_t ms, int64_t *page, uint64_t *key);   // event NULL: that moment
int talk_photos(Talk *t, const char *around, const Item ***out, int *at);     // the pictures near one, for the viewer; to be freed

void talk_mark_read(Talk *t);
void talk_typing(Talk *t, bool on);
void talk_react(Talk *t, const Item *i, const char *key);
void talk_edit(Talk *t, const Item *i, const char *text, const char *const (*emotes)[2], int emote_count);
void talk_delete(Talk *t, const Item *i);
void talk_retry(Talk *t, const Item *i);
void talk_pin(Talk *t, const Item *i, bool on);
void talk_forward(const char *from, const Item *i, const char *to);
int talk_seen_by(Talk *t, const Item *i, Reader *out, int most);
const LinkInfo *link_info(const char *url);                   // NULL while it is fetched, or if there is nothing to it
const char *first_link(const char *text, int *length);

// ---- what you are writing (draft.c): the text, what it answers or corrects, and what goes with it. One for each chat and thread, kept until it is sent.
typedef struct Attachment Attachment;                         // attach.h
typedef struct {
  char *text;
  int from, to;                                               // what is chosen in it
  const Item *reply, *edit;
  char *correction;                                           // while `edit`: `text` waits underneath
  Attachment **files;
  int file_count, reading;                                    // reading: how many are still being read
  const char *(*emotes)[2];                                   // shortcode, address: those picked for it
  int emote_count;
  const char *(*mentions)[2];                                 // name as it stands in the text, user: those picked with @. Sent as m.mentions, and the text says them as links
  int mention_count;
  bool room_mention;                                          // @room
} Draft;
Draft *draft(const char *room, const char *root);
const char *draft_text(const Draft *d);
void draft_set(Draft *d, const char *text, int from, int to);
void draft_reply(Draft *d, const Item *i);                    // NULL: no more
void draft_edit(Draft *d, const Item *i);
void draft_attach(Draft *d, Attachment *a);
void draft_detach(Draft *d, int i);
void draft_emote(Draft *d, const char *code, const char *address);
void draft_mention(Draft *d, const char *name, const char *user);
bool draft_can_send(const Draft *d);
void draft_send(Draft *d, Talk *t);                           // it stands in the conversation in the next frame; what can't go comes back into the draft
void draft_send_sticker(Draft *d, Talk *t, const char *url, const char *body, int w, int h, const char *kind, int64_t bytes);
void draft_send_gif(Draft *d, Talk *t, const char *url, const char *name, int w, int h);
void drafts_flush(void);

// ==== finding (search.c) ===========================================================================
typedef struct {
  const char *event, *room, *who, *name, *face, *text;
  int64_t at;
  const char *const (*emotes)[2];                             // custom emoji in its text: ":box:", address
  int emote_count;
  const char *still;                                          // of a photo or a video that was looked for as such: its picture; or NULL
} Hit;                                                        // counted; the same one for as long as it is found
// looking: an answer is on its way, and these are the last one's until then. arriving: history is still coming to this phone, so there may be more. failed: search_more tries again.
typedef struct { const Hit *const *hits; int count; bool more, looking; uint64_t turn; bool arriving, failed; } Found;
typedef struct Search Search;
Search *search_new(void);
void search_free(Search *s);
void search_for(Search *s, const char *words, const char *const *in, int in_count);   // in NULL: everywhere
void search_more(Search *s);
const Found *search_found(const Search *s);
// The same, and only what one person said, from one moment and before another, and of some kinds. Any of them is enough without words. NULL, 0: all.
typedef enum { FIND_PHOTOS = 1, FIND_LINKS = 2, FIND_FILES = 4, FIND_VOICE = 8 } FindKind;   // photos: videos too
typedef struct { const char *who; int64_t from, to; unsigned kinds; } Sift;
void search_sift(Search *s, const char *words, const char *const *in, int in_count, const Sift *sift);

// ---- who and what there is to write to (directory.c)
// What somebody types or pastes: "@mira:aza.network", "#cats:aza.network", "!id:server", or a link to one of them (matrix.to, matrix:).
typedef enum { ADDRESS_NONE, ADDRESS_USER, ADDRESS_ROOM } AddressKind;
typedef struct { AddressKind kind; char is[256], event[256], via[4][64]; int vias; } Address;
bool address_in(const char *typed, Address *out);
typedef struct {
  const char *id, *name, *face, *topic, *alias;
  int members;                                                // of a chat; below 0: not known
  bool person, space, knock;                                  // knock: one asks to be let in
} Listing;                                                    // counted
typedef struct { const Listing *const *all; int count; bool looking; uint64_t turn; } Listings;
typedef struct Directory Directory;
Directory *directory_new(void);
void directory_free(Directory *d);
// People you know at once, from the chats you have; then those the server knows; and the chat an address or a link leads to. "" is those you wrote with last.
void directory_for(Directory *d, const char *typed);
const Listings *directory_found(const Directory *d);
void directory_join(const Address *a, Answered done, void *of);   // the answer: a text, the chat's id
// Where the words somebody looks for stand in a text, in bytes, in order and none over another: case, accents and width aside, inside words too. Below 0: one of them isn't there.
int words_in(const char *text, const char *words, int (*out)[2], int most);

// ==== words (format.c) =============================================================================
// All of them until the next frame, in the phone's language and its 12 or 24 hours.
const char *time_of(int64_t at);                              // 14:05
const char *day_of(int64_t at);                               // Today, Yesterday, Monday, 3 March
const char *list_time(int64_t at);                            // 14:05, Yesterday, Mon, 3 Mar
const char *month_of(int64_t at);
const char *size_of(int64_t bytes);
const char *lasts_of(int64_t ms);                             // 1:04
const char *say(const char *format, ...) __attribute__((format(printf, 1, 2)));   // put together, until the next frame
bool same_day(int64_t a, int64_t b);
int64_t day_starts(int64_t at);
void say_problem(const char *what);                           // az_say, as something that went wrong; it is felt too
const char *when_of(int64_t at);                              // a moment: 14:05, Yesterday 21:55, 3 Mar 21:55
const char *moment_of(int64_t at);                            // its day too, always: 3 Mar, 21:55
void format_start(void);                                      // makes ready for all of these, on a thread of its own
extern int64_t format_now;                                    // for tests and pictures: what time it is; 0: what the clock says

// ---- several messages chosen at once, to be sent on, copied, saved or deleted (ui/talk_page.c)
void talk_forward_many(const char *from, const Item *const *items, int n, const char *to);   // in their order
// The same, and it tells what came of it: `done`, once, with the lock, maybe before this returns. `left`: the messages (and photos of several) that didn't go, in their
// order, until it returns; talk_forward_again sends just those. `problem`: why, in words, or NULL: all of them went. Without `done` a problem is said (say_problem).
typedef void (*Forwarded)(void *of, const char *problem, const char *const *left, int left_count);
void talk_forward_told(const char *from, const Item *const *items, int n, const char *to, Forwarded done, void *of);
void talk_forward_again(const char *from, const char *const *events, int n, const char *to, Forwarded done, void *of);
void talk_delete_many(Talk *t, const Item *const *items, int n);
// The days of a month that have messages, a bit for each, 1 << 0 is the first; from the pages' times, at once. `month`: any moment in it
uint32_t talk_days(Talk *t, int64_t month);

// ---- asked for by ui/head.c and ui/write.c
const char *talk_root(const Talk *t);                         // a thread's first message, as talk_open was given it; NULL: the chat itself, or its pins

// ---- for the host (keep.m)
void prefs_load(void);                                        // `prefs` as they were kept: before anything is drawn. Until then they are what is usual

// ---- a conversation, more of it (talk.c, pages.c)
// The engine for whoever is without the lock: it isn't closed until it was given back. NULL while it is closed. Not for long: a page or a few (engine.c)
ChatEngine *engine_hold(void);
void engine_let_go(ChatEngine *e);                            // NULL is fine
// Whether the end of it is on the screen and the app is looked at, each time that is another: only then is what comes read as it comes, with no line "New" before it.
// talk_mark_read says true by itself; what stood there for 256 ms is read, and `false` takes back what wasn't yet.
void talk_look(Talk *t, bool at_end);
bool talk_new(Talk *t, int64_t *page, uint64_t *key);         // where the line "New" stands: where you left off
int talk_coming(const Talk *t);                               // pages from before the first that aren't on this phone yet
// line_same says that two look the same, not that they are: the ids and what may be done with a message are in the newest one, so take `item` from there.
// What is still being made ready here has "attach:<id>" as its Media.source, or a GIF's https address, and no `event`: the keys of media.h with it are that picture's.
void you_work(int by);                                        // +1, -1: the account is open for as long, though the app is away: a notification is answered (session.c)
void you_out_of_time(void);                                   // iOS takes the app the time it had in the background: the store is closed now, whatever is on its way (session.c)
