// Pictures by their names (media.m): what az_photo is given anywhere in Chat. What stands behind the colon is as it is, never escaped.
//
//   face:<mxc://…>       somebody's, or a chat's: the server's thumbnail, in one of a few sizes
//   media:<source>       a message's picture, by Media.source: a thumbnail as large as is wanted, or the file itself where nobody can make one. It stands still
//   still:<source>       the same, small, as it lies on the phone: there at once, or it isn't at all. For AzPhoto.small, and wherever a picture is a few points large
//   whole:<source>       the file itself: for the viewer, and for what moves (Media.moves), which moves then
//   emote:<mxc://…>      a custom emoji or a sticker, moving if it does
//   attach:<id>          one that is being written: Attachment.preview
//   recent:<id>          one of the photo library, as host_recent_photos names it
//   file:<path>          a file of ours
//   gif:<https://…>      from the GIF search, not through the homeserver
//   map:<lat>,<lon>      the place on a map; map-dark: the same for a dark theme
//
// A <source> may also be what is still being made ready here: "attach:<id>", or a GIF's https address. It is that picture then, whatever the kind.
//
// A key is made with say("media:%s", source), or kept by whoever draws it again and again.
#pragma once
#include "chat.h"
#include "photo.h"

void media_start(void);                                       // once, before an account opens: the finder, the engine's small pictures, and what the network costs

void media_again(const char *key);                            // az_photo_again after a failure, and past the copy that is kept: that one may be what is broken

// A message's whole file, decrypted, on the disk under its own name while it is held. `done` with the lock; `path` NULL: `problem` says why, in words.
// Asked for twice, it is fetched once. `again`: past what is kept, after a failure.
typedef struct MediaFile MediaFile;
typedef void (*MediaGot)(void *of, const char *problem, MediaFile *file);   // yours: media_file_drop
void media_file(const char *source, const char *name, const char *mime, bool again, MediaGot done, void *of);
const char *media_file_path(const MediaFile *f);
const char *media_file_mime(const MediaFile *f);
MediaFile *media_file_hold(MediaFile *f);
void media_file_drop(MediaFile *f);                           // NULL is fine; the last one deletes it

// The same for a video that is to play before all of it is here. Yours at once, to be dropped; `key` is what az_film takes, for as long as it is held. When the last lets
// go of it before it has arrived it is given up. media_file for the same source waits for this one. With the lock.
MediaFile *media_film(const char *source, const char *name, const char *mime, bool again);
const char *media_film_key(const MediaFile *f);
typedef struct { uint64_t so_far, length; bool whole; const char *problem; } MediaComing;   // length 0: not known. problem: until it is dropped
MediaComing media_film_coming(const MediaFile *f);

// A GIF's file as the grid has it: what was shown is what is sent. `done` without the lock, once; `bytes` are yours to hold with media_bytes_hold; NULL: `problem`.
typedef struct MediaBytes MediaBytes;
void media_gif(const char *address, void (*done)(void *of, const char *problem, const MediaBytes *bytes), void *of);
const void *media_bytes_at(const MediaBytes *b);
size_t media_bytes_length(const MediaBytes *b);
const MediaBytes *media_bytes_hold(const MediaBytes *b);
void media_bytes_drop(const MediaBytes *b);

uint8_t *media_shrink(const uint8_t *picture, size_t length, size_t *out_length);   // at most 256 a side, from malloc: what chat_shrink_with is given
// attach.m's answer to "attach:<id>"
void attach_find(const char *id, int pixels, AzWanted *w);
