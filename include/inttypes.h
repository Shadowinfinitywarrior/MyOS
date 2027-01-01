#ifndef INTTYPES_H
#define INTTYPES_H

#include "stdint.h"

#define PRId8  "d"
#define PRId16 "d"
#define PRId32 "d"
#define PRId64 "ld"

#define PRIi8  "i"
#define PRIi16 "i"
#define PRIi32 "i"
#define PRIi64 "li"

#define PRIo8  "o"
#define PRIo16 "o"
#define PRIo32 "o"
#define PRIo64 "lo"

#define PRIu8  "u"
#define PRIu16 "u"
#define PRIu32 "u"
#define PRIu64 "lu"

#define PRIx8  "x"
#define PRIx16 "x"
#define PRIx32 "x"
#define PRIx64 "lx"

#define PRIX8  "X"
#define PRIX16 "X"
#define PRIX32 "X"
#define PRIX64 "lX"

typedef int64_t intmax_t;
typedef uint64_t uintmax_t;

typedef intmax_t imax_t;
typedef uintmax_t umax_t;

#define INT8_C(val)  (int8_t)(val)
#define INT16_C(val) (int16_t)(val)
#define INT32_C(val) (int32_t)(val)
#define INT64_C(val) (int64_t)(val)

#define UINT8_C(val)  (uint8_t)(val)
#define UINT16_C(val) (uint16_t)(val)
#define UINT32_C(val) (uint32_t)(val)
#define UINT64_C(val) (uint64_t)(val)

#define INTMAX_C(val)  (intmax_t)(val)
#define UINTMAX_C(val) (uintmax_t)(val)

#endif