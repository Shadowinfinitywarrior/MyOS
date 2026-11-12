/* Freestanding stand-in for <stdint.h> for the vendored netsurf decoder
 * sources. The kernel's include/stdint.h is a 32-bit stub that lacks the
 * 64-bit types and the limit macros the decoders use; this directory keeps
 * its own definitions (widths match include/types.h exactly, so values
 * cross the TU boundary unchanged). */
#ifndef IMGCOMPAT_STDINT_H
#define IMGCOMPAT_STDINT_H

typedef unsigned char       uint8_t;
typedef signed char         int8_t;
typedef unsigned short      uint16_t;
typedef signed short        int16_t;
typedef unsigned int        uint32_t;
typedef signed int          int32_t;
typedef unsigned long long  uint64_t;
typedef signed long long    int64_t;

#define INT8_MAX   0x7f
#define INT8_MIN   (-INT8_MAX - 1)
#define UINT8_MAX  0xff
#define INT16_MAX  0x7fff
#define INT16_MIN  (-INT16_MAX - 1)
#define UINT16_MAX 0xffff
#define INT32_MAX  0x7fffffff
#define INT32_MIN  (-INT32_MAX - 1)
#define UINT32_MAX 0xffffffffu
#define INT64_MAX  0x7fffffffffffffffLL
#define INT64_MIN  (-INT64_MAX - 1)
#define UINT64_MAX 0xffffffffffffffffULL

#endif
