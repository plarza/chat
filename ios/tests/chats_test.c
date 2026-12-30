// The list of chats and what is reached from it, as somebody goes through it: the real core and interface on the made-up account, without a window or a GPU.
//   ios/tests/build.sh; cd ios; O=build/mac/objects; B=../.deps/protocol/c/base; E=../.deps/ui/engine
//   tests/build.sh with sh -c "clang -std=gnu23 -g -DTEST_CHATS -Icore -Iui -Ihost -Itests -I../sdk/include -I$B -I$E/src tests/chats_test.c $(ls $O/*.o | grep -v main.m) -Wl,-undefined,dynamic_lookup -lsqlite3 -lz -licucore -framework … -o build/mac/chats_test"
//   build/mac/chats_test [N more chats]
#ifdef TEST_CHATS
#include "app.h"
#include "fake.h"
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

static AzApp app;
static float W = 402, H = 874, keyboard;
static double now = 1000;
static int bad, checks;
#define IS(x) (checks++, (x) ? (void)0 : (void)(bad++, printf("%d: not so: %s\n", __LINE__, #x)))
void az_system_letters(void);
extern float (*az_keyboard_stand_in)(void);
static float keys(void) { return keyboard; }

static double ms(void) {                                      // of this thread's own: whatever else the Mac is busy with isn't ours
  struct timespec t;
  clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
  return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}
static bool frame(double *cost) {
  now += 1 / 120.;
  az_lock();
  double t = ms();
  bool more = app.step(1 / 120.f, now);
  az_begin(W, H, 3, now);
  app.draw(W, H, 3, now, (Rect){0, 59, W, H - 93});
  az_end();
  if (cost) *cost = ms() - t;
  az_unlock();
  return more;
}
static void rest(void) {
  for (int i = 0; i < 480; i++) {
    bool more = frame(NULL);
    if (i % 16 == 0) fake_settle();
    if (!more && i > 32) break;
  }
}
static void touch(AzPhase p, float x, float y) { az_lock(), app.touch(p, x, y, now), az_unlock(); }
static const AzHot *named(const char *name) {                 // or that begins with it
  int n;
  const AzHot *all = az_hots(&n);
  for (int how = 0; how < 2; how++)
    for (int i = n; i-- > az_hots_above();)
      if (all[i].label && (how ? !strncmp(all[i].label, name, strlen(name)) : !strcmp(all[i].label, name))) return all + i;
  return NULL;
}
static Rect place(const char *name) {
  frame(NULL);
  const AzHot *h = named(name);
  return h ? h->r : (Rect){-1, -1, 0, 0};
}
static void tells(void) {                                    // what is there, where something isn't as it should be
  int n;
  const AzHot *all = az_hots(&n);
  for (int i = az_hots_above(); i < n; i++) printf("  %d %d  %.0f %.0f %.0f %.0f  %s\n", all[i].what, all[i].n, all[i].r.x, all[i].r.y, all[i].r.w, all[i].r.h, all[i].label ? all[i].label : "");
}
static bool tap(const char *name) {
  Rect r = place(name);
  if (r.w <= 0) return printf("nothing here is called “%s”\n", name), bad++, false;
  touch(AZ_TOUCH, r.x + r.w / 2, r.y + r.h / 2);
  for (int i = 0; i < 6; i++) frame(NULL);
  touch(AZ_UP, r.x + r.w / 2, r.y + r.h / 2);
  rest();
  return true;
}
static void drag(float x, float y, float dx, float dy, int n, bool rests) {
  touch(AZ_TOUCH, x, y);
  for (int i = 1; i <= n; i++) frame(NULL), touch(AZ_MOVE, x + dx * i / n, y + dy * i / n);
  for (int i = 0; rests && i < 24; i++) frame(NULL), touch(AZ_MOVE, x + dx, y + dy);
  touch(AZ_UP, x + dx, y + dy);
  rest();
}
static void types(const char *text) { az_lock(), az_text_changed(text), az_unlock(), rest(); }
static int count(const char *in, const char *what) {
  int n = 0;
  for (const char *at = in; (at = strstr(at, what)); at++) n++;
  return n;
}
static bool did(const char *what) { return strstr(fake_did, what) != NULL; }
static void back(void) {
  az_lock();
  for (int i = 0; i < 16 && az_back(); i++) {}
  az_unlock();
  rest();
}
static void all_on_the_screen(int line) {                     // and none so small that it can't be hit
  frame(NULL);
  int n;
  const AzHot *all = az_hots(&n);
  for (int i = az_hots_above(); i < n; i++) {
    Rect r = all[i].r;
    if (!all[i].label || !*all[i].label) continue;
    checks++;
    if (r.x < -.5f || r.x + r.w > W + .5f || (r.w < 32 && r.x > 1 && r.x + r.w < W - 1)) bad++, printf("%d: “%s” stands at %.0f to %.0f\n", line, all[i].label, r.x, r.x + r.w);
  }
}

int main(int argc, char **argv) {
  setvbuf(stdout, NULL, _IOLBF, 0);
  AzaBuf font = {};
  if (!aza_read_file(&font, "../.deps/ui/engine/assets/SF.ttf", NULL)) return puts("run it from ios/"), 2;
  fake_more_chats = argc > 1 ? (uint32_t)atoi(argv[1]) : 1000;
  keychain_set("account", "{\"folder\":\"chat/made-up\",\"key\":\"AAECAwQFBgcICQoLDA0ODxAREhMUFRYXGBkaGxwdHh8=\"}");
  az_init(font.at, font.length);
  az_system_letters();
  az_keyboard_stand_in = keys;
  app = ui_open();
  az_lock(), looks_system(true), you_boot(), az_unlock();
  for (int i = 0; i < 1024 && !rooms_loaded(); i++) fake_settle(), frame(NULL), usleep(4096);   // the Keychain is read on a thread of its own
  rest(), fake_settle(), rest();
  az_lock();
  Section s[4];
  int n = rooms_sections(NULL, s), chats = 0;
  for (int i = 0; i < n; i++) chats += s[i].count;
  az_unlock();
  IS(chats > (int)fake_more_chats);
  all_on_the_screen(__LINE__);

  // ---- somebody writes: their chat goes up, but not from under a finger
  float first = place("quantum").y, general = place("general").y;
  IS(first > 0 && general > first);
  touch(AZ_TOUCH, 200, general + 20);
  frame(NULL);
  fake_say("!math-general:example.org", "mira", "up it goes"), fake_settle();
  for (int i = 0; i < 24; i++) frame(NULL);
  IS(place("general").y == general);
  IS(strstr(named("general")->label, "up it goes"));          // what it says is new all the same
  touch(AZ_GONE, 200, general + 20);
  frame(NULL), frame(NULL);
  float under_way = place("general").y;
  IS(under_way < general && under_way > first);               // it goes there, and isn't simply there
  rest();
  IS(place("general").y == first && place("quantum").y > first);

  // ---- scrolled down, what is read stays where it is
  drag(200, 700, 0, -500, 12, true);
  int hots;
  const AzHot *h = az_hots(&hots);
  char middle[256] = "";
  for (int i = 0; i < hots; i++)
    if (h[i].label && h[i].what == IN_CHATS && h[i].r.y > 300 && h[i].r.y < 500) az_copy_text(middle, sizeof middle, h[i].label);
  float was = place(middle).y;
  fake_say("!quantum:example.org", "mira", "and another"), fake_say("!more-900:example.org", "mira", "from far below"), fake_settle();
  frame(NULL), frame(NULL);
  IS(*middle && fabsf(place(middle).y - was) < 1);
  rest();
  IS(fabsf(place(middle).y - was) < 1);

  // ---- what it costs
  double cost[960], worst = 0, sum = 0;
  int costs = 0;
  for (int k = 0; k < 8; k++) {
    touch(AZ_TOUCH, 200, 700);
    for (int i = 0; i < 120 && costs < 960; i++) {
      if (i < 10) touch(AZ_MOVE, 200, 700 - i * 60);
      if (i == 10) touch(AZ_UP, 200, 100);
      if (i % 30 == 20) fake_say("!paradoxes:example.org", "mira", "while it moves");
      frame(cost + costs);
      sum += cost[costs], worst = cost[costs] > worst ? cost[costs] : worst, costs++;
    }
  }
  for (int i = 1; i < costs; i++)
    for (int k = i; k > 0 && cost[k] < cost[k - 1]; k--) { double t = cost[k]; cost[k] = cost[k - 1], cost[k - 1] = t; }
  printf("%d chats, thrown and written to: a frame %.2f ms, half of them under %.2f, 99%% under %.2f, the worst %.2f\n", chats, sum / costs, cost[costs / 2], cost[costs * 99 / 100], worst);
  for (int i = 0; i < 40; i++) drag(200, 200, 0, 600, 3, false);
  IS(place("New chat").w > 0 && place("general").y > 0);

  // ---- pulled aside
  fake_did_clear();
  Rect r = place("quantum");
  drag(100, r.y + 32, 40, 0, 12, true);
  IS(!did("markRead") && !did("setMarkedUnread"));            // not far enough
  drag(100, r.y + 32, 140, 2, 12, true);
  IS(did("markRead {\"roomId\":\"!quantum:example.org\""));
  drag(300, place("quantum").y + 32, -140, 2, 12, true);
  IS(did("setNotificationMode") && did("\"mute\""));
  IS(strstr(named("quantum")->label, "Muted"));

  // ---- held: a look at it, and what can be done
  r = place("proofs");
  touch(AZ_TOUCH, 200, r.y + 32);
  for (int i = 0; i < 72; i++) frame(NULL);
  touch(AZ_UP, 200, r.y + 32);
  rest();
  IS(place("Mark as read").w > 0 && place("Pin").w > 0 && place("Notifications").w > 0 && place("Leave").w > 0);
  all_on_the_screen(__LINE__);
  fake_did_clear();
  tap("Leave");
  IS(!did("leaveRoom"));                                      // it asks first
  tap("Cancel");
  IS(!did("leaveRoom"));

  // ---- a space: held it says what can be done with it, carried it goes elsewhere
  r = place("Agora");
  touch(AZ_TOUCH, r.x + 32, r.y + 30);
  for (int i = 0; i < 72; i++) frame(NULL);
  touch(AZ_UP, r.x + 32, r.y + 30);
  rest();
  IS(place("Show its chats").w > 0);
  back();
  fake_did_clear();
  r = place("Agora");
  touch(AZ_TOUCH, r.x + 32, r.y + 30);
  for (int i = 0; i < 72; i++) frame(NULL);
  for (int i = 1; i <= 16; i++) touch(AZ_MOVE, r.x + 32 + i * 5, r.y + 30), frame(NULL);
  touch(AZ_UP, r.x + 112, r.y + 30);
  rest();
  IS(did("space_order") && place("Agora").x > place("Manifold").x);
  tap("Agora");
  IS(at_space() && place("Agora").w > 0 && strstr(named("Agora")->label, "Selected"));
  tap("Agora");
  IS(!at_space());

  // ---- the same for whoever hears it
  const char *names[8] = {};
  const AzHot *space = (frame(NULL), named("Agora"));
  int what = space->what, which = space->n;
  az_lock();
  int offers = app.actions(what, which, names, 8);
  IS(offers == 3 && !strcmp(names[0], "Show its chats") && !strcmp(names[1], "Add existing room") && !strcmp(names[2], "Mark all as read"));
  app.acted(what, which, 0);
  IS(at_space() && !strcmp(at_space(), "!space-agora:example.org"));
  IS(app.actions(what, which, names, 8) == 3 && !strcmp(names[0], "Show every chat"));
  app.acted(what, which, 0);
  IS(!at_space());
  fake_did_clear();
  app.acted(what, which, 2);
  az_unlock();
  rest();
  IS(did("markRead"));
  az_lock();
  IS(app.actions(what, which, names, 8) == 2);                // nothing is unread any more
  app.acted(what, which, 1);
  az_unlock();
  rest();
  IS(az_sheets() == 1 && place("Search").w > 0);
  back();

  // ---- an invite
  IS(place("Join category-theory-café, Nadia invited you").w > 0 && place("Decline category-theory-café, Nadia invited you").w > 0);
  fake_did_clear();
  tap("Join category-theory-café");
  IS(did("joinRoom"));

  // ---- searching
  tap("Search");
  keyboard = 336;
  rest();
  if (!az_typing()) bad++, printf("%d: the field isn’t written in\n", __LINE__), tells();
  types("mira");
  IS(place("mira").w > 0 && place("From mira").w > 0);
  all_on_the_screen(__LINE__);
  float lowest = place("mira").y;
  h = az_hots(&hots);
  bool nearest = true;
  for (int i = 0; i < hots; i++) nearest &= (h[i].what != IN_CHATS && h[i].what != IN_CHATS + 1) || h[i].r.y <= lowest;
  IS(nearest);                                                // the best of them is next to the thumb
  tap("From mira");
  IS(did("\"sender\":\"@mira:example.org\"") && !*az_typed());
  tap("Photos");
  IS(did("\"kinds\":[\"photo\"]"));
  types("yesterday");
  IS(place("Yesterday").w > 0);
  tap("Stop searching");
  keyboard = 0;
  rest();
  IS(place("New chat").w > 0 && place("Photos").w <= 0);

  // ---- into a chat from a field nothing was written in: the spaces come back, but the list isn't seen to jump
  first = place("proofs").y;
  tap("Search");
  float folded = place("proofs").y;
  IS(first - folded > 64 && place("All chats").w <= 0);
  r = place("proofs");
  touch(AZ_TOUCH, 200, r.y + 32), frame(NULL), touch(AZ_UP, 200, r.y + 32);
  int seen = 0, jumped = 0;
  for (int i = 0; i < 120; i++) {
    frame(NULL);
    h = az_hots(&hots);                                       // also what lies under the chat already
    for (int k = 0; k < hots; k++)
      if (h[k].what == IN_CHATS && h[k].label && !strncmp(h[k].label, "proofs", 6)) seen++, jumped += fabsf(h[k].r.y - folded) > .5f;
  }
  IS(at_chat() && seen > 4 && !jumped);
  az_lock(), az_back(), az_unlock();
  for (int i = 0; i < 120; i++) {
    frame(NULL);
    h = az_hots(&hots);
    for (int k = 0; k < hots; k++)
      if (h[k].what == IN_CHATS && h[k].label && !strncmp(h[k].label, "proofs", 6)) jumped += fabsf(h[k].r.y - first) > .5f;
  }
  IS(!jumped && !at_chat() && place("proofs").y == first && place("All chats").w > 0);

  // ---- a new chat
  fake_did_clear();
  tap("New chat");
  IS(place("Start").w <= 0);                                  // with nobody
  tap("mira, @mira");
  tap("Start");
  IS(did("dmRoom"));
  IS(at_chat() != NULL);
  back();
  tap("New chat");
  az_lock(), az_sheet_close(), open_new_chat(), az_unlock();  // again, while the one before still goes
  rest();
  tap("Name or @address");
  types("@somebody:new.org");
  tap("somebody, @somebody:new.org");
  IS(place("Start").w > 0);
  all_on_the_screen(__LINE__);
  back();

  // ---- messages sent on: what didn't go is said, and can be sent again
  az_lock();
  Talk *talk = talk_open("!proofs:example.org", TALK_ROOM, NULL);
  az_unlock();
  rest();
  const Item *three[3] = {};
  az_lock();
  int items_n, got = 0;
  const Item *const *items = talk_items(talk, &items_n);
  for (int i = items_n; i-- && got < 3;)
    if (items[i]->kind == ITEM_MESSAGE && items[i]->m.event && items[i]->m.said == SAID_TEXT) three[2 - got++] = aza_snap_hold(items[i]);
  IS(got == 3);
  open_forward("!proofs:example.org", three[0]);
  az_unlock();
  rest();
  fake_did_clear(), fake_fail("forward", "You may not write there");
  tap("Send to mira");
  IS(place("Send to mira").w > 0 && place("Sent to mira").w <= 0 && place("Cancel").w > 0);
  IS(count(fake_did, "forward {") == 1);
  tap("Send to mira");
  IS(place("Sent to mira").w > 0 && place("Done").w > 0 && count(fake_did, "forward {") == 2);
  tap("Sent to mira");
  IS(count(fake_did, "forward {") == 2);                      // it is there: not twice
  tap("Done");
  // Several, one of which doesn't go: only that one is sent again.
  az_lock(), open_forward_many("!proofs:example.org", three, 3), az_unlock();
  rest();
  fake_did_clear(), fake_fail("forward", "You may not write there");
  tap("Send to tobi");
  IS(place("Send to tobi").w > 0 && count(fake_did, "forward {") == 3);
  fake_did_clear();
  tap("Send to tobi");
  IS(place("Sent to tobi").w > 0 && count(fake_did, "forward {") == 1 && did(three[0]->m.event));
  tap("Done");
  // The picker is closed before the answer is there: nothing of it is touched any more.
  az_lock(), open_forward("!proofs:example.org", three[1]), az_unlock();
  rest();
  fake_fail("forward", "You may not write there");
  r = place("Send to mira");
  touch(AZ_TOUCH, 200, r.y + 20), frame(NULL), touch(AZ_UP, 200, r.y + 20);
  az_lock(), az_sheet_close_all(true), az_unlock();
  rest();
  IS(place("Send to mira").w <= 0);
  az_lock(), talk_close(talk);
  for (int i = 0; i < 3; i++) aza_snap_drop(three[i]);
  az_unlock();

  // ---- in a mirror, at every size, with nothing off the screen
  text_right = true;
  for (int i = 0; i < 3; i++) {
    W = (float[]){402, 320, 440}[i], H = (float[]){874, 568, 956}[i];
    az_lock(), text_scale = i == 1 ? 1.65f : 1, az_unlock();
    rest();
    IS(place("Settings").x < 40);
    all_on_the_screen(__LINE__);
  }
  printf("%d checks, %d wrong\n", checks, bad);
  return bad > 0;
}
#endif
