// What the list of chats shares with what is reached from it: new chats, the pickers, and search inside one chat (chats.c, newchat.c, pick.c, roomsearch.c).
#pragma once
#include "bars.h"

enum {
  CH_ROW = IN_CHATS, CH_HIT, CH_SPACE, CH_ALL, CH_ME, CH_FIELD, CH_ENDS, CH_NEW, CH_VERIFY, CH_JOIN, CH_DECLINE, CH_EVERY, CH_MORE, CH_AGAIN, CH_ADD, CH_START, CH_SIFT, CH_PEEK, CH_GROUND,
  NC_BAR = IN_CHATS + 128, NC_END = NC_BAR + 3, NC_FIELD, NC_CLEAR, NC_NAME, NC_PERSON, NC_CHOSEN, NC_CHAT,
  PK_BAR = IN_CHATS + 192, PK_END = PK_BAR + 3, PK_FIELD, PK_CLEAR, PK_ROW,
  RS_FIELD = IN_CHATS + 256, RS_CLEAR, RS_HIT, RS_AGAIN, RS_SIFT,
};
// The other files' part in it: chats.c is asked first and passes these on.
void newchat_act(AzHot h), pick_act(AzHot h), roomsearch_act(AzHot h);
uint64_t newchat_which(int what, int n), pick_which(int what, int n), roomsearch_which(int what, int n);
void newchat_start(void), pick_start(void), roomsearch_start(void);

// Everything here is laid out for a language that is read from the left. These put it where it belongs in one that runs from the right: seen in a mirror, but for what
// is written and drawn itself.
extern float mirror_wide;                                     // of the page or the sheet that is drawn; said first
static inline Rect flip(Rect r) { return text_right ? (Rect){mirror_wide - r.x - r.w, r.y, r.w, r.h} : r; }
static inline float flip_x(float x) { return text_right ? mirror_wide - x : x; }
static inline float put_text(float x, float y, const char *s, TextStyle t) {
  if (text_right && !(t.flags & TEXT_CENTER)) t.flags ^= TEXT_RIGHT;
  return az_text(flip_x(x), y, s, t);
}
static inline void put_words(float x, float y, const char *s, float size, float weight, Color c, float most) {
  if (s && *s) put_text(x, y, s, (TextStyle){.size = sized(size), .weight = weight, .color = c, .max = most});
}
static inline void put_icon(AzIcon icon, float x, float y, float size, Color c) { az_icon(icon, flip_x(x), y, size, c); }
static inline void put_fill(Rect r, float round, Color c) { az_fill(flip(r), round, c); }
static inline void put_hot(Rect r, int what, int n, const char *name) { az_hot(flip(r), what, n, name); }
static inline void put_piece(Rect r, int what, int n, float alpha) { bar_piece(flip(r), what, n, alpha); }
static inline void put_face(Rect r, const char *face, const char *name, const char *id, bool space, float alpha) { (space ? avatar_space : avatar)(flip(r), face, name, id, alpha); }
// A row that goes to the side, by how far it has gone from where it begins.
static inline float gone_by(const AzScroll *s) { return text_right ? s->end - s->at : s->at; }
static inline void across_area(AzScroll *s, Rect view, float end) {
  end = maxf(end, 0);
  if (text_right && s->end != end) s->at += end - s->end;     // it begins at its far end, and stays as far from there
  az_scroll_area(s, flip(view), end);
}

static inline uint64_t key_of(const char *id) { return aza_hash(aza_str(id)) | 1; }
static inline TextStyle set(float size, float weight, Color c) { return (TextStyle){.size = sized(size), .weight = weight, .color = c}; }

// A name or a line with what was looked for in it at full strength and the rest softer, its custom emoji as themselves. Laid out once and kept while it is drawn.
typedef struct { const char *words; const char *const (*emotes)[2]; int emote_count; float size, weight; int lines; float width; Color ink, lit; } Marked;
AzRich *marked(const char *text, const Marked *m);            // the cache's: for this frame

bool chats_seeks(void);                                       // something is looked for
void chats_seek_ends(void);
void chats_seek(void);                                        // what is written is looked for
void chats_step(int by);                                      // to the chat so many rows further down the list than the one that is open
float hit_high(void);
void hit_draw(const Hit *h, const char *words, bool where, Rect r, float alpha, int what, int n);   // where: it says in which chat
float chat_line_high(void);                                   // of a chat in a picker
void chat_line(const Chat *r, const char *words, float right, Rect at, float alpha, int what, int n);   // right: room that is left for what stands at its end
void row_ground(Rect r, int what, int n, float alpha);        // under a row that is pressed

// Where something is looked for, on glass. `ends`: what clears it once there is something in it, or 0.
void look_field(Rect r, const char *id, const char *text, const char *hint, float alpha, int what, int ends);
bool words_find(const char *text, const char *words);

// ---- who, when and what: small things to touch over the field (roomsearch.c). What is typed offers its own: a name "From Mira", a day "On 3 March".
typedef struct {
  char who[256], name[128], face[256], day[48];
  int64_t from, to;
  unsigned kinds;
  AzScroll scroll;
  const char *room;                                           // in one chat: its days can be picked from a calendar. NULL: everywhere
  void (*changed)(bool typed);                                // typed: what stood in the field is said by it now
} Sifter;
float sifter_high(void);
void sifter_draw(Sifter *s, const char *typed, float y, float w, float alpha, int what);
void sifter_act(Sifter *s, int n);
bool sifter_on(const Sifter *s);
void sifter_clear(Sifter *s);
Sift sifter_sift(const Sifter *s);
