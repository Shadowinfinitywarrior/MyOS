#include "keyring.h"
#include "audit.h"
#include "../include/errno.h"
#include "../include/spinlock.h"
#include "../lib/crypto.h"
#include "../lib/string.h"

typedef struct {
    uint8_t  in_use;
    uint32_t uid;
    uint32_t len;
    char     name[KEYRING_NAME_MAX];
    uint8_t  nonce[CHACHA20_NONCE_SIZE];
    uint8_t  ciphertext[KEYRING_SECRET_MAX];
    uint8_t  tag[SHA256_DIGEST_SIZE];
} keyring_entry_t;

static spinlock_t keyring_lock = SPINLOCK_INIT;
static uint8_t keyring_master_key[CHACHA20_KEY_SIZE];
static int keyring_ready = 0;
static keyring_entry_t keyring_table[KEYRING_MAX_ENTRIES];

static void keyring_derive_keys(uint32_t uid,
                                const uint8_t nonce[CHACHA20_NONCE_SIZE],
                                uint8_t enc_key[CHACHA20_KEY_SIZE],
                                uint8_t mac_key[SHA256_DIGEST_SIZE]) {
    uint8_t ctx_buf[4 + CHACHA20_NONCE_SIZE + 1];
    ctx_buf[0] = (uint8_t)(uid & 0xFFU);
    ctx_buf[1] = (uint8_t)((uid >> 8) & 0xFFU);
    ctx_buf[2] = (uint8_t)((uid >> 16) & 0xFFU);
    ctx_buf[3] = (uint8_t)((uid >> 24) & 0xFFU);
    memcpy(ctx_buf + 4, nonce, CHACHA20_NONCE_SIZE);

    ctx_buf[4 + CHACHA20_NONCE_SIZE] = 'E';
    hmac_sha256(keyring_master_key, sizeof(keyring_master_key),
                ctx_buf, sizeof(ctx_buf), enc_key);

    ctx_buf[4 + CHACHA20_NONCE_SIZE] = 'M';
    hmac_sha256(keyring_master_key, sizeof(keyring_master_key),
                ctx_buf, sizeof(ctx_buf), mac_key);
    memset(ctx_buf, 0, sizeof(ctx_buf));
}

void keyring_init(void) {
    uint64_t flags = spin_lock_irqsave(&keyring_lock);
    memset(keyring_table, 0, sizeof(keyring_table));
    csprng_bytes(keyring_master_key, sizeof(keyring_master_key));
    keyring_ready = 1;
    spin_unlock_irqrestore(&keyring_lock, flags);
}

int keyring_set(uint32_t uid, const char *name, const void *secret, size_t len) {
    if (!name || !name[0] || !secret || len == 0 || len > KEYRING_SECRET_MAX) {
        return -EINVAL;
    }
    uint64_t flags = spin_lock_irqsave(&keyring_lock);
    if (!keyring_ready) {
        csprng_bytes(keyring_master_key, sizeof(keyring_master_key));
        keyring_ready = 1;
    }

    int slot = -1;
    int free_slot = -1;
    for (int i = 0; i < (int)KEYRING_MAX_ENTRIES; i++) {
        if (keyring_table[i].in_use) {
            if (keyring_table[i].uid == uid && strcmp(keyring_table[i].name, name) == 0) {
                slot = i;
                break;
            }
        } else if (free_slot < 0) {
            free_slot = i;
        }
    }
    if (slot < 0) slot = free_slot;
    if (slot < 0) {
        spin_unlock_irqrestore(&keyring_lock, flags);
        return -ENOSPC;
    }

    keyring_entry_t *e = &keyring_table[slot];
    memset(e, 0, sizeof(*e));
    e->in_use = 1;
    e->uid = uid;
    e->len = (uint32_t)len;
    strncpy(e->name, name, KEYRING_NAME_MAX - 1);
    csprng_bytes(e->nonce, sizeof(e->nonce));

    uint8_t enc_key[CHACHA20_KEY_SIZE];
    uint8_t mac_key[SHA256_DIGEST_SIZE];
    keyring_derive_keys(uid, e->nonce, enc_key, mac_key);
    chacha20_xor(enc_key, 1, e->nonce, (const uint8_t *)secret, e->ciphertext, len);
    hmac_sha256(mac_key, sizeof(mac_key), e->ciphertext, len, e->tag);

    memset(enc_key, 0, sizeof(enc_key));
    memset(mac_key, 0, sizeof(mac_key));
    spin_unlock_irqrestore(&keyring_lock, flags);
    audit_log(uid, 0, AUDIT_KEYRING, 0, name);
    return 0;
}

int keyring_get(uint32_t uid, const char *name, void *out, size_t max_len) {
    if (!name || !out || max_len == 0) return -EINVAL;
    uint64_t flags = spin_lock_irqsave(&keyring_lock);
    for (int i = 0; i < (int)KEYRING_MAX_ENTRIES; i++) {
        keyring_entry_t *e = &keyring_table[i];
        if (!e->in_use || e->uid != uid || strcmp(e->name, name) != 0) continue;
        if (max_len < e->len) {
            spin_unlock_irqrestore(&keyring_lock, flags);
            return -ERANGE;
        }
        uint8_t enc_key[CHACHA20_KEY_SIZE];
        uint8_t mac_key[SHA256_DIGEST_SIZE];
        uint8_t tag[SHA256_DIGEST_SIZE];
        keyring_derive_keys(uid, e->nonce, enc_key, mac_key);
        hmac_sha256(mac_key, sizeof(mac_key), e->ciphertext, e->len, tag);
        if (!crypto_consttime_eq(tag, e->tag, sizeof(tag))) {
            memset(enc_key, 0, sizeof(enc_key));
            memset(mac_key, 0, sizeof(mac_key));
            memset(tag, 0, sizeof(tag));
            spin_unlock_irqrestore(&keyring_lock, flags);
            audit_log(uid, 0, AUDIT_KEYRING, -EACCES, "tamper");
            return -EACCES;
        }
        chacha20_xor(enc_key, 1, e->nonce, e->ciphertext, (uint8_t *)out, e->len);
        int ret = (int)e->len;
        memset(enc_key, 0, sizeof(enc_key));
        memset(mac_key, 0, sizeof(mac_key));
        memset(tag, 0, sizeof(tag));
        spin_unlock_irqrestore(&keyring_lock, flags);
        return ret;
    }
    spin_unlock_irqrestore(&keyring_lock, flags);
    return -ENOENT;
}

int keyring_delete(uint32_t uid, const char *name) {
    if (!name) return -EINVAL;
    uint64_t flags = spin_lock_irqsave(&keyring_lock);
    for (int i = 0; i < (int)KEYRING_MAX_ENTRIES; i++) {
        keyring_entry_t *e = &keyring_table[i];
        if (e->in_use && e->uid == uid && strcmp(e->name, name) == 0) {
            memset(e, 0, sizeof(*e));
            spin_unlock_irqrestore(&keyring_lock, flags);
            audit_log(uid, 0, AUDIT_KEYRING, 0, "delete");
            return 0;
        }
    }
    spin_unlock_irqrestore(&keyring_lock, flags);
    return -ENOENT;
}
