// Pictures, films and files: fetched and opened, sealed and sent.
#pragma once

#include "engine.h"

Upload *upload_new(const Upload *of);  // counted; takes over what `free` lets go of, copies what has none
void upload_drop(const Upload *u);
// Uploads an echo's file and its thumbnail: what its message says from then on.
bool media_send(Engine *e, AzaArena *arena, const Echo *echo, bool encrypted, const AzaJson **content, Problem *p);
bool media_upload(Engine *e, AzaArena *arena, AzaStr bytes, AzaStr type, AzaStr *address, Problem *p);

// `source`: mxc://…, or the JSON a message has. `side` 0: as it is; else a thumbnail of so many pixels, where the server can make one.
typedef struct { AzaBuf bytes; char *type; } Media;
void media_free(Media *m);
bool media_get(Engine *e, AzaStr source, uint32_t side, bool animated, bool again, AzaCancel *cancel, Media *out, Problem *p);
bool media_glance(Engine *e, AzaStr source, uint32_t side, Media *out, Problem *p);  // for a moment: it isn't kept, unless somebody else wants it just then
// Into a file as it arrives, opened, for what plays before all of it is here. `got`: how much of the file can be read by now, and of how much, 0 when
// that isn't known.
bool media_file(Engine *e, AzaStr source, const char *path, AzaCancel *cancel, void (*got)(void *of, uint64_t so_far, uint64_t length), void *of, Problem *p);
