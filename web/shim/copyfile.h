#pragma once
#include <stdint.h>
enum { COPYFILE_ALL = 1, COPYFILE_CLONE = 2, COPYFILE_DATA = 4, COPYFILE_EXCL = 8, COPYFILE_UNLINK = 16, COPYFILE_RECURSIVE = 32, COPYFILE_NOFOLLOW = 64, COPYFILE_MOVE = 128, COPYFILE_CLONE_FORCE = 256 };
int copyfile(const char *from, const char *to, void *state, uint32_t how);
