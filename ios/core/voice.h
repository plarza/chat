// Voice messages (voice.m): one plays at a time, over the whole app, and one is recorded. With the lock.
#pragma once
#include "chat.h"

typedef struct { const char *source; bool playing, ready; double at, length; float speed; } VoiceNow;   // source NULL: none
VoiceNow voice_now(void);
void voice_play(const char *source, const char *room, const char *event);    // from where it was left; when it ends the next voice message of that chat goes on
void voice_pause(void);
void voice_seek(const char *source, double part);             // 0 to 1; also of one that doesn't play
void voice_speed(float by);                                   // 1, 1.5, 2; kept
typedef struct { bool on, refused; double lasts; float loud; const uint8_t *wave; int wave_count; } VoiceMade;   // wave: 0 to 255, what was said so far
void voice_record(void);                                      // asks for the microphone the first time
VoiceMade voice_made(void);
void voice_record_end(bool keep, void (*made)(void *of, Attachment *a), void *of);   // an ATTACH_VOICE that can be listened to, sent or thrown away
double voice_left(const char *source);                        // 0 to 1: where one stands that doesn't play now; it goes on from there. Also of the one that does
// Its length and place go on by the clock: whoever draws one that plays asks for the next frame.
