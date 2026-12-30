#pragma once
#include <locale.h>
#include <stdlib.h>
#define strtod_l(s, end, l) strtod(s, end)
#define snprintf_l(to, n, l, ...) snprintf(to, n, __VA_ARGS__)
