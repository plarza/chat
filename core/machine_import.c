#include "machine.h"
bool import_old(Machine *m, const char *folder, const uint8_t key[static 32], bool *found, Problem *p);
bool import_old(Machine *m, const char *folder, const uint8_t key[static 32], bool *found, Problem *p) { (void)m, (void)folder, (void)key, (void)p; *found = false; return true; }
