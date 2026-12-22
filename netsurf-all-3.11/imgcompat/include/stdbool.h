/* Freestanding stand-in for <stdbool.h> used only when compiling the
 * vendored netsurf decoder sources. The kernel's include/stdbool.h and
 * include/types.h cannot coexist (both define bool), so this directory
 * keeps its own self-contained hosted-style headers instead of pulling
 * in types.h.
 *
 * NOTE: This uses _Bool (1-byte) while the kernel uses enum bool (4-byte).
 * This is SAFE because:
 * 1. NS TUs compile with dedicated include paths (NS*_CFLAGS) that exclude kernel headers
 * 2. No struct crossing exists between NS and kernel code (no shared bool fields)
 * 3. Any future integration would need to handle this width mismatch explicitly
 */
#ifndef IMGCOMPAT_STDBOOL_H
#define IMGCOMPAT_STDBOOL_H

#define bool _Bool
#define true 1
#define false 0
#define __bool_true_false_are_defined 1

#endif
