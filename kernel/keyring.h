#ifndef MYOS_KEYRING_H
#define MYOS_KEYRING_H

#include "../include/types.h"

#define KEYRING_MAX_ENTRIES 32U
#define KEYRING_NAME_MAX    32U
#define KEYRING_SECRET_MAX  128U

void keyring_init(void);
int keyring_set(uint32_t uid, const char *name, const void *secret, size_t len);
int keyring_get(uint32_t uid, const char *name, void *out, size_t max_len);
int keyring_delete(uint32_t uid, const char *name);

#endif
