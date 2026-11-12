/* Freestanding stand-in for <inttypes.h>. Provides the fixed-width integer
 * types plus the printf length macros libdom/html_element.c uses to format
 * numbers ("%"PRIu32). Note the kernel's snprintf (lib/string.c:126) skips
 * the l/z/t length modifiers and reads a 32-bit argument, so only the
 * 32-bit specifiers below are safe; 64-bit ones are deliberately absent. */
#ifndef IMGCOMPAT_INTTYPES_H
#define IMGCOMPAT_INTTYPES_H

#include <stdint.h>

#define PRId8   "d"
#define PRId16  "d"
#define PRId32  "d"
#define PRIi8   "i"
#define PRIi16  "i"
#define PRIi32  "i"
#define PRIu8   "u"
#define PRIu16  "u"
#define PRIu32  "u"
#define PRIo8   "o"
#define PRIo16  "o"
#define PRIo32  "o"
#define PRIx8   "x"
#define PRIx16  "x"
#define PRIx32  "x"
#define PRIX8   "X"
#define PRIX16  "X"
#define PRIX32  "X"

#endif
