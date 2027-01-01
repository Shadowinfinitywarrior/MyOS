#ifndef STDLIB_STDDEF_H_INCLUDED
#define STDLIB_STDDEF_H_INCLUDED

#include "stdint.h"

typedef int32_t wchar_t;

#define offsetof(type, member) __builtin_offsetof(type, member)

#endif