#ifndef STDLIB_STDINT_H_INCLUDED
#define STDLIB_STDINT_H_INCLUDED

/* 8-bit types */
typedef unsigned char uint8_t;
typedef signed char int8_t;

/* 16-bit types */
typedef unsigned short uint16_t;
typedef signed short int16_t;

/* 32-bit types */
typedef unsigned int uint32_t;
typedef signed int int32_t;

/* 64-bit types (C99 Requirement) */
typedef unsigned long long uint64_t;
typedef signed long long int64_t;

/* Size types */
typedef uint64_t size_t;
typedef int64_t ssize_t;
typedef int64_t ptrdiff_t;

/* Pointer types */
typedef uint64_t uintptr_t;
typedef int64_t intptr_t;

/* Integer types width macros (C99) */
#define INT8_MIN   (-128)
#define INT16_MIN  (-32767 - 1)
#define INT32_MIN  (-2147483647 - 1)
#define INT64_MIN  (-9223372036854775807LL - 1)
#define INT8_MAX   127
#define INT16_MAX  32767
#define INT32_MAX  2147483647
#define INT64_MAX  9223372036854775807LL

#define UINT8_MAX  0xff
#define UINT16_MAX 0xffff
#define UINT32_MAX 0xffffffff
#define UINT64_MAX 0xffffffffffffffffULL

/* Limit macros (C99) */
#define SIZE_MAX   (~(size_t)0)
#define PTRDIFF_MIN INT64_MIN
#define PTRDIFF_MAX INT64_MAX
#define INTPTR_MIN  INT64_MIN
#define INTPTR_MAX  INT64_MAX
#define UINTPTR_MAX UINT64_MAX

/* Helper macros */
#define NULL ((void *)0)

#endif /* STDLIB_STDINT_H_INCLUDED */