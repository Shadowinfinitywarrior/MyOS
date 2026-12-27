#include "crypto.h"
#include "string.h"
#include "../include/spinlock.h"

static inline uint32_t rotl32(uint32_t v, int n) {
    return (v << n) | (v >> (32 - n));
}

static inline uint32_t load32_le(const uint8_t *p) {
    return ((uint32_t)p[0]) |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static inline void store32_le(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
    p[2] = (uint8_t)((v >> 16) & 0xFFU);
    p[3] = (uint8_t)((v >> 24) & 0xFFU);
}

int crypto_consttime_eq(const void *a, const void *b, size_t len) {
    const volatile uint8_t *pa = (const volatile uint8_t *)a;
    const volatile uint8_t *pb = (const volatile uint8_t *)b;
    uint8_t diff = 0;
    for (size_t i = 0; i < len; i++) {
        diff |= (uint8_t)(pa[i] ^ pb[i]);
    }
    return diff == 0;
}

void hmac_sha256(const uint8_t *key, size_t key_len,
                 const uint8_t *data, size_t data_len,
                 uint8_t out[SHA256_DIGEST_SIZE]) {
    uint8_t k_pad[64];
    uint8_t k_hash[SHA256_DIGEST_SIZE];
    memset(k_pad, 0, sizeof(k_pad));

    if (key_len > 64) {
        sha256(key, key_len, k_hash);
        memcpy(k_pad, k_hash, SHA256_DIGEST_SIZE);
    } else if (key && key_len > 0) {
        memcpy(k_pad, key, key_len);
    }

    uint8_t i_pad[64];
    uint8_t o_pad[64];
    for (size_t i = 0; i < 64; i++) {
        i_pad[i] = (uint8_t)(k_pad[i] ^ 0x36U);
        o_pad[i] = (uint8_t)(k_pad[i] ^ 0x5CU);
    }

    sha256_ctx_t ctx;
    uint8_t inner[SHA256_DIGEST_SIZE];
    sha256_init(&ctx);
    sha256_update(&ctx, i_pad, 64);
    if (data && data_len > 0) sha256_update(&ctx, data, data_len);
    sha256_final(&ctx, inner);

    sha256_init(&ctx);
    sha256_update(&ctx, o_pad, 64);
    sha256_update(&ctx, inner, SHA256_DIGEST_SIZE);
    sha256_final(&ctx, out);

    memset(k_pad, 0, sizeof(k_pad));
    memset(i_pad, 0, sizeof(i_pad));
    memset(o_pad, 0, sizeof(o_pad));
    memset(inner, 0, sizeof(inner));
    memset(k_hash, 0, sizeof(k_hash));
}

void pbkdf2_hmac_sha256(const uint8_t *pass, size_t pass_len,
                        const uint8_t *salt, size_t salt_len,
                        uint32_t iterations,
                        uint8_t *dk, size_t dk_len) {
    if (!dk || dk_len == 0 || iterations == 0) return;

    uint32_t block_idx = 1;
    size_t offset = 0;
    uint8_t u[SHA256_DIGEST_SIZE];
    uint8_t t[SHA256_DIGEST_SIZE];
    uint8_t be_idx[4];

    while (offset < dk_len) {
        be_idx[0] = (uint8_t)((block_idx >> 24) & 0xFFU);
        be_idx[1] = (uint8_t)((block_idx >> 16) & 0xFFU);
        be_idx[2] = (uint8_t)((block_idx >> 8) & 0xFFU);
        be_idx[3] = (uint8_t)(block_idx & 0xFFU);

        /* U_1 = PRF(Password, Salt || INT_32_BE(i)) */
        uint8_t msg[128 + 4];
        size_t s_use = (salt_len <= 128) ? salt_len : 128;
        if (salt && s_use > 0) memcpy(msg, salt, s_use);
        memcpy(msg + s_use, be_idx, 4);
        hmac_sha256(pass, pass_len, msg, s_use + 4, u);
        memcpy(t, u, SHA256_DIGEST_SIZE);

        for (uint32_t it = 1; it < iterations; it++) {
            hmac_sha256(pass, pass_len, u, SHA256_DIGEST_SIZE, u);
            for (size_t k = 0; k < SHA256_DIGEST_SIZE; k++) {
                t[k] ^= u[k];
            }
        }

        size_t copy_len = dk_len - offset;
        if (copy_len > SHA256_DIGEST_SIZE) copy_len = SHA256_DIGEST_SIZE;
        memcpy(dk + offset, t, copy_len);
        offset += copy_len;
        block_idx++;
    }
    memset(u, 0, sizeof(u));
    memset(t, 0, sizeof(t));
}

#define QR(a, b, c, d) do { \
    x[a] += x[b]; x[d] = rotl32(x[d] ^ x[a], 16); \
    x[c] += x[d]; x[b] = rotl32(x[b] ^ x[c], 12); \
    x[a] += x[b]; x[d] = rotl32(x[d] ^ x[a], 8);  \
    x[c] += x[d]; x[b] = rotl32(x[b] ^ x[c], 7);  \
} while (0)

void chacha20_block(const uint8_t key[CHACHA20_KEY_SIZE],
                    uint32_t counter,
                    const uint8_t nonce[CHACHA20_NONCE_SIZE],
                    uint8_t out[CHACHA20_BLOCK_SIZE]) {
    static const uint32_t constants[4] = {
        0x61707865U, 0x3320646EU, 0x79622D32U, 0x6B206574U
    };
    uint32_t state[16];
    uint32_t x[16];

    state[0] = constants[0];
    state[1] = constants[1];
    state[2] = constants[2];
    state[3] = constants[3];
    for (int i = 0; i < 8; i++) state[4 + i] = load32_le(key + i * 4);
    state[12] = counter;
    for (int i = 0; i < 3; i++) state[13 + i] = load32_le(nonce + i * 4);

    for (int i = 0; i < 16; i++) x[i] = state[i];

    for (int r = 0; r < 10; r++) {
        QR(0, 4,  8, 12);
        QR(1, 5,  9, 13);
        QR(2, 6, 10, 14);
        QR(3, 7, 11, 15);
        QR(0, 5, 10, 15);
        QR(1, 6, 11, 12);
        QR(2, 7,  8, 13);
        QR(3, 4,  9, 14);
    }

    for (int i = 0; i < 16; i++) {
        store32_le(out + i * 4, x[i] + state[i]);
    }
}

void chacha20_xor(const uint8_t key[CHACHA20_KEY_SIZE],
                  uint32_t counter,
                  const uint8_t nonce[CHACHA20_NONCE_SIZE],
                  const uint8_t *in, uint8_t *out, size_t len) {
    uint8_t block[CHACHA20_BLOCK_SIZE];
    size_t off = 0;
    while (off < len) {
        chacha20_block(key, counter++, nonce, block);
        size_t chunk = len - off;
        if (chunk > CHACHA20_BLOCK_SIZE) chunk = CHACHA20_BLOCK_SIZE;
        for (size_t i = 0; i < chunk; i++) {
            out[off + i] = (uint8_t)((in ? in[off + i] : 0) ^ block[i]);
        }
        off += chunk;
    }
    memset(block, 0, sizeof(block));
}

/* ------------------------------------------------------------------ CSPRNG */

static spinlock_t csprng_lock = SPINLOCK_INIT;
static uint8_t csprng_key[CHACHA20_KEY_SIZE];
static uint8_t csprng_nonce[CHACHA20_NONCE_SIZE];
static uint32_t csprng_counter = 0;
static int csprng_seeded = 0;

static inline uint64_t csprng_rdtsc(void) {
    uint32_t lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return ((uint64_t)hi << 32) | lo;
}

static void csprng_seed_hw_locked(void) {
    uint32_t eax = 0, ebx = 0, ecx = 0, edx = 0;
    __asm__ volatile("cpuid"
                     : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx)
                     : "a"(1), "c"(0));

    uint64_t pool[8];
    for (int i = 0; i < 8; i++) {
        uint64_t v = csprng_rdtsc() ^ (0x9E3779B97F4A7C15ULL * (uint64_t)(i + 1));
        if (ecx & (1U << 30)) {
            uint64_t r = 0;
            uint8_t ok = 0;
            __asm__ volatile("rdrand %0; setc %1" : "=r"(r), "=qm"(ok));
            if (ok) v ^= r;
        }
        pool[i] = v;
    }

    sha256_ctx_t ctx;
    sha256_init(&ctx);
    sha256_update(&ctx, csprng_key, sizeof(csprng_key));
    sha256_update(&ctx, (const uint8_t *)pool, sizeof(pool));
    sha256_final(&ctx, csprng_key);
    memset(csprng_nonce, 0, sizeof(csprng_nonce));
    csprng_counter = 1;
    csprng_seeded = 1;
    memset(pool, 0, sizeof(pool));
}

void csprng_init(void) {
    uint64_t flags = spin_lock_irqsave(&csprng_lock);
    csprng_seed_hw_locked();
    spin_unlock_irqrestore(&csprng_lock, flags);
}

void csprng_add_entropy(const void *data, size_t len) {
    if (!data || len == 0) return;
    uint64_t flags = spin_lock_irqsave(&csprng_lock);
    if (!csprng_seeded) csprng_seed_hw_locked();
    sha256_ctx_t ctx;
    sha256_init(&ctx);
    sha256_update(&ctx, csprng_key, sizeof(csprng_key));
    sha256_update(&ctx, (const uint8_t *)data, len);
    sha256_final(&ctx, csprng_key);
    spin_unlock_irqrestore(&csprng_lock, flags);
}

void csprng_bytes(void *out, size_t len) {
    if (!out || len == 0) return;
    uint64_t flags = spin_lock_irqsave(&csprng_lock);
    if (!csprng_seeded) csprng_seed_hw_locked();

    chacha20_xor(csprng_key, csprng_counter, csprng_nonce, NULL, (uint8_t *)out, len);
    csprng_counter += (uint32_t)((len + CHACHA20_BLOCK_SIZE - 1) / CHACHA20_BLOCK_SIZE);

    /* Fast key-erasure rekey so past outputs cannot be recovered. */
    uint8_t next_key[CHACHA20_KEY_SIZE];
    chacha20_xor(csprng_key, csprng_counter++, csprng_nonce, NULL, next_key, sizeof(next_key));
    memcpy(csprng_key, next_key, sizeof(csprng_key));
    memset(next_key, 0, sizeof(next_key));
    spin_unlock_irqrestore(&csprng_lock, flags);
}
