#pragma once
#include <stdlib.h>
#define kSecRandomDefault 0
#define SecRandomCopyBytes(which, n, to) (arc4random_buf(to, (size_t)(n)), 0)
void arc4random_buf(void *to, size_t n);
