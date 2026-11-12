/* Freestanding stand-in for <time.h>. Provides just enough of the POSIX
 * monotonic-clock surface for libnsutils/src/time.c to take its
 * clock_gettime(CLOCK_MONOTONIC) path (the commented-out gettimeofday
 * fallback trips "#warning", which is fatal under -Werror). Implementation
 * is in imgcompat/src/nscompat_time.c over the kernel PIT counter. */
#ifndef IMGCOMPAT_TIME_H
#define IMGCOMPAT_TIME_H

#include <stddef.h>
#include <sys/types.h>

typedef int clockid_t;
typedef long long time_t;
typedef long long clock_t;

struct timespec {
	time_t tv_sec;
	long long tv_nsec;
};

struct tm {
	int tm_sec;
	int tm_min;
	int tm_hour;
	int tm_mday;
	int tm_mon;
	int tm_year;
	int tm_wday;
	int tm_yday;
	int tm_isdst;
};

#define CLOCKS_PER_SEC 100
#define CLOCK_MONOTONIC 1
#define CLOCK_REALTIME 2

int    clock_gettime(clockid_t clk_id, struct timespec *tp);
time_t time(time_t *t);

#endif
