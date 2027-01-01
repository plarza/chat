#include "media.h"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <unistd.h>

#include "../.deps/std/c/base/snap.h"
#include "seal.h"

enum { UPLOAD_MS = 600000, DOWNLOAD_MS = 120000 };

void media_free(Media *m) { aza_free(&m->bytes), free(m->type), *m = (Media){0}; }

static bool address_of(AzaArena *arena, AzaStr mxc, uint32_t side, bool animated, AzaStr *out, Problem *p) {
  AzaStr rest = aza_starts(mxc, S("mxc://")) ? aza_from(mxc, 6) : AZA_NONE, server = aza_split(&rest, S("/"));
  if (!server.length || !rest.length || aza_find(rest, S("/")) >= 0) return problem(p, INVALID, "Not an mxc:// URI");
  *out = side ? net_path(arena, "/_matrix/client/v1/media/thumbnail/%s/%s?width=%d&height=%d&method=scale", server, rest, (int)side, (int)side) : net_path(arena, "/_matrix/client/v1/media/download/%s/%s", server, rest);
  if (side && animated) *out = CAT(arena, *out, S("&animated=true"));
  return true;
}

static const AzaJson *source_json(AzaArena *arena, AzaStr source) {
  const AzaJson *v = aza_json_read(arena, source, NULL);
  return aza_json_is(v, AZA_OBJECT) ? v : json_with(arena, NULL, "url", json_str(arena, source));
}

// A server that fetches it from another may take a few tries.
static bool stumbles(const Problem *p, uint32_t tries) { return (tries < 6 && p->is == SERVER && p->status >= 502 && p->status <= 504) || (tries < 2 && p->is == NO_NETWORK); }

static bool download(Engine *e, AzaStr path, AzaCancel *cancel, Media *out, Problem *p) {
  bool good = false;
  AWAY(e) for (uint32_t tries = 0;; tries++) {
    Problem said = {0};
    AzaAnswer answer;
    good = net_send(e->net, &(Call){.path = path, .timeout_ms = DOWNLOAD_MS, .cancel = cancel}, &answer, &said);
    if (good) out->bytes = answer.body, answer.body = (AzaBuf){0}, out->type = aza_text(aza_str(aza_header(&answer, "content-type")));
    aza_answer_free(&answer);
    if (!good && stumbles(&said, tries) && aza_sleep(cancel ? cancel : e->life, (300u << tries) + (uint32_t)aza_random_below(256))) { problem_free(&said); continue; }
    if (p && !p->is) *p = said;
    else problem_free(&said);
    break;
  }
  return good && !engine_over(e, p);
}

static bool from_here(Engine *e, AzaStr local, Media *out, Problem *p) {  // being sent
  bool small = aza_ends(local, S("#thumb"));
  if (small) local.length -= 6;
  for (size_t i = 0; i < e->sends.count; i++) {
    const Upload *u = e->sends.items[i]->upload;
    if (!u || !aza_same(u->local, local) || (small && !u->small.at)) continue;
    aza_add(&out->bytes, small ? u->small : u->bytes);
    out->type = aza_text(small ? u->small_type : u->type);
    return true;
  }
  return problem(p, INVALID, "That file has gone");
}

static bool media_small(Engine *e, AzaStr source, uint32_t side, AzaCancel *cancel, Media *out, Problem *p) {
  AzaArena arena = {0};
  const AzaJson *v = source_json(&arena, source), *file = aza_json_get(v, "file");
  AzaStr path, local = str_at(v, "local"), url = str_at(file ? file : v, "url");
  bool good = local.at ? from_here(e, local, out, p) : url.at ? address_of(&arena, url, file ? 0 : side & 0x7fffffff, side >> 31, &path, p) && download(e, path, cancel, out, p)
    : problem(p, INVALID, file ? "An encrypted file without a URL" : "No media there");
  if (good && file && !local.at) {
    Opener *o = opener_new(file, p);
    if (o) opener_open(o, (uint8_t *)out->bytes.at, out->bytes.length);
    good = o && opener_end(o, p);
    free(out->type), out->type = aza_text(str_at(file, "mimetype"));
  }
  if (!good) media_free(out);
  aza_arena_free(&arena);
  return good;
}

// What it is kept under: what it is, and not how the message that has it was written down, which is another way live than out of the store. With its keys, as
// whoever says the wrong ones of somebody's file mustn't have it kept wrong for the others.
static AzaStr kept_as(AzaArena *arena, const AzaJson *v, uint32_t side, bool animated) {
  const AzaJson *file = aza_json_get(v, "file");
  if (file) return CAT(arena, str_at(file, "url"), S(" "), str_at(aza_json_get(file, "key"), "k"), S(" "), str_at(file, "iv"), S(" "), str_at(aza_json_get(file, "hashes"), "sha256"));
  return side ? aza_put_format(arena, "%.*s %u%s", AZA_ARG(str_at(v, "url")), side, animated ? " moves" : "") : str_at(v, "url");
}
static bool kept_under(Engine *e, AzaArena *arena, AzaStr key, Media *out) {
  AzaStr bytes, type;
  if (!key.length || !archive_media(e->store, arena, key, &bytes, &type, NULL) || !bytes.at) return false;
  return aza_add(&out->bytes, bytes), out->type = aza_text(type), true;
}
// Without the turn.
static bool kept_here(Engine *e, AzaArena *arena, const AzaJson *v, AzaStr source, uint32_t side, bool animated, Media *out) {
  if (kept_under(e, arena, kept_as(arena, v, side, animated), out)) return true;
  // As it was kept until January 2027. Goes when nobody has any of that.
  AzaStr was = side ? aza_put_format(arena, "%.*s|Some((%u, %u, %s))", AZA_ARG(source), side, side, animated ? "true" : "false") : CAT(arena, source, S("|None"));
  if (kept_under(e, arena, was, out)) return true;
  static const uint32_t sizes[] = {128, 256, 320, 640, 1024};  // what the apps ask for: a larger one does
  for (size_t i = 0; side && i < sizeof sizes / sizeof *sizes; i++) if (sizes[i] > side && kept_under(e, arena, kept_as(arena, v, sizes[i], animated), out)) return true;
  // The whole of it does for a small one, but where that is to stand still and this may move.
  if (!side || !kept_under(e, arena, kept_as(arena, v, 0, false), out)) return false;
  if (animated || text_is(aza_str(out->type), "image/jpeg") || text_is(aza_str(out->type), "image/avif")) return true;
  return media_free(out), false;
}

// A file that went out from here, asked for by the name it had until then, as by who opened it meanwhile.
static const AzaJson *went_as(Engine *e, AzaArena *arena, const AzaJson *v) {
  AzaStr local = str_at(v, "local");
  const char *as = local.at ? map_get(&e->went, local) : NULL;
  return as ? aza_json_read(arena, aza_put_str(arena, aza_str(as)), NULL) : v;
}

// One fetches, and whoever wants the same meanwhile waits for it and has it out of the store.
static bool look(Engine *e, AzaStr source, uint32_t side, bool animated, bool again, bool keep, AzaCancel *cancel, Media *out, Problem *p) {
  AzaArena arena = {0};
  const AzaJson *was = source_json(&arena, source), *v = went_as(e, &arena, was);
  if (v != was) source = json_text(&arena, v);
  if (aza_json_get(v, "file")) side = 0;
  bool good = false, here = str_at(v, "local").at, mine = false;
  AzaStr key = here ? AZA_NONE : kept_as(&arena, v, side, animated);
  int waiting = 0;
  while (!here && !again) {
    AWAY(e) good = kept_here(e, &arena, v, source, side, animated, out);
    if (good || engine_over(e, p) || (cancel && aza_cancelled(cancel))) break;
    int *others = map_get(&e->looking, key);
    if (!others) { map_put(&e->looking, key, &waiting), mine = true; break; }
    ++*others;
    UNTIL(e, 1024, !map_has(&e->looking, key));               // asked again each second whether it's still wanted
    if (map_get(&e->looking, key) == others) --*others;
  }
  if (!good && !e->closed) {
    good = media_small(e, source, side | (uint32_t)(animated && side) << 31, cancel, out, p);
    if (good && !here && (keep || waiting)) AWAY(e) archive_keep_media(e->store, key, aza_all(&out->bytes), aza_str(out->type), NULL);
  }
  if (mine) map_take(&e->looking, key), engine_news(e);
  aza_arena_free(&arena);
  return good;
}
bool media_get(Engine *e, AzaStr source, uint32_t side, bool animated, bool again, AzaCancel *cancel, Media *out, Problem *p) { return look(e, source, side, animated, again, true, cancel, out, p); }
bool media_glance(Engine *e, AzaStr source, uint32_t side, Media *out, Problem *p) { return look(e, source, side, false, false, false, NULL, out, p); }

// ---- into a file

typedef struct { int file; Opener *opener; uint64_t so_far, length, skip; bool began, full; void (*got)(void *of, uint64_t so_far, uint64_t length); void *of; } Into;

static bool write_all(Into *t, const uint8_t *at, size_t length) {
  while (length) {
    ssize_t n = write(t->file, at, length);
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) { t->full = errno == ENOSPC || errno == EDQUOT; return false; }
    at += n, length -= (size_t)n;
  }
  return true;
}

static bool into_begin(void *of, int status, int64_t length) {
  Into *t = of;
  // A server that starts over sends again what's here.
  t->skip = status == 206 ? 0 : t->so_far;
  if (length >= 0) t->length = (uint64_t)length + (status == 206 ? t->so_far : 0);
  return true;
}
static bool into_piece(void *of, AzaStr piece) {
  Into *t = of;
  size_t over = t->skip < piece.length ? (size_t)t->skip : piece.length;
  t->skip -= over, piece = aza_from(piece, over);
  if (!piece.length) return true;
  uint8_t *copy = aza_alloc(piece.length);
  memcpy(copy, piece.at, piece.length);
  if (t->opener) opener_open(t->opener, copy, piece.length);
  bool good = write_all(t, copy, piece.length);
  free(copy);
  if (!good) return false;
  t->so_far += piece.length, t->began = true;
  t->got(t->of, t->so_far, t->length && t->length < t->so_far ? t->so_far : t->length);
  return true;
}

bool media_file(Engine *e, AzaStr source, const char *path, AzaCancel *cancel, void (*got)(void *of, uint64_t so_far, uint64_t length), void *of, Problem *p) {
  AzaArena arena = {0};
  const AzaJson *was = source_json(&arena, source), *v = went_as(e, &arena, was), *file = aza_json_get(v, "file");
  if (v != was) source = json_text(&arena, v);
  AzaStr url = str_at(file ? file : v, "url"), from = AZA_NONE;
  Into t = {.file = open(path, O_CREAT | O_WRONLY | O_TRUNC | O_CLOEXEC, 0600), .got = got, .of = of};
  bool good = t.file >= 0 || (errno == ENOSPC || errno == EDQUOT ? problem(p, FULL, "This device has no room left") : problem(p, STORE, "%s", strerror(errno)));
  Media kept = {0};
  if (good && str_at(v, "local").at) good = from_here(e, str_at(v, "local"), &kept, p);
  else if (good) {
    AWAY(e) kept_here(e, &arena, v, source, 0, false, &kept);
  }
  if (good && kept.bytes.length) {
    AWAY(e) good = write_all(&t, (const uint8_t *)kept.bytes.at, kept.bytes.length);
    if (good) AWAY(e) got(of, kept.bytes.length, kept.bytes.length);
    else problem(p, t.full ? FULL : STORE, "%s", t.full ? "This device has no room left" : "The file couldn't be written");
  } else if (good) {
    good = url.at ? address_of(&arena, url, 0, false, &from, p) : problem(p, INVALID, "No media there");
    good = good && (!file || (t.opener = opener_new(file, p)));
    if (good) AWAY(e) for (uint32_t tries = 0;; tries++) {
      Problem said = {0};
      AzaAnswer answer;
      t.began = false;
      good = net_send(e->net, &(Call){.path = from, .timeout_ms = 32000, .cancel = cancel, .from = t.so_far, .media = true, .begin = into_begin, .piece = into_piece, .context = &t}, &answer, &said);
      aza_answer_free(&answer);
      if (t.began) tries = 0;
      // (A body that was broken off counts as no answer.)
      if (good && t.length && t.so_far < t.length) good = problem(&said, NO_NETWORK, "Broken off");
      if (!good && tries < 3 && (said.is == NO_NETWORK || (said.is == SERVER && said.status >= 502 && said.status <= 504)) && aza_sleep(cancel ? cancel : e->life, 512u << tries)) { problem_free(&said); continue; }
      if (t.full) problem_free(&said), problem(&said, FULL, "This device has no room left");
      if (p && !p->is) *p = said;
      else problem_free(&said);
      break;
    }
    if (t.opener) good = opener_end(t.opener, good ? p : NULL) && good;
  }
  if (t.file >= 0) close(t.file);
  if (!good) unlink(path);
  media_free(&kept), aza_arena_free(&arena);
  return good && !engine_over(e, p);
}

// ---- out

typedef struct { Engine *e; const char *txn; uint64_t before, told; } Going;
static void say_sent(void *of, int64_t so_far) {
  Going *g = of;
  uint64_t done = g->before + (uint64_t)so_far;
  if (done < g->told + (1 << 15)) return;
  turn_take(g->e);
  Echo *echo = NULL;
  for (size_t i = 0; i < g->e->sends.count && !echo; i++) if (aza_same(g->e->sends.items[i]->txn, aza_str(g->txn))) echo = g->e->sends.items[i];
  if (echo && echo->upload && echo->upload->flow) echo->all = film_flow_so_far(echo->upload->flow) + echo->upload->small.length;   // it grows
  if (echo && echo->state == ECHO_SENDING) echo->done = done < echo->all ? done : echo->all, view_progress(g->e, echo);
  g->told = done;
  turn_give(g->e);
}

// What is still being made: read as it grows, sealed on the way.
typedef struct { FilmFlow *flow; size_t at; bool encrypted; Sealer sealer; Going *going; } Growing;
static bool nobody_wants(void *of) { return aza_cancelled(of); }
typedef struct { Growing g; AzaCancel *cancel; } Grows;
static int grows(void *of, AzaBuf *out, bool begins) {
  Grows *w = of;
  Growing *g = &w->g;
  if (begins) { g->at = 0; if (g->encrypted) sealer_begin(&g->sealer); }
  size_t from = out->length;
  int is = film_flow_next(g->flow, g->at, 1 << 16, out, nobody_wants, w->cancel);
  if (is <= 0) return is;
  g->at += out->length - from;
  if (g->encrypted) sealer_seal(&g->sealer, out->at + from, out->length - from);
  return 1;
}
static void flow_sent(void *of, int64_t so_far) { Grows *w = of; if (w->g.going) say_sent(w->g.going, so_far); }

static bool upload(Engine *e, AzaArena *arena, AzaStr bytes, Grows *made, AzaStr type, AzaStr name, Going *going, AzaCancel *cancel, AzaStr *address, Problem *p) {
  AzaStr path = S("/_matrix/media/v3/upload");
  if (name.at) path = CAT(arena, path, S("?filename="), net_path(arena, "%s", name));
  AzaStr kind = aza_put_str(arena, type);
  AzaAnswer answer;
  bool good;
  Call c = {.method = "POST", .path = path, .body = bytes, .type = kind.at, .timeout_ms = UPLOAD_MS, .cancel = cancel, .sent = going ? say_sent : NULL, .context = going};
  if (made) c.body = AZA_NONE, c.more = grows, c.sent = flow_sent, c.context = made;
  AWAY(e) good = net_send(e->net, &c, &answer, p);
  if (good) *address = str_at(aza_json_read(arena, aza_all(&answer.body), NULL), "content_uri"), good = address->at || problem(p, INVALID, "The server's answer had no URI");
  aza_answer_free(&answer);
  return good && !engine_over(e, p);
}

bool media_upload(Engine *e, AzaArena *arena, AzaStr bytes, AzaStr type, AzaStr *address, Problem *p) { return upload(e, arena, bytes, NULL, type, AZA_NONE, NULL, NULL, address, p); }

static bool put_up(Engine *e, AzaArena *arena, AzaStr bytes, AzaStr type, AzaStr name, bool encrypted, Going *going, AzaCancel *cancel, const AzaJson **out, Problem *p) {
  AzaStr address;
  if (!encrypted) return upload(e, arena, bytes, NULL, type, name, going, cancel, &address, p) && (*out = json_str(arena, address));
  AzaBuf sealed = {0};
  const AzaJson *keys;
  AWAY(e) file_seal(bytes, &sealed, arena, &keys);
  bool good = upload(e, arena, aza_all(&sealed), NULL, S("application/octet-stream"), AZA_NONE, going, cancel, &address, p);
  if (good) *out = json_with(arena, keys, "url", json_str(arena, address));
  aza_free(&sealed);
  return good;
}
// The same while it's being made. Its size is known once it's through.
static bool put_up_growing(Engine *e, AzaArena *arena, FilmFlow *flow, AzaStr type, AzaStr name, bool encrypted, Going *going, AzaCancel *cancel, const AzaJson **out, uint64_t *size, Problem *p) {
  Grows w = {.g = {.flow = flow, .encrypted = encrypted, .going = going}, .cancel = cancel};
  AzaStr address, all;
  uint8_t hash[32];
  if (encrypted) sealer_new(&w.g.sealer);
  bool good = upload(e, arena, AZA_NONE, &w, encrypted ? S("application/octet-stream") : type, encrypted ? AZA_NONE : name, going, cancel, &address, p);
  const AzaJson *keys = encrypted ? sealer_end(&w.g.sealer, good ? arena : NULL, hash) : NULL;
  if (!good) return false;
  if (!film_flow_whole(flow, &all) || w.g.at != all.length) return problem(p, INVALID, "The film broke off");
  *size = all.length, *out = encrypted ? json_with(arena, keys, "url", json_str(arena, address)) : json_str(arena, address);
  return true;
}

// What went out is here already: nobody who sent a picture waits for it to come back.
static void keep_sent(Engine *e, AzaArena *arena, const AzaJson *is, bool encrypted, AzaStr local, AzaStr bytes, AzaStr type) {
  if (!is || !bytes.length) return;
  const AzaJson *source = json_with(arena, NULL, encrypted ? "file" : "url", is);
  AWAY(e) archive_keep_media(e->store, kept_as(arena, source, 0, false), bytes, type, NULL);
  free(map_take(&e->went, local)), map_put(&e->went, local, aza_text(json_text(arena, source)));
}

bool media_send(Engine *e, AzaArena *arena, const Echo *echo, bool encrypted, const AzaJson **content, Problem *p) {
  const Upload *u = aza_snap_hold(echo->upload);
  Going going = {.e = e, .txn = aza_put_str(arena, echo->txn).at};
  const AzaJson *c = aza_json_read(arena, json_text(arena, echo->content), NULL), *small = NULL, *whole = NULL;
  bool good = !u->small.at || put_up(e, arena, u->small, u->small_type, AZA_NONE, encrypted, &going, u->cancel, &small, p);
  going.before = u->small.length;
  uint64_t size = 0;
  good = good && (u->flow ? put_up_growing(e, arena, u->flow, u->type, u->name, encrypted, &going, u->cancel, &whole, &size, p) : put_up(e, arena, u->bytes, u->type, u->name, encrypted, &going, u->cancel, &whole, p));
  if (good) {
    c = json_with(arena, c, encrypted ? "file" : "url", whole);
    if (u->flow) c = json_with(arena, c, "info", json_with(arena, aza_json_get(c, "info"), "size", aza_json_read(arena, aza_put_format(arena, "%llu", (unsigned long long)size), NULL)));
    if (small) c = json_with(arena, c, "info", json_with(arena, aza_json_get(c, "info"), encrypted ? "thumbnail_file" : "thumbnail_url", small));
    *content = c;
    keep_sent(e, arena, small, encrypted, CAT(arena, u->local, S("#thumb")), u->small, u->small_type);
    if (!u->flow) keep_sent(e, arena, whole, encrypted, u->local, u->bytes, u->type);
  }
  upload_drop(u);
  return good;
}
