#ifndef KERNEL_SERVER_H
#define KERNEL_SERVER_H
#include "../include/types.h"

#define SERVER_MAX_SERVICES   12
#define SERVER_SVC_STOPPED    0
#define SERVER_SVC_RUNNING    1
#define SERVER_SVC_ERROR      2

typedef struct {
    char     name[24];
    char     desc[48];
    uint8_t  state;       /* SERVER_SVC_STOPPED/RUNNING/ERROR */
    uint8_t  enabled;
    uint16_t port;        /* 0 if not listening */
    uint32_t pid;         /* 0 if kernel/built-in */
    uint64_t start_sec;
    uint32_t restarts;
} server_service_info_t;

typedef struct {
    uint8_t  server_mode;
    uint8_t  httpd_enabled;
    uint16_t httpd_port;
    char     docroot[64];
    uint8_t  auto_dhcp_retry;
    uint8_t  fw_default_in; /* 1=accept, 0=drop */
} server_config_t;

typedef struct {
    uint8_t  proto;       /* 6=TCP, 17=UDP */
    uint16_t port;
    uint32_t bind_ip;     /* 0 = 0.0.0.0 */
    char     state[16];   /* "LISTEN", "ESTABLISHED" */
    char     service[24];
} server_listener_t;

void server_init(void);
bool server_is_mode(void);
void server_set_mode(bool on);
int  server_service_count(void);
int  server_service_get(int idx, server_service_info_t *out);
int  server_service_find(const char *name);
int  server_service_start(const char *name);
int  server_service_stop(const char *name);
int  server_service_restart(const char *name);
int  server_service_set_state(const char *name, uint8_t state, uint32_t pid, uint16_t port);
void server_get_config(server_config_t *out);
int  server_set_config(const server_config_t *cfg);
int  server_list_listeners(server_listener_t *out, int max);
void server_save_settings(void);
void server_load_settings(void);
void server_poll(void);   /* called periodically from desktop_tick() */
#endif
