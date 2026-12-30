#pragma once
#include <stdint.h>
#include <stdbool.h>
typedef int32_t UChar32;
typedef enum { UCHAR_ALPHABETIC, UCHAR_WHITE_SPACE, UCHAR_CASE_IGNORABLE, UCHAR_CASED } UProperty;
bool u_hasBinaryProperty(UChar32 c, UProperty which);         // Chrome's own tables
