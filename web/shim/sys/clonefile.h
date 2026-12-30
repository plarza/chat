#pragma once
#include <copyfile.h>
#define CLONE_NOFOLLOW 1
#define clonefile(a, b, how) copyfile(a, b, NULL, COPYFILE_ALL)
