#include "opens.h"
#include <stddef.h>
#include <string.h>
#include <strings.h>

Opens opens(const char *url) {
  static const char *const at_once[] = {"https", "http", "mailto", "tel"}, *const never[] = {"javascript", "vbscript", "data", "file", "about", "blob"};
  if (!url) return OPENS_NEVER;
  size_t n = 0;
  for (char c; (c = url[n]) && c != ':'; n++) {
    bool letter = (c | 32) >= 'a' && (c | 32) <= 'z';
    if (!letter && (!n || !((c >= '0' && c <= '9') || c == '+' || c == '-' || c == '.'))) return OPENS_NEVER;   // a space or a line end before it too: some would pass over that
  }
  if (!n || url[n] != ':' || !url[n + 1]) return OPENS_NEVER;
  for (size_t i = 0; i < sizeof never / sizeof *never; i++) if (strlen(never[i]) == n && !strncasecmp(url, never[i], n)) return OPENS_NEVER;
  for (size_t i = 0; i < sizeof at_once / sizeof *at_once; i++) if (strlen(at_once[i]) == n && !strncasecmp(url, at_once[i], n)) return OPENS_AT_ONCE;
  return OPENS_ASKING;
}

#ifdef TEST_OPENS
#include <assert.h>
#include <stdio.h>
int main(void) {
  for (const char *const *u = (const char *const[]){"https://a.b/c", "HTTP://a", "mailto:a@b", "tel:+61", "https://matrix.to/#/!a:b", NULL}; *u; u++) assert(opens(*u) == OPENS_AT_ONCE);
  for (const char *const *u = (const char *const[]){"shortcuts://run-shortcut?name=x", "sms:123", "itms-services://?action=x", "matrix:u/a:b", "network-aza-chat://share", "httpsx://a", NULL}; *u; u++) assert(opens(*u) == OPENS_ASKING);
  for (const char *const *u = (const char *const[]){"javascript:alert(1)", "JavaScript:x", "file:///etc", "data:text/html,x", " javascript:x", "\x01javascript:x", "java\nscript:x", "about:blank", "", ":", "https:", "https", "//a.b", "1a:x", "a b:c", NULL}; *u; u++) assert(opens(*u) == OPENS_NEVER);
  assert(opens(NULL) == OPENS_NEVER);
  puts("opens: good");
}
#endif
