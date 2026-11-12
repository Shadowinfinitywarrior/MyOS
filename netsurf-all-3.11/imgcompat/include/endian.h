/* Freestanding stand-in for <endian.h>. libnsfb/src/plot.h only includes it
 * to inspect __BYTE_ORDER__, which the compiler defines itself, so this
 * header deliberately provides no macros. */
#ifndef IMGCOMPAT_ENDIAN_H
#define IMGCOMPAT_ENDIAN_H

#endif
