// session.c, rooms.c and people.c on an engine made for it: a thread of its own, stores that are open or closed, a server that can be slow, say no or be gone.
//   cc -DTEST_SESSION … tests/session_test.c core/{session,rooms,people,engine,rows}.c base/*.c   (tests/session.sh)
#ifdef TEST_SESSION
#include "../core/session.h"
#include "../host/host.h"
#include "task.h"

#include <dirent.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); abort(); } } while (0)

// ---- the lock and what draws
static pthread_mutex_t big;
static _Atomic int wakes;
static float wakes_in;
static double now_us(void) { struct timespec t; clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t); return (double)t.tv_sec * 1e6 + (double)t.tv_nsec / 1e3; }   // ours alone: the Mac is shared
static int deep;
static double since, longest, all_held;
void az_lock(void) { pthread_mutex_lock(&big); if (!deep++) since = now_us(); }
void az_unlock(void) {
  if (!--deep) { double t = now_us() - since; all_held += t; if (t > longest) longest = t; }
  pthread_mutex_unlock(&big);
}
void az_wake(void) { wakes++; }
void az_wake_in(float s) { if (!wakes_in || s < wakes_in) wakes_in = s; }
static char said[256], problem_said[256];
static int problems;
void az_say(const char *text, const char *undo, void (*did)(void)) { strlcpy(said, text, sizeof said); }
static struct { bool favourite; Tells tells; } first_back;    // how !r1 stood as the first of them was said: who polls for that may come too late
void say_problem(const char *what) {
  strlcpy(problem_said, what, sizeof problem_said);
  const Chat *r = room("!r1");
  if (++problems == 1 && r) first_back = (typeof(first_back)){r->favourite, r->tells};
}
const char *say(const char *format, ...) {
  static char out[512];
  va_list a;
  va_start(a, format), vsnprintf(out, sizeof out, format, a), va_end(a);
  return out;
}
static char *kept_colors;
const AzaJson *keep_json(AzaArena *arena, const char *name) { return kept_colors ? aza_json_read(arena, aza_put_str(arena, aza_str(kept_colors)), NULL) : NULL; }
void keep_set_json(const char *name, const char *json) { free(kept_colors), kept_colors = aza_text(aza_str(json)); }

// ---- the phone
static char folder[256];
static char *chain, *chain_before, *chain_unread;             // the Keychain's items
static char **chain_of(const char *name) { return !strcmp(name, "account") ? &chain : !strcmp(name, "account.before") ? &chain_before : &chain_unread; }
static _Atomic int chain_set_fails, flushes, ended_keeping, ended_gone;
void drafts_flush(void) { flushes++; }
static void told_ended(void) { if (you_keeps()) ended_keeping++; else ended_gone++; }
static pthread_mutex_t chain_lock = PTHREAD_MUTEX_INITIALIZER;
static _Atomic int chain_locked, chain_fails, chain_delete_fails, held, holds, badge = -1, suggested, forgotten, web_gives_up, web_page;
static _Atomic bool away;
static _Atomic double time_left = 30;
static void (*unlocked_f)(void);
static _Atomic int engines_open;                              // files that are open
const char *host_folder(void) { return folder; }
bool host_push_sandbox(void) { return false; }
const char *host_device_name(void) { return "Test"; }
Keychain keychain_get(const char *name, char **json) {
  if (chain_locked) return KEYCHAIN_LOCKED;
  if (chain_fails) return KEYCHAIN_FAILED;
  pthread_mutex_lock(&chain_lock);
  char *is = *chain_of(name);
  *json = is ? strdup(is) : NULL;
  pthread_mutex_unlock(&chain_lock);
  return *json ? KEYCHAIN_OK : KEYCHAIN_NONE;
}
static void (*_Atomic as_it_is_kept)(void);                   // called once, when the account has just been written down
Keychain keychain_set(const char *name, const char *json) {
  if (chain_fails || chain_set_fails) return KEYCHAIN_FAILED;
  pthread_mutex_lock(&chain_lock);
  free(*chain_of(name)), *chain_of(name) = strdup(json);
  pthread_mutex_unlock(&chain_lock);
  void (*then)(void) = strcmp(name, "account") ? NULL : atomic_exchange(&as_it_is_kept, NULL);
  if (then) then();
  return KEYCHAIN_OK;
}
Keychain keychain_delete(const char *name) {
  if (chain_delete_fails) return KEYCHAIN_FAILED;
  pthread_mutex_lock(&chain_lock);
  free(*chain_of(name)), *chain_of(name) = NULL;
  pthread_mutex_unlock(&chain_lock);
  return KEYCHAIN_OK;
}
static bool in_chain(void) { pthread_mutex_lock(&chain_lock); bool is = chain; pthread_mutex_unlock(&chain_lock); return is; }
void host_when_unlocked(void (*f)(void)) { unlocked_f = f; }
void host_hold_awake(void) { CHECK(!held); held = 1, holds++; }
void host_let_sleep(void) {
  CHECK(held);
  held = 0;
  if (away) CHECK(engines_open == 0);                         // or iOS kills it
}
double host_time_left(void) { return time_left; }
void host_badge(int n) { badge = n; }
void host_ask_to_notify(void (*token)(const char *)) { token("abcdef"); }
void host_suggest(const char *room, const char *name, const char *face, bool dm) { suggested++; }
void host_forget(const char *room) { forgotten++; }
static AzaPool *phone;
typedef struct { void (*got)(void *, const char *, const char *); void *of; } Web;
static void web_back(void *of) {
  Web *w = of;
  az_lock();
  w->got(w->of, web_gives_up ? NULL : "network.aza.chat:/oauth/callback?code=1", NULL);
  az_unlock();
  free(w);
}
void host_web_sign_in(const char *url, const char *scheme, void (*got)(void *, const char *, const char *), void *of) {
  CHECK(!strcmp(url, "https://sign.in/x") && !strcmp(scheme, "network.aza.chat"));
  web_page++;
  Web *w = AZA_NEW(Web);
  *w = (Web){got, of};
  aza_run(phone, web_back, w);
}

// ---- bytes and rows, as sdk/src/rows.rs makes them
struct ChatBytes { _Atomic int holds; size_t length; _Alignas(16) char at[]; };
static ChatBytes *bytes_new(AzaStr s) {
  ChatBytes *b = aza_alloc(sizeof *b + s.length + 1);
  b->holds = 1, b->length = s.length;
  if (s.length) memcpy(b->at, s.at, s.length);
  return b;
}
const void *chat_bytes_at(const ChatBytes *b) { return b->at; }
size_t chat_bytes_length(const ChatBytes *b) { return b->length; }
ChatBytes *chat_bytes_hold(ChatBytes *b) { b->holds++; return b; }
void chat_bytes_drop(ChatBytes *b) { if (b && --b->holds == 0) free(b); }

typedef struct { int columns; AzaBuf kinds, cells, text, blobs; } Cells;
static void cell(Cells *c, int kind, uint64_t v) { aza_add_byte(&c->kinds, (uint8_t)kind), aza_add(&c->cells, aza_bytes(&v, 8)); }
static void c_int(Cells *c, int64_t n) { cell(c, 1, (uint64_t)n); }
static void c_text(Cells *c, const char *s) {
  if (!s) { cell(c, 0, 0); return; }
  cell(c, 3, c->text.length | (uint64_t)strlen(s) << 32), aza_add_text(&c->text, s);
}
static AzaBuf cells_end(Cells *c) {
  AzaBuf b = {};
  uint32_t cells = 24 + (uint32_t)((c->kinds.length + 7) & ~7ul), text = cells + (uint32_t)c->cells.length, blobs = text + (uint32_t)c->text.length;
  uint32_t head[6] = {c->columns ? (uint32_t)c->kinds.length / (uint32_t)c->columns : 0, (uint32_t)c->columns, text, blobs, blobs + (uint32_t)c->blobs.length, 0};
  aza_add(&b, aza_bytes(head, 24)), aza_add(&b, aza_all(&c->kinds));
  aza_add_space(&b, cells - b.length);
  aza_add(&b, aza_all(&c->cells)), aza_add(&b, aza_all(&c->text)), aza_add(&b, aza_all(&c->blobs));
  aza_free(&c->kinds), aza_free(&c->cells), aza_free(&c->text), aza_free(&c->blobs);
  return b;
}
static void c_list(Cells *c, Cells *in) {
  AzaBuf b = cells_end(in);
  cell(c, 4, c->blobs.length | (uint64_t)b.length << 32);
  aza_add(&c->blobs, aza_all(&b));
  aza_free(&b);
}
typedef struct { AzaBuf b; uint64_t changes; } Update;
static Update update_new(bool first) { Update u = {}; uint64_t v[2] = {first, 0}; aza_add(&u.b, aza_bytes(v, 16)); return u; }
static void update_add(Update *u, uint32_t view, const uint32_t (*edits)[4], uint32_t n, Cells *c) {
  AzaBuf rows = cells_end(c);
  uint32_t head[2] = {view, 0}, tail[2] = {n, (uint32_t)rows.length};
  uint64_t none[2] = {};
  aza_add(&u->b, aza_bytes(head, 8)), aza_add(&u->b, aza_bytes(none, 16)), aza_add(&u->b, aza_bytes(tail, 8));
  aza_add(&u->b, aza_bytes(edits, n * 16)), aza_add(&u->b, aza_all(&rows));
  while (u->b.length & 7) aza_add_byte(&u->b, 0);
  u->changes++;
  memcpy(u->b.at + 8, &u->changes, 8);
  aza_free(&rows);
}
static ChatBytes *update_end(Update *u) { ChatBytes *b = bytes_new(aza_all(&u->b)); aza_free(&u->b); return b; }

// ---- the server and the engine. All of it on `mill`, but for what is asked from outside.
enum { MOST = 2048 };
typedef struct { char id[32], name[32], text[32]; int mode, unread, notifications, mentions, flags, membership, version; int64_t at; bool sending; } FakeRoom;
static struct { FakeRoom rooms[MOST]; int count, version; char order[256], reactions[256]; int settings_version; char moved[32]; bool privacy[3]; } W;
static AzaPool *mill;
static _Atomic int open_offline, refuse, slow_ms, open_fails, not_signed_in, server_gone, logouts, deleted, calls_seen, presence_now, presence_most, presence_asked, pushers, opens_seen;
static _Atomic bool session_there, unsafe;                    // unsafe: some keys are in no backup
static _Atomic int signed_out_by_server;                       // 1 softly, 2 for good
static struct { char user[32], device[32]; } accepted;         // the sign-in that waits for a store
static char last_on[32], web_user[32] = "@mira:x.org";
static _Atomic int devices_made;
static char calls[1 << 16];                                   // their names, in order
static pthread_mutex_t calls_lock = PTHREAD_MUTEX_INITIALIZER;
struct ChatWatch { ChatEngine *e; char topic[32]; ChatDone done; void *of; bool first, ended; FakeRoom *shown; int shown_count, version; struct ChatWatch *next; };
static ChatEngine *_Atomic live;                              // the one that is open: what changes in the world is shown to it
struct ChatEngine { ChatWatch *watches; bool closed; char folder[512], user[32], device[32]; };

typedef struct { void (*f)(void *); void *of; } Go;
static void soon(void (*f)(void *), void *of) { aza_run_later(mill, 0, f, of); }

void chat_start(void) {}
void chat_cancel(ChatTicket t) {}
typedef struct { ChatDone done; void *of; char *text; const char *problem; ChatEngine *e; char *method, *json; int kind; bool network; } Reply;
static void reply(void *of) {
  Reply *r = of;
  ChatProblem p = {.message = r->problem, .network = r->network};
  if (r->done) r->done(r->of, r->problem ? &p : NULL, !r->problem && r->text ? bytes_new(aza_str(r->text)) : NULL);
  free(r->text), free(r->method), free(r->json), free(r);
}
static void reply_with(ChatDone done, void *of, const char *text, const char *problem, int ms) {
  Reply *r = AZA_NEW(Reply);
  *r = (Reply){.done = done, .of = of, .text = text ? strdup(text) : NULL, .problem = problem};
  aza_run_later(mill, (uint32_t)ms, reply, r);
}
ChatTicket chat_discover(const char *server, ChatDone done, void *of) {
  if (!strcmp(server, "nowhere")) reply_with(done, of, NULL, "no such host", 0);
  else reply_with(done, of, !strcmp(server, "old") ? "{\"slidingSync\":false}" : !strcmp(server, "word") ? "{\"homeserver\":\"https://x.org/\",\"supportsPassword\":true,\"supportsOAuth\":false}" : "{\"supportsOAuth\":true}", NULL, 0);
  return 0;
}
static void accept_as(const char *user, ChatDone done, void *of) {   // as the server would, for the device that was asked for or a new one
  strlcpy(accepted.user, user, sizeof accepted.user);
  if (*last_on) strlcpy(accepted.device, last_on, sizeof accepted.device);
  else snprintf(accepted.device, sizeof accepted.device, "DEVICE%d", ++devices_made);
  session_there = true;
  char json[256];
  snprintf(json, sizeof json, "{\"userId\":\"%s\",\"deviceId\":\"%s\",\"homeserver\":\"https://x.org\"}", accepted.user, accepted.device);
  reply_with(done, of, json, NULL, 1);
}
ChatTicket chat_oauth_start_on(const char *r, const char *c, const char *n, const char *on, ChatDone done, void *of) { strlcpy(last_on, on, sizeof last_on), reply_with(done, of, "https://sign.in/x", NULL, 0); return 0; }
ChatTicket chat_oauth_start(const char *r, const char *c, const char *n, ChatDone done, void *of) { *last_on = 0; reply_with(done, of, "https://sign.in/x", NULL, 0); return 0; }
ChatTicket chat_oauth_finish(const char *callback, ChatDone done, void *of) { accept_as(web_user, done, of); return 0; }
void chat_oauth_abort(void) {}
static ChatTicket password(const char *user, const char *word, ChatDone done, void *of) {
  char id[32];
  snprintf(id, sizeof id, "@%s:x.org", user);
  if ((!strcmp(user, "mira") || !strcmp(user, "zoe")) && !strcmp(word, "word")) accept_as(id, done, of);
  else reply_with(done, of, NULL, "M_FORBIDDEN: Wrong username or password.", 1);
  return 0;
}
ChatTicket chat_password(const char *user, const char *word, const char *device, ChatDone done, void *of) { *last_on = 0; return password(user, word, done, of); }
ChatTicket chat_password_on(const char *user, const char *word, const char *device, const char *on, ChatDone done, void *of) { strlcpy(last_on, on, sizeof last_on); return password(user, word, done, of); }
static void deletes(void *of) {
  Reply *r = of;
  aza_remove_tree(r->text);
  deleted++;
  reply(r);
}
ChatTicket chat_delete_stores(const char *path, ChatDone done, void *of) {
  Reply *r = AZA_NEW(Reply);
  *r = (Reply){.done = done, .of = of, .text = strdup(path)};
  soon(deletes, r);
  return 0;
}
typedef struct { char path[512], key[65]; ChatOpened done; void *of; } Opening;
typedef struct { char user[32], device[32], key[65]; bool there; } Store;   // what a store says of itself
static Store store_at(const char *path) {
  Store s = {};
  char at[600];
  snprintf(at, sizeof at, "%s/session", path);
  FILE *f = fopen(at, "r");
  if (f) s.there = fscanf(f, "%31s %31s %64s", s.user, s.device, s.key) == 3, fclose(f);
  return s;
}
static void opens(void *of) {
  Opening *o = of;
  if (slow_ms) aza_sleep(NULL, (uint32_t)slow_ms);
  opens_seen++;
  bool there = aza_exists(o->path);
  const char *why = open_fails ? "The disk is broken" : not_signed_in || (!there && !session_there) ? "Not signed in" : NULL;
  Store is = store_at(o->path);
  if (!why && is.there && strcmp(is.key, o->key)) why = "file is not a database";
  if (!why && session_there && is.there && strcmp(is.user, accepted.user)) why = "This store belongs to another account";
  else if (!why && session_there && is.there && strcmp(is.device, accepted.device)) why = "This store belongs to another device";
  if (open_offline) why = "error sending request: dns error";
  if (why) { ChatProblem p = {.message = why, .network = open_offline}; o->done(o->of, &p, NULL); free(o); return; }
  CHECK(aza_make_folders(o->path, NULL));
  ChatEngine *e = AZA_NEW(ChatEngine);
  strlcpy(e->user, session_there ? accepted.user : is.there ? is.user : "@mira:x.org", sizeof e->user);
  strlcpy(e->device, session_there ? accepted.device : is.there ? is.device : "DEVICE", sizeof e->device);
  if (session_there) signed_out_by_server = 0;
  session_there = false;
  char at[600];
  snprintf(at, sizeof at, "%s/session", o->path);
  FILE *f = fopen(at, "w");
  CHECK(f);
  fprintf(f, "%s %s %s", e->user, e->device, o->key), fclose(f);
  strlcpy(e->folder, o->path, sizeof e->folder);
  CHECK(++engines_open == 1);                                 // two at a time are two accounts, or one opened twice
  live = e;
  o->done(o->of, NULL, e);
  free(o);
}
void chat_open(const char *path, const uint8_t key[32], bool sync, ChatOpened done, void *of) {
  CHECK(!away || held);
  Opening *o = AZA_NEW(Opening);
  strlcpy(o->path, path, sizeof o->path);
  for (int i = 0; i < 32; i++) snprintf(o->key + i * 2, 3, "%02x", key[i]);
  o->done = done, o->of = of;
  soon(opens, o);
}
const char *chat_user(const ChatEngine *e) { return e->user; }
const char *chat_device(const ChatEngine *e) { return e->device; }
const char *chat_homeserver(const ChatEngine *e) { return "https://x.org"; }
void chat_wake(ChatEngine *e) {}

static void room_cells(Cells *c, const FakeRoom *r) {
  c->columns = 21;
  c_text(c, r->id), c_text(c, r->name), c_text(c, NULL), c_text(c, NULL), c_text(c, NULL), c_int(c, r->flags), c_int(c, r->membership), c_text(c, NULL), c_text(c, NULL);
  Cells who = {.columns = 3};
  c_text(&who, "@them:x.org"), c_text(&who, "Them"), c_text(&who, "mxc://x/face");
  c_list(c, &who);
  c_int(c, 2), c_int(c, r->unread), c_int(c, r->notifications), c_int(c, r->mentions);
  c_text(c, r->mode == 0 ? NULL : r->mode == 1 ? "all" : r->mode == 2 ? "mentions" : "mute"), c_text(c, NULL), c_text(c, "$a\n$b"), c_text(c, NULL);
  Cells last = {.columns = 7};
  c_text(&last, "@them:x.org"), c_text(&last, NULL), c_text(&last, r->text), c_int(&last, r->at), c_int(&last, r->sending ? 3 : 0), c_text(&last, NULL), c_text(&last, NULL);
  c_list(c, &last);
  c_text(c, NULL), c_text(c, NULL);
}
static int shown_at(const ChatWatch *w, const char *id) { for (int i = 0; i < w->shown_count; i++) if (!strcmp(w->shown[i].id, id)) return i; return -1; }
static ChatBytes *rooms_next(ChatWatch *w) {
  if (!w->first && w->version == W.version) return NULL;
  Update u = update_new(w->first);
  Cells c = {.columns = 21};
  AZA_LIST(uint32_t) e = {};
  uint32_t row = 0;
#define EDIT(a, b, x, y) do { AZA_PUSH(&e, a); AZA_PUSH(&e, b); AZA_PUSH(&e, x); AZA_PUSH(&e, y); } while (0)
  if (!w->shown) w->shown = AZA_ARRAY(FakeRoom, MOST);
  if (w->first) {
    for (int i = 0; i < W.count; i++) room_cells(&c, &W.rooms[i]);
    EDIT(0, 0, 0, (uint32_t)W.count);
  } else {
    for (int i = w->shown_count - 1; i >= 0 && w->shown_count != W.count; i--) {
      bool is = false;
      for (int k = 0; k < W.count && !is; k++) is = !strcmp(W.rooms[k].id, w->shown[i].id);
      if (is) continue;
      EDIT(1, (uint32_t)i, 0, 1);
      memmove(w->shown + i, w->shown + i + 1, (size_t)(--w->shown_count - i) * sizeof *w->shown);
    }
    for (int i = 0; i < W.count; i++) {
      int at = i < w->shown_count && !strcmp(w->shown[i].id, W.rooms[i].id) ? i : shown_at(w, W.rooms[i].id);
      if (at < 0) {
        EDIT(3, (uint32_t)i, row, 1);
        row++, room_cells(&c, &W.rooms[i]);
        memmove(w->shown + i + 1, w->shown + i, (size_t)(w->shown_count++ - i) * sizeof *w->shown);
        w->shown[i] = W.rooms[i];
        continue;
      }
      if (at != i) {
        FakeRoom r = w->shown[at];
        EDIT(2, (uint32_t)at, (uint32_t)i, 1);
        memmove(w->shown + at, w->shown + at + 1, (size_t)(w->shown_count - at - 1) * sizeof r);
        memmove(w->shown + i + 1, w->shown + i, (size_t)(w->shown_count - 1 - i) * sizeof r);
        w->shown[i] = r;
      }
      if (w->shown[i].version != W.rooms[i].version) {
        EDIT(4, (uint32_t)i, row, 1);
        row++, room_cells(&c, &W.rooms[i]);
      }
    }
  }
  memcpy(w->shown, W.rooms, (size_t)W.count * sizeof(FakeRoom)), w->shown_count = W.count;
  if (e.count) update_add(&u, 0, (const uint32_t (*)[4])e.items, (uint32_t)e.count / 4, &c);
  else { AzaBuf b = cells_end(&c); aza_free(&b); }
  if (w->first) {
    Cells about = {.columns = 1};
    c_int(&about, 1);
    update_add(&u, 1, (const uint32_t[][4]){{0, 0, 0, 1}}, 1, &about);
  }
  free(e.items);
  w->version = W.version;
  if (!u.changes) { aza_free(&u.b); return NULL; }
  w->first = false;
  return update_end(&u);
}
static void space_cells(Cells *c, const char *id, const char *name, int level, const char *in) {
  c->columns = 7, c_text(c, id), c_text(c, name), c_text(c, NULL), c_text(c, NULL), c_int(c, level), c_int(c, 1), c_text(c, in);
}
static ChatBytes *one_text(ChatWatch *w, const char *a, const char *b) {
  Update u = update_new(w->first);
  Cells c = {.columns = b ? 2 : 1};
  c_text(&c, a);
  if (b) c_text(&c, b);
  update_add(&u, 0, (const uint32_t[][4]){{0, 0, 0, 1}}, 1, &c);
  w->first = false;
  return update_end(&u);
}
static ChatBytes *watch_next(ChatWatch *w) {
  if (!strcmp(w->topic, "rooms")) return rooms_next(w);
  if (!strcmp(w->topic, "events")) {
    if (!signed_out_by_server || w->version) return NULL;
    w->version = 1;
    return one_text(w, "signedOut", signed_out_by_server == 1 ? "{\"soft\":true}" : "{\"soft\":false}");
  }
  if (!strcmp(w->topic, "session")) return w->first ? one_text(w, "{\"displayName\":\"Mira\",\"avatarUrl\":\"\",\"sync\":\"running\",\"syncing\":true}", NULL) : NULL;
  if (!strcmp(w->topic, "crypto")) return w->first ? one_text(w, unsafe ? "{\"verification\":\"verified\",\"recovery\":\"incomplete\",\"hasOtherDevices\":false,\"keys\":{\"total\":9,\"backedUp\":4}}" : "{\"verification\":\"verified\",\"recovery\":\"enabled\",\"hasOtherDevices\":false,\"keys\":{\"total\":9,\"backedUp\":9}}", NULL) : NULL;
  if (!strcmp(w->topic, "settings")) {
    if (!w->first && w->version == W.settings_version) return NULL;
    w->version = W.settings_version;
    char json[1024];
    snprintf(json, sizeof json, "{\"privacy\":{\"readReceipts\":%s,\"typing\":%s,\"presence\":%s},\"reactions\":%s,\"spaceOrder\":%s,\"ignored\":[]}", W.privacy[0] ? "true" : "false",
             W.privacy[1] ? "true" : "false", W.privacy[2] ? "true" : "false", *W.reactions ? W.reactions : "[]", *W.order ? W.order : "[]");
    return one_text(w, json, NULL);
  }
  if (!strcmp(w->topic, "spaces") && w->first) {
    Update u = update_new(true);
    Cells c = {};
    space_cells(&c, "!work", "Work", 0, "!deep\n!r1\n!r2"), space_cells(&c, "!deep", "Deep", 1, "!r2"), space_cells(&c, "!home", "Home", 0, "!r3");
    update_add(&u, 0, (const uint32_t[][4]){{0, 0, 0, 3}}, 1, &c);
    w->first = false;
    return update_end(&u);
  }
  return NULL;
}
static void look(ChatEngine *e) {
  for (ChatWatch *w = e->watches; w; w = w->next) {
    if (!w->done) continue;
    ChatBytes *b = w->ended || e->closed ? NULL : watch_next(w);
    if (!b && !w->ended && !e->closed) continue;
    ChatDone done = w->done;
    w->done = NULL;
    done(w->of, NULL, b);
  }
}
static void look_now(void *of) { if (live) look(live); }
typedef struct { void (*f)(void); AzaSignal *s; } Do;
static void world_does(void *of) {
  Do *d = of;
  d->f();
  look_now(NULL);
  aza_raise(d->s);
}
static void world(void (*f)(void)) {                          // on the engine's thread, and seen
  Do d = {f, aza_signal_new()};
  soon(world_does, &d);
  aza_wait(d.s, NULL, AZA_FOREVER);
  aza_signal_free(d.s);
}
typedef struct { ChatWatch *w; ChatEngine *e; ChatDone done; void *of; } Next;
static void watch_begins(void *of) { ChatWatch *w = of; w->next = w->e->watches, w->e->watches = w; }
ChatWatch *chat_watch(ChatEngine *e, const char *topic) {
  ChatWatch *w = AZA_NEW(ChatWatch);
  w->e = e, w->first = true;
  strlcpy(w->topic, topic, sizeof w->topic);
  soon(watch_begins, w);
  return w;
}
static void next_does(void *of) { Next *n = of; n->w->done = n->done, n->w->of = n->of; look(n->w->e); free(n); }
void chat_next(ChatWatch *w, ChatDone done, void *of) {
  Next *n = AZA_NEW(Next);
  *n = (Next){w, w->e, done, of};
  soon(next_does, n);
}
static void watch_ends(void *of) {
  ChatWatch *w = of;
  w->ended = true;
  look(w->e);
  for (ChatWatch **at = &w->e->watches; *at; at = &(*at)->next) if (*at == w) { *at = w->next; break; }
  free(w->shown), free(w);
}
void chat_watch_end(ChatWatch *w) { soon(watch_ends, w); }

typedef struct { ChatEngine *e; ChatDone done; void *of; bool logout; } Closing;
static AZA_LIST(ChatEngine *) dead;                           // watches may be ended after it
static void closes(void *of) {
  Closing *c = of;
  CHECK(!c->e->closed);
  c->e->closed = true;
  if (live == c->e) live = NULL;
  look(c->e);
  if (slow_ms) aza_sleep(NULL, (uint32_t)slow_ms);
  CHECK(!away || held);                                       // it wasn't put to sleep before
  engines_open--;
  if (c->logout) logouts++, aza_remove_tree(c->e->folder);
  AZA_PUSH(&dead, c->e);
  if (c->done) c->done(c->of, NULL, NULL);
  free(c);
}
void chat_close(ChatEngine *e, ChatDone done, void *of) { Closing *c = AZA_NEW(Closing); *c = (Closing){e, done, of, false}; soon(closes, c); }
void chat_logout(ChatEngine *e, const char *path, ChatDone done, void *of) { Closing *c = AZA_NEW(Closing); *c = (Closing){e, done, of, true}; soon(closes, c); }

static FakeRoom *fake(const char *id) { for (int i = 0; i < W.count; i++) if (!strcmp(W.rooms[i].id, id)) return &W.rooms[i]; return NULL; }
static void touched(FakeRoom *r) { r->version = ++W.version; }
typedef struct { Reply r; FakeRoom was; bool changed; int answered_ms; } Call;
static void call_ends(void *of) {                             // the server has answered
  Call *c = of;
  Reply *r = &c->r;
  if (refuse && c->changed) {                                 // as sdk/src/optimistic.rs: what was shown here is taken back first
    FakeRoom *now = fake(c->was.id);
    if (now) *now = c->was, touched(now);
    if (live) look(live);
  }
  if (!strncmp(r->json, "{\"method\":\"GET\"", 15) && strstr(r->json, "/presence/")) presence_now--;
  ChatProblem no = {.message = "M_FORBIDDEN: You can’t do that.", .code = "M_FORBIDDEN", .status = 403}, off = {.message = "gone", .network = true}, closed = {.message = "Cancelled", .cancelled = true};
  const ChatProblem *p = r->e->closed ? &closed : server_gone ? &off : refuse && strcmp(r->method, "setActive") && strcmp(r->method, "editableSpaces") ? &no : NULL;
  r->done(r->of, p, !p && r->text ? bytes_new(aza_str(r->text)) : NULL);
  free(r->text), free(r->method), free(r->json), free(c);
}
static void call_begins(void *of) {
  Call *c = of;
  Reply *r = &c->r;
  AzaArena a = {};
  const AzaJson *j = aza_json_read(&a, aza_str(r->json), NULL);
  const char *m = r->method;
  pthread_mutex_lock(&calls_lock);
  strlcat(calls, m, sizeof calls), strlcat(calls, " ", sizeof calls);
  pthread_mutex_unlock(&calls_lock);
  calls_seen++;
  CHECK(!r->e->closed || !live);
  AzaStr id = aza_json_str(aza_json_get(j, "roomId")).at ? aza_json_str(aza_json_get(j, "roomId")) : aza_json_str(j);
  FakeRoom *room = id.at && !r->e->closed ? fake(id.at) : NULL;
  if (room) {
    c->was = *room, c->changed = true;
    if (!strcmp(m, "setNotificationMode")) {
      AzaStr mode = aza_json_str(aza_json_get(j, "mode"));
      room->mode = aza_same(mode, AZA_STR("all")) ? 1 : aza_same(mode, AZA_STR("mentions")) ? 2 : aza_same(mode, AZA_STR("mute")) ? 3 : 0;
    } else if (!strcmp(m, "markRead")) room->unread = room->notifications = room->mentions = 0, room->flags &= ~128;
    else if (!strcmp(m, "setFavourite")) room->flags = aza_json_true(aza_json_get(j, "favourite")) ? (room->flags | 16) & ~32 : room->flags & ~16;
    else if (!strcmp(m, "setLowPriority")) room->flags = aza_json_true(aza_json_get(j, "lowPriority")) ? (room->flags | 32) & ~16 : room->flags & ~32;
    else if (!strcmp(m, "setMarkedUnread")) room->flags |= 128;
    else c->changed = false;
    if (c->changed) touched(room), look(r->e);
  }
  if (!strcmp(m, "editableSpaces")) r->text = strdup("[\"!work\",\"!home\"]");
  if (!strcmp(m, "setAccountData") && !refuse) {
    const AzaJson *order = aza_json_path(j, "content.order"), *four = aza_json_path(j, "content.reactions"), *p = aza_json_get(j, "content");
    AzaBuf b = {};
    AzaJsonOut out = {.buf = &b};
    if (order || four) aza_json_put(&out, order ? order : four), strlcpy(order ? W.order : W.reactions, b.at, 256);
    else for (int i = 0; i < 3; i++) W.privacy[i] = aza_json_true(aza_json_get(p, i == 0 ? "readReceipts" : i == 1 ? "typing" : "presence"));
    aza_free(&b);
    W.settings_version++, look(r->e);
  }
  if ((!strcmp(m, "leaveRoom") || !strcmp(m, "rejectInvite")) && room && !refuse) {
    memmove(room, room + 1, (size_t)(&W.rooms[W.count] - room - 1) * sizeof *room), W.count--, W.version++, look(r->e);
  }
  if (!strcmp(m, "api")) {
    AzaStr path = aza_json_str(aza_json_get(j, "path"));
    if (aza_find(path, AZA_STR("/presence/")) >= 0) {
      presence_asked++, presence_now++;
      if (presence_now > presence_most) presence_most = (int)presence_now;
      r->text = strdup("{\"presence\":\"online\",\"last_active_ago\":700000}");
    } else if (aza_find(path, AZA_STR("/pushers/")) >= 0) pushers++;
    else if (aza_find(path, AZA_STR("/profile/")) >= 0) r->text = strdup("{\"eu.she-a.color\":{\"on_dark\":\"#ff0000\"}}");
  }
  aza_arena_free(&a);
  aza_run_later(mill, slow_ms ? (uint32_t)slow_ms : 1, call_ends, c);
}
ChatTicket chat_call(ChatEngine *e, const char *method, const char *json, ChatDone done, void *of) {
  Call *c = AZA_NEW(Call);
  c->r = (Reply){.done = done, .of = of, .e = e, .method = strdup(method), .json = strdup(json ? json : "")};
  soon(call_begins, c);
  return 1;
}
typedef struct { ChatDone done; ChatMedia media; void *of; ChatBytes *b; } Given;
static void gives(void *of) {
  Given *g = of;
  if (g->done) g->done(g->of, NULL, g->b);
  else g->media(g->of, NULL, g->b, "image/png");
  free(g);
}
ChatTicket chat_list(ChatEngine *e, const char *method, const char *json, ChatDone done, void *of) {
  CHECK(!strcmp(method, "members") && !strcmp(json, "\"!r1\""));
  Update u = update_new(true);
  Cells c = {.columns = 7};
  c_text(&c, "@a:x"), c_text(&c, "A"), c_text(&c, NULL), c_text(&c, "join"), c_int(&c, 100), c_text(&c, "admin"), c_int(&c, 0);
  c_text(&c, "@b:x"), c_text(&c, NULL), c_text(&c, "mxc://b"), c_text(&c, "invite"), c_int(&c, 0), c_text(&c, "user"), c_int(&c, 0);
  update_add(&u, 0, (const uint32_t[][4]){{0, 0, 0, 2}}, 1, &c);
  ChatBytes *b = update_end(&u);
  Given *g = AZA_NEW(Given);
  *g = (Given){done, NULL, of, b};
  soon(gives, g);
  return 1;
}
ChatTicket chat_media(ChatEngine *e, const char *source, uint32_t side, bool animated, bool again, ChatMedia done, void *of) {
  Given *g = AZA_NEW(Given);
  *g = (Given){NULL, done, of, bytes_new(AZA_STR("face"))};
  soon(gives, g);
  return 1;
}
ChatTicket chat_media_to(ChatEngine *e, const char *source, const char *path, void (*got)(void *, uint64_t, uint64_t), ChatDone done, void *of) { return 0; }
ChatTicket chat_upload(ChatEngine *e, ChatGiven b, const char *kind, ChatDone done, void *of) { return 0; }
ChatTicket chat_send_file(ChatEngine *e, const char *json, ChatGiven b, ChatGiven t, ChatDone done, void *of) { return 0; }

// ---- the test
#define UNTIL(x) do { bool ok_ = false; for (int i_ = 0; i_ < 5000 && !ok_; i_++) { az_lock(); ok_ = (x); az_unlock(); if (!ok_) usleep(1000); } if (!ok_) { fprintf(stderr, "%s:%d: never: %s\n", __FILE__, __LINE__, #x); abort(); } } while (0)
#define LOCKED(...) do { az_lock(); __VA_ARGS__; az_unlock(); } while (0)
static const char *peek_id;
static FakeRoom peeked;
static struct { bool order, typing; } peeked_account;
static void peek_it(void) { if (fake(peek_id)) peeked = *fake(peek_id); peeked_account.order = *W.order, peeked_account.typing = W.privacy[1]; }
static int flags_of(const char *id) { peek_id = id, world(peek_it); return peeked.flags; }   // the world is the engine's thread's: asked there
#define UNTIL_THERE(x) do { bool ok_ = false; for (int i_ = 0; i_ < 5000 && !(ok_ = (x)); i_++) usleep(1000); if (!ok_) { fprintf(stderr, "%s:%d: never: %s\n", __FILE__, __LINE__, #x); abort(); } } while (0)
static char *sign_in_problem;
static _Atomic int signs;
static void signed_in(void *of, const char *problem) { free(sign_in_problem), sign_in_problem = problem ? strdup(problem) : NULL, signs++; }
// Each that is begun is answered once. One by the web may still be under way while you are signed out.
static _Atomic int begun_in;
#define sign_in_password(...) (begun_in++, sign_in_password(__VA_ARGS__))
#define sign_in_web(...) (begun_in++, sign_in_web(__VA_ARGS__))
static HowToSignIn how_found;
static char found_problem[256];
static _Atomic int founds;
static void found(void *of, const char *problem, HowToSignIn how) { strlcpy(found_problem, problem ? problem : "", sizeof found_problem), how_found = how, founds++; }
static void rooms_reset(void) {
  memset(&W, 0, sizeof W);
  W.privacy[0] = W.privacy[1] = W.privacy[2] = true;
  W.count = 6, W.version = 1;
  for (int i = 0; i < 6; i++) W.rooms[i] = (FakeRoom){.version = 1, .at = 1000 - i, .membership = i == 5 ? 1 : 0, .flags = i == 1 ? 1 : 0};
  for (int i = 0; i < 6; i++) snprintf(W.rooms[i].id, 32, "!r%d", i), snprintf(W.rooms[i].name, 32, "Room %d", i), strcpy(W.rooms[i].text, "hello");
  W.rooms[1].notifications = 3, W.rooms[1].unread = 3;
}
static int folders(void) {
  char p[512];
  snprintf(p, sizeof p, "%s/chat", folder);
  int n = 0;
  DIR *d = opendir(p);
  for (struct dirent *e; d && (e = readdir(d));) n += *e->d_name != '.';
  if (d) closedir(d);
  return n;
}
static void sign_in(void) {
  int was = signs;
  LOCKED(sign_in_password(" mira ", "word", signed_in, NULL));
  UNTIL(signs > was);
  CHECK(!sign_in_problem);
  UNTIL(you()->are == YOU_READY && rooms_loaded() && you()->known);
}
static void sign_out(void) {
  LOCKED(you_sign_out(); CHECK(you()->are == YOU_SIGNED_OUT));
  UNTIL(!in_chain() && engines_open == 0 && !folders());
}
static const Chat *got_room(const char *id) { return room(id); }
static void go_front(bool on) { az_lock(); if (on) away = false; you_front(on); if (!on) { CHECK(held || engines_open == 0); away = true; } az_unlock(); }

static void newer(void) { strcpy(fake("!r1")->text, "newer"), touched(fake("!r1")); }
static void nothing(void) { touched(fake("!r0")); }
static void sends(void) { fake("!r0")->sending = true, touched(fake("!r0")); }
static void sent(void) { fake("!r0")->sending = false, touched(fake("!r0")); }
static void more(void) { FakeRoom r = W.rooms[W.count - 1]; memmove(W.rooms + 1, W.rooms, (size_t)(W.count - 1) * sizeof r); W.rooms[0] = r; W.rooms[0].unread++; touched(&W.rooms[0]); }
static void agree(void) {}

static void words_are(ChatProblem p, const char *right) {
  char out[512];
  problem_words(&p, out, sizeof out);
  if (strcmp(out, right)) fprintf(stderr, "“%s” should be “%s”\n", out, right), abort();
}
#define OFFLINE "Couldn’t reach your server. Check your connection"
static void test_words(void) {
  words_are((ChatProblem){.message = "M_FORBIDDEN: Wrong username or password.", .code = "M_FORBIDDEN", .status = 403}, "Wrong username or password");
  words_are((ChatProblem){.message = "M_FORBIDDEN", .code = "M_FORBIDDEN", .status = 403}, "You don’t have permission to do that here");   // as error.rs has it with no message
  words_are((ChatProblem){.message = "M_FORBIDDEN: ", .code = "M_FORBIDDEN", .status = 403}, "You don’t have permission to do that here");
  words_are((ChatProblem){.message = "M_LIMIT_EXCEEDED", .code = "M_LIMIT_EXCEEDED", .status = 429}, "Too many requests. Try again in a moment");
  words_are((ChatProblem){.message = "Slow down", .code = "M_LIMIT_EXCEEDED", .status = 429}, "Slow down");
  words_are((ChatProblem){.message = "Event not found", .code = "M_NOT_FOUND", .status = 404}, "That isn’t there any more");
  words_are((ChatProblem){.message = "Upload over 50M", .code = "M_TOO_LARGE", .status = 413}, "That’s too big for your server");
  words_are((ChatProblem){.message = "Request failed (413)", .code = "", .status = 413}, "That’s too big for your server");
  words_are((ChatProblem){.message = "Access token has expired", .code = "M_UNKNOWN_TOKEN", .status = 401}, "Your server signed you out");
  words_are((ChatProblem){.message = "Request failed (502)", .code = "", .status = 502}, "Your server has trouble right now. Try again in a moment");
  words_are((ChatProblem){.message = "Request failed (504)", .code = "", .status = 504}, "Your server took too long. Try again in a moment");
  words_are((ChatProblem){.message = "invalid_grant", .code = "invalid_grant", .status = 400}, "That didn’t work");
  words_are((ChatProblem){.message = "Timed out", .network = true}, OFFLINE);
  words_are((ChatProblem){.message = "error sending request for url (https://x.org/_matrix)", .network = true}, OFFLINE);
  words_are((ChatProblem){.message = "Malformed data: expected value at line 1"}, "Your server’s answer couldn’t be read");
  words_are((ChatProblem){.message = "Unknown room !a:x.org"}, "That chat isn’t there any more");
  words_are((ChatProblem){.message = "The file has gone. Attach it again.\nmore"}, "The file has gone. Attach it again");
  words_are((ChatProblem){.message = "Not signed in"}, "Not signed in");   // session.c asks for exactly this
  words_are((ChatProblem){}, "That didn’t work");
  words_are((ChatProblem){.message = "Cancelled", .cancelled = true}, "");
  char all[512], most[512];                                   // 120 letters stay, one more is cut to 117 and a dot-dot-dot, never within a letter
  *all = 0;
  for (int i = 0; i < 120; i++) strcat(all, "é");
  words_are((ChatProblem){.message = all}, all);
  strcpy(most, all), most[117 * 2] = 0, strcat(most, "…"), strcat(all, "é");
  words_are((ChatProblem){.message = all}, most);
  CHECK(problem_offline(OFFLINE) && !problem_offline("Not signed in") && !problem_offline(NULL));
}

static void test_signing_in(void) {
  LOCKED(you_boot());
  UNTIL(you()->are == YOU_SIGNED_OUT);
  LOCKED(sign_in_find("nowhere", found, NULL));
  UNTIL(founds == 1);
  CHECK(!strcmp(found_problem, "No Matrix server at nowhere"));
  LOCKED(sign_in_find("old", found, NULL));
  UNTIL(founds == 2);
  CHECK(!strcmp(found_problem, "old doesn't support sliding sync"));
  LOCKED(sign_in_find(" word ", found, NULL));
  UNTIL(founds == 3);
  CHECK(!*found_problem && how_found.password && !how_found.oauth);

  LOCKED(sign_in_password("mira", "wrong", signed_in, NULL); CHECK(you()->are == YOU_SIGNING_IN));
  UNTIL(signs == 1);
  CHECK(!strcmp(sign_in_problem, "Wrong username or password") && you()->are == YOU_SIGNED_OUT && !in_chain());

  web_gives_up = 1;
  LOCKED(sign_in_web(signed_in, NULL));
  UNTIL(signs == 2);
  CHECK(!strcmp(sign_in_problem, "") && you()->are == YOU_SIGNED_OUT);
  web_gives_up = 0;
  LOCKED(sign_in_web(signed_in, NULL));
  UNTIL(signs == 3);
  CHECK(!sign_in_problem && you()->are == YOU_READY && in_chain() && folders() == 1);
  UNTIL(you()->name && you()->known && you()->verified == 1);
  CHECK(!strcmp(you()->id, "@mira:x.org") && !strcmp(you()->name, "Mira") && !you()->face && you()->syncing && you()->recovery == RECOVERY_ON && you()->other_devices == 0);
  UNTIL(pushers == 1);
  sign_out();
  CHECK(logouts == 1 && !you()->id && !room("!r1") && badge == 0);

  chain_fails = 1;                                            // it can't be kept: it is over, here and at the server
  LOCKED(sign_in_password("mira", "word", signed_in, NULL));
  UNTIL(signs == 4);
  CHECK(sign_in_problem && you()->are == YOU_SIGNED_OUT);
  UNTIL(logouts == 2 && !folders() && engines_open == 0);
  chain_fails = 0;

  open_fails = 1;
  LOCKED(sign_in_password("mira", "word", signed_in, NULL));
  UNTIL(signs == 5);
  CHECK(!strcmp(sign_in_problem, "The disk is broken") && you()->are == YOU_SIGNED_OUT && !in_chain());
  open_fails = 0;
}

static void test_rooms(void) {
  sign_in();
  Section s[4];
  az_lock();
  CHECK(rooms_sections(NULL, s) == 2 && s[0].group == GROUP_INVITES && s[0].count == 1 && s[1].group == GROUP_RECENT && s[1].count == 5);
  const Chat *r = got_room("!r1");
  CHECK(r->dm && !strcmp(r->with, "@them:x.org") && !strcmp(r->face, "mxc://x/face") && r->pinned_count == 2 && !strcmp(r->pinned[1], "$b") && !strcmp(r->latest.who, "@them:x.org"));
  CHECK(r->message.at == 999 && room_badge(r).count == 3 && room_badge(r).mention && rooms_waiting(NULL) == 1 && rooms_waiting("!r1") == 0 && badge == 3);
  az_unlock();
  const Space *const *all;
  UNTIL(spaces(&all) == 3 && all[0]->editable);
  az_lock();
  CHECK(!all[1]->editable && all[2]->editable && spaces_top(&all) == 2);
  CHECK(!strcmp(space_of("!r2")->id, "!deep") && !strcmp(space_of("!r1")->id, "!work") && !space_of("!r0"));
  CHECK(rooms_sections("!work", s) == 1 && s[0].count == 2 && rooms_sections("!gone", s) == 0);
  int mentions, chats;
  space_badge(space_of("!r1"), &mentions, &chats);
  CHECK(mentions == 3 && chats == 1);

  // Two at once on one chat, and a message that comes meanwhile: all of it shows. The server says no: only what was tapped goes.
  refuse = 1, slow_ms = 20;
  uint64_t turn = rooms_turn();
  room_favourite("!r1", true);
  room_tell("!r1", TELLS_NOTHING);
  r = got_room("!r1");
  CHECK(r->favourite && r->tells == TELLS_NOTHING && rooms_turn() != turn && badge == 0 && rooms_waiting(NULL) == 0);
  CHECK(rooms_sections(NULL, s) == 3 && s[1].group == GROUP_PINNED && s[1].rooms[0] == r);
  az_unlock();
  world(newer);
  UNTIL(!strcmp(room("!r1")->latest.text, "newer"));
  LOCKED(CHECK(room("!r1")->favourite && room("!r1")->tells == TELLS_NOTHING));
  UNTIL(problems == 2);
  LOCKED(CHECK(!strcmp(problem_said, "You can’t do that")));     // not its code
  LOCKED(CHECK(!first_back.favourite && first_back.tells == TELLS_NOTHING));   // each is taken back alone
  LOCKED(CHECK(room("!r1")->tells == TELLS_DEFAULT && badge == 3));

  // Out of a list and back into it.
  LOCKED(room_leave("!r5", NULL, NULL); CHECK(rooms_sections(NULL, s) == 1 && room("!r5")));
  UNTIL(problems == 3);
  LOCKED(CHECK(rooms_sections(NULL, s) == 2));

  // The spaces: moved, their order, and back.
  LOCKED(room_to_space("!r2", "!home"); CHECK(!strcmp(space_of("!r2")->id, "!home")); CHECK(spaces(&all) == 3 && all[0]->inside_count == 2 && !all[1]->inside_count));
  UNTIL(problems == 4);
  LOCKED(CHECK(!strcmp(space_of("!r2")->id, "!deep")));
  LOCKED(space_move("!home", "!work"); spaces_top(&all); CHECK(!strcmp(all[0]->id, "!home")));
  UNTIL(problems == 5);
  LOCKED(spaces_top(&all); CHECK(!strcmp(all[0]->id, "!work")));

  // And when it says yes.
  refuse = 0;
  LOCKED(room_read("!r1"); room_low("!r2", true); space_move("!home", "!work"));
  LOCKED(CHECK(badge == 0 && !room("!r1")->unread && room("!r2")->low));
  UNTIL_THERE((flags_of("!r1"), peeked_account.order));
  usleep(60000);
  LOCKED(CHECK(badge == 0 && !room("!r1")->unread && room("!r2")->low && problems == 5); spaces_top(&all); CHECK(!strcmp(all[0]->id, "!home")));
  LOCKED(room_leave("!r5", NULL, NULL));
  UNTIL(!room("!r5"));
  LOCKED(room_wrote("!r1"));
  UNTIL(suggested == 1);
  slow_ms = 0;

  // Nothing that is seen is another: no other number.
  usleep(20000);
  LOCKED(turn = rooms_turn());
  world(nothing);
  usleep(20000);
  LOCKED(CHECK(rooms_turn() == turn));
}

static _Atomic int members_got;
static void got_members(void *of, const char *problem, const Member *m, int n) {
  CHECK(!problem && n == 2 && !strcmp(m[0].name, "A") && m[0].power == 100 && !m[1].name && !strcmp(m[1].face, "mxc://b") && !strcmp(m[1].membership, "invite"));
  members_got++;
}
static void test_people(void) {
  LOCKED(members("!r1", got_members, NULL));
  UNTIL(members_got == 1);
  char id[16][24];
  for (int i = 0; i < 16; i++) snprintf(id[i], 24, "@p%d:x.org", i);
  slow_ms = 10;
  presence_most = 0;
  for (int frame = 0; frame < 64; frame++) {
    LOCKED(for (int i = 0; i < 16; i++) here(id[i]));
    usleep(8000);
  }
  CHECK(presence_asked == 16 && presence_most <= 4);          // each once, four at a time
  LOCKED(CHECK(here(id[3]) == HERE_AWAY); wakes_in = 0; here(id[3]); CHECK(wakes_in > 50 && wakes_in < 61));   // online, but not for ten minutes
  Color none = {0, 0, 0, 0};
  LOCKED(name_color(id[0], true, none));
  UNTIL(name_color(id[0], true, none).r == 1 && name_color(id[0], false, none).a == 1);
  CHECK(!strcmp(short_name("@mira:x.org"), "mira"));
  refuse = 1;
  int was = problems;
  LOCKED(name_color_set("#00ff00", "#008800"); CHECK(name_color("@mira:x.org", true, none).g == 1));
  UNTIL(problems == was + 1);
  LOCKED(CHECK(!name_color("@mira:x.org", true, none).a));

  LOCKED(reactions_set(0, "😂"); CHECK(!strcmp(reactions[0], "😂") && !strcmp(reactions[2], "❤️")));
  UNTIL(problems == was + 2);
  LOCKED(CHECK(!strcmp(reactions[0], "❤️") && !strcmp(reactions[2], "😂")));
  LOCKED(you_privacy(0, -1, -1); CHECK(!you()->receipts && you()->typing));
  UNTIL(problems == was + 3 && you()->receipts);
  refuse = 0;
  LOCKED(reactions_move(0, 3); reactions_set(1, "🎉"); you_privacy(-1, 0, -1));
  LOCKED(CHECK(!strcmp(reactions[3], "❤️") && !strcmp(reactions[1], "🎉") && !strcmp(reactions[0], "👍")));
  UNTIL_THERE((flags_of("!r1"), !peeked_account.typing));
  usleep(60000);
  LOCKED(CHECK(!strcmp(reactions[3], "❤️") && !strcmp(reactions[1], "🎉") && !you()->typing && you()->receipts && problems == was + 3));
  slow_ms = 0;
}

static void test_background(void) {
  int was = opens_seen;
  go_front(false);
  UNTIL(engines_open == 0 && !held);
  go_front(true);
  UNTIL(engines_open == 1 && opens_seen == was + 1);
  LOCKED(CHECK(rooms_loaded() && room("!r1") && you()->are == YOU_READY));

  // What is on its way out goes first, but not beyond the time there is.
  LOCKED(busy(1));
  go_front(false);
  usleep(60000);
  CHECK(engines_open == 1 && held);
  LOCKED(busy(-1));
  UNTIL(engines_open == 0 && !held);
  go_front(true);
  UNTIL(engines_open == 1);
  time_left = 8.1;
  LOCKED(busy(1));
  go_front(false);
  UNTIL(engines_open == 0 && !held);
  go_front(true);
  LOCKED(busy(-1));
  time_left = 30;
  UNTIL(engines_open == 1);
  world(sends);
  UNTIL(room("!r0")->latest.sending);
  go_front(false);
  usleep(60000);
  CHECK(engines_open == 1 && held);
  world(sent);
  UNTIL(engines_open == 0 && !held);

  // A notification is answered while the app is away: open for as long, and closed again; nobody is told that you are here.
  LOCKED(you_work(1));
  CHECK(held);
  UNTIL(engines_open == 1);
  LOCKED(CHECK(!in_front()); room_favourite("!r2", true));
  UNTIL_THERE(flags_of("!r2") & 16);
  usleep(60000);
  CHECK(engines_open == 1 && held);
  LOCKED(you_work(-1));
  UNTIL(engines_open == 0 && !held);
  // The app is opened meanwhile, and stays so.
  LOCKED(you_work(1));
  go_front(true);
  LOCKED(you_work(-1));
  UNTIL(engines_open == 1);
  usleep(60000);
  CHECK(engines_open == 1);
  go_front(false);
  UNTIL(engines_open == 0 && !held);

  // iOS's time is up, with something still on its way out: the store is closed all the same, and the app held until it is. An answer that is under way can't keep it open.
  time_left = 1e6;                                            // as iOS says it while sound plays
  go_front(true);
  UNTIL(engines_open == 1);
  LOCKED(busy(1));
  go_front(false);
  usleep(60000);
  CHECK(engines_open == 1 && held);
  LOCKED(you_out_of_time(); CHECK(held));
  UNTIL(engines_open == 0 && !held);
  LOCKED(busy(-1); you_work(1));
  UNTIL(engines_open == 1);
  LOCKED(you_out_of_time());
  UNTIL(engines_open == 0 && !held);
  LOCKED(you_work(-1); you_work(1));                          // the next one has its own time
  UNTIL(engines_open == 1);
  LOCKED(you_work(-1));
  UNTIL(engines_open == 0 && !held);
  go_front(true);
  UNTIL(engines_open == 1);
  LOCKED(you_out_of_time());                                  // too late: the app is in front again
  usleep(60000);
  CHECK(engines_open == 1);
  go_front(false);
  time_left = 30;
  UNTIL(engines_open == 0 && !held);

  // Tapped while it was closed: it is asked once it is open.
  LOCKED(room_favourite("!r3", true); CHECK(room("!r3")->favourite));
  go_front(true);
  UNTIL_THERE(flags_of("!r3") & 16);

  // Opening again fails, and is tried again.
  go_front(false);
  UNTIL(engines_open == 0 && !held);
  open_fails = 1;
  go_front(true);
  UNTIL(you()->offline);
  open_fails = 0;
  go_front(false), go_front(true);                            // sooner than the wait
  UNTIL(engines_open == 1);
  sign_out();
}

// An account that is there and couldn't be opened: `Try again` and `Sign out` are what is offered.
static void to_failed(void) {
  sign_in();
  chain_delete_fails = 1;
  int was = deleted;
  LOCKED(you_sign_out());
  UNTIL(you()->are == YOU_FAILED && engines_open == 0 && !folders() && deleted > was);
  chain_delete_fails = 0;
  char path[600];
  AzaArena a = {};
  snprintf(path, sizeof path, "%s/%s", folder, aza_json_str(aza_json_get(aza_json_read(&a, aza_str(chain), NULL), "folder")).at);
  aza_arena_free(&a);
  aza_make_folders(path, NULL);
  open_fails = 1;
  LOCKED(you_boot());
  UNTIL(you()->are == YOU_FAILED && you()->why && !strcmp(you()->why, "Chat couldn't open your chats"));
  CHECK(in_chain() && folders() == 1);                        // nothing of it is lost
  open_fails = 0;
  open_offline = 1;                                           // only the network is gone: not a word about his chats
  LOCKED(you_boot());
  UNTIL(you()->are == YOU_FAILED && !strcmp(you()->why, "Can't reach the server"));
  open_offline = 0;
}
static void test_leaving(void) {
  to_failed();
  LOCKED(you_boot());
  UNTIL(you()->are == YOU_READY);
  sign_out();

  to_failed();                                                // while the Keychain is read: it is opened only to be ended
  int was = logouts;
  LOCKED(you_boot(); you_sign_out());
  UNTIL(you()->are == YOU_SIGNED_OUT && !in_chain() && engines_open == 0 && !folders() && logouts == was + 1);

  to_failed();                                                // while its files open
  was = logouts;
  slow_ms = 50;
  LOCKED(you_boot());
  UNTIL(you()->are == YOU_OPENING);
  LOCKED(you_sign_out());
  slow_ms = 0;
  UNTIL(!in_chain() && engines_open == 0 && !folders() && logouts == was + 1);
  usleep(50000);
  CHECK(you()->are == YOU_SIGNED_OUT);                        // and it doesn't come back

  to_failed();                                                // one that never opens again goes too
  was = logouts;
  open_fails = 1;
  LOCKED(you_sign_out());
  UNTIL(!in_chain() && !folders());
  open_fails = 0;
  CHECK(you()->are == YOU_SIGNED_OUT && logouts == was);

  to_failed();                                                // away while it opens: it is closed again before the app sleeps
  slow_ms = 30;
  LOCKED(you_boot());
  UNTIL(you()->are == YOU_OPENING);
  go_front(false);
  CHECK(held);
  UNTIL(engines_open == 0 && !held);
  slow_ms = 0;
  go_front(true);
  UNTIL(engines_open == 1);
  // Signed out and away at once: held until the files are gone.
  slow_ms = 30;
  LOCKED(you_sign_out());
  go_front(false);
  UNTIL(!held && engines_open == 0);
  CHECK(!folders());
  slow_ms = 0;
  go_front(true);

  // Tapped, and away at once: it goes out before the files are closed.
  sign_in();
  int bad = problems;
  slow_ms = 20;
  LOCKED(room_favourite("!r2", true); room_read("!r2"));
  go_front(false);
  UNTIL(engines_open == 0 && !held);
  CHECK(problems == bad && flags_of("!r2") & 16);
  slow_ms = 0;
  go_front(true);
  UNTIL(engines_open == 1);
  sign_out();
}

// ---- the server ends a session: everything stays, for whoever it belongs to
static int places_kept(void) {                                // each opens with the key that is written down, and nobody else's is there
  AzaArena a = {};
  pthread_mutex_lock(&chain_lock);
  const AzaJson *one = chain ? aza_json_read(&a, aza_put_str(&a, aza_str(chain)), NULL) : NULL, *more = chain_before ? aza_json_read(&a, aza_put_str(&a, aza_str(chain_before)), NULL) : NULL;
  pthread_mutex_unlock(&chain_lock);
  const AzaJson *all[64];
  int n = 0, good = 0;
  if (one) all[n++] = one;
  AZA_EACH(o, more) if (n < 64 && !(one && aza_same(aza_json_str(aza_json_get(o, "folder")), aza_json_str(aza_json_get(one, "folder"))))) all[n++] = o;
  for (int i = 0; i < n; i++) {
    char path[600], hex[65] = "";
    snprintf(path, sizeof path, "%s/%.*s", folder, AZA_ARG(aza_json_str(aza_json_get(all[i], "folder"))));
    AzaBuf key = {};
    CHECK(aza_from_base64(&key, aza_json_str(aza_json_get(all[i], "key")), AZA_BASE64) && key.length == 32);
    for (int k = 0; k < 32; k++) snprintf(hex + k * 2, 3, "%02x", (uint8_t)key.at[k]);
    Store s = store_at(path);
    AzaStr user = aza_json_str(aza_json_get(all[i], "user"));
    good += s.there && !strcmp(s.key, hex) && (!user.at || aza_same(user, aza_str(s.user)));
    aza_free(&key);
  }
  aza_arena_free(&a);
  return good == n ? n : -1;
}
static void folder_now(char out[600]) {
  AzaArena a = {};
  pthread_mutex_lock(&chain_lock);
  strlcpy(out, chain ? aza_json_str(aza_json_get(aza_json_read(&a, aza_str(chain), NULL), "folder")).at : "", 600);
  pthread_mutex_unlock(&chain_lock);
  aza_arena_free(&a);
}
static void by_password(const char *user, const char *problem) {
  int was = signs;
  LOCKED(sign_in_password(user, "word", signed_in, NULL));
  UNTIL(signs > was);
  if (problem ? !sign_in_problem || strcmp(sign_in_problem, problem) : !!sign_in_problem) fprintf(stderr, "%s: %s\n", user, sign_in_problem ? sign_in_problem : "in"), abort();
  if (!problem) UNTIL(you()->are == YOU_READY && you()->verified == 1 && rooms_loaded());
}
static void by_web(const char *user, const char *problem) {
  int was = signs;
  strlcpy(web_user, user, sizeof web_user);
  LOCKED(sign_in_web(signed_in, NULL));
  UNTIL(signs > was);
  if (problem ? !sign_in_problem || strcmp(sign_in_problem, problem) : !!sign_in_problem) fprintf(stderr, "%s: %s\n", user, sign_in_problem ? sign_in_problem : "in"), abort();
  if (!problem) UNTIL(you()->are == YOU_READY && you()->verified == 1 && rooms_loaded());
}
static void nothing_new(void) {}
static void thrown_out(int how, const char *again) {
  signed_out_by_server = how;
  world(nothing_new);
  UNTIL(you()->are == YOU_SIGNED_OUT && engines_open == 0);
  LOCKED(CHECK(again ? you()->again && !strcmp(you()->again, again) && !strcmp(you()->again_server, "https://x.org") : !you()->again));
  signed_out_by_server = 0;
}
static void goes_out(int left) {
  LOCKED(you_sign_out());
  UNTIL(engines_open == 0 && !in_chain() && folders() == left && places_kept() == left);
}
static void test_again(void) {
  int f = founds, gone = ended_gone, out = logouts;
  LOCKED(sign_in_find("word", found, NULL));
  UNTIL(founds > f);

  char mine[600], now[600];
  by_password("mira", NULL);
  folder_now(mine);
  // Softly: her folder, her key and the item stay, nobody is told to delete, and what is being written was written down first.
  int kept = ended_keeping, fl = flushes;
  thrown_out(1, "@mira:x.org");
  LOCKED(CHECK(!you()->ended && !you()->id && !room("!r1")));
  CHECK(ended_keeping == kept + 1 && flushes == fl + 1 && ended_gone == gone && logouts == out && in_chain() && places_kept() == 1);
  by_password("mira", NULL);
  folder_now(now);
  CHECK(*last_on && !strcmp(mine, now) && !you()->again && folders() == 1 && places_kept() == 1 && !chain_before);

  // The wrong word, and a disk that fails for a moment: still asked, nothing gone.
  thrown_out(1, "@mira:x.org");
  int s = signs;
  LOCKED(sign_in_password("mira", "wrong", signed_in, NULL));
  UNTIL(signs > s);
  LOCKED(CHECK(you()->again && you()->are == YOU_SIGNED_OUT));
  open_fails = 1;
  by_password("mira", "The disk is broken");
  open_fails = 0;
  LOCKED(CHECK(you()->again && places_kept() == 1));

  // Somebody else: hers is moved aside, and opens again when she is back; his own sign-out leaves it alone.
  by_password("zoe", NULL);
  UNTIL(folders() == 2 && places_kept() == 2);
  folder_now(now);
  CHECK(strcmp(mine, now) && !strcmp(you()->id, "@zoe:x.org") && !you()->again);
  goes_out(1);
  CHECK(ended_gone == gone + 1);
  by_password("mira", NULL);
  folder_now(now);
  CHECK(!strcmp(mine, now) && places_kept() == 1 && folders() == 1);

  // On the web nobody knows who it will be. Not her: a store of their own.
  thrown_out(1, "@mira:x.org");
  by_web("@zoe:x.org", NULL);
  UNTIL(folders() == 2 && places_kept() == 2);
  // Her, when the other was expected: that sign-in is given back, and the next is hers.
  thrown_out(1, "@zoe:x.org");
  out = logouts;
  by_web("@mira:x.org", "Sign in once more as @mira:x.org: your messages from before are still here");
  UNTIL(logouts == out + 1 && folders() == 2 && places_kept() == 2);
  by_web("@mira:x.org", NULL);
  folder_now(now);
  CHECK(!strcmp(mine, now) && folders() == 2 && places_kept() == 2);

  // The Keychain can't be written: no store is opened that couldn't be found again, and nobody is written over.
  goes_out(1);
  by_password("zoe", NULL);
  thrown_out(1, "@zoe:x.org");
  gone = ended_gone;
  chain_set_fails = 1;
  by_password("mira", "Chat couldn’t access the saved account");
  chain_set_fails = 0;
  UNTIL(engines_open == 0 && folders() == 1 && places_kept() == 1);
  LOCKED(CHECK(you()->again && !strcmp(you()->again, "@zoe:x.org") && ended_gone == gone));   // what is hers isn't deleted for somebody who never got in
  by_password("zoe", NULL);

  // For good, and all of it is at the server: it goes. Not all of it: asked first.
  UNTIL(you()->recovery == RECOVERY_ON);
  thrown_out(2, NULL);
  UNTIL(!in_chain() && !folders());
  unsafe = true;
  by_password("mira", NULL);
  UNTIL(you()->recovery == RECOVERY_INCOMPLETE);
  thrown_out(2, "@mira:x.org");
  LOCKED(CHECK(you()->ended));
  CHECK(folders() == 1 && places_kept() == 1);
  by_password("mira", NULL);                                  // kept: she goes on
  LOCKED(CHECK(!you()->ended));
  CHECK(folders() == 1);
  UNTIL(you()->recovery == RECOVERY_INCOMPLETE);
  thrown_out(2, "@mira:x.org");
  gone = ended_gone;
  LOCKED(you_forget(); CHECK(!you()->again && !you()->ended));   // it may go
  UNTIL(!in_chain() && !folders() && engines_open == 0);
  CHECK(ended_gone == gone + 1);
  unsafe = false;

  // A store that has lost its session, at a start: hers all the same.
  to_failed();
  folder_now(mine);
  not_signed_in = 1;
  LOCKED(you_boot());
  UNTIL(you()->are == YOU_SIGNED_OUT && you()->again);
  CHECK(folders() == 1 && in_chain());
  not_signed_in = 0;
  by_password("mira", NULL);
  folder_now(now);
  CHECK(!strcmp(mine, now) && folders() == 1);
  sign_out();
}

// Somebody whose store waits signs in again, and gives it up at the moment it is written down: the store waits as before, and its key with it. (The storm's seed 7 with
// ORDER=sim: the key was in neither place.)
static void gives_up(void) { LOCKED(you_sign_out()); }
static void test_given_up(void) {
  char mine[600], now[600];
  for (int others = 0; others < 2; others++) {                // nobody else is here; or zoe is, and waits too
    by_password("mira", NULL);
    folder_now(mine);
    thrown_out(1, "@mira:x.org");
    by_password("zoe", NULL);
    if (others) thrown_out(1, "@zoe:x.org");
    else goes_out(1);
    int was = signs;
    as_it_is_kept = gives_up;
    LOCKED(sign_in_password("mira", "word", signed_in, NULL));
    UNTIL(signs > was && !as_it_is_kept && engines_open == 0 && you()->are == YOU_SIGNED_OUT);
    UNTIL(folders() == 1 + others && places_kept() == 1 + others);
    by_password("mira", NULL);
    folder_now(now);
    CHECK(!strcmp(mine, now));
    goes_out(others);
    if (others) by_password("zoe", NULL), goes_out(0);
  }
  // Zoe is new and gives up as hers is written down: mira, who was moved aside for her, is where she was. Then she is forgotten, and her key is nowhere.
  by_password("mira", NULL);
  thrown_out(1, "@mira:x.org");
  int was = signs;
  as_it_is_kept = gives_up;
  LOCKED(sign_in_password("zoe", "word", signed_in, NULL));
  UNTIL(signs > was && !as_it_is_kept && engines_open == 0 && you()->are == YOU_SIGNED_OUT && folders() == 1);
  UNTIL(places_kept() == 1);
  LOCKED(you_forget());
  UNTIL(engines_open == 0 && !folders() && !in_chain() && !chain_before);
}
static void test_failing(void) {
  // Signing in deletes nothing that was here before: not a store that nobody has the key of any more, and nothing else.
  char old[512], other[512];
  snprintf(old, sizeof old, "%s/chat/0A111111-1111-4111-8111-111111111111", folder), snprintf(other, sizeof other, "%s/chat/kept", folder);
  aza_make_folders(old, NULL), aza_make_folders(other, NULL);
  sign_in();
  CHECK(aza_exists(old) && aza_exists(other) && folders() == 3 && engines_open == 1);
  aza_remove_tree(old), aza_remove_tree(other);
  // The server ends it: nothing is asked of it, and nothing is left.
  int was = logouts;
  signed_out_by_server = 2;
  go_front(false);
  UNTIL(engines_open == 0);
  go_front(true);
  UNTIL(you()->are == YOU_SIGNED_OUT && !in_chain() && engines_open == 0 && !folders());
  CHECK(logouts == was);
  signed_out_by_server = 0;

  // The Keychain can't forget it: said, and can be tried again.
  sign_in();
  chain_delete_fails = 1;
  LOCKED(you_sign_out());
  UNTIL(you()->are == YOU_FAILED && engines_open == 0);
  chain_delete_fails = 0;
  // Its store is gone: "Try again" finds nobody signed in, and deletes nothing.
  LOCKED(you_boot());
  UNTIL(you()->are == YOU_SIGNED_OUT);
  CHECK(in_chain());
  sign_in();

  // Before the phone was first unlocked there may be an account.
  char *kept = strdup(chain);
  sign_out();
  chain = kept;
  char path[600];
  AzaArena a = {};
  snprintf(path, sizeof path, "%s/%s", folder, aza_json_str(aza_json_get(aza_json_read(&a, aza_str(kept), NULL), "folder")).at);
  aza_arena_free(&a);
  chain_delete_fails = 1, chain_locked = 1;
  LOCKED(you_boot());                                         // signed out: nothing to boot
  CHECK(you()->are == YOU_SIGNED_OUT);
  by_password("mira", "Chat couldn’t access the saved account");   // whoever is in there can't be seen, and isn't written over
  UNTIL(engines_open == 0 && !folders());
  chain_locked = 0;
  CHECK(in_chain() && !chain_before);
  pthread_mutex_lock(&chain_lock), free(chain), chain = NULL, pthread_mutex_unlock(&chain_lock);
  by_password("mira", NULL);
  LOCKED(you_sign_out());
  UNTIL(you()->are == YOU_FAILED && engines_open == 0 && !folders());
  chain_locked = 1, unlocked_f = NULL;
  aza_make_folders(path, NULL);
  LOCKED(you_boot());
  UNTIL(unlocked_f != NULL);
  usleep(20000);
  CHECK(engines_open == 0);
  pthread_mutex_lock(&chain_lock), free(chain), chain = NULL;
  AzaBuf b = {};
  aza_add_format(&b, "{\"folder\":\"chat\\/%s\",\"key\":\"AAECAwQFBgcICQoLDA0ODxAREhMUFRYXGBkaGxwdHh8=\"}", strrchr(path, '/') + 1);   // as Swift wrote it
  chain = b.at;
  pthread_mutex_unlock(&chain_lock);
  chain_locked = chain_delete_fails = 0;
  LOCKED(unlocked_f());
  UNTIL(you()->are == YOU_READY);
  go_front(false);
  UNTIL(engines_open == 0);
  go_front(true);
  UNTIL(engines_open == 1);
  sign_out();
}

// Everything at once and at any moment, and in the end it is as it should be.
static FakeRoom server_has[64];
static int server_count;
static void look_at_server(void) {                            // on its own thread, which may still be busy with what was tapped
  server_count = W.count;
  CHECK(server_count <= 64);
  memcpy(server_has, W.rooms, (size_t)server_count * sizeof *server_has);
}
static bool as_the_world(void) {
  world(look_at_server);
  bool same = true;
  az_lock();
  for (int i = 0; i < server_count && same; i++) {
    const Chat *r = room(server_has[i].id);
    same = r && r->unread == server_has[i].unread && r->favourite == !!(server_has[i].flags & 16) && r->low == !!(server_has[i].flags & 32);
  }
  az_unlock();
  return same;
}
static void test_storm(unsigned seed) {
  srandom(seed);
  world(rooms_reset);
  for (int i = 0; i < 400; i++) {
    slow_ms = random() % 4 == 0 ? (int)(random() % 5) : 0;
    refuse = random() % 4 == 0;
    char id[8];
    snprintf(id, sizeof id, "!r%ld", random() % 6);
    if (random() % 16 == 0) unsafe = random() % 2, signed_out_by_server = 1 + (random() % 3 == 0), world(nothing_new), signed_out_by_server = 0;
    switch (random() % 14) {
      case 0: if (random() % 2) LOCKED(you_sign_out()); else if (random() % 4 == 0) LOCKED(you_forget()); break;
      case 1: case 2: go_front(false); break;
      case 3: case 4: case 5: go_front(true); break;
      case 6: LOCKED(if (you()->are == YOU_SIGNED_OUT) { if (random() % 3) sign_in_password(random() % 3 ? "mira" : "zoe", "word", signed_in, NULL); else strlcpy(web_user, random() % 2 ? "@mira:x.org" : "@zoe:x.org", sizeof web_user), sign_in_web(signed_in, NULL); }); break;
      case 7: LOCKED(room_favourite(id, random() % 2)); break;
      case 8: LOCKED(room_read(id); room_low(id, random() % 2)); break;
      case 9: LOCKED(room_to_space(id, "!home"); space_move("!home", "!work")); break;
      case 10: LOCKED(reactions_move((int)(random() % 4), (int)(random() % 4)); you_privacy((int)(random() % 2), -1, -1)); break;
      case 11: {
        world(more);
        break;
      }
      case 12: LOCKED(for (int k = 0; k < 8; k++) { char p[24]; snprintf(p, 24, "@q%ld:x", random() % 2000); here(p); name_color(p, true, (Color){}); }); break;
      case 13: LOCKED(Section s[4]; int n = rooms_sections(random() % 2 ? NULL : "!work", s); for (int k = 0; k < n; k++) for (int j = 0; j < s[k].count; j++) CHECK(s[k].rooms[j] == room(s[k].rooms[j]->id))); break;
    }
    if (random() % 3 == 0) usleep((useconds_t)(random() % 3000));
  }
  slow_ms = refuse = 0;
  go_front(true);
  UNTIL(signs == begun_in && (you()->are == YOU_READY || you()->are == YOU_SIGNED_OUT));
  if (you()->are == YOU_READY) {
    UNTIL(engines_open == 1 && in_chain() && rooms_loaded());
    world(agree);
    UNTIL_THERE(as_the_world());                                    // nothing that was tapped lies over it any more
    UNTIL(folders() == places_kept());
    LOCKED(you_sign_out());
  }
  // Whoever is still here has a store that opens with their key, and there is none without: sign in as each, and out. Somebody may have several: who comes by the web isn't
  // known before, so they may come as another device than the one they were, and nothing is deleted unasked. Each of them is found again in its turn.
  UNTIL(engines_open == 0 && folders() == places_kept());
  for (int who = 0, left = folders(), idle = 0; left; who = !who) {
    by_password(who ? "zoe" : "mira", NULL);
    LOCKED(you_sign_out());
    UNTIL(engines_open == 0 && !in_chain() && folders() == places_kept());
    int now = folders();
    CHECK(now <= left && (idle = now < left ? 0 : idle + 1) < 2);
    left = now;
  }
  UNTIL(engines_open == 0 && !in_chain() && !folders() && !chain_before);
}

static void one_more(void) { FakeRoom *r = &W.rooms[random() % W.count]; r->unread++, touched(r); }
static void to_top(void) { FakeRoom r = W.rooms[1999]; memmove(W.rooms + 1, W.rooms, 1999 * sizeof r); W.rooms[0] = r, W.rooms[0].at++, touched(&W.rooms[0]); }
static void held_for(const char *what, void (*f)(void)) {
  usleep(20000);
  double before;
  LOCKED(before = all_held, longest = 0);
  for (int i = 0; i < 128; i++) world(f);
  usleep(20000);
  double all, most;
  LOCKED(all = all_held - before, most = longest);
  fprintf(stderr, "2000 chats, %s: the lock is held %.1f us, at most %.1f\n", what, all / 128, most);
}
static void test_many(void) {
  rooms_reset();
  W.count = 2000;
  for (int i = 0; i < 2000; i++) {
    W.rooms[i] = (FakeRoom){.version = 1, .at = 5000 - i, .flags = i % 50 == 0 ? 16 : 0};
    snprintf(W.rooms[i].id, 32, "!room%d:x.org", i), snprintf(W.rooms[i].name, 32, "Room number %d", i), strcpy(W.rooms[i].text, "what was said last");
  }
  LOCKED(longest = 0);
  sign_in();
  fprintf(stderr, "2000 chats, the first of them: the lock is held at most %.0f us\n", longest);
  held_for("one row changes", one_more), held_for("one goes to the top", to_top);
  Section s[4];
  az_lock();
  double t = now_us();
  rooms_sections(NULL, s);
  double made = now_us() - t;
  t = now_us();
  for (int i = 0; i < 1000; i++) rooms_sections(NULL, s);
  double again = (now_us() - t) / 1000;
  t = now_us();
  for (int i = 0; i < 1000; i++) room(W.rooms[i].id);
  double looked = (now_us() - t) / 1000;
  t = now_us();
  room_unread("!room700:x.org");
  double one = now_us() - t;
  CHECK(s[0].count == 40 && s[1].count == 1960 && room("!room700:x.org")->marked);
  az_unlock();
  fprintf(stderr, "2000 chats: sections made %.0f us, asked again %.3f us, one chat by id %.3f us, one row changed %.1f us\n", made, again, looked, one);
  usleep(50000);
  sign_out();
}

int main(int argc, char **argv) {
  pthread_mutexattr_t a;
  pthread_mutexattr_init(&a), pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE), pthread_mutex_init(&big, &a);
  snprintf(folder, sizeof folder, "%s/chat-session-%d", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp", getpid());
  mill = aza_pool_new("engine", 1), phone = aza_pool_new("phone", 1);
  test_words();
  when_ended(told_ended);
  world(rooms_reset);
  if (argc > 2) {                                             // storm SEED: tests/order.sh
    LOCKED(you_boot());
    UNTIL(you()->are == YOU_SIGNED_OUT);
    LOCKED(sign_in_find("word", found, NULL));               // as the sign-in page does: whose stores are here is known by their server
    UNTIL(founds == 1);
    test_storm((unsigned)atoi(argv[2]));
    aza_remove_tree(folder);
    return 0;
  }
  test_signing_in(), fprintf(stderr, "signing_in\n");
  test_rooms(), fprintf(stderr, "rooms\n");
  test_people(), fprintf(stderr, "people\n");
  test_background(), fprintf(stderr, "background\n");
  test_leaving(), fprintf(stderr, "leaving\n");
  test_again(), fprintf(stderr, "again\n");
  test_given_up(), fprintf(stderr, "given up\n");
  test_failing(), fprintf(stderr, "failing\n");
  for (int i = 1; i <= (argc > 1 ? atoi(argv[1]) : 8); i++) test_storm((unsigned)i), fprintf(stderr, "storm %d\n", i);
  test_many(), fprintf(stderr, "many\n");
  aza_remove_tree(folder);
  puts("session: ok");
}
#endif
