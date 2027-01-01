// An account from the moment its store opens until its last file is closed. The app has one that's live; its notification extension opens the same
// store beside it to read one message.

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "../.deps/std/c/base/snap.h"
#include "engine.h"
#include "pack.h"
#include "signin.h"

enum { MOST_THREADS = 64, MOMENT_MS = 64 };

// ---- its session

static const Session *stored_session(void *of, Problem *p) {
  AzaArena arena = {0};
  AzaStr bytes;
  AzaError error = {0};
  const Session *s = NULL;
  if (!archive_meta(((Engine *)of)->store, &arena, "session", &bytes, &error)) problem_of(p, &error);
  else if (bytes.at) s = session_unpack(bytes);
  aza_arena_free(&arena);
  return s;
}
static bool save_session(void *of, const Session *s, Problem *p) {
  AzaBuf v = {0};
  session_pack(&v, s);
  Batch *b = batch_new();
  batch_meta(b, "session", &v);
  AzaError error = {0};
  return archive_commit(((Engine *)of)->store, b, true, &error) || problem_of(p, &error);
}

// ---- opening. Nobody else has it yet: it needs no turn.

static void take_room(void *of, Room *r) {
  Engine *e = of;
  Chat *c = AZA_NEW(Chat);
  c->rec = *r, *r = (Room){0}, c->floor = INT64_MAX;
  list_read(c);
  map_put(&e->chats, c->rec.id, c);
}

static bool read_account(Engine *e, bool live, Problem *p) {
  AzaArena arena = {0};
  AzaStr sync, data, profile = AZA_NONE;
  AzaError error = {0};
  bool good = archive_meta(e->store, &arena, "sync", &sync, &error) && archive_meta(e->store, &arena, "account", &data, &error);
  if (good && live) good = archive_meta(e->store, &arena, "profile", &profile, &error) && archive_rooms(e->store, take_room, e, &error);
  if (good) {
    const AzaJson *s = sync.at ? unpack_json(&(Unpack){.rest = sync}, &arena) : NULL, *d = data.at ? unpack_json(&(Unpack){.rest = data}, &arena) : NULL,
                  *mine = profile.at ? unpack_json(&(Unpack){.rest = profile}, &arena) : NULL;
    e->sync.pos = aza_text(str_at(s, "pos")), e->sync.to_device = aza_text(str_at(s, "to_device_since")), json_uint(aza_json_get(s, "list_count"), &e->sync.count);
    if (aza_json_is(d, AZA_OBJECT)) AZA_EACH(one, d) map_put(&e->account, one->key, aza_text(json_text(&arena, one)));
    AzaStr name = aza_json_str(aza_json_at(mine, 0)), picture = aza_json_str(aza_json_at(mine, 1));
    e->name = (AzaStr){aza_text(name), name.length}, e->picture = (AzaStr){aza_text(picture), picture.length};
    e->list_loaded = e->chats.count;
  } else problem_of(p, &error);
  aza_arena_free(&arena);
  return good;
}

static void refresh_profile(Engine *e, void *of) {
  (void)of;
  AzaArena arena = {0};
  AzaStr name = aza_put_str(&arena, e->name), picture = aza_put_str(&arena, e->picture);
  const AzaJson *v;
  if (ask(e, &arena, "GET", net_path(&arena, "/_matrix/client/v3/profile/%s", e->me), AZA_NONE, &v, NULL)) {
    AzaStr now = str_at(v, "displayname"), shows = str_at(v, "avatar_url");
    if ((!text_same(now, name) || !text_same(shows, picture)) && text_same(name, e->name) && text_same(picture, e->picture)) {
      free((char *)e->name.at), free((char *)e->picture.at);
      e->name = (AzaStr){aza_text(now), now.length}, e->picture = (AzaStr){aza_text(shows), shows.length};
      AzaBuf b = {0};
      pack_list(&b, 2), pack_str(&b, now), pack_str(&b, shows);
      Batch *batch = batch_new();
      batch_meta(batch, "profile", &b);
      engine_session(e);
      AWAY(e) archive_commit(e->store, batch, false, NULL);
    }
  }
  aza_arena_free(&arena);
}

static bool begin(Engine *e, Problem *p) {  // with the turn
  pictures_load(e);
  if (!send_restore(e, p)) return false;
  Texts all = {0};
  MAP_EACH(k, &e->chats) AZA_PUSH(&all, k->key);
  list_refresh(e, &all);
  free(all.items);
  engine_status(e, "running", true, NULL);
  engine_settings(e);
  engine_go(e, sync_run, NULL, NULL), engine_go(e, refresh_profile, NULL, NULL);
  crypto_pump(e), engine_go(e, crypto_run, NULL, NULL);
  engine_go(e, history_run, NULL, NULL), engine_go(e, pages_run, NULL, NULL);
  return true;
}

static void let_go(Engine *e) {
  crypto_close(e);
  if (e->store) archive_close(e->store);
  net_free(e->net);
  file_unlock(e->keys_lock);
  history_free(e);
  MAP_EACH(k, &e->views) view_free(k->value);
  MAP_EACH(k, &e->chats) chat_free(k->value);
  MAP_EACH(k, &e->fetched) if (k->value) aza_snap_drop(k->value);
  MAP_EACH(k, &e->threads) thread_free(k->value);
  while (e->sends.count) send_drop(e, e->sends.count - 1);
  map_free(&e->views, NULL), map_free(&e->chats, NULL), map_free(&e->fetched, NULL), map_free(&e->threads, NULL), free(e->sends.items);
  map_free(&e->account, free), map_free(&e->states, free), map_free(&e->account_turns, NULL), map_free(&e->fetching, NULL), map_free(&e->looking, NULL), map_free(&e->went, free), map_free(&e->sending, NULL);
  map_free(&e->taken_back, NULL), map_free(&e->stored_files, NULL), map_free(&e->pages, met_free);
  if (e->derived) aza_snap_drop(e->derived);
  row_list_free(&e->list);
  Texts *lists[] = {&e->subscribed, &e->watched, &e->warm};
  for (int i = 0; i < 3; i++) {
    for (size_t k = 0; k < lists[i]->count; k++) free((char *)lists[i]->items[k].at);
    free(lists[i]->items);
  }
  free(e->sync.pos), free(e->sync.to_device), free(e->status.error), free(e->folder);
  AzaStr mine[] = {e->me, e->device, e->server, e->name, e->picture};
  for (int i = 0; i < 5; i++) free((char *)mine[i].at);
  aza_cancel_drop(e->life);
  pthread_mutex_destroy(&e->turn), pthread_cond_destroy(&e->news);
  aza_wipe(e->key, sizeof e->key);
  free(e);
}

Engine *account_open(const char *folder, const uint8_t key[static 32], bool live, void (*orders)(Engine *e, void *of), void *of, Problem *p) {
  Engine *e = AZA_NEW(Engine);
  pthread_mutex_init(&e->turn, NULL), pthread_cond_init(&e->news, NULL);
  e->life = aza_cancel_new(NULL), e->folder = aza_text(aza_str(folder)), e->stopped = !live, e->status.sync = "idle", e->orders = orders, e->orders_of = of, e->keys_lock = -1;
  memcpy(e->key, key, sizeof e->key);
  AzaArena arena = {0};
  AzaError error = {0};
  AzaStr at = aza_str(folder);
  Taken taken = signin_take();
  // One process at a time may change the encryption keys: two that each hold them in memory would undo each other's changes. The app waits for the
  // notification extension to finish the message it's on; the extension only looks while the app is open.
  bool good = aza_make_folders(folder, &error) || problem_of(p, &error);
  if (good) e->keys_lock = file_lock(CAT(&arena, at, S("/engine.lock")).at, live, e->life, live ? p : NULL), good = !live || e->keys_lock >= 0;
  if (good) good = (e->store = archive_open(folder, key, &error)) || problem_of(p, &error);
  const Session *prior = good ? stored_session(e, p) : NULL, *s = NULL;
  good = good && !(p && p->is);
  if (good && taken.session) {
    if (prior && !aza_same(prior->user, taken.session->user)) good = problem(p, INVALID, "This store belongs to another account");
    else if (prior && !aza_same(prior->device, taken.session->device)) good = problem(p, INVALID, "This store belongs to another device");  // its encryption keys are that device's
    else s = aza_snap_hold(taken.session);
  } else if (good) good = prior || problem(p, NOT_SIGNED_IN, "Not signed in"), s = prior ? aza_snap_hold(prior) : NULL;
  if (good) {
    AzaStr *mine[] = {&e->me, &e->device, &e->server}, from[] = {s->user, s->device, s->homeserver};
    for (int i = 0; i < 3; i++) *mine[i] = (AzaStr){aza_text(from[i]), from[i].length};
    Keeping keeping = {.lock = CAT(&arena, at, S("/session.lock")).at, .stored = stored_session, .save = save_session, .of = e};
    e->net = net_new(s, &keeping, e->life);
    e->pool = aza_pool_new("chat", MOST_THREADS);
    good = read_account(e, live, p) && crypto_open(e, taken.session && prior, p) && (!taken.session || save_session(e, s, p)) && signin_done(&taken, p);
  }
  if (prior) aza_snap_drop(prior);
  if (s) aza_snap_drop(s);
  aza_arena_free(&arena);
  signin_put_back(&taken);
  if (good) {
    feeds_begin(e);
    if (live) turn_take(e), good = begin(e, p), turn_give(e);
    if (good) return e;
    account_close(e);
    return NULL;
  }
  if (e->pool) aza_pool_close(e->pool);
  let_go(e);
  return NULL;
}

// ---- closing

// Everything it has going ends. A message that is being stored gets there, and isn't said to have failed; whoever waits for a server is cut off.
static void halt(Engine *e) {
  turn_take(e);
  UNTIL(e, MOMENT_MS, !e->doing);
  e->stopped = true, e->closed = true;
  // An upload has a token of its own, for whoever takes it back; its echo stays, to go when the account is open again.
  for (size_t i = 0; i < e->sends.count; i++) if (e->sends.items[i]->upload) aza_cancel(e->sends.items[i]->upload->cancel);
  engine_news(e);
  turn_give(e);
  feeds_end(e);
  aza_cancel(e->life);
  aza_pool_stop(e->pool);
}

void account_close(Engine *e) {
  halt(e);
  aza_pool_close(e->pool);
  let_go(e);
}

bool account_delete(const char *folder, Problem *p) { return aza_remove_tree(folder) || !aza_exists(folder) || problem(p, STORE, "%s", strerror(errno)); }

bool account_logout(Engine *e, const char *folder, Problem *p) {
  char *at = aza_text(folder && *folder ? aza_str(folder) : aza_str(e->folder));
  halt(e);
  const Session *s = net_session(e->net);
  net_revoke(e->net);
  account_close(e);
  session_end(s);
  aza_snap_drop(s);
  bool good = account_delete(at, p);
  free(at);
  return good;
}

// ---- meanwhile

void account_wake(Engine *e) {
  if (e->stopped) return;
  sync_wake(e), send_resume(e), crypto_pump(e);
}

// Takes the encryption keys if whoever had them has left.
bool account_take_keys(Engine *e, Problem *p) {
  if (e->keys_lock >= 0) return true;
  AzaArena arena = {0};
  int lock = file_lock(CAT(&arena, aza_str(e->folder), S("/engine.lock")).at, false, NULL, NULL);
  aza_arena_free(&arena);
  if (lock < 0) return false;
  e->keys_lock = lock;
  crypto_close(e);
  return crypto_open(e, false, p);
}
