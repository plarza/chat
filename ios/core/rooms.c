// The chats and the spaces they are in, from the `rooms` and `spaces` topics (sdk/src/room/summary.rs and spaces.rs say the columns).
//
// The order is the engine's. What was tapped here lies over the row it is about, one edit on the other, and over any newer row that comes meanwhile; each is taken
// off alone once the server has answered, whatever it said. A row that changes is one new Chat and one pointer in the sections it stands in: only another order or
// another group makes sections anew, and only when they are asked for.
#include "session.h"
#include "host.h"
#include "task.h"

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static const char ORDER[] = "network.aza.chat.space_order";

enum { LISTS = 16 };                                          // sections kept ready: all chats, and the spaces looked at last

typedef enum { EDIT_TELLS, EDIT_READ, EDIT_UNREAD, EDIT_FAVOURITE, EDIT_LOW, EDIT_LEFT } EditKind;
typedef struct Edit { struct Edit *next; uint64_t token; EditKind kind; int to; } Edit;
typedef struct {
  const Chat *said, *shown;                                   // as the engine has it; and with what was tapped
  Edit *edits;
  uint64_t hash;
  int places;                                                 // in the order: one
  bool going, hidden;                                         // hidden: you left, and the engine hasn't said so yet
  Badge badge;
  uint32_t mark;
  int slot[LISTS];                                            // where in each list it stands; -1: not in it
} Entry;
typedef struct { const char *space; uint64_t shape, used; const Chat **rooms; int room; Section sections[4]; int count; } List;   // space NULL: all of them, in [0]
typedef struct SpaceEdit { struct SpaceEdit *next; uint64_t token; const char *room, *space; bool adding; } SpaceEdit;
typedef struct { uint64_t turn; int mentions, chats; } Counted;
typedef struct { const char *id; uint64_t hash; int space; } Parent;

static struct {
  bool on, loaded;
  uint64_t turn, shape, badges, token;                        // shape: who stands where; badges: anything a space's count hangs on
  uint32_t mark;
  RowsShown order;                                            // of Entry
  Entry **table;                                              // by id; open, a power of two
  size_t table_room, entries;
  AZA_LIST(Entry *) going;
  int notifications, sending, waiting, badged, busied;
  List lists[LISTS];

  RowsShown spaces_said;                                      // of Space, as the engine has them
  const Space **spaces, **top;                                // with what was moved, counted
  Counted *counted;
  int space_count, top_count;
  const char **editable;
  int editable_count;
  SpaceEdit *space_edits;
  Parent *parents;                                            // the deepest space a chat is in, by its id
  size_t parents_room;
  const char **rank, **rank_said;                             // your order; and what the account said meanwhile
  int rank_count, rank_said_count, moving;
  bool rank_came;
  Follow *follows[2];
} R = {.turn = 1, .shape = 1, .badges = 1, .badged = -1};

static void seen(void) { R.turn++, az_wake(); }

// ==== one chat =====================================================================================

static bool same(const char *a, const char *b) { return a == b || (a && b && !strcmp(a, b)); }
static bool same_all(const char *const *a, int n, const char *const *b, int m) {
  if (n != m) return false;
  if (a != b) for (int i = 0; i < n; i++) if (!same(a[i], b[i])) return false;
  return true;
}
static bool same_latest(const Latest *a, const Latest *b) {
  return a->at == b->at && a->mine == b->mine && a->sending == b->sending && a->failed == b->failed && a->update == b->update && same(a->who, b->who) && same(a->text, b->text) &&
         same(a->still, b->still);
}
static bool same_chat(const Chat *a, const Chat *b) {
  return a == b || (a->unread == b->unread && a->notifications == b->notifications && a->mentions == b->mentions && a->members == b->members && a->tells == b->tells && a->dm == b->dm &&
                    a->space == b->space && a->encrypted == b->encrypted && a->favourite == b->favourite && a->low == b->low && a->invite == b->invite && a->marked == b->marked &&
                    a->call == b->call && same_latest(&a->latest, &b->latest) && same_latest(&a->message, &b->message) && same(a->id, b->id) && same(a->name, b->name) &&
                    same(a->face, b->face) && same(a->topic, b->topic) && same(a->alias, b->alias) && same(a->inviter, b->inviter) && same(a->with, b->with) &&
                    same_all(a->pinned, a->pinned_count, b->pinned, b->pinned_count) && same_all(a->typing, a->typing_count, b->typing, b->typing_count));
}

// A chat and all its texts in one piece of memory: measured first, then written.
typedef struct { char *at; size_t used; } Pack;
static void *pack(Pack *p, size_t size, size_t align) {
  p->used = (p->used + align - 1) & ~(align - 1);
  void *at = p->at ? p->at + p->used : NULL;
  p->used += size;
  return at;
}
static const char *pack_text(Pack *p, AzaStr s) {
  if (!s.at) return NULL;
  char *at = pack(p, s.length + 1, 1);
  if (at) memcpy(at, s.at, s.length);
  return at;
}
static const char *const *pack_names(Pack *p, AzaStr all, int *count) {   // ids and names, a line each
  int n = 0;
  AzaStr rest = all;
  while (rest.length) if (aza_split(&rest, AZA_STR("\n")).length) n++;
  *count = n;
  if (!n) return NULL;
  const char **names = pack(p, (size_t)n * sizeof *names, _Alignof(const char *));
  for (int i = 0; all.length;) {
    AzaStr one = aza_split(&all, AZA_STR("\n"));
    if (!one.length) continue;
    const char *at = pack_text(p, one);
    if (names) names[i] = at;
    i++;
  }
  return names;
}
static AzaStr some(AzaStr s) { return s.length ? s : AZA_NONE; }
static Latest latest_of(Pack *p, const Rows *r, uint32_t row, uint32_t column) {
  Rows l = rows_list(r, row, column);
  if (!l.count) return (Latest){};
  AzaStr who = some(rows_str(&l, 0, 1));
  return (Latest){.who = pack_text(p, who.at ? who : rows_str(&l, 0, 0)), .text = pack_text(p, rows_str(&l, 0, 2).at ? rows_str(&l, 0, 2) : AZA_STR("")),
                  .still = pack_text(p, some(rows_str(&l, 0, 5))), .at = rows_int(&l, 0, 3), .mine = rows_bit(&l, 0, 4, 0), .sending = rows_bit(&l, 0, 4, 1),
                  .failed = rows_bit(&l, 0, 4, 4), .update = rows_bit(&l, 0, 4, 2) || rows_bit(&l, 0, 4, 3)};
}
static Chat chat_in(Pack *p, const Rows *r, uint32_t i) {
  Rows heroes = rows_list(r, i, 9);
  AzaStr mode = rows_str(r, i, 14), face = some(rows_str(r, i, 2)), inviter = some(rows_str(r, i, 8));
  Chat c = {.dm = rows_bit(r, i, 5, 0), .space = rows_bit(r, i, 5, 1), .encrypted = rows_bit(r, i, 5, 2), .favourite = rows_bit(r, i, 5, 4), .low = rows_bit(r, i, 5, 5),
            .marked = rows_bit(r, i, 5, 7), .call = rows_bit(r, i, 5, 8), .invite = rows_int(r, i, 6) == 1, .members = (int)rows_int(r, i, 10), .unread = (int)rows_int(r, i, 11),
            .notifications = (int)rows_int(r, i, 12), .mentions = (int)rows_int(r, i, 13)};
  bool two = c.dm && heroes.count == 1;
  c.tells = aza_same(mode, AZA_STR("all")) ? TELLS_ALL : aza_same(mode, AZA_STR("mentions")) ? TELLS_MENTIONS : aza_same(mode, AZA_STR("mute")) ? TELLS_NOTHING : TELLS_DEFAULT;
  c.pinned = pack_names(p, rows_str(r, i, 16), &c.pinned_count);
  c.typing = pack_names(p, rows_str(r, i, 20), &c.typing_count);
  c.id = pack_text(p, rows_str(r, i, 0).at ? rows_str(r, i, 0) : AZA_STR(""));
  c.name = pack_text(p, rows_str(r, i, 1).at ? rows_str(r, i, 1) : AZA_STR(""));
  c.face = pack_text(p, face.at ? face : two ? some(rows_str(&heroes, 0, 2)) : AZA_NONE);
  c.topic = pack_text(p, some(rows_str(r, i, 3)));
  c.alias = pack_text(p, some(rows_str(r, i, 4)));
  c.inviter = pack_text(p, inviter.at ? inviter : some(rows_str(r, i, 7)));
  c.with = pack_text(p, two ? some(rows_str(&heroes, 0, 0)) : AZA_NONE);
  c.latest = latest_of(p, r, i, 18);
  c.message = c.latest.at && !c.latest.update ? c.latest : latest_of(p, r, i, 19);
  return c;
}
static const Chat *chat_new(const Rows *r, uint32_t i) {
  Pack p = {.used = sizeof(Chat)};
  chat_in(&p, r, i);
  Chat *c = aza_snap_new(p.used, NULL);
  p = (Pack){(char *)c, sizeof(Chat)};
  *c = chat_in(&p, r, i);
  return c;
}

Badge room_badge(const Chat *r) {
  if (r->invite) return (Badge){.mention = true};
  if (r->tells == TELLS_NOTHING) return (Badge){};
  if (r->mentions > 0) return (Badge){r->mentions, true, false, !r->dm};
  if (r->notifications > 0) return (Badge){r->notifications, r->dm, false, false};
  return (Badge){.dot = r->marked || (r->tells != TELLS_MENTIONS && r->unread > 0)};
}
static int group_of(const Entry *e) {                         // -1: stands in none
  const Chat *c = e->shown;
  if (e->hidden) return -1;
  if (c->invite) return GROUP_INVITES;
  if (c->space) return -1;
  return c->favourite ? GROUP_PINNED : c->low ? GROUP_LOW : GROUP_RECENT;
}

// ==== all of them, by id ===========================================================================

static uint64_t hash_of(const char *id) { return aza_hash(aza_str(id)); }
static Entry *find(const char *id) {
  if (!id || !R.table_room) return NULL;
  uint64_t h = hash_of(id);
  for (size_t i = h & (R.table_room - 1); R.table[i]; i = (i + 1) & (R.table_room - 1)) if (R.table[i]->hash == h && !strcmp(R.table[i]->said->id, id)) return R.table[i];
  return NULL;
}
static void put(Entry *e) {
  if ((R.entries + 1) * 2 > R.table_room) {
    Entry **old = R.table;
    size_t was = R.table_room;
    R.table_room = was ? was * 2 : 256;
    R.table = AZA_ARRAY(Entry *, R.table_room);
    R.entries = 0;
    for (size_t i = 0; i < was; i++) if (old[i]) put(old[i]);
    free(old);
  }
  size_t i = e->hash & (R.table_room - 1);
  while (R.table[i]) i = (i + 1) & (R.table_room - 1);
  R.table[i] = e;
  R.entries++;
}
static void take(Entry *e) {                                  // and those that stood behind it move up, so that nobody is looked for past a gap
  size_t mask = R.table_room - 1, i = e->hash & mask;
  while (R.table[i] != e) i = (i + 1) & mask;
  R.table[i] = NULL;
  R.entries--;
  for (size_t j = (i + 1) & mask; R.table[j]; j = (j + 1) & mask) {
    size_t home = R.table[j]->hash & mask;
    if (((j - home) & mask) < ((j - i) & mask)) continue;
    R.table[i] = R.table[j];
    R.table[j] = NULL;
    i = j;
  }
}

static void count(const Entry *e, int by) {
  const Chat *c = e->shown;
  if (c->latest.sending) R.sending += by;
  if (e->hidden) return;
  if (!c->invite && c->tells != TELLS_NOTHING) R.notifications += by * c->notifications;
  if (!c->invite && !c->space && e->badge.count > 0) R.waiting += by;
}
// What is seen of it, from what the engine said and what was tapped since.
static void show(Entry *e) {
  bool hidden = false;
  const Chat *next;
  if (!e->edits) next = aza_snap_hold(e->said);
  else {
    Chat *c = aza_snap_new(sizeof *c, NULL);
    *c = *e->said;
    aza_snap_also(c, aza_snap_hold(e->said));
    for (const Edit *d = e->edits; d; d = d->next) switch (d->kind) {
      case EDIT_TELLS: c->tells = (Tells)d->to; break;
      case EDIT_READ: c->marked = false, c->mentions = c->unread = c->notifications = 0; break;
      case EDIT_UNREAD: c->marked = true; break;
      case EDIT_FAVOURITE: c->favourite = d->to; if (d->to) c->low = false; break;
      case EDIT_LOW: c->low = d->to; if (d->to) c->favourite = false; break;
      case EDIT_LEFT: hidden = true; break;
    }
    next = c;
  }
  if (e->shown && e->hidden == hidden && same_chat(e->shown, next)) {
    aza_snap_drop(next);
    return;
  }
  const Chat *was = e->shown;
  int group = was ? group_of(e) : -2;
  Badge badge = e->badge;
  if (was) count(e, -1);
  e->shown = next;
  e->hidden = hidden;
  e->badge = room_badge(next);
  count(e, 1);
  if (group != group_of(e)) R.shape++, R.badges++;
  else for (int i = 0; i < LISTS; i++) if (e->slot[i] >= 0) R.lists[i].rooms[e->slot[i]] = next;
  if (badge.count != e->badge.count || badge.mention != e->badge.mention || badge.dot != e->badge.dot) R.badges++;
  let_go(was);
  seen();
}
static void entry_free(Entry *e) {
  if (e->shown) count(e, -1);
  take(e);
  let_go(e->shown), let_go(e->said);
  for (Edit *d = e->edits; d;) { Edit *next = d->next; free(d), d = next; }
  free(e);
}

static void publish(void) {
  if (R.badged != R.notifications) host_badge(R.badged = R.notifications);
  int by = R.sending - R.busied;
  R.busied = R.sending;
  if (by) busy(by);
}

// ==== what the engine says =========================================================================

static const void *entry_at(const Rows *r, uint32_t row, void *of) {   // for rows_apply: it is there already, and stands in one more place
  Entry *e = ((Entry **)of)[row];
  e->places++;
  return e;
}
static void entry_leaves(const void *item) {                  // it may come back within the same change: what lies over it isn't forgotten before
  Entry *e = (Entry *)item;
  if (--e->places > 0 || e->going) return;
  e->going = true;
  AZA_PUSH(&R.going, e);
}
typedef struct { RowsChange change; const Chat **made; } Part;
static void rooms_said(void *of, RowsUpdate u, bool first) {
  AZA_LIST(Part) parts = {};
  RowsChange c;
  while (rows_next(&u, &c)) {
    Part p = {.change = c};
    if (c.view == 0) {
      p.made = AZA_ARRAY(const Chat *, c.rows.count + 1);
      for (uint32_t i = 0; i < c.rows.count; i++) p.made[i] = chat_new(&c.rows, i);
    }
    AZA_PUSH(&parts, p);
  }
  az_lock();
  bool ours = R.on && account_is(of);
  if (ours) {
    size_t was = R.order.count;
    bool moved = first && was;
    if (first) rows_clear(&R.order, entry_leaves);
    for (size_t k = 0; k < parts.count; k++) {
      Part *p = &parts.items[k];
      if (p->change.view != 0) {
        bool loaded = rows_int(&p->change.rows, 0, 0);
        if (p->change.rows.count && loaded != R.loaded) R.loaded = loaded, seen();
        continue;
      }
      Entry **entries = AZA_ARRAY(Entry *, p->change.rows.count + 1);
      for (uint32_t i = 0; i < p->change.rows.count; i++) {
        Entry *e = find(p->made[i]->id);
        if (e) {
          let_go(e->said);
          e->said = p->made[i];
        } else {
          e = AZA_NEW(Entry);
          e->said = p->made[i];
          e->hash = hash_of(e->said->id);
          for (int s = 0; s < LISTS; s++) e->slot[s] = -1;
          put(e);
          e->places = 1, entry_leaves(e);                     // unless some step puts it somewhere
        }
        p->made[i] = NULL;
        entries[i] = e;
        show(e);
      }
      for (uint32_t i = 0; i < p->change.edits && !moved; i++) moved = rows_edit(&p->change, i).kind != ROWS_UPDATE;
      rows_apply(&R.order, &p->change, entry_at, entry_leaves, entries);
      free(entries);
    }
    for (size_t i = 0; i < R.going.count; i++) {
      Entry *e = R.going.items[i];
      e->going = false;
      if (e->places <= 0) entry_free(e), moved = true;
    }
    R.going.count = 0;
    if (moved) R.shape++, R.badges++, seen();
    publish();
  }
  az_unlock();
  for (size_t k = 0; k < parts.count; k++) {
    if (parts.items[k].made) for (uint32_t i = 0; i < parts.items[k].change.rows.count; i++) aza_snap_drop(parts.items[k].made[i]);
    free(parts.items[k].made);
  }
  free(parts.items);
}

// ==== looking ======================================================================================

const Chat *room(const char *id) {
  const Entry *e = find(id);
  return e ? e->shown : NULL;
}
bool rooms_loaded(void) { return R.loaded; }
uint64_t rooms_turn(void) { return R.turn; }
int rooms_waiting(const char *besides) {
  const Entry *e = find(besides);
  bool counts = e && !e->hidden && !e->shown->invite && !e->shown->space && e->badge.count > 0;
  return R.waiting - counts;
}

static const Space *space_by(const char *id) {
  for (int i = 0; id && i < R.space_count; i++) if (!strcmp(R.spaces[i]->id, id)) return R.spaces[i];
  return NULL;
}
static void list_make(int which) {
  List *l = &R.lists[which];
  int most = (int)R.order.count, sizes[4] = {};
  if (l->room < most || !l->rooms) {
    let_go(l->rooms);
    l->room = most < 64 ? 64 : most * 2;
    l->rooms = aza_snap_new((size_t)l->room * sizeof *l->rooms, NULL);
  }
  uint32_t mark = 0;
  if (l->space) {
    const Space *s = space_by(l->space);
    mark = ++R.mark;
    for (int i = 0; s && i < s->inside_count; i++) { Entry *e = find(s->inside[i]); if (e) e->mark = mark; }
  }
  int groups[4] = {}, n = 0;
  for (int pass = 0; pass < 2; pass++) {
    for (size_t i = 0; i < R.order.count; i++) {
      Entry *e = (Entry *)R.order.items[i];
      int g = group_of(e);
      // A space that is gone has none: never all of them.
      if (g < 0 || (l->space && (e->mark != mark || g == GROUP_INVITES))) { e->slot[which] = -1; continue; }
      if (!pass) sizes[g]++;
      else l->rooms[e->slot[which] = groups[g]++] = e->shown;
    }
    for (int g = 0; !pass && g < 4; g++) groups[g] = n, n += sizes[g];
  }
  l->count = 0;
  for (int g = 0, at = 0; g < 4; at += sizes[g], g++) if (sizes[g]) l->sections[l->count++] = (Section){(Group)g, l->rooms + at, sizes[g]};
  l->shape = R.shape;
}
int rooms_sections(const char *space, Section out[4]) {
  static uint64_t used;
  int which = 0;
  if (space) {
    int oldest = 1;
    for (which = 1; which < LISTS; which++) {
      if (R.lists[which].space && !strcmp(R.lists[which].space, space)) break;
      if (R.lists[which].used < R.lists[oldest].used) oldest = which;
    }
    if (which == LISTS) {
      which = oldest;
      let_go(R.lists[which].space);
      R.lists[which].space = text_new(aza_str(space));
      R.lists[which].shape = 0;
    }
  }
  List *l = &R.lists[which];
  l->used = ++used;
  if (l->shape != R.shape) list_make(which);
  memcpy(out, l->sections, sizeof l->sections);
  return l->count;
}

// ==== spaces =======================================================================================

static Space space_in(Pack *p, const Rows *r, uint32_t i) {
  Space s = {.level = (int)rows_int(r, i, 4)};
  s.inside = pack_names(p, rows_str(r, i, 6), &s.inside_count);
  s.id = pack_text(p, rows_str(r, i, 0).at ? rows_str(r, i, 0) : AZA_STR(""));
  s.name = pack_text(p, rows_str(r, i, 1).at ? rows_str(r, i, 1) : AZA_STR(""));
  s.face = pack_text(p, some(rows_str(r, i, 2)));
  return s;
}
static const Space *space_new(const Rows *r, uint32_t i) {
  Pack p = {.used = sizeof(Space)};
  space_in(&p, r, i);
  Space *s = aza_snap_new(p.used, NULL);
  p = (Pack){(char *)s, sizeof(Space)};
  *s = space_in(&p, r, i);
  return s;
}
static bool same_space(const Space *a, const Space *b) {
  return a == b || (a->level == b->level && a->editable == b->editable && same(a->id, b->id) && same(a->name, b->name) && same(a->face, b->face) &&
                    same_all(a->inside, a->inside_count, b->inside, b->inside_count));
}
static bool inside(const Space *s, const char *id) {
  for (int i = 0; i < s->inside_count; i++) if (!strcmp(s->inside[i], id)) return true;
  return false;
}
static const Space *space_with(const Space *s, const char *room, bool on) {   // takes over the hold on `s`
  if (inside(s, room) == on) return s;
  size_t n = (size_t)s->inside_count + on;
  Space *made = aza_snap_new(sizeof *made + n * sizeof(char *), NULL);
  *made = *s;
  const char **ids = (const char **)(made + 1);
  int to = 0;
  for (int i = 0; i < s->inside_count; i++) if (on || strcmp(s->inside[i], room)) ids[to++] = s->inside[i];
  if (on) ids[to++] = room, aza_snap_also(made, aza_snap_hold(room));
  made->inside = ids;
  made->inside_count = to;
  aza_snap_also(made, s);
  return made;
}
// The list is a tree, each before what is in it: those a space is in are the ones before it with less and less depth.
static void space_edit(const Space **all, int n, const SpaceEdit *e) {
  bool *holds = AZA_ARRAY(bool, (size_t)n + 1), *itself = AZA_ARRAY(bool, (size_t)n + 1);
  for (int i = 0; i < n; i++) if (!strcmp(all[i]->id, e->space)) {
    itself[i] = true;
    for (int k = i, level = all[i]->level + 1; k >= 0; k--) if (all[k]->level < level) holds[k] = true, level = all[k]->level;
  }
  for (int i = 0; i < n; i++) {
    bool on = holds[i];
    if (!e->adding) {
      on = inside(all[i], e->room);
      if (on && holds[i]) {                                   // out of it, unless another space in it has it too
        on = false;
        for (int k = i + 1; k < n && all[k]->level > all[i]->level; k++) on |= !holds[k] && !itself[k] && inside(all[k], e->room);
      }
    }
    all[i] = space_with(all[i], e->room, on);
  }
  free(holds), free(itself);
}

static int rank_of(const char *id) {
  for (int i = 0; i < R.rank_count; i++) if (!strcmp(R.rank[i], id)) return i;
  return INT32_MAX;
}
static void names_free(const char ***names, int *n) {
  for (int i = 0; i < *n; i++) let_go((*names)[i]);
  free(*names), *names = NULL, *n = 0;
}
static void top_make(void) {                                  // in your order; those that aren't in it as the engine has them
  const Space **top = aza_snap_new(((size_t)R.space_count + 1) * sizeof *top, NULL);
  int n = 0;
  for (int i = 0; i < R.space_count; i++) {
    if (R.spaces[i]->level) continue;
    int rank = rank_of(R.spaces[i]->id), at = n++;
    for (; at > 0 && rank_of(top[at - 1]->id) > rank; at--) top[at] = top[at - 1];
    top[at] = R.spaces[i];
  }
  bool other = n != R.top_count;
  for (int i = 0; i < n && !other; i++) other = !same(top[i]->id, R.top[i]->id);
  let_go(R.top);
  R.top = top, R.top_count = n;
  if (other) seen();
}
static void arrange(const char **ids, int n) {                // takes them over
  names_free(&R.rank, &R.rank_count);
  R.rank = ids, R.rank_count = n;
  top_make();
}
static const char **names_hold(const char *const *from, int n) {
  const char **to = AZA_ARRAY(const char *, (size_t)n + 1);
  for (int i = 0; i < n; i++) to[i] = aza_snap_hold(from[i]);
  return to;
}
static void spaces_make(void) {
  int n = (int)R.spaces_said.count;
  const Space **all = aza_snap_new(((size_t)n + 1) * sizeof *all, NULL);
  for (int i = 0; i < n; i++) all[i] = aza_snap_hold(R.spaces_said.items[i]);
  for (const SpaceEdit *e = R.space_edits; e; e = e->next) space_edit(all, n, e);
  for (int i = 0; i < n; i++) {
    bool may = false;
    for (int k = 0; k < R.editable_count && !may; k++) may = !strcmp(R.editable[k], all[i]->id);
    if (!may) continue;
    Space *s = aza_snap_new(sizeof *s, NULL);
    *s = *all[i];
    s->editable = true;
    aza_snap_also(s, all[i]);
    all[i] = s;
  }
  bool other = n != R.space_count;
  for (int i = 0; i < n && !other; i++) other = !same_space(all[i], R.spaces[i]);
  if (!other) {
    for (int i = 0; i < n; i++) aza_snap_drop(all[i]);
    aza_snap_drop(all);
    return;
  }
  for (int i = 0; i < R.space_count; i++) let_go(R.spaces[i]);
  let_go(R.spaces);
  R.spaces = all, R.space_count = n;
  free(R.counted), R.counted = AZA_ARRAY(Counted, (size_t)n + 1);
  free(R.parents), R.parents = NULL, R.parents_room = 0;
  R.shape++;
  seen();
  top_make();
}

static void editable_said(void *of, const char *problem, const AzaJson *answer) {
  if (!R.on || !account_is(of) || problem) return;
  names_free(&R.editable, &R.editable_count);
  R.editable = AZA_ARRAY(const char *, (answer ? answer->count : 0) + 1u);
  AZA_EACH(id, answer) if (aza_json_is(id, AZA_STRING)) R.editable[R.editable_count++] = text_new(id->text);
  spaces_make();
}
static const void *space_at(const Rows *r, uint32_t row, void *of) { return aza_snap_hold(((const Space **)of)[row]); }
static void spaces_said(void *of, RowsUpdate u, bool first) {
  AZA_LIST(struct { RowsChange change; const Space **made; }) parts = {};
  RowsChange c;
  while (rows_next(&u, &c)) {
    typeof(*parts.items) p = {c, AZA_ARRAY(const Space *, c.rows.count + 1)};
    for (uint32_t i = 0; i < c.rows.count; i++) p.made[i] = space_new(&c.rows, i);
    AZA_PUSH(&parts, p);
  }
  az_lock();
  if (R.on && account_is(of)) {
    if (first) rows_clear(&R.spaces_said, let_go);
    for (size_t k = 0; k < parts.count; k++) if (parts.items[k].change.view == 0) rows_apply(&R.spaces_said, &parts.items[k].change, space_at, let_go, parts.items[k].made);
    spaces_make();
    ask("editableSpaces", "", editable_said, of);
  }
  az_unlock();
  for (size_t k = 0; k < parts.count; k++) {
    for (uint32_t i = 0; i < parts.items[k].change.rows.count; i++) aza_snap_drop(parts.items[k].made[i]);
    free(parts.items[k].made);
  }
  free(parts.items);
}

int spaces(const Space *const **out) { *out = R.spaces; return R.space_count; }
int spaces_top(const Space *const **out) { *out = R.top; return R.top_count; }

const Space *space_of(const char *id) {
  if (!id || !R.space_count) return NULL;
  if (!R.parents) {
    size_t all = 0, room = 64;
    for (int i = 0; i < R.space_count; i++) all += (size_t)R.spaces[i]->inside_count;
    while (room < all * 2) room *= 2;
    R.parents = AZA_ARRAY(Parent, room);
    R.parents_room = room;
    for (int i = 0; i < R.space_count; i++) for (int k = 0; k < R.spaces[i]->inside_count; k++) {
      Parent p = {R.spaces[i]->inside[k], hash_of(R.spaces[i]->inside[k]), i};
      size_t at = p.hash & (room - 1);
      while (R.parents[at].id && (R.parents[at].hash != p.hash || strcmp(R.parents[at].id, p.id))) at = (at + 1) & (room - 1);
      if (!R.parents[at].id || R.spaces[R.parents[at].space]->level <= R.spaces[i]->level) R.parents[at] = p;
    }
  }
  uint64_t h = hash_of(id);
  for (size_t at = h & (R.parents_room - 1); R.parents[at].id; at = (at + 1) & (R.parents_room - 1)) {
    if (R.parents[at].hash == h && !strcmp(R.parents[at].id, id)) return R.spaces[R.parents[at].space];
  }
  return NULL;
}
void space_badge(const Space *s, int *mentions, int *chats) {
  Counted now = {.turn = R.badges}, *kept = NULL;
  for (int i = 0; i < R.space_count; i++) if (R.spaces[i] == s) { kept = &R.counted[i]; break; }
  if (kept && kept->turn == R.badges) now = *kept;
  else for (int i = 0; i < s->inside_count; i++) {
    const Entry *e = find(s->inside[i]);
    if (!e || e->hidden || e->shown->invite || e->shown->space) continue;
    if (e->badge.mention) now.mentions += e->badge.count;
    if (e->badge.count > 0 || e->badge.dot) now.chats++;
  }
  if (kept) *kept = now;
  *mentions = now.mentions, *chats = now.chats;
}

// ==== doing ========================================================================================

typedef struct { uint32_t account; uint64_t token; char *id, *word; Answered done; void *of; } Asked;
static Asked *asked(const char *id, uint64_t token) {
  Asked *a = AZA_NEW(Asked);
  *a = (Asked){.account = account_now(), .token = token, .id = aza_text(aza_str(id))};
  return a;
}
static bool asked_is(const Asked *a) { return a->account == account_now() && R.on; }
static void asked_free(Asked *a) { free(a->id), free(a->word), free(a); }

static uint64_t edit_put(Entry *e, EditKind kind, int to) {
  Edit *d = AZA_NEW(Edit), **end = &e->edits;
  *d = (Edit){.token = ++R.token, .kind = kind, .to = to};
  while (*end) end = &(*end)->next;
  *end = d;
  uint64_t token = d->token;
  show(e);
  publish();
  return token;
}
static void edit_take(const char *id, uint64_t token) {
  Entry *e = find(id);
  if (!e) return;
  for (Edit **at = &e->edits; *at; at = &(*at)->next) if ((*at)->token == token) {
    Edit *d = *at;
    *at = d->next;
    free(d);
    show(e);
    publish();
    return;
  }
}
static void edit_said(void *of, const char *problem, const AzaJson *answer) {
  Asked *a = of;
  if (asked_is(a)) {
    edit_take(a->id, a->token);
    if (problem) say_problem(problem);
  }
  asked_free(a);
}
static void edit(const char *id, EditKind kind, int to, const char *method, char *json) {
  Entry *e = find(id);
  if (e && R.on) {
    Asked *a = asked(id, edit_put(e, kind, to));
    ask_in_turn(a->id, method, json, edit_said, a);
  }
  free(json);
}
void room_tell(const char *id, Tells t) {
  static const char *const names[] = {"default", "all", "mentions", "mute"};
  edit(id, EDIT_TELLS, t, "setNotificationMode", json_of("{s:s,s:s}", "roomId", id, "mode", names[t]));
}
void room_read(const char *id) { edit(id, EDIT_READ, 0, "markRead", json_of("{s:s,s:b}", "roomId", id, "fully", true)); }
void room_unread(const char *id) { edit(id, EDIT_UNREAD, 0, "setMarkedUnread", json_of("{s:s,s:b}", "roomId", id, "unread", true)); }
void room_favourite(const char *id, bool on) { edit(id, EDIT_FAVOURITE, on, "setFavourite", json_of("{s:s,s:b}", "roomId", id, "favourite", on)); }
void room_low(const char *id, bool on) { edit(id, EDIT_LOW, on, "setLowPriority", json_of("{s:s,s:b}", "roomId", id, "lowPriority", on)); }

static void space_edit_take(uint64_t token) {
  for (SpaceEdit **at = &R.space_edits; *at; at = &(*at)->next) if ((*at)->token == token) {
    SpaceEdit *e = *at;
    *at = e->next;
    let_go(e->room), let_go(e->space);
    free(e);
    spaces_make();
    return;
  }
}
static void space_said(void *of, const char *problem, const AzaJson *answer) {
  Asked *a = of;
  if (asked_is(a)) {
    space_edit_take(a->token);
    if (problem) say_problem(problem);
    else az_say(a->word, NULL, NULL);
  }
  asked_free(a);
}
static void space_put(const char *id, const char *space, bool adding) {
  if (!R.on || !id || !space) return;
  const Space *s = space_by(space);
  SpaceEdit *e = AZA_NEW(SpaceEdit), **end = &R.space_edits;
  *e = (SpaceEdit){.token = ++R.token, .room = text_new(aza_str(id)), .space = text_new(aza_str(space)), .adding = adding};
  while (*end) end = &(*end)->next;
  *end = e;
  Asked *a = asked(id, e->token);
  AzaBuf word = {};
  aza_add_format(&word, "%s%s", adding ? "Moved to " : "Removed from ", s ? s->name : "the space");
  a->word = word.at;
  char *json = adding ? json_of("{s:s,s:s,s:b}", "roomId", id, "spaceId", space, "move", true) : json_of("{s:s,s:s}", "roomId", id, "spaceId", space);
  spaces_make();
  ask_in_turn(a->id, adding ? "addToSpace" : "removeFromSpace", json, space_said, a);
  free(json);
}
void room_to_space(const char *id, const char *space) { space_put(id, space, true); }
void room_from_space(const char *id, const char *space) { space_put(id, space, false); }

typedef struct { uint32_t account; const char **was; int count; } Moved;
static void moved(void *of, const char *problem, const AzaJson *answer) {
  Moved *m = of;
  if (m->account == account_now() && R.on) {
    if (--R.moving == 0) {                                    // the last of them: what the account has counts again
      if (R.rank_came) {
        const char **ids = R.rank_said;
        int n = R.rank_said_count;
        R.rank_said = NULL, R.rank_said_count = 0, R.rank_came = false;
        arrange(ids, n);
      } else if (problem) arrange(m->was, m->count), m->was = NULL, m->count = 0;
    }
    if (problem) say_problem(problem);
  }
  names_free(&m->was, &m->count);
  free(m);
}
void space_move(const char *id, const char *before) {
  if (!R.on || !id || (before && !strcmp(id, before))) return;
  const char **ids = AZA_ARRAY(const char *, (size_t)R.top_count + 1), *mine = NULL;
  int n = 0, at = -1;
  for (int i = 0; i < R.top_count; i++) {
    if (!strcmp(R.top[i]->id, id)) { mine = R.top[i]->id; continue; }
    if (before && !strcmp(R.top[i]->id, before)) at = n;
    ids[n++] = R.top[i]->id;
  }
  if (at < 0) at = n;
  if (mine) {
    memmove(ids + at + 1, ids + at, (size_t)(n - at) * sizeof *ids);
    ids[at] = mine, n++;
  }
  bool other = false;
  for (int i = 0; mine && i < n; i++) other |= strcmp(ids[i], R.top[i]->id) != 0;
  if (!other) { free(ids); return; }
  AzaBuf b = {};
  AzaJsonOut out = {.buf = &b};
  aza_json_open(&out);
  aza_json_key(&out, "type"), aza_json_put_text(&out, ORDER);
  aza_json_key(&out, "content"), aza_json_open(&out);
  aza_json_key(&out, "order"), aza_json_open_list(&out);
  for (int i = 0; i < n; i++) aza_json_put_text(&out, ids[i]), ids[i] = text_new(aza_str(ids[i]));
  aza_json_close_list(&out), aza_json_close(&out), aza_json_close(&out);
  Moved *m = AZA_NEW(Moved);
  *m = (Moved){account_now(), names_hold(R.rank, R.rank_count), R.rank_count};
  arrange(ids, n);
  R.moving++;
  ask_in_turn(ORDER, "setAccountData", b.at, moved, m);
  aza_free(&b);
}
static void settings_came(const AzaJson *s) {
  const AzaJson *order = aza_json_get(s, "spaceOrder");
  const char **ids = AZA_ARRAY(const char *, (order ? order->count : 0) + 1u);
  int n = 0;
  AZA_EACH(id, order) if (aza_json_is(id, AZA_STRING)) ids[n++] = text_new(id->text);
  if (R.moving) {
    names_free(&R.rank_said, &R.rank_said_count);
    R.rank_said = ids, R.rank_said_count = n, R.rank_came = true;
  } else if (same_all(ids, n, R.rank, R.rank_count)) names_free(&ids, &n);
  else arrange(ids, n);
}

void room_join(const char *id, Answered done, void *of) {
  char *json = json_of("{s:s}", "idOrAlias", id);
  if (done) ask("joinRoom", json, done, of);
  else ask_loudly("joinRoom", json);
  free(json);
}
static void left(void *of, const char *problem, const AzaJson *answer) {
  Asked *a = of;
  if (asked_is(a)) {
    edit_take(a->id, a->token);                               // the engine took it off its list before it answered; or it is back
    if (!problem) host_forget(a->id);
    else if (!a->done) say_problem(problem);
  }
  if (a->done) a->done(a->of, problem, answer);
  asked_free(a);
  busy(-1);
}
void room_leave(const char *id, Answered done, void *of) {
  Entry *e = find(id);
  bool invite = e && e->shown->invite;
  Asked *a = asked(id, e ? edit_put(e, EDIT_LEFT, 0) : 0);
  a->done = done, a->of = of;
  char *json = json_text(id);
  busy(1);
  ask(invite ? "rejectInvite" : "leaveRoom", json, left, a);
  free(json);
}

// ---- the share sheet knows who you write to: which chat, never what was said. iOS picks the ones it shows, and it stays on this phone.

typedef struct { uint32_t account; char *id, *name, *face, *path; bool dm; ChatBytes *bytes; } Wrote;
static void faces_folder(char *out, size_t size) {
  const char *tmp = getenv("TMPDIR");
  snprintf(out, size, "%s/chat-faces", tmp ? tmp : "/tmp");
}
static void wrote_tell(Wrote *w, const char *path) {
  az_lock();
  if (w->account == account_now() && R.on) host_suggest(w->id, w->name, path, w->dm);
  az_unlock();
  chat_bytes_drop(w->bytes);
  free(w->id), free(w->name), free(w->face), free(w->path), free(w);
}
static void face_write(void *of) {
  Wrote *w = of;
  bool ok = aza_write_file(w->path, aza_bytes(chat_bytes_at(w->bytes), chat_bytes_length(w->bytes)), NULL);
  wrote_tell(w, ok ? w->path : NULL);
}
static void face_came(void *of, const char *problem, ChatBytes *bytes, const char *kind) {
  Wrote *w = of;
  if (problem || !bytes) { wrote_tell(w, NULL); return; }
  w->bytes = chat_bytes_hold(bytes);
  run_aside(face_write, w);
}
static void face_look(void *of) {
  Wrote *w = of;
  char folder[768];
  faces_folder(folder, sizeof folder);
  aza_make_folders(folder, NULL);
  AzaBuf path = {};
  aza_add_format(&path, "%s/%016llx", folder, (unsigned long long)hash_of(w->face));
  w->path = path.at;
  if (aza_exists(w->path)) wrote_tell(w, w->path);
  else ask_media(w->face, 256, false, false, face_came, w);
}
void room_wrote(const char *id) {
  const Chat *c = room(id);
  if (!c || !R.on) return;
  Wrote *w = AZA_NEW(Wrote);
  *w = (Wrote){.account = account_now(), .id = aza_text(aza_str(c->id)), .name = aza_text(aza_str(c->name)), .face = aza_text(aza_str(c->face)), .dm = c->dm};
  if (w->face) run_aside(face_look, w);
  else host_suggest(w->id, w->name, NULL, w->dm), free(w->id), free(w->name), free(w);
}
static void faces_go(void *of) {
  char folder[768];
  faces_folder(folder, sizeof folder);
  aza_remove_tree(folder);
}

// ==== an account comes and goes ====================================================================

static void opened(void) {
  R.on = true;
  R.follows[0] = follow("rooms", rooms_said, account_of(account_now()));
  R.follows[1] = follow("spaces", spaces_said, account_of(account_now()));
}
static void ended(void) {
  R.on = false;
  for (int i = 0; i < 2; i++) unfollow_soon(R.follows[i]), R.follows[i] = NULL;
  rows_clear(&R.order, entry_leaves);
  for (size_t i = 0; i < R.going.count; i++) entry_free(R.going.items[i]);
  R.going.count = 0;
  for (int i = 0; i < LISTS; i++) let_go(R.lists[i].space), let_go(R.lists[i].rooms), R.lists[i] = (List){};
  rows_clear(&R.spaces_said, let_go);
  while (R.space_edits) {
    SpaceEdit *e = R.space_edits;
    R.space_edits = e->next;
    let_go(e->room), let_go(e->space);
    free(e);
  }
  names_free(&R.editable, &R.editable_count);
  names_free(&R.rank, &R.rank_count);
  names_free(&R.rank_said, &R.rank_said_count);
  R.moving = 0;
  R.rank_came = R.loaded = false;
  spaces_make();
  R.shape++, R.badges++;
  publish();
  R.badged = -1;                                              // the next account's is said whatever it is
  if (!you_keeps()) host_forget(NULL), run_aside(faces_go, NULL);
  seen();
}
void rooms_start(void) {
  when_open(opened);
  when_ended(ended);
  when_settings(settings_came);
}
