#ifndef GUI_CLIPBOARD_H
#define GUI_CLIPBOARD_H

#include "../include/types.h"

/* System-wide clipboard for copy / paste. Backed by kernel heap memory so
 * any application can read / write it. */
void clipboard_init(void);
bool clipboard_has(void);
bool clipboard_set(const char *text, size_t len);
bool clipboard_get(char *out, size_t out_size, size_t *len_out);
void clipboard_clear(void);
size_t clipboard_len(void);

#endif
