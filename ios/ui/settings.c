// The settings, as rows for aza's menu. A page is made again whenever something it shows is another, and only while it is open.
//
// The first page is you: the picture it all came out of, and your name. The same picture stands on the page of your account, and doesn't move as that one comes.
// What a page is there to do is one button at its foot. Whatever can't be taken back is asked for in a sheet that says what is lost, away from the finger.
#include "settings.h"
#include "color.h"
#include "editor.h"
#include "emoji.h"
#include "session.h"
#include <stdio.h>
#include <stdlib.h>

static AzRow rows[256];
static int count;
static char open_pages[8][64];
static int open_count;
static uint64_t made_of;
static bool again;
static MenuPages others[8];
static int other_count;

static char name[256], word[128], session_name[128];          // what is being typed
static bool naming;                                           // `name` is another than yours, until it is saved or given up
static bool renaming;                                         // so is `session_name` than the one of the session whose page is open
static char secret[1024];                                     // a recovery key or a password: written over as soon as it was used, or left
static bool trying, wrong;                                    // the recovery key is being tried; the last one wasn't it
static bool kept;                                             // the new key was copied or put somewhere
static char *leaving[256];                                    // the sessions to be signed out once the password is there
static int leaving_count;
static bool went_to_page;                                     // the account's, to sign one out there: what is left is asked for again once somebody is back

// ==== rows =========================================================================================

static AzRow *row(AzRowKind kind, const char *id, const char *title) {
  AzRow *r = rows + (count < 256 ? count++ : 255);
  *r = (AzRow){.kind = kind, .id = id, .title = title, .value = "", .detail = "", .art = ""};
  return r;
}
static void head(const char *title) { row(AZ_ROW_HEAD, "", title); }
static void note(const char *text) { row(AZ_ROW_NOTE, "", text); }
static AzRow *page(const char *id, const char *title, AzIcon icon) {
  AzRow *r = row(AZ_ROW_PAGE, id, title);
  r->icon = icon;
  return r;
}
static AzRow *action(const char *id, const char *title, AzIcon icon) {
  AzRow *r = row(AZ_ROW_ACTION, id, title);
  r->icon = icon;
  return r;
}
static AzRow *toggle(const char *id, const char *title, bool on) {
  AzRow *r = row(AZ_ROW_TOGGLE, id, title);
  r->on = on;
  return r;
}
static AzRow *value(const char *title, const char *v, AzIcon icon) {
  AzRow *r = row(AZ_ROW_VALUE, title, title);
  r->value = v ? v : "";
  r->icon = icon;
  return r;
}
static AzRow *drawn(const char *id, float high, bool bare) {
  AzRow *r = row(AZ_ROW_DRAWN, id, id);
  r->high = high;
  r->bare = bare;
  return r;
}
static float page_wide = 361;                                 // a row's, as it was last drawn
static const float EDGE = 16, PICTURE = 96, FILLS = 50, OFF = 28;   // a card's edge to its words; your picture; a button at the foot, and how far from the sides and the foot it stays
static float snug(float w, const char *text) {                // so wide that the lines of 17 are about alike, and the last isn't one word
  float high = kit_words(0, 0, w, text, 17, 400, (Color){}, false), least = w * .5f;
  if (high < sized(17) * 2) return w;
  for (int i = 0; i < 6; i++) {
    float mid = (least + w) / 2;
    if (kit_words(0, 0, mid, text, 17, 400, (Color){}, false) > high + 1) least = mid;
    else w = mid;
  }
  return w;
}
static void says(const char *text) {                          // what a page is about, before anything can be done on it
  drawn(say("says %s", text), kit_words(0, 0, page_wide - EDGE, text, 17, 400, (Color){}, false) + 20, true);
}
// What the page is there to do: a button at the foot of the screen, over the keyboard, or after all else where that fills the screen. Which one, foot_of() says as it is drawn.
static void foot(const char *what, bool two) { drawn(say("foot %s", what), 24 + FILLS + (two ? GAP + 44 : 0), true); }

static const char *server(void) {                             // without what every address has
  const char *s = you()->homeserver ? you()->homeserver : "";
  if (!strncmp(s, "https://", 8)) s += 8;
  else if (!strncmp(s, "http://", 7)) s += 7;
  size_t n = strlen(s);
  return n && s[n - 1] == '/' ? say("%.*s", (int)n - 1, s) : s;
}
static bool verified(void) { return you()->verified == 1; }
// Signed out, this phone's keys are gone. Whether that is all there is of them.
static bool only_here(void) { return you()->recovery != RECOVERY_ON && you()->other_devices != 1; }

// ==== pages ========================================================================================

static float save_high(void) { return GAP + 44; }
static float who_high(void) { return PICTURE + 14 + sized(34) + sized(22); }
static float row_high(void) { return maxf(52, 28 + sized(24)); }

static void first(void) {
  drawn("me", who_high(), true)->value = "Settings";
  head("");
  page("notifications", "Notifications", AZ_BELL);
  page("appearance", "Appearance", AZ_PALETTE);
  page("gestures", "Messages", AZ_MESSAGE_CIRCLE);
  page("emoji", "Emoji", AZ_SMILE);
  head("");
  AzRow *r = page("security", "Privacy and security", AZ_LOCK);
  r->value = key_made()->key ? "Save your key" : you()->verified == 0 ? "Not trusted" : you()->recovery == RECOVERY_INCOMPLETE ? "Key needed" : "";
  if (*r->value) r->tint = theme.warning;
  page("sessions", "Devices", AZ_SMARTPHONE);
  head("");
  row(AZ_ROW_ACTION, "leave", "Sign out")->red = true;
  drawn("version", sized(18) + 28, true);
}

static void account(void) {
  drawn("account", who_high() + (naming ? save_high() : 0), true)->value = "Account";
  head("Colour of your name");
  drawn("name colour", swatches_high(page_wide), false);
  head("");
  drawn("banner", row_high(), false);
  note("Shown behind your picture when somebody opens your profile.");
  head("");
  value("Server", server(), 0);
  if (profile()->page) action("manage", "Manage account", 0)->value = "↗";
}

static void notifications(void) {
  const TellsNow *t = tells();
  if (host_may_notify() == 0) {
    says("iOS doesn’t let Chat notify you, whatever is chosen here.");
    action("ios", "Allow it in iOS Settings", 0);
  }
  head("Notify me of");
  drawn("dms", parts_high(page_wide, PART_DMS), false);
  drawn("groups", parts_high(page_wide, PART_GROUPS), false);
  note("What you choose in a chat’s own details comes before this.");
  head("Always notify me of");
  toggle("mention", "Mentions of me", t->mention || !t->known)->off = !t->known;
  toggle("everyone", "Mentions of everyone", t->everyone || !t->known)->off = !t->known;
  toggle("invites", "Invitations", t->invites || !t->known)->off = !t->known;
  toggle("calls", "Calls", t->calls || !t->known)->off = !t->known;
  AzRow *r = page("keywords", "Keywords", 0);
  r->off = !t->known;
  r->value = !t->word_count ? "" : t->word_count == 1 ? t->words[0] : say("%d", t->word_count);
}
static void keywords(void) {
  const TellsNow *t = tells();
  drawn("word", row_high(), false);
  for (int i = t->word_count; i--;) drawn(say("word %s", t->words[i]), row_high(), false);   // the last one stands under the field it came from
  note("A message with one of these words notifies you, in any chat that isn’t off.");
}

static void appearance(void) {
  drawn("preview", preview_high(page_wide), true)->stays = true;
  drawn("mode", parts_high(page_wide, PART_MODE), false);
  drawn("layout", parts_high(page_wide, PART_ROWS), false);
  page("colours", "Colours", 0);
  if (looks.mode != LOOK_DARK) {                              // those that can be seen as it is
    head(looks.mode == LOOK_LIGHT ? "Theme" : "Light theme");
    drawn("light", themes_high(page_wide, false), false);
  }
  if (looks.mode != LOOK_LIGHT) {
    head(looks.mode == LOOK_DARK ? "Theme" : "Dark theme");
    drawn("dark", themes_high(page_wide, true), false);
  }
  head("App icon");
  drawn("icon", icons_high(), false);
}
static void colours(void) {
  drawn("preview", preview_high(page_wide), true)->stays = true;
  head("Accent");
  drawn("accent", swatches_high(page_wide), false);
  if (looks.rows) return;
  head("Your bubbles");
  drawn("mine", swatches_high(page_wide), false);
  head("Everyone else’s");
  drawn("theirs", swatches_high(page_wide), false);
}

static void gestures(void) {
  drawn("gestures", gestures_high(page_wide), true);
  toggle("reply", "Swipe to reply", prefs.swipe_to_reply);
  if (prefs.swipe_to_reply) drawn("way", parts_high(page_wide, PART_WAY), false);
  toggle("react", "Double-tap to react", prefs.double_tap);
  bool taken = prefs.swipe_to_reply && prefs.reply_rightwards;   // to the right means something else then
  toggle("back", "Swipe anywhere to go back", prefs.swipe_back && !taken)->off = taken;
  if (taken) note("While a swipe to the right replies, swipe from the screen’s edge to go back.");
  head("Show in chats");
  toggle("deleted", "Deleted messages", prefs.deleted);
  toggle("updates", "Joins and other changes", prefs.updates);
  head("");
  toggle("haptics", "Haptics", prefs.haptics);
}

static void enter_key(void) { page("recovery", "Enter recovery key", AZ_KEY); }
static void security(void) {
  const You *y = you();
  AzRow *r;
  if (y->verified == 0) {
    r = row(AZ_ROW_VALUE, "trust", "This " DEVICE " isn’t trusted yet");
    r->icon = AZ_SHIELD_ALERT, r->tint = theme.warning;
    r->detail = "Older encrypted messages can’t be read on it";
    if (y->other_devices != 0) action("verify", "Use another device", AZ_SMARTPHONE);
    enter_key();
  } else {
    r = row(AZ_ROW_VALUE, "trust", y->verified < 0 ? "Checking this " DEVICE "…" : "This " DEVICE " is trusted");
    r->icon = y->verified < 0 ? AZ_SHIELD : AZ_SHIELD_CHECK;
  }
  if (key_made()->key || key_made()->busy) r = page("key", "Recovery key", AZ_KEY), r->value = key_made()->key ? "Save it" : "Being made", r->tint = key_made()->key ? theme.warning : (Color){};
  else if (y->recovery == RECOVERY_OFF || y->recovery == RECOVERY_ON) page("key", "Recovery key", AZ_KEY)->value = y->recovery == RECOVERY_ON ? "On" : "Off";
  else if (y->recovery == RECOVERY_INCOMPLETE && y->verified != 0) enter_key();   // offered once: with this device not trusted it stands above
  if (y->known) {
    head("Others can see");
    toggle("receipts", "What I have read", y->receipts);
    toggle("typing", "When I’m typing", y->typing);
    toggle("presence", "When I’m online", y->presence);
  }
  head("Links");
  toggle("links", "Link previews", prefs.previews);
  if (prefs.previews) toggle("links.encrypted", "Previews in encrypted chats", prefs.previews_encrypted);
  const char *const *all;
  int n = ignored(&all);
  if (n) head("Ignored");
  for (int i = 0; i < n && i < 128; i++) drawn(say("ignored %s", all[i]), row_high(), false);
  head("");
  page("reset", "Start over", 0)->red = true;
  note("For when your recovery key and every other device are lost.");
}

static void recovery(void) {
  says("With it, your encrypted messages can be read on this " DEVICE ".");
  AzRow *r = row(AZ_ROW_TEXT, "recovery.key", "Recovery key");
  r->value = secret;
  r->field = AZ_FIELD_CODE;
  r->off = trying;
  if (wrong) {
    note("That isn’t your recovery key. Look for a letter that is missing or mixed up.");
    rows[count - 1].tint = theme.danger;
  }
  foot("recover", false);
}

static int key_columns(float w) {                             // groups of four side by side
  int n = 4;
  while (n > 2 && (w - 2 * EDGE) / (n * 4 + (n - 1) * .8f) < sized(17) * .74f) n--;
  return n;
}
static int key_groups(void) {
  int n = 0;
  for (const char *c = key_made()->key; c && *c; c++) n += *c != ' ' && (c == key_made()->key || c[-1] == ' ');
  return n;
}
static void key(void) {
  const KeyMade *k = key_made();
  if (k->key) {
    int across = key_columns(page_wide);
    says("This is your recovery key. Keep it somewhere you can reach without this " DEVICE ", such as a password manager.");
    drawn("key", 20 + (key_groups() + across - 1) / across * sized(32) + 14 + 44 + EDGE, false);
    note("Once you are done it can’t be shown again.");
    foot("key.done", false);
  } else if (k->busy) {
    if (k->of) {
      AzRow *r = row(AZ_ROW_PROGRESS, "key.busy", k->step ? k->step : "Backing up keys");
      r->value = say("%lld of %lld", (long long)k->done, (long long)k->of);
      r->progress = (float)k->done / (float)k->of;
    } else says(k->step ? k->step : "Making a key…");
  } else if (you()->recovery == RECOVERY_ON) {
    says("Your recovery key opens your encrypted messages on a new device.");
    says("If you no longer have it, or somebody else does, replace it.");
    foot("key.another", false);
  } else {
    says("A recovery key opens your encrypted messages when you have no other device at hand. You see it once, to keep somewhere safe.");
    foot("key.first", false);
  }
}

static void reset(void) {
  switch (reset_step()) {
  case RESET_PASSWORD:
    says("Your server asks for your password to go on.");
    AzRow *field = row(AZ_ROW_SECRET, "reset.password", "Password");
    field->value = secret, field->field = AZ_FIELD_PASSWORD;
    foot("reset.confirm", true);
    break;
  case RESET_PAGE:
    says("Allow it on your account’s page. It goes ahead here as soon as you have.");
    foot("reset.page", true);
    break;
  default:
    says("Chat makes new keys for you, and a new recovery key can be set up.");
    says("Encrypted messages that aren’t backed up can’t be read any more, and each of your other devices has to be trusted again.");
    foot("reset.start", false);
  }
}

static AzIcon device_icon(const Device *d) { return d->kind == DEVICE_PHONE ? AZ_SMARTPHONE : d->kind == DEVICE_TABLET ? AZ_TABLET : d->kind == DEVICE_LAPTOP ? AZ_LAPTOP : AZ_GLOBE; }
static const char *used(const Device *d) {                    // when it was last, without where
  if (!d->seen) return "";
  const char *all = device_detail(d);
  int64_t dot = aza_find(aza_str(all), AZA_STR(" · "));
  return dot < 0 ? all : say("%.*s", (int)dot, all);
}
static const char *last_used(const Device *d) {
  const char *when = used(d);
  bool word = !strncmp(when, "Last", 4) || !strncmp(when, "Yest", 4) || !strncmp(when, "Now", 3);   // of a sentence now, and not its first
  return *when ? say("Last used %c%s", word ? *when + 32 : *when, when + 1) : "";
}
static const char *device_named(const Device *d) { return d->name ? d->name : "Unnamed device"; }   // one without a name is called that: its id is no title
static void sessions(void) {
  const Device *all;
  int n = devices(&all), i = 0;
  if (n && all->here) {
    AzRow *r = page(say("session %s", all->id), device_named(all), device_icon(all));
    r->detail = "This " DEVICE " · now";
    if (you()->verified == 0) r->value = "Not trusted", r->tint = theme.warning;
    i = 1;
  }
  int others_ = n - i;
  if (!others_) return;
  head("Other devices");
  for (; i < n && i < 128; i++) page(say("session %s", all[i].id), device_named(all + i), device_icon(all + i))->detail = used(all + i);
  if (others_ < 2) return;                                    // the one there is is signed out on its own page
  head("");
  AzRow *r = row(AZ_ROW_ACTION, "others.out", devices_busy() ? "Signing out…" : "Sign out all other devices");
  r->red = !devices_busy();
  r->off = devices_busy();
}
static const Device *device_of(const char *p) {               // a page's id may have been cut
  const Device *all;
  for (int i = 0, n = devices(&all); i < n; i++)
    if (!strncmp(all[i].id, p + 8, 63 - 8)) return all + i;
  return NULL;
}
static void session(const char *p) {
  const Device *d = device_of(p);
  if (!d) return says("This device is signed out.");
  drawn(say("device %s", d->id), 64 + 12 + sized(34) + sized(22) + (renaming ? save_high() : 0), true)->value = device_named(d);
  head("");
  if (d->here && you()->verified >= 0) value("Trusted", verified() ? "Yes" : "Not yet", 0);
  if (d->ip) value("Address", d->ip, 0);
  action("session.id", "ID", 0)->value = d->id;
  if (d->here) return;
  head("");
  AzRow *r = row(AZ_ROW_ACTION, "session.out", devices_busy() ? "Signing out…" : "Sign out");
  r->red = !devices_busy();
  r->off = devices_busy();
}
static void password(void) {
  says("Your server asks for your password to sign that device out.");
  AzRow *field = row(AZ_ROW_SECRET, "out.password", "Password");
  field->value = secret, field->field = AZ_FIELD_PASSWORD;
  foot("out.confirm", false);
}

// Only seen where something would be lost that can still be kept; else signing out is asked for at once.
static void sign_out(void) {
  if (key_made()->key) says("You haven’t saved your new recovery key yet. Without it, nothing encrypted can be read again once you sign out.");
  else if (only_here()) says("Your encrypted messages can be read on this " DEVICE " alone: there is no recovery key, and no other device of yours. Once you sign out they are lost for good.");
  else says("To read encrypted messages again you’ll need your recovery key or another device.");
  foot("signout", true);
}

static const struct { const char *id, *title; void (*make)(void); } PAGES[] = {
    {"", "Settings", first}, {"account", "Account", account}, {"notifications", "Notifications", notifications}, {"keywords", "Keywords", keywords}, {"appearance", "Appearance", appearance},
    {"colours", "Colours", colours}, {"gestures", "Messages", gestures}, {"security", "Privacy and security", security}, {"recovery", "Recovery key", recovery}, {"key", "Recovery key", key}, {"reset", "Start over", reset},
    {"sessions", "Devices", sessions}, {"password", "Password", password}, {"signout", "Sign out", sign_out}};
enum { PAGE_COUNT = sizeof PAGES / sizeof *PAGES };

static const MenuPages *whose(const char *p) {
  for (int i = 0; i < other_count; i++)
    if (!strncmp(others[i].page, p, strlen(others[i].page))) return others + i;
  return NULL;
}
void menu_pages(const MenuPages *m) {
  if (other_count < 8) others[other_count++] = *m;
}
static bool held_open(const char *p, bool tried) {            // something is under way on it: no hand takes it away
  const MenuPages *m = whose(p);
  return m && m->holds && m->holds(p, tried);
}
void menu_again(void) {
  again = true;
  az_wake();
}
static void make(const char *p) {
  const MenuPages *m = whose(p);
  if (m) return m->rows(p);
  count = 0;
  if (!strncmp(p, "session ", 8)) session(p);
  else
    for (int i = 0; i < PAGE_COUNT; i++)
      if (!strcmp(PAGES[i].id, p)) PAGES[i].make();
  az_menu_rows(p, rows, count);
}

static struct { double at; float x; } account_me;             // when the account's page was last drawn, and how far it was from its place
static void forget_secret(void) {
  aza_wipe(secret, sizeof secret);
  if (!az_typing()) az_text_changed("");                      // the field's own memory of it
}
static void opened(const char *p) {
  if (!strcmp(p, "account")) account_me = (typeof(account_me)){az_time(), 0};   // from the first frame on that page draws you
  int i = 0;
  while (i < open_count && strcmp(open_pages[i], p)) i++;
  if (i == 8) memmove(open_pages, open_pages + 1, sizeof open_pages - sizeof *open_pages), i = --open_count;
  if (i == open_count) snprintf(open_pages[open_count++], sizeof *open_pages, "%s", p);
#define IS(s) !strcmp(p, s)
  if (IS("account") && !naming) az_copy_text(name, sizeof name, you()->name ? you()->name : "");
  if (IS("sessions")) devices_load();
  if (IS("notifications")) tells_load();
  if (IS("gestures")) gestures_play();
  if (IS("appearance")) icons_read();
  if (IS("keywords")) *word = 0;
  if (IS("recovery") || IS("reset") || IS("password")) {
    az_type_end();
    forget_secret();
    trying = wrong = false;
  }
  if (IS("recovery")) az_type_as("recovery.key", "", false, AZ_FIELD_CODE);      // it is what one came for
  if (IS("password")) az_type_as("out.password", "", true, AZ_FIELD_PASSWORD);
  if (!strncmp(p, "session ", 8)) {
    const Device *d = device_of(p);
    az_copy_text(session_name, sizeof session_name, d && d->name ? d->name : "");
    renaming = false;
  }
#undef IS
  make(p);
}

// ==== what is done in them =========================================================================

static void copied(const char *text) {
  host_copy(text);
  az_felt(AZ_TICK);
  az_say("Copied", NULL, NULL);
}
static void saves(void) {
  prefs_save();
  again = true;
}
static void looks_change(void (*how)(Looks *l, const char *to), const char *to) {
  Looks l = looks;
  how(&l, to);
  looks_set(&l);
  again = true;
}

static void session_renames(const Device *d) {               // one that is empty stays what it was
  renaming = false;
  device_rename(d->id, session_name);
}
// ---- signing others out
static void forget_leaving(void) {
  while (leaving_count) free(leaving[--leaving_count]);
}
static void signed_out(void *of, SignedOut how) {
  again = true;
  if (how == OUT_PASSWORD) {
    if (!az_menu_has("password")) return az_menu_is_open() ? az_menu_open("password", "Password") : forget_leaving();
    return forget_secret();
  }
  went_to_page |= how == OUT_PAGE;
  forget_leaving();
  forget_secret();
  az_menu_leave("password");
  if (how == OUT_DONE)
    for (int i = 0; i < open_count; i++)
      if (!strncmp(open_pages[i], "session ", 8) && !device_of(open_pages[i])) az_menu_leave(open_pages[i]);
}
static void sign_out_these(const char *with) { devices_sign_out((const char *const *)leaving, leaving_count, with, signed_out, NULL); }
static void leaves(const Device *d) {
  if (leaving_count < 256) leaving[leaving_count++] = aza_text(aza_str(d->id));
}

// ---- what is lost by it, in a sheet, before it is done
static void asks(const char *title, const char *text, const char *yes, void (*did_)(void *of, bool yes), void *of) {
  az_type_end();
  az_ask(&(AzAsk){.title = title, .text = text, .yes = yes, .no = "Cancel", .red = true, .did = did_, .of = of});
}
static void out_yes(void *of, bool yes) {
  if (!yes) return;
  az_menu_close();
  you_sign_out();
}
static void ask_out(void) {
  asks("Sign out of Chat?", key_made()->key ? "Your new recovery key isn’t saved. Encrypted messages are lost for good." : only_here() && you()->recovery != RECOVERY_UNKNOWN ? "Your encrypted messages are on this " DEVICE " alone, and are lost for good."
       : "To read encrypted messages again you’ll need your recovery key or another device.", "Sign out", out_yes, NULL);
}
static void device_yes(void *of, bool yes) {
  const Device *d = yes ? device(of) : NULL;
  free(of);
  if (!d || d->here || devices_busy()) return;
  forget_leaving();
  leaves(d);
  sign_out_these(NULL);
}
static void others_yes(void *of, bool yes) {
  const Device *all;
  if (!yes || devices_busy()) return;
  forget_leaving();
  for (int i = 0, n = devices(&all); i < n; i++)
    if (!all[i].here) leaves(all + i);
  sign_out_these(NULL);
}
static void another_yes(void *of, bool yes) {
  if (yes) kept = false, key_make(true);
  again = true;
}
static void unkept_yes(void *of, bool yes) {
  if (yes) key_put_away(), az_menu_leave("key");
  again = true;
}
static void reset_yes(void *of, bool yes) {
  if (yes) reset_start();
  again = true;
}

static void recovered(void *of, const char *problem) {
  trying = false;
  wrong = problem && *problem;
  if (!problem) {
    forget_secret();
    az_menu_leave("recovery");
  }
  again = true;
  az_wake();
}
static void recover(void) {
  if (trying || aza_trim(aza_str(secret)).length < 8) return;
  trying = true;
  wrong = false;
  again = true;
  key_enter(secret, recovered, NULL);
}

static void did(const char *p, const char *id, bool on, const char *text) {
  const MenuPages *m = whose(p);
  again = true;
  if (m) return m->did ? m->did(p, id, on, text) : (void)0;
#define IS(s) !strcmp(id, s)
#define SETS(row_, field) if (IS(row_)) { prefs.field = on; az_felt(AZ_TICK); return saves(); }
  SETS("deleted", deleted)
  SETS("updates", updates)
  SETS("back", swipe_back)
  SETS("links", previews)
  SETS("links.encrypted", previews_encrypted)
  if (IS("reply") || IS("react")) {
    *(IS("reply") ? &prefs.swipe_to_reply : &prefs.double_tap) = on;
    az_felt(AZ_TICK);
    saves();
    return gestures_play();
  }
  if (IS("haptics")) {                                        // felt as it is turned on, and not any more once it is off
    prefs.haptics = on;
    saves();
    return az_felt(AZ_TICK);
  }
  if (IS("mention") || IS("everyone") || IS("invites") || IS("calls")) {
    az_felt(AZ_TICK);
    return tells_set(IS("mention") ? TELLS_OF_MENTION : IS("everyone") ? TELLS_OF_EVERYONE : IS("invites") ? TELLS_OF_INVITES : TELLS_OF_CALLS, on);
  }
  if (IS("receipts") || IS("typing") || IS("presence")) {
    az_felt(AZ_TICK);
    return you_privacy(IS("receipts") ? on : -1, IS("typing") ? on : -1, IS("presence") ? on : -1);
  }
  if (IS("ios")) return host_open_settings();
  if (IS("device")) return copied(you()->device ? you()->device : "");
  if (IS("manage") && profile()->page) return host_web_page(profile()->page);
  if (IS("recover")) return recover();

  if (IS("verify")) return trust_ask();
  if (IS("leave")) return key_made()->key || (only_here() && you()->recovery != RECOVERY_UNKNOWN) ? az_menu_open("signout", "Sign out") : ask_out();
  if (IS("signout")) return az_menu_open("key", "Recovery key");
  if (IS("signout.out")) return ask_out();
  if (IS("key.first")) {
    kept = false;
    return key_make(false);
  }
  if (IS("key.another")) return asks("Replace your recovery key?", "The one you have stops working at once.", "Replace key", another_yes, NULL);
  if (IS("key.done")) return kept ? unkept_yes(NULL, true) : asks("Leave without saving it?", "The key can’t be shown again. Without it and your other devices, encrypted messages are lost.", "Leave it", unkept_yes, NULL);

  if (IS("reset.start")) return asks("Start over with new keys?", "Encrypted messages that aren’t backed up can’t be read any more. This can’t be undone.", "Start over", reset_yes, NULL);
  if (IS("reset.page")) return reset_page_again();
  if (IS("reset.confirm")) {
    az_type_end();
    reset_password(secret);
    return forget_secret();
  }
  if (IS("reset.cancel")) {
    az_type_end();
    forget_secret();
    return reset_cancel();
  }

  const Device *d = !strncmp(p, "session ", 8) ? device_of(p) : NULL;
  if (IS("session.id") && d) return copied(d->id);
  if (IS("session.save") && d) return az_type_end(), session_renames(d);
  if (IS("session.out") && d && !d->here && !devices_busy())
    return asks(say("Sign out %s?", device_named(d)), "To use Chat there again you’ll sign in anew, and need your recovery key or another device to read encrypted messages.", "Sign out", device_yes, strdup(d->id));
  if (IS("others.out") && !devices_busy()) return asks("Sign out all other devices?", "On each you’ll sign in anew, and need your recovery key or another device to read encrypted messages.", "Sign out all", others_yes, NULL);
  if (IS("out.confirm") && !devices_busy() && *secret) {
    az_type_end();
    sign_out_these(secret);
    return forget_secret();
  }
#undef SETS
}

// ---- what is typed
static void typed_name(const char *text, bool done) {
  az_copy_text(name, sizeof name, text);
  AzaStr n = aza_trim(aza_str(name));
  naming = n.length && !aza_same(n, aza_str(you()->name ? you()->name : ""));
  if (done && az_returned && naming) profile_name(name);
  if (done && !n.length) az_copy_text(name, sizeof name, you()->name ? you()->name : "");
  again = true;
}
static void word_add(void) {
  if (aza_trim(aza_str(word)).length) tells_word(word, true), az_felt(AZ_TICK);
  *word = 0;
  if (az_typing_is("settings.word")) az_type("settings.word", "", false);   // for the next one
  again = true;
}
static void typed_word(const char *text, bool done) {
  az_copy_text(word, sizeof word, text);
  if (done && az_returned) word_add();
  again = true;
}
static void typed_session(const char *text, bool done) {
  for (int i = 0; i < open_count; i++) {
    const Device *d = !strncmp(open_pages[i], "session ", 8) && az_menu_has(open_pages[i]) ? device_of(open_pages[i]) : NULL;
    if (!d) continue;
    az_copy_text(session_name, sizeof session_name, text);
    renaming = strcmp(session_name, d->name ? d->name : "");
    if (done && az_returned) session_renames(d);
  }
  again = true;
}
static void typed_secret(const char *text, bool done, const char *page_, const char *then) {
  az_copy_text(secret, sizeof secret, text);
  wrong = false;
  again = true;
  if (done && az_returned && *secret && az_menu_has(page_) && then) did(page_, then, true, "");
}
static void typed_key(const char *text, bool done) { typed_secret(text, done, "recovery", "recover"); }
static void typed_reset(const char *text, bool done) { typed_secret(text, done, "reset", NULL); }   // that one is asked for by its button alone
static void typed_out(const char *text, bool done) { typed_secret(text, done, "password", "out.confirm"); }

// ---- pictures of you
static bool of_banner;
static AzChoice photo_choice(int i) { return i ? (AzChoice){.icon = AZ_TRASH, .title = of_banner ? "Remove banner" : "Remove photo", .red = true} : (AzChoice){.icon = AZ_IMAGE, .title = "Choose a photo"}; }
static void photo_picked(void *of, const char *path) {
  if (path) (of ? profile_banner : profile_face)(path);
}
static void photo_did(int i) {
  if (!i) host_pick_picture(photo_picked, of_banner ? &of_banner : NULL);
  else (of_banner ? profile_banner : profile_face)(NULL);
}
static void photo_choices(bool banner) {
  of_banner = banner;
  bool any = banner ? profile()->banner != NULL : you()->face && *you()->face;
  open_choices(&(AzChoices){.title = banner ? "Banner" : "Profile picture", .count = any ? 2 : 1, .at = photo_choice, .did = photo_did});
}

// ---- colours
static const char *const NAMED[] = {"red", "orange", "yellow", "green", "blue", "purple", "pink"};
static const char *name_choice(char out[24]) {                // the theme's own that yours was made from, if it was
  const Profile *p = profile();
  if (!p->on_dark) return NULL;
  for (int i = 0; i < 7; i++) {
    char hex[8], on_dark[8], on_light[8];
    Color c;
    snprintf(out, 24, "p:%s", NAMED[i]);
    if (!theme_color(&theme, out, &c)) continue;
    hex_of(c, hex);
    color_pair(hex, on_dark, on_light);
    if (!strcasecmp(on_dark, p->on_dark)) return out;
  }
  return p->on_light;
}
static void to_accent(Looks *l, const char *c) { az_copy_text(l->accent, sizeof l->accent, c); }
static void to_mine(Looks *l, const char *c) { az_copy_text(l->mine, sizeof l->mine, c); }
static void to_theirs(Looks *l, const char *c) { az_copy_text(l->theirs, sizeof l->theirs, c); }
static void to_light(Looks *l, const char *c) { az_copy_text(l->light, sizeof l->light, c); }
static void to_dark(Looks *l, const char *c) { az_copy_text(l->dark, sizeof l->dark, c); }
static void to_mode(Looks *l, const char *c) { l->mode = (LookMode)atoi(c); }
static void to_rows(Looks *l, const char *c) { l->rows = *c == '1'; }
static void color_take(int which, const char *choice, bool done) {
  if (done) az_felt(AZ_TICK);                                 // not for each that is only tried
  if (which != INK_NAME) return looks_change(which == INK_ACCENT ? to_accent : which == INK_MINE ? to_mine : to_theirs, choice);
  Color c;
  char hex[8];
  bool some = theme_color(&theme, choice, &c);
  if (some) hex_of(c, hex);
  if (done) profile_color(some ? hex : NULL);
  again = true;
}
static void color_picked(void *of, const char *hex, bool done) { color_take((int)(intptr_t)of, hex, done); }
static void color_touched(int which, int i) {
  char own[24];
  const char *its = swatch_choice(which, i);
  if (its) return color_take(which, its, true);
  const char *now = which == INK_ACCENT ? looks.accent : which == INK_MINE ? looks.mine : which == INK_THEIRS ? looks.theirs : name_choice(own);
  host_pick_color(now && *now == '#' ? now : NULL, color_picked, (void *)(intptr_t)which);
}

static void part_touched(int group, int i) {
  az_felt(AZ_TICK);
  switch (group) {
  case PART_MODE: looks_change(to_mode, i == 1 ? "1" : i ? "2" : "0"); break;
  case PART_ROWS: looks_change(to_rows, i ? "1" : "0"); break;
  case PART_WAY:
    prefs.reply_rightwards = i;
    saves();
    gestures_play();
    break;
  default:
    tells_mode(group == PART_DMS, i == 0 ? TELLS_ALL : i == 1 ? TELLS_MENTIONS : TELLS_NOTHING);
  }
  again = true;
}
static char undone[128];
static void word_back(void) { tells_word(undone, true); }

// ---- the button at the foot of a page
typedef struct { const char *id, *first, *second, *does; PillKind kind; bool can; } Foot;   // second: a quieter word under it, that does `does`
static bool written(const char *field) { return *(az_typing_is(field) ? az_typed() : secret); }
static Foot foot_of(int i) {
  switch (i) {
  case 0: return (Foot){"recover", trying ? "Checking…" : "Use this key", .kind = PILL_FIRST, .can = !trying && aza_trim(aza_str(az_typing_is("recovery.key") ? az_typed() : secret)).length >= 8};
  case 1: return (Foot){"key.first", "Make a recovery key", .kind = PILL_FIRST, .can = true};
  case 2: return (Foot){"key.another", "Replace key", .kind = PILL, .can = true};
  case 3: return (Foot){"key.done", "Done", .kind = PILL_FIRST, .can = true};
  case 4: return (Foot){"reset.start", reset_step() == RESET_BUSY ? "Starting over…" : "Start over", .kind = PILL_RED, .can = reset_step() != RESET_BUSY};
  case 5: return (Foot){"reset.confirm", "Continue", "Cancel", "reset.cancel", PILL_FIRST, written("reset.password")};
  case 6: return (Foot){"reset.page", "Open the page again", "Cancel", "reset.cancel", PILL_FIRST, true};
  case 7: return (Foot){"out.confirm", devices_busy() ? "Signing out…" : "Sign out", .kind = PILL_FIRST, .can = !devices_busy() && written("out.password")};
  case 8: return (Foot){"signout", key_made()->key ? "Save your recovery key" : only_here() ? "Set up a recovery key" : NULL, "Sign out", "signout.out", PILL_FIRST, true};
  }
  return (Foot){};
}
static void foot_pressed(int n) {
  Foot f = foot_of(n >> 1);
  if (f.id) did("", n & 1 ? f.does : f.id, true, "");
}

static void act(AzHot h, float x, float y) {
  if (h.what == SET_READ) return;
  if (az_typing() && h.what != SET_NAME && h.what != SET_SAVE && h.what != SET_FOOT && h.what != SET_WORD && h.what != SET_WORD_ADD) az_type_end();
  switch (h.what) {
  case SET_ME: az_menu_open("account", "Account"); break;
  case SET_BANNER:
    if (profile()->banner) photo_choices(true);
    else host_pick_picture(photo_picked, &of_banner);
    break;
  case SET_FACE: photo_choices(false); break;
  case SET_NAME:                                              // yours; n: the device's whose page it is
    if (h.n && !az_typing_is("session.name")) az_type_as("session.name", session_name, false, AZ_FIELD_NAME);
    if (!h.n && !az_typing_is("settings.name")) az_type_as("settings.name", name, false, AZ_FIELD_NAME);
    break;
  case SET_SAVE:
    az_type_end();
    if (!h.n) profile_name(name);
    for (int i = 0; h.n && i < open_count; i++)
      if (!strncmp(open_pages[i], "session ", 8) && device_of(open_pages[i])) session_renames(device_of(open_pages[i]));
    break;
  case SET_FOOT: foot_pressed(h.n); break;
  case SET_PLAY: gestures_play(); break;
  case SET_ID: copied(you()->id ? you()->id : ""); break;
  case SET_PART: part_touched(h.n >> 4, h.n & 15); break;
  case SET_SWATCH: color_touched(h.n >> 8, h.n & 255); break;
  case SET_THEME: {
    int n;
    const Theme *all = themes(h.n >> 8, &n);
    if ((h.n & 255) < n) az_felt(AZ_TICK), looks_change(h.n >> 8 ? to_dark : to_light, all[h.n & 255].id);
    break;
  }
  case SET_ICON: icon_pick(h.n); break;
  case SET_WORD:
    if (!az_typing_is("settings.word")) az_type("settings.word", word, false);
    break;
  case SET_WORD_ADD: word_add(); break;
  case SET_WORD_GONE:
    if (h.n >= tells()->word_count) break;
    az_copy_text(undone, sizeof undone, tells()->words[h.n]);
    tells_word(undone, false);
    az_felt(AZ_TICK);
    az_say("Keyword removed", "Undo", word_back);
    break;
  case SET_UNIGNORE: {
    const char *const *all;
    if (h.n < ignored(&all)) unignore(all[h.n]), az_felt(AZ_TICK);
    break;
  }
  case SET_COPY:
    if (key_made()->key) host_copy_secret(key_made()->key), az_felt(AZ_TICK), az_say("Copied", NULL, NULL), kept = true;
    break;
  case SET_SHARE:
    if (key_made()->key) host_share(key_made()->key), kept = true;
    break;
  }
  again = true;
  az_wake();
}

// ==== rows drawn by hand ===========================================================================

static TextStyle style(float size, float weight, Color c, float a) { return (TextStyle){.size = sized(size), .weight = weight, .color = fade(c, a)}; }
static float line_of(float m, float size) { return m + sized(size) * .355f; }   // the baseline of words whose capitals have their middle there

// A name in the middle of the page, 28 bold from `y` on, that is changed where it stands. `sign`: 0 as on the first page, where it leads on, 1 where it can be written.
static float name_draw(float mid, float y, float w, const char *is, const char *hint, const char *field, Color ink, float sign, float a) {
  TextStyle t = style(28, 700, *is ? ink : theme.subtle, a);
  bool typing = az_typing_is(field);
  if (typing) is = az_typed(), t.color = fade(*is ? ink : theme.subtle, a);
  if (!*is) is = hint;
  float room_ = w - 2 * 28, wide = az_text_width(is, t);
  while (t.size > sized(17) && wide > room_) t.size -= .5f, wide = az_text_width(is, t);
  t.max = room_, wide = minf(wide, room_);
  float base = y + sized(17) + t.size * .355f;
  float x = mid - wide / 2;
  if (!typing || !*az_typed()) az_text(x, base, is, t);
  if (typing) t.max = minf(wide + 8, room_ + 8), t.color = fade(ink, a), az_field(*az_typed() ? x : mid, base, az_typed(), t);
  else {                                                      // one sign makes room for the other
    float leads = clampf(1 - 2 * sign, 0, 1), writes = clampf(2 * sign - 1, 0, 1);
    if (leads > 0) az_icon(AZ_RIGHT, x + wide + 12, y + sized(17), 13, fade(theme.subtle, .8f * leads * a));
    if (writes > 0) az_icon(AZ_PENCIL, x + wide + 16, y + sized(17), 14, fade(theme.subtle, writes * a));
  }
  return y + sized(34);
}
static void save_draw(float mid, float y, bool can, int n, float a, bool live) {   // where it stays as the name grows
  float w = az_text_width("Save", style(15, 600, theme.fg, 1)) + 48;
  kit_pill((Rect){mid - w / 2, y + GAP, w, 44}, AZ_NONE, "Save", PILL_FIRST, can, a, live ? SET_SAVE : 0, n);
}

// You. The first page and the one of your account begin with the same: as the one comes, or is drawn back by a finger, it stands still and only what can be changed there comes up on it.
static struct { double at; float y; } first_me;               // where the first page has it in this frame
static void draw_who(Rect r, float a, bool live, bool account_) {
  const You *y = you();
  const Profile *p = profile();
  float wide = r.w + 2 * MARGIN, on = 0;                      // how much of the account's page is there
  if (!account_) {
    first_me = (typeof(first_me)){az_time(), r.y};
    if (!az_still && az_time() - account_me.at < .1 && account_me.x < wide * .98f && account_me.at > 0 && az_menu_words > 0) return;   // that one draws it
  } else {
    account_me = (typeof(account_me)){az_time(), r.x - MARGIN};
    on = clampf(1 - (r.x - MARGIN) / wide, 0, 1);
    if (first_me.at == az_time() && !az_still) r.x = MARGIN, r.y = mixf(first_me.y, r.y, on);
  }
  float word = a * az_menu_words, mid = r.x + r.w / 2, by = PICTURE * .03f * az_sprung(account_ ? SET_FACE : SET_ME, 0), dim = account_ && p->busy == PROFILE_FACE ? .5f : 1;
  const char *is = y->name ? y->name : y->id ? y->id : "", *id = y->id ? y->id : "";
  Rect face = {mid - PICTURE / 2 + by, r.y + by, PICTURE - 2 * by, PICTURE - 2 * by};
  az_menu_lands = face;
  avatar(face, y->face, *is ? is : "?", id, a * dim);
  float edits = on * word;
  if (edits > .01f) {                                         // with a rim of the page's own ground, so that it stands off the picture
    Rect cam = {mid + PICTURE / 2 - 30, r.y + PICTURE - 30, 32, 32};
    az_fill((Rect){cam.x - 2, cam.y - 2, 36, 36}, 18, fade(az_menu_ground, edits));
    az_fill(cam, 16, fade(mix(az_menu_group, .10f, theme.fg), edits));
    az_icon(AZ_CAMERA, cam.x + 16, cam.y + 16, 15, fade(theme.fg, edits));
  }
  Color ink = theme.fg;
  if (p->on_dark) theme_color(&theme, theme.dark ? p->on_dark : p->on_light, &ink);
  float top = r.y + PICTURE + 14, at = name_draw(mid, top, r.w, account_ ? name : is, "Your name", account_ ? "settings.name" : "", mix(theme.fg, on, ink), on, word * (p->busy == PROFILE_NAME && account_ ? .5f : 1));
  TextStyle u = style(15, 400, theme.subtle, word * (1 - .4f * az_press(SET_ID, 0)));
  u.max = r.w - 2 * 28, u.flags = TEXT_CENTER;
  float m = at + sized(10), w = minf(az_text_width(id, u), u.max);
  az_text(mid, line_of(m, 15), id, u);
  if (edits > .01f) az_icon(AZ_COPY, mid + w / 2 + 14, m, 13, fade(theme.subtle, edits));
  if (account_ && naming) save_draw(mid, r.y + who_high(), p->busy == PROFILE_NOTHING, 0, word * on, live);
  if (!live) return;
  if (!account_) return az_hot((Rect){r.x, r.y, r.w, r.h}, SET_ME, 0, say("Account, %s", is));
  if (!p->busy) az_hot((Rect){face.x - 4, face.y - 4, PICTURE + 8, PICTURE + 8}, SET_FACE, 0, "Change profile picture");
  az_hot((Rect){r.x, top - 4, r.w, sized(34) + 4}, SET_NAME, 0, "Edit name");
  az_hot((Rect){mid - w / 2 - 24, at, w + 60, maxf(sized(22), 36)}, SET_ID, 0, say("Copy address, %s", id));
}
static void draw_banner(Rect r, float a, bool live) {
  const Profile *p = profile();
  float m = r.y + r.h / 2, end = r.x + r.w - EDGE;
  bool busy = p->busy == PROFILE_BANNER;
  az_fill(r, CORNER, fade(theme.fg, .08f * az_press(SET_BANNER, 0) * a));
  az_text(r.x + EDGE, line_of(m, 17), "Banner", style(17, 400, theme.fg, a));
  if (p->banner) {
    Rect at = {end - 84, m - 17, 84, 34};
    az_photo(say("media:%s", p->banner), at, &(AzPhoto){.round = AZ_ROUND(9), .alpha = a * (busy ? .5f : 1), .ground = theme.raised});
  } else {
    TextStyle t = style(17, 400, busy ? theme.subtle : theme.accent, a);
    t.flags = TEXT_RIGHT;
    az_text(end, line_of(m, 17), busy ? "Adding…" : "Add", t);
  }
  if (live && !p->busy) az_hot(r, SET_BANNER, 0, p->banner ? "Change banner" : "Add banner");
}
static void draw_device(Rect r, const Device *d, float a, bool live) {
  float mid = r.x + r.w / 2, word = a;
  if (!d) return;
  az_icon(device_icon(d), mid, r.y + 32, 52, fade(theme.muted, a));
  float at = name_draw(mid, r.y + 64 + 12, r.w, renaming || az_typing_is("session.name") ? session_name : d->name ? d->name : "", "Unnamed device", "session.name", theme.fg, 1, word);
  TextStyle u = style(15, 400, theme.subtle, word);
  u.flags = TEXT_CENTER, u.max = r.w - 2 * EDGE;
  az_text(mid, line_of(at + sized(10), 15), d->here ? "This " DEVICE  : last_used(d), u);
  if (renaming) save_draw(mid, at + sized(22), aza_trim(aza_str(session_name)).length, 1, word, live);
  if (live) az_hot((Rect){r.x, r.y + 64 + 4, r.w, sized(34) + 12}, SET_NAME, 1, "Edit the device’s name");
}
static void draw_says(Rect r, const char *text, float a) {
  kit_words(r.x, r.y, snug(r.w - EDGE, text), text, 17, 400, fade(theme.fg, a), false);
  az_hot(r, SET_READ, 0, text);                               // to be read out: touched, it does nothing
}
static void draw_foot(Rect r, const char *what, float a, bool live) {
  Foot f = {};
  int i = 0;
  while ((f = foot_of(i)).id && strcmp(f.id, what)) i++;
  if (!f.id) return;
  // Clear of the foot, or of the keyboard; where the page is longer than the screen it comes after everything else.
  float keys = az_keyboard(), rests = mixf(OFF, keys + 16, clampf((keys - 34) / 64, 0, 1)), high = (f.first ? FILLS : 0) + (f.second ? 44 + (f.first ? GAP : 0) : 0);
  float y = maxf(r.y + 24, az_menu_size().y - rests - high), x = r.x - MARGIN + OFF, w = r.w + 2 * MARGIN - 2 * OFF;
  if (f.first) kit_pill((Rect){x, y, w, FILLS}, AZ_NONE, f.first, f.kind, f.can, a, live ? SET_FOOT : 0, i << 1), y += FILLS + GAP;
  if (!f.second) return;
  bool red = !strcmp(f.does, "signout.out");
  TextStyle t = style(17, 400, red ? theme.danger : theme.accent, a * (1 - .4f * az_press(SET_FOOT, i << 1 | 1)));
  t.flags = TEXT_CENTER;
  az_text(x + w / 2, line_of(y + 22, 17), f.second, t);
  if (live) az_hot((Rect){x, y, w, 44}, SET_FOOT, i << 1 | 1, f.second);
}

static float row_word(float end, float m, const char *text, Color c, int what, int n, float a) {   // a word at a row's end that does something; gives back how wide it is
  TextStyle t = style(17, 400, c, a * (1 - .4f * az_press(what, n)));
  t.flags = TEXT_RIGHT;
  return az_text(end, line_of(m, 17), text, t);
}
static void draw_word_field(Rect r, float a, bool live) {
  float m = r.y + r.h / 2, x = r.x + EDGE, base = line_of(m, 17), end = r.x + r.w - EDGE;
  bool typing = az_typing_is("settings.word");
  const char *text = typing ? az_typed() : word;
  bool some = aza_trim(aza_str(text)).length;
  float add = some ? row_word(end, m, "Add", theme.accent, SET_WORD_ADD, 0, a) + 12 : 0;
  TextStyle t = style(17, 400, theme.fg, a), hint = style(17, 400, theme.subtle, a);
  t.max = hint.max = end - x - add;
  if (!*text) az_text(x, base, "Add a keyword", hint);
  if (typing) az_field(x, base, text, t);
  else if (*text) az_text(x, base, text, t);
  if (live) az_hot(r, SET_WORD, 0, "Add a keyword");
  if (some && live) az_hot((Rect){end - add, r.y, add + EDGE, r.h}, SET_WORD_ADD, 0, "Add");
}
static void between(Rect r, float a) { az_fill((Rect){r.x + EDGE, r.y, r.w - 2 * EDGE, .5f}, 0, fade(theme.line, a)); }
static void draw_word(Rect r, const char *w, float a, bool live) {
  float m = r.y + r.h / 2;
  int n = 0;
  while (n < tells()->word_count && strcmp(tells()->words[n], w)) n++;
  TextStyle t = style(17, 400, theme.fg, a);
  t.max = r.w - 2 * EDGE - 32;
  az_text(r.x + EDGE, line_of(m, 17), w, t);
  az_icon(AZ_CLEAR, r.x + r.w - EDGE - 6, m, 12 * (1 - .1f * az_sprung(SET_WORD_GONE, n)), fade(theme.subtle, a));
  if (live) az_hot((Rect){r.x + r.w - 56, r.y, 56, r.h}, SET_WORD_GONE, n, say("Remove %s", w));
}
static void draw_ignored(Rect r, const char *id, float a, bool live) {
  const char *const *all;
  int n = 0, count_ = ignored(&all);
  while (n < count_ && strcmp(all[n], id)) n++;
  float m = r.y + r.h / 2, end = r.x + r.w - EDGE, w = row_word(end, m, "Stop ignoring", theme.accent, SET_UNIGNORE, n, a);
  TextStyle t = style(17, 400, theme.fg, a);
  t.max = r.w - 2 * EDGE - w - 16;
  while (t.size > sized(13) && az_text_width(id, t) > t.max) t.size -= .5f;
  az_text(r.x + EDGE, line_of(m, 17), id, t);
  if (live) az_hot((Rect){end - w - EDGE, r.y, w + 2 * EDGE, r.h}, SET_UNIGNORE, n, say("Stop ignoring %s", id));
}
// Its groups in columns, every letter in a place as wide as the next one's: so it is compared, and copied by hand.
static void draw_key(Rect r, float a, bool live) {
  const char *k = key_made()->key;
  if (!k) return;
  int across = key_columns(r.w);
  float cell = minf((r.w - 2 * EDGE) / (across * 4 + (across - 1) * .8f), sized(17) * .86f), wide = cell * (across * 4 + (across - 1) * .8f), x0 = r.x + (r.w - wide) / 2, line = sized(32);
  TextStyle t = {.size = minf(sized(19), cell * 1.24f), .weight = 500, .color = fade(theme.fg, a), .flags = TEXT_CENTER};
  int g = 0, in = 0;
  for (const char *c = k; *c; c++) {
    if (*c == ' ') { g += in > 0, in = 0; continue; }
    az_text(x0 + g % across * cell * 4.8f + (in + .5f) * cell, line_of(r.y + 20 + g / across * line + line / 2, 19), (char[2]){*c}, t);
    if (++in == 4 && c[1] && c[1] != ' ') g++, in = 0;
  }
  az_hot((Rect){r.x + EDGE, r.y + 12, r.w - 2 * EDGE, r.h - 80}, SET_READ, 1, say("Recovery key: %s", k));
  float w = (r.w - 2 * EDGE - GAP) / 2, y = r.y + r.h - EDGE - 44;
  kit_pill((Rect){r.x + EDGE, y, w, 44}, AZ_COPY, "Copy", PILL, true, a, live ? SET_COPY : 0, 0);
  kit_pill((Rect){r.x + EDGE + w + GAP, y, w, 44}, AZ_SHARE, "Save", PILL, true, a, live ? SET_SHARE : 0, 0);
}

static void draw_row(const char *p, const char *id, Rect r, float a, bool live) {
  page_wide = r.w;
  const MenuPages *m = whose(p);
  if (m) return m->drawn ? m->drawn(p, id, r, a, live) : (void)0;
  const TellsNow *t = tells();
  int groups = !t->known ? -1 : t->groups == TELLS_ALL ? 0 : t->groups == TELLS_NOTHING ? 2 : 1, dms = !t->known ? -1 : t->dms == TELLS_ALL ? 0 : t->dms == TELLS_NOTHING ? 2 : 1;
  Looks plain = looks;                                        // the theme's own colours: what each picker's Default gives
  char own[24];
  if (IS("me") || IS("account")) draw_who(r, a, live, IS("account"));
  else if (!strncmp(id, "says ", 5)) draw_says(r, id + 5, a);
  else if (!strncmp(id, "foot ", 5)) draw_foot(r, id + 5, a, live);
  else if (!strncmp(id, "device ", 7)) draw_device(r, device(id + 7), a, live);
  else if (IS("banner")) draw_banner(r, a, live);
  else if (IS("name colour")) swatches_draw(r, INK_NAME, name_choice(own), theme.fg, a, live);
  else if (IS("version")) {
    TextStyle u = style(13, 400, theme.subtle, a);
    u.flags = TEXT_CENTER;
    az_text(r.x + r.w / 2, r.y + 18 + sized(10), say("Chat %s", app_version()), u);
  } else if (IS("groups")) parts_draw(r, PART_GROUPS, groups, t->known, a, live);
  else if (IS("dms")) parts_draw(r, PART_DMS, dms, t->known, a, live);
  else if (IS("mode")) parts_draw(r, PART_MODE, (int)looks.mode, true, a, live);
  else if (IS("layout")) parts_draw(r, PART_ROWS, looks.rows, true, a, live);
  else if (IS("way")) parts_draw(r, PART_WAY, prefs.reply_rightwards, true, a, live);
  else if (IS("accent") || IS("mine") || IS("theirs")) {
    strcpy(plain.accent, "theme"), strcpy(plain.mine, "theme"), strcpy(plain.theirs, "theme");
    Theme base = theme_with(&plain, theme.dark);
    if (IS("accent")) swatches_draw(r, INK_ACCENT, looks.accent, base.accent, a, live);
    else if (IS("mine")) swatches_draw(r, INK_MINE, looks.mine, base.mine, a, live);
    else swatches_draw(r, INK_THEIRS, looks.theirs, base.raised, a, live);
  } else if (IS("light") || IS("dark")) themes_draw(r, IS("dark"), a, live);
  else if (IS("preview")) preview_draw(r, a);
  else if (IS("gestures")) {
    gestures_draw(r, a);
    if (live) az_hot((Rect){r.x, r.y, r.w, r.h - 12}, SET_PLAY, 0, "Show the gestures again");
  }
  else if (IS("icon")) icons_draw(r, a, live);
  else if (IS("word")) draw_word_field(r, a, live);
  else if (!strncmp(id, "word ", 5)) between(r, a), draw_word(r, id + 5, a, live);
  else if (!strncmp(id, "ignored ", 8)) draw_ignored(r, id + 8, a, live);
  else if (IS("key")) draw_key(r, a, live);
}
#undef IS

// ==== over time ====================================================================================

static uint64_t mixed(uint64_t h, const void *at, size_t n) {
  for (const uint8_t *b = at, *end = b + n; b < end; b++) h = (h ^ *b) * 0x100000001b3;
  return h;
}
static uint64_t mixed_text(uint64_t h, const char *s) { return mixed(h, s ? s : "\1", s ? strlen(s) : 1); }
static uint64_t shows(void) {                                 // of all that a page can say
  const You *y = you();
  int64_t n[] = {(int64_t)trust()->turn, (int64_t)key_made()->turn, (int64_t)devices_turn(), (int64_t)profile()->turn, (int64_t)tells()->turn, (int64_t)theme_turn, y->verified, y->other_devices, y->recovery,
                 y->known, y->receipts, y->typing, y->presence, looks.mode, looks.rows, host_may_notify(), devices_busy(), (int64_t)(page_wide * 4), (int64_t)(text_scale * 1024)};
  uint64_t h = mixed(0xcbf29ce484222325, n, sizeof n);
  h = mixed(h, &prefs, sizeof prefs);
  h = mixed_text(mixed_text(mixed_text(h, y->name), y->face), y->device);
  return mixed_text(h, reactions[0]);
}
static bool step(float dt, double now) {
  static bool open;
  if (!az_menu_is_open()) {
    if (open) {
      open_count = 0;
      open = false;
      naming = renaming = false;
      forget_secret();
      forget_leaving();
      looks_forget();
    }
    return false;
  }
  open = true;
  if (went_to_page && az_hand_down()) went_to_page = false, devices_load();
  bool moves = looks_step(dt);
  if (reset_step() == RESET_PASSWORD && !az_menu_has("reset")) reset_cancel();   // it was left
  int n = 0;
  for (int i = 0; i < open_count; i++)
    if (az_menu_has(open_pages[i])) memmove(open_pages[n++], open_pages[i], sizeof *open_pages);
  open_count = n;
  naming &= az_menu_has("account");                           // its page was left: it was given up
  if (renaming) {
    bool there = false;
    for (int i = 0; i < n; i++) there |= !strncmp(open_pages[i], "session ", 8);
    renaming = there;
  }
  if (naming && profile()->busy != PROFILE_NAME && you()->name && !strcmp(name, you()->name)) naming = false;
  uint64_t h = shows();
  if (h == made_of && !again) return moves;
  made_of = h;
  again = false;
  for (int i = 0; i < open_count; i++) make(open_pages[i]);
  return moves;
}

static void ended(void) {
  if (az_menu_is_open()) az_menu_close();
  naming = renaming = trying = wrong = false;
  *name = *word = 0;
  forget_secret();
  forget_leaving();
}
// Where you are signed in may be another list by the time the app is seen again, or somebody pulls it down to be sure.
static void came_back(bool on) {
  if (on && az_menu_has("sessions")) devices_again();
}
static bool pulled(const char *p, bool now) {
  if (strcmp(p, "sessions")) return false;
  if (now) devices_load();
  return true;
}
void settings_start(void) {
  trust_begin();
  devices_begin();
  tells_begin();
  when_ended(ended);
  az_menu_holds = held_open;
  az_menu_ask = opened;
  az_menu_did = did;
  az_menu_drawn = draw_row;
  az_menu_pulls = pulled;
  az_menu_from = my_face;
  when_front(came_back);
  ui_part(&(Part){.from = IN_SETTINGS, .act = act, .value = looks_value, .step = step});
  ui_typed("settings.name", typed_name);
  ui_typed("settings.word", typed_word);
  ui_typed("session.name", typed_session);
  ui_typed("recovery.key", typed_key);
  ui_typed("reset.password", typed_reset);
  ui_typed("out.password", typed_out);
}
void open_settings(const char *p) {
  az_hand_ends();
  az_type_end();
  write_focus(false);
  yours_load();
  az_menu_open("", "Settings");
  if (!p || !*p) return;
  const char *title = p;
  for (int i = 0; i < PAGE_COUNT; i++)
    if (!strcmp(PAGES[i].id, p)) title = PAGES[i].title;
  az_menu_open(p, title);
}
void open_recovery(void) {
  az_hand_ends();
  az_type_end();
  write_focus(false);
  az_menu_open("recovery", "Recovery key");
}
