/* Assertion sink for the vendored netsurf libraries: formats the failed
 * expression and halts the kernel. Kept out of include/assert.h because that
 * header is shared by the whole kernel build and deliberately compiles
 * assertions away. */

#include <stddef.h>
#include "../include/assert.h"
#include "../include/string.h"

/* kernel/kernel.c:35 — takes a plain message, not a format string. */
extern void kernel_panic(const char *msg, const char *file, int line);
extern void serial_printf(const char *fmt, ...);

void nscompat_assert_fail(const char *expr, const char *file, int line)
{
	static char msg[128];

	snprintf(msg, sizeof(msg), "netsurf assert failed: %s", expr);
	serial_printf("netsurf assert failed: %s at %s:%d\n", expr, file, line);
	kernel_panic(msg, file, line);

	for (;;)
		__asm__ volatile("hlt");
}
