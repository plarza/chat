#pragma once
typedef long dispatch_once_t;
#define dispatch_once_f(once, of, f) do { if (!*(once)) *(once) = 1, (f)(of); } while (0)
