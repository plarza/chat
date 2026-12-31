// What the files of a conversation share: items.c, talk.c, pages.c, lines.c, send.c, draft.c, links.c. All of it with the lock, unless it says otherwise.
#pragma once
#include "chat.h"
#include "session.h"
#include "task.h"

// ==== messages (items.c) ===========================================================================

// An item, and what is worked out once as it is read. Every Item a conversation gives out is one.
typedef struct {
  Item i;
  uint64_t key;                                               // which row it is, from its first moment to its place in history
  uint64_t event, local;                                      // hashes; `local`: of the file it goes out with. 0: none
  bool refused;                                               // it failed, and the engine won't try again by itself
  int link, link_length;                                      // in m.text: the first link
  const Item *const *parts;                                   // of photos sent together, shown as one
  int part_count;
} Made;
static inline const Made *made(const Item *i) { return (const Made *)i; }
static inline uint64_t hash_of(const char *s) { return s ? aza_hash(aza_str(s)) | 1 : 0; }
static inline uint64_t mixed(uint64_t a, uint64_t b) { a = (a ^ b * 0x9e3779b97f4a7c15u) * 0xd6e8feb86659fd93u; return (a ^ a >> 32) | 1; }
static inline bool same_text(const char *a, const char *b) { return a == b || (a && b && !strcmp(a, b)); }

typedef struct { uint64_t user; const char *name, *face; } Known;
typedef struct { int count; Known *of; } Folk;                // counted; who is in the chat, for those who only read
typedef struct { int count; const Item *of[]; } Items;        // counted, and holds them
int items_seen_by(const Items *in, const Item *i, Reader *out, int most, int *all_of_them);   // who has seen that one, the latest first
typedef struct { int64_t at; const Item *before, *after; int count; const Item *of[]; } Content;   // a page, and what is beside it. Counted
typedef struct { int count; const Line *of[]; } Lines;        // counted

typedef struct {                                              // how rows are read. Without the lock
  const char *root;                                           // of a thread: what answers it needn't say so
  const Folk *folk;
  const RowsShown *near;                                      // items that are there already, for the faces in them: as they are at that moment, for they move as rows come
  bool wants;                                                 // somebody in it isn't known by name: the members are needed
} Reading;
const void *item_read(const Rows *r, uint32_t row, void *reading);   // as rows_apply calls it
const Item *item_new(const char *id, ItemKind kind, const Message *m, const Item *const *parts, int part_count);   // a copy of all of it; `parts` are held
const Item *item_named(const Item *i, const Folk *folk);      // itself, held, if there is nothing to add
const Folk *folk_read(const Rows *r);
const Items *items_new(int count);                            // to be filled by its maker, whose holds it takes over
bool message_same(const Message *a, const Message *b, bool look);   // look: only what is seen of it
bool only_emoji(const char *text);
void key_expect(const char *local);                           // a file goes out under this name: the row that takes over has its key
uint64_t key_local(const char *local);
void keys_forget(void);

// ==== a conversation (talk.c) ======================================================================

typedef struct {
  int64_t at, time;
  float tall;
  int rows;                                                   // -1: not known
  uint16_t shape[18];
  uint8_t look;                                               // `tall` in which look; 0: in none
  bool shaped, timed, fetching;
  uint32_t turn;                                              // another number: what was read of it before isn't it any more
  uint64_t used, frame;                                       // `frame`: in which it was asked for last
  uint64_t looked;                                            // the Talk's `look` its lines were made in
  bool thin;                                                  // a link of it isn't known yet
  const Content *content;                                     // or NULL: not read
  const Lines *lines;
} Page;

typedef struct Feed Feed;
struct Talk {
  char *room, *root;
  TalkKind kind;
  int open, holds;                                            // holds: what is under way for it
  bool over;                                                  // the account ended, or it was too long ago
  uint64_t used, turn;
  Feed *feed;

  const Items *rows, *items;                                  // the engine's, and with what is on its way to it
  bool ready, whole, opened, looks;
  int64_t live;                                               // the first page that is live; 0: all is
  char *read_now, *read_to;
  const Folk *folk;
  char **typing;
  int typing_count;

  Page *pages;                                                // before what is live, oldest first
  int page_count, page_room, coming, kept;
  char *looks_of[256];                                        // names of looks, by Page.look
  AZA_LIST(int64_t) measured;
  uint64_t tick, frame;                                       // frame: how often talk_changes was asked: once in each

  const Lines *lines, *told;                                  // of what is live; as talk_changes said last
  bool stale, thin;
  uint64_t look, lines_look;                                  // another number: other lines, of the same messages; and that of `lines`
  uint64_t seen_turn, seen_look, seen_links;                  // as talk_changes was asked last
  char *highlighted, *revealed;
  bool deleted, updates, previews;
  AZA_LIST(uint64_t) unfolded;
  uint64_t rooms, links;
  int64_t tomorrow;
  bool dm;
  uint64_t *pins;
  int pin_count;
  uint64_t left;                                              // the line "New" stands after this one, for as long as you are here
  int64_t left_page;

  AZA_LIST(int64_t) changed;
  bool all_changed, loud;

  uint64_t marking, marked;                                   // the newest message as it is about to count as read, and as it did
  bool typing_said;
  uint64_t typed, typing_at;                                  // the last letter, and when it was last told
};

AzaPool *talk_pool(void);
void talk_hold(Talk *t);
void talk_drop(Talk *t);
void talk_moved(Talk *t, bool loud);                          // it is to be drawn again
void talk_show(Talk *t, bool loud);                           // puts `items` together anew
Talk *talk_of(const char *room, const char *root);            // one that is there and followed, or NULL
int64_t item_last(const Items *all);                          // the place of the last message, or -1
void talk_left_at(Talk *t, uint64_t key, int64_t page);

// ==== pages.c ======================================================================================

typedef struct { Page *pages; int count, coming; char **looks; } Table;
Table table_read(ChatEngine *e, const char *room, int64_t live, const int64_t *only, int n);   // these three without the lock, or with it
void table_free(Table *b);
int contents_read(ChatEngine *e, const char *room, const int64_t *at, int n, Reading *how, const Content **out);   // `out`: in the order of `at`, NULL where there is none
void pages_put(Talk *t, Table *b);                            // all of them, in place of those before
void pages_change(Talk *t, Table *b, const int64_t *ids, int n);
int page_place(const Talk *t, int64_t at, bool insert);       // -1: isn't there
void page_keep(Talk *t, Page *p, const Content *c);           // takes it over
const Content *page_content(Talk *t, Page *p);                // read now, if it has to be
const Item *pages_last(Talk *t);
void pages_measured(Talk *t);                                 // tells the store
void pages_clear(Talk *t);
void pages_renamed(Talk *t);
void page_changed(Talk *t, int64_t at);
static inline bool page_seen(const Talk *t, const Page *p) { return p->frame + 2 >= t->frame; }   // it is on the screen, or was a moment ago

// ==== lines.c ======================================================================================

#define NEW_KEY 3ull
#define TYPING_KEY 5ull
#define REPLIES_KEY 7ull
const Lines *lines_live(Talk *t, const Lines *was, bool *thin);
const Lines *lines_page(Talk *t, const Content *c, const Lines *was, bool *thin);
bool lines_differ(const Lines *a, const Lines *b);
uint64_t line_with(const Lines *all, const Item *i);          // the line a message is in, or 0

// ==== links.c ======================================================================================

const LinkInfo *link_about(AzaStr url, bool fetch, bool *known);
uint64_t links_turn(void);

// ==== send.c =======================================================================================

typedef struct { char *a, *b; } Pair;
typedef struct {
  char *text;                                                 // as it was written
  AZA_LIST(Pair) emotes;                                      // shortcode, address
  AZA_LIST(Pair) mentions;                                    // "@Mira", who
} Words;
void words_free(Words *w);
typedef enum { JOB_WORDS, JOB_FILES, JOB_STICKER, JOB_GIF } JobKind;
typedef struct Job {
  JobKind kind;
  Words words;
  char *says, *names;                                         // as it is sent: Markdown; and `mentions` as JSON, or NULL
  const Item *reply;
  Attachment **files;                                         // those that haven't gone yet
  int file_count;
  bool begun;                                                 // the first has gone, with the words
  char *url, *body, *mime;                                    // a sticker or a GIF
  int w, h;
  int64_t bytes;
  // send.c's own
  char id[40];
  bool asked;
  bool unwanted;                                              // a GIF that was deleted before it went. A file says so itself (Attachment.unwanted)
  int limit_asked;
  struct Outbox *box;
  struct Job *next;
} Job;
void job_send(const char *room, const char *root, Job *j);    // takes it over
void jobs_waiting(const char *room, const char *root, void (*each)(void *of, const Job *j), void *of);   // what would come back if none could go
int locals_of(const char *room, const char *root);
const Item *local_at(const char *room, const char *root, int i);
void locals_meet(Talk *t, const Items *rows);                 // those the engine has by now go
void locals_made(Talk *t);
void edit_send(const char *room, const char *root, const Item *i, const char *says, const Pair *emotes, int emote_count, const char *names);
void talk_ask(const Talk *t, const char *method, const char *more, bool loud);   // `more`: `,"key":…`, or ""

// ==== draft.c ======================================================================================

void draft_back(const char *room, const char *root, Job *j);  // what couldn't go; takes its files, words and reply
void draft_file_gone(const Attachment *a);                   // nobody wants it: what was kept of it, in case the app ends, goes
void draft_file_went(const char *room, const char *root, const Attachment *a, const char *words, const Item *reply);   // words, reply: what went with it, as it was sent, and what it answers; or NULL. The engine has it: that is kept until its event has an id
void drafts_meet(Talk *t, const Items *rows);                 // which of those have one by now, and which will never go: they come back
void drafts_read(void);                                       // without the lock: their file, before somebody needs it
