#ifndef NET_HTTPD_H
#define NET_HTTPD_H
#include "../include/types.h"

#define HTTPD_DEFAULT_PORT  8080
#define HTTPD_LOG_CAP       16
#define HTTPD_LOG_LINE_MAX  96

typedef struct {
    uint8_t  running;
    uint16_t port;
    char     docroot[64];
    uint64_t requests;
    uint64_t bytes_served;
    uint64_t errors_404;
    uint64_t start_sec;
    uint32_t active_conns;
    char     last_log[HTTPD_LOG_CAP][HTTPD_LOG_LINE_MAX];
    uint32_t log_head;
    uint32_t log_count;
} httpd_status_t;

void httpd_init(void);
int  httpd_start(uint16_t port);
int  httpd_stop(void);
int  httpd_set_port(uint16_t port);
int  httpd_set_docroot(const char *docroot);
bool httpd_is_running(void);
uint16_t httpd_get_port(void);
void httpd_get_status(httpd_status_t *out);
void httpd_poll(void);     /* non-blocking accept/serve step */
void httpd_seed_www(void); /* creates /var/www/index.html if missing */
/* In-memory loopback handler: serves /api/status or docroot file directly
 * without going out over e1000. Returns HTTP status (200/404) or -1 if stopped. */
int  httpd_serve_local(const char *path, char *out, int cap, int *out_len);
#endif
