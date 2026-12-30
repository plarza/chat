// A colour of one's own (color.m). `got` with the lock, for each that is tried, "#rrggbb"; `done` with the last.
#pragma once
#include <stdbool.h>
void host_pick_color(const char *now, void (*got)(void *of, const char *hex, bool done), void *of);   // now NULL: none yet
