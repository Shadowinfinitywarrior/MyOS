/* Freestanding stand-in for <sys/time.h>. libnsutils/src/time.c falls back to
 * gettimeofday() unless _POSIX_TIMERS + _POSIX_MONOTONIC_CLOCK are defined;
 * this route keeps the upstream source untouched. Definition lives in
 * imgcompat/src/nscompat_time.c over the kernel PIT counter. */
#ifndef IMGCOMPAT_SYS_TIME_H
#define IMGCOMPAT_SYS_TIME_H

#include <stddef.h>

struct timeval {
	long long tv_sec;
	long long tv_usec;
};

int gettimeofday(struct timeval *tv, void *tz);

#endif
