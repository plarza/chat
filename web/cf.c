// shim/CoreFoundation and shim/unicode, by Chrome.
#include <CoreFoundation/CoreFoundation.h>
#include <unicode/uchar.h>

struct WebCF { int count, form; char *of[8]; };
JS_CALL(cf_date) void js_date(const char *form, double at, char *to, int size);
JS_CALL(cf_upper) void js_upper(const char *s, char *to, int size);
JS_CALL(cf_first) int js_first(const char *s);                // how many bytes its first letter has, with all that belongs to it
JS_CALL(cf_said) void js_said(int what, char *to, int size);
JS_CALL(cf_week) int js_week(void);
JS_CALL(cf_is) int js_is(int c, int which);
enum { LANGUAGE, POINT, WEEKDAYS };

static struct WebCF *made(const char *s) {
  struct WebCF *t = calloc(1, sizeof *t);
  if (s) t->count = 1, t->of[0] = strdup(s);
  return t;
}
void CFRelease(CFTypeRef t) {
  if (!t) return;
  for (int i = 0; i < t->count; i++) free(t->of[i]);
  free((void *)t);
}
CFStringRef CFStringCreateWithCString(void *a, const char *s, int e) { return s ? made(s) : NULL; }
bool CFStringGetCString(CFStringRef s, char *to, CFIndex size, int e) {
  if (!s || !s->count || (CFIndex)strlen(s->of[0]) >= size) return false;
  strcpy(to, s->of[0]);
  return true;
}
CFIndex CFStringGetLength(CFStringRef s) { return s && s->count ? (CFIndex)strlen(s->of[0]) : 0; }
CFRange CFStringGetRangeOfComposedCharactersAtIndex(CFStringRef s, CFIndex at) { return (CFRange){0, js_first(s->of[0])}; }
CFStringRef CFStringCreateWithSubstring(void *a, CFStringRef s, CFRange r) {
  struct WebCF *t = made("");
  if (!s || !s->count) return t;
  free(t->of[0]);
  t->of[0] = strndup(s->of[0] + r.location, (size_t)r.length);
  return t;
}
CFMutableStringRef CFStringCreateMutable(void *a, CFIndex most) { return made(""); }
void CFStringAppend(CFMutableStringRef s, CFStringRef more) {
  size_t n = strlen(s->of[0]), m = strlen(more->of[0]);
  s->of[0] = realloc(s->of[0], n + m + 1);
  memcpy(s->of[0] + n, more->of[0], m + 1);
}
void CFStringUppercase(CFMutableStringRef s, CFLocaleRef l) {
  char to[256];
  js_upper(s->of[0], to, sizeof to);
  free(s->of[0]), s->of[0] = strdup(to);
}
static struct WebCF *said(int what) {
  char to[128];
  js_said(what, to, sizeof to);
  return made(to);
}
CFArrayRef CFLocaleCopyPreferredLanguages(void) { return said(LANGUAGE); }
CFIndex CFArrayGetCount(CFArrayRef a) { return a->count; }
CFStringRef CFArrayGetValueAtIndex(CFArrayRef a, CFIndex i) {  // lives as long as the list, or until eight others were asked for
  static struct WebCF ring[8];
  static int at;
  struct WebCF *t = ring + (at++ & 7);
  *t = (struct WebCF){.count = 1, .of = {a->of[i]}};
  return t;
}
CFLocaleRef CFLocaleCopyCurrent(void) { return made(NULL); }
CFStringRef CFLocaleGetValue(CFLocaleRef l, int which) {
  static struct WebCF *point;
  return point ? point : (point = said(POINT));
}
CFCalendarRef CFCalendarCopyCurrent(void) { return made(NULL); }
int CFCalendarGetFirstWeekday(CFCalendarRef c) { return js_week(); }
CFDateFormatterRef CFDateFormatterCreate(void *a, CFLocaleRef l, int day, int time) { return made("time"); }
CFStringRef CFDateFormatterCreateDateFormatFromTemplate(void *a, CFStringRef want, int o, CFLocaleRef l) { return made(want->of[0]); }
void CFDateFormatterSetFormat(CFDateFormatterRef f, CFStringRef how) {
  struct WebCF *t = (void *)f;
  free(t->of[0]), t->of[0] = strdup(how->of[0]);
}
CFStringRef CFDateFormatterCreateStringWithAbsoluteTime(void *a, CFDateFormatterRef f, double at) {
  char to[128];
  js_date(f->of[0], at, to, sizeof to);
  return made(to);
}
CFArrayRef CFDateFormatterCopyProperty(CFDateFormatterRef f, int which) {
  char to[128];
  js_said(WEEKDAYS, to, sizeof to);
  struct WebCF *t = calloc(1, sizeof *t);
  for (char *s = strtok(to, " "); s && t->count < 7; s = strtok(NULL, " ")) t->of[t->count++] = strdup(s);
  return t;
}
bool u_hasBinaryProperty(UChar32 c, UProperty which) {
  static uint8_t plain[4][128];                               // letters of ASCII are asked for all the time
  static bool known;
  if (!known) {
    known = true;
    for (int p = 0; p < 4; p++) for (int i = 0; i < 128; i++) plain[p][i] = (uint8_t)js_is(i, p);
  }
  return c < 0 ? false : c < 128 ? plain[which][c] : js_is(c, which);
}
