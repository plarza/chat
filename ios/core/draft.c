// What is being written, one for each chat and thread, kept until it is sent: also when the app ends. The words, what they answer or correct, the caret, who is named
// and the files are in a folder of their own beside the account's store, which no backup takes along and which can't be read before the phone was first unlocked. The
// app before had the words in NSUserDefaults ("drafts"): they are taken over once, and go from there. What is on its way and not yet the engine's is kept with them,
// for it would come back here if it couldn't go; and a file until its event has an id, for the engine doesn't keep the largest ones over the app's end.
//
// The folder's file, "words": {"of": whose, "drafts": {"!room" or "!room|$root": text}, "more": {the same: the rest}, "before": {somebody else: {"drafts", "more"}}}.
// Whoever was signed out by the server finds everything again, however many were signed in meanwhile; whoever signs out themselves leaves nothing.
#define Rect MacRect                                          // the system has one of its own
#include <CoreFoundation/CoreFoundation.h>
#undef Rect
#include "talk.h"
#include "attach.h"
#include "host.h"
#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/clonefile.h>
#include <copyfile.h>
#include <unistd.h>

enum { SAVED_AFTER = 256 };                                   // ms after the last letter
#define ENGINE_KEEPS (1 << 27)                                // bytes of a file: larger ones the engine doesn't store (STORED_FILE in sdk/src/timeline/send.rs)

typedef struct {
  char *id, *txn;                                             // the name it went out under; the engine's for it, once its row was seen
  char *path, *file;                                          // what was kept: its name in the folder, and all of it as put_file says it
  char *words;                                                // what was written with it, as it was sent; or NULL
  const Item *reply;                                          // what it answers, held; or NULL
  int64_t bytes;
  bool here;                                                  // sent since the app began: the engine has it in memory
} Went;

typedef struct {
  Draft d;
  char *room, *root;
  AzaArena read;                                              // its files as they were kept, until it is looked at
  const AzaJson *files;
  AZA_LIST(Went) went;
  uint32_t account;
} Kept;
static AZA_LIST(Kept *) all;
static bool dirty, waits;
static uint64_t last_change;
static uint32_t account;
static AzaBuf ahead;                                          // their file, read before it was needed
static bool read_already;                                     // nothing is written before: what is there would be lost
static bool moves_in;                                         // they are still where the app before had them
static char *whose, *before;                                  // who these are of; those of others, as JSON
static int forgets;                                           // an account's are being deleted: until that is done the file isn't what it will be

static Kept *kept(const Draft *d) { return (Kept *)d; }
Attachment *attach_voice(const char *path, int64_t lasts, const uint8_t *wave, int count);   // attach.m, make.h (which knows CoreGraphics): takes the file
const char *emote_named(const char *room, const char *code, int length);   // ui/emotes.c, app.h: the address of one that can be used there

// ==== small things =================================================================================

static void set(char **at, AzaStr s) {
  char *now = aza_text(s.at ? s : AZA_STR(""));
  free(*at);
  *at = now;
}
static bool blank(const char *s) { return !s || !aza_trim(aza_str(s)).length; }
static bool word_byte(unsigned char c) { return c >= '0' && (c <= '9' || (c | 32) - 'a' < 26u || c == '_'); }
static bool names_room(const char *s) {                       // @room, by itself
  for (const char *at = s; s && (at = strstr(at, "@room")); at += 5)
    if ((at == s || strchr(" \n\t\r", at[-1])) && !word_byte((unsigned char)at[5])) return true;
  return false;
}
static int within(const char *s, int at) {                    // a place in a text, between two letters
  int n = s ? (int)strlen(s) : 0;
  if (at > n) at = n;
  if (at < 0) at = 0;
  while (at && ((unsigned char)s[at] & 0xc0) == 0x80) at--;
  return at;
}
static void emotes_clear(Draft *d) {
  for (int i = 0; i < d->emote_count; i++) free((char *)d->emotes[i][0]), free((char *)d->emotes[i][1]);
  for (int i = 0; i < d->mention_count; i++) free((char *)d->mentions[i][0]), free((char *)d->mentions[i][1]);
  d->emote_count = d->mention_count = 0;
}
static bool pair_put(const char *(**list)[2], int *count, const char *a, const char *b, bool over) {
  for (int i = 0; i < *count; i++) {
    if (strcmp((*list)[i][0], a)) continue;
    if (!over || !strcmp((*list)[i][1], b)) return false;
    free((char *)(*list)[i][1]);
    (*list)[i][1] = aza_text(aza_str(b));
    return true;
  }
  *list = aza_grow(*list, aza_times((size_t)*count + 1, sizeof **list));
  (*list)[*count][0] = aza_text(aza_str(a)), (*list)[(*count)++][1] = aza_text(aza_str(b));
  return true;
}

// ==== files, as they are kept ======================================================================
// A clone of each lies beside the account's store: it costs nothing, and is there when the app is opened again. Named by the attachment's id.

static void file_name(AzaBuf *b, const Attachment *a) {
  const char *dot = a->path ? strrchr(a->path, '.') : NULL;
  aza_add_text(b, a->id);
  if (dot && !strchr(dot, '/') && strlen(dot) < 16) aza_add_text(b, dot);
}
static void file_path(AzaBuf *b, AzaStr name) { aza_add_format(b, "%s/drafts/%.*s", host_folder(), AZA_ARG(name)); }
// Not before the phone was first unlocked: later than that it has to be, for what is sent goes on behind a locked screen.
static void guarded(const char *path) {
  int f = open(path, O_RDONLY | O_CLOEXEC);
  if (f < 0) return;
  fcntl(f, F_SETPROTECTIONCLASS, 3);                          // NSFileProtectionCompleteUntilFirstUserAuthentication. Of a folder: that of whatever is made in it
  close(f);
}
static void folder_made(void) {                               // without the lock
  AzaBuf dir = {};
  aza_add_format(&dir, "%s/drafts", host_folder());
  aza_make_folders(dir.at, NULL);
  guarded(dir.at);
  CFURLRef url = CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8 *)dir.at, (CFIndex)dir.length, true);
  if (url) CFURLSetResourcePropertyForKey(url, kCFURLIsExcludedFromBackupKey, kCFBooleanTrue, NULL), CFRelease(url);
  aza_free(&dir);
}
typedef struct { char *from, *to; } Clone;
static void clone_it(void *of) {
  Clone *c = of;
  if (c->from) {
    folder_made();
    if (clonefile(c->from, c->to, 0)) copyfile(c->from, c->to, NULL, COPYFILE_DATA);
    guarded(c->to);                                           // a clone has what the first one had
  } else unlink(c->to);
  free(c->from), free(c->to), free(c);
}
static void file_kept(const Attachment *a, bool on) {
  if (on && !a->path) return;
  AzaBuf name = {}, to = {};
  file_name(&name, a);
  file_path(&to, aza_all(&name));
  Clone *c = AZA_NEW(Clone);
  c->from = on ? aza_text(aza_str(a->path)) : NULL, c->to = to.at;
  aza_free(&name);
  run_aside(clone_it, c);
}
void draft_file_gone(const Attachment *a) { file_kept(a, false); }
static void sweep(void *names) {                              // those no draft speaks of any more
  AzaBuf dir = {}, *keep = names;
  folder_made();                                              // one that is there already may be from before it was guarded
  aza_add_format(&dir, "%s/drafts", host_folder());
  DIR *d = opendir(dir.at);
  for (struct dirent *one; d && (one = readdir(d));) {
    if (*one->d_name == '.' || !strcmp(one->d_name, "words")) continue;
    AzaBuf line = {};
    aza_add_format(&line, "\n%s\n", one->d_name);
    if (aza_find(aza_all(keep), aza_all(&line)) < 0) {
      aza_clear(&line);
      aza_add_format(&line, "%s/%s", dir.at, one->d_name);
      unlink(line.at);
    } else {
      aza_clear(&line);
      aza_add_format(&line, "%s/%s", dir.at, one->d_name);
      guarded(line.at);
    }
    aza_free(&line);
  }
  if (d) closedir(d);
  aza_free(&dir), aza_free(keep), free(keep);
}

// ==== writing them down ============================================================================

static void put_text(AzaJsonOut *out, const char *key, const char *s) { if (s) aza_json_key(out, key), aza_json_put_text(out, s); }
static void put_int(AzaJsonOut *out, const char *key, int64_t n) { if (n) aza_json_key(out, key), aza_json_put_int(out, n); }
static void put_media(AzaJsonOut *out, const char *key, const Media *m) {
  if (!m->source) return;
  aza_json_key(out, key), aza_json_open(out);
  put_text(out, "source", m->source), put_text(out, "blur", m->blur), put_int(out, "w", m->w), put_int(out, "h", m->h), put_int(out, "moves", m->moves);
  aza_json_close(out);
}
// As much of a message as is needed to answer or correct it.
static void put_item(AzaJsonOut *out, const char *key, const Item *i) {
  if (!i || !i->m.event) return;
  const Message *m = &i->m;
  aza_json_key(out, key), aza_json_open(out);
  put_text(out, "event", m->event), put_text(out, "who", m->who), put_text(out, "name", m->name), put_text(out, "face", m->face), put_text(out, "text", m->text), put_text(out, "html", m->html);
  put_text(out, "file", m->file), put_int(out, "at", m->at), put_int(out, "said", m->said), put_int(out, "mine", m->mine);
  put_media(out, "media", &m->media), put_media(out, "thumb", &m->thumb);
  aza_json_close(out);
}
static void put_pairs(AzaJsonOut *out, const char *key, const char *(*all_)[2], int n) {
  if (!n) return;
  aza_json_key(out, key), aza_json_open(out);
  for (int i = 0; i < n; i++) aza_json_key(out, all_[i][0]), aza_json_put_text(out, all_[i][1]);
  aza_json_close(out);
}
static void put_file(AzaJsonOut *out, const Attachment *a) {
  AzaBuf b = {};
  file_name(&b, a);
  aza_json_open(out);
  put_text(out, "path", b.at), put_text(out, "name", a->name), put_int(out, "original", a->original), put_int(out, "strip", a->strip);
  if (a->kind == ATTACH_VOICE) {
    put_int(out, "voice", 1), put_int(out, "lasts", a->lasts);
    aza_clear(&b);
    aza_add_hex(&b, aza_bytes(a->wave, (size_t)a->wave_count));
    put_text(out, "wave", b.length ? b.at : NULL);
  }
  aza_json_close(out);
  aza_free(&b);
}

// ---- the words' file. Written aside, one after the other and only the newest; the app isn't put to sleep before.
static struct { char *text; bool runs; uint64_t was; } next_words;   // runs: until the last of it is on the disk
static void words_path(AzaBuf *b) { file_path(b, AZA_STR("words")); }
static bool words_put(const char *text) {                     // without the lock
  AzaBuf path = {};
  words_path(&path);
  folder_made();
  bool good = aza_write_file(path.at, aza_str(text), NULL);
  guarded(path.at);
  aza_free(&path);
  return good;
}
static void words_write(void *none) {
  az_lock();
  for (char *text; (text = next_words.text);) {
    bool from_before = moves_in;
    next_words.text = NULL;
    az_unlock();
    bool good = words_put(text);
    free(text);
    az_lock();
    if (!good) next_words.was = 0;                            // the next time all of it again
    else if (from_before && moves_in) moves_in = false, keep_set_json("drafts", NULL), keep_set_json("drafts.more", NULL);   // only now: it is safe where it is
  }
  next_words.runs = false;
  busy(-1);
  az_unlock();
}
static void words_keep(AzaBuf *b) {                           // takes it over
  uint64_t is = aza_hash(aza_all(b)) | 1;
  if (is == next_words.was) return aza_free(b);
  next_words.was = is;
  free(next_words.text);
  next_words.text = b->at;
  if (next_words.runs) return;
  next_words.runs = true;
  busy(1);
  run_aside(words_write, NULL);
}

typedef struct { AzaBuf text; AZA_LIST(const Job *) jobs; } Waiting;
static bool dropped(const Job *j) { return j->unwanted || (j->file_count && j->files[0]->unwanted); }   // the first of it was deleted, and the words were its
static void waiting(void *of, const Job *j) {
  Waiting *w = of;
  AZA_PUSH(&w->jobs, j);
  if (j->begun || dropped(j) || blank(j->words.text)) return;
  if (w->text.length) aza_add_byte(&w->text, '\n');
  aza_add_text(&w->text, j->words.text);
}
static void save(void) {
  if (!read_already) return;
  dirty = false;
  AzaBuf words = {}, more = {};
  AzaJsonOut w = {.buf = &words}, m = {.buf = &more};
  aza_json_open(&w), aza_json_open(&m);
  for (size_t i = 0; i < all.count; i++) {
    Kept *k = all.items[i];
    Draft *d = &k->d;
    AzaBuf key = {}, one = {};
    aza_add_format(&key, k->root ? "%s|%s" : "%s", k->room, k->root);
    Waiting goes = {};
    jobs_waiting(k->room, k->root, waiting, &goes);
    if (!blank(d->text)) {
      if (goes.text.length) aza_add_byte(&goes.text, '\n');
      aza_add_text(&goes.text, d->text);
    }
    if (goes.text.length) aza_json_key(&w, key.at), aza_json_put_str(&w, aza_all(&goes.text));

    AzaJsonOut o = {.buf = &one};
    aza_json_open(&o);
    size_t empty = one.length;
    if (!goes.jobs.count && d->text && (d->from != (int)strlen(d->text) || d->to != d->from) && !d->edit) put_int(&o, "from", d->from + 1), put_int(&o, "to", d->to + 1);
    const Item *reply = d->reply;
    for (size_t j = 0; j < goes.jobs.count && !reply && !d->edit; j++) if (!goes.jobs.items[j]->begun && !dropped(goes.jobs.items[j])) reply = goes.jobs.items[j]->reply;
    put_item(&o, "reply", reply), put_item(&o, "edit", d->edit);
    if (d->edit) put_text(&o, "correction", d->correction);
    put_pairs(&o, "emotes", d->emotes, d->emote_count), put_pairs(&o, "mentions", d->mentions, d->mention_count);
    int files = d->file_count;
    for (size_t j = 0; j < goes.jobs.count; j++) files += goes.jobs.items[j]->file_count - dropped(goes.jobs.items[j]);
    if (files || k->files) {
      aza_json_key(&o, "files"), aza_json_open_list(&o);
      for (size_t j = 0; j < goes.jobs.count; j++) for (int f = dropped(goes.jobs.items[j]); f < goes.jobs.items[j]->file_count; f++) put_file(&o, goes.jobs.items[j]->files[f]);
      AZA_EACH(f, k->files) aza_json_put(&o, f);              // those nobody has looked at yet
      for (int f = 0; f < d->file_count; f++) put_file(&o, d->files[f]);
      aza_json_close_list(&o);
    }
    if (k->went.count) {
      aza_json_key(&o, "went"), aza_json_open_list(&o);
      for (size_t j = 0; j < k->went.count; j++) {
        const Went *g = k->went.items + j;
        aza_json_open(&o);
        put_text(&o, "id", g->id), put_text(&o, "txn", g->txn), put_int(&o, "bytes", g->bytes), put_text(&o, "words", g->words), put_item(&o, "reply", g->reply), aza_json_key(&o, "file"), aza_json_put_raw(&o, aza_str(g->file));
        aza_json_close(&o);
      }
      aza_json_close_list(&o);
    }
    if (one.length > empty) aza_json_close(&o), aza_json_key(&m, key.at), aza_json_put_raw(&m, aza_all(&one));
    aza_free(&key), aza_free(&one), aza_free(&goes.text), free(goes.jobs.items);
  }
  aza_json_close(&w), aza_json_close(&m);
  AzaBuf both = {};
  AzaJsonOut o = {.buf = &both};
  aza_json_open(&o);
  put_text(&o, "of", whose), aza_json_key(&o, "drafts"), aza_json_put_raw(&o, aza_all(&words)), aza_json_key(&o, "more"), aza_json_put_raw(&o, aza_all(&more));
  if (before) aza_json_key(&o, "before"), aza_json_put_raw(&o, aza_str(before));
  aza_json_close(&o);
  words_keep(&both);
  aza_free(&words), aza_free(&more);
}
static void save_later(void *none) {
  az_lock();
  uint64_t since = aza_ticks_ms() - last_change;
  if (!dirty) waits = false;
  else if (since + 1 < SAVED_AFTER) aza_run_later(talk_pool(), (uint32_t)(SAVED_AFTER - since), save_later, NULL);
  else waits = false, save();
  az_unlock();
}
static void changes(void) {
  dirty = true, last_change = aza_ticks_ms();
  if (!waits) waits = true, aza_run_later(talk_pool(), SAVED_AFTER, save_later, NULL);
}
// iOS may end the app without a word: at once when a chat is left, the app goes away, or something was sent.
void drafts_flush(void) { if (dirty || all.count) save(); }

// ==== reading them =================================================================================

static const char *text_at(const AzaJson *o, const char *key) { return aza_json_str(aza_json_get(o, key)).at; }
static int int_at(const AzaJson *o, const char *key) { return (int)aza_json_int(aza_json_get(o, key), 0); }
static Media media_at(const AzaJson *o) { return (Media){.source = text_at(o, "source"), .blur = text_at(o, "blur"), .w = int_at(o, "w"), .h = int_at(o, "h"), .moves = int_at(o, "moves")}; }
static const Item *item_at(const AzaJson *o) {
  const char *event = text_at(o, "event"), *who = text_at(o, "who");
  if (!event || !who) return NULL;
  int said = int_at(o, "said");
  Message m = {.event = event, .who = who, .name = text_at(o, "name"), .face = text_at(o, "face"), .text = text_at(o, "text"), .html = text_at(o, "html"), .file = text_at(o, "file"),
               .at = aza_json_int(aza_json_get(o, "at"), 0), .said = said >= 0 && said <= SAID_UNKNOWN ? (Said)said : SAID_UNKNOWN, .mine = int_at(o, "mine"), .can_reply = true, .gone = -1,
               .media = media_at(aza_json_get(o, "media")), .thumb = media_at(aza_json_get(o, "thumb"))};
  if (!m.name && who) m.name = short_name(who);
  return item_new(event, ITEM_MESSAGE, &m, NULL, 0);
}
static void pairs_at(const AzaJson *o, const char *(**list)[2], int *count) {
  AZA_EACH(one, o) if (one->kind == AZA_STRING) pair_put(list, count, one->key.at, one->text.at, true);
}

static bool words_read(AzaBuf *b) {                           // false: it is there and can't be read
  AzaBuf path = {};
  words_path(&path);
  bool good = !aza_exists(path.at) || aza_read_file(b, path.at, NULL);
  aza_free(&path);
  return good;
}
void drafts_read(void) {
  az_lock();
  bool there = read_already || ahead.at || next_words.runs || forgets;
  uint32_t now = account;
  az_unlock();
  if (there) return;
  AzaBuf b = {};
  if (!words_read(&b)) return;
  az_lock();
  if (!read_already && !ahead.at && now == account && !next_words.runs && !forgets) ahead = b, b = (AzaBuf){};
  az_unlock();
  aza_free(&b);
}

static void ended(void);
static Kept *kept_new(AzaStr key) {
  Kept *k = AZA_NEW(Kept);
  ptrdiff_t bar = aza_find(key, AZA_STR("|"));
  k->room = aza_text(bar < 0 ? key : aza_upto(key, (size_t)bar)), k->root = bar < 0 ? NULL : aza_text(aza_from(key, (size_t)bar + 1));
  k->account = account;
  set(&k->d.text, AZA_NONE);
  AZA_PUSH(&all, k);
  return k;
}
static Kept *kept_for(AzaStr key) {
  for (size_t i = 0; i < all.count; i++) {
    AzaStr room = aza_str(all.items[i]->room), root = aza_str(all.items[i]->root);
    if (aza_starts(key, room) && (root.at ? key.length == room.length + 1 + root.length && aza_ends(key, root) : key.length == room.length)) return all.items[i];
  }
  return kept_new(key);
}
// The names of the files these speak of, a line each: the sweep leaves them alone.
static void names_in(AzaBuf *names, const AzaJson *more) {
  AZA_EACH(one, more) {
    AZA_EACH(f, aza_json_get(one, "files")) aza_add(names, aza_json_str(aza_json_get(f, "path"))), aza_add_byte(names, '\n');
    AZA_EACH(g, aza_json_get(one, "went")) aza_add(names, aza_json_str(aza_json_path(g, "file.path"))), aza_add_byte(names, '\n');
  }
}
static AzaBuf *names_of(const AzaJson *more, const AzaJson *others) {
  AzaBuf *names = AZA_NEW(AzaBuf);
  aza_add_byte(names, '\n');
  names_in(names, more);
  AZA_EACH(one, others) names_in(names, aza_json_get(one, "more"));
  return names;
}
// From the start: an account can end that nobody has written in since the app began, and its drafts lie there all the same.
__attribute__((constructor)) static void listens(void) { when_ended(ended); }
static void begun(void) {
  // Whose they are has to be known. And what was written or deleted last has to be done: after a sign-out, for the next one.
  if (read_already || !you()->id || next_words.runs || forgets) return;
  AzaBuf file = ahead;
  ahead = (AzaBuf){};
  if (!file.at && !words_read(&file)) return;                 // tried again the next time somebody asks
  read_already = true;
  AzaArena arena = {};
  const AzaJson *is = aza_json_read(&arena, aza_all(&file), NULL), *words = aza_json_get(is, "drafts"), *more = aza_json_get(is, "more"), *others = aza_json_get(is, "before");
  const AzaJson *old = keep_json(&arena, "drafts"), *old_more = keep_json(&arena, "drafts.more");
  moves_in = old || old_more;                                 // also if they have moved already, and only weren't taken away there
  if (!is) words = old, more = old_more;
  AzaStr me = aza_str(you()->id), of = aza_json_str(aza_json_get(is, "of"));
  const AzaJson *mine = NULL;                                 // by hand: an id has dots in it
  AZA_EACH(one, others) if (aza_same(one->key, me)) mine = one;
  bool another = !aza_same(of, me) && (of.length || mine);    // nobody's: whoever was there last signed out, or they are from before it was said whose
  AzaBuf rest = {};
  AzaJsonOut out = {.buf = &rest};
  aza_json_open(&out);
  size_t empty = rest.length;
  AZA_EACH(one, others) if (!aza_same(one->key, me) && !aza_same(one->key, of)) aza_json_key_str(&out, one->key), aza_json_put(&out, one);
  if (another) {
    if (of.length && ((words && words->count) || (more && more->count))) {
      aza_json_key_str(&out, of), aza_json_open(&out);
      if (words) aza_json_key(&out, "drafts"), aza_json_put(&out, words);
      if (more) aza_json_key(&out, "more"), aza_json_put(&out, more);
      aza_json_close(&out);
    }
    words = aza_json_get(mine, "drafts"), more = aza_json_get(mine, "more");
  }
  aza_json_close(&out);
  free(whose), free(before);
  whose = aza_text(me), before = rest.length > empty + 1 ? aza_text(aza_all(&rest)) : NULL;
  aza_free(&rest);
  AzaBuf *names = names_of(more, NULL), *spared = names_of(NULL, before ? aza_json_read(&arena, aza_str(before), NULL) : NULL);
  aza_add(names, aza_all(spared));
  aza_free(spared), free(spared);
  for (size_t i = 0; i < all.count; i++) for (int f = 0; f < all.items[i]->d.file_count; f++) file_name(names, all.items[i]->d.files[f]), aza_add_byte(names, '\n');
  bool written = all.count;                                   // somebody wrote before this could be read
  AZA_EACH(one, words) if (one->kind == AZA_STRING) {
    Kept *k = kept_for(one->key);
    if (!blank(k->d.text)) {
      AzaBuf b = {};
      aza_add_format(&b, "%.*s\n%s", AZA_ARG(one->text), k->d.text);
      k->d.from += (int)one->text.length + 1, k->d.to += (int)one->text.length + 1;
      set(&k->d.text, aza_all(&b));
      aza_free(&b);
      continue;
    }
    set(&k->d.text, one->text);
    k->d.from = k->d.to = (int)one->text.length;
  }
  AZA_EACH(one, more) {
    Kept *k = kept_for(one->key);
    Draft *d = &k->d;
    if (d->reply || d->edit) continue;
    if (int_at(one, "from")) d->from = within(d->text, int_at(one, "from") - 1), d->to = within(d->text, int_at(one, "to") - 1);
    if (d->to < d->from) d->to = d->from;
    d->reply = item_at(aza_json_get(one, "reply")), d->edit = item_at(aza_json_get(one, "edit"));
    if (d->edit) {
      set(&d->correction, aza_json_str(aza_json_get(one, "correction")));
      d->from = d->to = (int)strlen(d->correction);
    }
    pairs_at(aza_json_get(one, "emotes"), &d->emotes, &d->emote_count), pairs_at(aza_json_get(one, "mentions"), &d->mentions, &d->mention_count);
    d->room_mention = names_room(draft_text(d));
    AZA_EACH(g, aza_json_get(one, "went")) {
      const AzaJson *f = aza_json_get(g, "file");
      if (!text_at(g, "id") || !text_at(f, "path")) continue;
      AzaBuf b = {};
      aza_json_put(&(AzaJsonOut){.buf = &b}, f);
      AZA_PUSH(&k->went, ((Went){.id = aza_text(aza_str(text_at(g, "id"))), .txn = aza_text(aza_str(text_at(g, "txn"))), .path = aza_text(aza_str(text_at(f, "path"))), .file = b.at,
                                 .bytes = aza_json_int(aza_json_get(g, "bytes"), 0), .words = aza_text(aza_str(text_at(g, "words"))), .reply = item_at(aza_json_get(g, "reply"))}));
    }
    const AzaJson *files = aza_json_get(one, "files");
    if (!files || !files->count) continue;
    AzaBuf b = {};
    AzaJsonOut out = {.buf = &b};
    aza_json_put(&out, files);
    k->files = aza_json_read(&k->read, aza_put_str(&k->read, aza_all(&b)), NULL);
    aza_free(&b);
  }
  aza_arena_free(&arena), aza_free(&file);
  run_aside(sweep, names);
  next_words.was = 0;
  if (moves_in || another || written) save();
}

static void went_free(Went *g) { free(g->id), free(g->txn), free(g->path), free(g->file), free(g->words), let_go(g->reply); }
// An account's, on the disk: those of others stay, with their files. Also of one that wasn't opened since the app began (`id` NULL): the file says whose it is. And if
// what was to be written last couldn't be, the file still speaks of whoever was there before: then theirs stays, and this one's is among the others.
static void forget_it(void *id) {
  AzaBuf file = {}, left = {};
  AzaArena arena = {};
  words_read(&file);
  const AzaJson *is = aza_json_read(&arena, aza_all(&file), NULL), *of = aza_json_get(is, "of"), *more = NULL;
  AzaStr gone = id ? aza_str(id) : aza_json_str(of);
  AzaJsonOut out = {.buf = &left};
  bool any = false;
  aza_json_open(&out);
  if (aza_json_str(of).length && !aza_same(aza_json_str(of), gone)) {
    any = true, more = aza_json_get(is, "more");
    AZA_EACH(one, is) if (!aza_same(one->key, AZA_STR("before"))) aza_json_key_str(&out, one->key), aza_json_put(&out, one);
  }
  aza_json_key(&out, "before"), aza_json_open(&out);
  AZA_EACH(one, aza_json_get(is, "before")) if (!aza_same(one->key, gone)) any = true, aza_json_key_str(&out, one->key), aza_json_put(&out, one);
  aza_json_close(&out), aza_json_close(&out);
  if (any) {
    if (words_put(left.at)) sweep(names_of(more, aza_json_get(aza_json_read(&arena, aza_all(&left), NULL), "before")));
  } else {
    aza_clear(&left);
    aza_add_format(&left, "%s/drafts", host_folder());
    aza_remove_tree(left.at);
  }
  aza_free(&file), aza_free(&left), aza_arena_free(&arena);
  free(id);
  az_lock();
  forgets--;
  busy(-1);
  az_unlock();
}
static void draft_clear(Draft *d) {
  for (int i = 0; i < d->file_count; i++) attach_free(d->files[i]);   // what is kept of them is the account's end's to say
  emotes_clear(d);
  let_go(d->reply), let_go(d->edit);
  free(d->text), free(d->correction), free(d->files), free(d->emotes), free(d->mentions);
  *d = (Draft){};
}
static void ended(void) {                                     // whoever shows one may hold it until the frame is over: it stays, empty, and is nobody's
  for (size_t i = 0; i < all.count; i++) {
    draft_clear(&all.items[i]->d);
    set(&all.items[i]->d.text, AZA_NONE);
    aza_arena_free(&all.items[i]->read), all.items[i]->files = NULL;
    for (size_t k = 0; k < all.items[i]->went.count; k++) went_free(all.items[i]->went.items + k);
    all.items[i]->went.count = 0;
  }
  all.count = 0;
  account++;
  dirty = read_already = false;
  aza_free(&ahead);
  char *id = whose;
  free(before);
  whose = before = NULL, next_words.was = 0;
  if (you_keeps()) return free(id);                                    // only the session is over: they are written, and wait for whoever comes back
  moves_in = false;
  forgets++;
  busy(1);
  run_aside(forget_it, id);                                   // after what is still being written: that may say whose is whose
  keep_set_json("drafts", NULL), keep_set_json("drafts.more", NULL);
}

// ---- its files, once somebody looks

typedef struct { Kept *k; uint32_t account; char *path; bool original, strip; } Back;
static void file_back(void *of, Attachment *a) {
  Back *b = of;
  if (b->account == account) {
    b->k->d.reading--;
    if (a) {
      if (b->original) a->original = true;
      a->strip = b->strip;
      Draft *d = &b->k->d;
      d->files = aza_grow(d->files, aza_times((size_t)d->file_count + 1, sizeof *d->files));
      d->files[d->file_count++] = a;
      file_kept(a, true);
      save();                                                 // under its new name, before the old one goes
    }
    az_wake();
  } else attach_free(a);
  run_aside(clone_it, memcpy(aza_alloc(sizeof(Clone)), &(Clone){NULL, b->path}, sizeof(Clone)));
  free(b);
}
static void file_returns(Kept *k, const AzaJson *f) {
  AzaBuf path = {};
  AzaStr name = aza_json_str(aza_json_get(f, "path"));
  if (!name.length || aza_find(name, AZA_STR("/")) >= 0) return;
  file_path(&path, name);
  Back *b = AZA_NEW(Back);
  *b = (Back){k, account, path.at, int_at(f, "original"), int_at(f, "strip")};
  k->d.reading++;
  if (!int_at(f, "voice")) return attach_file(path.at, text_at(f, "name"), false, file_back, b);
  AzaStr hex = aza_json_str(aza_json_get(f, "wave"));
  uint8_t *wave = aza_alloc(hex.length / 2 + 1);
  int n = aza_from_hex(hex, wave, hex.length / 2) ? (int)(hex.length / 2) : 0;
  // Its sound is taken over by whoever plays it: a copy, for the clone goes once it is under its new name.
  AzaBuf copy = {};
  aza_add_format(&copy, "%s-", path.at);
  file_back(b, clonefile(path.at, copy.at, 0) ? NULL : attach_voice(copy.at, aza_json_int(aza_json_get(f, "lasts"), 0), wave, n));
  aza_free(&copy);
  free(wave);
}
static void files_back(Kept *k) {
  const AzaJson *files = k->files;
  if (!files) return;
  k->files = NULL;
  AZA_EACH(f, files) file_returns(k, f);
  aza_arena_free(&k->read);
}

// ---- those that went

static Kept *kept_in(const char *room, const char *root) {
  begun();
  AzaBuf key = {};
  aza_add_format(&key, root ? "%s|%s" : "%s", room, root);
  Kept *k = kept_for(aza_all(&key));
  aza_free(&key);
  return k;
}
void draft_file_went(const char *room, const char *root, const Attachment *a, const char *words, const Item *reply) {
  if (!a->path) return;
  Kept *k = kept_in(room, root);
  AzaBuf file = {}, name = {};
  put_file(&(AzaJsonOut){.buf = &file}, a);
  file_name(&name, a);
  AZA_PUSH(&k->went, ((Went){.id = aza_text(aza_str(a->id)), .path = name.at, .file = file.at, .words = words && *words ? aza_text(aza_str(words)) : NULL, .reply = aza_snap_hold(reply), .bytes = a->bytes, .here = true}));
}
static void words_back(Draft *d, const char *text);
static char *names_back(Draft *d, const char *text);
void drafts_meet(Talk *t, const Items *rows) {
  begun();
  Kept *k = NULL;
  for (size_t i = 0; i < all.count && !k; i++) if (!strcmp(all.items[i]->room, t->room) && same_text(all.items[i]->root, t->root)) k = all.items[i];
  bool other = false;
  for (size_t i = 0; k && i < k->went.count;) {
    Went *g = k->went.items + i;
    uint64_t key = key_local(g->id);
    const Item *row = NULL;
    for (int n = rows->count; n-- && !row;)
      if (rows->of[n]->kind == ITEM_MESSAGE && (made(rows->of[n])->local == key || made(rows->of[n])->key == key || (g->txn && same_text(rows->of[n]->m.txn, g->txn)))) row = rows->of[n];
    if (row && !g->txn && row->m.txn) g->txn = aza_text(aza_str(row->m.txn)), other = true;
    bool back = false;
    if (row && !row->m.event) {
      // Too large for the engine to keep, and it was closed since: as the app ended, or only went away. It has the row, and nothing to send any more.
      back = made(row)->refused && row->m.bytes > ENGINE_KEEPS && made(row)->local;
      if (!back) { i++; continue; }
      talk_delete(t, row);
    } else if (!row) {
      if (g->here && !g->txn) { i++; continue; }              // its row is on its way here
      back = !g->here && !g->txn && g->bytes > ENGINE_KEEPS;  // nobody ever saw it go. Else it went, and is further up by now, or was taken back
    }
    Went gone = *g;
    memmove(g, g + 1, (--k->went.count - i) * sizeof *g);
    other = true;
    if (back) {
      AzaArena arena = {};
      const AzaJson *f = aza_json_read(&arena, aza_str(gone.file), NULL);
      file_returns(k, f);
      const char *name = text_at(f, "name");
      say_problem(say("%s wasn’t sent. It’s back in your draft", name && *name ? name : "Your file"));   // or it would only jump back, and nobody knew why
      aza_arena_free(&arena);
      if (gone.words) {
        char *text = names_back(&k->d, gone.words);
        words_back(&k->d, text);
        free(text);
      }
      if (gone.reply && !k->d.reply && !k->d.edit) k->d.reply = gone.reply, gone.reply = NULL;   // unless another is being answered by now
      az_wake();
    } else {
      AzaBuf path = {};
      file_path(&path, aza_str(gone.path));
      run_aside(clone_it, memcpy(aza_alloc(sizeof(Clone)), &(Clone){NULL, path.at}, sizeof(Clone)));
    }
    went_free(&gone);
  }
  if (other) changes();
}

Draft *draft(const char *room, const char *root) {
  Kept *k = kept_in(room, root);
  files_back(k);
  return &k->d;
}
const char *draft_text(const Draft *d) { return d->edit ? (d->correction ? d->correction : "") : d->text ? d->text : ""; }

// ==== writing ======================================================================================

void draft_set(Draft *d, const char *text, int from, int to) {
  char **at = d->edit ? &d->correction : &d->text;
  if (!text) text = "";
  bool other = !same_text(*at, text);
  if (!other && d->from == from && d->to == to) return;
  if (other) set(at, aza_str(text)), d->room_mention = names_room(text);
  d->from = from, d->to = to;
  if (!kept(d)->room || kept(d)->account != account) return;
  changes();
}
static void target_gone(Draft *d) {
  bool edited = d->edit;
  let_go(d->reply), let_go(d->edit);
  d->reply = d->edit = NULL;
  if (!edited) return;
  free(d->correction), d->correction = NULL;
  d->from = d->to = (int)strlen(d->text ? d->text : "");
  d->room_mention = names_room(d->text);
}
void draft_reply(Draft *d, const Item *i) {
  if (!i && !d->reply && !d->edit) return;
  aza_snap_hold(i);
  target_gone(d);
  d->reply = i;
  changes();
  az_wake();
}

static void unescaped(AzaBuf *b, AzaStr s) {
  static const struct { AzaStr from; char to; } marks[] = {{{"&amp;", 5}, '&'}, {{"&lt;", 4}, '<'}, {{"&gt;", 4}, '>'}, {{"&quot;", 6}, '"'}, {{"&#39;", 5}, '\''}, {{"&#x27;", 6}, '\''}};
  while (s.length) {
    size_t n = 0;
    for (size_t i = 0; i < 6 && !n; i++) if (aza_starts(s, marks[i].from)) aza_add_byte(b, (uint8_t)marks[i].to), n = marks[i].from.length;
    if (!n) aza_add_byte(b, (uint8_t)*s.at), n = 1;
    s = aza_from(s, n);
  }
}
static bool attribute(AzaBuf *b, AzaStr tag, const char *name) {
  char key[16];
  int n = snprintf(key, sizeof key, " %s=\"", name);
  ptrdiff_t at = aza_find(tag, aza_bytes(key, (size_t)n));
  if (at < 0) return false;
  AzaStr rest = aza_from(tag, (size_t)at + (size_t)n);
  ptrdiff_t end = aza_find(rest, AZA_STR("\""));
  if (end < 0) return false;
  aza_clear(b);
  unescaped(b, aza_upto(rest, (size_t)end));
  return true;
}
// The custom emoji in a message: where each one's picture is, by its name.
static void emotes_of(Draft *d, const char *html) {
  AzaBuf url = {}, code = {};
  for (AzaStr s = aza_str(html); s.length;) {
    ptrdiff_t at = aza_find(s, AZA_STR("<img"));
    if (at < 0) break;
    s = aza_from(s, (size_t)at);
    ptrdiff_t end = aza_find(s, AZA_STR(">"));
    if (end < 0) break;
    AzaStr tag = aza_upto(s, (size_t)end);
    s = aza_from(s, (size_t)end);
    if (!attribute(&url, tag, "src") || !attribute(&code, tag, "alt") || !aza_starts(aza_all(&url), AZA_STR("mxc://"))) continue;
    AzaStr c = aza_all(&code);
    while (c.length && *c.at == ':') c = aza_from(c, 1);
    while (c.length && c.at[c.length - 1] == ':') c.length--;
    char *name = aza_text(c);
    if (*name) pair_put(&d->emotes, &d->emote_count, name, url.at, true);
    free(name);
  }
  aza_free(&url), aza_free(&code);
}
// "[Mira](https://matrix.to/#/@mira:aza.network)" is "@Mira" again, as it was written.
static char *names_back(Draft *d, const char *text) {
  AzaBuf out = {};
  AzaStr s = aza_str(text), link = AZA_STR("](https://matrix.to/#/@");
  aza_room(&out, s.length + 1);
  while (s.length) {
    ptrdiff_t at = aza_find(s, link), open = at;
    if (at < 0) break;
    while (open > 0 && s.at[open] != '[' && s.at[open] != '\n') open--;
    AzaStr user = aza_from(s, (size_t)at + link.length - 1);
    ptrdiff_t end = aza_find(user, AZA_STR(")"));
    if (s.at[open] != '[' || end < 0 || open + 1 >= at) {
      aza_add(&out, aza_upto(s, (size_t)at + link.length));
      s = aza_from(s, (size_t)at + link.length);
      continue;
    }
    aza_add(&out, aza_upto(s, (size_t)open));
    AzaBuf label = {};
    aza_add_format(&label, "@%.*s", (int)(at - open - 1), s.at + open + 1);
    char *who = aza_text(aza_upto(user, (size_t)end));
    pair_put(&d->mentions, &d->mention_count, label.at, who, true);
    aza_add(&out, aza_all(&label));
    free(who), aza_free(&label);
    s = aza_from(user, (size_t)end + 1);
  }
  aza_add(&out, s);
  char *text_out = aza_text(aza_all(&out));
  aza_free(&out);
  return text_out;
}
void draft_edit(Draft *d, const Item *i) {
  if (!i) return draft_reply(d, NULL);
  bool words = i->m.text && (i->m.said <= SAID_EMOTE || (i->m.said >= SAID_IMAGE && i->m.said <= SAID_FILE));
  if (!words) return;
  aza_snap_hold(i);
  target_gone(d);
  d->edit = i;
  emotes_of(d, i->m.html);
  d->correction = names_back(d, i->m.typed ? i->m.typed : i->m.text);
  d->from = d->to = (int)strlen(d->correction);
  d->room_mention = names_room(d->correction);
  changes();
  az_wake();
}

void draft_attach(Draft *d, Attachment *a) {
  if (!a) return;
  if (kept(d)->account != account) return attach_free(a);
  if (d->edit) target_gone(d);                                // it is for a new message, not the one being corrected
  d->files = aza_grow(d->files, aza_times((size_t)d->file_count + 1, sizeof *d->files));
  d->files[d->file_count++] = a;
  file_kept(a, true);
  changes();
  az_wake();
}
void draft_detach(Draft *d, int i) {
  if (i < 0 || i >= d->file_count) return;
  file_kept(d->files[i], false);
  attach_free(d->files[i]);
  memmove(d->files + i, d->files + i + 1, (size_t)(--d->file_count - i) * sizeof *d->files);
  changes();
  az_wake();
}
void draft_emote(Draft *d, const char *code, const char *address) { if (pair_put(&d->emotes, &d->emote_count, code, address, true)) changes(); }
void draft_mention(Draft *d, const char *name, const char *user) {
  if (*name == '@') name++;
  if (!user || !*user || !strcmp(user, "@room")) { d->room_mention = true; return; }
  AzaBuf label = {};
  aza_add_format(&label, "@%s", name);
  if (pair_put(&d->mentions, &d->mention_count, label.at, user, true)) changes();
  aza_free(&label);
}
bool draft_can_send(const Draft *d) {
  bool written = !blank(draft_text(d));
  return d->edit ? written : d->reading <= 0 && (written || d->file_count);
}

// ==== sending ======================================================================================

// Those it names: picked for it, or typed by name.
static void emotes_used(const Draft *d, const char *room, const char *text, Words *w) {
  for (int i = 0; i < d->emote_count; i++) {
    AzaBuf b = {};
    aza_add_format(&b, ":%s:", d->emotes[i][0]);
    if (strstr(text, b.at)) AZA_PUSH(&w->emotes, ((Pair){aza_text(aza_str(d->emotes[i][0])), aza_text(aza_str(d->emotes[i][1]))}));
    aza_free(&b);
  }
  for (const char *at = strchr(text, ':'), *end; at && (end = strpbrk(at + 1, ": \n\t")); at = *end == ':' ? end : strchr(end, ':')) {
    int n = (int)(end - at - 1);
    if (*end != ':' || !n) continue;
    char *code = aza_text(aza_bytes(at + 1, (size_t)n));
    bool has = false;
    for (size_t i = 0; i < w->emotes.count && !has; i++) has = !strcmp(w->emotes.items[i].a, code);
    const char *address = has ? NULL : emote_named(room, code, n);
    if (address) AZA_PUSH(&w->emotes, ((Pair){code, aza_text(aza_str(address))})); else free(code);
  }
}
// The names that were picked, as links; and who they are, as the engine's `mentions`. An @ that nobody was picked for may still mean somebody: then nothing is
// said of it at all (NULL), and the server looks for names in the text.
static char *names_said(const Draft *d, const char *text, Words *w, char **names) {
  AzaBuf out = {}, json = {};
  bool open = false;
  for (const char *at = text; *at;) {
    int best = -1;
    size_t length = 0;
    for (int i = 0; *at == '@' && i < d->mention_count; i++) {
      size_t n = strlen(d->mentions[i][0]);
      if (n > length && !strncmp(at, d->mentions[i][0], n) && !word_byte((unsigned char)at[n])) best = i, length = n;
    }
    if (best < 0) {
      bool room = !strncmp(at, "@room", 5) && !word_byte((unsigned char)at[5]);
      open |= *at == '@' && !room && at[1] && !strchr(" \n\t", at[1]) && (at == text || !word_byte((unsigned char)at[-1]));
      aza_add_byte(&out, (uint8_t)*at++);
      continue;
    }
    aza_add_byte(&out, '[');
    for (const char *c = d->mentions[best][0] + 1; *c; c++) if (*c != '[' && *c != ']') aza_add_byte(&out, (uint8_t)*c);
    aza_add_format(&out, "](https://matrix.to/#/%s)", d->mentions[best][1]);
    bool has = false;
    for (size_t i = 0; i < w->mentions.count && !has; i++) has = !strcmp(w->mentions.items[i].a, d->mentions[best][0]);
    if (!has) AZA_PUSH(&w->mentions, ((Pair){aza_text(aza_str(d->mentions[best][0])), aza_text(aza_str(d->mentions[best][1]))}));
    at += length;
  }
  bool room = names_room(text);
  *names = NULL;
  if (w->mentions.count || room || !open) {
    AzaJsonOut o = {.buf = &json};
    aza_json_open(&o);
    aza_json_key(&o, "userIds"), aza_json_open_list(&o);
    for (size_t i = 0; i < w->mentions.count; i++) {
      bool has = false;
      for (size_t k = 0; k < i && !has; k++) has = !strcmp(w->mentions.items[k].b, w->mentions.items[i].b);
      if (!has) aza_json_put_text(&o, w->mentions.items[i].b);
    }
    aza_json_close_list(&o);
    aza_json_key(&o, "room"), aza_json_put_bool(&o, room);
    aza_json_close(&o);
    *names = json.at;
  }
  if (!out.at) aza_add_text(&out, "");
  return out.at ? out.at : aza_text(AZA_STR(""));
}

void draft_send(Draft *d, Talk *t) {
  Kept *k = kept(d);
  if (!draft_can_send(d) || k->account != account) return;
  char *text = aza_text(aza_trim(aza_str(draft_text(d))));
  if (t) talk_typing(t, false);
  Words w = {};
  char *names, *says = names_said(d, text, &w, &names);
  emotes_used(d, k->room, text, &w);
  if (d->edit) {
    edit_send(k->room, k->root, d->edit, says, w.emotes.items, (int)w.emotes.count, w.mentions.count || names_room(text) ? names : NULL);
    words_free(&w);
    free(text), free(says), free(names);
    target_gone(d);
    changes();
    az_wake();
    return;
  }
  Job *j = AZA_NEW(Job);
  j->kind = d->file_count ? JOB_FILES : JOB_WORDS;
  w.text = text;
  j->words = w, j->says = says, j->names = names;
  j->reply = d->reply, d->reply = NULL;
  j->files = d->files, j->file_count = d->file_count;
  d->files = NULL, d->file_count = 0;
  set(&d->text, AZA_NONE);
  d->from = d->to = 0, d->room_mention = false;
  emotes_clear(d);
  job_send(k->room, k->root, j);
  room_wrote(k->room);
  save();
  az_wake();
}
static void pick_send(Draft *d, Job *j) {                     // at once, as the answer if one is open
  Kept *k = kept(d);
  j->reply = d->edit ? NULL : aza_snap_hold(d->reply);
  if (d->reply) draft_reply(d, NULL);
  if (k->account == account) job_send(k->room, k->root, j), room_wrote(k->room);
  az_wake();
}
void draft_send_sticker(Draft *d, Talk *t, const char *url, const char *body, int w, int h, const char *kind, int64_t bytes) {
  if (kept(d)->account != account) return;
  Job *j = AZA_NEW(Job);
  *j = (Job){.kind = JOB_STICKER, .url = aza_text(aza_str(url)), .body = aza_text(aza_str(body ? body : "")), .mime = aza_text(aza_str(kind)), .w = w, .h = h, .bytes = bytes};
  pick_send(d, j);
}
// Its file's name is its title: what other apps show, and what it is found by.
static char *gif_name(const char *title) {
  enum { LONGEST = 96 };
  AzaBuf b = {};
  AzaStr s = aza_str(title);
  if (aza_ends(s, AZA_STR(".webp"))) s.length -= 5;
  int letters = 0;
  bool gap = false;
  for (size_t i = 0; i < s.length; i++) {
    unsigned char c = (unsigned char)s.at[i];
    if (c <= ' ' || c == 127 || strchr("\\/:*?\"<>|", c)) { gap = b.length > 0; continue; }
    if ((c & 0xc0) != 0x80 && (letters += 1 + gap) > LONGEST) break;
    if (gap) aza_add_byte(&b, ' '), gap = false;
    aza_add_byte(&b, c);
  }
  if (!b.length) aza_add_text(&b, "GIF");
  aza_add_text(&b, ".webp");
  return b.at;
}
void draft_send_gif(Draft *d, Talk *t, const char *url, const char *name, int w, int h) {
  if (kept(d)->account != account) return;
  Job *j = AZA_NEW(Job);
  *j = (Job){.kind = JOB_GIF, .url = aza_text(aza_str(url)), .body = gif_name(name), .w = w, .h = h};
  pick_send(d, j);
}

// What couldn't go is there again, before whatever was written since.
static void words_back(Draft *d, const char *text) {
  AzaBuf b = {};
  aza_add_text(&b, text);
  int moved = (int)b.length;
  if (d->text && *d->text) aza_add_byte(&b, '\n'), aza_add_text(&b, d->text), moved++;
  if (!d->edit) {
    bool had = d->text && *d->text;
    d->from = had ? d->from + moved : moved, d->to = had ? d->to + moved : moved;
  }
  set(&d->text, aza_all(&b));
  aza_free(&b);
  d->room_mention = names_room(draft_text(d));
}
void draft_back(const char *room, const char *root, Job *j) {
  Draft *d = draft(room, root);
  if (!j->begun && !blank(j->words.text)) {
    words_back(d, j->words.text);
    for (size_t i = 0; i < j->words.emotes.count; i++) pair_put(&d->emotes, &d->emote_count, j->words.emotes.items[i].a, j->words.emotes.items[i].b, false);
    for (size_t i = 0; i < j->words.mentions.count; i++) pair_put(&d->mentions, &d->mention_count, j->words.mentions.items[i].a, j->words.mentions.items[i].b, false);
  }
  if (!j->begun && j->reply && !d->reply && !d->edit) d->reply = j->reply, j->reply = NULL;
  if (j->file_count) {
    d->files = aza_grow(d->files, aza_times((size_t)(d->file_count + j->file_count), sizeof *d->files));
    memmove(d->files + j->file_count, d->files, (size_t)d->file_count * sizeof *d->files);
    memcpy(d->files, j->files, (size_t)j->file_count * sizeof *d->files);
    d->file_count += j->file_count, j->file_count = 0;
  }
  save();
  az_wake();
}
