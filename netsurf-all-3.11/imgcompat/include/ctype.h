/* Freestanding stand-in for <ctype.h>. tolower/toupper resolve to the
 * definitions in lib/string.c, so nothing new has to be linked in. */
#ifndef IMGCOMPAT_CTYPE_H
#define IMGCOMPAT_CTYPE_H

int tolower(int c);
int toupper(int c);

#endif
