#include "runs.h"

#include <stdlib.h>

int runs_gap(const Room *r) {
  for (size_t i = r->chunks.count; i-- > 0;) if (r->chunks.items[i].back.at) return (int)i;
  return -1;
}

int64_t runs_shown_from(const Room *r) {
  int i = runs_gap(r);
  return r->chunks.count ? r->chunks.items[i < 0 ? 0 : i].lo : INT64_MIN;
}

bool runs_complete(const Room *r) { return r->chunks.count && runs_gap(r) < 0; }

static void set_back(Chunk *c, AzaStr back) {
  AzaStr was = c->back;
  c->back = (AzaStr){aza_text(back), back.length};
  free((char *)was.at);
}

static size_t new_run(Room *r, AzaStr back) {
  int64_t id = r->chunks.count ? r->chunks.items[r->chunks.count - 1].id + 1 : 1, middle = id << 32 | (int64_t)1 << 31;
  AZA_PUSH(&r->chunks, ((Chunk){.id = id, .lo = middle, .hi = middle}));
  set_back(&r->chunks.items[r->chunks.count - 1], back);
  return r->chunks.count - 1;
}

static int run_of(const Room *r, int64_t seq) {
  for (size_t i = 0; i < r->chunks.count; i++) if (r->chunks.items[i].id == seq >> 32) return (int)i;
  return -1;
}

// The first of each id counts, also where a page repeats itself.
static bool first_seen(Map *seen, Placed *e) {
  e->placed = NOWHERE;
  if (!e->id.at || map_has(seen, e->id)) return false;
  map_put(seen, e->id, NULL);
  return true;
}

void runs_sync(Room *r, Placed *events, size_t count, bool limited, AzaStr back, const Map *known) {
  Map seen = {0};
  Placed **fresh = AZA_ARRAY(Placed *, count + 1);  // new ones, until it's known where they go
  size_t news = 0;
  int last = -1;
  int64_t tail = 0;
  for (size_t n = 0; n < count; n++) {
    if (!first_seen(&seen, &events[n])) continue;
    const int64_t *is = map_get(known, events[n].id);
    if (!is) { fresh[news++] = &events[n]; continue; }
    int i = run_of(r, *is);
    if (i < 0) continue;
    Chunk *c = &r->chunks.items[i];
    // New events before a stored run are its history. One known from before that means the sync itself closes the gap, even without a token.
    if (*is == c->lo) {
      if (last >= 0) { if (last < i) set_back(c, AZA_NONE); }
      else if (news && back.at) set_back(c, back);
      c->lo -= (int64_t)news;
      for (size_t k = 0; k < news; k++) fresh[k]->seq = c->lo + (int64_t)k, fresh[k]->placed = EARLIER;
    }
    news = 0, last = i, tail = *is;
  }
  size_t at = r->chunks.count ? r->chunks.count - 1 : 0;
  if (last >= 0) { if (r->chunks.items[last].hi == tail + 1) at = (size_t)last; }  // else the server reordered them: after them all
  else if (r->chunks.count && r->chunks.items[at].lo == r->chunks.items[at].hi) { if (!r->chunks.items[at].back.at) set_back(&r->chunks.items[at], back); }
  else if (!r->chunks.count || limited) at = new_run(r, back);
  for (size_t k = 0; k < news; k++) fresh[k]->seq = r->chunks.items[at].hi++, fresh[k]->placed = NEWER;
  free(fresh), map_free(&seen, NULL);
}

void runs_back(Room *r, size_t i, Placed *events, size_t count, AzaStr back, const Map *known) {
  if (!r->chunks.count) new_run(r, AZA_NONE);
  Map seen = {0};
  bool met = false;
  for (size_t n = 0; n < count; n++) {
    if (!first_seen(&seen, &events[n]) || met) continue;
    const int64_t *is = map_get(known, events[n].id);
    int j = is ? run_of(r, *is) : -1;
    if (j >= 0 && (size_t)j < i) {  // the run before: nothing is missing in between
      for (size_t k = (size_t)j + 1; k <= i; k++) set_back(&r->chunks.items[k], AZA_NONE);
      met = true;
    } else if (!is) events[n].seq = --r->chunks.items[i].lo, events[n].placed = EARLIER;
  }
  if (!met) set_back(&r->chunks.items[i], back);
  map_free(&seen, NULL);
}
