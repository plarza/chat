// Emoji, stickers and GIFs: what emoji.c, emoji_settings.c, core/meaning.c, core/emotes.c and core/gifs.c share. All of it with the lock, and none of it waits.
#pragma once
#include "app.h"

void open_emoji_settings(void);                               // your emoji and stickers, your reactions, the packs of rooms you use everywhere
void open_reactions_settings(void);                           // the four alone

// ==== every emoji there is, and finding one (core/meaning.c) =======================================
typedef struct { const char *text, *label; int group, skins; } Emoji;   // group: emojibase's, 0 to 9 without 2; skins: how many others there are of it, 0, 5 or 25
int emoji_count(void);
Emoji emoji_at(int i);
const char *emoji_skin(int i, int k);                         // k below 5: light to dark; 25: of two people, the five that are alike first
int emoji_index(const char *text);                            // which that is, whatever its skin; -1: none of these
int emoji_search(const char *words, int *out, int most);      // the best first
const char *emoji_yours(int i);                               // in the skin you last gave it
void emoji_give_skin(int i, int k);                           // -1: none
void emoji_used(const char *text);                            // it was picked: first among the recent ones, and a little higher when it is searched for
int emoji_recent(const char *const **out);                    // the last 24, latest first

// ==== your own and the rooms' (core/emotes.c). A pack is what MSC2545 says it is ===================
void emotes_start(void);                                      // once, before an account opens: emoji_start does it
uint64_t emotes_turn(void);                                   // another number: some pack is another one
bool emotes_known(const char *room);                          // that room's were read, though there may be none
typedef enum { EMOTE_EMOJI = 1, EMOTE_STICKER = 2, EMOTE_BOTH = 3 } EmoteUse;
typedef struct { const char *room, *key, *name; int count; } EmoteRoom;   // a room's pack that you use everywhere
typedef struct { bool known; const Emote *all; int count; const EmoteRoom *rooms; int room_count; } EmotesMine;
EmotesMine emotes_mine(void);                                 // as they will be once what you changed has gone out. The address of one on its way there is "file:…"
void emotes_edit(void);                                       // reads them anew from the server, for changing them
void emotes_clean(const char *typed, char *out, size_t room); // a name as it may be: a-z, 0-9, _ and -
bool emotes_taken(const char *code);
bool emotes_rename(const char *code, const char *to);         // false: that name is taken, and that was said
void emotes_use(const char *code, EmoteUse use);
void emotes_remove(const char *code);
void emotes_add(const char *code, const char *path, const char *mime, int w, int h);   // the file isn't yours any more
const char *emotes_file(const char *url);                     // of one that was added since the app was started: it needn't be fetched to be seen. Or NULL
void emotes_drop_room(const char *room, const char *key);     // not everywhere any more

// ==== GIFs (core/gifs.c): Discord's picker, which needs no account =================================
typedef struct { const char *id, *title, *address; int w, h; } Gif;             // moving WebP: shown, and sent
typedef struct { const char *name, *address; } GifKind;
typedef struct { const GifKind *kinds; int count; const Gif *trending; const char *problem; } GifHome;   // trending: what its tile shows, or NULL
typedef struct { const Gif *all; int count; const char *what, *problem; } GifsFound;   // what: the words they answer, "" for what is trending; NULL: nothing yet
GifHome gifs_home(void);
GifsFound gifs_found(void);                                   // the last answer stays until the next one is here
void gifs_want_home(void);
void gifs_want(const char *words, bool typed);                // "": what is trending; NULL: nothing. `typed`: more letters may come, so it waits a moment
void gifs_again(void);                                        // after a problem
const char *gif_file(const Gif *g, char *out, size_t room);   // its title as a file's name

// ==== an emoji in its own colours, at any size, for whoever draws one ==============================
void emoji_draw(const char *text, float x, float y, float size, float alpha);   // in the middle
void emoji_draw_scaled(const char *text, float x, float y, float size, float scale, float alpha);   // the same while it grows or shrinks

// ==== between emoji.c and emoji_settings.c =========================================================
enum { EM_SET = IN_EMOJI + 256 };                             // from here on what is touched is emoji_settings.c's
void emoji_settings_act(AzHot h);
AzGrab emoji_settings_grab(const AzHand *h);
uint64_t emoji_settings_which(int what, int n);
void emoji_settings_nudge(int what, int n, int by);
AzValue emoji_settings_value(int what, int n);
bool emoji_settings_hold(AzHot h);
bool emoji_settings_step(float dt);
int emoji_settings_actions(int what, int n, const char **names, int most);
void emoji_settings_acted(int what, int n, int i);
void emoji_settings_start(void);
