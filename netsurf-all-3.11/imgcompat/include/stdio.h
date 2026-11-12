/* Freestanding stand-in so the vendored netsurf decoder sources (which
 * #include <stdio.h> but use nothing from it) compile against the kernel
 * headers. Not a real stdio. */
#ifndef IMGCOMPAT_STDIO_H
#define IMGCOMPAT_STDIO_H

#endif
