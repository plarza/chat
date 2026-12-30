// What goes out. It stands in the conversation in the next frame; it goes in the order it was sent in, chat by chat, also behind a video that is still being made
// ready; and what the engine can't take comes back into the draft. From where the engine has it, sending is its business: it keeps it, tries again, survives a restart.
//
// A line of ours (Local) stays until the engine's own row for it is there, which has the same key: it is one row all along.
#include "talk.h"
#include "attach.h"
#include "engine.h"
#include "feel.h"
#include "media.h"
#include <stdio.h>
#include <stdlib.h>

typedef struct {
  const Item *item;
  uint64_t key;
  Job *job;                                                   // NULL: the engine has taken it
  const char *file;                                           // which attachment, while there is a job
  int since;                                                  // how many times the engine has spoken after it had taken this
  bool gone;                                                  // deleted while it was made ready: it isn't shown, and doesn't go. If the engine had it already, it is taken back
  Talk *opens;                                                // for that: the chat, if nobody else has it open
} Local;
typedef struct Outbox {
  char *room, *root;
  Job *first, *last;
  bool runs;
  AZA_LIST(Local) locals;
  int64_t limit;                                              // of the server, for a file; 0: not known
  bool bridged_known, bridged;
} Outbox;
static AZA_LIST(Outbox *) boxes;

static void goes_on(Outbox *b);

// ==== small things =================================================================================

void words_free(Words *w) {
  free(w->text);
  for (size_t i = 0; i < w->emotes.count; i++) free(w->emotes.items[i].a), free(w->emotes.items[i].b);
  for (size_t i = 0; i < w->mentions.count; i++) free(w->mentions.items[i].a), free(w->mentions.items[i].b);
  free(w->emotes.items), free(w->mentions.items);
  *w = (Words){};
}
static void job_free(Job *j) {
  for (int i = 0; i < j->file_count; i++) attach_free(j->files[i]);   // some are left only as the account ends: draft.c says what stays of them
  words_free(&j->words);
  let_go(j->reply);
  free(j->files), free(j->says), free(j->names), free(j->url), free(j->body), free(j->mime);
  free(j);
}
static void name_new(char out[40]) {                          // as the system writes a UUID; the engine takes letters, digits and dashes
  uint8_t r[16];
  aza_random(r, sizeof r);
  r[6] = (r[6] & 0x0f) | 0x40, r[8] = (r[8] & 0x3f) | 0x80;
  snprintf(out, 40, "%02X%02X%02X%02X-%02X%02X-%02X%02X-%02X%02X-%02X%02X%02X%02X%02X%02X", r[0], r[1], r[2], r[3], r[4], r[5], r[6], r[7], r[8], r[9], r[10], r[11], r[12], r[13], r[14], r[15]);
}

typedef struct { AzaBuf b; AzaJsonOut out; } Args;
#define KEY_TEXT(a, key, text) (aza_json_key(&(a)->out, key), aza_json_put_text(&(a)->out, text))
#define KEY_INT(a, key, n) (aza_json_key(&(a)->out, key), aza_json_put_int(&(a)->out, n))
static void args_begin(Args *a, const char *room, const char *root) {
  *a = (Args){};
  a->out.buf = &a->b;
  aza_json_open(&a->out);
  KEY_TEXT(a, "roomId", room);
  if (root) KEY_TEXT(a, "threadRoot", root);
}
static void args_emotes(Args *a, const Pair *all, size_t n) {
  aza_json_key(&a->out, "emotes"), aza_json_open(&a->out);
  for (size_t i = 0; i < n; i++) KEY_TEXT(a, all[i].a, all[i].b);
  aza_json_close(&a->out);
}
static void args_names(Args *a, const char *names) {
  aza_json_key(&a->out, "mentions");
  if (names) aza_json_put_raw(&a->out, aza_str(names)); else aza_json_put_null(&a->out);
}
static void args_ask(Args *a, const char *method, bool loud) {
  aza_json_close(&a->out);
  (loud ? ask_loudly : ask_quietly)(method, a->b.at);
  aza_free(&a->b);
}
void talk_ask(const Talk *t, const char *method, const char *more, bool loud) {
  if (t->over) return;
  Args a;
  args_begin(&a, t->room, t->root);
  aza_add_text(&a.b, more);
  args_ask(&a, method, loud);
}
// The engine's name for a message: its event, or its transaction while it is on its way. NULL: it hasn't got that far.
static const char *item_id(const Item *i, AzaBuf *b) {
  if (i->m.event) return i->m.event;
  if (!i->m.txn) return NULL;
  aza_add_format(b, "txn:%s", i->m.txn);
  return b->at;
}

// ==== lines of ours ================================================================================

static Outbox *box_of(const char *room, const char *root, bool make) {
  for (size_t i = 0; i < boxes.count; i++) if (!strcmp(boxes.items[i]->room, room) && same_text(boxes.items[i]->root, root)) return boxes.items[i];
  if (!make) return NULL;
  Outbox *b = AZA_NEW(Outbox);
  b->room = aza_text(aza_str(room)), b->root = aza_text(aza_str(root));
  AZA_PUSH(&boxes, b);
  return b;
}
int locals_of(const char *room, const char *root) {
  Outbox *b = box_of(room, root, false);
  int n = 0;
  for (size_t i = 0; b && i < b->locals.count; i++) n += !b->locals.items[i].gone;
  return n;
}
const Item *local_at(const char *room, const char *root, int i) {
  Outbox *b = box_of(room, root, false);
  size_t k = 0;
  while (b->locals.items[k].gone || i--) k++;
  return b->locals.items[k].item;
}
static void shows(Outbox *b) {
  Talk *t = talk_of(b->room, b->root);
  if (t) talk_show(t, true);
}
static void local_gone(Outbox *b, size_t i) {
  let_go(b->locals.items[i].item);
  memmove(b->locals.items + i, b->locals.items + i + 1, (--b->locals.count - i) * sizeof *b->locals.items);
}
void locals_meet(Talk *t, const Items *rows) {
  Outbox *b = box_of(t->room, t->root, false);
  for (size_t i = 0; b && i < b->locals.count;) {
    Local *l = b->locals.items + i;
    const Item *met = NULL;
    for (int k = rows->count; k-- && !met;) if (rows->of[k]->kind == ITEM_MESSAGE && made(rows->of[k])->key == l->key) met = rows->of[k];
    Talk *opens = met ? l->opens : NULL;
    if (met && l->gone) talk_delete(t, met);
    // Taken long ago and still not among them: it is somewhere else by now, or was taken back. What was on its way as it was taken may say nothing of it yet.
    if (met || (l->since && l->since++ >= 2)) local_gone(b, i);
    else i++;
    if (opens) talk_close(opens);
  }
}
static void local_taken(Outbox *b, uint64_t key) {            // the engine has it
  Talk *t = talk_of(b->room, b->root);
  for (size_t i = 0; i < b->locals.count; i++) {
    Local *l = b->locals.items + i;
    if (l->key != key) continue;
    l->job = NULL;
    if (l->gone) {                                            // until its row is there, which says what it is called
      if (!t || !t->feed) l->opens = talk_open(b->room, b->root ? TALK_THREAD : TALK_ROOM, b->root);
      return;
    }
    l->since = 1;
    bool here = !t || !t->feed;
    for (int k = t && t->rows ? t->rows->count : 0; k-- && !here;) here = made(t->rows->of[k])->key == key;
    if (here) local_gone(b, i), shows(b);
    return;
  }
}
static void locals_back(Outbox *b, const Job *j) {
  bool any = false;
  for (size_t i = 0; i < b->locals.count;) {
    if (b->locals.items[i].job == j) local_gone(b, i), any = true; else i++;
  }
  if (any) shows(b);
}

// As the engine will have it, as far as that is known: then nothing moves when its row takes over.
static Message mine_now(void) {
  const You *u = you();
  return (Message){.who = u->id ? u->id : "", .name = u->name && *u->name ? u->name : short_name(u->id), .face = u->face, .at = aza_now_ms(), .mine = true, .sending = true, .gone = -1};
}
static void local_new(Outbox *b, Job *j, Message *m, const char *id, uint64_t key, const char *file) {
  Quote q;
  char words[1024];
  if (j->reply && !(b->root && same_text(j->reply->m.event, b->root))) {
    const Message *r = &j->reply->m;
    q = (Quote){.event = r->event, .who = r->who, .name = r->name, .text = message_words(r, words, sizeof words), .ready = true,
                .still = r->said == SAID_VIDEO ? r->thumb.source : r->said == SAID_IMAGE || r->said == SAID_STICKER ? (r->thumb.source ? r->thumb.source : r->media.source) : NULL};
    if (q.event) m->reply = &q;
  }
  const Item *i = item_new(id, ITEM_MESSAGE, m, NULL, 0);
  ((Made *)made(i))->key = key;
  AZA_PUSH(&b->locals, ((Local){.item = i, .key = key, .job = j, .file = file}));
}
// How far those are that are being made ready: looked at once a frame.
void locals_made(Talk *t) {
  Outbox *b = boxes.count ? box_of(t->room, t->root, false) : NULL;
  bool any = false;
  for (size_t i = 0; b && i < b->locals.count; i++) {
    Local *l = b->locals.items + i;
    double part = l->job && l->file ? attach_made(l->file) : -1;
    if (part < 0 || part - l->item->m.gone < 1.0 / 64) continue;
    Message m = l->item->m;
    m.gone = part > 1 ? 1 : part;
    const Item *now = item_new(l->item->id, ITEM_MESSAGE, &m, NULL, 0);
    ((Made *)made(now))->key = l->key;
    let_go(l->item);
    l->item = now, any = true;
  }
  if (any) talk_show(t, false);
}
static void job_shows(Outbox *b, Job *j) {
  Message m = mine_now();
  AzaBuf id = {}, source = {};
  const char *said = j->words.text && *j->words.text ? j->words.text : NULL;
  if (j->kind == JOB_WORDS || j->kind == JOB_STICKER) {
    aza_add_format(&id, "txn:%s", j->id);
    m.txn = j->id;
    if (j->kind == JOB_WORDS) m.text = said, m.editable = true, m.jumbo = only_emoji(said);
    else {
      AzaJsonOut out = {.buf = &source};
      aza_json_open(&out), aza_json_key(&out, "url"), aza_json_put_text(&out, j->url), aza_json_close(&out);
      m.said = SAID_STICKER, m.file = j->body, m.media = (Media){.source = source.at, .w = j->w, .h = j->h}, m.bytes = j->bytes;
    }
    local_new(b, j, &m, id.at, hash_of(id.at), NULL);
  } else if (j->kind == JOB_GIF) {
    aza_add_format(&id, "local:%s", j->id);
    m.said = SAID_IMAGE, m.file = j->body, m.media = (Media){.source = j->url, .w = j->w, .h = j->h, .moves = true}, m.gone = 0;
    key_expect(j->id);
    local_new(b, j, &m, id.at, key_local(j->id), NULL);
  } else {
    static const Said kinds[] = {[ATTACH_IMAGE] = SAID_IMAGE, [ATTACH_VIDEO] = SAID_VIDEO, [ATTACH_AUDIO] = SAID_AUDIO, [ATTACH_FILE] = SAID_FILE, [ATTACH_VOICE] = SAID_VOICE};
    const Item *reply = j->reply;
    for (int i = 0; i < j->file_count; i++) {                 // the first carries the words, and what they answer
      const Attachment *a = j->files[i];
      m = mine_now();
      aza_clear(&id);
      aza_add_format(&id, "local:%s", a->id);
      m.said = kinds[a->kind], m.file = a->name ? a->name : "", m.text = i ? NULL : said, m.gone = 0;
      m.media = (Media){.source = a->preview, .w = a->w, .h = a->h, .moves = a->mime && !strcmp(a->mime, "image/gif")};
      if (a->kind == ATTACH_VIDEO) m.thumb = (Media){.source = a->preview, .w = a->w, .h = a->h};
      m.bytes = a->bytes, m.lasts = a->lasts, m.wave = a->wave, m.wave_count = a->wave_count;
      key_expect(a->id);
      j->reply = i ? NULL : reply;
      local_new(b, j, &m, id.at, key_local(a->id), a->id);
    }
    j->reply = reply;
  }
  aza_free(&id), aza_free(&source);
  shows(b);
}

// ==== one after the other ==========================================================================

static void ended(void) {
  for (size_t i = 0; i < boxes.count; i++) {
    Outbox *b = boxes.items[i];
    for (size_t k = 0; k < b->locals.count; k++) let_go(b->locals.items[k].item), talk_close(b->locals.items[k].opens);
    for (Job *j = b->first, *next; j; j = next) {
      next = j->next;
      busy(-1);
      if (j->asked) j->box = NULL; else job_free(j);          // whoever answers it lets go of it
    }
    free(b->locals.items), free(b->room), free(b->root), free(b);
  }
  boxes.count = 0;
}
static void job_ends(Job *j) {                                // out of the row: the next one's turn
  Outbox *b = j->box;
  for (Job **at = &b->first; *at; at = &(*at)->next) if (*at == j) { *at = j->next; break; }
  b->last = NULL;
  for (Job *o = b->first; o; o = o->next) b->last = o;
  b->runs = false;
  busy(-1);
  drafts_flush();                                             // it needn't come back any more; or it is there again
}
// Answers false when the account ended meanwhile.
static bool still_there(Job *j) {
  j->asked = false;
  if (j->box) return true;
  job_free(j);
  return false;
}
static void file_out(Job *j, int f, bool went) {
  if (went) draft_file_went(j->box->room, j->box->root, j->files[f], f || j->begun ? NULL : j->says, f || j->begun ? NULL : j->reply); else draft_file_gone(j->files[f]);
  attach_free(j->files[f]);
  memmove(j->files + f, j->files + f + 1, (size_t)(--j->file_count - f) * sizeof *j->files);
  if (!f) j->begun = true;                                    // the words were its
}
static void job_fails(Job *j, const char *problem) {
  Outbox *b = j->box;
  locals_back(b, j);
  draft_back(b->room, b->root, j);
  job_ends(j);
  say_problem(problem);
  job_free(j);
  goes_on(b);
}
static void job_done(Job *j, uint64_t key) {
  Outbox *b = j->box;
  job_ends(j);
  local_taken(b, key);
  job_free(j);
  goes_on(b);
}
static void words_taken(void *of, const char *problem, const AzaJson *answer) {
  Job *j = of;
  if (!still_there(j)) return;
  if (problem) return job_fails(j, problem);
  char id[48];
  snprintf(id, sizeof id, "txn:%s", j->id);
  job_done(j, hash_of(id));
}

// ---- files

static void files_go(Job *j);
// Whether what is next was deleted meanwhile: it is thrown away here, and nothing of it has left the phone. True: nothing else is left of the job, which is over.
static bool thrown_away(Job *j) {
  Outbox *b = j->box;
  while (j->kind == JOB_FILES && j->file_count && j->files[0]->unwanted) {
    uint64_t key = key_local(j->files[0]->id);
    for (size_t i = 0; i < b->locals.count; i++) if (b->locals.items[i].key == key) { local_gone(b, i); break; }
    file_out(j, 0, false);
  }
  if (j->kind == JOB_GIF ? !j->unwanted : j->file_count) return false;
  locals_back(b, j);
  job_ends(j);
  job_free(j);
  goes_on(b);
  return true;
}
static void limit_came(void *of, const char *problem, const AzaJson *config) {
  Job *j = of;
  if (!still_there(j)) return;
  int64_t n = aza_json_int(aza_json_get(config, "m.upload.size"), 0);
  if (n > 0) j->box->limit = n;
  files_go(j);
}
static void bridged_came(void *of, const char *problem, const AzaJson *is) {
  Job *j = of;
  if (!still_there(j)) return;
  j->box->bridged = aza_json_true(is), j->box->bridged_known = true;
  files_go(j);
}
static void file_gone(void *of, const char *problem) {
  Job *j = of;
  if (!still_there(j)) return;
  if (problem) return j->files[0]->unwanted ? files_go(j) : job_fails(j, problem);
  uint64_t key = key_local(j->files[0]->id);
  file_out(j, 0, !j->files[0]->unwanted);
  if (!j->file_count) return job_done(j, key);
  local_taken(j->box, key);
  drafts_flush();
  files_go(j);
}
static void gif_sent(void *of, const char *problem, const AzaJson *answer) {
  Job *j = of;
  if (!still_there(j)) return;
  if (problem) return j->unwanted ? (void)thrown_away(j) : job_fails(j, problem);
  job_done(j, key_local(j->id));
}
static void gif_let_go(void *of) { media_bytes_drop(of); }
static void gif_came(void *of, const char *problem, const MediaBytes *bytes) {   // without the lock
  Job *j = of;
  az_lock();
  if (still_there(j) && !thrown_away(j)) {
    size_t n = bytes ? media_bytes_length(bytes) : 0;
    char why[512] = "";
    if (!bytes) snprintf(why, sizeof why, "%s", problem ? problem : "Couldn’t download the GIF");
    else if (j->box->limit > 0 && (int64_t)n > j->box->limit) snprintf(why, sizeof why, "%s exceeds the server’s %s upload limit.", j->body, size_of(j->box->limit));
    if (*why) job_fails(j, why);
    else {
      Args a;
      args_begin(&a, j->box->room, j->box->root);
      if (j->reply && j->reply->m.event) KEY_TEXT(&a, "replyTo", j->reply->m.event);
      KEY_TEXT(&a, "localId", j->id), KEY_TEXT(&a, "filename", j->body), KEY_TEXT(&a, "mimetype", "image/webp"), KEY_TEXT(&a, "kind", "image");
      KEY_INT(&a, "width", j->w), KEY_INT(&a, "height", j->h);
      aza_json_key(&a.out, "animated"), aza_json_put_bool(&a.out, true);
      aza_json_close(&a.out);
      j->asked = true;
      ask_send_file(a.b.at, (ChatGiven){media_bytes_at(bytes), n, gif_let_go, (void *)media_bytes_hold(bytes)}, (ChatGiven){}, gif_sent, j);
      aza_free(&a.b);
    }
  }
  az_unlock();
}
static void files_go(Job *j) {
  if (thrown_away(j)) return;
  Outbox *b = j->box;
  if (!b->limit && j->limit_asked < 2) {                      // an older server has it in another place
    j->asked = true;
    ask_server("GET", j->limit_asked++ ? "/_matrix/media/v3/config" : "/_matrix/client/v1/media/config", NULL, limit_came, j);
    return;
  }
  if (j->kind == JOB_GIF) {
    j->asked = true;
    media_gif(j->url, gif_came, j);
    return;
  }
  Attachment *a = j->files[0];
  if (!b->bridged_known && (a->kind == ATTACH_IMAGE || a->kind == ATTACH_VIDEO || a->kind == ATTACH_VOICE)) {   // whether it goes on to WhatsApp or the like, which take less
    char *json = json_text(b->room);
    j->asked = true;
    ask("isBridged", json, bridged_came, j);
    free(json);
    return;
  }
  bool first = !j->begun;
  size_t n = first ? j->words.emotes.count : 0;
  const char *(*emotes)[2] = n ? aza_alloc_many(n, sizeof *emotes) : NULL;
  for (size_t i = 0; i < n; i++) emotes[i][0] = j->words.emotes.items[i].a, emotes[i][1] = j->words.emotes.items[i].b;
  a->mentions = first && j->says && *j->says ? j->names : NULL;
  j->asked = true;
  attach_send(a, b->room, b->root, first && j->reply ? j->reply->m.event : NULL, first && j->says && *j->says ? j->says : NULL, (const char *const (*)[2])emotes, (int)n, b->bridged, b->limit, file_gone, j);
  free(emotes);
}

static void goes_on(Outbox *b) {
  Job *j = b->first;
  if (b->runs || !j) return;
  b->runs = true;
  if (j->kind == JOB_FILES || j->kind == JOB_GIF) return files_go(j);
  Args a;
  args_begin(&a, b->room, b->root);
  KEY_TEXT(&a, "transactionId", j->id);
  if (j->reply && j->reply->m.event) KEY_TEXT(&a, "replyTo", j->reply->m.event);
  if (j->kind == JOB_WORDS) {
    KEY_TEXT(&a, "body", j->says);
    args_emotes(&a, j->words.emotes.items, j->words.emotes.count);
    args_names(&a, j->names);
  } else {
    KEY_TEXT(&a, "url", j->url), KEY_TEXT(&a, "body", j->body);
    aza_json_key(&a.out, "info"), aza_json_open(&a.out);
    if (j->w > 0) KEY_INT(&a, "w", j->w);
    if (j->h > 0) KEY_INT(&a, "h", j->h);
    if (j->mime) KEY_TEXT(&a, "mimetype", j->mime);
    if (j->bytes > 0) KEY_INT(&a, "size", j->bytes);
    aza_json_close(&a.out);
  }
  aza_json_close(&a.out);
  j->asked = true;
  ask(j->kind == JOB_WORDS ? "send" : "sendSticker", a.b.at, words_taken, j);
  aza_free(&a.b);
}

void job_send(const char *room, const char *root, Job *j) {
  static bool once;
  if (!once) once = true, when_ended(ended);
  Outbox *b = box_of(room, root, true);
  j->box = b, j->next = NULL;
  if (!*j->id) name_new(j->id);
  if (b->last) b->last->next = j; else b->first = j;
  b->last = j;
  busy(1);                                                    // photos and videos take a moment to make ready: the app finishes them in the background
  job_shows(b, j);
  goes_on(b);
}
void jobs_waiting(const char *room, const char *root, void (*each)(void *of, const Job *j), void *of) {
  Outbox *b = box_of(room, root, false);
  for (const Job *j = b ? b->first : NULL; j; j = j->next) each(of, j);
}

// ==== what is done with a message ==================================================================

void talk_react(Talk *t, const Item *i, const char *key) {
  // Of photos sent together, the one that has it: yours first.
  const Made *o = made(i);
  for (int mine = 1; mine >= 0 && o->part_count; mine--)
    for (int p = 0; p < o->part_count; p++)
      for (int r = 0; r < o->parts[p]->m.reaction_count; r++) {
        const Reaction *one = o->parts[p]->m.reactions + r;
        if (same_text(one->key, key) && (one->mine || !mine)) return talk_react(t, o->parts[p], key);
      }
  AzaBuf b = {};
  const char *id = item_id(i, &b);
  if (id && !t->over) {
    Args a;
    args_begin(&a, t->room, t->root);
    KEY_TEXT(&a, "itemId", id), KEY_TEXT(&a, "key", key);
    args_ask(&a, "react", false);
  }
  aza_free(&b);
}

static bool being_made(const Local *l) { return l->job->asked && (l->job->kind != JOB_FILES || (l->job->file_count && l->file == l->job->files[0]->id)); }
static Local *local_with(Outbox *b, const Item *i) {          // one that the engine hasn't got yet
  for (size_t k = 0; b && k < b->locals.count; k++) if (b->locals.items[k].key == made(i)->key && b->locals.items[k].job) return b->locals.items + k;
  return NULL;
}
void edit_send(const char *room, const char *root, const Item *i, const char *says, const Pair *emotes, int emote_count, const char *names) {
  AzaStr body = aza_trim(aza_str(says));
  Outbox *box = box_of(room, root, false);
  Local *l = i->m.event ? NULL : local_with(box, i);
  if (!body.length) return;
  if (l && l->job->kind == JOB_WORDS && !being_made(l)) {                       // it still waits here
    Job *j = l->job;
    free(j->says), free(j->words.text), free(j->names);
    j->says = aza_text(body), j->words.text = aza_text(body), j->names = aza_text(aza_str(names));
    for (int k = 0; k < emote_count; k++) AZA_PUSH(&j->words.emotes, ((Pair){aza_text(aza_str(emotes[k].a)), aza_text(aza_str(emotes[k].b))}));
    Message m = l->item->m;
    m.text = j->words.text, m.jumbo = only_emoji(m.text);
    const Item *now = item_new(l->item->id, ITEM_MESSAGE, &m, NULL, 0);   // the id is the same, and so is the key
    let_go(l->item);
    l->item = now;
    return shows(box);
  }
  AzaBuf b = {};
  const char *id = item_id(i, &b);
  if (id) {
    Args a;
    args_begin(&a, room, root);
    KEY_TEXT(&a, "itemId", id);
    aza_json_key(&a.out, "body"), aza_json_put_str(&a.out, body);
    args_emotes(&a, emotes, (size_t)emote_count);
    if (names) args_names(&a, names);
    aza_json_key(&a.out, "caption"), aza_json_put_bool(&a.out, i->m.said >= SAID_IMAGE && i->m.said <= SAID_FILE && i->m.text);
    args_ask(&a, "edit", true);
  }
  aza_free(&b);
}
void talk_edit(Talk *t, const Item *i, const char *text, const char *const (*emotes)[2], int emote_count) {
  Pair *all = AZA_ARRAY(Pair, (size_t)emote_count + 1);
  for (int k = 0; k < emote_count; k++) all[k] = (Pair){(char *)emotes[k][0], (char *)emotes[k][1]};
  if (!t->over) edit_send(t->room, t->root, i, text, all, emote_count, NULL);
  free(all);
}

// ---- several at once: what goes wrong is said once

typedef struct { int left; bool said; } Many;
static void one_done(void *of, const char *problem, const AzaJson *answer) {
  Many *m = of;
  if (problem && !m->said) m->said = true, say_problem(problem);
  if (!--m->left) free(m);
}
void talk_delete_many(Talk *t, const Item *const *items, int n) {
  if (t->over) return;
  Outbox *box = box_of(t->room, t->root, false);
  Many *m = AZA_NEW(Many);
  m->left = 1;
  for (int k = 0; k < n; k++) {
    const Item *i = items[k];
    Local *l = i->m.event ? NULL : local_with(box, i);
    if (l && being_made(l) && !i->m.txn) {                    // whoever is at it stops before its next step
      l->gone = true;
      if (l->job->kind == JOB_FILES) l->job->files[0]->unwanted = true, draft_file_gone(l->job->files[0]);
      else l->job->unwanted = true;
      drafts_flush();
      shows(box);
      continue;
    }
    if (l && !being_made(l)) {                                // it hasn't gone anywhere yet
      Job *j = l->job;
      for (int f = 0; f < j->file_count && j->kind == JOB_FILES; f++) if (key_local(j->files[f]->id) == l->key) { file_out(j, f, false); break; }
      local_gone(box, (size_t)(l - box->locals.items));
      if (j->kind != JOB_FILES || !j->file_count) {
        bool runs = box->runs;
        job_ends(j);
        box->runs = runs;
        job_free(j);
      }
      shows(box);
      continue;
    }
    AzaBuf b = {};
    const char *id = item_id(i, &b);
    if (id) {
      Args a;
      args_begin(&a, t->room, t->root);
      KEY_TEXT(&a, "itemId", id);
      aza_json_close(&a.out);
      m->left++;
      ask("redact", a.b.at, one_done, m);
      aza_free(&a.b);
    }
    aza_free(&b);
  }
  one_done(m, NULL, NULL);
}
void talk_delete(Talk *t, const Item *i) { talk_delete_many(t, &i, 1); }

typedef struct Forwards Forwards;
typedef struct { Forwards *all; char *event; bool stays; } Forward;                 // stays: it didn't go
struct Forwards { Forward *each; int count, waits; char *problem; Forwarded done; void *of; };
static void forwards_done(Forwards *f) {
  if (--f->waits) return;
  const char **left = AZA_ARRAY(const char *, (size_t)f->count + 1);
  int n = 0;
  for (int i = 0; i < f->count; i++)
    if (f->each[i].stays) left[n++] = f->each[i].event;
  if (f->done) f->done(f->of, f->problem, left, n);
  else if (f->problem) say_problem(f->problem);
  for (int i = 0; i < f->count; i++) free(f->each[i].event);
  free(left), free(f->each), free(f->problem), free(f);
}
static void one_forwarded(void *of, const char *problem, const AzaJson *answer) {
  Forward *one = of;
  busy(-1);
  one->stays = problem;
  if (problem && !one->all->problem) one->all->problem = strdup(problem);
  forwards_done(one->all);
}
void talk_forward_again(const char *from, const char *const *events, int n, const char *to, Forwarded done, void *of) {
  Forwards *f = AZA_NEW(Forwards);
  *f = (Forwards){.each = AZA_ARRAY(Forward, (size_t)n + 1), .count = n, .waits = n + 1, .problem = n ? NULL : strdup("That hasn’t been sent yet"), .done = done, .of = of};
  for (int i = 0; i < n; i++) f->each[i] = (Forward){.all = f, .event = strdup(events[i])};   // `events` may be what was left the last time
  for (int i = 0; i < n; i++) {                               // they are asked in this order, and answered in it
    Args a;
    args_begin(&a, from, NULL);
    KEY_TEXT(&a, "eventId", f->each[i].event), KEY_TEXT(&a, "to", to);
    aza_json_close(&a.out);
    busy(1);
    ask("forward", a.b.at, one_forwarded, f->each + i);
    aza_free(&a.b);
  }
  forwards_done(f);
}
void talk_forward_told(const char *from, const Item *const *items, int n, const char *to, Forwarded done, void *of) {
  AZA_LIST(const char *) events = {};
  for (int i = 0; i < n; i++) {
    const Made *o = made(items[i]);
    for (int p = 0; p < (o->part_count ? o->part_count : 1); p++) {
      const Item *one = o->part_count ? o->parts[p] : items[i];
      if (one->m.event) AZA_PUSH(&events, one->m.event);
    }
  }
  talk_forward_again(from, events.items, (int)events.count, to, done, of);
  free(events.items);
}
void talk_forward_many(const char *from, const Item *const *items, int n, const char *to) { talk_forward_told(from, items, n, to, NULL, NULL); }
void talk_forward(const char *from, const Item *i, const char *to) { talk_forward_many(from, &i, 1, to); }

void talk_retry(Talk *t, const Item *i) {
  AzaBuf b = {};
  const char *id = item_id(i, &b);
  if (id && !t->over) {
    Args a;
    args_begin(&a, t->room, t->root);
    KEY_TEXT(&a, "itemId", id);
    args_ask(&a, "retrySend", false);
  }
  aza_free(&b);
}

static void pinned(void *of, const char *problem, const AzaJson *answer) {
  if (problem) return say_problem(problem);
  az_felt(AZ_DONE);
  az_say(of ? "Pinned" : "Unpinned", NULL, NULL);
}
void talk_pin(Talk *t, const Item *i, bool on) {
  if (!i->m.event || t->over) return;
  Args a;
  args_begin(&a, t->room, NULL);
  KEY_TEXT(&a, "eventId", i->m.event);
  aza_json_key(&a.out, "pinned"), aza_json_put_bool(&a.out, on);
  aza_json_close(&a.out);
  ask("pin", a.b.at, pinned, on ? (void *)1 : NULL);
  aza_free(&a.b);
}
