#include "firewall.h"
#include "../include/spinlock.h"
#include "../lib/string.h"

static spinlock_t fw_lock = SPINLOCK_INIT;
static fw_rule_t fw_rules[FW_MAX_RULES];
static uint8_t fw_def_in = FW_ACCEPT;
static uint8_t fw_def_out = FW_ACCEPT;

void fw_init(void) {
    uint64_t flags = spin_lock_irqsave(&fw_lock);
    memset(fw_rules, 0, sizeof(fw_rules));
    fw_def_in = FW_ACCEPT;
    fw_def_out = FW_ACCEPT;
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
        spin_unlock_irqrestore(&fw_lock, flags);
        return act;
    }
    int def = (dir == FW_DIR_IN) ? fw_def_in : fw_def_out;
    spin_unlock_irqrestore(&fw_lock, flags);
    return def;
}
