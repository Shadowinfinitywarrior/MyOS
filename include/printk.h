#ifndef PRINTK_H
#define PRINTK_H

#include "types.h"

/* Log severity levels (syslog-compatible) */
#define LOG_EMERG   0   /* System is unusable */
#define LOG_ALERT   1   /* Action must be taken immediately */
#define LOG_CRIT    2   /* Critical conditions */
#define LOG_ERR     3   /* Error conditions */
#define LOG_WARNING 4   /* Warning conditions */
#define LOG_NOTICE  5   /* Normal but significant condition */
#define LOG_INFO    6   /* Informational */
#define LOG_DEBUG   7   /* Debug-level messages */

void printk_init(void);
int printk(const char *fmt, ...);
int printk_level(int level, const char *fmt, ...);

/* Convenience macros */
#define printk_emerg(fmt, ...)    printk_level(LOG_EMERG, fmt, ##__VA_ARGS__)
#define printk_alert(fmt, ...)    printk_level(LOG_ALERT, fmt, ##__VA_ARGS__)
#define printk_crit(fmt, ...)     printk_level(LOG_CRIT, fmt, ##__VA_ARGS__)
#define printk_err(fmt, ...)      printk_level(LOG_ERR, fmt, ##__VA_ARGS__)
#define printk_warn(fmt, ...)     printk_level(LOG_WARNING, fmt, ##__VA_ARGS__)
#define printk_notice(fmt, ...)   printk_level(LOG_NOTICE, fmt, ##__VA_ARGS__)
#define printk_info(fmt, ...)     printk_level(LOG_INFO, fmt, ##__VA_ARGS__)
#define printk_debug(fmt, ...)    printk_level(LOG_DEBUG, fmt, ##__VA_ARGS__)

/* Log buffer access */
int printk_read(char *buf, size_t size, size_t *offset);
size_t printk_size(void);

/* Console loglevel control */
void printk_set_loglevel(int level);
int printk_get_loglevel(void);

/* Crash dump support */
void printk_dump_serial(void);

#endif