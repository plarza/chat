// What becomes of a link that was touched. Its words can say anything, and an address of another app may make that do something.
#pragma once
typedef enum { OPENS_NEVER, OPENS_ASKING, OPENS_AT_ONCE } Opens;
Opens opens(const char *url);
