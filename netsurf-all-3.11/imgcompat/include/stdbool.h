/* Freestanding stand-in for <stdbool.h> used only when compiling the
 * vendored netsurf decoder sources. The kernel's include/stdbool.h and
 * include/types.h cannot coexist (both define bool), so this directory
 * keeps its own self-contained hosted-style headers instead of pulling
 * in types.h. */
#ifndef IMGCOMPAT_STDBOOL_H
#define IMGCOMPAT_STDBOOL_H

#define bool _Bool
#define true 1
#define false 0
#define __bool_true_false_are_defined 1

#endif
