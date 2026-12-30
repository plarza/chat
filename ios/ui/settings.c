// The settings, as rows for aza's menu. A page is made again whenever something it shows is another, and only while it is open.
//
// Whatever can't be taken back stands on a page of its own that says what it does, and is asked for twice there: nothing of the kind is one touch away.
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
static void lead(const char *text) { note(text), head(""); }  // over what it is about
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

static float me_high(void) { return profile()->banner ? 84 + sized(47) + 16 : 32 + maxf(60, sized(47)); }
static float account_high(void) { return (profile()->banner || profile()->busy == PROFILE_BANNER ? 156 - 56 : 4) + 108 + 8 + sized(40) + sized(32) + 8; }

static void first(void) {
  drawn("me", me_high(), false);
  head("");
  page("notifications", "Notifications", AZ_BELL)->tile = RGB(0xff453a);
  AzRow *look = page("appearance", "Appearance", AZ_PALETTE);
  look->tile = RGB(0x0a84ff), look->value = looks.mode == LOOK_LIGHT ? "Light" : looks.mode == LOOK_DARK ? "Dark" : "System";
  page("emoji", "Emoji", AZ_SMILE)->tile = RGB(0xffc21a);
  AzRow *r = page("security", "Security", AZ_SHIELD_CHECK);
  r->tile = RGB(0x32ade6);
  r->value = key_made()->key ? "Keep your new key" : you()->verified == 0 ? "Not verified" : you()->recovery == RECOVERY_INCOMPLETE ? "Key needed" : "";
  r->tint = theme.warning;
  page("sessions", "Sessions", AZ_MONITOR_SMARTPHONE)->tile = RGB(0x30a46c);
  page("gestures", "Gestures", AZ_POINTER)->tile = RGB(0xff9f0a);
  page("icon", "App icon", AZ_APP_WINDOW)->tile = RGB(0x5e5ce6);
  page("signout", "Sign out", AZ_LOG_OUT)->red = true;
  drawn("version", sized(18) + 28, true);
}

static void account(void) {
  drawn("account", account_high(), true);
  head("Name colour");
  drawn("name colour", swatches_high(), false);
  head("Signed in");
  value("Server", server(), 0);
  action("device", "Device", 0)->value = you()->device ? you()->device : "";
  if (profile()->page) action("manage", "Manage account", 0)->value = "↗";
}

static void notifications(void) {
  const TellsNow *t = tells();
  if (host_may_notify() == 0) {
    lead("iOS doesn’t let Chat notify you, whatever is chosen here.");
    action("ios", "Allow it in iOS Settings", AZ_BELL_OFF);
  }
  head("By default");
  drawn("groups", parts_high(page_wide, PART_GROUPS), false);
  drawn("dms", parts_high(page_wide, PART_DMS), false);
  head("Notify me about");
  toggle("mention", "Mentions of me", t->mention || !t->known)->off = !t->known;
  toggle("everyone", "@room", t->everyone || !t->known)->off = !t->known;
  toggle("invites", "Invites", t->invites || !t->known)->off = !t->known;
  toggle("calls", "Calls", t->calls || !t->known)->off = !t->known;
  head("");
  AzRow *r = page("keywords", "Keywords", 0);
  r->off = !t->known;
  r->value = !t->word_count ? "" : t->word_count == 1 ? t->words[0] : say("%d", t->word_count);
}
static void keywords(void) {
  const TellsNow *t = tells();
  drawn("word", maxf(54, sized(44)), false);
  for (int i = t->word_count; i--;) drawn(say("word %s", t->words[i]), maxf(54, sized(44)), false);   // the last one stands under the field it came from
  note("A message with one of these words notifies you, in any chat that isn’t off.");
}

static void appearance(void) {
  drawn("preview", preview_high(page_wide), true)->stays = true;
  drawn("mode", parts_high(page_wide, PART_MODE), false);
  drawn("layout", parts_high(page_wide, PART_ROWS), false);
  head("Accent");
  drawn("accent", swatches_high(), false);
  if (!looks.rows) {
    head("Your bubbles");
    drawn("mine", swatches_high(), false);
    head("Everyone else’s");
    drawn("theirs", swatches_high(), false);
  }
  head("Light");
  drawn("light", themes_high(page_wide, false), true);
  head("Dark");
  drawn("dark", themes_high(page_wide, true), true);
  head("");
  toggle("deleted", "Show deleted messages", prefs.deleted);
  toggle("updates", "Show chat updates", prefs.updates);
}

static void gestures(void) {
  drawn("gestures", gestures_high(), true);
  toggle("reply", "Swipe to reply", prefs.swipe_to_reply);
  if (prefs.swipe_to_reply) drawn("way", parts_high(page_wide, PART_WAY), false);
  toggle("react", "Double-tap to react", prefs.double_tap);
  bool taken = prefs.swipe_to_reply && prefs.reply_rightwards;   // to the right means something else then
  toggle("back", "Swipe anywhere to go back", prefs.swipe_back && !taken)->off = taken;
  head("");
  toggle("haptics", "Haptics", prefs.haptics);
}

static void icon(void) { drawn("icon", icons_high(), false); }
static void enter_key(void) { page("recovery", "Enter recovery key", AZ_KEY); }
static void security(void) {
  const You *y = you();
  head("This device");
  AzRow *r = value("Verification", y->verified < 0 ? "Checking…" : verified() ? "Verified" : "Not verified", AZ_SHIELD_CHECK);
  r->tint = y->verified < 0 ? (Color){} : verified() ? theme.success : theme.warning;
  if (y->verified == 0) {
    if (y->other_devices != 0) action("verify", "Verify with another device", AZ_MONITOR_SMARTPHONE);
    enter_key();
  }
  head("Recovery");
  r = value("Key backup", y->recovery == RECOVERY_ON ? "On" : y->recovery == RECOVERY_INCOMPLETE ? "Key needed" : y->recovery == RECOVERY_OFF ? "Off" : "…", AZ_CLOUD);
  if (y->recovery == RECOVERY_ON) r->tint = theme.success;
  if (y->recovery == RECOVERY_INCOMPLETE) r->tint = theme.warning;
  if (key_made()->key || key_made()->busy) page("key", key_made()->key ? "Your new recovery key" : "A new recovery key", AZ_KEY);
  else if (y->recovery == RECOVERY_OFF) page("key", "Set up recovery", AZ_CIRCLE_PLUS);
  else if (y->recovery == RECOVERY_ON) page("key", "Get a new recovery key", AZ_REFRESH_CW);
  else if (y->recovery == RECOVERY_INCOMPLETE && y->verified != 0) enter_key();   // offered once: with this device not verified it stands above
  head("Privacy");
  if (y->known) {
    toggle("receipts", "Send read receipts", y->receipts);
    toggle("typing", "Show when you’re typing", y->typing);
    toggle("presence", "Show when you’re online", y->presence);
  }
  toggle("links", "Link previews", prefs.previews);
  if (prefs.previews) toggle("links.encrypted", "In encrypted chats", prefs.previews_encrypted);
  const char *const *all;
  int n = ignored(&all);
  if (n) head("Ignored");
  for (int i = 0; i < n && i < 128; i++) drawn(say("ignored %s", all[i]), maxf(54, sized(44)), false);
  head("Identity");
  r = page("reset", "Reset identity", AZ_ROTATE_CCW);
  r->red = true;
}

static void recovery(void) {
  lead("Enter your recovery key to read your encrypted messages here.");
  AzRow *r = row(AZ_ROW_SECRET, "recovery.key", "Recovery key");
  r->value = secret;
  r->field = AZ_FIELD_CODE;
  r->off = trying;
  if (wrong) note("That key didn’t work");
  head("");
  size_t n = aza_trim(aza_str(az_typing_is("recovery.key") ? az_typed() : secret)).length;
  r = action("recover", trying ? "Verifying" : "Verify", AZ_KEY);
  r->off = n < 8 && !trying;
  r->busy = trying;
}

static void key(void) {
  const KeyMade *k = key_made();
  if (k->key) {
    drawn("key", 0, true)->high = 16 + sized(20) + 12 + kit_words(0, 0, page_wide - 32, "•••• •••• •••• •••• •••• •••• •••• •••• •••• •••• •••• ••••", 16, 500, (Color){}, false) + 14 + 44 + 16;
    lead("Keep it somewhere you can reach without this iPhone, such as a password manager. Once you are done it can’t be shown again.");
    action("key.done", "Done", AZ_CHECK)->red = !kept;
    return;
  }
  if (k->busy) {
    if (k->of) {
      AzRow *r = row(AZ_ROW_PROGRESS, "key.busy", k->step ? k->step : "Backing up keys");
      r->value = say("%lld of %lld", (long long)k->done, (long long)k->of);
      r->progress = (float)k->done / (float)k->of;
    } else row(AZ_ROW_VALUE, "key.waits", k->step ? k->step : "Making a key")->busy = true;
    return;
  }
  if (you()->recovery == RECOVERY_ON) {
    lead("The new key opens your encrypted messages on a new device. Your old key stops working.");
    action("key.another", "New key", AZ_REFRESH_CW)->red = true;
  } else {
    lead("A recovery key opens your encrypted messages when you have no other device at hand. You get it once, to keep somewhere safe.");
    action("key.first", "Make a recovery key", AZ_KEY);
  }
}

static void reset(void) {
  switch (reset_step()) {
  case RESET_PASSWORD:
    lead("Confirm with your password");
    AzRow *field = row(AZ_ROW_SECRET, "reset.password", "Password");
    field->value = secret, field->field = AZ_FIELD_PASSWORD;
    head("");
    {
      AzRow *r = action("reset.confirm", "Reset", AZ_ROTATE_CCW);
      r->red = true;
      r->off = !*(az_typing_is("reset.password") ? az_typed() : secret);
    }
    action("reset.cancel", "Cancel", 0);
    break;
  case RESET_PAGE:
    lead("Allow it on your account’s page. It goes ahead here as soon as you have.");
    row(AZ_ROW_VALUE, "reset.waits", "Waiting for your approval")->busy = true;
    action("reset.page", "Open the page again", AZ_GLOBE);
    head("");
    action("reset.cancel", "Cancel", 0);
    break;
  default:
    lead("Your other sessions will need verifying again, and messages that aren’t in key backup can’t be read anymore.");
    AzRow *r = action("reset.start", reset_step() == RESET_BUSY ? "Resetting" : "Reset", AZ_ROTATE_CCW);
    r->red = reset_step() != RESET_BUSY;
    r->busy = reset_step() == RESET_BUSY;
  }
}

static AzIcon device_icon(const Device *d) { return d->kind == DEVICE_PHONE ? AZ_SMARTPHONE : d->kind == DEVICE_TABLET ? AZ_TABLET : d->kind == DEVICE_LAPTOP ? AZ_LAPTOP : AZ_GLOBE; }
static void sessions(void) {
  const Device *all;
  int n = devices(&all), i = 0;
  if (n && all->here) {
    head("This session");
    AzRow *r = page(say("session %s", all->id), all->name ? all->name : "Unnamed session", device_icon(all));
    r->detail = all->id;
    r->value = you()->verified < 0 ? "" : verified() ? "Verified" : "Not verified";
    r->tint = verified() ? theme.success : theme.warning;
    i = 1;
  }
  int others_ = n - i;
  if (!others_) return;
  head(say("Other sessions · %d", others_));
  for (; i < n && i < 128; i++) {                             // one without a name is called that: its id is no title
    AzRow *r = page(say("session %s", all[i].id), all[i].name ? all[i].name : "Unnamed session", device_icon(all + i));
    r->detail = device_detail(all + i);
  }
  head("");
  AzRow *r = page("others", others_ == 1 ? "Sign out the other session" : "Sign out all other sessions", AZ_LOG_OUT);
  r->red = true;
  r->busy = devices_busy();
}
static const Device *device_of(const char *p) {               // a page's id may have been cut
  const Device *all;
  for (int i = 0, n = devices(&all); i < n; i++)
    if (!strncmp(all[i].id, p + 8, 63 - 8)) return all + i;
  return NULL;
}
static void session(const char *p) {
  const Device *d = device_of(p);
  if (!d) {
    note("This session is signed out.");
    return;
  }
  head("");
  AzRow *named = row(AZ_ROW_TEXT, "session.name", "Name");
  named->value = renaming ? session_name : d->name ? d->name : "", named->field = AZ_FIELD_NAME;
  if (renaming) {                                             // return saves it too; leaving never does
    action("session.save", "Save", AZ_CHECK)->off = !aza_trim(aza_str(session_name)).length;
    action("session.keep", "Cancel", AZ_X);
    head("");
  }
  if (d->seen) value("Last used", d->here ? "Now" : aza_find(aza_str(device_detail(d)), AZA_STR(" · ")) < 0 ? device_detail(d) : say("%.*s", (int)aza_find(aza_str(device_detail(d)), AZA_STR(" · ")), device_detail(d)), 0);
  if (d->ip) value("Address", d->ip, 0);
  action("session.id", "ID", 0)->value = d->id;
  if (d->here) return;
  head("");
  AzRow *r = action("session.out", devices_busy() ? "Signing out" : "Sign out", AZ_LOG_OUT);
  r->red = !devices_busy();
  r->busy = devices_busy();
  note("It will need to sign in again, and verify to read encrypted messages.");
}
static void others_out(void) {
  const Device *all;
  int n = devices(&all) - 1;
  lead("They’ll need to sign in again, and verify to read encrypted messages.");
  AzRow *r = action("others.out", devices_busy() ? "Signing out" : n == 1 ? "Sign out 1 session" : say("Sign out %d sessions", n), AZ_LOG_OUT);
  r->off = n < 1;
  r->red = !devices_busy();
  r->busy = devices_busy();
}
static void password(void) {
  lead("Confirm with your password");
  AzRow *field = row(AZ_ROW_SECRET, "out.password", "Password");
  field->value = secret, field->field = AZ_FIELD_PASSWORD;
  head("");
  AzRow *r = action("out.confirm", devices_busy() ? "Signing out" : "Sign out", AZ_LOG_OUT);
  r->busy = devices_busy();
  r->red = !r->busy;
  r->off = !*(az_typing_is("out.password") ? az_typed() : secret) && !r->busy;
}

static void sign_out(void) {
  if (key_made()->key) {
    lead("Your new recovery key hasn’t been kept yet: without it nothing encrypted can be read again.");
    page("key", "Your new recovery key", AZ_KEY);
    head("");
  } else if (only_here() && you()->recovery != RECOVERY_UNKNOWN) {
    lead("Your encrypted messages can be read on this iPhone alone: there is no key backup, and no other device of yours. Once you sign out they are lost for good.");
    if (you()->recovery == RECOVERY_OFF) page("key", "Set up recovery", AZ_CIRCLE_PLUS), head("");
  } else lead("Messages in encrypted rooms need your recovery key or another device to read again.");
  action("out", "Sign out", AZ_LOG_OUT)->red = true;
}

static const struct { const char *id, *title; void (*make)(void); } PAGES[] = {
    {"", "Settings", first}, {"account", "Account", account}, {"notifications", "Notifications", notifications}, {"keywords", "Keywords", keywords}, {"appearance", "Appearance", appearance},
    {"gestures", "Gestures", gestures}, {"icon", "App icon", icon}, {"security", "Security", security}, {"recovery", "Verify this device", recovery}, {"key", "Recovery key", key}, {"reset", "Reset identity", reset},
    {"sessions", "Sessions", sessions}, {"others", "Sign out", others_out}, {"password", "Password", password}, {"signout", "Sign out", sign_out}};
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

static void forget_secret(void) {
  aza_wipe(secret, sizeof secret);
  if (!az_typing()) az_text_changed("");                      // the field's own memory of it
}
static void opened(const char *p) {
  int i = 0;
  while (i < open_count && strcmp(open_pages[i], p)) i++;
  if (i == 8) memmove(open_pages, open_pages + 1, sizeof open_pages - sizeof *open_pages), i = --open_count;
  if (i == open_count) snprintf(open_pages[open_count++], sizeof *open_pages, "%s", p);
#define IS(s) !strcmp(p, s)
  if (IS("account") && !naming) az_copy_text(name, sizeof name, you()->name ? you()->name : "");
  if (IS("sessions")) devices_load();
  if (IS("notifications")) tells_load();
  if (IS("gestures")) gestures_play();
  if (IS("icon")) icons_read();
  if (IS("keywords")) *word = 0;
  if (IS("recovery") || IS("reset") || IS("password")) {
    az_type_end();
    forget_secret();
    trying = wrong = false;
  }
  if (IS("recovery")) az_type_as("recovery.key", "", true, AZ_FIELD_CODE);      // it is what one came for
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
  az_menu_leave("others");
  if (how == OUT_DONE)
    for (int i = 0; i < open_count; i++)
      if (!strncmp(open_pages[i], "session ", 8) && !device_of(open_pages[i])) az_menu_leave(open_pages[i]);
}
static void sign_out_these(const char *with) { devices_sign_out((const char *const *)leaving, leaving_count, with, signed_out, NULL); }
static void leaves(const Device *d) {
  if (leaving_count < 256) leaving[leaving_count++] = aza_text(aza_str(d->id));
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
  if (IS("verify")) return trust_ask();
  if (IS("recover")) return recover();

  if (IS("key.first") || IS("key.another")) {
    kept = false;
    return key_make(IS("key.another"));
  }
  if (IS("key.done")) {
    key_put_away();
    return az_menu_leave("key");
  }

  if (IS("reset.start")) return reset_start();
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
  if (IS("session.save") && d) return session_renames(d);
  if (IS("session.keep") && d) {
    az_copy_text(session_name, sizeof session_name, d->name ? d->name : "");
    renaming = false;
    return;
  }
  if (IS("session.out") && d && !d->here && !devices_busy()) {
    forget_leaving();
    leaves(d);
    return sign_out_these(NULL);
  }
  if (IS("others.out") && !devices_busy()) {
    const Device *all;
    forget_leaving();
    for (int i = 0, n = devices(&all); i < n; i++)
      if (!all[i].here) leaves(all + i);
    return sign_out_these(NULL);
  }
  if (IS("out.confirm") && !devices_busy() && *secret) {
    az_type_end();
    sign_out_these(secret);
    return forget_secret();
  }
  if (IS("out")) {
    az_menu_close();
    you_sign_out();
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
static const char *name_choice(char out[24]) {                // the theme's own that yours was made from, if it was
  const Profile *p = profile();
  if (!p->on_dark) return NULL;
  Swatch s[16];
  for (int i = 0, n = swatches(&theme, s); i < n; i++) {
    char hex[8], on_dark[8], on_light[8];
    hex_of(s[i].color, hex);
    color_pair(hex, on_dark, on_light);
    if (!strcasecmp(on_dark, p->on_dark)) return snprintf(out, 24, "p:%s", s[i].id), out;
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
  char id[24], own[24];
  const char *its = swatch_choice(i, id);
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

static void act(AzHot h, float x, float y) {
  if (az_typing() && h.what != SET_NAME && h.what != SET_WORD && h.what != SET_WORD_ADD) az_type_end();
  switch (h.what) {
  case SET_ME: az_menu_open("account", "Account"); break;
  case SET_BANNER: photo_choices(true); break;
  case SET_FACE: photo_choices(false); break;
  case SET_ADD: host_pick_picture(photo_picked, &of_banner); break;
  case SET_NAME:
    if (!az_typing_is("settings.name")) az_type_as("settings.name", name, false, AZ_FIELD_NAME);
    break;
  case SET_SAVE: profile_name(name); break;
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

static void lit(Rect r, int what, int n, float a) {           // as the menu's own rows are
  float in = az_press(what, n);
  if (in > .004f || az_chosen(what, n)) az_fill((Rect){r.x + 5, r.y + 5, r.w - 10, r.h - 10}, 21, fade(theme.fg, .08f * maxf(in, az_chosen(what, n)) * a));
}
static TextStyle style(float size, float weight, Color c, float a) { return (TextStyle){.size = sized(size), .weight = weight, .color = fade(c, a)}; }
static void banner_draw(Rect r, AzCorners round, float a) {
  az_photo(say("media:%s", profile()->banner), r, &(AzPhoto){.round = round, .alpha = a, .ground = theme.raised});
}

static void draw_me(Rect r, float a, bool live) {
  const You *y = you();
  bool banner = profile()->banner;
  if (banner) banner_draw((Rect){r.x, r.y, r.w, 72}, (AzCorners){CORNER, CORNER, 0, 0}, a);
  else lit(r, SET_ME, 0, a);
  float m = banner ? r.y + 84 + sized(47) / 2 : r.y + r.h / 2, cy = banner ? r.y + 84 : m, x = r.x + 20 + 60 + 14, right = r.x + r.w - 40;
  if (banner) az_fill((Rect){r.x + 16, cy - 34, 68, 68}, 34, fade(theme.floating, a));   // the card's colour round it lifts it off the picture
  avatar((Rect){r.x + 20, cy - 30, 60, 60}, y->face, y->name ? y->name : y->id ? y->id : "?", y->id ? y->id : "", a);
  TextStyle t = style(21, 700, theme.fg, a), u = style(14.5f, 430, theme.subtle, a);
  t.track = -.5f;
  t.max = u.max = right - x;
  az_text(x, m - sized(4), y->name ? y->name : y->id ? y->id : "", t);
  az_text(x, m + sized(18), y->id ? y->id : "", u);
  az_icon(AZ_RIGHT, r.x + r.w - 24, m, 12, fade(theme.subtle, a));
  if (live) az_hot(r, SET_ME, 0, say("Account, %s", y->name ? y->name : y->id ? y->id : ""));
}

static void draw_account(Rect r, float a, bool live) {
  const You *y = you();
  const Profile *p = profile();
  bool banner = p->banner || p->busy == PROFILE_BANNER;
  float top = r.y + (banner ? 156 - 56 : 4), k = 1 - .02f * az_sprung(SET_BANNER, 0);
  if (banner) {
    Rect b = {r.x + r.w * (1 - k) / 2, r.y + 156 * (1 - k) / 2, r.w * k, 156 * k};
    float busy = p->busy == PROFILE_BANNER ? .5f : 1;
    if (p->banner) banner_draw(b, (AzCorners)AZ_ROUND(CORNER), a * busy);
    else az_fill(b, CORNER, fade(theme.sunken, a));
    if (live && !p->busy) az_hot((Rect){r.x, r.y, r.w, 156}, SET_BANNER, 0, "Change banner");
  } else {
    float w = az_text_width("Add banner", style(14, 600, theme.fg, 1)) + 24 + 28;
    kit_pill((Rect){r.x + r.w - w, r.y, w, 44}, AZ_IMAGE_PLUS, "Add banner", PILL, !p->busy, a, live ? SET_ADD : 0, 0);
  }
  // Your picture, over the banner's foot, on the text line of the rows below.
  k = 1 - .03f * az_sprung(SET_FACE, 0);
  float cx = r.x + 18 + 48, cy = top + 6 + 48;
  az_fill((Rect){cx - 54 * k, cy - 54 * k, 108 * k, 108 * k}, 54 * k, fade(theme.main, a));
  avatar((Rect){cx - 48 * k, cy - 48 * k, 96 * k, 96 * k}, y->face, y->name ? y->name : y->id ? y->id : "?", y->id ? y->id : "", a * (p->busy == PROFILE_FACE ? .5f : 1));
  Rect cam = {cx + 48 - 32, cy + 48 - 32, 34, 34};
  az_fill(cam, 17, fade(theme.floating, a));
  az_stroke(cam, 17, .5f, fade(theme.line_strong, a));
  az_icon(AZ_CAMERA, cam.x + 17, cam.y + 17, 15, fade(theme.fg, a));
  if (live && !p->busy) az_hot((Rect){cx - 54, cy - 54, 108, 108}, SET_FACE, 0, "Change profile picture");

  // Your name is changed where it shows, in the colour it shows in.
  float base = top + 108 + 8 + sized(30), x = r.x + 18, room_ = r.w - 36;
  Color ink = theme.fg;
  if (p->on_dark) theme_color(&theme, theme.dark ? p->on_dark : p->on_light, &ink);
  TextStyle t = style(28, 740, ink, a * (p->busy == PROFILE_NAME ? .5f : 1));
  t.track = -.8f;
  bool typing = az_typing_is("settings.name");
  float save = naming ? maxf(az_text_width("Save", style(15, 600, theme.fg, 1)) + 40, 72) : 44, w;
  t.max = room_ - save - 10;
  if (!*name && !typing) t.color = fade(theme.subtle, a), w = az_text(x, base, "Your name", t);
  else if (typing) {
    if (!*az_typed()) az_text(x, base, "Your name", (TextStyle){.size = t.size, .weight = t.weight, .track = t.track, .color = fade(theme.subtle, a)});
    w = az_field(x, base, az_typed(), t);
  } else w = az_text(x, base, name, t);
  float m = base - sized(10);
  if (naming) kit_pill((Rect){minf(x + w + 12, r.x + r.w - save), m - 22, save, 44}, AZ_NONE, "Save", PILL_FIRST, p->busy == PROFILE_NOTHING, a, live ? SET_SAVE : 0, 0);
  else if (!typing) az_icon(AZ_PENCIL, x + w + 22, m, 15 * (1 - .16f * az_sprung(SET_NAME, 0)), fade(mix(theme.fg, az_press(SET_NAME, 0), theme.subtle), a));
  if (live) az_hot((Rect){r.x, m - 22, (naming ? minf(x + w + 8, r.x + r.w - save - 4) : r.x + r.w) - r.x, 44}, SET_NAME, 0, "Edit name");

  float foot = base + sized(28);
  TextStyle u = style(15, 430, theme.subtle, a * (1 - .4f * az_press(SET_ID, 0)));
  u.max = room_ - 24;
  w = az_text(x, foot, y->id ? y->id : "", u);
  az_icon(AZ_COPY, x + w + 14, foot - sized(5), 12, u.color);
  if (live) az_hot((Rect){r.x, foot - sized(5) - 20, w + 48, 44}, SET_ID, 0, say("Copy user ID, %s", y->id ? y->id : ""));
}

static void draw_word_field(Rect r, float a, bool live) {
  float m = r.y + r.h / 2, x = r.x + 60, base = m + sized(5.8f);
  bool typing = az_typing_is("settings.word");
  const char *text = typing ? az_typed() : word;
  bool some = aza_trim(aza_str(text)).length;
  TextStyle t = style(16, 450, theme.fg, a);
  t.max = r.x + r.w - 18 - x - (some ? 70 : 0);
  az_icon(AZ_PLUS, r.x + 28, m, 15, fade(theme.subtle, a));
  if (!*text) az_text(x, base, "Add a word that notifies you", (TextStyle){.size = t.size, .weight = t.weight, .max = t.max, .color = fade(theme.subtle, a)});
  if (typing) az_field(x, base, text, t);
  else if (*text) az_text(x, base, text, t);
  if (live) az_hot(r, SET_WORD, 0, "Add a word that notifies you");
  if (!some) return;
  TextStyle u = style(15, 620, theme.accent, a * (1 - .4f * az_press(SET_WORD_ADD, 0)));
  u.flags = TEXT_RIGHT;
  az_text(r.x + r.w - 20, base, "Add", u);
  if (live) az_hot((Rect){r.x + r.w - 70, r.y, 70, r.h}, SET_WORD_ADD, 0, "Add");
}
static void draw_word(Rect r, const char *w, float a, bool live) {
  float m = r.y + r.h / 2;
  int n = 0;
  while (n < tells()->word_count && strcmp(tells()->words[n], w)) n++;
  az_icon(AZ_TEXT_SEARCH, r.x + 28, m, 18, fade(theme.muted, a));
  TextStyle t = style(16.5f, 520, theme.fg, a);
  t.max = r.w - 60 - 56;
  az_text(r.x + 60, m + sized(6), w, t);
  az_icon(AZ_CLEAR, r.x + r.w - 28, m, 12 * (1 - .1f * az_sprung(SET_WORD_GONE, n)), fade(theme.subtle, a));
  if (live) az_hot((Rect){r.x + r.w - 56, r.y, 56, r.h}, SET_WORD_GONE, n, say("Remove %s", w));
}
static void draw_ignored(Rect r, const char *id, float a, bool live) {
  const char *const *all;
  int n = 0, count_ = ignored(&all);
  while (n < count_ && strcmp(all[n], id)) n++;
  float m = r.y + r.h / 2, w = az_text_width("Unignore", style(15, 600, theme.fg, 1)) + 32;
  az_icon(AZ_USER_X, r.x + 28, m, 18, fade(theme.muted, a));
  TextStyle t = style(16, 480, theme.fg, a);
  t.max = r.w - 60 - w - 24;
  az_text(r.x + 60, m + sized(6), id, t);
  kit_pill((Rect){r.x + r.w - 10 - w, m - 22, w, 44}, AZ_NONE, "Unignore", PILL, true, a, live ? SET_UNIGNORE : 0, n);
}
static void draw_key(Rect r, float a, bool live) {
  const char *k = key_made()->key;
  if (!k) return;
  // Never on the screen: dots, in the key's groups. Copy and Save give the key itself.
  char dots[1024];
  size_t n = 0;
  for (const char *c = k; *c && n < sizeof dots - 4; c++) {
    if (*c == ' ') dots[n++] = ' ';
    else memcpy(dots + n, "•", 3), n += 3;
  }
  dots[n] = 0;
  az_fill(r, CORNER, fade(theme.warning, .12f * a));
  az_stroke(r, CORNER, 1, fade(theme.warning, .4f * a));
  az_text(r.x + 16, r.y + 16 + sized(15), "Your new recovery key", style(14, 620, theme.fg, a));
  kit_words(r.x + 16, r.y + 16 + sized(20) + 12, r.w - 32, dots, 16, 500, fade(theme.fg, a), false);
  az_hot((Rect){r.x + 16, r.y + 16, r.w - 32, r.h - 90}, IN_SETTINGS + 99, 0, "Recovery key, hidden");
  float w = (r.w - 32 - GAP) / 2, y = r.y + r.h - 16 - 44;
  kit_pill((Rect){r.x + 16, y, w, 44}, AZ_COPY, "Copy", PILL, true, a, live ? SET_COPY : 0, 0);
  kit_pill((Rect){r.x + 16 + w + GAP, y, w, 44}, AZ_SHARE, "Save", PILL, true, a, live ? SET_SHARE : 0, 0);
}

static void draw_row(const char *p, const char *id, Rect r, float a, bool live) {
  page_wide = r.w;
  const MenuPages *m = whose(p);
  if (m) return m->drawn ? m->drawn(p, id, r, a, live) : (void)0;
  const TellsNow *t = tells();
  int groups = !t->known ? -1 : t->groups == TELLS_ALL ? 0 : t->groups == TELLS_NOTHING ? 2 : 1, dms = !t->known ? -1 : t->dms == TELLS_ALL ? 0 : t->dms == TELLS_NOTHING ? 2 : 1;
  Looks plain = looks;                                        // the theme's own colours: what each picker's Default gives
  char own[24];
  if (IS("me")) draw_me(r, a, live);
  else if (IS("account")) draw_account(r, a, live);
  else if (IS("name colour")) swatches_draw(r, INK_NAME, name_choice(own), theme.fg, a, live);
  else if (IS("version")) {
    TextStyle u = style(12.5f, 430, theme.subtle, a);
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
  else if (IS("gestures")) gestures_draw(r, a);
  else if (IS("icon")) icons_draw(r, a, live);
  else if (IS("word")) draw_word_field(r, a, live);
  else if (!strncmp(id, "word ", 5)) draw_word(r, id + 5, a, live);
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
  if (renaming) {                                             // its page was left: it was given up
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
  if (on && (az_menu_has("sessions") || az_menu_has("others"))) devices_again();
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
  az_menu_open("recovery", "Verify this device");
}
