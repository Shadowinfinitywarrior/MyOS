#ifndef MYOS_PERM_H
#define MYOS_PERM_H

#include "../include/types.h"

enum {
    PERM_CAMERA     = 1,
    PERM_MICROPHONE = 2,
    PERM_FILES      = 3,
    PERM_LOCATION   = 4,
};

enum {
    PERM_DENY   = 0,
    PERM_ALLOW  = 1,
    PERM_PROMPT = 2,
};

typedef int (*perm_prompt_cb_t)(uint32_t uid, const char *app, uint32_t resource);

void perm_init(void);
void perm_register_prompt_ui(perm_prompt_cb_t cb);
int perm_set_policy(uint32_t uid, const char *app, uint32_t resource, int decision);
int perm_request(uint32_t uid, const char *app, uint32_t resource);

#endif
