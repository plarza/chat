// A photo, a video or a file in a message that is being written, and how it goes (attach.m, avif.m, film.m): AVIF at most 2560 a side without what it says about
// itself, or the original; a video as HEVC where that is smaller; JPEG and what they have in chats that are bridged to somewhere else.
#pragma once
#include "chat.h"

typedef enum { ATTACH_IMAGE, ATTACH_VIDEO, ATTACH_AUDIO, ATTACH_FILE, ATTACH_VOICE } AttachKind;
typedef struct { const char *label, *value; } Fact;           // "Camera", "Location", "Taken": what an original says about itself
struct Attachment {
  AttachKind kind;
  char id[40];
  const char *name, *mime, *path;                             // path: the file, ours while this is
  int64_t bytes;
  int w, h;
  int64_t lasts;
  const char *preview;                                        // photo.h's key: "attach:<id>"
  const char *small_name;                                     // as it would go made small, or NULL where it can't be
  int64_t small_bytes;
  int small_w, small_h;
  bool original, strip, can_strip;                            // to go as it was picked; and that without what it says about itself
  Fact facts[24];
  int fact_count;
  double lat, lon;
  bool placed;
  const uint8_t *wave;                                        // ATTACH_VOICE
  int wave_count;
  const char *mentions;                                       // whom its caption names, as the engine's `mentions`: JSON, or NULL for null. Set just before attach_send, which copies it
  _Atomic bool unwanted;                                      // it was deleted while it was made ready: attach_send ends with a problem, "", and nothing has left the phone
};
// From a file, which is copied or mapped, never read whole. `done` with the lock; NULL: it can't be read. `movable`: take the file itself.
void attach_file(const char *path, const char *name, bool movable, void (*done)(void *of, Attachment *a), void *of);
void attach_bytes(const void *bytes, size_t length, const char *mime, void (*done)(void *of, Attachment *a), void *of);
void attach_free(Attachment *a);
// Made ready and handed to the engine; `gone`: with the lock, once it waits its turn there, or why not.
void attach_send(Attachment *a, const char *room, const char *root, const char *reply, const char *caption, const char *const (*emotes)[2], int emote_count, bool bridged, int64_t limit,
                 void (*gone)(void *of, const char *problem), void *of);
// How it would go made small is only found out when it is asked for: nothing is made for a draft that is thrown away. small_bytes is 0 until then, small_w and small_h are
// known at once; of a video they stay 0, whether it gets smaller shows once it is sent.
void attach_make_small(Attachment *a);
double attach_made(const char *id);                           // 0 to 1: how far one is made ready while attach_send works on it; below 0: it isn't. Its id is the message's localId
int attach_all(const Attachment *a, const Fact **out);        // every tag of an original as it is written: "Exif FNumber", "1.78"
const char *attach_place(Attachment *a);                      // where it was taken, by name: "Sydney, NSW". Asked of Apple's Maps the first time; NULL until it says, or if it doesn't
char *attach_says(const Attachment *a, const char *room, const char *root, const char *reply, const char *caption, const char *const (*emotes)[2], int emote_count);   // OutgoingAttachment, as far as it is known; to be freed
