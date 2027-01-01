#include "firewall.h"
#include "../include/spinlock.h"
#include "../lib/string.h"

static spinlock_t fw_lock = SPINLOCK_INIT;
static fw_rule_t fw_rules[FW_MAX_RULES];
static uint8_t fw_def_in = FW_ACCEPT;
static uint8_t fw_def_out = FW_ACCEPT;
static uint64_t fw_rx_dropped = 0;
static uint64_t fw_tx_dropped = 0;

void fw_init(void) {
    uint64_t flags = spin_lock_irqsave(&fw_lock);
    memset(fw_rules, 0, sizeof(fw_rules));
    fw_def_in = FW_ACCEPT;
    fw_def_out = FW_ACCEPT;
    fw_rx_dropped = 0;
    fw_tx_dropped = 0;
    spin_unlock_irqrestore(&fw_lock, flags);
}

void fw_set_default(uint8_t dir, uint8_t action) {
    uint64_t flags = spin_lock_irqsave(&fw_lock);
    if (dir == FW_DIR_IN) fw_def_in = action;
    else fw_def_out = action;
    spin_unlock_irqrestore(&fw_lock, flags);
}

int fw_add_rule(uint8_t dir, uint8_t proto, uint32_t src_ip, uint32_t src_mask,
                uint16_t dst_port, uint8_t action) {
    uint64_t flags = spin_lock_irqsave(&fw_lock);
    for (int i = 0; i < (int)FW_MAX_RULES; i++) {
        if (!fw_rules[i].used) {
            fw_rules[i].used = 1;
            fw_rules[i].dir = dir;
            fw_rules[i].proto = proto;
            fw_rules[i].src_ip = src_ip;
            fw_rules[i].src_mask = src_mask;
            fw_rules[i].dst_port = dst_port;
            fw_rules[i].action = action;
            spin_unlock_irqrestore(&fw_lock, flags);
            return i;
        }
    }
    spin_unlock_irqrestore(&fw_lock, flags);
    return -1;
}

int fw_check(uint8_t dir, uint8_t proto, uint32_t src_ip, uint16_t dst_port) {
    uint64_t flags = spin_lock_irqsave(&fw_lock);
    for (uint32_t i = 0; i < FW_MAX_RULES; i++) {
        const fw_rule_t *r = &fw_rules[i];
        if (!r->used || r->dir != dir) continue;
        if (r->proto != 0 && r->proto != proto) continue;
        if (r->src_mask != 0 && ((src_ip & r->src_mask) != (r->src_ip & r->src_mask))) continue;
        if (r->dst_port != 0 && r->dst_port != dst_port) continue;
        int act = r->action;
        if (act == FW_DROP) {
            if (dir == FW_DIR_IN) fw_rx_dropped++;
            else fw_tx_dropped++;
        }
        spin_unlock_irqrestore(&fw_lock, flags);
        return act;
    }
    int def = (dir == FW_DIR_IN) ? fw_def_in : fw_def_out;
    if (def == FW_DROP) {
        if (dir == FW_DIR_IN) fw_rx_dropped++;
        else fw_tx_dropped++;
    }
    spin_unlock_irqrestore(&fw_lock, flags);
    return def;
}

void fw_get_stats(uint64_t *rx_dropped, uint64_t *tx_dropped) {
    uint64_t flags = spin_lock_irqsave(&fw_lock);
    if (rx_dropped) *rx_dropped = fw_rx_dropped;
    if (tx_dropped) *tx_dropped = fw_tx_dropped;
    spin_unlock_irqrestore(&fw_lock, flags);
}

int fw_self_test(void) {
    fw_init();
    if (fw_check(FW_DIR_IN, 17, 0x0A000202u, 68) != FW_ACCEPT) return -1;
    if (fw_check(FW_DIR_OUT, 17, 0, 53) != FW_ACCEPT) return -1;
    int idx = fw_add_rule(FW_DIR_IN, 6, 0, 0, 23, FW_DROP);
    if (idx < 0) return -1;
    if (fw_check(FW_DIR_IN, 6, 0x0A000299u, 23) != FW_DROP) return -1;
    if (fw_check(FW_DIR_IN, 6, 0x0A000299u, 8080) != FW_ACCEPT) return -1;
    uint64_t rx = 0, tx = 0;
    fw_get_stats(&rx, &tx);
    fw_init(); /* reset to permissive default */
    return (rx == 1 && tx == 0) ? 0 : -1;
}
