// What attach.m makes things with (avif.m, film.m). Everything goes from a file into a file: what is big is mapped, never held. All of it is slow: without the lock.
#pragma once
#include "attach.h"
#include <CoreGraphics/CoreGraphics.h>

typedef struct { const void *at; size_t length; } Mapped;
Mapped mapped(const char *path);                              // at NULL: it can't be read
void unmapped(Mapped m);

enum { PHOTO_SIDE = 2560, SMALL_SIDE = 1024 };                // of a photo that is sent, and of the JPEG beside it: what a chat and a grid show, so that neither decodes the photo

// ---- avif.m
typedef struct { int w, h, frames; const char *mime, *ext; bool moves, strips; } Pictured;   // upright. moves: it stays as it is
bool picture_read(const char *path, Pictured *out);           // from its head alone; false: the system can't draw it. mime and ext live as long as the app
typedef enum { MADE_AVIF, MADE_JPEG } MadeAs;
bool picture_make(const char *path, int side, MadeAs as, double quality, const char *to, int *w, int *h);   // upright, at most `side`, with none of what it said about itself
bool picture_strip(const char *path, const char *to);         // its pixels' bytes as they were, and looked at again: false if anything is left. `to` NULL: only whether the kind can be
bool picture_blur(const char *path, char out[static 128]);
void picture_fits(int w, int h, int side, int *out_w, int *out_h);
#define AVIF_QUALITY .6                                       // about as large as the web's: libavif at 62, a canvas's JPEG at .85
#define JPEG_QUALITY .85
#define SMALL_QUALITY .7
bool image_write(CGImageRef image, MadeAs as, double quality, const char *to);
// What it says about itself. The first are for people, in the order they are shown; `all` is each tag as it is written, by group.
typedef struct { Fact *facts; int count; Fact *all; int all_count; double lat, lon; bool placed; } Says;
Says picture_says(const char *path, AzaArena *arena);

// ---- film.m
typedef struct { int w, h; int64_t lasts; bool compatible; } Filmed;   // compatible: H.264 and AAC in an MP4, which all can play. lasts -1: it doesn't say
bool film_read(const char *path, const char *name, Filmed *out, const char *still, int *still_w, int *still_h);   // `still`: its first picture is written there
int64_t sound_lasts(const char *path);                        // in milliseconds, or -1
// Upright, SDR, at most 1080 on its short side, 10 bits, its sound as it was. Tells how far it is; false from `goes_on` gives it up.
bool film_make(const char *path, const char *to, int *w, int *h, bool (*goes_on)(void *of, double part), void *of, char problem[static 256]);

// The same as AV1, by our own encoder and with as much time for each picture as the link leaves it: `to` gets the film while it's made, and is ended by it. `begins`:
// its size, before anything of it is there. False: `problem`; where `begins` wasn't called yet, nothing has gone.
struct FilmFlow;
bool film_grow(const char *path, struct FilmFlow *to, void (*begins)(void *of, int w, int h), bool (*goes_on)(void *of, double part), void *of, char problem[static 256]);
// Whether films go like that. Both apps switch at once: here, and AV1 in web/lib/client/video.worker.ts.
extern bool films_grow;

// ---- attach.m, for voice.m and media.m
Attachment *attach_voice(const char *path, int64_t lasts, const uint8_t *wave, int count);   // takes the file. With the lock
bool attach_give(const char *id, const char *to);            // a copy of its file there. Without the lock
void attach_sweep(void);                                      // what was left by an app that was ended: once, before anything is attached

// ---- media.m
bool file_place(const char *under, const char *name, const char *mime, char out[static 1024]);   // a new folder of its own in the temporary one, and in it a file of that name, or as near to it as a file may be called
const char *file_folder(void);                                // the temporary one, ended by a /: on a phone the app's own, on a Mac, where many tests run at once, this process's
void file_gone(const char *path);                             // with its folder
const char *mime_of_name(const char *name);                   // "application/octet-stream" if nobody knows

// ---- voice.m: Opus in Ogg, as other Matrix clients send it (RFC 7845), from sound at 48 kHz, one channel
typedef struct Ogg Ogg;
Ogg *ogg_new(const char *path);                               // NULL: it can't be made here
void ogg_hear(Ogg *o, const float *sound, int count);
bool ogg_end(Ogg *o);                                         // writes what is left, and it is gone. False: the file is not whole
