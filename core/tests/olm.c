// Our ratchets against the Rust library's: conversations between one of theirs and one of ours, out of order, lost, twice and damaged; and what we make
// of a session of theirs that we took over, message by message, beside what they do.

#include "../base64.h"
#include "../engine.h"
#include "../olm.h"
#include "../pickle.h"
#include "oracle.h"

typedef struct { Dice d; uint64_t world; AzaArena arena; size_t checks; bool bad; } Case;

static const AzaJson *asks(Case *c, const char *what, const char *format, ...) {
  AzaBuf b = {0};
  aza_add_format(&b, "{\"world\":%llu,\"do\":\"%s\"", (unsigned long long)c->world, what);
  va_list args;
  va_start(args, format), aza_add_vformat(&b, format, args), va_end(args);
  aza_add_byte(&b, '}');
  char *out;
  size_t length;
  const AzaJson *v = NULL;
  if (oracle("keys", 4, b.at, b.length, &out, &length)) v = aza_json_read(&c->arena, aza_put_str(&c->arena, aza_bytes(out, length)), NULL), oracle_free(out, length);
  else c->bad = true, printf("Rust broke on %s\n", b.at);
  aza_free(&b);
  return v;
}
#define IS(what, that) do { c->checks++; if (!(that)) { if (!c->bad) printf("world %llu, %s:%d: %s\n", (unsigned long long)c->world, __FILE__, __LINE__, what); c->bad = true; return; } } while (0)

static AzaStr b64(Case *c, const void *at, size_t n) { return base64_of(&c->arena, at, n); }
static AzaStr some_text(Case *c) {
  size_t n = chance(&c->d, 8) ? 0 : below(&c->d, chance(&c->d, 8) ? 3000 : 70);
  char *t = aza_put(&c->arena, n + 1);
  for (size_t i = 0; i < n; i++) t[i] = (char)('a' + below(&c->d, 26));
  return (AzaStr){t, n};
}
static void damage(Case *c, AzaBuf *b) {
  if (!b->length) return;
  if (chance(&c->d, 4)) b->length = below(&c->d, b->length);
  else b->at[below(&c->d, chance(&c->d, 3) && b->length > 50 ? 50 : b->length)] ^= (char)(1 << below(&c->d, 8));
}
static bool text_or_null(const AzaJson *v, bool ours, const AzaBuf *plain) {
  AzaStr theirs = aza_json_str(v);
  return ours ? theirs.at && aza_same(theirs, aza_all(plain)) : !theirs.at;
}

typedef struct { bool pre_key, sealed_here; AzaBuf bytes; AzaStr said; } Post;

static bool open_here(Olm *s, const Post *m, AzaBuf *plain) {
  OlmMessage one;
  OlmPreKey first;
  if (m->pre_key) return olm_read_pre_key(aza_all(&m->bytes), &first) && olm_open(s, &first.message, plain);
  return olm_read(aza_all(&m->bytes), &one) && olm_open(s, &one, plain);
}

static void olm_talk(Case *c) {
  Pair ours, one_time[1];
  pair_curve(&ours), pair_curve(one_time);
  const AzaJson *them = asks(c, "account", "");
  uint8_t theirs[32], theirs_once[32];
  IS("their keys read", them && base64_exactly(str_at(them, "curve"), theirs, 32) && base64_exactly(aza_json_str(aza_json_at(aza_json_get(them, "keys"), below(&c->d, 5))), theirs_once, 32));
  Olm here = {0}, shadow = {0};
  int there = -1;
  bool begun_here = chance(&c->d, 2), have_here = false, shadowed = false;
  if (begun_here) {
    IS("begins", olm_begin(&here, &ours, theirs, theirs_once));
    have_here = true;
  } else {
    const AzaJson *v = asks(c, "begin", ",\"n\":0,\"identity\":\"%s\",\"one_time\":\"%s\"", b64(c, ours.public, 32).at, b64(c, one_time->public, 32).at);
    IS("they begin", aza_json_is(v, AZA_LISTED));
    there = (int)aza_json_int(aza_json_at(v, 0), -1);
  }
  AZA_LIST(Post) on_the_way = {0};
  size_t steps = 4 + below(&c->d, 60), burst = chance(&c->d, 16) ? 2100 : 1;
  for (size_t step = 0; step < steps && !c->bad; step++) {
    AzaBuf plain = {0};
    if (chance(&c->d, 2) || !on_the_way.count) {  // somebody says something
      Post m = {.said = some_text(c)};
      bool from_here = have_here && (there < 0 || chance(&c->d, 2));
      size_t times = chance(&c->d, 20) ? 1 + below(&c->d, burst > 1 ? burst : 60) : 1;
      for (size_t i = 0; i < times; i++) {
        aza_clear(&m.bytes);
        if (from_here) IS("seals", olm_seal(&here, m.said, &m.bytes, &m.pre_key));
        else {
          const AzaJson *v = asks(c, "seal", ",\"n\":%d,\"text\":\"%s\"", there, m.said.at);
          IS("they seal", base64_read(&m.bytes, aza_json_str(aza_json_at(v, 1))));
          m.pre_key = aza_json_int(aza_json_at(v, 0), 1) == 0;
          shadowed = false;  // theirs may have drawn a key of its own that ours can't know
        }
      }
      m.sealed_here = from_here;
      AZA_PUSH(&on_the_way, m);
    } else {
      size_t at = chance(&c->d, 3) ? below(&c->d, on_the_way.count) : 0;
      Post *m = &on_the_way.items[at];
      bool again = chance(&c->d, 6), hurt = chance(&c->d, 8);
      Post one = {.pre_key = m->pre_key, .sealed_here = m->sealed_here, .said = m->said};
      aza_add(&one.bytes, aza_all(&m->bytes));
      if (hurt) damage(c, &one.bytes);
      if (!one.sealed_here) {  // to us
        bool good;
        if (!have_here) {
          OlmPreKey first;
          good = one.pre_key && olm_read_pre_key(aza_all(&one.bytes), &first) && !memcmp(first.identity, theirs, 32) && !memcmp(first.one_time, one_time->public, 32) && olm_accept(&here, &ours, one_time, &first, &plain);
          have_here = good;
        } else good = open_here(&here, &one, &plain);
        IS("what's opened is what was said", !good || aza_same(aza_all(&plain), one.said));
        IS("the first of theirs opens", hurt || good || have_here || burst > 1);
      } else if (there < 0) {
        const AzaJson *v = one.pre_key ? asks(c, "accept", ",\"n\":0,\"identity\":\"%s\",\"message\":\"%s\"", b64(c, ours.public, 32).at, b64(c, one.bytes.at, one.bytes.length).at) : NULL;
        if (aza_json_is(v, AZA_LISTED)) {
          there = (int)aza_json_int(aza_json_at(v, 0), -1);
          IS("they read what we said", aza_same(aza_json_str(aza_json_at(v, 2)), one.said));
          IS("a session has one id", hurt || aza_same(aza_json_str(aza_json_at(v, 1)), olm_id(&c->arena, here.identity, here.base, here.one_time)));
        } else IS("they take our first", hurt);
      } else {
        if (!shadowed && chance(&c->d, 3)) { IS("their session reads", pickle_olm(asks(c, "pickle", ",\"n\":%d", there), &shadow)); shadowed = true; }
        const AzaJson *v = asks(c, "open", ",\"n\":%d,\"kind\":%d,\"message\":\"%s\"", there, one.pre_key ? 0 : 1, one.bytes.length ? b64(c, one.bytes.at, one.bytes.length).at : "");
        if (shadowed) {
          Olm before = shadow;
          bool drew = !shadow.active, good = open_here(&shadow, &one, &plain);
          // Opening the first of a new chain draws a key where theirs was idle: what comes of that differs, whether it opens doesn't.
          IS("a session taken over opens the same", text_or_null(v, good, &plain));
          if (drew && shadow.active != before.active) shadowed = false;
          AzaBuf kept = {0};
          olm_pack(&kept, &shadow);
          Olm back;
          AzaBuf twice = {0};
          bool reads = olm_unpack(aza_all(&kept), &back);
          olm_pack(&twice, &back);
          IS("kept and read again it's the same", reads && aza_same(aza_all(&kept), aza_all(&twice)));
          aza_free(&kept), aza_free(&twice);
        }
        IS("they read us right", !aza_json_str(v).at || aza_same(aza_json_str(v), one.said));
      }
      if (!again) aza_free(&m->bytes), memmove(m, m + 1, (--on_the_way.count - at) * sizeof *m);
      aza_free(&one.bytes);
    }
    aza_free(&plain);
  }
  for (size_t i = 0; i < on_the_way.count; i++) aza_free(&on_the_way.items[i].bytes);
  free(on_the_way.items);
}

static void group_talk(Case *c) {
  AzaBuf bytes = {0}, plain = {0};
  // Theirs, read here.
  const AzaJson *v = asks(c, "group", "");
  int64_t out = aza_json_int(aza_json_at(v, 0), -1);
  size_t before = chance(&c->d, 4) ? below(&c->d, 600) : below(&c->d, 4);
  for (size_t i = 0; i < before; i++) asks(c, "group_seal", ",\"n\":%lld,\"text\":\"x\"", (long long)out);
  AzaStr key = aza_json_str(asks(c, "group_key", ",\"n\":%lld", (long long)out));
  GroupIn here, taken;
  IS("their key reads", base64_read(&bytes, key) && group_in(&here, aza_all(&bytes)));
  IS("and has their id", aza_same(b64(c, here.signer, 32), aza_json_str(aza_json_at(v, 1))));
  int64_t in = aza_json_int(asks(c, "group_in", ",\"key\":\"%s\"", key.at), -1);
  if (chance(&c->d, 4)) {
    damage(c, &bytes);
    GroupIn bad;
    bool good = group_in(&bad, aza_all(&bytes));
    IS("a damaged key is no key to either", good == aza_json_is(asks(c, "group_in", ",\"key\":\"%s\"", bytes.length ? b64(c, bytes.at, bytes.length).at : ""), AZA_NUMBER));
  }
  IS("a kept one reads", pickle_group(asks(c, "group_pickle", ",\"n\":%lld", (long long)in), &taken) && !memcmp(&taken.first, &here.first, sizeof taken.first));
  AZA_LIST(AzaStr) sealed = {0};
  size_t count = 2 + below(&c->d, chance(&c->d, 6) ? 300 : 12);
  for (size_t i = 0; i < count; i++) AZA_PUSH(&sealed, aza_json_str(asks(c, "group_seal", ",\"n\":%lld,\"text\":\"%s\"", (long long)out, some_text(c).at)));
  for (int i = 0; i < 24; i++) {
    aza_clear(&bytes), aza_clear(&plain);
    base64_read(&bytes, sealed.items[below(&c->d, sealed.count)]);
    if (chance(&c->d, 4)) damage(c, &bytes);
    uint32_t index;
    bool good = group_open(&here, aza_all(&bytes), &plain, &index) == GROUP_OPENED;
    const AzaJson *theirs = asks(c, "group_open", ",\"n\":%lld,\"message\":\"%s\"", (long long)in, bytes.length ? b64(c, bytes.at, bytes.length).at : "");
    IS("both open it, or neither", good == aza_json_is(theirs, AZA_LISTED));
    IS("to the same", !good || (aza_same(aza_json_str(aza_json_at(theirs, 0)), aza_all(&plain)) && aza_json_int(aza_json_at(theirs, 1), -1) == index));
  }
  free(sealed.items);
  // From further on.
  uint32_t later = here.first.index + (uint32_t)below(&c->d, chance(&c->d, 4) ? 1u << 26 : 3000);
  AzaStr exported = aza_json_str(asks(c, "group_export", ",\"n\":%lld,\"at\":%u", (long long)in, later));
  Ratchet r = here.first;
  uint8_t ours[GROUP_EXPORT];
  if (r.index != later) ratchet_to(&r, later);
  group_export(&r, here.signer, ours);
  IS("a ratchet goes the same way", aza_same(b64(c, ours, sizeof ours), exported));
  GroupIn from_later;
  aza_clear(&bytes), base64_read(&bytes, exported);
  IS("it reads", group_in(&from_later, aza_all(&bytes)));
  int64_t other = aza_json_int(asks(c, "group_in", ",\"exported\":true,\"key\":\"%s\"", exported.at), -1);
  bool swap = chance(&c->d, 2);
  GroupIn a = here, b = from_later;
  if (chance(&c->d, 4)) {
    b.first.bytes[below(&c->d, 128)] ^= 1, b.latest = b.first, group_export(&b.first, b.signer, ours);
    other = aza_json_int(asks(c, "group_in", ",\"exported\":true,\"key\":\"%s\"", b64(c, ours, sizeof ours).at), -1);
  }
  IS("either is better, or neither", (int64_t)group_compare(swap ? &b : &a, swap ? &a : &b) == aza_json_int(asks(c, "group_compare", ",\"n\":%lld,\"with\":%lld", (long long)(swap ? other : in), (long long)(swap ? in : other)), -1));

  // Ours, read there.
  GroupOut mine;
  uint8_t shared[GROUP_KEY];
  group_new(&mine);
  for (size_t i = below(&c->d, 5); i; i--) aza_clear(&bytes), group_seal(&mine, S("before"), &bytes);
  group_key(&mine, shared);
  in = aza_json_int(asks(c, "group_in", ",\"key\":\"%s\"", b64(c, shared, sizeof shared).at), -1);
  IS("they take our key", in >= 0);
  for (int i = 0; i < 4; i++) {
    AzaStr said = some_text(c);
    aza_clear(&bytes), group_seal(&mine, said, &bytes);
    IS("they read our chat", aza_same(aza_json_str(aza_json_at(asks(c, "group_open", ",\"n\":%lld,\"message\":\"%s\"", (long long)in, b64(c, bytes.at, bytes.length).at), 0)), said));
  }
  aza_free(&bytes), aza_free(&plain);
}

static void boxes(Case *c) {
  Pair p;
  uint8_t ephemeral[32], mac[8];
  AzaBuf sealed = {0}, plain = {0};
  AzaStr said = some_text(c);
  pair_curve(&p);
  const AzaJson *v = asks(c, "box_seal", ",\"key\":\"%s\",\"text\":\"%s\"", b64(c, p.public, 32).at, said.at);
  AzaBuf m = {0};
  IS("reads", base64_exactly(aza_json_str(aza_json_at(v, 0)), ephemeral, 32) && base64_read(&m, aza_json_str(aza_json_at(v, 1))) && base64_read(&sealed, aza_json_str(aza_json_at(v, 2))));
  IS("their box opens", box_open(&p, ephemeral, aza_all(&m), aza_all(&sealed), &plain) && aza_same(aza_all(&plain), said));
  aza_clear(&sealed);
  IS("seals", box_seal(p.public, said, ephemeral, mac, &sealed));
  if (chance(&c->d, 3)) damage(c, &sealed);
  if (chance(&c->d, 5)) mac[below(&c->d, 8)] ^= 4;
  aza_clear(&plain);
  bool good = box_open(&p, ephemeral, aza_bytes(mac, 8), aza_all(&sealed), &plain);
  v = asks(c, "box_open", ",\"secret\":\"%s\",\"ephemeral\":\"%s\",\"mac\":\"%s\",\"sealed\":\"%s\"", b64(c, p.secret, 32).at, b64(c, ephemeral, 32).at, b64(c, mac, 8).at, sealed.length ? b64(c, sealed.at, sealed.length).at : "");
  IS("ours opens there, or neither", text_or_null(v, good, &plain) || (good && !aza_is_utf8(aza_all(&plain))));
  aza_free(&sealed), aza_free(&plain), aza_free(&m);
}

static _Atomic size_t next, checks, wrong;
static size_t cases = 4096;
static void *thread(void *of) {
  (void)of;
  for (size_t i; (i = atomic_fetch_add(&next, 1)) < cases && wrong < 4;) {
    Case one = {.d = {i * 0x2545f4914f6cdd1d + 11}, .world = i}, *c = &one;
    (i % 8 < 5 ? olm_talk : i % 8 < 7 ? group_talk : boxes)(c);
    asks(c, "end", "");
    checks += c->checks, wrong += c->bad;
    aza_arena_free(&c->arena);
  }
  return NULL;
}
int main(int argc, char **argv) {
  if (argc > 1) cases = strtoul(argv[1], NULL, 10);
  pthread_t t[8];
  pthread_attr_t big;
  pthread_attr_init(&big), pthread_attr_setstacksize(&big, 1 << 23);
  for (int i = 0; i < 8; i++) pthread_create(&t[i], &big, thread, NULL);
  for (int i = 0; i < 8; i++) pthread_join(t[i], NULL);
  printf("olm: %zu cases, %zu checks, %zu wrong\n", cases, (size_t)checks, (size_t)wrong);
  return wrong != 0;
}
