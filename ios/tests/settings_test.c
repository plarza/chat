// What went wrong in the settings, or easily could: keys that one touch would have cost, a verification that said yes by itself, an old answer that came last.
// settings_test.sh builds it with everything else, without main.m, and without a GPU: nothing is drawn, but all that can be touched is there.
#ifdef TEST_SETTINGS
#include "app.h"
#include "yours.h"
#include "settings.h"
#include "fake.h"
#include "host_test.h"
#include "host.h"
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <execinfo.h>
#include <fcntl.h>
#include <signal.h>
#include <time.h>
#include <unistd.h>

static AzApp app;
static double now = 1000;
static int bad;
#define CHECK(is) do { if (!(is)) bad++, printf("%s:%d: %s\n", __func__, __LINE__, #is); } while (0)

static bool frame(void) {
  az_lock();
  bool more = app.step(1 / 120.f, now += 1 / 120.);
  az_begin(402, 874, 3, now);
  app.draw(402, 874, 3, now, (Rect){0, 59, 402, 781});
  az_end();
  az_unlock();
  return more;
}
static void run(double s) {
  for (int n = (int)(s * 120) + 1; n--;) {
    frame();
    if (n % 16 == 0) fake_settle(), host_settle();
  }
  fake_settle(), host_settle(), frame(), frame();
}
// What other threads do takes real time, not the clock's here: waited for, at most some seconds, and wrong if it doesn't come.
#define UNTIL(is) do { for (int i_ = 0; i_ < 1024 && !(is); i_++) run(.05), usleep(4000); CHECK(is); } while (0)
static bool find(const char *name, Rect *r) {
  int n;
  const AzHot *all = az_hots(&n);
  for (int i = n; i-- > az_hots_above();)
    if (all[i].what && all[i].label && !strcmp(all[i].label, name)) return *r = all[i].r, true;
  return false;
}
static bool is_there(const char *name) { return find(name, &(Rect){}); }
static void touch_once(const char *name) {                    // and nothing after it: the next touch may come at once
  Rect r;
  az_lock();
  if (find(name, &r)) app.touch(AZ_TOUCH, r.x + r.w / 2, r.y + r.h / 2, now), app.touch(AZ_UP, r.x + r.w / 2, r.y + r.h / 2, now + .03);
  else if (!strcmp(name, "Back") || !strcmp(name, "Close")) az_back();   // by hand it is a finger to the right
  else bad++, printf("nothing is called “%s”\n", name);
  az_unlock();
  frame();
}
static void tap(const char *name) { touch_once(name), run(.5); }
static void type(const char *text, bool enter) {
  az_lock();
  az_text_changed(text);
  if (enter) az_text_done();
  az_unlock();
  run(.3);
}
static int asked(const char *what) {                          // how often, since the last time
  int n = 0;
  for (const char *at = fake_did; (at = strstr(at, what)); at++) n++;
  return n;
}
static void state(const char *topic, const char *json) { fake_state(topic, json), run(.4); }
static void opens(const char *page) {
  az_lock(), open_settings(page), az_unlock();
  run(.8);
  fake_did_clear(), host_forget_all();
}
static void closes(void) {
  az_lock(), az_menu_close(), az_unlock();
  run(1);
  fake_did_clear(), host_forget_all();
}
static TrustStep step(void) { return trust()->step; }

static const char INCOMING[] = "{\"step\":\"incoming\",\"request\":{\"flowId\":\"f1\",\"senderId\":\"" FAKE_ME "\",\"deviceId\":\"LAPTOP\",\"deviceName\":\"Laptop\"}}";
static const char EMOJI[] = "{\"step\":\"sas\",\"emojis\":[{\"symbol\":\"🐶\",\"description\":\"Dog\"},{\"symbol\":\"🔑\",\"description\":\"Key\"},{\"symbol\":\"🎩\",\"description\":\"Hat\"},{\"symbol\":\"🐶\",\"description\":\"Dog\"},"
                            "{\"symbol\":\"☂️\",\"description\":\"Umbrella\"},{\"symbol\":\"🍕\",\"description\":\"Pizza\"},{\"symbol\":\"🚂\",\"description\":\"Train\"}]}";

static void verifying(void) {
  state("verification", INCOMING);
  CHECK(step() == TRUST_ASKED && az_sheets() == 1 && !strcmp(trust()->asker, "Laptop") && !trust()->person);
  run(1.1);
  tap("Continue");
  CHECK(asked("acceptVerification") == 1);
  state("verification", "{\"step\":\"ready\",\"qr\":[77,65,84,82,73,88,2,0,255]}");
  CHECK(step() == TRUST_READY && trust()->qr_length == 9 && is_there("Verification QR code"));
  // “They don’t match” stands where “Compare emoji instead” stood: a second touch must not say so, nor that they do.
  touch_once("Compare emoji instead");
  fake_state("verification", EMOJI);
  for (int i = 0; i < 1024 && step() != TRUST_EMOJI; i++) usleep(2000);   // no time passes here meanwhile
  frame(), frame();
  CHECK(step() == TRUST_EMOJI);
  CHECK(!is_there("They match"));
  run(.3);
  CHECK(!is_there("They match") && is_there("4, Dog") && !is_there("They don’t match"));
  run(1.2);
  CHECK(!asked("confirmSas") && is_there("They match") && is_there("They don’t match"));
  tap("They match");
  CHECK(asked("confirmSas true") == 1 && step() == TRUST_WAITS);
  state("verification", "{\"step\":\"done\"}");
  CHECK(step() == TRUST_DONE);
  tap("Done"), run(.6);
  CHECK(!az_sheets() && step() == TRUST_NONE && asked("dismissVerification") == 1 && !asked("cancelVerification"));

  // One that was left is over there too, and what is still said of it doesn't bring it back.
  state("verification", "{\"step\":\"incoming\",\"request\":{\"flowId\":\"f2\",\"senderId\":\"@mira:example.org\",\"deviceId\":\"X\"}}");
  CHECK(step() == TRUST_ASKED && trust()->person && !strcmp(trust()->asker, "mira"));
  tap("Ignore"), run(.6);
  CHECK(asked("cancelVerification") == 1 && step() == TRUST_NONE);
  state("verification", "{\"step\":\"waiting\"}");
  state("verification", "{\"step\":\"incoming\",\"request\":{\"flowId\":\"f2\",\"senderId\":\"@mira:example.org\",\"deviceId\":\"X\"}}");
  CHECK(step() == TRUST_NONE && !az_sheets());

  // Ours, swiped away while it waits.
  az_lock(), trust_ask(), az_unlock(), run(.6);
  CHECK(step() == TRUST_ASKING && asked("requestVerification") == 1);
  fake_did_clear();
  az_lock(), az_back(), az_unlock(), run(.8);
  CHECK(!asked("cancelVerification") && step() == TRUST_ASKING);   // a swipe too far costs nothing: it asks, and comes back
  tap("Go on"), run(.8);
  CHECK(!asked("cancelVerification") && step() == TRUST_ASKING && az_sheets() == 1);
  az_lock(), az_back(), az_unlock(), run(.8);
  tap("Stop"), run(.8);
  CHECK(asked("cancelVerification") == 1 && step() == TRUST_NONE);

  // How it can end.
  static const struct { const char *why; TrustStep is; } ends[] = {{"The verification process timed out.", TRUST_LATE}, {"The SAS did not match.", TRUST_DIFFERS}, {"The user cancelled the verification.", TRUST_CANCELLED}};
  for (int i = 0; i < 3; i++) {
    char json[128];
    az_lock(), trust_ask(), az_unlock(), run(.3);
    snprintf(json, sizeof json, "{\"step\":\"cancelled\",\"reason\":\"%s\"}", ends[i].why);
    state("verification", json);
    CHECK(step() == ends[i].is);
    tap("Close"), run(.6);
  }
  fake_fail("requestVerification", "No");
  az_lock(), trust_ask(), az_unlock(), run(.4);
  CHECK(step() == TRUST_FAILED);
  tap("Close"), run(.6), fake_did_clear();

  // The code: read from here, one that isn't one, and read there.
  az_lock(), trust_ask(), az_unlock(), run(.3);
  state("verification", "{\"step\":\"ready\"}");
  host_scans = "some other code", fake_fail("scanQr", "That isn't a verification code");
  tap("Scan its code instead");
  CHECK(asked("scanQr [115,111,109") == 1 && step() == TRUST_READY);
  host_scans = NULL;
  state("verification", "{\"step\":\"qrScanned\"}");
  run(1.1);
  tap("It wasn’t me");
  CHECK(step() == TRUST_DIFFERS && asked("cancelVerification") && !asked("confirmQr"));
  tap("Close"), run(.6), fake_did_clear();
}

static void keys(void) {
  opens("security");
  tap("Recovery key"), run(.4);
  tap("Replace key");
  CHECK(!asked("resetRecoveryKey"));                          // the old one stops working: a sheet says so first
  tap("Cancel");
  CHECK(!asked("resetRecoveryKey"));
  tap("Replace key"), run(.4), tap("Replace key");
  CHECK(asked("resetRecoveryKey") == 1 && key_made()->key && is_there(say("Recovery key: %s", key_made()->key)));
  tap("Done"), run(.4);
  CHECK(key_made()->key && is_there("Leave it"));             // it wasn't copied yet: gone would be gone
  tap("Cancel"), run(.4);
  CHECK(key_made()->key);
  tap("Copy");
  CHECK(strstr(host_did, "copy secret"));                      // which doesn't stay on the clipboard
  tap("Done"), run(.6);
  CHECK(!key_made()->key && !az_menu_has("key") && az_menu_has("security"));

  tap("Start over"), run(.4);
  tap("Start over"), run(.4);
  CHECK(!asked("resetIdentity") && is_there("Cancel"));
  tap("Start over");
  CHECK(asked("resetIdentity") == 1 && reset_step() == RESET_NONE);
  closes();

  state("crypto", "{\"verification\":\"unverified\",\"recovery\":\"incomplete\",\"hasOtherDevices\":true}");
  az_lock(), open_recovery(), az_unlock(), run(.6);
  CHECK(az_typing_is("recovery.key") && az_typing_kind() == AZ_FIELD_CODE);   // it can be read as it is typed, and nothing corrects it
  fake_did_clear();
  type("short", true);
  CHECK(!asked("recover"));
  tap("Recovery key");
  fake_fail("recover", "That recovery key isn't right");
  type("  EsTb AAAA BBBB ", true);
  CHECK(asked("recover \"EsTb AAAA BBBB\"") == 1 && az_menu_has("recovery"));
  tap("Use this key"), run(.8);
  CHECK(asked("recover") == 2 && !az_menu_is_open());
  CHECK(!*az_typed());                                        // nor does the field remember it
  state("crypto", "{\"verification\":\"verified\",\"recovery\":\"enabled\",\"hasOtherDevices\":true}");
  fake_did_clear();
}

static void pull(float by) {                                  // down, from the middle of the page
  az_lock(), app.touch(AZ_TOUCH, 200, 420, now), az_unlock();
  for (int i = 1; i <= 16; i++) frame(), az_lock(), app.touch(AZ_MOVE, 200, 420 + by * (float)i / 16, now), az_unlock();
  run(.2);                                                    // it rests there: this isn't thrown
  az_lock(), app.touch(AZ_UP, 200, 420 + by, now), az_unlock();
  run(1);
}
static void front(bool on) { az_lock(), you_front(on), az_unlock(), run(.6); }
static void sessions_again(void) {
  static const char LIST[] = "\"path\":\"/_matrix/client/v3/devices\"";
  opens("sessions");
  pull(40), fake_did_clear();                                 // back from the account's page, where the last check went, the first touch reads the list anew
  pull(40);
  CHECK(!asked(LIST) && az_menu_has("sessions"));             // not far enough
  pull(240);
  UNTIL(asked(LIST) == 1);
  CHECK(az_menu_has("sessions"));                             // read anew, and still there
  fake_did_clear();
  front(false), front(true);
  UNTIL(asked(LIST) == 1);
  closes();
  front(false), front(true);
  CHECK(!asked(LIST));                                        // nobody looks at it
  opens("security");
  pull(500);
  CHECK(!az_menu_is_open());                                  // any other page is put away by that
  closes();
}
// Your four reactions as VoiceOver has them: each says its name, where it stands and what can be done, and goes to another place.
static void reactions_by_voice(void) {
  enum { SLOT = IN_EMOJI + 256 };
  opens("emoji");
  char first[64], second[64];
  az_copy_text(first, sizeof first, reactions[0]), az_copy_text(second, sizeof second, reactions[1]);
  CHECK(is_there(first) && is_there(second));                 // the name alone: VoiceOver goes along with it
  AzValue v = app.value(SLOT, 0), w = app.value(SLOT, 1);
  CHECK(v.kind == AZ_SLIDER && !strcmp(v.text, "First: a double tap adds it. Double-tap to change it."));
  CHECK(w.kind == AZ_SLIDER && !strcmp(w.text, "2 of 4. Double-tap to change it."));
  az_lock(), app.nudge(SLOT, 0, 1), az_unlock(), run(.5);
  CHECK(!strcmp(reactions[0], second) && !strcmp(reactions[1], first) && asked("network.aza.chat.reactions") == 1);
  az_lock(), app.nudge(SLOT, 0, -1), app.nudge(SLOT, 3, 1), az_unlock(), run(.5);   // past its ends there is nothing
  CHECK(!strcmp(reactions[0], second) && asked("network.aza.chat.reactions") == 1);
  az_lock(), app.nudge(SLOT, 1, -1), az_unlock(), run(.5);
  CHECK(!strcmp(reactions[0], first) && !strcmp(reactions[1], second));
  az_lock(), app.press(SLOT, 2), az_unlock(), run(.8);
  CHECK(az_sheets() == 1);                                    // a double tap changes it: the picker
  az_lock(), az_sheet_close_all(true), az_unlock();
  closes();
}
static void sessions(void) {
  static const char ASKS[] = "401 {\"session\":\"s1\",\"flows\":[{\"stages\":[\"m.login.password\"]}]}";
  opens("sessions");
  const Device *all;
  CHECK(devices(&all) == 2 && all->here && !strcmp(all[1].id, "OTHER"));
  tap("Chat on the web"), run(.4);
  tap("Edit the device’s name");
  type("Desk", true);
  CHECK(asked("\"display_name\":\"Desk\"") == 1 && !is_there("Save"));
  run(.5);
  // Return saves a name, or its button. Leaving the field, or the page, never does.
  fake_did_clear();
  tap("Edit the device’s name"), type("Sofa", false);
  CHECK(is_there("Save"));
  az_lock(), az_type_end(), az_unlock(), run(.3);
  CHECK(!asked("display_name") && is_there("Save"));
  tap("Edit the device’s name"), type("Attic", false);
  az_lock(), az_back(), az_unlock(), run(.8);                 // the keyboard, then the page
  CHECK(is_there("Save"));
  az_lock(), az_back(), az_unlock(), run(.8);
  CHECK(!asked("display_name") && is_there("Desk"));
  tap("Desk"), run(.4);
  CHECK(!is_there("Save"));
  tap("Edit the device’s name"), type("", false);
  CHECK(!is_there("Save"));                                   // no name is none
  type("Kitchen", false), tap("Save");
  CHECK(asked("\"display_name\":\"Kitchen\"") == 1 && !is_there("Save") && !strcmp(device("OTHER")->name, "Kitchen"));
  fake_did_clear();
  tap("Sign out"), run(.4);
  CHECK(!asked("delete_devices") && is_there("Cancel"));
  fake_fail("api", ASKS);
  tap("Sign out"), run(.6);
  CHECK(asked("delete_devices") == 1 && az_menu_has("password") && az_typing_is("out.password"));
  type("hunter2", false);
  fake_fail("api", ASKS);
  tap("Sign out"), run(.8);
  CHECK(asked("\"session\":\"s1\"") == 1 && asked("hunter2") == 1 && !az_menu_has("password") && az_menu_has("sessions") && !devices_busy());
  closes();
  opens("sessions");
  tap(devices(&all) == 2 ? all[1].name : ""), run(.4), tap("Sign out"), run(.4);
  fake_fail("api", "401 {\"session\":\"s1\",\"flows\":[{\"stages\":[\"m.login.sso\"]}]}");
  tap("Sign out"), run(.4);
  CHECK(strstr(host_did, "page https://account.example.org?action=org.matrix.device_delete&device_id=OTHER"));
  closes();
}

static void notifies(void) {
  opens("notifications");
  CHECK(tells()->known && tells()->groups == TELLS_MENTIONS);
  // Three times in a row while the first is under way: the last is what the server hears last, and what shows.
  az_lock(), tells_mode(false, TELLS_ALL), tells_mode(false, TELLS_MENTIONS), tells_mode(false, TELLS_NOTHING), az_unlock();
  CHECK(tells()->groups == TELLS_NOTHING);
  run(.5);
  CHECK(asked("setNotificationSetting") == 2 && strstr(fake_did, "\"mute\""));
  fake_fail("setNotificationSetting", "No");
  tap("Calls");
  CHECK(tells()->calls);                                      // taken back
  tap("Keywords"), run(.4);
  tap("Add a keyword");
  type("axiom", true);
  CHECK(asked("setKeyword {\"keyword\":\"axiom\",\"on\":true}") == 1);
  tap("Remove gödel");
  CHECK(asked("\"on\":false") == 1);
  closes();
}

static void looks_and_gestures(void) {
  opens("appearance");
  uint64_t was = theme_turn;
  tap("Mode: Light");
  CHECK(looks.mode == LOOK_LIGHT && theme_turn != was && !theme.dark);
  tap("Mode: Dark");
  CHECK(theme.dark);
  Rect r;
  CHECK(is_there("Colours"));
  tap("Style: Rows"), run(.4);
  CHECK(looks.rows);
  tap("Style: Bubbles");
  tap("Colours"), run(.6);
  CHECK(find("Red", &r) && find("Another colour", &r));
  closes();
  opens("gestures");
  CHECK(is_there("Swipe direction: Right"));
  tap("Swipe direction: Right");
  CHECK(prefs.reply_rightwards && !is_there("Swipe anywhere to go back"));   // the same finger would mean two things
  tap("Swipe direction: Left");
  tap("Swipe to reply"), run(.5);
  CHECK(!prefs.swipe_to_reply && !is_there("Swipe direction: Left") && is_there("Swipe anywhere to go back"));
  tap("Swipe to reply"), run(.5);
  closes();
}

static void color_sums(void) {                                // the web app's, for a few of its own
  char on_dark[8], on_light[8];
  color_pair("#ffffff", on_dark, on_light);
  CHECK(!strcmp(on_dark, "#ffffff") && !strcmp(on_light, "#6a6a6a"));
  color_pair("#000000", on_dark, on_light);
  CHECK(!strcmp(on_dark, "#737373") && !strcmp(on_light, "#000000"));
}

static void signing_out_and_in(void) {
  state("crypto", "{\"verification\":\"verified\",\"recovery\":\"disabled\",\"hasOtherDevices\":false}");
  opens(NULL);
  tap("Sign out"), run(.6);
  CHECK(is_there("Set up a recovery key"));                   // or everything encrypted is gone with this phone
  tap("Sign out"), run(.4);
  CHECK(you()->are == YOU_READY && is_there("Cancel"));
  tap("Sign out"), run(1.5);
  UNTIL(you()->are == YOU_SIGNED_OUT && !az_menu_is_open());
  CHECK(you()->are == YOU_SIGNED_OUT && !az_menu_is_open());

  fake_ways = "{\"homeserver\":\"https://example.org\",\"slidingSync\":true,\"supportsOAuth\":false,\"supportsPassword\":true}";
  fake_did_clear();
  tap("Server");
  type("example.org", true);
  UNTIL(az_typing_is("sign.user") && is_there("Password"));
  type("jules", true);
  CHECK(az_typing_is("sign.password") && az_typing_secret());
  type("wrong", false);
  fake_fail("password", "Wrong username or password");
  tap("Sign in");
  UNTIL(you()->are == YOU_SIGNED_OUT && is_there("Wrong username or password"));
  // Another server: what was typed for this one isn't for that.
  tap("Server");
  type("other.example", false);
  CHECK(!is_there("Password") && is_there("Sign in"));
  type("example.org", true);
  UNTIL(az_typing_is("sign.user"));
  type("jules", true), type("right", true);
  UNTIL(you()->are == YOU_READY);
}

void az_system_letters(void);                                 // hosts/metal.m: what the font lacks comes from the system
static void fell(int why) {                                   // where, without a debugger: what nobody has written yet is only missed when it is called
  void *at[32];
  backtrace_symbols_fd(at, backtrace(at, 32), 2);
  _exit(3);
}
static int by_size(const void *a, const void *b) { double x = *(const double *)a, y = *(const double *)b; return (x > y) - (x < y); }
static void cost(void) {                                      // of the heaviest page, thrown up and down: twelve small conversations and the one that stays
  enum { N = 480 };
  static double ms[N];
  opens("appearance");
  for (int i = 0; i < N; i++) {
    az_lock();
    if (i % 60 == 0) app.touch(AZ_TOUCH, 200, i % 120 ? 400 : 700, now);
    if (i % 60 < 10) app.touch(AZ_MOVE, 200, i % 120 < 60 ? 700 - i % 60 * 30 : 400 + i % 60 * 30, now);
    if (i % 60 == 10) app.touch(AZ_UP, 200, i % 120 < 60 ? 400 : 700, now);
    az_unlock();
    struct timespec a, b;
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &a), frame(), clock_gettime(CLOCK_THREAD_CPUTIME_ID, &b);
    ms[i] = (double)(b.tv_sec - a.tv_sec) * 1e3 + (double)(b.tv_nsec - a.tv_nsec) / 1e6;
  }
  qsort(ms, N, sizeof *ms, by_size);
  printf("a frame of Appearance while it is thrown: %.2f ms, 99%% %.2f, worst %.2f\n", ms[N / 2], ms[N * 99 / 100], ms[N - 1]);
  closes();
}

int main(int argc, char **argv) {
  signal(SIGSEGV, fell), signal(SIGBUS, fell), signal(SIGTRAP, fell);
  int f = open(argc > 1 ? argv[1] : "", O_RDONLY);
  struct stat s;
  setvbuf(stdout, NULL, _IOLBF, 0);
  if (f < 0 || fstat(f, &s)) return puts("which font?"), 2;
  az_init(mmap(NULL, (size_t)s.st_size, PROT_READ, MAP_PRIVATE, f, 0), (size_t)s.st_size);
  az_system_letters();
  keychain_set("account", "{\"folder\":\"chat/made-up\",\"key\":\"AAECAwQFBgcICQoLDA0ODxAREhMUFRYXGBkaGxwdHh8=\"}");
  app = ui_open();
  az_lock(), looks_system(true), you_boot(), az_unlock();
  run(.3);
  UNTIL(you()->are == YOU_READY && you()->name);
  if (you()->are != YOU_READY) printf("it is %d: %s\n", you()->are, you()->why ? you()->why : "");
  const struct { const char *name; void (*f)(void); } all[] = {{"colors", color_sums}, {"looks", looks_and_gestures}, {"cost", cost}, {"notifies", notifies}, {"sessions", sessions}, {"again", sessions_again}, {"voice", reactions_by_voice}, {"keys", keys}, {"verifying", verifying}, {"signing", signing_out_and_in}};
  for (size_t i = 0; i < sizeof all / sizeof *all; i++)
    if (argc < 3 || !strcmp(argv[2], all[i].name)) all[i].f();
  printf(bad ? "settings: %d wrong\n" : "settings: as it should be\n", bad);
  return bad != 0;
}
#endif
