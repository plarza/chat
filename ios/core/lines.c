// What a conversation's rows are: messages with where they stand among each other, and what is between them. Made from items under the lock, in some 10 µs for a page;
// a row that is the same as before is the same object, so that whoever laid it out needn't look at it again.
#include "talk.h"
#include <stdlib.h>

enum {
  TOGETHER = 300 * 1000,                                      // said within so long of the one before by the same person: it goes on from it
  PHOTOS_TOGETHER = 64 * 1000,                                // photos within so long of each other were sent together
  FOLDS_AT = 3,                                               // so many notices are one row
  LINKS_ASKED = 64,                                           // the links of the last so many messages are fetched
};

// ==== the same =====================================================================================

static bool same_link(const LinkInfo *a, const LinkInfo *b) {
  if (a == b) return true;
  return a && b && a->w == b->w && a->h == b->h && same_text(a->url, b->url) && same_text(a->title, b->title) && same_text(a->detail, b->detail) && same_text(a->site, b->site) && same_text(a->image, b->image);
}
static bool same_rest(const Line *a, const Line *b) {
  if (a->key != b->key || a->kind != b->kind || a->photo_count != b->photo_count || a->grouped != b->grouped || a->tail != b->tail || a->dm != b->dm || a->in_thread != b->in_thread
      || a->highlighted != b->highlighted || a->pinned != b->pinned || a->for_you != b->for_you || a->latest_mine != b->latest_mine || a->seen != b->seen || a->each_count != b->each_count
      || a->more != b->more || a->typing_count != b->typing_count || !a->each != !b->each || !same_text(a->text, b->text) || !same_link(a->link, b->link)) return false;
  for (int i = 0; i < a->each_count; i++) if (!same_text(a->each[i], b->each[i])) return false;
  for (int i = 0; i < a->typing_count; i++)
    if (!same_text(a->typing[i].who, b->typing[i].who) || !same_text(a->typing[i].name, b->typing[i].name) || !same_text(a->typing[i].face, b->typing[i].face)) return false;
  return true;
}
bool line_same(const Line *a, const Line *b) {
  if (a == b) return true;
  if (!a || !b || !same_rest(a, b) || !a->item != !b->item) return false;
  for (int i = 0; i < a->photo_count; i++) if (a->photos[i] != b->photos[i] && !message_same(&a->photos[i]->m, &b->photos[i]->m, true)) return false;
  return a->item == b->item || message_same(&a->item->m, &b->item->m, true);
}
bool lines_differ(const Lines *a, const Lines *b) {
  if (!a || !b) return (a ? a->count : 0) != (b ? b->count : 0);
  return a->count != b->count || memcmp(a->of, b->of, (size_t)a->count * sizeof *a->of);
}
uint64_t line_with(const Lines *all, const Item *i) {
  uint64_t key = made(i)->key;
  for (int n = all ? all->count : 0; n--;) {
    const Line *l = all->of[n];
    if (l->key == key) return key;
    for (int k = 0; k < l->photo_count; k++) if (l->photos[k] == i || made(l->photos[k])->key == key) return l->key;
  }
  return 0;
}

// ==== memory =======================================================================================

static void line_ends(void *snap) {
  Line *l = snap;
  aza_snap_drop(l->item), aza_snap_drop(l->link);
  for (int i = 0; i < l->photo_count; i++) aza_snap_drop(l->photos[i]);
}
static const Line *line_new(const Line *p) {
  size_t photos = (size_t)p->photo_count * sizeof *p->photos, typing = (size_t)p->typing_count * sizeof *p->typing, each = (size_t)p->each_count * sizeof *p->each, words = p->text ? strlen(p->text) + 1 : 0;
  for (int i = 0; i < p->each_count; i++) words += strlen(p->each[i]) + 1;
  for (int i = 0; i < p->typing_count; i++) words += strlen(p->typing[i].who) + strlen(p->typing[i].name) + (p->typing[i].face ? strlen(p->typing[i].face) : 0) + 3;
  Line *l = aza_snap_new(sizeof *l + photos + typing + each + words, line_ends);
  char *at = (char *)(l + 1), *text = at + photos + typing + each;
#define TEXT(s) ({ const char *s_ = (s), *put_ = NULL; if (s_) { size_t n_ = strlen(s_) + 1; put_ = memcpy(text, s_, n_); text += n_; } put_; })
  *l = *p;
  aza_snap_hold(l->item), aza_snap_hold(l->link);
  const Item **all = (const Item **)at;
  for (int i = 0; i < p->photo_count; i++) all[i] = aza_snap_hold(p->photos[i]);
  l->photos = p->photo_count ? all : NULL;
  Reader *who = (Reader *)(at + photos);
  for (int i = 0; i < p->typing_count; i++) who[i] = (Reader){.who = TEXT(p->typing[i].who), .name = TEXT(p->typing[i].name), .face = TEXT(p->typing[i].face)};
  l->typing = p->typing_count ? who : NULL;
  const char **said = (const char **)(at + photos + typing);
  for (int i = 0; i < p->each_count; i++) said[i] = TEXT(p->each[i]);
  l->each = p->each_count ? said : NULL;
  l->text = TEXT(p->text);
#undef TEXT
  return l;
}
static void lines_end(void *snap) {
  Lines *all = snap;
  for (int i = 0; i < all->count; i++) aza_snap_drop(all->of[i]);
}

// ==== making them ==================================================================================

typedef struct { uint64_t key; int at; } Slot;
typedef struct {
  Talk *t;
  const Lines *was;                                           // what of these is the same is kept
  int next;
  Slot *slots;                                                // of `was`, by key, once they aren't in the same order any more
  size_t room;
  AZA_LIST(const Line *) out;
  Line line;                                                  // the last one, to which more may come
  bool has;
  AZA_LIST(const Item *) photos;
  const char *who;                                            // who spoke last, and when: NULL after anything that isn't a message
  int64_t when;
  AZA_LIST(const Item *) notices;
  int64_t day;                                                // begins then; INT64_MIN: none yet
  int64_t latest_day;
  int64_t hid;                                                // the day of what isn't shown at the end of a page; INT64_MIN: the last one is shown
  const char *me;
  uint64_t mine;                                              // the last of yours
  int seen;
  bool thin, live;
  int from_end;                                               // so many messages come after this one
} Make;

static const Line *line_before(Make *k, uint64_t key) {
  const Lines *was = k->was;
  if (!was) return NULL;
  if (k->next < was->count && was->of[k->next]->key == key) return was->of[k->next++];
  if (!k->slots) {
    for (k->room = 16; k->room < (size_t)was->count * 2;) k->room *= 2;
    k->slots = AZA_ARRAY(Slot, k->room);
    for (int i = 0; i < was->count; i++) {
      size_t at = was->of[i]->key & (k->room - 1);
      while (k->slots[at].key) at = (at + 1) & (k->room - 1);
      k->slots[at] = (Slot){was->of[i]->key, i};
    }
  }
  for (size_t at = key & (k->room - 1); k->slots[at].key; at = (at + 1) & (k->room - 1)) {
    if (k->slots[at].key != key) continue;
    k->next = k->slots[at].at + 1;
    return was->of[k->slots[at].at];
  }
  return NULL;
}

// Photos sent together as one message: when the last went, who read any of them, what was given to any of them.
static const Item *joined(const Item *const *all, int n) {
  Message m = all[0]->m;
  int readers = 0, reactions = 0, who = 0;
  double gone = 0;
  m.sending = false;
  for (int i = 0; i < n; i++) {
    const Message *o = &all[i]->m;
    readers += o->reader_count, reactions += o->reaction_count;
    for (int r = 0; r < o->reaction_count; r++) who += o->reactions[r].count;
    m.sending |= o->sending;
    gone += o->sending ? (o->gone > 0 ? o->gone : 0) : 1;
  }
  m.at = all[n - 1]->m.at;
  m.gone = m.sending ? gone / n : -1;
  Reader *read = AZA_ARRAY(Reader, (size_t)readers + 1);
  Reaction *given = AZA_ARRAY(Reaction, (size_t)reactions + 1);
  const char **names = AZA_ARRAY(const char *, (size_t)who + 1);
  m.readers = read, m.reader_count = readers;
  m.reactions = given, m.reaction_count = 0;
  for (int i = 0, at = 0; i < n; i++) for (int r = 0; r < all[i]->m.reader_count; r++) read[at++] = all[i]->m.readers[r];
  int named = 0;
  for (int i = 0; i < n; i++) for (int r = 0; r < all[i]->m.reaction_count; r++) {
    const char *key = all[i]->m.reactions[r].key;
    int g = 0;
    while (g < m.reaction_count && !same_text(given[g].key, key)) g++;
    if (g < m.reaction_count) continue;
    Reaction one = {.key = key, .who = names + named};
    for (int j = i; j < n; j++) for (int q = 0; q < all[j]->m.reaction_count; q++) {
      const Reaction *o = all[j]->m.reactions + q;
      if (!same_text(o->key, key)) continue;
      one.mine |= o->mine;
      for (int w = 0; w < o->count; w++) names[named++] = o->who[w];
      one.count += o->count;
    }
    given[m.reaction_count++] = one;
  }
  const Item *out = item_new(all[0]->id, ITEM_MESSAGE, &m, all, n);
  ((Made *)made(out))->key = made(all[0])->key;
  free(read), free(given), free(names);
  return out;
}

// In everything, not only its looks: a page that was read again has other objects that say the same.
static bool same_item(const Item *a, const Item *b) { return a == b || (a && b && message_same(&a->m, &b->m, false)); }

static void line_ready(Make *k) {                             // nothing comes to it any more
  if (!k->has) return;
  k->has = false;
  Line *l = &k->line;
  const Line *was = line_before(k, l->key);
  const Item *together = NULL;
  if (k->photos.count > 1) {
    l->photos = k->photos.items, l->photo_count = (int)k->photos.count;
    bool same = was && was->photo_count == l->photo_count && !memcmp(was->photos, l->photos, k->photos.count * sizeof *l->photos);
    l->item = same ? was->item : (together = joined(l->photos, l->photo_count));
  }
  bool keeps = was && same_rest(was, l) && same_item(was->item, l->item);
  for (int i = 0; keeps && i < l->photo_count; i++) keeps = same_item(was->photos[i], l->photos[i]);
  const Line *out = keeps ? aza_snap_hold(was) : line_new(l);
  AZA_PUSH(&k->out, out);
  aza_snap_drop(together);
  k->photos.count = 0;
}
static void line_put(Make *k, Line l) {
  line_ready(k);
  k->line = l, k->has = true;
}

static void notices_put(Make *k) {
  size_t n = k->notices.count;
  k->notices.count = 0;
  if (n < FOLDS_AT) {
    for (size_t i = 0; i < n; i++) line_put(k, (Line){.key = made(k->notices.items[i])->key, .kind = LINE_NOTICE, .text = k->notices.items[i]->m.text, .tail = true});
    return;
  }
  uint64_t key = mixed(made(k->notices.items[0])->key, 0x9a7);
  bool open = false;
  for (size_t i = 0; i < k->t->unfolded.count; i++) open |= k->t->unfolded.items[i] == key;
  AzaBuf text = {};
  const char **each = open ? AZA_ARRAY(const char *, n) : NULL;
  for (size_t i = 0; open && i < n; i++) each[i] = k->notices.items[i]->m.text;
  if (open) aza_add_format(&text, "%zu changes", n);
  else aza_add_format(&text, "%s, %s and %zu more", k->notices.items[0]->m.text, k->notices.items[1]->m.text, n - 2);
  line_put(k, (Line){.key = key, .kind = LINE_RUN, .text = text.at, .each = each, .each_count = open ? (int)n : 0, .tail = true});
  line_ready(k);                                              // its words are ours only here
  free(each), aza_free(&text);
}

static void new_put(Make *k) {
  notices_put(k);
  k->who = NULL;
  line_put(k, (Line){.key = NEW_KEY, .kind = LINE_NEW, .tail = true});
}

static bool picture(const Message *m) { return m->said == SAID_IMAGE || m->said == SAID_VIDEO; }
static bool joins(const Make *k, const Item *i, bool grouped) {
  if (!grouped || !k->has || k->line.kind != LINE_MESSAGE) return false;
  const Message *e = &k->line.item->m, *n = &i->m, *last = k->photos.count ? &k->photos.items[k->photos.count - 1]->m : e;
  return picture(e) && picture(n) && n->at - last->at < PHOTOS_TOGETHER && !n->reply && !n->text && !e->failed && !n->failed && !e->thread_count && !n->thread_count && !e->edited && !n->edited;
}

static Line message_line(Make *k, const Item *i, bool root) {
  Talk *t = k->t;
  const Made *o = made(i);
  const Message *m = &i->m;
  Line l = {.key = o->key, .kind = LINE_MESSAGE, .item = i, .tail = true, .dm = t->dm, .in_thread = t->kind == TALK_THREAD};
  l.highlighted = m->event && same_text(m->event, t->highlighted);
  for (int lo = 0, hi = o->event ? t->pin_count : 0; lo < hi && !l.pinned;) {
    int at = (lo + hi) / 2;
    if (t->pins[at] == o->event) l.pinned = true;
    else if (t->pins[at] < o->event) lo = at + 1;
    else hi = at;
  }
  for (int n = 0; !m->mine && n < m->mention_count && !l.for_you; n++) l.for_you = same_text(m->mentions[n], k->me);
  l.latest_mine = !root && k->mine == o->key;
  if (l.latest_mine) l.seen = k->seen;
  if (t->previews && o->link_length) {
    bool known;
    l.link = link_about(aza_bytes(m->text + o->link, (size_t)o->link_length), k->live && k->from_end < LINKS_ASKED, &known);
    k->thin |= !known;
  }
  return l;
}

static bool is_chosen(const Talk *t, const Message *m) { return m->event && same_text(m->event, t->revealed); }
static bool is_hidden(const Talk *t, const Message *m) {
  return !is_chosen(t, m) && !m->thread_count && ((m->said == SAID_EVENT && m->update && !t->updates) || (m->said == SAID_DELETED && !t->deleted));
}
static void day_put(Make *k, const Item *i) {                 // `i` is the first of it
  uint64_t key = mixed((uint64_t)k->day, k->live ? 0xda1 : 0xda2);
  if (k->day <= k->latest_day) key = mixed(key, made(i)->key);   // somebody's clock was wrong: that day comes twice
  else k->latest_day = k->day;
  line_put(k, (Line){.key = key, .kind = LINE_DAY, .text = day_of(k->day), .tail = true});
}
// The page ends with messages of another day that aren't shown, and the next one begins with one of that day that is. That page takes its day as said (item_put): so it is
// said here, as the last line.
static void day_ends(Make *k, const Item *after) {
  if (k->hid == INT64_MIN || is_hidden(k->t, &after->m) || day_starts(after->at) != k->hid || k->hid == k->day) return;
  k->who = NULL, k->day = k->hid;
  day_put(k, after);
}
// One after the other. `beside`: it is on another page, and only says something about the one next to it.
static void item_put(Make *k, const Item *i, bool beside) {
  Talk *t = k->t;
  const Message *m = &i->m;
  bool chosen = is_chosen(t, m), notice = m->said == SAID_EVENT;
  if (t->kind == TALK_THREAD && same_text(m->event, t->root)) return;
  // Only what is shown says which day it is: clocks differ, and a message of just after midnight that is deleted among those of just before it would have the day said
  // twice, with nothing between. But the last of the page before counts either way, for there is no telling here what is shown above it; day_ends puts that right there.
  int64_t day = k->day == INT64_MIN || i->at < k->day || i->at >= k->day + 20 * 3600 * 1000 ? day_starts(i->at) : k->day;
  if (is_hidden(t, m)) {
    if (beside) k->day = day; else k->hid = day;
    return;
  }
  k->hid = INT64_MIN;
  if (day != k->day) {
    if (!beside) notices_put(k);
    k->who = NULL, k->day = day;
    if (!beside) day_put(k, i);
  }
  if (beside && (notice || m->said == SAID_CALL)) return;
  if (notice && !chosen) {
    k->who = NULL;
    AZA_PUSH(&k->notices, i);
    return;
  }
  notices_put(k);
  if (notice || m->said == SAID_CALL) {
    k->who = NULL;
    line_put(k, (Line){.key = made(i)->key, .kind = notice ? LINE_NOTICE : LINE_CALL, .text = m->text, .tail = true});
    return;
  }
  bool grouped = k->who && i->at - k->when < TOGETHER && !strcmp(k->who, m->who);
  if (grouped && k->has) k->line.tail = false;
  k->who = m->who, k->when = i->at;
  if (beside) return;
  if (joins(k, i, grouped)) {
    if (!k->photos.count) AZA_PUSH(&k->photos, k->line.item);
    AZA_PUSH(&k->photos, i);
    Line n = message_line(k, i, false);
    k->line.highlighted |= n.highlighted, k->line.pinned |= n.pinned, k->line.for_you |= n.for_you, k->line.latest_mine |= n.latest_mine;
    if (n.seen > k->line.seen) k->line.seen = n.seen;
    k->line.tail = true;                                      // until something goes on from this one
    return;
  }
  Line l = message_line(k, i, false);
  l.grouped = grouped;
  line_put(k, l);
}

static const Lines *made_of(Make *k, bool *thin) {
  notices_put(k);
  line_ready(k);
  if (k->live && k->out.count && k->out.items[k->out.count - 1]->kind == LINE_NEW) aza_snap_drop(k->out.items[--k->out.count]);   // what was new has been deleted since
  Lines *all = aza_snap_new(sizeof *all + k->out.count * sizeof *all->of, lines_end);
  all->count = (int)k->out.count;
  if (all->count) memcpy(all->of, k->out.items, k->out.count * sizeof *all->of);
  free(k->out.items), free(k->slots), free(k->photos.items), free(k->notices.items);
  *thin = k->thin;
  return all;
}

const Lines *lines_page(Talk *t, const Content *c, const Lines *was, bool *thin) {
  Make k = {.t = t, .was = was, .day = INT64_MIN, .latest_day = INT64_MIN, .hid = INT64_MIN, .me = you()->id};
  if (c->before) item_put(&k, c->before, true);
  for (int i = 0; i < c->count; i++) {
    item_put(&k, c->of[i], false);
    if (t->left && made(c->of[i])->key == t->left) new_put(&k);
  }
  if (c->after) {
    notices_put(&k);
    day_ends(&k, c->after);
    item_put(&k, c->after, true);
  }
  return made_of(&k, thin);
}

// ---- what is live

static int by_number(const void *a, const void *b) { uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b; return x < y ? -1 : x > y; }
// Yours that was sent last, and by how many it was seen: whoever read or said something later read it too.
static void yours_put(Make *k, const Items *all) {
  int at = all->count;
  while (at-- > 0) {
    const Item *i = all->of[at];
    if (i->kind == ITEM_MESSAGE && i->m.mine && i->m.said != SAID_EVENT && i->m.said != SAID_CALL) break;
  }
  if (at < 0) return;
  k->mine = made(all->of[at])->key;
  AZA_LIST(uint64_t) who = {};
  for (int i = at; i < all->count; i++) {
    const Message *m = &all->of[i]->m;
    if (all->of[i]->kind != ITEM_MESSAGE) continue;
    for (int r = 0; r < m->reader_count; r++) AZA_PUSH(&who, hash_of(m->readers[r].who));
    if (!m->mine) AZA_PUSH(&who, hash_of(m->who));
  }
  if (who.count) qsort(who.items, who.count, sizeof *who.items, by_number);
  for (size_t i = 0; i < who.count; i++) k->seen += !i || who.items[i] != who.items[i - 1];
  free(who.items);
}

static const Item *root_of(Talk *t) {
  uint64_t id = hash_of(t->root);
  for (int i = 0; t->items && i < t->items->count; i++) if (made(t->items->of[i])->event == id) return t->items->of[i];
  Talk *room = talk_of(t->room, NULL);                        // the thread itself isn't here yet, the chat it is in is
  for (int i = 0; room && room->items && i < room->items->count; i++) if (made(room->items->of[i])->event == id) return room->items->of[i];
  return NULL;
}

const Lines *lines_live(Talk *t, const Lines *was, bool *thin) {
  Make k = {.t = t, .was = was, .day = INT64_MIN, .latest_day = INT64_MIN, .hid = INT64_MIN, .live = true, .me = you()->id};
  const Items *all = t->items;
  const Item *last = aza_snap_hold(pages_last(t)), *root = t->kind == TALK_THREAD ? root_of(t) : NULL;
  if (root) {
    int replies = 0;
    for (int i = 0; all && i < all->count; i++) replies += all->of[i]->kind == ITEM_MESSAGE && all->of[i]->m.said != SAID_EVENT && all->of[i]->m.said != SAID_DELETED && made(all->of[i])->event != made(root)->event;
    line_put(&k, message_line(&k, root, true));
    line_put(&k, (Line){.key = REPLIES_KEY, .kind = LINE_REPLIES, .more = replies > root->m.thread_count ? replies : root->m.thread_count, .tail = true});
  }
  if (all) yours_put(&k, all);
  if (last) item_put(&k, last, true);
  for (int i = 0; all && i < all->count; i++) {
    const Item *o = all->of[i];
    k.from_end = all->count - 1 - i;
    if (o->kind == ITEM_READ && !t->left && !(t->opened && t->looks)) new_put(&k);
    if (o->kind != ITEM_MESSAGE) continue;                    // days are worked out here: also where a page ends, and for what is on its way
    item_put(&k, o, false);
    if (t->left && made(o)->key == t->left) new_put(&k);
  }
  if (t->typing_count && t->ready && t->kind == TALK_ROOM) {  // under the last message, where their words will come
    notices_put(&k);
    line_ready(&k);
    if (k.out.count && k.out.items[k.out.count - 1]->kind == LINE_NEW) aza_snap_drop(k.out.items[--k.out.count]);
    Reader *who = AZA_ARRAY(Reader, (size_t)t->typing_count);
    for (int n = 0; n < t->typing_count; n++) {
      who[n] = (Reader){.who = t->typing[n]};
      for (int i = all ? all->count : 0; i-- && (!who[n].name || !who[n].face);) {
        const Message *m = &all->of[i]->m;
        if (all->of[i]->kind != ITEM_MESSAGE || !same_text(m->who, t->typing[n])) continue;
        if (!who[n].name) who[n].name = m->name;
        if (!who[n].face) who[n].face = m->face;
      }
      if (!who[n].name) who[n].name = short_name(t->typing[n]);
    }
    line_put(&k, (Line){.key = TYPING_KEY, .kind = LINE_TYPING, .typing = who, .typing_count = t->typing_count, .tail = true});
    line_ready(&k);
    free(who);
  }
  aza_snap_drop(last);
  return made_of(&k, thin);
}

// ==== given out ====================================================================================

// Whatever lines hang on beside their messages, looked at when they are asked for.
static int by_hash(const void *a, const void *b) { return by_number(a, b); }
static void facts(Talk *t) {
  int64_t now = format_now ? format_now : aza_now_ms();
  if (now >= t->tomorrow || now < t->tomorrow - 26 * 3600 * 1000) t->tomorrow = day_starts(day_starts(now) + 36 * 3600 * 1000), t->look++;   // "Today" is another one
  uint64_t turn = rooms_turn();
  if (turn == t->rooms) return;
  t->rooms = turn;
  const Chat *r = room(t->room);
  bool dm = r && r->dm;
  int n = r ? r->pinned_count : 0;
  uint64_t *pins = n ? AZA_ARRAY(uint64_t, (size_t)n) : NULL;
  for (int i = 0; i < n; i++) pins[i] = hash_of(r->pinned[i]);
  if (n) qsort(pins, (size_t)n, sizeof *pins, by_hash);
  if (dm != t->dm || n != t->pin_count || (n && memcmp(pins, t->pins, (size_t)n * sizeof *pins))) t->look++;
  free(t->pins);
  t->dm = dm, t->pins = pins, t->pin_count = n;
}

static void live_ready(Talk *t) {
  facts(t);
  if (t->lines && !t->stale && t->lines_look == t->look && !(t->thin && t->links != links_turn())) return;
  const Lines *was = t->lines;
  t->links = links_turn(), t->lines_look = t->look;
  t->stale = false;
  t->lines = lines_live(t, was, &t->thin);
  let_go(was);
}
static void page_ready(Talk *t, Page *p) {
  facts(t);
  const Content *c = page_content(t, p);
  if (!c || (p->lines && p->looked == mixed(t->look, p->thin ? links_turn() : 0))) return;
  const Lines *was = p->lines;
  aza_snap_hold(c);
  const Lines *now = lines_page(t, c, was, &p->thin);
  aza_snap_drop(c);
  if (was && lines_differ(was, now)) page_changed(t, p->at);
  p->lines = now, p->looked = mixed(t->look, p->thin ? links_turn() : 0);
  let_go(was);
}

const Line *const *talk_lines(Talk *t, int64_t page, int *count) {
  const Lines *all = NULL;
  if (page == LIVE) {
    live_ready(t);
    all = t->lines;
    if (t->ready) t->opened = true;
  } else {
    int i = page_place(t, page, false);
    if (i >= 0) page_ready(t, t->pages + i), all = t->pages[i].lines;
  }
  *count = all ? all->count : 0;
  return all ? all->of : NULL;
}

int talk_changes(Talk *t, int64_t *out, int most, bool *quiet) {
  t->frame++;
  locals_made(t);
  *quiet = !t->loud;
  t->loud = false;
  facts(t);
  uint64_t links = links_turn();
  if (t->seen_turn == t->turn && t->seen_look == t->look && t->seen_links == links && !t->changed.count && !t->all_changed) return 0;
  t->seen_turn = t->turn, t->seen_look = t->look, t->seen_links = links;
  live_ready(t);
  if (lines_differ(t->lines, t->told)) {
    page_changed(t, LIVE);
    const Lines *was = t->told;
    t->told = aza_snap_hold(t->lines);
    let_go(was);
  }
  // Of the pages that were looked at lately it is worked out whether their lines are others; of the rest it is only said that they may be.
  for (int i = 0; i < t->page_count; i++) {
    Page *p = t->pages + i;
    if (!p->lines || p->looked == mixed(t->look, p->thin ? links : 0)) continue;
    if (p->content && page_seen(t, p)) page_ready(t, p);
    else page_changed(t, p->at);
  }
  int n = 0;
  if (t->all_changed || (int)t->changed.count > most) out[n++] = -1;
  else for (size_t i = 0; i < t->changed.count; i++) out[n++] = t->changed.items[i];
  t->changed.count = 0, t->all_changed = false;
  return n;
}

const Line **talk_lines_quietly(Talk *t, int64_t page, int *count) {
  *count = 0;
  az_lock();
  int i = page == LIVE ? -1 : page_place(t, page, false);
  const Content *c = i >= 0 ? aza_snap_hold(t->pages[i].content) : NULL;
  Reading how = {.root = t->root, .folk = aza_snap_hold(t->folk)};
  char *room = aza_text(aza_str(t->room));
  az_unlock();
  if (!c && i >= 0) {
    ChatEngine *e = engine_hold();
    contents_read(e, room, &page, 1, &how, &c);
    engine_let_go(e);
  }
  aza_snap_drop(how.folk);
  free(room);
  const Lines *all = NULL;
  az_lock();
  bool thin;
  if (page == LIVE) live_ready(t), all = aza_snap_hold(t->lines);
  else if (c && !t->over) facts(t), all = lines_page(t, c, NULL, &thin);
  az_unlock();
  aza_snap_drop(c);
  if (!all) return NULL;
  const Line **out = AZA_ARRAY(const Line *, (size_t)all->count + 1);
  for (int n = 0; n < all->count; n++) out[n] = aza_snap_hold(all->of[n]);
  *count = all->count;
  aza_snap_drop(all);
  return out;
}
void lines_free(const Line **lines, int count) {
  for (int i = 0; lines && i < count; i++) aza_snap_drop(lines[i]);
  free(lines);
}

// ==== how it is looked at ==========================================================================

static bool other_text(char **at, const char *s) {
  if (same_text(*at, s)) return false;
  free(*at);
  *at = aza_text(aza_str(s));
  return true;
}
void talk_view(Talk *t, const View *v) {
  bool other = other_text(&t->highlighted, v->highlighted);
  other |= other_text(&t->revealed, v->revealed);
  if (!other && t->deleted == v->deleted && t->updates == v->updates && t->previews == v->previews) return;
  t->deleted = v->deleted, t->updates = v->updates, t->previews = v->previews;
  t->look++, t->stale = true;
  talk_moved(t, false);
}
void talk_unfold(Talk *t, uint64_t line) {
  size_t i = 0;
  while (i < t->unfolded.count && t->unfolded.items[i] != line) i++;
  if (i < t->unfolded.count) t->unfolded.items[i] = t->unfolded.items[--t->unfolded.count];
  else AZA_PUSH(&t->unfolded, line);
  t->look++, t->stale = true;
  talk_moved(t, true);
}

bool talk_new(Talk *t, int64_t *page, uint64_t *key) {
  int64_t at = t->left ? t->left_page : LIVE;
  int n;
  const Line *const *all = t->ready ? talk_lines(t, at, &n) : NULL;
  for (int i = 0; all && i < n; i++) if (all[i]->kind == LINE_NEW) return *page = at, *key = NEW_KEY, true;
  return false;
}
