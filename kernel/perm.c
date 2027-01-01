#include "perm.h"
#include "audit.h"
#include "../include/errno.h"
#include "../include/spinlock.h"
#include "../lib/string.h"

#define PERM_MAX_RULES 64U
#define PERM_APP_MAX   32U

typedef struct {
    uint8_t  in_use;
    uint32_t uid;
    uint32_t resource;
    int      decision;
    char     app[PERM_APP_MAX];
} perm_rule_t;

static spinlock_t perm_lock = SPINLOCK_INIT;
static perm_rule_t perm_rules[PERM_MAX_RULES];
static perm_prompt_cb_t g_prompt_ui = NULL;

void perm_init(void) {
    uint64_t flags = spin_lock_irqsave(&perm_lock);
    memset(perm_rules, 0, sizeof(perm_rules));
    g_prompt_ui = NULL;
    spin_unlock_irqrestore(&perm_lock, flags);
}

void perm_register_prompt_ui(perm_prompt_cb_t cb) {
    uint64_t flags = spin_lock_irqsave(&perm_lock);
    g_prompt_ui = cb;
    spin_unlock_irqrestore(&perm_lock, flags);
}

int perm_set_policy(uint32_t uid, const char *app, uint32_t resource, int decision) {
    if (!app || !app[0] || resource < PERM_CAMERA || resource > PERM_LOCATION) {
        return -EINVAL;
    }
    if (decision != PERM_DENY && decision != PERM_ALLOW && decision != PERM_PROMPT) {
        return -EINVAL;
    }

    uint64_t flags = spin_lock_irqsave(&perm_lock);
    int slot = -1;
    int free_slot = -1;
    for (int i = 0; i < (int)PERM_MAX_RULES; i++) {
        if (perm_rules[i].in_use) {
            if (perm_rules[i].uid == uid &&
                perm_rules[i].resource == resource &&
                strcmp(perm_rules[i].app, app) == 0) {
                slot = i;
                break;
            }
        } else if (free_slot < 0) {
            free_slot = i;
        }
    }
    if (slot < 0) slot = free_slot;
    if (slot < 0) {
        spin_unlock_irqrestore(&perm_lock, flags);
        return -ENOSPC;
    }

    perm_rules[slot].in_use = 1;
    perm_rules[slot].uid = uid;
    perm_rules[slot].resource = resource;
    perm_rules[slot].decision = decision;
    strncpy(perm_rules[slot].app, app, PERM_APP_MAX - 1);
    perm_rules[slot].app[PERM_APP_MAX - 1] = '\0';
    spin_unlock_irqrestore(&perm_lock, flags);
    return 0;
}

int perm_request(uint32_t uid, const char *app, uint32_t resource) {
    if (!app || !app[0] || resource < PERM_CAMERA || resource > PERM_LOCATION) {
        return -EINVAL;
    }

    uint64_t flags = spin_lock_irqsave(&perm_lock);
    int found = PERM_PROMPT;
    for (int i = 0; i < (int)PERM_MAX_RULES; i++) {
        if (perm_rules[i].in_use &&
            perm_rules[i].uid == uid &&
            perm_rules[i].resource == resource &&
            strcmp(perm_rules[i].app, app) == 0) {
            found = perm_rules[i].decision;
            break;
        }
    }
    perm_prompt_cb_t ui = g_prompt_ui;
    spin_unlock_irqrestore(&perm_lock, flags);

    if (found == PERM_ALLOW) return PERM_ALLOW;
    if (found == PERM_DENY) {
        audit_log(uid, 0, AUDIT_PERM_DENY, -EACCES, app);
        return PERM_DENY;
    }

    /* No cached Allow/Deny: invoke interactive UI prompt if registered. */
    int decision = (uid == 0) ? PERM_ALLOW : PERM_DENY;
    if (ui) {
        decision = (ui(uid, app, resource) == PERM_ALLOW) ? PERM_ALLOW : PERM_DENY;
    }
    perm_set_policy(uid, app, resource, decision);
    if (decision == PERM_DENY) {
        audit_log(uid, 0, AUDIT_PERM_DENY, -EACCES, app);
    }
    return decision;
}
