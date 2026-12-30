// What the engine is told of a file that goes, before what is known only once it is made ready (attach.m, and web/files.c).
#include "attach.h"
#include "json.h"

char *attach_says(const Attachment *a, const char *room, const char *root, const char *reply, const char *caption, const char *const (*emotes)[2], int emote_count) {
  static const char *const kinds[] = {[ATTACH_IMAGE] = "image", [ATTACH_VIDEO] = "video", [ATTACH_AUDIO] = "audio", [ATTACH_FILE] = "file", [ATTACH_VOICE] = "voice"};
  AzaBuf b = {};
  AzaJsonOut out = {&b, false};
  aza_json_open(&out);
  aza_json_key(&out, "roomId"), aza_json_put_text(&out, room);
  if (root) aza_json_key(&out, "threadRoot"), aza_json_put_text(&out, root);
  if (reply) aza_json_key(&out, "replyTo"), aza_json_put_text(&out, reply);
  aza_json_key(&out, "localId"), aza_json_put_text(&out, a->id);
  aza_json_key(&out, "kind"), aza_json_put_text(&out, kinds[a->kind]);
  if (a->lasts >= 0) aza_json_key(&out, "durationMs"), aza_json_put_int(&out, a->lasts);
  if (a->wave_count) {                                        // others say it from 0 to 1024
    aza_json_key(&out, "waveform"), aza_json_open_list(&out);
    for (int i = 0; i < a->wave_count; i++) aza_json_put_int(&out, (a->wave[i] * 1024 + 127) / 255);
    aza_json_close_list(&out);
  }
  if (caption && *caption) {
    aza_json_key(&out, "caption"), aza_json_put_text(&out, caption);
    aza_json_key(&out, "emotes"), aza_json_open(&out);
    for (int i = 0; i < emote_count; i++) aza_json_key(&out, emotes[i][0]), aza_json_put_text(&out, emotes[i][1]);
    aza_json_close(&out);
    aza_json_key(&out, "mentions");
    if (a->mentions) aza_json_put_raw(&out, aza_str(a->mentions));
    else aza_json_put_null(&out);
  }
  aza_json_close(&out);
  return b.at;
}
