// What only the system can do, for C to ask (host/*.m on a phone, tests/host.m on a Mac without a window). From any thread, with the lock or without; none waits.
// What is answered comes back with the lock held.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

void host_open(const char *url);
void host_copy(const char *text);
void host_copy_picture(const char *source);                   // a message's
void host_share(const char *text_or_path);
void host_save(const char *source, bool video, const char *name);   // to the photo library; says what came of it
void host_look(const char *source, const char *name, const char *mime);   // the system's viewer, for a file
void host_pick_photos(int most, void (*each)(void *of, const char *path, const char *name, bool last), void *of);   // path NULL: that one can't be read. Ours to delete
// Given up: one call without a path and without a name, `last`. Else each has a name, also one that can't be read.
void host_pick_files(void (*each)(void *of, const char *path, const char *name, bool last), void *of);
void host_pick_picture(void (*got)(void *of, const char *path), void *of);     // one, for a face or an emoji; NULL: none
void host_scan(void (*got)(void *of, const void *bytes, size_t length), void *of);   // a QR code; NULL: given up
void host_web_sign_in(const char *url, const char *scheme, void (*got)(void *of, const char *callback, const char *problem), void *of);
void host_web_page(const char *url);                          // over the app, for the account's own pages
void host_badge(int unread);
void host_ask_to_notify(void (*token)(const char *hex));      // each time there is one
int host_may_notify(void);                                    // -1: not asked yet
void host_open_settings(void);
void host_icon(const char *name);                             // NULL: its own
const char *host_icon_now(void);
void host_light(int which);                                   // 0 as the system, 1 light, 2 dark: the keyboard and the clock follow
void host_suggest(const char *room, const char *name, const char *face_path, bool dm);   // the share sheet and Siri know who you write to
void host_forget(const char *room);                           // NULL: all
typedef struct { const char *room, *text; const char *const *files; int file_count; } HostShared;
extern void (*host_shared)(const HostShared *s);              // the share sheet left something; true when it was taken over is up to who is called: files are ours then
extern void (*host_opened)(const char *room, const char *event);   // a notification, a link, a suggestion
extern const char *(*host_on_screen)(void);                   // the chat that is looked at: nothing is said of it

// The last photos, for the row over the composer: without a right to them there are none, and the picker is what there is. `count` below 0: he hasn't been asked.
void host_recent_photos(int most, void (*got)(void *of, const char *const *ids, int count), void *of);
void host_take_recent(const char *id, void (*got)(void *of, const char *path, const char *name), void *of);   // photo.h shows them as "recent:<id>"
void host_camera(void (*got)(void *of, const char *path, const char *name), void *of);                      // NULL: given up

// ---- the Keychain: the same items the app before had
typedef enum { KEYCHAIN_OK, KEYCHAIN_NONE, KEYCHAIN_LOCKED, KEYCHAIN_FAILED } Keychain;
Keychain keychain_get(const char *name, char **json);         // may wait; from malloc
Keychain keychain_set(const char *name, const char *json);
Keychain keychain_delete(const char *name);
void host_when_unlocked(void (*f)(void));                     // the phone was opened for the first time since it was started
const char *host_folder(void);                                // the app group's Application Support
const char *host_device_name(void);
// Time to finish in the background.
void host_hold_awake(void);
void host_let_sleep(void);
double host_time_left(void);

// ---- asked for by the host itself, or missing above
void host_ask_photos(void (*may)(void *of, bool yes), void *of);   // for host_recent_photos: asks the first time, answers what was said since
void host_clear(const char *room);                            // its notifications go: it has been read
void host_clock(bool shown);                                  // the clock and all beside it: the viewer hides them with its own bars
bool host_push_sandbox(void);                                 // this build's tokens are from Apple's sandbox: it was signed for development, whatever it was built as
