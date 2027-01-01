#include "../include/types.h"

/* Minimal freestanding C++ ABI runtime hooks */
void *__dso_handle = 0;

void __cxa_pure_virtual(void) {
    for (;;) __asm__ volatile("hlt");
}

int __cxa_atexit(void (*func)(void *), void *arg, void *dso) {
    (void)func; (void)arg; (void)dso;
    return 0;
}

void __cxa_finalize(void *dso) {
    (void)dso;
}
