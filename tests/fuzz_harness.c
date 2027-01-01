#include "../include/types.h"
#include "../include/blkdev.h"
#include "../lib/string.h"
#include "../lib/ring_buffer.h"
#include "../lib/hashtable.h"
#include "../lib/avl.h"
#include "../lib/sha256.h"
#include "../fs/ext2.h"
#include "../fs/fat16.h"
#include "../net/arp.h"
#include "../net/icmp.h"

extern void fuzz_report(const char *tag, uint32_t iters);
extern void fuzz_fail(const char *file, int line, const char *msg);

#define FUZZ_ASSERT(cond) do { \
    if (!(cond)) { \
        fuzz_fail(__FILE__, __LINE__, #cond); \
    } \
} while (0)

/* Deterministic xorshift64* PRNG for reproducible fuzzing. */
static uint64_t rng_state = 0x9E3779B97F4A7C15ULL;
static uint64_t xorshift64(void) {
    uint64_t x = rng_state;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    rng_state = x;
    return x * 0x2545F4914F6CDD1DULL;
}

/* ---- 1. Syscall pointer-validation fuzzing ---- */
#define USER_ADDR_MIN 0x40000000ULL
#define USER_ADDR_MAX 0xFFFF800000000000ULL

static int fuzz_is_user_range(uint64_t addr, uint64_t len) {
    if (len == 0) return 1;
    if (addr < USER_ADDR_MIN || addr >= USER_ADDR_MAX) return 0;
    uint64_t end = addr + len;
    return (end > addr && end <= USER_ADDR_MAX);
}

static void fuzz_syscalls(void) {
    for (uint32_t i = 0; i < 50000; i++) {
        uint64_t addr = xorshift64();
        uint64_t len  = xorshift64();
        if ((i % 5) == 0) addr = USER_ADDR_MAX - (xorshift64() & 0xFFFFULL);
        if ((i % 7) == 0) addr = USER_ADDR_MIN - (xorshift64() & 0xFFULL);

        int ok = fuzz_is_user_range(addr, len);
        if (len > 0 && addr < USER_ADDR_MIN) FUZZ_ASSERT(ok == 0);
        if (len > 0 && addr >= USER_ADDR_MAX) FUZZ_ASSERT(ok == 0);
        if (ok && len > 0) {
            FUZZ_ASSERT(addr + len > addr);
            FUZZ_ASSERT(addr + len <= USER_ADDR_MAX);
        }
    }
    fuzz_report("syscall_ptr", 50000);
}

/* ---- 2. Filesystem probe fuzzing (ext2 + fat16/fat32) ---- */
static uint8_t fuzz_disk[4096];

static int mock_disk_read(block_device_t *dev, uint64_t lba, uint32_t count, void *buf) {
    (void)dev;
    if (lba * 512ULL + (uint64_t)count * 512ULL > sizeof(fuzz_disk)) return -1;
    memcpy(buf, fuzz_disk + lba * 512ULL, (size_t)count * 512ULL);
    return 0;
}

static void fuzz_filesystems(void) {
    block_device_t dev;
    memset(&dev, 0, sizeof(dev));
    strcpy(dev.name, "fuzz0");
    dev.total_sectors = sizeof(fuzz_disk) / 512;
    dev.sector_size = 512;
    dev.present = true;
    dev.read = mock_disk_read;

    for (uint32_t i = 0; i < 20000; i++) {
        for (size_t b = 0; b < sizeof(fuzz_disk); b += 8) {
            uint64_t r = xorshift64();
            memcpy(fuzz_disk + b, &r, 8);
        }
        if ((i % 4) == 0) {
            /* Force valid ext2 magic with fuzzed geometry */
            fuzz_disk[1024 + 56] = 0x53;
            fuzz_disk[1024 + 57] = 0xEF;
        }
        (void)ext2_probe(&dev);
        (void)fat_probe(&dev);
    }
    fuzz_report("fs_probe", 20000);
}

/* ---- 3. Network / kernel data-structure & crypto fuzzing ---- */
typedef struct fuzz_kv {
    int        active;
    uint64_t   key;
    avl_node_t avl;
    ht_node_t  ht;
} fuzz_kv_t;

static void fuzz_structures_and_crypto(void) {
    enum { N = 128 };
    fuzz_kv_t pool[N];
    memset(pool, 0, sizeof(pool));

    avl_tree_t tree;
    avl_init(&tree);

    ht_node_t *buckets[32];
    hashtable_t ht;
    ht_init(&ht, buckets, 32);

    uint32_t expected_count = 0;
    for (uint32_t i = 0; i < 30000; i++) {
        uint32_t idx = (uint32_t)(xorshift64() % N);
        if (!pool[idx].active) {
            uint64_t k = idx;
            FUZZ_ASSERT(avl_insert(&tree, &pool[idx].avl, k) == 0);
            FUZZ_ASSERT(ht_insert(&ht, &pool[idx].ht, k) == 0);
            pool[idx].active = 1;
            pool[idx].key = k;
            expected_count++;
        } else {
            avl_node_t *ar = NULL;
            ht_node_t *hr = NULL;
            FUZZ_ASSERT(avl_remove(&tree, pool[idx].key, &ar) == 0 && ar == &pool[idx].avl);
            FUZZ_ASSERT(ht_remove(&ht, pool[idx].key, &hr) == 0 && hr == &pool[idx].ht);
            pool[idx].active = 0;
            expected_count--;
        }
        FUZZ_ASSERT(avl_count(&tree) == expected_count);
        FUZZ_ASSERT(ht_count(&ht) == expected_count);
    }

    uint8_t msg[256];
    uint8_t digest[SHA256_DIGEST_SIZE];
    for (uint32_t i = 0; i < 10000; i++) {
        size_t len = (size_t)(xorshift64() % sizeof(msg));
        for (size_t j = 0; j < len; j++) msg[j] = (uint8_t)xorshift64();
        sha256(msg, len, digest);
    }
    fuzz_report("structures_crypto", 40000);
}

static void fuzz_network(void) {
    arp_init();
    icmp_init();

    uint8_t pkt[256];
    for (uint32_t i = 0; i < 20000; i++) {
        uint16_t len = (uint16_t)(xorshift64() % (sizeof(pkt) + 1));
        for (uint16_t j = 0; j < len; j++) {
            pkt[j] = (uint8_t)xorshift64();
        }
        /* Periodically seed valid ARP/ICMP headers to reach deep reply paths. */
        if ((i & 3U) == 0 && len >= 28) {
            pkt[0] = 0x00; pkt[1] = 0x01; /* ARP_HW_ETH */
            pkt[2] = 0x08; pkt[3] = 0x00; /* ARP_PROTO_IP */
            pkt[4] = 6;    pkt[5] = 4;
            pkt[6] = 0x00; pkt[7] = 0x01; /* ARP_REQUEST */
            pkt[24] = 0xC0; pkt[25] = 0xA8; pkt[26] = 0x00; pkt[27] = 0x01; /* my_ip */
        } else if ((i & 3U) == 1 && len >= 8) {
            pkt[0] = 8; /* ICMP_ECHO_REQUEST */
            pkt[1] = 0;
        }
        arp_handle_packet(pkt, len);
        icmp_handle_packet(pkt, len, (uint32_t)xorshift64());
    }
    fuzz_report("network", 20000);
}

void run_all_fuzzers(void) {
    fuzz_syscalls();
    fuzz_filesystems();
    fuzz_structures_and_crypto();
    fuzz_network();
}
