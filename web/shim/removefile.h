#pragma once
enum { REMOVEFILE_RECURSIVE = 1, REMOVEFILE_KEEP_PARENT = 2 };
int removefile(const char *path, void *state, uint32_t how);
