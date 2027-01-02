#ifndef _SHIM_SETJMP_H
#define _SHIM_SETJMP_H
#include <stdint.h>
typedef uint64_t jmp_buf[8];
int setjmp(jmp_buf env);
void longjmp(jmp_buf env, int val) __attribute__((noreturn));
#endif
