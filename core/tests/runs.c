// A room's history as syncs and pages of it come in, against the Rust engine: the same events in the same places, the same gaps.
#include "../runs.h"
#include "oracle.h"

// A list of steps: ["sync", limited, back, ids…] or ["back", back, ids…] from the gap that's next.
static void make_runs(Dice *d, AzaBuf *arg) {
  AzaJsonOut o = {.buf = arg};
  aza_json_open_list(&o);
  size_t top = 1000, bottom = 1000;  // what the server has: numbers in order
  for (size_t n = 1 + below(d, 12); n--;) {
    bool sync = chance(d, 2) || top == bottom;
    aza_json_open_list(&o);
    aza_json_put_text(&o, sync ? "sync" : "back");
    if (sync) aza_json_put_bool(&o, chance(d, 2));
    if (chance(d, 4)) aza_json_put_null(&o); else { char t[8]; snprintf(t, sizeof t, "t%zu", below(d, 100)); aza_json_put_text(&o, t); }
    size_t at = sync ? top + below(d, 4) - (top > 4 ? below(d, 8) : 0) : bottom + below(d, 6);
    for (size_t k = below(d, 7); k--;) {
      char id[16];
      snprintf(id, sizeof id, "$%zu", at);
      if (chance(d, 32)) aza_json_put_null(&o); else aza_json_put_text(&o, id);
      if (chance(d, 12)) at -= below(d, 3); else if (sync) at++; else at--;
      if (at > top) top = at;
      if (at < bottom) bottom = at;
    }
    aza_json_close_list(&o);
  }
  aza_json_close_list(&o);
}

static void ours_runs(AzaBuf *out, const AzaJson *steps) {
  Room r = {0};
  Map known = {0};
  AzaJsonOut o = {.buf = out};
  aza_json_open_list(&o);
  AZA_EACH(step, steps) {
    bool sync = text_is(aza_json_str(step->first), "sync");
    const AzaJson *back = aza_json_at(step, sync ? 2 : 1);
    Placed events[8];
    size_t count = 0;
    for (const AzaJson *id = back->next; id; id = id->next) events[count++] = (Placed){.id = aza_json_str(id)};
    int gap = runs_gap(&r);
    if (sync) runs_sync(&r, events, count, aza_json_true(aza_json_at(step, 1)), aza_json_str(back), &known);
    else if (gap >= 0 || !r.chunks.count) runs_back(&r, gap < 0 ? 0 : (size_t)gap, events, count, aza_json_str(back), &known);
    else continue;
    aza_json_open_list(&o);
    for (int newer = 0; newer < 2; newer++) for (size_t i = 0; i < count; i++) if (events[i].placed == (newer ? NEWER : EARLIER)) {
      int64_t *seq = AZA_NEW(int64_t);
      *seq = events[i].seq;
      map_put(&known, events[i].id, seq);
      aza_json_open_list(&o), aza_json_put_str(&o, events[i].id), aza_json_put_int(&o, *seq), aza_json_put_bool(&o, newer), aza_json_close_list(&o);
    }
    for (size_t i = 0; i < r.chunks.count; i++) {
      const Chunk *c = &r.chunks.items[i];
      aza_json_open_list(&o), aza_json_put_int(&o, c->id), aza_json_put_int(&o, c->lo), aza_json_put_int(&o, c->hi), aza_json_put_str(&o, c->back), aza_json_close_list(&o);
    }
    aza_json_put_int(&o, runs_gap(&r)), aza_json_put_int(&o, runs_shown_from(&r)), aza_json_put_bool(&o, runs_complete(&r));
    aza_json_close_list(&o);
  }
  aza_json_close_list(&o);
  map_free(&known, free), room_free(&r);
}

int main(int count, char **args) {
  Match runs = {.name = "runs", .make = make_runs, .ours = ours_runs, .cases = count > 1 ? strtoull(args[1], NULL, 10) : 1 << 18};
  return !match(&runs);
}
