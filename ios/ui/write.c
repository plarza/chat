// What is written at the foot of a conversation: one card of glass over it. From its top: whom to name, or which emoji, while one is being typed; what is answered or
// corrected; what goes along; the words, or the voice that is recorded. Under it, in the keyboard's place, the last photos, the camera and files.
//
// All of it stands in the draft (draft.c). Here is only how it looks and what a hand does to it, so a page that comes over it, or iOS ending the app, loses nothing.
#include "bars.h"
#include "media.h"
#include "voice.h"
#include "unicode.h"
#include <stdio.h>
#include <stdlib.h>

enum { FIELD = IN_WRITE, PLUS, FACES, SEND, STOP, DROP, QUOTED, UNQUOTE, TILE, UNTILE, NAMED, SIGN, CAMERA, PHOTOS, FILES, RECENT, MAY };
#define ID "write"                                            // the field's name, whichever chat it is for
enum { SLOTS = 4, EACH = 4096, MOST_PHOTOS = 16, MOST_RECENT = 64, MOST_FOUND = 8, ROWS = 4 };
static const float INSIDE = 17;                               // from the card's side to what is written
static const float ICONS = 22, WORDS = 48;                    // the card's two columns: what can be touched is centred on the first, words begin at the second
static const float TILE_SIDE = 72, TRAY = 82, TAIL = 32, ABOVE = 4;
static const float LOCKS = 64, THROWS = 96;                   // points up and to the left while the microphone is held
static const uint64_t HELD = 256;                             // ms: a shorter touch of the microphone is a tap

// ---- what there is of each chat that is written in

typedef struct {
  char id[40], preview[64], name[128];
  AttachKind kind;
  int64_t bytes, lasts;
  bool original, gone;
  uint8_t wave[32];
  Spring in;
} Tile;
typedef struct { enum { SOMEBODY, EVERYBODY, OWN, UNICODE_ } kind; char text[128], id[256], face[256]; } Found_;   // text: a name, a shortcode or the emoji; face: its picture's address
typedef struct { char id[128], file[40]; bool comes; } Taken;   // one of the last photos that goes along; file: as what, once it is read

typedef struct {
  Draft *of;
  Talk *talk;
  char room[256], root[256], hint[256];
  double seen;
  int away;                                                   // frames since it was last drawn
  bool due, fresh, other;                                     // drawn, and not moved since; drawn for the first time; its words are others than were measured
  char *shown;                                                // what the field has
  bool holds;                                                 // it was written in when something came over it
  uint64_t yields;                                            // ms: since when the panel waits for the keyboard to come up over it; 0: it doesn't
  AzRich *still;                                              // its words while another page has the field
  uint64_t still_of;
  float still_wide;
  const Item *target;                                         // what is answered or corrected, also while that goes
  bool corrects;
  Spring over, tray, found_high, field, can, check, panel, voice;
  AzScroll files, names, signs, grid;
  Tile *tiles;
  int tile_count, reading;
  Found_ found[MOST_FOUND + 1];
  int found_count, chosen, from, to;                          // from, to: what of the words it stands for
  bool finds, signs_only, dismissed;
  Rect words;
  char *goes;                                                 // sent while a photo of it was still read: its words, until all of it can go
  Taken taken[MOST_PHOTOS];
} Writing;
static Writing all[SLOTS];
// The system has one field: it is the uppermost page's, which is the one that was drawn last in the frame before.
static Writing *top, *top_was, *has_field;
static double frame_at;
static unsigned account;                                      // another number: another account
static float keys_high;                                       // the keyboard's height when it was last seen whole
static struct { char *ids[MOST_RECENT]; int count; bool asked, may_ask; } recent;   // may_ask: he was never asked whether we may see them, and isn't until he wants it
static int picking;                                           // so many sheets lay there as the emoji were opened
static Writing *picks_for;

#define N(w, i) ((int)((w) - all) * EACH + (i))
static Writing *of_n(int n) { return n >= 0 && n / EACH < SLOTS && *all[n / EACH].room ? all + n / EACH : NULL; }
static Writing *of_id(const char *id) { return strcmp(id, ID) ? NULL : has_field; }
static Draft *its(Writing *w) { return w->of = draft(w->room, *w->root ? w->root : NULL); }

static void clear(Writing *w) {
  if (w->goes) {                                              // another chat needs its place: it waits in the draft again
    Draft *d = its(w);
    const char *more = draft_text(d);
    AzaBuf b = {};
    aza_add_format(&b, "%s%s%s", w->goes, *w->goes && *more ? "\n" : "", more);
    draft_set(d, b.at, (int)b.length, (int)b.length);
    aza_free(&b);
  }
  free(w->goes);
  free(w->shown);
  az_rich_drop(w->still);
  aza_snap_drop(w->target);
  az_scroll_forget(w, sizeof *w);
  free(w->tiles);
  if (top == w) top = NULL;
  if (top_was == w) top_was = NULL;
  if (picks_for == w) picks_for = NULL;
  if (has_field == w) has_field = NULL;
  *w = (Writing){};
}
static Writing *writing(Draft *d, Talk *t) {
  const char *room = talk_room(t), *root = talk_root(t);
  Writing *old = all;
  for (Writing *w = all; w < all + SLOTS; w++) {
    if (*w->room && !strcmp(w->room, room) && !strcmp(w->root, root ? root : "")) return w->of = d, w->talk = t, w;
    if (w->seen < old->seen) old = w;
  }
  clear(old);
  old->of = d, old->talk = t, old->fresh = true;
  az_copy_text(old->room, sizeof old->room, room);
  az_copy_text(old->root, sizeof old->root, root ? root : "");
  return old;
}

// ---- who is in the chat, to be named

typedef struct { const char *id, *name, *face, *folded, *local; int power; uint64_t key; } Person;
static struct { char room[256]; AzaArena arena; Person *all; int count; bool everybody, comes; uint64_t at; } crowd;

static const char *folded(AzaArena *a, const char *s) {
  AzaBuf b = {};
  aza_add_lower(&b, aza_str(s));
  const char *out = aza_put_text(a, aza_all(&b));
  aza_free(&b);
  return out;
}
static void find(Writing *w, const char *text, int at);
static void got_people(void *of, const char *problem, const Member *m, int n) {
  char *id = of;
  bool ours = !strcmp(crowd.room, id);
  free(id);
  if (!ours) return;
  crowd.comes = false;
  if (problem) return;
  aza_arena_free(&crowd.arena);
  crowd.all = AZA_PUTS(&crowd.arena, Person, (size_t)n + 1), crowd.count = 0;
  const char *me = you()->id;
  for (int i = 0; i < n; i++) {
    if (strcmp(m[i].membership, "join") || (me && !strcmp(m[i].id, me))) continue;
    const char *name = m[i].name && *m[i].name ? m[i].name : short_name(m[i].id);
    AzaStr local = aza_str(m[i].id);
    if (aza_starts(local, AZA_STR("@"))) local = aza_from(local, 1);
    ptrdiff_t colon = aza_find(local, AZA_STR(":"));
    if (colon >= 0) local = aza_upto(local, (size_t)colon);
    crowd.all[crowd.count++] = (Person){.id = aza_put_text(&crowd.arena, aza_str(m[i].id)), .name = aza_put_text(&crowd.arena, aza_str(name)), .face = aza_put_text(&crowd.arena, aza_str(m[i].face)),
                                        .folded = folded(&crowd.arena, name), .local = folded(&crowd.arena, aza_put_text(&crowd.arena, local)), .power = m[i].power, .key = aza_hash(aza_str(m[i].id))};
  }
  for (Writing *w = all; w < all + SLOTS; w++)                // somebody was being looked for already
    if (w->finds && !w->signs_only && !strcmp(w->room, crowd.room) && w->shown) find(w, w->shown, w->to);
  az_wake();
}
// Who may call everybody: as much power as the chat asks for that, 50 where it says nothing.
static void got_power(void *of, const char *problem, const AzaJson *answer) {
  char *id = of;
  const char *me = you()->id;
  if (!problem && me && !strcmp(id, crowd.room)) {
    const AzaJson *c = aza_json_path(answer, "0.content"), *mine = aza_json_get(aza_json_get(c, "users"), me);
    int64_t power = aza_json_int(mine, aza_json_int(aza_json_get(c, "users_default"), 0));
    crowd.everybody = power >= aza_json_int(aza_json_path(c, "notifications.room"), 50);
  }
  free(id);
}
static void want_people(const char *id) {
  uint64_t now = aza_ticks_ms();
  bool same = !strcmp(crowd.room, id);
  if (same && (crowd.comes || now - crowd.at < 65536)) return;
  if (!same) aza_arena_free(&crowd.arena), crowd.all = NULL, crowd.count = 0, crowd.everybody = false;
  az_copy_text(crowd.room, sizeof crowd.room, id);
  crowd.at = now, crowd.comes = true;
  members(id, got_people, strdup(id));
  char *json = json_of("{s:s,s:s}", "roomId", id, "type", "m.room.power_levels");
  ask("roomState", json, got_power, strdup(id));
  free(json);
}

// Best first: the name begins with it, then a word of it does, then the address does, then either has it somewhere.
static int likeness(const Person *p, const char *q, size_t n) {
  if (!n) return 1;
  if (!strncmp(p->folded, q, n)) return 1;
  for (const char *at = p->folded; (at = strpbrk(at, " ._-"));)
    if (!strncmp(++at, q, n)) return 2;
  if (!strncmp(p->local, q, n)) return 3;
  return strstr(p->folded, q) || strstr(p->local, q) ? 4 : 0;
}
static void find_people(Writing *w, const char *q) {
  // Who spoke last is who is most often meant.
  uint64_t spoke[32];
  int speakers = 0, items = 0;
  const Item *const *said = talk_items(w->talk, &items);
  for (int i = items; i-- && items - i <= 1024 && speakers < 32;) {
    if (said[i]->kind != ITEM_MESSAGE || !said[i]->m.who || said[i]->m.update) continue;
    uint64_t key = aza_hash(aza_str(said[i]->m.who));
    int k = 0;
    while (k < speakers && spoke[k] != key) k++;
    if (k == speakers) spoke[speakers++] = key;
  }
  struct { const Person *p; int like, ago; } best[MOST_FOUND];
  int n = 0;
  size_t length = strlen(q);
  for (int i = 0; i < crowd.count; i++) {
    const Person *p = crowd.all + i;
    int like = likeness(p, q, length), ago = 0;
    if (!like) continue;
    while (ago < speakers && spoke[ago] != p->key) ago++;
    if (ago == speakers) ago = 32;
    int k = n;
    while (k && (best[k - 1].like != like ? best[k - 1].like > like : best[k - 1].ago != ago ? best[k - 1].ago > ago : best[k - 1].p->power != p->power ? best[k - 1].p->power < p->power
                                                                                                                                                      : strcmp(best[k - 1].p->folded, p->folded) > 0)) k--;
    if (k == MOST_FOUND) continue;
    if (n < MOST_FOUND) n++;
    memmove(best + k + 1, best + k, (size_t)(n - 1 - k) * sizeof *best);
    best[k] = (typeof(*best)){p, like, ago};
  }
  w->found_count = 0;
  for (int i = 0; i < n; i++) {
    Found_ *f = w->found + w->found_count++;
    *f = (Found_){.kind = SOMEBODY};
    az_copy_text(f->text, sizeof f->text, best[i].p->name);
    az_copy_text(f->id, sizeof f->id, best[i].p->id);
    az_copy_text(f->face, sizeof f->face, best[i].p->face ? best[i].p->face : "");
  }
  const Chat *r = room(w->room);
  if (crowd.everybody && r && !r->dm && !strncmp("room", q, length)) {
    Found_ *f = w->found + w->found_count++;
    *f = (Found_){.kind = EVERYBODY, .text = "room"};
  }
}
static void find_signs(Writing *w, const char *q) {
  w->found_count = 0;
  const EmotePack *packs;
  int n = emote_packs(w->room, &packs);
  for (int i = 0; i < n; i++)
    for (int k = 0; k < packs[i].count && w->found_count < MOST_FOUND / 2; k++) {
      const Emote *e = packs[i].emotes + k;
      bool had = false;
      if (!e->emoji || !strcasestr(e->code, q)) continue;
      for (int j = 0; j < w->found_count; j++) had |= !strcmp(w->found[j].text, e->code);   // the first pack to have it wins
      if (had) continue;
      Found_ *f = w->found + w->found_count++;
      *f = (Found_){.kind = OWN};
      az_copy_text(f->text, sizeof f->text, e->code);
      az_copy_text(f->face, sizeof f->face, e->url);
    }
  const char *signs[MOST_FOUND];
  int more = emoji_find(q, signs, MOST_FOUND - w->found_count);
  for (int i = 0; i < more; i++) {
    Found_ *f = w->found + w->found_count++;
    *f = (Found_){.kind = UNICODE_};
    az_copy_text(f->text, sizeof f->text, signs[i]);
  }
}
static bool blank(char c) { return c == ' ' || c == '\n' || c == '\t'; }
static bool in_code(const char *s, int at) {                  // a name in code stays a name
  int ticks = 0;
  for (int i = 0; i < at; i++) ticks += s[i] == '`';
  return ticks & 1;
}
// What is being typed just before the caret: "@mi" or ":smi", at the start or after a space.
static void find(Writing *w, const char *text, int at) {
  int i = at;
  while (i > 0 && !blank(text[i - 1]) && text[i - 1] != '@' && text[i - 1] != ':') i--;
  bool begun = i > 0 && !blank(text[i - 1]) && (i == 1 || blank(text[i - 2]));
  char mark = begun ? text[i - 1] : 0;
  bool was = w->finds, same = was && w->from == i - 1;
  if (!same) w->dismissed = w->dismissed && w->from == i - 1;
  w->finds = false;
  if (!begun || w->dismissed || at - i > 64 || (mark == ':' && at - i < 2) || in_code(text, i)) return;
  AzaBuf q = {};
  aza_add_lower(&q, aza_bytes(text + i, (size_t)(at - i)));
  aza_add_text(&q, "");
  w->signs_only = mark == ':';
  if (mark == '@') want_people(w->room), find_people(w, q.at ? q.at : "");
  else find_signs(w, q.at);
  aza_free(&q);
  w->from = i - 1, w->to = at, w->chosen = 0;
  w->finds = w->found_count > 0;
  if (!same) az_scroll_reset(&w->names), az_scroll_reset(&w->signs);
  if (!w->finds && mark == '@') w->finds = crowd.comes;       // they are on their way: then it is looked again
}

// ---- the words

static void gives(Writing *w, const char *text, int from, int to) {   // to the field
  char *copy = strdup(text);
  free(w->shown);
  w->shown = copy, w->other = true;
  if (has_field == w) az_editor_text(ID, copy, from, to);
}
static void complete(Writing *w, int i) {
  if (i < 0 || i >= w->found_count || !w->shown) return;
  Draft *d = its(w);
  Found_ f = w->found[i];
  int length = (int)strlen(w->shown), from = clampf(w->from, 0, length), to = clampf(w->to, from, length);
  AzaBuf b = {};
  aza_add(&b, aza_bytes(w->shown, (size_t)from));
  if (f.kind == SOMEBODY) aza_add_format(&b, "@%s ", f.text), draft_mention(d, say("@%s", f.text), f.id);
  else if (f.kind == EVERYBODY) aza_add_text(&b, "@room "), d->room_mention = true;
  else if (f.kind == OWN) aza_add_format(&b, ":%s: ", f.text), draft_emote(d, f.text, f.face);
  else aza_add_text(&b, f.text);
  int at = (int)b.length;
  aza_add_text(&b, w->shown + to);
  w->finds = false;
  draft_set(d, b.at, at, at);
  gives(w, b.at, at, at);
  aza_free(&b);
  az_felt(AZ_TICK);
  az_wake();
}

static void (*changed_before)(const char *, const char *, int, int);
static void changed(const char *id, const char *text, int from, int to) {
  Writing *w = of_id(id);
  if (!w) return changed_before ? changed_before(id, text, from, to) : (void)0;
  bool other = !w->shown || strcmp(w->shown, text);
  if (other) {
    char *copy = strdup(text);
    free(w->shown);
    w->shown = copy, w->other = true;
    talk_typing(w->talk, *text != 0);                         // talk.c knows how often that is said, and when it is over
    if (w->panel.to > 0) w->panel.to = 0;
  }
  draft_set(its(w), w->shown, from, to);
  if (from == to) find(w, w->shown, to);
  else w->finds = false;
  az_wake();
}

static void begins(Writing *w) { az_editor_focus(ID, true); }
static void cancel(Writing *w) {
  Draft *d = its(w);
  if (d->edit) draft_edit(d, NULL);
  else draft_reply(d, NULL);
  az_felt(AZ_TICK);
  az_wake();
}
// What was sent before its photos were read: now they are. What was written since stays for the next one.
static void goes_now(Writing *w, Draft *d) {
  if (!w->goes || d->reading) return;
  char *words = w->goes, *since = strdup(draft_text(d));
  w->goes = NULL;
  draft_set(d, words, (int)strlen(words), (int)strlen(words));
  Talk *t = talk_open(w->room, *w->root ? TALK_THREAD : TALK_ROOM, *w->root ? w->root : NULL);   // its page may be gone by now
  if (t && draft_can_send(d)) draft_send(d, t);
  if (t) talk_close(t);
  if (*since || !*draft_text(d)) draft_set(d, since, (int)strlen(since), (int)strlen(since));
  memset(w->taken, 0, sizeof w->taken);
  free(words), free(since);
}
static void send(Writing *w) {
  Draft *d = its(w);
  if (!draft_can_send(d)) {
    if (d->edit || !d->reading || w->goes) return;
    w->goes = strdup(draft_text(d)), w->finds = false;
    draft_set(d, "", 0, 0);
    talk_typing(w->talk, false);
    if (w->panel.to > 0) w->panel.to = 0;
    az_felt(AZ_TICK);
    return az_wake();
  }
  w->finds = false;
  draft_send(d, w->talk);
  talk_typing(w->talk, false);
  if (w->panel.to > 0) w->panel.to = 0;
  memset(w->taken, 0, sizeof w->taken);
  az_felt(AZ_TICK);
  az_wake();
}

// ---- what goes along. What is still read is the draft's business: `reading` counts it, and what is sent meanwhile waits for it there.

typedef struct { char room[256], root[256], recent[128]; unsigned account; bool send, video; } Comes;
static Comes *comes(const Writing *w) {
  Comes *c = calloc(1, sizeof *c);
  memcpy(c->room, w->room, sizeof c->room);
  memcpy(c->root, w->root, sizeof c->root);
  c->account = account;
  return c;
}
static Draft *home(const Comes *c) { return c->account == account ? draft(c->room, *c->root ? c->root : NULL) : NULL; }
static Writing *shows(const Comes *c) {
  for (Writing *w = all; w < all + SLOTS; w++)
    if (*w->room && !strcmp(w->room, c->room) && !strcmp(w->root, c->root)) return w;
  return NULL;
}
static Taken *taken(Writing *w, const char *id) {
  for (int i = 0; w && *id && i < MOST_PHOTOS; i++)
    if (!strcmp(w->taken[i].id, id)) return w->taken + i;
  return NULL;
}
static void unread(const char *name, bool video) {
  say_problem(video ? "Couldn’t read that video" : name && *name ? say("Couldn’t read %s", name) : "Couldn’t read that photo");
}
static void was_read(void *of, Attachment *a) {
  Comes *c = of;
  Draft *d = home(c);
  Writing *w = d ? shows(c) : NULL;
  Taken *t = taken(w, c->recent);
  if (d) d->reading--;
  if (!d || (*c->recent && !t)) attach_free(a);               // the account is another, or it was touched again meanwhile: it stays here
  else if (!a) unread(NULL, c->video);
  else {
    if (d->edit) draft_edit(d, NULL);                         // it is for a new message, not for the one that is corrected
    if (t) t->comes = false, az_copy_text(t->file, sizeof t->file, a->id);
    draft_attach(d, a);
  }
  if (!a && t) *t = (Taken){};
  if (w) goes_now(w, d);
  free(c);
  az_wake();
}
static bool is_video(const char *name) {
  const char *dot = name ? strrchr(name, '.') : NULL;
  return dot && (!strcasecmp(dot, ".mov") || !strcasecmp(dot, ".mp4") || !strcasecmp(dot, ".m4v"));
}
static void reads(Comes *c, const char *path, const char *name) {   // takes c over
  Draft *d = home(c);
  if (!d) return free(c);
  c->video = is_video(name);
  if (!path) {
    Taken *t = taken(shows(c), c->recent);
    if (t) *t = (Taken){};
    unread(*c->recent ? NULL : name, c->video);
    return free(c);
  }
  d->reading++;
  Writing *w = shows(c);
  if (w && !*c->recent && !w->away) w->holds = true, begins(w);   // back from the camera, all photos or the files: what goes with it is written now
  attach_file(path, name, true, was_read, c);
  az_wake();
}
static void picked_photo(void *of, const char *path, const char *name, bool last) {
  Comes *c = of, *one = malloc(sizeof *one);
  *one = *c;
  if (path || name || !last) reads(one, path, path || is_video(name) ? name : NULL);
  else free(one);                                             // given up: there is none
  if (last) free(c);
}
static void picked_file(void *of, const char *path, const char *name, bool last) {
  Comes *c = of, *one = malloc(sizeof *one);
  *one = *c;
  if (path || name) reads(one, path, name);
  else free(one);
  if (last) free(c);
}
static void picked_shot(void *of, const char *path, const char *name) {
  if (path) reads(of, path, name);
  else free(of);
}
static void picked_recent(void *of, const char *path, const char *name) { reads(of, path, name); }
static void touch_recent(Writing *w, const char *id) {
  Draft *d = its(w);
  Taken *t = taken(w, id);
  az_felt(AZ_TICK);
  if (t) {                                                    // again: it doesn't come along after all
    for (int i = 0; i < d->file_count; i++)
      if (!strcmp(d->files[i]->id, t->file)) {
        draft_detach(d, i);
        break;
      }
    *t = (Taken){};
    return;
  }
  for (t = w->taken; t < w->taken + MOST_PHOTOS && *t->id; t++) {}
  if (t == w->taken + MOST_PHOTOS) return say_problem(say("No more than %d at once", MOST_PHOTOS));
  az_copy_text(t->id, sizeof t->id, id);
  t->comes = true;
  Comes *c = comes(w);
  az_copy_text(c->recent, sizeof c->recent, id);
  host_take_recent(id, picked_recent, c);
}
static bool (*paste_before)(const char *, const char *, const void *, size_t);
static bool pasted(const char *id, const char *kind, const void *bytes, size_t length) {
  Writing *w = of_id(id);
  if (!w) return paste_before && paste_before(id, kind, bytes, length);
  its(w)->reading++;
  attach_bytes(bytes, length, kind, was_read, comes(w));
  az_wake();
  return true;
}
static void got_recent(void *of, const char *const *ids, int count) {
  for (int i = 0; i < recent.count; i++) free(recent.ids[i]);
  recent.count = 0, recent.may_ask = count < 0;
  for (int i = 0; i < count && i < MOST_RECENT; i++) recent.ids[recent.count++] = strdup(ids[i]);
  az_wake();
}

static void may_see(void *of, bool yes) {
  recent.may_ask = false;
  if (yes) host_recent_photos(MOST_RECENT, got_recent, NULL);
  az_wake();
}

// ---- in the keyboard's place

static float ways_high(void) { return maxf(44, sized(15) + 27); }
static float panel_high(float foot, float h) {                // as the keyboard, where there are photos to fill it; else as high as what is on it
  float least = 8 + ways_high() + GAP + (recent.may_ask ? 48 + GAP : 0) + foot;
  return recent.count ? maxf(keys_high > 0 ? keys_high : minf(h * .40f, 336), least + 64) : least;
}
static void panel_open(Writing *w) {
  host_recent_photos(MOST_RECENT, got_recent, NULL);
  w->holds = az_editor_has(ID);
  if (az_keyboard() > 1) w->panel.at = 1, w->panel.speed = 0;   // it stands behind the keyboard, which goes down before it
  w->panel.to = 1, w->yields = 0;
  w->finds = false;
  az_scroll_reset(&w->grid);
  if (w->holds) az_editor_focus(ID, false);
}
static void panel_close(Writing *w) {
  if (w->holds) w->yields = aza_ticks_ms(), begins(w);        // the keyboard comes up over it, and then it goes (write_step)
  else w->panel.to = 0;
}

// ---- the emoji

static void picked(void *of, const Picked *p) {
  Comes *c = of;
  Draft *d = home(c);
  Writing *w = d ? shows(c) : NULL;
  if (!w) return;
  if (p->kind == PICKED_EMOJI) az_editor_insert(ID, p->text);
  else if (p->kind == PICKED_CUSTOM) draft_emote(d, p->text, p->address), az_editor_insert(ID, say(":%s:", p->text));
  else if (p->kind == PICKED_STICKER) draft_send_sticker(d, w->talk, p->address, p->body ? p->body : p->text, p->w, p->h, p->mime, p->bytes);
  else draft_send_gif(d, w->talk, p->address, p->body ? p->body : p->text, p->w, p->h);
}
static void faces(Writing *w) {
  static Comes for_;                                          // one is open at a time
  Comes *c = comes(w);
  for_ = *c;
  free(c);
  az_editor_focus(ID, false);
  open_emoji(w->room, its(w)->edit ? PICK_EMOJI : PICK_ANY, picked, &for_);   // what is corrected can't become a sticker
  picking = az_sheets(), picks_for = picking ? w : NULL;
}

// ---- a voice

static struct { enum { NOT, IN_HAND, LOCKED } how; Writing *of; uint64_t since; float x, y; } mic;
static void made(void *of, Attachment *a) {
  Comes *c = of;
  Draft *d = home(c);
  if (!d) attach_free(a);
  else if (a) {
    draft_attach(d, a);
    Writing *w = shows(c);
    if (c->send && w && w->away < 2) send(w);
  }
  free(c);
  az_wake();
}
static void mic_ends(bool keep, bool goes) {
  if (mic.how == NOT) return;
  Comes *c = keep ? comes(mic.of) : NULL;
  if (c) c->send = goes;
  mic.how = NOT, mic.x = mic.y = 0;
  voice_record_end(keep, keep ? made : NULL, c);
  az_wake();
}
static void to_settings(void) { host_open_settings(); }
static bool mic_refused(void) {
  if (mic.how == NOT || !voice_made().refused) return false;
  mic.how = NOT;
  az_say("Allow Chat to use the microphone", "Settings", to_settings);
  return true;
}
static void mic_begins(Writing *w, bool locked) {
  mic = (typeof(mic)){.how = locked ? LOCKED : IN_HAND, .of = w, .since = aza_ticks_ms()};
  w->finds = false;
  if (w->panel.to > 0) w->panel.to = 0;
  az_felt(AZ_GRAB);
  voice_record();
  az_wake();
}
// Held, it is sent as it is let go of; up, it goes on without the finger; to the left, it is thrown away. A tap goes on by itself too.
static void mic_hand(const AzHand *h) {
  if (h->phase == AZ_TOUCH) {
    Writing *w = of_n(h->on.n);
    if (w) mic_begins(w, false);
    return;
  }
  if (mic.how != IN_HAND) return;
  mic.x = minf(h->x - h->x0, 0), mic.y = minf(h->y - h->y0, 0);
  if (h->phase == AZ_GONE) mic.how = LOCKED, mic.x = mic.y = 0;   // the system took the finger, perhaps to ask whether it may: what was said isn't lost
  else if (mic.x < -THROWS) az_felt(AZ_NO), mic_ends(false, false);
  else if (mic.y < -LOCKS) az_felt(AZ_TICK), mic.how = LOCKED, mic.x = mic.y = 0;
  else if (h->phase == AZ_UP) {
    if (aza_ticks_ms() - mic.since < HELD) mic.how = LOCKED, mic.x = mic.y = 0;
    else mic_ends(true, true);
  }
  az_wake();
}

// ---- a keyboard with keys

static void correct_last(Writing *w) {
  int n = 0;
  const Item *const *items = talk_items(w->talk, &n);
  while (n--)
    if (items[n]->kind == ITEM_MESSAGE && items[n]->m.mine && items[n]->m.editable) return draft_edit(its(w), items[n]), az_wake();
}
static bool (*key_before)(const char *, int, bool, bool);
static bool key(const char *id, int k, bool shift, bool command) {
  Writing *w = of_id(id);
  if (!w) return key_before && key_before(id, k, shift, command);
  Draft *d = its(w);
  bool enter = k == '\r' || k == '\n';
  if (w->finds && w->found_count && !command) {
    if (k == 'd' || k == 'u') return w->chosen = (w->chosen + (k == 'd' ? 1 : w->found_count - 1)) % w->found_count, az_wake(), true;
    if ((enter && !shift) || k == 9) return complete(w, w->chosen), true;
    if (k == 27) return w->finds = false, w->dismissed = true, az_wake(), true;
  }
  if (enter && !shift) return send(w), true;                  // also with ⌘; with ⇧ it is a new line
  if (k == 27 && mic.how != NOT) return mic_ends(false, false), true;
  if (k == 27 && (d->reply || d->edit)) return cancel(w), true;
  if (k == 27 && w->panel.to > 0) return panel_close(w), true;
  if (k == 'u' && !*draft_text(d) && !d->edit) return correct_last(w), d->edit != NULL;
  return false;
}

// ---- drawn

static float faded(float in) { return ease(in, .3f, 1); }
static void field_text(float x, float base, const char *s, float size, float weight, Color c, float max) { az_text(x, base, s, (TextStyle){.size = sized(size), .weight = weight, .color = c, .max = maxf(max, 1)}); }

// A long name keeps its beginning and its end: what kind of file it is stands there.
static void in_the_middle(char *out, size_t room, const char *name, TextStyle t, float max) {
  az_copy_text(out, room, name);
  int n = (int)strlen(out), tail = n < 9 ? n / 2 : 8;
  while (tail < n && (out[n - tail] & 0xc0) == 0x80) tail++;
  char whole[256];
  az_copy_text(whole, sizeof whole, out);
  if (az_text_width(whole, t) <= max) return;
  const char *end = whole + n - tail;
  int head = az_text_line(whole, maxf(max - az_text_width("…", t) - az_text_width(end, t), 1), t);
  if (head > n - tail) head = n - tail;
  snprintf(out, room, "%.*s…%s", head, whole, end);
}

static float tile_wide(const Tile *t) {
  if (*t->preview) return TILE_SIDE;
  if (t->kind == ATTACH_VOICE) return 176;
  float name = az_text_width(t->name, (TextStyle){.size = sized(13), .weight = 500});
  return clampf(12 + 20 + 8 + maxf(name, sized(64)) + 32, 120, 220);
}
static void chip(float x, float foot, const char *text, float alpha) {
  TextStyle t = {.size = sized(10.5f), .weight = 600, .color = fade(theme.fg, alpha)};
  float high = sized(16);
  az_fill((Rect){x, foot - high, az_text_width(text, t) + 12, high}, high / 2, fade(theme.main, .78f * alpha));
  az_text(x + 6, foot - high / 2 + sized(3.7f), text, t);
}
static void draw_tile(Writing *w, const Tile *t, int i, float x, float y, float alpha) {
  float wide = tile_wide(t), in = clampf(t->in.at, 0, 1), k = az_still ? 1 : mixf(.8f, 1, t->in.at) * (1 - .04f * az_sprung(TILE, N(w, i))), a = in * alpha;
  if (a < .01f) return;
  Rect r = {x + wide * (1 - k) / 2, y + TILE_SIDE * (1 - k) / 2, wide * k, TILE_SIDE * k};
  if (*t->preview) {
    az_photo(t->preview, r, &(AzPhoto){.round = AZ_ROUND(14), .alpha = a, .ground = theme.sunken});
    az_stroke(r, 14, .5f, fade(theme.line, a));
    if (t->kind == ATTACH_VIDEO) kit_play(x + TILE_SIDE / 2, y + TILE_SIDE / 2, 30, a);
    chip(r.x + 4, r.y + r.h - 4, size_of(t->bytes), a);
    if (t->original) chip(r.x + 4, r.y + r.h - 6 - sized(16), "Original", a);
  } else {
    az_fill(r, 14, fade(theme.sunken, a));
    TextStyle name = {.size = sized(13), .weight = 500, .color = fade(theme.fg, a)}, small = {.size = sized(12), .weight = 400, .color = fade(theme.subtle, a), .flags = TEXT_DIGITS};
    float m = y + TILE_SIDE / 2, tx = r.x + 12 + 20 + 8;
    if (t->kind == ATTACH_VOICE) {
      VoiceNow v = voice_now();
      bool ours = v.source && !strcmp(v.source, say("attach:%s", t->id));
      az_play_or_pause(ours && v.playing, r.x + 24, m, 18, fade(theme.accent, a));
      double at = ours && v.length > 0 ? v.at / v.length : 0;
      float room = r.x + r.w - 40 - tx, step = room / COUNTED(t->wave);
      for (int b = 0; b < COUNTED(t->wave); b++) {
        float high = 3 + t->wave[b] / 255.f * 20;
        az_fill((Rect){tx + b * step, m - 5 - high / 2, step * .6f, high}, 1, fade(b < at * COUNTED(t->wave) ? theme.accent : theme.muted, a));
      }
      az_text(tx, m + sized(20), lasts_of(ours && v.playing ? (int64_t)(v.at * 1000) : t->lasts), small);
      if (ours && v.playing) az_wake_in(1 / 32.f);
    } else {
      char fits[256];
      name.max = r.w - 40 - 32;
      in_the_middle(fits, sizeof fits, t->name, name, name.max);
      az_icon(file_icon(t->name), r.x + 22, m, 17, fade(theme.muted, a));
      az_text(tx, m - sized(2.5f), fits, name);
      az_text(tx, m + sized(13.5f), size_of(t->bytes), small);
    }
  }
  Rect cross = {x + wide - 5 - 22, y + 5, 22, 22};
  if (t->gone || in < .5f) return;
  az_hot((Rect){x, y, wide, TILE_SIDE}, TILE, N(w, i), t->kind == ATTACH_IMAGE ? "Photo. Shows what it is and how it’s sent" : t->kind == ATTACH_VIDEO ? "Video. Shows what it is and how it’s sent" : t->kind == ATTACH_VOICE ? "Voice message" : t->name);
  float small = 1.5f * az_sprung(UNTILE, N(w, i));
  az_fill((Rect){cross.x + small, cross.y + small, 22 - 2 * small, 22 - 2 * small}, 11, fade(theme.fg, a));
  az_icon(AZ_X, cross.x + 11, cross.y + 11, 9.5f, fade(theme.main, a));
  // What can be touched of it reaches out past the tile's corner, not over its middle: a touch meant to open it took it away.
  az_hot((Rect){x + wide - 44 + 12, y - 8, 44, 44}, UNTILE, N(w, i), say("Remove %s", t->name));
}

// The tiles are the draft's files, and those that go while they do.
static void sync_tiles(Writing *w, const Draft *d) {
  int n = d->file_count, came = w->reading - d->reading;
  for (int i = 0; i < w->tile_count; i++) {
    bool there = false;
    for (int k = 0; k < n && !there; k++) there = !strcmp(d->files[k]->id, w->tiles[i].id);
    w->tiles[i].gone = !there, w->tiles[i].in.to = there;
  }
  for (int k = 0; k < n; k++) {
    const Attachment *a = d->files[k];
    Tile *t = NULL;
    for (int i = 0; i < w->tile_count && !t; i++)
      if (!strcmp(w->tiles[i].id, a->id)) t = w->tiles + i;
    if (!t) {
      w->tiles = aza_grow(w->tiles, (size_t)(w->tile_count + 1) * sizeof *w->tiles);
      t = w->tiles + w->tile_count++;
      *t = (Tile){.kind = a->kind, .in = {.at = w->fresh || came-- > 0 ? 1 : 0, .to = 1}};   // where one was being read it has its room already
      az_copy_text(t->id, sizeof t->id, a->id);
      az_copy_text(t->name, sizeof t->name, a->name ? a->name : "");
      az_copy_text(t->preview, sizeof t->preview, a->preview && (a->kind == ATTACH_IMAGE || a->kind == ATTACH_VIDEO) ? a->preview : "");
      for (int b = 0; b < COUNTED(t->wave) && a->wave_count; b++) {
        int from = b * a->wave_count / COUNTED(t->wave), to = (b + 1) * a->wave_count / COUNTED(t->wave), most = 0;
        for (int s = from; s < to || s == from; s++) most = a->wave[s] > most ? a->wave[s] : most;
        t->wave[b] = (uint8_t)most;
      }
    }
    t->original = a->original && a->small_name;
    t->bytes = a->small_name && !a->original && a->small_bytes ? a->small_bytes : a->bytes;   // as much as will be sent, where that is known
    t->lasts = a->lasts;
  }
  w->reading = d->reading;
}
static int file_of(const Draft *d, const char *id) {
  for (int i = 0; i < d->file_count; i++)
    if (!strcmp(d->files[i]->id, id)) return i;
  return -1;
}
static void draw_tray(Writing *w, float x, float y, float wide, float alpha) {
  Rect view = {x, y, wide, TRAY};
  float at = x + 8 - w->files.at, all_of_it = 8;
  az_scroll_area(&w->files, view, 0);                         // said before what is on it, and again once it is known how much that is
  for (int i = 0; i < w->tile_count; i++) {
    float has = (tile_wide(w->tiles + i) + GAP) * (az_still ? 1 : clampf(w->tiles[i].in.at, 0, 1));
    if (at + has > x && at < x + wide) draw_tile(w, w->tiles + i, i, at, y + 8, alpha);
    at += has, all_of_it += has;
  }
  for (int i = 0; i < w->reading; i++) {                      // its room is there before it is
    az_fill((Rect){at, y + 8, TILE_SIDE, TILE_SIDE}, 14, fade(theme.sunken, alpha));
    az_icon(AZ_IMAGE, at + TILE_SIDE / 2, y + 8 + TILE_SIDE / 2, 20, fade(theme.subtle, .5f * alpha));
    at += TILE_SIDE + GAP, all_of_it += TILE_SIDE + GAP;
  }
  w->files.across = true;
  w->files.end = maxf(all_of_it - wide, 0);
}

static void draw_plus(float x, float y, float size, float turn, Color c) {   // one sign: turned by an eighth it closes what it opened
  az_bar((Rect){x - size / 2, y - 1.1f, size, 2.2f}, turn, c);
  az_bar((Rect){x - 1.1f, y - size / 2, 2.2f, size}, turn, c);
}
static float quote_high(void) { return maxf(46, sized(26) * 1.25f + 14); }
static void draw_quote(Writing *w, float x, float y, float wide, float alpha) {
  const Message *m = &w->target->m;
  float high = quote_high(), mid = y + high / 2 + 1, left = x + WORDS, right = x + wide - 44;
  az_fill((Rect){x + ICONS - 1.5f, mid - 15, 3, 30}, 1.5f, fade(theme.accent, alpha));
  bool still = !w->corrects && (m->said == SAID_IMAGE || m->said == SAID_VIDEO || m->said == SAID_STICKER) && (m->thumb.source || (m->media.source && m->said != SAID_VIDEO));
  if (still) {
    const char *source = m->thumb.source ? m->thumb.source : m->media.source;
    right -= 34 + GAP;
    az_photo(say("media:%s", source), (Rect){right + GAP, mid - 17, 34, 34}, &(AzPhoto){.round = AZ_ROUND(7), .alpha = alpha, .small = say("still:%s", source), .ground = theme.sunken, .blur = m->media.blur, .still = true});
  }
  char words[512];
  const char *title = w->corrects ? "Editing" : m->mine ? "Replying to yourself" : say("Replying to %s", m->name ? m->name : short_name(m->who));
  field_text(left, mid - sized(3), title, 13, 600, fade(theme.accent, alpha), right - left);
  field_text(left, mid + sized(13), message_words(m, words, sizeof words), 13, 400, fade(theme.subtle, alpha), right - left);
  if (alpha > .5f && m->event) az_hot((Rect){left, y, right - left, high}, QUOTED, N(w, 0), title);
  float cx = x + wide - 22, small = 1.5f * az_sprung(UNQUOTE, N(w, 0));
  az_fill((Rect){cx - 14 + small, mid - 14 + small, 28 - 2 * small, 28 - 2 * small}, 14, fade(theme.sunken, alpha));
  az_icon(AZ_X, cx, mid, 11, fade(theme.subtle, alpha));
  if (alpha > .5f) az_hot((Rect){cx - 22, mid - 22, 44, 44}, UNQUOTE, N(w, 0), w->corrects ? "Stop editing" : "Cancel reply");
  az_fill((Rect){left, y + high - .5f, x + wide - left, .5f}, 0, fade(theme.line, alpha));
}

static float name_high(void) { return maxf(44, sized(16) * 1.25f + 16); }
static float found_wants(const Writing *w, float room) {
  if (!w->finds || !w->found_count) return 0;
  if (w->signs_only) return room >= 52 ? 52 : 0;
  int fit = (int)((room - GAP) / name_high());
  int n = w->found_count < ROWS ? w->found_count : ROWS;
  return fit < 1 ? 0 : GAP + (fit < n ? fit : n) * name_high();
}
static void draw_found(Writing *w, float x, float y, float wide, float high, float alpha) {
  if (w->signs_only) {
    float at = x + 6 - w->signs.at, end = w->found_count * 48.f + 12 - wide;
    w->signs.across = true;
    az_scroll_area(&w->signs, (Rect){x, y, wide, high}, end);
    for (int i = 0; i < w->found_count; i++, at += 48) {
      const Found_ *f = w->found + i;
      float lit = maxf(i == w->chosen && az_editor_has(ID) && !az_keyboard() ? 1 : 0, az_press(SIGN, N(w, i))), k = 1 - .10f * az_sprung(SIGN, N(w, i));
      if (lit > .004f) az_fill((Rect){at + 2, y + 4, 44, 44}, 14, fade(theme.active, lit * alpha));
      if (f->kind == OWN) az_photo(say("emote:%s", f->face), (Rect){at + 24 - 15 * k, y + 26 - 15 * k, 30 * k, 30 * k}, &(AzPhoto){.fit = AZ_FITS, .alpha = alpha});
      else kit_emoji(f->text, at + 24, y + 26, 30 * k, alpha);
      if (alpha > .5f) az_hot((Rect){at, y, 48, 52}, SIGN, N(w, i), f->text);
    }
  } else {
    float row = name_high(), whole = GAP + w->found_count * row;
    az_scroll_area(&w->names, (Rect){x, y, wide, high}, whole - high);
    for (int i = 0; i < w->found_count; i++) {
      const Found_ *f = w->found + i;
      float at = y + 6 + i * row - w->names.at, m = at + row / 2, left = x + WORDS;
      if (at + row < y || at > y + high) continue;
      float lit = maxf(i == w->chosen && !az_keyboard() ? 1 : 0, az_press(NAMED, N(w, i)));
      if (lit > .004f) az_fill((Rect){x + 6, at + 1, wide - 12, row - 2}, 14, fade(theme.active, lit * alpha));
      if (f->kind == EVERYBODY) {
        az_fill((Rect){x + ICONS - 13, m - 13, 26, 26}, 13, fade(theme.warning, .16f * alpha));
        az_icon(AZ_USERS, x + ICONS, m, 13, fade(theme.warning, alpha));
      } else avatar((Rect){x + ICONS - 13, m - 13, 26, 26}, *f->face ? f->face : NULL, f->text, f->id, alpha);
      TextStyle name = {.size = sized(16), .weight = 500, .color = fade(theme.fg, alpha), .max = wide - WORDS - 16};
      float has = minf(az_text(left, m + sized(5.6f), f->text, name), name.max), rest = wide - WORDS - 16 - has - GAP;
      if (rest > 48) field_text(left + has + GAP, m + sized(5.2f), f->kind == EVERYBODY ? "everyone here" : f->id, 13, 400, fade(theme.subtle, alpha), rest);
      if (alpha > .5f) az_hot((Rect){x, at, wide, row}, NAMED, N(w, i), f->text);
    }
  }
}

// Custom emoji whose names are written out stand as pictures. Each is `:name:`, as it is sent.
static int pictures_in(Writing *w, const Draft *d, const char *s, AzEditPicture **out) {
  static AzEditPicture *at;
  static AzaArena keys;
  static int room_;
  int n = 0;
  aza_arena_free(&keys);
  for (const char *c = strchr(s, ':'); c; ) {
    const char *end = c + 1;
    while (*end && *end != ':' && !blank(*end)) end++;
    if (*end != ':' || end == c + 1) {
      c = strchr(*end == ':' ? end : c + 1, ':');
      continue;
    }
    const char *url = NULL;
    int length = (int)(end - c - 1);
    for (int i = 0; i < d->emote_count && !url; i++)
      if ((int)strlen(d->emotes[i][0]) == length && !strncmp(d->emotes[i][0], c + 1, (size_t)length)) url = d->emotes[i][1];
    if (!url) url = emote_named(w->room, c + 1, length);
    if (!url || in_code(s, (int)(c - s))) {
      c = end;                                                // its end may be the next one's beginning
      continue;
    }
    if (n == room_) at = aza_grow(at, (size_t)(room_ = room_ ? room_ * 2 : 16) * sizeof *at);
    at[n++] = (AzEditPicture){(int)(c - s), (int)(end + 1 - s), aza_put_format(&keys, "emote:%s", url).at};
    c = strchr(end + 1, ':');
  }
  *out = at;
  return n;
}
// The field's words, drawn by us while another page has the system's field.
static float draw_still(Writing *w, Rect r, const char *text, const AzEditPicture *p, int n, float alpha) {
  if (!*text) return field_text(r.x, r.y + sized(17), w->hint, 17, 400, fade(theme.subtle, alpha), r.w), sized(20);
  uint64_t is = aza_hash(aza_str(text)) ^ (uint64_t)n << 56 ^ (uint64_t)(text_scale * 1024);
  if (!w->still || w->still_of != is || w->still_wide != r.w) {
    AzaArena a = {};
    AzRun *runs = AZA_PUTS(&a, AzRun, (size_t)n * 2 + 1);
    int count = 0, at = 0, length = (int)strlen(text);
    for (int i = 0; i <= n; i++) {
      int to = i < n ? p[i].from : length;
      if (to > at) runs[count++] = (AzRun){.text = aza_put_text(&a, aza_bytes(text + at, (size_t)(to - at)))};
      if (i < n) runs[count++] = (AzRun){.text = "", .picture = p[i].picture}, at = p[i].to;
    }
    az_rich_drop(w->still);
    w->still = az_rich(runs, count, (AzSet){.size = sized(17), .weight = 400, .width = r.w});
    w->still_of = is, w->still_wide = r.w;
    aza_arena_free(&a);
  }
  float high = az_rich_size(w->still).y;
  az_clip(r);
  az_rich_draw(w->still, r.x, r.y - maxf(high - r.h, 0), &(AzInk){.ink = theme.fg, .link = theme.fg}, alpha);
  az_unclip();
  return high;
}

static void draw_voice(Writing *w, float x, float y, float wide, float high, float alpha) {
  VoiceMade v = voice_made();
  bool held = mic.how == IN_HAND;
  float m = y + high / 2, tx = x + WORDS + 20, away = held ? clampf(-mic.x / THROWS, 0, 1) : 0;
  if (!held && alpha > .5f) {
    az_icon(AZ_TRASH, x + ICONS, m, 17, fade(theme.muted, alpha));
    az_hot((Rect){x, m - 22, 44, 44}, DROP, N(w, 0), "Throw the recording away");
  } else az_icon(AZ_TRASH, x + ICONS, m, 17 * (1 + .25f * away), fade(mix(theme.muted, away, theme.danger), alpha));
  az_fill((Rect){x + WORDS, m - 4 - 2 * v.loud, 8 + 4 * v.loud, 8 + 4 * v.loud}, 6, fade(theme.danger, alpha));   // it breathes with what it hears
  TextStyle t = {.size = sized(15), .weight = 500, .color = fade(theme.fg, alpha), .flags = TEXT_DIGITS};
  az_text(tx, m + sized(5.4f), lasts_of((int64_t)(v.lasts * 1000)), t);
  float from = tx + az_text_width("00:00", t) + 4, to = x + wide - (held ? 48 : 92);
  if (held) {
    TextStyle s = {.size = sized(14), .weight = 400, .color = fade(theme.subtle, alpha * (1 - away))};
    const char *how = "Slide to cancel";
    float need = az_text_width(how, s) + 18;
    if (need < to - from) {
      float at = to - need + mic.x * .5f;
      az_icon(AZ_LEFT, at + 4, m, 11, s.color);
      az_text(at + 14, m + sized(5), how, s);
      to = at - GAP;
    }
  }
  for (int i = 0; to - 3 - i * 5 > from; i++) {               // what was said last is on the right
    int k = v.wave_count - 1 - i;
    float loud = k >= 0 ? v.wave[k] / 255.f : 0, tall = 3 + loud * 22;
    az_fill((Rect){to - 3 - i * 5, m - tall / 2, 3, tall}, 1.5f, fade(k >= 0 ? theme.accent : theme.line_strong, alpha * (1 - away)));
  }
  if (!held) {
    float cx = x + wide - 66;
    az_icon(AZ_STOP, cx, m, 14, fade(theme.muted, alpha));
    if (alpha > .5f) az_hot((Rect){cx - 22, m - 22, 44, 44}, STOP, N(w, 0), "Stop, and listen to it first");
  }
  if (v.on) az_wake_in(1 / 32.f);
}
// Over the microphone while it is held: where to go for it to go on by itself.
static void draw_lock(float cx, float foot, float alpha) {
  float up = clampf(-mic.y / LOCKS, 0, 1), high = 64 - 20 * up;
  Rect r = {cx - 18, foot - 16 - high - 12 * up, 36, high};
  bar_glass(r, 18, alpha);
  az_icon(up > .8f ? AZ_LOCK : AZ_LOCK_OPEN, cx, r.y + 18, 14, fade(mix(theme.muted, up, theme.accent), alpha));
  if (up < .7f) az_icon(AZ_RISE, cx, r.y + high - 14, 10, fade(theme.subtle, alpha * (1 - up / .7f)));
}

static void draw_panel(Writing *w, float wide, float y, float high, float foot, float alpha) {
  az_scroll_area(&w->grid, (Rect){0, y, wide, high}, 0);
  float x = MARGIN, has = wide - 2 * MARGIN, each = (has - 2 * GAP) / 3, at = y + 8 - w->grid.at, tall = ways_high();
  az_clip((Rect){0, y, wide, high});
  static const struct { AzIcon icon; const char *name; int what; } ways[3] = {{AZ_CAMERA, "Camera", CAMERA}, {AZ_IMAGES, "Photos", PHOTOS}, {AZ_FOLDER, "Files", FILES}};
  int first = az_window() ? 1 : 0;                            // a window has no camera to hold up
  each = (has - (2 - first) * GAP) / (3 - first);
  for (int i = first; i < 3; i++) {
    float in = az_sprung(ways[i].what, N(w, 0)), by = 2 * in;
    Rect r = {x + (i - first) * (each + GAP), at, each, tall};
    az_fill((Rect){r.x + by, r.y + by, r.w - 2 * by, r.h - 2 * by}, r.h / 2 - by, fade(mix(theme.sunken, az_press(ways[i].what, N(w, 0)), theme.active), alpha));
    TextStyle t = {.size = sized(15), .weight = 500, .color = fade(theme.fg, alpha), .max = each - 48};
    float words = minf(az_text_width(ways[i].name, t), t.max), from = r.x + (r.w - words - 26) / 2;   // the sign and the word, together in the middle
    az_icon(ways[i].icon, from + 9, r.y + tall / 2, 18, fade(theme.fg, alpha));
    az_text(from + 26, r.y + tall / 2 + t.size * .355f, ways[i].name, t);
    az_hot(r, ways[i].what, N(w, 0), ways[i].name);
  }
  at += tall + GAP;
  if (recent.may_ask) {
    Rect r = {x, at, has, 48};
    az_fill(r, 24, fade(mix(theme.sunken, az_press(MAY, N(w, 0)), theme.active), alpha));
    az_text(r.x + r.w / 2, at + 24 + sized(15) * .355f, "Show my last photos here", (TextStyle){.size = sized(15), .weight = 500, .color = fade(theme.fg, alpha), .flags = TEXT_CENTER, .max = has - 32});
    az_hot(r, MAY, N(w, 0), "Show my last photos here");
    at += 48 + GAP;
  }
  float side = (has - 8) / 3;
  const Draft *d = w->of;
  for (int i = 0; i < recent.count; i++) {
    Rect r = {x + i % 3 * (side + 4), at + i / 3 * (side + 4), side, side};
    if (r.y + side < y || r.y > y + high) continue;
    Taken *t = taken(w, recent.ids[i]);
    int nth = t ? file_of(d, t->file) : -1;
    if (t && !t->comes && nth < 0) *t = (Taken){}, t = NULL;  // it was taken off the message there
    float in = az_raised(RECENT, N(w, i), t != NULL), by = 2 * az_sprung(RECENT, N(w, i)) + 5 * in;
    Rect p = {r.x + by, r.y + by, side - 2 * by, side - 2 * by};
    az_photo(say("recent:%s", recent.ids[i]), p, &(AzPhoto){.round = AZ_ROUND(12), .alpha = alpha, .ground = theme.sunken, .still = true});
    if (in > .01f) {
      az_stroke((Rect){p.x - 3, p.y - 3, p.w + 6, p.h + 6}, 14, 2, fade(theme.accent, in * alpha));
      az_fill((Rect){p.x + p.w - 28, p.y + 6, 22, 22}, 11, fade(theme.accent, in * alpha));
      if (nth >= 0) az_text(p.x + p.w - 17, p.y + 21.5f, say("%d", nth + 1), (TextStyle){.size = 13, .weight = 650, .color = fade(theme.accent_fg, in * alpha), .flags = TEXT_CENTER | TEXT_DIGITS});
    }
    az_hot(r, RECENT, N(w, i), t ? "Photo, goes along" : "Photo");
  }
  az_unclip();
  float end = 8 + tall + GAP + (recent.may_ask ? 48 + GAP : 0) + (recent.count + 2) / 3 * (side + 4) + foot;
  w->grid.end = maxf(end - high, 0);
}

float write_draw(Talk *t, Draft *d, float w_, float h, Rect safe, float alpha) {
  const Chat *r = room(talk_room(t));
  float safe_foot = maxf(h - safe.y - safe.h, 0);
  if (r && r->invite) return safe_foot;                       // nothing can be said in a chat one is only asked into
  Writing *w = writing(d, t);
  if (frame_at != az_time()) frame_at = az_time(), top_was = top;
  top = w;
  w->seen = az_time(), w->away = 0, w->due = true;
  bool ours = !top_was || top_was == w;                       // the system's field
  if (!ours) az_more();
  if (w->fresh) emotes_want(w->room);
  if (!recent.asked) recent.asked = true, host_recent_photos(MOST_RECENT, got_recent, NULL);
  if (*w->root) strcpy(w->hint, "Reply in thread");
  else strcpy(w->hint, "Message");

  // Something is answered or corrected from now on.
  const Item *target = d->edit ? d->edit : d->reply;
  if (target && (!w->target || strcmp(target->id, w->target->id) || w->corrects != (d->edit != NULL) || !w->over.to)) {
    if (!w->fresh) begins(w);
    if (!w->fresh && !d->edit) az_felt(AZ_TICK);
  }
  if (target && target != w->target) aza_snap_drop(w->target), w->target = aza_snap_hold(target);
  if (target) w->corrects = d->edit != NULL;
  const char *text = draft_text(d);
  if (!w->shown || strcmp(w->shown, text) || (ours && has_field != w)) {
    if (ours && has_field && has_field != w) az_editor_focus(ID, false);   // it was written in on another page: here it isn't yet
    if (ours) has_field = w;
    int length = (int)strlen(text), from = d->edit ? length : (int)clampf(d->from, 0, length), to = d->edit ? length : (int)clampf(d->to, from, length);
    gives(w, text, from, to);
    w->finds = false;
  }
  sync_tiles(w, d);
  mic_refused();
  if (mic.of != w && mic.how == NOT) mic.of = NULL;
  bool records = mic.how != NOT && mic.of == w, can = draft_can_send(d) || (d->reading && !d->edit);

  // How high all of it wants to be.
  float keys = az_keyboard(), high_panel = panel_high(safe_foot, h);
  if (keys > 128 && !az_keyboard_moves()) keys_high = keys;
  float foot = maxf(maxf(keys, safe_foot), high_panel * maxf(w->panel.at, 0));
  Stands stands = kit_stands(foot, safe_foot);
  float x = stands.side + BAR + GAP, wide = w_ - stands.side - x, line = maxf(44, sized(17) * 1.1934f + 22), bottom = h - foot - stands.over;
  AzEditPicture *pictures = NULL;
  int count = pictures_in(w, d, text, &pictures);
  AzEditor e = {.id = ID, .hint = talk_flies() ? "" : w->hint, .size = sized(17), .weight = 400, .ink = theme.fg, .faint = theme.subtle, .accent = theme.accent, .most = 8, .pictures = pictures, .picture_count = count};
  float width = wide - INSIDE - 88, least = sized(17) * 1.1934f;
  if ((w->fresh || w->other) && ours) {                       // laid out once unseen: a field that is too low for its words by a frame would scroll them
    int unseen = az_card_begin();
    w->field.to = maxf(line, ceilf(az_editor((Rect){x + INSIDE, 0, width, least}, &e, 0)) + 22);
    az_card_end(unseen, (Rect){-2, -2, 0, 0}, 0, 1, (Vec2){});
    if (w->fresh) w->field.at = w->field.to;
    w->other = false;
  } else if (w->fresh) w->field.at = w->field.to = maxf(line, minf(draw_still(w, (Rect){0, -4096, width, least}, text, pictures, count, 0), least * 8 + 2) + 22);
  w->over.to = target != NULL;
  w->tray.to = !d->edit && (d->file_count || d->reading);
  w->can.to = can || records || d->edit, w->check.to = d->edit != NULL, w->voice.to = records;
  if (w->fresh) w->over.at = w->over.to, w->tray.at = w->tray.to, w->can.at = w->can.to, w->check.at = w->check.to;
  float quote = quote_high() * clampf(w->over.at, 0, 1.2f), tray = TRAY * clampf(w->tray.at, 0, 1.2f), field = maxf(w->field.at, line);
  w->found_high.to = found_wants(w, bottom - quote - tray - field - safe.y - BAR - 2 * GAP);
  float found = maxf(w->found_high.at, 0), high = found + quote + tray + field, y = bottom - high;
  Rect card = {x, y, wide, high};
  bar_tall = high;

  Color ground = theme.main;
  kit_melt((Rect){0, y - TAIL, w_, h - y + TAIL}, foot * .7f, ground, true);
  if (w->panel.at > .004f) draw_panel(w, w_, h - foot, foot, safe_foot, alpha * clampf(w->panel.at * 2, 0, 1));
  az_behind((Rect){0, y - 8, w_, high + 16});
  bar_glass(card, high <= line + 1 ? high / 2 : -line / 2, alpha);
  float quiet_ = 1 - clampf(w->voice.at, 0, 1);
  Rect plus = {stands.side, bottom - line / 2 - BAR / 2.f, BAR, BAR};
  if (quiet_ > .01f) bar_piece(plus, PLUS, N(w, 0), alpha * quiet_);
  az_hot(card, FIELD, N(w, 0), w->hint);                      // anywhere on it that is nothing else is the field
  az_clip(card);
  if (found > 1) {
    az_clip((Rect){x, y, wide, found});
    draw_found(w, x, y, wide, found, alpha * (w->finds ? 1 : faded(found / 52)));
    az_unclip();
  }
  float at = y + found;
  if (quote > 1 && w->target) draw_quote(w, x, at + quote - quote_high(), wide, alpha * faded(w->over.at));
  at += quote;
  if (tray > 1) draw_tray(w, x, at + tray - TRAY, wide, alpha * faded(w->tray.at) * (w->goes ? .5f : 1));
  at += tray;

  // The words. The field has its new height at once and the card comes after it, so that the caret is never scrolled out of its sight.
  float quiet = 1 - clampf(w->voice.at, 0, 1), left = x + INSIDE, mid = bottom - line / 2;
  float has = maxf(w->field.to - 22, least);
  w->words = (Rect){left, at + (line - least) / 2, width, has};
  float wants;
  if (ours) {
    az_clip((Rect){x, w->words.y, wide, has + 8});            // what is scrolled out of it ends where its first line begins
    wants = az_editor(w->words, &e, alpha * quiet);
    az_unclip();
  }
  else wants = minf(draw_still(w, w->words, text, pictures, count, alpha * quiet), least * 8 + 2);
  w->field.to = maxf(line, ceilf(wants) + 22);
  if (w->fresh) w->fresh = false;
  if (quiet < .99f) draw_voice(w, x, bottom - line, wide, line, alpha * (1 - quiet));

  if (quiet > .5f) {
    float open = clampf(w->panel.to ? w->panel.at : 0, 0, 1), k = 1 - .14f * az_sprung(PLUS, N(w, 0));
    az_unclip();
    draw_plus(plus.x + BAR / 2.f, mid, 18 * k, PI / 4 * maxf(w->panel.to ? w->panel.at : open, 0), fade(theme.fg, alpha));
    az_hot((Rect){plus.x, bottom - line, BAR, line}, PLUS, N(w, 0), w->panel.to > 0 ? "Close" : "Attach");
    az_clip(card);
    az_icon(AZ_SMILE, x + wide - 66, mid, 18.5f * (1 - .14f * az_sprung(FACES, N(w, 0))), fade(theme.muted, alpha * quiet));
    az_hot((Rect){x + wide - 88, bottom - line, 44, line}, FACES, N(w, 0), "Emoji");
  }
  // Where what is written goes from: the microphone while there is nothing to send, an arrow, or a check while it corrects something.
  float sends = clampf(w->can.at, 0, 1), cx = x + wide - 22, in = az_sprung(SEND, N(w, 0));
  bool held = records && mic.how == IN_HAND, dead = d->edit && !can;
  if (sends < .99f) az_icon(AZ_MIC, cx, mid, 18 * (1 - .4f * sends) * (1 - .14f * in), fade(theme.muted, alpha * (1 - sends)));
  if (sends > .01f) {
    float side = 36 * mixf(.5f, 1, w->can.at) * (held ? 1.35f + .2f * voice_made().loud : 1) - 2 * in, check = clampf(w->check.at, 0, 1), a = sends * alpha * (dead ? .35f : 1);
    float by = held ? mic.x : 0;
    if (held) az_unclip();
    az_fill((Rect){cx + by - side / 2, mid - side / 2, side, side}, side / 2, fade(theme.accent, a));
    if (held) az_icon(AZ_MIC, cx + by, mid, 20, fade(theme.accent_fg, a));
    else if (w->goes) az_icon(AZ_HOURGLASS, cx, mid, 15.5f, fade(theme.accent_fg, a));
    else {
      az_icon(AZ_ARROW_UP, cx, mid, 15.5f * (1 - .5f * check), fade(theme.accent_fg, a * (1 - check)));
      az_icon(AZ_CHECK, cx, mid, 15.5f * (.5f + .5f * check), fade(theme.accent_fg, a * check));
    }
    if (held) az_clip(card);
  }
  if (!dead) az_hot((Rect){cx - 22, bottom - line, 44, line}, SEND, N(w, 0), d->edit ? "Save" : can || records ? "Send" : "Record a voice message");
  az_unclip();
  if (held) draw_lock(cx, mid - 24, alpha);
  return high + stands.over + ABOVE + foot;
}

void write_focus(bool on) {
  Writing *w = top ? top : top_was;
  if (!w) return;
  if (!on) w->panel.to = 0;
  az_editor_focus(ID, on);
}
bool write_enter(void) {                                     // a photo that was dropped or picked waits for no more than that
  if (!top || (!draft_can_send(its(top)) && !its(top)->reading)) return false;
  return send(top), true;
}
bool write_words_at(Rect *r) {
  const Writing *w = top ? top : top_was;
  if (!w || w->away > 1) return false;
  *r = w->words;
  return true;
}

// ---- moved

static bool step_one(Writing *w, float dt) {
  bool moving = false;
  Spring *quick[] = {&w->over, &w->tray, &w->found_high, &w->field, &w->can, &w->check, &w->voice};
  for (int i = 0; i < COUNTED(quick); i++) moving |= az_moves(quick[i], dt, AZ_FEEL_QUICK);
  int n = 0;
  for (int i = 0; i < w->tile_count; i++) {
    moving |= az_moves(&w->tiles[i].in, dt, AZ_FEEL_ROW);
    if (!w->tiles[i].gone || w->tiles[i].in.at > .01f) w->tiles[n++] = w->tiles[i];
  }
  w->tile_count = n;
  if (!w->over.to && w->over.at < .002f && w->target) aza_snap_drop(w->target), w->target = NULL;
  if (w->yields && az_keyboard() <= 1) {                      // none comes where there is one with keys
    uint64_t ago = aza_ticks_ms() - w->yields;
    if (ago >= 512) w->yields = 0, w->panel.to = 0;
    else az_wake_in((512 - ago) / 1000.f);
  }
  // The keyboard comes up over what is in its place; once it hides it, that is gone.
  if (w->panel.to > 0 && az_editor_has(ID) && az_keyboard() > 1) {
    if (!az_keyboard_moves()) w->panel = (Spring){}, w->yields = 0;
  } else moving |= az_moves(&w->panel, dt, AZ_FEEL_SHEET);
  return moving;
}
bool write_step(float dt) {
  static bool moving;
  bool first = true;
  for (Writing *w = all; w < all + SLOTS; w++) {
    if (!w->due) continue;
    if (first) moving = false, first = false;
    w->due = false;
    moving |= step_one(w, dt);
  }
  return moving;
}
static bool step(float dt, double now) {
  for (Writing *w = all; w < all + SLOTS; w++) {
    if (!*w->room) continue;
    if (++w->away == 3 && mic.how != NOT && mic.of == w) mic_ends(true, false);   // its page is gone: what was said waits in the draft
  }
  if (picks_for && az_sheets() < picking) {                   // back from the emoji: one goes on writing
    begins(picks_for);
    picks_for = NULL;
  }
  return write_step(dt);                                      // also where a page forgets to: each chat's is moved once a frame
}

// ---- touched

static void act(AzHot h, float x, float y) {
  Writing *w = of_n(h.n);
  if (!w) return;
  Draft *d = its(w);
  int i = h.n % EACH;
  switch (h.what) {
    case FIELD: begins(w); break;
    case PLUS: az_felt(AZ_TICK), w->panel.to > 0 ? panel_close(w) : panel_open(w); break;
    case FACES: faces(w); break;
    case SEND:
      if (mic.how != NOT) mic_ends(true, true);
      else if (draft_can_send(d) || d->reading) send(w);
      else if (!d->edit) mic_begins(w, true);                 // by a screen reader, which can't hold
      break;
    case STOP: mic_ends(true, false); break;
    case DROP: az_felt(AZ_TICK), mic_ends(false, false); break;
    case QUOTED:
      if (w->target) go_here(w->target->m.event);
      break;
    case UNQUOTE: cancel(w); break;
    case TILE:
      if (i >= w->tile_count) break;
      if (w->tiles[i].kind == ATTACH_VOICE) {
        VoiceNow v = voice_now();
        const char *source = say("attach:%s", w->tiles[i].id);
        if (v.source && !strcmp(v.source, source) && v.playing) voice_pause();
        else voice_play(source, w->room, NULL);
      } else if (file_of(d, w->tiles[i].id) >= 0) open_attachment(d, file_of(d, w->tiles[i].id));
      break;
    case UNTILE:
      if (i < w->tile_count && file_of(d, w->tiles[i].id) >= 0) {
        VoiceNow v = voice_now();
        if (v.source && !strcmp(v.source, say("attach:%s", w->tiles[i].id))) voice_pause();
        draft_detach(d, file_of(d, w->tiles[i].id)), az_felt(AZ_TICK);
      }
      break;
    case NAMED:
    case SIGN: complete(w, i); break;
    case CAMERA: host_camera(picked_shot, comes(w)); break;
    case PHOTOS: host_pick_photos(MOST_PHOTOS, picked_photo, comes(w)); break;
    case FILES: host_pick_files(picked_file, comes(w)); break;
    case MAY: host_ask_photos(may_see, NULL); break;
    case RECENT:
      if (i < recent.count) touch_recent(w, recent.ids[i]);
      break;
  }
  az_wake();
}
static AzGrab grab(const AzHand *h) {
  if (h->way != AZ_AT_ONCE || h->on.what != SEND || mic.how != NOT) return NULL;
  Writing *w = of_n(h->on.n);
  return w && !its(w)->edit && !w->of->reading && !draft_can_send(w->of) ? mic_hand : NULL;
}
static uint64_t which(int what, int n) {
  Writing *w = of_n(n);
  int i = n % EACH;
  if (!w) return 0;
  if ((what == TILE || what == UNTILE) && i < w->tile_count) return aza_hash(aza_str(w->tiles[i].id));
  if ((what == NAMED || what == SIGN) && i < w->found_count) return aza_hash(aza_str(w->found[i].kind == SOMEBODY ? w->found[i].id : w->found[i].text));
  if (what == RECENT && i < recent.count) return aza_hash(aza_str(recent.ids[i]));
  return 0;
}
static void ended(void) {
  account++;
  mic.how = NOT, mic.of = NULL;
  for (Writing *w = all; w < all + SLOTS; w++) free(w->goes), w->goes = NULL, clear(w);
  aza_arena_free(&crowd.arena);
  memset(&crowd, 0, sizeof crowd);
}
void write_start(void) {
  changed_before = az_editor_changed, az_editor_changed = changed;
  key_before = az_editor_key, az_editor_key = key;
  paste_before = az_editor_paste, az_editor_paste = pasted;
  ui_part(&(Part){.from = IN_WRITE, .act = act, .grab = grab, .which = which, .step = step});
  when_ended(ended);
}
