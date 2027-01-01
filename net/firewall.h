#ifndef MYOS_FIREWALL_H
#define MYOS_FIREWALL_H

#include "../include/types.h"

#define FW_DIR_IN  0
#define FW_DIR_OUT 1
#define FW_ACCEPT  1
#define FW_DROP    0
#define FW_MAX_RULES 32U

typedef struct {
    uint8_t  used;
    uint8_t  dir;
    uint8_t  proto;   /* 0 = any, 6 = TCP, 17 = UDP, 1 = ICMP */
    uint8_t  action;  /* FW_ACCEPT / FW_DROP */
    uint32_t src_ip;  /* 0 = any */
    uint32_t src_mask;
    uint16_t dst_port;/* 0 = any */
} fw_rule_t;

void fw_init(void);
void fw_set_default(uint8_t dir, uint8_t action);
int  fw_add_rule(uint8_t dir, uint8_t proto, uint32_t src_ip, uint32_t src_mask,
                 uint16_t dst_port, uint8_t action);
int  fw_check(uint8_t dir, uint8_t proto, uint32_t src_ip, uint16_t dst_port);
void fw_get_stats(uint64_t *rx_dropped, uint64_t *tx_dropped);
int  fw_self_test(void);

#endif
