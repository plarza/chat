// Dates, times, sizes and sentences, in the phone's language and its 12 or 24 hours.
//
// From any thread: conversations are laid out on several. What is given back lies in a ring of the thread's own and is overwritten long after the frame. What was
// formatted once is kept, for the same minutes are written again and again; the formatters are made ahead, away from any frame.
#define Rect MacRect                                          // the system has one of its own
#include <CoreFoundation/CoreFoundation.h>
#undef Rect
#include "chat.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

int64_t format_now;

// ---- room for what is given back

enum { RING = 1 << 16, LONGEST = 1 << 12 };
typedef struct { size_t at; char bytes[RING]; } Ring;
static pthread_key_t rings;
static void ring_key(void) { pthread_key_create(&rings, free); }
static char *room_for(size_t size) {
  static pthread_once_t once = PTHREAD_ONCE_INIT;
  pthread_once(&once, ring_key);
  Ring *r = pthread_getspecific(rings);
  if (!r) pthread_setspecific(rings, r = aza_alloc(sizeof *r));
  if (r->at + size > RING) r->at = 0;
  char *out = r->bytes + r->at;
  r->at += size;
  return out;
}
static const char *given(const char *text) {
  size_t n = strlen(text) + 1;
  return memcpy(room_for(n), text, n);
}
const char *say(const char *format, ...) {
  char text[LONGEST];
  va_list args;
  va_start(args, format);
  int n = vsnprintf(text, sizeof text, format, args);
  va_end(args);
  if (n >= LONGEST) {                                         // never half a letter
    for (n = LONGEST - 1; n && (text[n] & 0xc0) == 0x80;) n--;
    text[n] = 0;
  }
  return given(n < 0 ? "" : text);
}

// ---- what day it is

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;      // of all that follows; held for a moment
static uint64_t place = 1;                                    // another number: another language, another place, another clock
static int64_t now(void) { return format_now ? format_now : aza_now_ms(); }
static struct tm local(int64_t at) {
  time_t s = (time_t)(at >= 0 ? at / 1000 : (at - 999) / 1000);
  struct tm t;
  localtime_r(&s, &t);
  return t;
}
static int64_t midnight(int64_t at, int days) {               // so many days on; a day may have 23 hours, or begin at one
  struct tm t = local(at);
  t.tm_hour = t.tm_min = t.tm_sec = 0;
  t.tm_mday += days;
  t.tm_isdst = -1;
  return (int64_t)mktime(&t) * 1000;
}
typedef struct { int64_t from, to; } Span;
static bool in(Span s, int64_t at) { return at >= s.from && at < s.to; }
static Span day_with(int64_t at) {                            // the last few are remembered: a conversation asks for the same ones over and over
  static Span days[64];
  static int next;
  static uint64_t seen;
  if (seen != place) memset(days, 0, sizeof days), seen = place;
  for (int i = 0; i < 64; i++)
    if (in(days[i], at)) return days[i];
  return days[next++ & 63] = (Span){midnight(at, 0), midnight(at, 1)};
}
static Span day_around(int64_t at) {
  pthread_mutex_lock(&lock);
  Span d = day_with(at);
  pthread_mutex_unlock(&lock);
  return d;
}
bool same_day(int64_t a, int64_t b) { return in(day_around(a), b); }
int64_t day_starts(int64_t at) { return day_around(at).from; }

typedef struct { Span day, before, year; int64_t week; } Now; // week: seven whole days ago
static Now today(void) {
  static Now is;
  static int64_t minute;
  static uint64_t seen;
  int64_t t = now();
  pthread_mutex_lock(&lock);
  if (minute != t / 60000 || seen != place) {
    minute = t / 60000, seen = place;
    is.day = day_with(t);
    is.before = day_with(is.day.from - 1);
    struct tm w = local(t), y = {.tm_year = w.tm_year, .tm_mday = 1, .tm_isdst = -1}, z = {.tm_year = w.tm_year + 1, .tm_mday = 1, .tm_isdst = -1};
    w.tm_mday -= 7, w.tm_isdst = -1;
    is.week = (int64_t)mktime(&w) * 1000;
    is.year = (Span){(int64_t)mktime(&y) * 1000, (int64_t)mktime(&z) * 1000};
  }
  Now out = is;
  pthread_mutex_unlock(&lock);
  return out;
}

// ---- the formatters

typedef enum { TIME, WEEKDAY, DAY_MONTH, DAY_MONTH_YY, LONG_DAY, LONG_DATE, MONTH, SHORT_DATE, FORMS } Form;
static const char *const forms[FORMS] = {[WEEKDAY] = "EEE", [DAY_MONTH] = "dMMM", [DAY_MONTH_YY] = "dMMMyy", [LONG_DAY] = "EEEEdMMMM", [LONG_DATE] = "dMMMMy", [MONTH] = "MMMMy", [SHORT_DATE] = "dMMMy"};
typedef struct { CFDateFormatterRef of[FORMS]; char point[8]; } Formatters;
static Formatters *made;                                      // those before go on being used until the new ones are there
typedef struct { int64_t minute; uint8_t form; char text[63]; } Kept;
static Kept kept[512];

static Formatters *make(void) {
  Formatters *f = aza_alloc(sizeof *f);
  CFLocaleRef here = CFLocaleCopyCurrent();
  for (int i = 0; i < FORMS; i++) {
    f->of[i] = CFDateFormatterCreate(NULL, here, kCFDateFormatterNoStyle, i == TIME ? kCFDateFormatterShortStyle : kCFDateFormatterNoStyle);
    if (!forms[i]) continue;
    CFStringRef want = CFStringCreateWithCString(NULL, forms[i], kCFStringEncodingUTF8), how = CFDateFormatterCreateDateFormatFromTemplate(NULL, want, 0, here);
    if (how) CFDateFormatterSetFormat(f->of[i], how), CFRelease(how);
    CFRelease(want);
  }
  CFStringRef point = CFLocaleGetValue(here, kCFLocaleDecimalSeparator);
  if (!point || !CFStringGetCString(point, f->point, sizeof f->point, kCFStringEncodingUTF8)) strcpy(f->point, ".");
  CFRelease(here);
  return f;
}
static void *makes(void *first) {
  Formatters *f = make(), *was;
  pthread_mutex_lock(&lock);
  was = made;
  made = f;
  if (!first) place++;
  memset(kept, 0, sizeof kept);
  pthread_mutex_unlock(&lock);
  if (was) {
    for (int i = 0; i < FORMS; i++) CFRelease(was->of[i]);
    free(was);
  }
  return NULL;
}
static void *makes_again(void *none) {
  tzset();
  makes(none);
  az_wake();
  return NULL;
}
static void another(CFNotificationCenterRef c, void *of, CFNotificationName name, const void *object, CFDictionaryRef info) {
  pthread_t t;
  if (!pthread_create(&t, NULL, makes_again, NULL)) pthread_detach(t);
}
static void begins(void) {
  makes("first");
  CFNotificationCenterRef c = CFNotificationCenterGetLocalCenter();
  CFNotificationCenterAddObserver(c, NULL, another, kCFLocaleCurrentLocaleDidChangeNotification, NULL, CFNotificationSuspensionBehaviorDeliverImmediately);
  CFNotificationCenterAddObserver(c, NULL, another, kCFTimeZoneSystemTimeZoneDidChangeNotification, NULL, CFNotificationSuspensionBehaviorDeliverImmediately);
}
static pthread_once_t begun = PTHREAD_ONCE_INIT;
static void *ahead(void *none) { return pthread_once(&begun, begins), none; }
void format_start(void) {
  pthread_t t;
  if (!pthread_create(&t, NULL, ahead, NULL)) pthread_detach(t);
}

static const char *written(int64_t at, Form form) {
  pthread_once(&begun, begins);
  int64_t minute = at >= 0 ? at / 60000 : (at - 59999) / 60000;
  Kept *k = kept + ((uint64_t)(minute * FORMS + form) * 0x9e3779b97f4a7c15u >> 55);
  pthread_mutex_lock(&lock);
  if (!*k->text || k->minute != minute || k->form != form) {
    CFStringRef s = CFDateFormatterCreateStringWithAbsoluteTime(NULL, made->of[form], (double)minute * 60 - kCFAbsoluteTimeIntervalSince1970);
    *k = (Kept){.minute = minute, .form = form};
    if (!s || !CFStringGetCString(s, k->text, sizeof k->text, kCFStringEncodingUTF8)) *k->text = 0;
    if (s) CFRelease(s);
  }
  char text[sizeof k->text];
  memcpy(text, k->text, sizeof text);
  pthread_mutex_unlock(&lock);
  return given(text);
}

// ---- dates

const char *time_of(int64_t at) { return written(at, TIME); }
const char *day_of(int64_t at) {
  Now t = today();
  return in(t.day, at) ? "Today" : in(t.before, at) ? "Yesterday" : written(at, in(t.year, at) ? LONG_DAY : LONG_DATE);
}
const char *list_time(int64_t at) {
  Now t = today();
  if (in(t.day, at)) return time_of(at);
  if (in(t.before, at)) return "Yesterday";
  if (at > t.week) return written(at, WEEKDAY);               // within seven whole days its weekday says which
  return written(at, in(t.year, at) ? DAY_MONTH : DAY_MONTH_YY);
}
const char *when_of(int64_t at) { return same_day(at, now()) ? time_of(at) : say("%s %s", list_time(at), time_of(at)); }
const char *moment_of(int64_t at) { return say("%s, %s", written(at, in(today().year, at) ? DAY_MONTH : SHORT_DATE), time_of(at)); }
const char *month_of(int64_t at) { return written(at, MONTH); }

// ---- numbers

// As the system's own: thousands, whole kilobytes, one place of a megabyte and two of what is larger, no zeros at the end.
const char *size_of(int64_t bytes) {
  static const char *const units[] = {"KB", "MB", "GB", "TB", "PB"};
  if (!bytes) return "Zero KB";
  if (bytes == 1) return "1 byte";
  if (bytes < 1000) return say("%lld bytes", (long long)bytes);
  int u = 0, places = 0;
  int64_t unit = 1000, whole;
  for (;; u++, unit *= 1000) {
    places = u > 2 ? 2 : u;
    int64_t step = unit / (places == 2 ? 100 : places ? 10 : 1);
    whole = bytes / step + (bytes % step * 2 >= step);
    if (whole < unit / step * 1000 || u == 4) break;          // 999.96 of one is 1 of the next
  }
  char text[32];
  int64_t of = places == 2 ? 100 : places ? 10 : 1;
  if (places) snprintf(text, sizeof text, "%lld.%0*lld", (long long)(whole / of), places, (long long)(whole % of));
  else snprintf(text, sizeof text, "%lld", (long long)whole);
  char *point = strchr(text, '.');
  if (!point) return say("%s %s", text, units[u]);
  for (char *end = text + strlen(text); end[-1] == '0' || end[-1] == '.';) {
    bool was = end[-1] == '.';
    *--end = 0;
    if (was) return say("%s %s", text, units[u]);
  }
  *point = 0;
  pthread_once(&begun, begins);
  pthread_mutex_lock(&lock);
  char mark[8];
  memcpy(mark, made->point, sizeof mark);
  pthread_mutex_unlock(&lock);
  return say("%s%s%s %s", text, mark, point + 1, units[u]);
}
const char *lasts_of(int64_t ms) {
  long long s = ms > 0 ? (ms + 500) / 1000 : 0;
  return s < 3600 ? say("%lld:%02lld", s / 60, s % 60) : say("%lld:%02lld:%02lld", s / 3600, s / 60 % 60, s % 60);
}

// ---- what went wrong: one short sentence, its first line, without a full stop

void say_problem(const char *what) {
  while (what && (*what == '\n' || *what == ' ')) what++;
  if (!what || !*what) return;
  char text[512];
  az_copy_text(text, sizeof text, what);
  text[strcspn(text, "\r\n")] = 0;
  int letters = 0;
  for (char *c = text; *c; c++) {
    if ((*c & 0xc0) == 0x80) continue;
    if (++letters == 118) {                                   // it can't be read in the time it is there
      bool more = false;
      int n = 0;
      for (char *d = c; *d; d++) n += (*d & 0xc0) != 0x80, more |= n > 3;
      if (more) strcpy(c, "…");
      break;
    }
  }
  size_t n = strlen(text);
  if (n && text[n - 1] == '.') text[n - 1] = 0;
  az_say_wrong(text);
}
