/* Minimal division support for wide kernel arithmetic.
 * __udivdi3/__umoddi3 are called by the compiler for unsigned 64/64 -> 64 division. */
#include "../include/types.h"

uint64_t __udivdi3(uint64_t numerator, uint64_t denominator) {
    uint64_t quotient, remainder;
    __asm__ volatile("xor %%edx, %%edx\n\t"
                     "divq %3\n\t"
                     : "=a"(quotient), "=d"(remainder)
                     : "a"(numerator), "m"(denominator)
                     : "cc");
    return quotient;
}

uint64_t __umoddi3(uint64_t numerator, uint64_t denominator) {
    uint64_t quotient, remainder;
    __asm__ volatile("xor %%edx, %%edx\n\t"
                     "divq %3\n\t"
                     : "=a"(quotient), "=d"(remainder)
                     : "a"(numerator), "m"(denominator)
                     : "cc");
    return remainder;
}
