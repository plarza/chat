// What the settings stand on: whether this device is trusted (trust.c), where you are signed in and who you are there (devices.c), what notifies you (tells.c).
// All of it with the lock. What is behind a `…_turn` is another once that number is. Everything here belongs to the account that is open, and is forgotten with it.
#pragma once
#include "chat.h"

void trust_begin(void), devices_begin(void), tells_begin(void);   // once, before an account opens
void yours_load(void);                                        // all of what follows, as the settings are opened: each page is there by the time it is reached

// ==== verifying, by emoji, numbers or a QR code ====================================================
typedef enum {
  TRUST_NONE,
  TRUST_ASKED,                                                // another device wants to be verified, or somebody else
  TRUST_ASKING,                                               // ours do: nobody has answered yet
  TRUST_READY,                                                // both are there: emoji, or a code
  TRUST_WAITS,                                                // for the other one
  TRUST_EMOJI,
  TRUST_NUMBERS,
  TRUST_SCANNED,                                              // the other one read our code: did it say so?
  TRUST_DONE,
  TRUST_CANCELLED,
  TRUST_LATE,                                                 // nobody answered in time
  TRUST_DIFFERS,                                              // what was compared wasn't the same
  TRUST_FAILED
} TrustStep;
typedef struct {
  TrustStep step;
  char asker[128];                                            // the device that asked, or who; empty: we did
  bool person;                                                // it is somebody else, not a device of yours
  struct { char symbol[32], name[48]; } emoji[8];
  int emoji_count, numbers[3];
  uint8_t qr[1024];                                           // TRUST_READY: what our code says
  int qr_length;                                              // 0: there is none, the other one can't scan
  uint64_t turn;
} Trust;
const Trust *trust(void);
bool trust_goes(void);                                        // something would be lost by leaving it
extern void (*trust_shows)(void);                             // it began, from here or from there: is to be seen
void trust_ask(void);                                         // your other devices
void trust_accept(void);
void trust_emoji(void);
void trust_scan(const void *code, size_t length);             // a code that isn't one is said, and nothing else happens
void trust_matches(bool same);
void trust_scanned(bool said);
void trust_end(void);                                         // left, whatever it was at

// Bytes as a QR code that a camera reads easily, its error correction the least (qr.c): one byte for each square, 1 is dark, `side` in a row. Gives back `side`, 0: too much.
enum { QR_SIDE = 81 };                                        // of the largest it makes
int qr_make(const uint8_t *bytes, int count, uint8_t out[static QR_SIDE * QR_SIDE]);

// ==== the recovery key =============================================================================
typedef struct {
  bool busy;
  const char *step;                                           // in words, while busy; or NULL
  int64_t done, of;                                           // of the messages' keys; `of` 0: not known
  const char *key;                                            // just made, until it was put away: shown on its own page until then, and never written anywhere
  uint64_t turn;
} KeyMade;
const KeyMade *key_made(void);
void key_make(bool another);                                  // the first, or one in place of the old, which stops working
void key_put_away(void);
void key_enter(const char *key, void (*done)(void *of, const char *problem), void *of);   // opens what is encrypted, on this device

// ==== another identity =============================================================================
typedef enum { RESET_NONE, RESET_BUSY, RESET_PASSWORD, RESET_PAGE } ResetStep;   // PASSWORD: it is asked for; PAGE: to be allowed on the account's page
ResetStep reset_step(void);
void reset_start(void);
void reset_password(const char *password);
void reset_page_again(void);                                  // the account's page, once more
void reset_cancel(void);

// ==== where you are signed in ======================================================================
typedef enum { DEVICE_PHONE, DEVICE_TABLET, DEVICE_LAPTOP, DEVICE_OTHER } DeviceKind;
typedef struct { const char *id, *name, *ip; int64_t seen; bool here; DeviceKind kind; } Device;   // name NULL: it has none
int devices(const Device **out);                              // this one first, then as they were last used
const Device *device(const char *id);
uint64_t devices_turn(void);
void devices_load(void);
void devices_again(void);                                     // nobody asked for it: what goes wrong isn't said
void device_rename(const char *id, const char *name);
typedef enum { OUT_DONE, OUT_PASSWORD, OUT_PAGE, OUT_FAILED } SignedOut;   // PAGE: it is done on the account's page, which was opened
void devices_sign_out(const char *const *ids, int count, const char *password, void (*done)(void *of, SignedOut how), void *of);
bool devices_busy(void);
const char *device_detail(const Device *d);                   // "23 min. ago · 203.0.113.7". Until the next frame

// ==== your profile =================================================================================
typedef struct {
  bool known;
  const char *banner, *on_dark, *on_light, *page;             // NULL: none. page: where the account is managed
  enum { PROFILE_NOTHING, PROFILE_NAME, PROFILE_FACE, PROFILE_BANNER } busy;
  uint64_t turn;
} Profile;
const Profile *profile(void);
void profile_name(const char *name);
void profile_face(const char *path);                          // a picture's file, ours to delete; NULL: no picture any more
void profile_banner(const char *path);
void profile_color(const char *hex);                          // "#rrggbb" or NULL
void color_pair(const char *hex, char dark[8], char light[8]);   // one that was picked, readable on dark and on light
// A picture's file made small enough to be somebody's, without what it says about itself, and on the server. `done` with the lock; `address` is its mxc://, or NULL.
void picture_send(const char *path, int side, void (*done)(void *of, const char *problem, const char *address), void *of);   // deletes the file (portrait.c)
typedef struct { const char *address, *mime; int w, h; int64_t bytes; } PictureSent;
void picture_send_told(const char *path, int side, void (*done)(void *of, const char *problem, const PictureSent *p), void *of);   // the same, and what became of it; `p` NULL: a problem
int ignored(const char *const **out);
void unignore(const char *id);

// ==== what notifies you ============================================================================
typedef struct {
  bool known;
  Tells groups, dms;                                          // ALL, MENTIONS or NOTHING
  bool mention, everyone, invites, calls;
  const char *const *words;
  int word_count;
  uint64_t turn;
} TellsNow;
typedef enum { TELLS_OF_MENTION, TELLS_OF_EVERYONE, TELLS_OF_INVITES, TELLS_OF_CALLS } TellsOf;
const TellsNow *tells(void);
void tells_load(void);
void tells_mode(bool dms, Tells t);                           // each shows at once, and is taken back with a word if the server says no
void tells_set(TellsOf what, bool on);
void tells_word(const char *word, bool on);
