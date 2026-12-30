// What changed from one list to the next, against the Rust engine, byte for byte.
#include "../lists.h"
#include "oracle.h"

#include "../../.deps/protocol/c/base/snap.h"

static void make_diff(Dice *d, AzaBuf *arg) {
  struct { uint32_t id, n; } rows[64];
  size_t count = below(d, chance(d, 2) ? 8 : 48), next = 0;
  for (size_t i = 0; i < count; i++) rows[i].id = (uint32_t)next++, rows[i].n = (uint32_t)below(d, 4);
  AzaJsonOut o = {.buf = arg};
  aza_json_open(&o);
  for (int side = 0; side < 2; side++) {
    aza_json_key(&o, side ? "new" : "old"), aza_json_open_list(&o);
    for (size_t i = 0; i < count; i++) {
      char id[16];
      snprintf(id, sizeof id, "$%u", rows[i].id);
      aza_json_open_list(&o), aza_json_put_text(&o, id);
      if (rows[i].n) aza_json_put_int(&o, rows[i].n); else aza_json_put_null(&o);
      aza_json_close_list(&o);
    }
    aza_json_close_list(&o);
    if (chance(d, 32)) count = 0;
    for (size_t steps = below(d, 8); steps--;) {
      size_t at = below(d, count + 1), to;
      switch (below(d, 4)) {
        case 0:
          if (count == 64) break;
          memmove(rows + at + 1, rows + at, (count++ - at) * sizeof *rows);
          rows[at].id = (uint32_t)next++, rows[at].n = (uint32_t)below(d, 4);
          break;
        case 1: if (at < count) memmove(rows + at, rows + at + 1, (--count - at) * sizeof *rows); break;
        case 2:
          if (at >= count) break;
          to = below(d, count);
          typeof(rows[0]) one = rows[at];
          memmove(rows + at, rows + at + 1, (count - 1 - at) * sizeof *rows);
          memmove(rows + to + 1, rows + to, (count - 1 - to) * sizeof *rows);
          rows[to] = one;
          break;
        default: if (at < count) rows[at].n = (uint32_t)below(d, 4);
      }
    }
  }
  aza_json_close(&o);
}

static RowList list_of(const AzaJson *l) {
  RowList out = {0};
  AZA_EACH(r, l) {
    AzaStr id = aza_json_str(r->first);
    int64_t n = aza_json_int(aza_json_at(r, 1), 0);
    Cells c = {.columns = 3}, in = {.columns = 2};
    cells_text(&c, id);
    if (n) cells_int(&c, n); else cells_null(&c);
    for (int64_t i = n % 3; i > 0; i--) cells_text(&in, id), cells_text(&in, AZA_STR("é"));
    cells_list(&c, &in);
    AZA_PUSH(&out, row_new(id, &c));
  }
  return out;
}

static void ours_diff(AzaBuf *out, const AzaJson *arg) {
  RowList old = list_of(aza_json_get(arg, "old")), new = list_of(aza_json_get(arg, "new"));
  Changes u = {0};
  changes_begin(&u, false);
  changes_add(&u, 0, 3, &old, &new);
  aza_add(out, aza_all(&u.bytes));
  aza_free(&u.bytes);
  row_list_free(&old), row_list_free(&new);
}

int main(int count, char **args) {
  Match diff = {.name = "diff", .make = make_diff, .ours = ours_diff, .cases = count > 1 ? strtoull(args[1], NULL, 10) : 1 << 18};
  return !match(&diff);
}
