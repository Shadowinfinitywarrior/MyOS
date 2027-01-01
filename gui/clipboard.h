#ifndef GUI_CLIPBOARD_H
#define GUI_CLIPBOARD_H

#include "../include/types.h"

/* System-wide clipboard for copy / paste.
 *
 * The buffer lives in the kernel heap and every access is serialised by an
 * internal spinlock, so any process - the terminal, the Files app, a ring-3
 * program through a syscall, or a user-space GUI binding - can read and write
 * it without a lock of its own. One item at a time; text or raw bytes.
 *
 * A kernel-side buffer was chosen over an IPC port on purpose: kernel/ipc.c
 * exposes ports and capabilities but no clipboard service, and adding one
 * would mean a new port protocol plus a per-process syscall path. The kernel
 * buffer is reachable from every process through the kernel API and can be
 * replaced by an IPC-backed implementation later without touching callers.
 */
void clipboard_init(void);
bool clipboard_has(void);
bool clipboard_set(const char *text, size_t len);

/* Convenience wrapper for NUL-terminated text (NULL clears). */
bool clipboard_set_text(const char *text);

/* Copies the current contents into `out`. Returns false when the clipboard is
 * empty or `out_size` is 0. `len_out` receives the true length. */
bool clipboard_get(char *out, size_t out_size, size_t *len_out);
/* Returns a pointer to the live clipboard text (read-only, valid until the
 * next set/clear), or NULL when empty. NULL-safe for callers. */
const char *clipboard_get_text(void);
void clipboard_clear(void);
size_t clipboard_len(void);

#endif
