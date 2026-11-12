/* gettimeofday() over the kernel PIT counter for the vendored netsurf
 * sources (libnsutils/src/time.c uses it as its monotonic-millisecond
 * source). The kernel's timer is monotonic, so this also satisfies
 * "never goes backwards" without extra bookkeeping here. */

#include <stdint.h>
#include <stddef.h>
#include "../include/sys/time.h"
#include "../include/time.h"

/* kernel/timer.h pulls in include/types.h, whose off_t (int32_t) collides with
 * this directory's POSIX-width sys/types.h; declare the one symbol we need. */
extern uint64_t timer_get_ms64(void);

int gettimeofday(struct timeval *tv, void *tz)
{
	(void)tz;
	if (tv == NULL)
		return -1;

	uint64_t ms = timer_get_ms64();
	tv->tv_sec = (long long)(ms / 1000);
	tv->tv_usec = (long long)((ms % 1000) * 1000);
	return 0;
}

int clock_gettime(clockid_t clk_id, struct timespec *tp)
{
	if (tp == NULL)
		return -1;

	uint64_t ms;
	switch (clk_id) {
	case CLOCK_MONOTONIC:
	case CLOCK_REALTIME:
		ms = timer_get_ms64();
		break;

	default:
		return -1;
	}

	tp->tv_sec = (time_t)(ms / 1000);
	tp->tv_nsec = (long long)((ms % 1000) * 1000000);
	return 0;
}

time_t time(time_t *t)
{
	time_t secs = (time_t)(timer_get_ms64() / 1000);
	if (t != NULL)
		*t = secs;
	return secs;
}
