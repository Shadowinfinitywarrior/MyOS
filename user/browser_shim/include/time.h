#ifndef _SHIM_TIME_H
#define _SHIM_TIME_H
typedef long time_t;
typedef long suseconds_t;
typedef long clockid_t;
#define CLOCK_REALTIME  0
#define CLOCK_MONOTONIC 1
struct timeval { time_t tv_sec; suseconds_t tv_usec; };
struct timespec { time_t tv_sec; long tv_nsec; };
struct tm {
    int tm_sec, tm_min, tm_hour, tm_mday, tm_mon, tm_year, tm_wday, tm_yday, tm_isdst;
    long tm_gmtoff;
    const char *tm_zone;
};
time_t time(time_t *t);
int clock_gettime(clockid_t clk_id, struct timespec *tp);
struct tm *gmtime_r(const time_t *t, struct tm *res);
struct tm *localtime_r(const time_t *t, struct tm *res);
time_t mktime(struct tm *tm);
#endif
