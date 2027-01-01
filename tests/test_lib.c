#include "../include/types.h"
#include "../include/assert.h"
#include "../include/errno.h"
#include "../include/atomic.h"
#include "../include/refcount.h"
#include "../lib/string.h"
#include "../lib/list.h"
#include "../lib/ring_buffer.h"
#include "../lib/bitmap.h"
#include "../lib/id_alloc.h"
#include "../lib/hashtable.h"
#include "../lib/avl.h"
#include "../lib/sha256.h"
#include "../lib/crypto.h"
#include "../kernel/pmm.h"
#include "../kernel/heap.h"
#include "../include/lockdep.h"
#include "../include/spinlock.h"
#include "../include/rcu.h"
#include "../kernel/workqueue.h"
#include "../kernel/audit.h"
#include "../kernel/keyring.h"
#include "../kernel/perm.h"
#include "../kernel/zram.h"
#include "../kernel/avscan.h"
#include "../kernel/cron.h"
#include "../fs/dmcrypt.h"
#include "../fs/fsnotify.h"
#include "../net/firewall.h"
#include "../net/route.h"
#include "../net/ipv6.h"
#include "../net/ntp.h"
#include "../net/mdns.h"
#include "../net/proxy.h"
#include "../drivers/nvme.h"
#include "../drivers/ahci.h"
#include "../drivers/usb_msc.h"
#include "../drivers/sdmmc.h"
#include "../drivers/optical.h"
#include "../drivers/touch.h"
#include "../drivers/gamepad.h"
#include "../drivers/edid.h"
#include "../drivers/gpu_vendor.h"
#include "../drivers/gpu_sched.h"
#include "../drivers/backlight.h"
#include "../drivers/wifi.h"
#include "../drivers/bluetooth.h"
#include "../drivers/hda.h"
#include "../drivers/usb_audio.h"
#include "../drivers/uvc.h"
#include "../drivers/printer.h"
#include "../drivers/acpi_pm.h"
#include "../drivers/thermal.h"
#include "../drivers/biometric_sc.h"
#include "../fs/fat32.h"
#include "../fs/extra_fs.h"
#include "../fs/lvm.h"
#include "../fs/snapshot.h"
#include "../fs/quota.h"
#include "../net/wpa.h"
#include "../net/vpn.h"
#include "../net/smb.h"
#include "../gui/gfx_ext.h"
#include "../gui/toolkit_ext.h"
#include "../gui/shell_ext.h"
#include "../gui/sysapps_ext.h"
#include "../kernel/media_srv.h"
#include "../kernel/devplatform.h"
#include "../kernel/install_maint.h"
#include "../kernel/adv_platform.h"
#include "../kernel/boot_recovery.h"

extern void test_report_failure(const char *file, int line, const char *expr);

static int tests_run = 0;
static int tests_failed = 0;

#define TEST_ASSERT(cond) do { \
    tests_run++; \
    if (!(cond)) { \
        test_report_failure(__FILE__, __LINE__, #cond); \
        tests_failed++; \
    } \
} while (0)

static void test_string_and_memory(void) {
    TEST_ASSERT(strlen("") == 0);
    TEST_ASSERT(strlen("myos") == 4);
    TEST_ASSERT(strcmp("abc", "abc") == 0);
    TEST_ASSERT(strcmp("abc", "abd") < 0);
    TEST_ASSERT(strncmp("abcdef", "abcxyz", 3) == 0);
    TEST_ASSERT(strncmp("abcdef", "abcxyz", 4) < 0);

    char buf[32];
    strcpy(buf, "hello");
    strcat(buf, " world");
    TEST_ASSERT(strcmp(buf, "hello world") == 0);
    TEST_ASSERT(strchr(buf, 'w') == buf + 6);
    TEST_ASSERT(strrchr(buf, 'o') == buf + 7);
    TEST_ASSERT(strstr(buf, "wor") == buf + 6);
    TEST_ASSERT(strstr(buf, "nope") == NULL);

    strncpy(buf, "xy", 5);
    TEST_ASSERT(buf[0] == 'x' && buf[1] == 'y' && buf[2] == '\0' && buf[4] == '\0');

    TEST_ASSERT(atoi("-42") == -42);
    TEST_ASSERT(atol("1234567") == 1234567L);
    TEST_ASSERT(strncasecmp("MyOS", "myos", 4) == 0);

    char mem[16] = "0123456789";
    memmove(mem + 2, mem, 5);
    TEST_ASSERT(memcmp(mem, "0101234789", 10) == 0);
    memmove(mem, mem + 2, 5);
    TEST_ASSERT(memcmp(mem, "0123434789", 10) == 0);
    memset(mem, 'A', 4);
    TEST_ASSERT(memcmp(mem, "AAAA434789", 10) == 0);

    char fmt[32];
    snprintf(fmt, sizeof(fmt), "%s-%d-%x", "os", 64, 0xAB);
    TEST_ASSERT(strcmp(fmt, "os-64-ab") == 0);
}

typedef struct item {
    int val;
    list_node_t node;
} item_t;

static void test_list_and_ring_buffer(void) {
    LIST_HEAD(head);
    TEST_ASSERT(list_empty(&head));
    TEST_ASSERT(list_count(&head) == 0);

    item_t a = { .val = 1 }, b = { .val = 2 }, c = { .val = 3 };
    list_add_tail(&a.node, &head);
    list_add_tail(&b.node, &head);
    list_add(&c.node, &head);
    TEST_ASSERT(!list_empty(&head));
    TEST_ASSERT(list_count(&head) == 3);

    int order[3] = {0};
    int idx = 0;
    list_node_t *pos, *tmp;
    list_for_each(pos, &head) {
        order[idx++] = list_entry(pos, item_t, node)->val;
    }
    TEST_ASSERT(order[0] == 3 && order[1] == 1 && order[2] == 2);

    list_for_each_safe(pos, tmp, &head) {
        list_remove(pos);
    }
    TEST_ASSERT(list_empty(&head));

    uint8_t rb_buf[8];
    ring_buffer_t rb;
    ring_buffer_init(&rb, rb_buf, sizeof(rb_buf));
    TEST_ASSERT(ring_buffer_used(&rb) == 0);
    TEST_ASSERT(ring_buffer_available(&rb) == 8);

    const uint8_t msg1[5] = {10, 20, 30, 40, 50};
    TEST_ASSERT(ring_buffer_write(&rb, msg1, 5) == 5);
    TEST_ASSERT(ring_buffer_used(&rb) == 5);

    uint8_t out[5] = {0};
    TEST_ASSERT(ring_buffer_read(&rb, out, 3) == 3);
    TEST_ASSERT(out[0] == 10 && out[1] == 20 && out[2] == 30);

    const uint8_t msg2[6] = {60, 70, 80, 90, 100, 110};
    TEST_ASSERT(ring_buffer_write(&rb, msg2, 6) == 6);
    TEST_ASSERT(ring_buffer_used(&rb) == 8);
    TEST_ASSERT(ring_buffer_put(&rb, 120) == -1);

    uint8_t all[8];
    TEST_ASSERT(ring_buffer_read(&rb, all, 8) == 8);
    TEST_ASSERT(all[0] == 40 && all[1] == 50 && all[7] == 110);
    ring_buffer_clear(&rb);
    TEST_ASSERT(ring_buffer_used(&rb) == 0);
}

static void test_bitmap_and_id_alloc(void) {
    uint32_t bm_words[4];
    bitmap_t bm;
    bitmap_init(&bm, bm_words, 128);
    TEST_ASSERT(bitmap_find_first_free(&bm) == 0);
    bitmap_set_range(&bm, 0, 5);
    TEST_ASSERT(bitmap_find_first_free(&bm) == 5);
    TEST_ASSERT(bitmap_find_contiguous(&bm, 4) == 5);
    bitmap_clear_range(&bm, 2, 2);
    TEST_ASSERT(bitmap_test(&bm, 2) == 0 && bitmap_test(&bm, 4) == 1);

    enum { N_IDS = 128 };
    uint32_t id_words[N_IDS / 32];
    uint8_t seen[N_IDS];
    id_alloc_t alloc;
    id_alloc_init(&alloc, id_words, N_IDS);
    memset(seen, 0, sizeof(seen));

    for (uint32_t i = 0; i < N_IDS; i++) {
        uint32_t id = id_alloc_alloc(&alloc);
        TEST_ASSERT(id < N_IDS);
        TEST_ASSERT(seen[id] == 0);
        seen[id] = 1;
        TEST_ASSERT(id_alloc_in_use(&alloc, id) == 1);
    }
    TEST_ASSERT(id_alloc_alloc(&alloc) == ID_ALLOC_INVALID);

    id_alloc_free(&alloc, 17);
    id_alloc_free(&alloc, 99);
    uint32_t r1 = id_alloc_alloc(&alloc);
    uint32_t r2 = id_alloc_alloc(&alloc);
    TEST_ASSERT((r1 == 17 && r2 == 99) || (r1 == 99 && r2 == 17));
    TEST_ASSERT(id_alloc_alloc(&alloc) == ID_ALLOC_INVALID);
}

typedef struct kv_entry {
    uint64_t   val;
    ht_node_t  ht;
    avl_node_t avl;
} kv_entry_t;

static int verify_avl_node(const avl_node_t *n, int32_t *out_height,
                           uint64_t *prev_key, int *has_prev) {
    if (!n) {
        *out_height = 0;
        return 1;
    }
    int32_t lh = 0, rh = 0;
    if (!verify_avl_node(n->left, &lh, prev_key, has_prev)) return 0;
    if (*has_prev && n->key <= *prev_key) return 0;
    *prev_key = n->key;
    *has_prev = 1;
    if (!verify_avl_node(n->right, &rh, prev_key, has_prev)) return 0;

    int32_t bf = lh - rh;
    if (bf < -1 || bf > 1) return 0;
    *out_height = 1 + (lh > rh ? lh : rh);
    return n->height == *out_height;
}

static void test_hashtable_and_avl(void) {
    ht_node_t *buckets[16];
    hashtable_t ht;
    ht_init(&ht, buckets, 16);

    avl_tree_t tree;
    avl_init(&tree);

    enum { N = 64 };
    kv_entry_t entries[N];
    for (uint64_t i = 0; i < N; i++) {
        uint64_t k = (i * 37ULL + 13ULL) % N;
        entries[i].val = k * 10;
        TEST_ASSERT(ht_insert(&ht, &entries[i].ht, k) == 0);
        TEST_ASSERT(avl_insert(&tree, &entries[i].avl, k) == 0);
    }
    TEST_ASSERT(ht_count(&ht) == N);
    TEST_ASSERT(avl_count(&tree) == N);
    TEST_ASSERT(ht_insert(&ht, &entries[0].ht, 13ULL % N) == -1);
    TEST_ASSERT(avl_insert(&tree, &entries[0].avl, 13ULL % N) == -1);

    int32_t h = 0;
    uint64_t prev = 0;
    int has_prev = 0;
    TEST_ASSERT(verify_avl_node(tree.root, &h, &prev, &has_prev) == 1);

    for (uint64_t k = 0; k < N; k++) {
        ht_node_t *hn = ht_lookup(&ht, k);
        avl_node_t *an = avl_lookup(&tree, k);
        TEST_ASSERT(hn != NULL && ht_entry(hn, kv_entry_t, ht)->val == k * 10);
        TEST_ASSERT(an != NULL && avl_entry(an, kv_entry_t, avl)->val == k * 10);
    }

    for (uint64_t k = 0; k < N; k += 2) {
        ht_node_t *hrem = NULL;
        avl_node_t *arem = NULL;
        TEST_ASSERT(ht_remove(&ht, k, &hrem) == 0 && hrem != NULL);
        TEST_ASSERT(avl_remove(&tree, k, &arem) == 0 && arem != NULL);
    }
    TEST_ASSERT(ht_count(&ht) == N / 2);
    TEST_ASSERT(avl_count(&tree) == N / 2);

    h = 0; prev = 0; has_prev = 0;
    TEST_ASSERT(verify_avl_node(tree.root, &h, &prev, &has_prev) == 1);

    uint64_t expected = 1;
    for (avl_node_t *cur = avl_first(&tree); cur; cur = avl_next(cur)) {
        TEST_ASSERT(cur->key == expected);
        expected += 2;
    }
    TEST_ASSERT(expected == N + 1);
}

static atomic32_t g_a32 = ATOMIC32_INIT(0);
static atomic64_t g_a64 = ATOMIC64_INIT(0);
static atomic32_t g_cas_sum = ATOMIC32_INIT(0);

void *atomic_worker_entry(void *arg) {
    (void)arg;
    for (int i = 0; i < 50000; i++) {
        atomic32_inc(&g_a32);
        atomic64_add_fetch(&g_a64, 3);
        int32_t cur = atomic32_read(&g_cas_sum);
        while (atomic32_cmpxchg(&g_cas_sum, cur, cur + 1) != cur) {
            cur = atomic32_read(&g_cas_sum);
            cpu_relax();
        }
    }
    mb();
    return NULL;
}

void verify_atomic_and_refcount(int *out_run, int *out_failed) {
    rmb();
    TEST_ASSERT(atomic32_read(&g_a32) == 200000);
    TEST_ASSERT(atomic64_read(&g_a64) == 600000);
    TEST_ASSERT(atomic32_read(&g_cas_sum) == 200000);

    refcount_t rc;
    refcount_init(&rc, 2);
    TEST_ASSERT(refcount_read(&rc) == 2);
    TEST_ASSERT(refcount_inc_not_zero(&rc) == true);
    TEST_ASSERT(refcount_read(&rc) == 3);
    TEST_ASSERT(refcount_dec_and_test(&rc) == false);
    TEST_ASSERT(refcount_dec_and_test(&rc) == false);
    TEST_ASSERT(refcount_dec_and_test(&rc) == true);
    TEST_ASSERT(refcount_dec_and_test(&rc) == false);
    TEST_ASSERT(refcount_inc_not_zero(&rc) == false);

    *out_run = tests_run;
    *out_failed = tests_failed;
}

static void test_sha256(void) {
    /* NIST FIPS 180-4 test vectors: "" and "abc" */
    uint8_t h[SHA256_DIGEST_SIZE];
    static const uint8_t empty_exp[32] = {
        0xe3,0xb0,0xc4,0x42,0x98,0xfc,0x1c,0x14,0x9a,0xfb,0xf4,0xc8,0x99,0x6f,0xb9,0x24,
        0x27,0xae,0x41,0xe4,0x64,0x9b,0x93,0x4c,0xa4,0x95,0x99,0x1b,0x78,0x52,0xb8,0x55
    };
    static const uint8_t abc_exp[32] = {
        0xba,0x78,0x16,0xbf,0x8f,0x01,0xcf,0xea,0x41,0x41,0x40,0xde,0x5d,0xae,0x22,0x23,
        0xb0,0x03,0x61,0xa3,0x96,0x17,0x7a,0x9c,0xb4,0x10,0xff,0x61,0xf2,0x00,0x15,0xad
    };
    sha256("", 0, h);
    TEST_ASSERT(memcmp(h, empty_exp, 32) == 0);
    sha256("abc", 3, h);
    TEST_ASSERT(memcmp(h, abc_exp, 32) == 0);
}

static void test_pmm_stress(void) {
    extern char __kernel_end[];
    uint64_t base0 = (((uint64_t)(uintptr_t)__kernel_end) + 0x100000ULL) & ~0xFFFULL;
    uint64_t base1 = base0 + 0x02000000ULL;
    struct {
        uint64_t base;
        uint64_t length;
        uint32_t type;
        uint32_t acpi;
    } __attribute__((packed)) e820[2] = {
        { base0, 1024ULL * 4096ULL, 1, 0 },
        { base1, 1024ULL * 4096ULL, 1, 0 }
    };

    pmm_init((uint64_t)(uintptr_t)e820, 2);
    TEST_ASSERT(pmm_get_total_pages() == 2048);
    TEST_ASSERT(pmm_get_free_pages() == 2048);

    int res = pmm_reserve_range(base0, base0 + 16ULL * 4096ULL);
    TEST_ASSERT(res == 16);
    uint64_t baseline = pmm_get_free_pages();
    TEST_ASSERT(baseline == 2032);

    /* Randomized single-page, contiguous, and COW refcount stress */
    static uint64_t held[2048];
    static uint16_t refs[2048];
    uint64_t rng = 0x123456789ABCDEF0ULL;
    for (uint32_t iter = 0; iter < 20000; iter++) {
        rng ^= rng >> 12;
        rng ^= rng << 25;
        rng ^= rng >> 27;
        uint32_t slot = (uint32_t)(rng % 256);
        uint32_t op = (uint32_t)((rng >> 16) % 4);
        if (held[slot] == 0) {
            if (op == 0) {
                uint64_t c = pmm_alloc_contiguous(4);
                if (c) {
                    held[slot] = c;
                    refs[slot] = 4; /* encode 4 contiguous pages */
                }
            } else {
                uint64_t p = pmm_alloc_page();
                if (p) {
                    held[slot] = p;
                    refs[slot] = 1;
                    if (op == 1) {
                        pmm_ref_page(p);
                        refs[slot] = 2;
                        TEST_ASSERT(pmm_page_refcount(p) == 2);
                    }
                }
            }
        } else if (refs[slot] == 4) {
            for (uint32_t k = 0; k < 4; k++) {
                pmm_free_page(held[slot] + (uint64_t)k * 4096ULL);
            }
            held[slot] = 0;
            refs[slot] = 0;
        } else if (refs[slot] == 2) {
            pmm_unref_page(held[slot]);
            TEST_ASSERT(pmm_page_refcount(held[slot]) == 1);
            refs[slot] = 1;
        } else {
            uint64_t p = held[slot];
            pmm_free_page(p);
            pmm_free_page(p); /* double-free must be a safe no-op */
            TEST_ASSERT(pmm_page_refcount(p) == 0);
            held[slot] = 0;
            refs[slot] = 0;
        }
    }
    for (uint32_t slot = 0; slot < 256; slot++) {
        if (held[slot]) {
            if (refs[slot] == 4) {
                for (uint32_t k = 0; k < 4; k++) {
                    pmm_free_page(held[slot] + (uint64_t)k * 4096ULL);
                }
            } else if (refs[slot] == 2) {
                pmm_unref_page(held[slot]);
                pmm_free_page(held[slot]);
            } else {
                pmm_free_page(held[slot]);
            }
            held[slot] = 0;
            refs[slot] = 0;
        }
    }
    TEST_ASSERT(pmm_get_free_pages() == baseline);

    /* Exhaust all pages to OOM, then free all and verify 0 leaks */
    uint64_t count = 0;
    while (count < 2048) {
        uint64_t p = pmm_alloc_page();
        if (!p) break;
        held[count++] = p;
    }
    TEST_ASSERT(count == baseline);
    TEST_ASSERT(pmm_get_free_pages() == 0);
    TEST_ASSERT(pmm_alloc_page() == 0);
    for (uint64_t i = 0; i < count; i++) {
        pmm_free_page(held[i]);
    }
    TEST_ASSERT(pmm_get_free_pages() == baseline);
}

static void test_heap_corruption_detector(void) {
    heap_init(0, 0);
    TEST_ASSERT(heap_get_corruption_count() == 0);

    /* 1. Clean allocation/free produces 0 corruptions */
    uint8_t *p = (uint8_t *)kmalloc(100);
    TEST_ASSERT(p != NULL);
    for (int i = 0; i < 100; i++) p[i] = (uint8_t)i;
    TEST_ASSERT(heap_check_corruption() == 0);
    kfree(p);
    TEST_ASSERT(heap_get_corruption_count() == 0);

    /* 2. Buffer overflow past requested size caught on kfree */
    uint8_t *ov = (uint8_t *)kmalloc(32);
    TEST_ASSERT(ov != NULL);
    ov[32] = 0xAA; /* 1-byte overflow into right redzone */
    kfree(ov);
    TEST_ASSERT(heap_get_corruption_count() == 1);

    /* 3. Buffer underflow before pointer caught on kfree */
    uint8_t *un = (uint8_t *)kmalloc(32);
    TEST_ASSERT(un != NULL);
    un[-1] = 0xBB; /* 1-byte underflow into left redzone */
    kfree(un);
    TEST_ASSERT(heap_get_corruption_count() == 2);

    /* 4. Double free caught on second kfree */
    uint8_t *df = (uint8_t *)kmalloc(64);
    TEST_ASSERT(df != NULL);
    kfree(df);
    TEST_ASSERT(heap_get_corruption_count() == 2);
    kfree(df);
    TEST_ASSERT(heap_get_corruption_count() == 3);

    /* 5. Use-after-free write caught by heap_check_corruption() */
    df[10] = 0x55;
    TEST_ASSERT(heap_check_corruption() >= 1);
    TEST_ASSERT(heap_get_corruption_count() >= 4);
}

static void test_deadlock_detector(void) {
    lockdep_reset();
    spinlock_t a = SPINLOCK_INIT;
    spinlock_t b = SPINLOCK_INIT;

    /* 1. Consistent lock order A -> B has 0 violations */
    spin_lock(&a);
    spin_lock(&b);
    spin_unlock(&b);
    spin_unlock(&a);
    TEST_ASSERT(lockdep_get_violation_count() == 0);

    /* 2. Lock-order inversion B -> A caught */
    spin_lock(&b);
    spin_lock(&a);
    TEST_ASSERT(lockdep_get_violation_count() == 1);
    spin_unlock(&a);
    spin_unlock(&b);

    /* 3. Self-deadlock caught without hanging */
    lockdep_reset();
    spin_lock(&a);
    spin_lock(&a);
    TEST_ASSERT(lockdep_get_violation_count() == 1);
    spin_unlock(&a);

    /* 4. Double unlock caught */
    spin_unlock(&a);
    TEST_ASSERT(lockdep_get_violation_count() == 2);

    /* 5. Unlock by non-owner CPU caught */
    lockdep_reset();
    lockdep_set_test_cpu(0);
    spin_lock(&a);
    lockdep_set_test_cpu(1);
    spin_unlock(&a);
    TEST_ASSERT(lockdep_get_violation_count() == 1);
    lockdep_reset();
}

static uint32_t g_wq_sum = 0;
static void test_wq_cb(void *arg) {
    g_wq_sum += (uint32_t)(uintptr_t)arg;
}

static void test_workqueue(void) {
    g_wq_sum = 0;
    workqueue_init();
    workqueue_t *sys = workqueue_get_system();
    TEST_ASSERT(sys != NULL);

    /* Drain boot probe work item */
    TEST_ASSERT(workqueue_run_pending(sys, 1000) == 1);
    TEST_ASSERT(g_wq_sum == 0);

    work_struct_t w1, w2, wd;
    work_init(&w1, test_wq_cb, (void *)(uintptr_t)10);
    work_init(&w2, test_wq_cb, (void *)(uintptr_t)25);
    work_init(&wd, test_wq_cb, (void *)(uintptr_t)100);

    TEST_ASSERT(schedule_work(&w1) == 1);
    /* Duplicate queue while pending returns 0 */
    TEST_ASSERT(schedule_work(&w1) == 0);
    TEST_ASSERT(schedule_work(&w2) == 1);
    TEST_ASSERT(schedule_delayed_work(&wd, 50) == 1);

    /* At t=1000ms, only w1 and w2 run; delayed wd waits until t=1050ms */
    TEST_ASSERT(workqueue_run_pending(sys, 1000) == 2);
    TEST_ASSERT(g_wq_sum == 35);

    TEST_ASSERT(workqueue_run_pending(sys, 1049) == 0);
    TEST_ASSERT(workqueue_run_pending(sys, 1050) == 1);
    TEST_ASSERT(g_wq_sum == 135);

    /* Re-queueing after completion works cleanly */
    TEST_ASSERT(schedule_work(&w1) == 1);
    flush_workqueue(sys);
    TEST_ASSERT(g_wq_sum == 145);
}

typedef struct {
    uint64_t value;
    rcu_head_t rcu;
} test_rcu_node_t;

static test_rcu_node_t *g_rcu_ptr = NULL;
static uint32_t g_rcu_freed = 0;

static void test_rcu_free_cb(rcu_head_t *head) {
    (void)head;
    g_rcu_freed++;
}

static void test_rcu(void) {
    rcu_init();
    g_rcu_freed = 0;

    test_rcu_node_t n1 = { .value = 111 };
    test_rcu_node_t n2 = { .value = 222 };
    rcu_assign_pointer(g_rcu_ptr, &n1);

    /* Reader enters critical section (nested) and holds reference to n1 */
    rcu_read_lock();
    rcu_read_lock();
    test_rcu_node_t *seen1 = rcu_dereference(g_rcu_ptr);
    TEST_ASSERT(seen1 == &n1 && seen1->value == 111);

    /* Writer publishes n2 and schedules deferred reclaim of n1 */
    rcu_assign_pointer(g_rcu_ptr, &n2);
    call_rcu(&n1.rcu, test_rcu_free_cb);

    /* Callback must NOT run while inner or outer reader holds critical section */
    TEST_ASSERT(rcu_process_callbacks() == 0);
    TEST_ASSERT(g_rcu_freed == 0);
    rcu_read_unlock();
    TEST_ASSERT(rcu_process_callbacks() == 0);
    TEST_ASSERT(g_rcu_freed == 0);

    /* Exiting outermost read-side section allows grace period to complete */
    rcu_read_unlock();
    synchronize_rcu();
    TEST_ASSERT(g_rcu_freed == 1);

    rcu_read_lock();
    test_rcu_node_t *seen2 = rcu_dereference(g_rcu_ptr);
    TEST_ASSERT(seen2 == &n2 && seen2->value == 222);
    rcu_read_unlock();
}

static void test_assert_and_errno(void) {
    STATIC_ASSERT(sizeof(uint64_t) == 8, "uint64_t must be 8 bytes");
    KASSERT(1 + 1 == 2);
    KASSERT_DEBUG(2 * 2 == 4);

    void *ep = ERR_PTR(-ENOMEM);
    TEST_ASSERT(IS_ERR(ep));
    TEST_ASSERT(PTR_ERR(ep) == -ENOMEM);

    int ok_val = 42;
    TEST_ASSERT(!IS_ERR(&ok_val));
    TEST_ASSERT(!IS_ERR(NULL));
    TEST_ASSERT(ENOSYS == 38);
    TEST_ASSERT(ETIMEDOUT == 110);
}

static void test_crypto_and_csprng(void) {
    /* RFC 4231 Test Case 2: key = "Jefe", data = "what do ya want for nothing?" */
    static const uint8_t hmac_exp[32] = {
        0x5b,0xdc,0xc1,0x46,0xbf,0x60,0x75,0x4e,0x6a,0x04,0x24,0x26,0x08,0x95,0x75,0xc7,
        0x5a,0x00,0x3f,0x08,0x9d,0x27,0x39,0x83,0x9d,0xec,0x58,0xb9,0x64,0xec,0x38,0x43
    };
    uint8_t mac[32];
    hmac_sha256((const uint8_t *)"Jefe", 4,
                (const uint8_t *)"what do ya want for nothing?", 28, mac);
    TEST_ASSERT(crypto_consttime_eq(mac, hmac_exp, 32) == 1);

    /* RFC 8439 Section 2.3.2 ChaCha20 block test vector */
    uint8_t key[32];
    for (int i = 0; i < 32; i++) key[i] = (uint8_t)i;
    static const uint8_t nonce[12] = {
        0x00,0x00,0x00,0x09,0x00,0x00,0x00,0x4a,0x00,0x00,0x00,0x00
    };
    static const uint8_t cc_exp[16] = {
        0x10,0xf1,0xe7,0xe4,0xd1,0x3b,0x59,0x15,0x50,0x0f,0xdd,0x1f,0xa3,0x20,0x71,0xc4
    };
    uint8_t block[64];
    chacha20_block(key, 1, nonce, block);
    TEST_ASSERT(memcmp(block, cc_exp, 16) == 0);

    /* ChaCha20 roundtrip encrypt + decrypt */
    const char *pt = "myos-chacha20-roundtrip-secret!";
    uint8_t ct[32], dec[32];
    chacha20_xor(key, 1, nonce, (const uint8_t *)pt, ct, 31);
    TEST_ASSERT(memcmp(ct, pt, 31) != 0);
    chacha20_xor(key, 1, nonce, ct, dec, 31);
    TEST_ASSERT(memcmp(dec, pt, 31) == 0);

    /* RFC 6070 Test Case 1: PBKDF2-HMAC-SHA256("password", "salt", c=1, dkLen=32) */
    static const uint8_t pbkdf_exp[32] = {
        0x12,0x0f,0xb6,0xcf,0xfc,0xf8,0xb3,0x2c,0x43,0xe7,0x22,0x52,0x56,0xc4,0xf8,0x37,
        0xa8,0x65,0x48,0xc9,0x2c,0xcc,0x35,0x48,0x08,0x05,0x98,0x7c,0xb7,0x0b,0xe1,0x7b
    };
    uint8_t dk[32];
    pbkdf2_hmac_sha256((const uint8_t *)"password", 8,
                       (const uint8_t *)"salt", 4, 1, dk, 32);
    TEST_ASSERT(crypto_consttime_eq(dk, pbkdf_exp, 32) == 1);

    /* CSPRNG produces distinct non-zero blocks */
    csprng_init();
    uint8_t r1[32], r2[32];
    csprng_bytes(r1, sizeof(r1));
    csprng_bytes(r2, sizeof(r2));
    TEST_ASSERT(memcmp(r1, r2, sizeof(r1)) != 0);
}

static void test_keyring_and_audit(void) {
    audit_init();
    keyring_init();
    TEST_ASSERT(audit_count() == 0);

    const char *sec = "super-secret-api-token";
    TEST_ASSERT(keyring_set(1000, "wifi_psk", sec, strlen(sec)) == 0);

    /* Same UID can decrypt and verify HMAC */
    char out[64];
    memset(out, 0, sizeof(out));
    int n = keyring_get(1000, "wifi_psk", out, sizeof(out));
    TEST_ASSERT(n == (int)strlen(sec));
    TEST_ASSERT(memcmp(out, sec, strlen(sec)) == 0);

    /* Different UID is isolated */
    TEST_ASSERT(keyring_get(1001, "wifi_psk", out, sizeof(out)) == -ENOENT);

    /* Delete removes key */
    TEST_ASSERT(keyring_delete(1000, "wifi_psk") == 0);
    TEST_ASSERT(keyring_get(1000, "wifi_psk", out, sizeof(out)) == -ENOENT);

    /* Audit ring captured both keyring operations */
    audit_log(1001, 42, AUDIT_PERM_DENY, -EACCES, "denied");
    TEST_ASSERT(audit_count() == 3);
    audit_event_t ev[3];
    TEST_ASSERT(audit_read_recent(ev, 3) == 3);
    TEST_ASSERT(ev[2].type == AUDIT_PERM_DENY && ev[2].uid == 1001 && ev[2].result == -EACCES);
}

static uint32_t g_perm_prompts = 0;
static int test_perm_prompt_ui(uint32_t uid, const char *app, uint32_t resource) {
    (void)uid; (void)app;
    g_perm_prompts++;
    /* Allow camera and files, deny microphone and location */
    return (resource == PERM_CAMERA || resource == PERM_FILES) ? PERM_ALLOW : PERM_DENY;
}

static void test_perm_and_pkg_signing(void) {
    perm_init();
    g_perm_prompts = 0;
    perm_register_prompt_ui(test_perm_prompt_ui);

    TEST_ASSERT(perm_request(1000, "camapp", PERM_CAMERA) == PERM_ALLOW);
    TEST_ASSERT(perm_request(1000, "camapp", PERM_MICROPHONE) == PERM_DENY);
    TEST_ASSERT(perm_request(1000, "camapp", PERM_FILES) == PERM_ALLOW);
    TEST_ASSERT(perm_request(1000, "camapp", PERM_LOCATION) == PERM_DENY);
    TEST_ASSERT(g_perm_prompts == 4);

    /* Cached decision does not re-prompt */
    TEST_ASSERT(perm_request(1000, "camapp", PERM_CAMERA) == PERM_ALLOW);
    TEST_ASSERT(g_perm_prompts == 4);
}

static void test_zram_compression(void) {
    zram_init();
    heap_init(0, 0);

    /* Compressible page (runs + mixed literals) */
    uint8_t page[ZRAM_PAGE_SIZE];
    uint8_t out[ZRAM_PAGE_SIZE];
    memset(page, 0x42, ZRAM_PAGE_SIZE);
    for (int i = 0; i < 64; i++) page[100 + i] = (uint8_t)i;

    TEST_ASSERT(zram_store_page(0, page) == 0);
    TEST_ASSERT(zram_used_slots() == 1);
    TEST_ASSERT(zram_compressed_bytes() < ZRAM_PAGE_SIZE / 4);
    memset(out, 0, sizeof(out));
    TEST_ASSERT(zram_load_page(0, out) == 0);
    TEST_ASSERT(memcmp(page, out, ZRAM_PAGE_SIZE) == 0);

    /* Incompressible pseudo-random page falls back cleanly to raw store */
    uint32_t x = 0x12345678U;
    for (size_t i = 0; i < ZRAM_PAGE_SIZE; i++) {
        x ^= x << 13; x ^= x >> 17; x ^= x << 5;
        page[i] = (uint8_t)x;
    }
    TEST_ASSERT(zram_store_page(1, page) == 0);
    memset(out, 0, sizeof(out));
    TEST_ASSERT(zram_load_page(1, out) == 0);
    TEST_ASSERT(memcmp(page, out, ZRAM_PAGE_SIZE) == 0);

    zram_free_page(0);
    zram_free_page(1);
    TEST_ASSERT(zram_used_slots() == 0);
    TEST_ASSERT(zram_compressed_bytes() == 0);
}

static uint8_t g_dm_backing[4096];
static int mock_blk_read(block_device_t *dev, uint64_t lba, uint32_t count, void *buf) {
    (void)dev;
    if (lba + count > 8) return -1;
    memcpy(buf, g_dm_backing + lba * 512, count * 512);
    return 0;
}
static int mock_blk_write(block_device_t *dev, uint64_t lba, uint32_t count, const void *buf) {
    (void)dev;
    if (lba + count > 8) return -1;
    memcpy(g_dm_backing + lba * 512, buf, count * 512);
    return 0;
}

static void test_av_dmcrypt_fsnotify(void) {
    /* 1. Malware protection: blocklisted SHA-256 & W^X ELF */
    av_init();
    uint8_t fake_elf[128];
    memset(fake_elf, 0, sizeof(fake_elf));
    fake_elf[0] = 0x7F; fake_elf[1] = 'E'; fake_elf[2] = 'L'; fake_elf[3] = 'F';
    TEST_ASSERT(av_scan_elf(fake_elf, sizeof(fake_elf), "good") == 0);

    uint8_t bad_hash[32];
    sha256(fake_elf, sizeof(fake_elf), bad_hash);
    TEST_ASSERT(av_add_block_hash(bad_hash) == 0);
    TEST_ASSERT(av_scan_elf(fake_elf, sizeof(fake_elf), "bad") == -EACCES);

    /* 2. Disk encryption (dmcrypt) */
    memset(g_dm_backing, 0, sizeof(g_dm_backing));
    block_device_t raw = {
        .name = "mock0", .total_sectors = 8, .sector_size = 512,
        .max_sectors_per_io = 8, .read = mock_blk_read, .write = mock_blk_write
    };
    uint8_t key[32];
    for (int i = 0; i < 32; i++) key[i] = (uint8_t)(i + 1);
    dmcrypt_dev_t dm;
    TEST_ASSERT(dmcrypt_init_dev(&dm, &raw, key) == 0);

    uint8_t pt[512], out[512];
    memset(pt, 'A', sizeof(pt));
    TEST_ASSERT(dm.virt.write(&dm.virt, 2, 1, pt) == 0);
    TEST_ASSERT(memcmp(g_dm_backing + 2 * 512, pt, 512) != 0);
    TEST_ASSERT(dm.virt.read(&dm.virt, 2, 1, out) == 0);
    TEST_ASSERT(memcmp(out, pt, 512) == 0);

    /* 3. File change notifications + xattr */
    fsnotify_init();
    int wd = fsnotify_watch("/home", FSNOTIFY_CREATE | FSNOTIFY_MODIFY);
    TEST_ASSERT(wd > 0);
    fsnotify_emit("/home/test.txt", FSNOTIFY_MODIFY);
    fsnotify_event_t ev;
    TEST_ASSERT(fsnotify_poll(&ev) == 1);
    TEST_ASSERT(ev.wd == (uint32_t)wd && ev.mask == FSNOTIFY_MODIFY);

    TEST_ASSERT(vfs_setxattr("/home/test.txt", "user.tag", "v1", 2) == 0);
    char xbuf[8];
    TEST_ASSERT(vfs_getxattr("/home/test.txt", "user.tag", xbuf, sizeof(xbuf)) == 2);
    TEST_ASSERT(memcmp(xbuf, "v1", 2) == 0);
    TEST_ASSERT(vfs_removexattr("/home/test.txt", "user.tag") == 0);
}

static void test_networking(void) {
    /* 1. Firewall */
    fw_init();
    TEST_ASSERT(fw_add_rule(FW_DIR_IN, 6, 0x0A000202U, 0xFFFFFFFFU, 22, FW_DROP) >= 0);
    TEST_ASSERT(fw_check(FW_DIR_IN, 6, 0x0A000202U, 22) == FW_DROP);
    TEST_ASSERT(fw_check(FW_DIR_IN, 6, 0x0A000202U, 80) == FW_ACCEPT);

    /* 2. Longest-prefix routing */
    route_init();
    TEST_ASSERT(route_add(0x00000000U, 0x00000000U, 0x0A000202U, 10) == 0);
    TEST_ASSERT(route_add(0xC0A80100U, 0xFFFFFF00U, 0xC0A80101U, 1) == 0);
    TEST_ASSERT(route_lookup_next_hop(0xC0A8012AU) == 0xC0A80101U);
    TEST_ASSERT(route_lookup_next_hop(0x08080808U) == 0x0A000202U);

    /* 3. IPv6 EUI-64 link-local & ND packet check */
    const uint8_t mac[6] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x56};
    ipv6_init(mac);
    uint8_t ip6[16];
    ipv6_get_link_local(ip6);
    TEST_ASSERT(ip6[0] == 0xFE && ip6[1] == 0x80 && ip6[11] == 0xFF && ip6[12] == 0xFE);

    /* 4. NTP request + response parse */
    uint8_t ntp[NTP_PACKET_SIZE];
    ntp_build_request(ntp);
    TEST_ASSERT((ntp[0] & 0x07U) == 3U);
    ntp[0] = 0x24; /* mode=4 server */
    uint32_t ts = (uint32_t)(NTP_UNIX_OFFSET + 1700000000ULL);
    ntp[40] = (uint8_t)(ts >> 24); ntp[41] = (uint8_t)(ts >> 16);
    ntp[42] = (uint8_t)(ts >> 8);  ntp[43] = (uint8_t)ts;
    uint64_t unix_s = 0;
    TEST_ASSERT(ntp_parse_response(ntp, &unix_s) == 0 && unix_s == 1700000000ULL);

    /* 5. mDNS query & proxy settings */
    uint8_t mdns[64];
    TEST_ASSERT(mdns_build_query("myos.local", mdns, sizeof(mdns)) > 12);

    proxy_init();
    TEST_ASSERT(proxy_set(1, "127.0.0.1", 8080) == 0);
    proxy_config_t pc;
    proxy_get(&pc);
    TEST_ASSERT(pc.enabled == 1 && pc.port == 8080);
}

static uint32_t g_cron_hits = 0;
static void test_cron_cb(void *arg) {
    (void)arg;
    g_cron_hits++;
}

static void test_cron(void) {
    workqueue_init();
    cron_init();
    g_cron_hits = 0;
    workqueue_t *sys = workqueue_get_system();
    workqueue_run_pending(sys, 1000); /* drain boot probe */

    TEST_ASSERT(cron_add_job("tick", 50, 0, test_cron_cb, NULL) >= 0);
    TEST_ASSERT(cron_job_count() == 1);
    TEST_ASSERT(workqueue_run_pending(sys, 1049) == 0);
    TEST_ASSERT(workqueue_run_pending(sys, 1050) == 1);
    TEST_ASSERT(g_cron_hits == 1);
}

static uint32_t g_gpu_rec_hits = 0;
static void test_gpu_recover_cb(uint32_t reset_count) {
    (void)reset_count;
    g_gpu_rec_hits++;
}

static void test_level7_drivers(void) {
    /* 1. NVMe & AHCI command builders */
    nvme_sqe_t sqe;
    TEST_ASSERT(nvme_build_rw_cmd(&sqe, NVME_CMD_READ, 1, 0x100ULL, 4, 0x200000ULL, 0, 7) == 0);
    TEST_ASSERT((sqe.cdw0 & 0xFFU) == NVME_CMD_READ && sqe.cdw10 == 0x100U && sqe.cdw12 == 3U);
    nvme_cqe_t cqe;
    memset(&cqe, 0, sizeof(cqe));
    cqe.status = 1U; /* phase=1, sc=0 */
    TEST_ASSERT(nvme_cqe_status_ok(&cqe, 1) == 1);

    fis_reg_h2d_t fis;
    TEST_ASSERT(ahci_build_rw_fis(&fis, ATA_CMD_READ_DMA_EXT, 0x123456789ULL, 8) == 0);
    TEST_ASSERT(fis.fis_type == FIS_TYPE_REG_H2D && fis.c == 1 && fis.lba0 == 0x89 && fis.lba4 == 0x01);

    /* 2. USB MSC / UAS, SDMMC, Optical */
    usb_msc_init();
    uint8_t cdb[10];
    TEST_ASSERT(usb_msc_build_scsi_rw10(cdb, 0, 42, 2) == 0);
    usb_msc_cbw_t cbw;
    TEST_ASSERT(usb_msc_build_cbw(&cbw, 99, 1024, USB_MSC_DIR_IN, 0, cdb, 10) == 0);
    usb_msc_csw_t csw = { USB_MSC_CSW_SIG, 99, 0, 0 };
    TEST_ASSERT(usb_msc_validate_csw(&csw, 99) == 0);
    usb_uas_cmd_iu_t iu;
    TEST_ASSERT(usb_msc_build_uas_cmd(&iu, 5, 0, cdb, 10) == 0 && iu.iu_id == USB_UAS_IU_COMMAND);
    TEST_ASSERT(usb_msc_attach(1, 0x81, 0x02, 1) == 0 && usb_msc_count() == 1);

    TEST_ASSERT(sdmmc_encode_cmd(SD_CMD_READ_SINGLE, 2, 1) == ((17U << 8) | (1U << 5) | 2U));

    optical_init();
    uint8_t opkt[12];
    TEST_ASSERT(optical_build_atapi_read10(opkt, 16, 1) == 0 && opkt[0] == ATAPI_CMD_READ10);
    uint8_t cap_resp[8] = {0, 0, 0x0F, 0xFF, 0, 0, 0x08, 0x00};
    uint32_t osec = 0, osz = 0;
    TEST_ASSERT(optical_parse_capacity(cap_resp, &osec, &osz) == 0 && osec == 4096 && osz == 2048);

    /* 3. Touch & Gamepad */
    touch_init(TOUCH_DEV_TOUCHPAD, 4096, 4096);
    touch_update_slot(0, 1, 100, 200, 50, 20, 1);
    touch_update_slot(1, 2, 300, 210, 50, 20, 1);
    touch_update_slot(2, 3, 500, 500, 90, 220, 1); /* palm */
    TEST_ASSERT(touch_active_count() == 2);
    TEST_ASSERT(touch_detect_gesture(100, 110) == TOUCH_GESTURE_TWO_SCROLL);

    gamepad_init();
    TEST_ASSERT(gamepad_connect(0, 0x045E, 0x028E) == 0);
    uint8_t xrep[14] = {0, 14, 0x01, 0x00, 255, 0, 0x10, 0x00, 0x00, 0x40, 0, 0, 0, 0};
    TEST_ASSERT(gamepad_parse_xinput(0, xrep, sizeof(xrep)) == 0);
    const gamepad_state_t *gp = gamepad_get(0);
    TEST_ASSERT(gp && (gp->buttons & GP_BTN_A) && gp->lx == 0 && gp->ly == 0x4000 && gp->lt == 255);
    uint8_t rbl[8];
    TEST_ASSERT(gamepad_set_rumble(0, 128, 64, rbl) == 0 && rbl[3] == 128 && rbl[4] == 64);

    /* 4. EDID, GPU Vendor, GPU Sched + Hang Recovery, Backlight */
    uint8_t raw_edid[128];
    memset(raw_edid, 0, sizeof(raw_edid));
    uint8_t edid_hdr[8] = {0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00};
    memcpy(raw_edid, edid_hdr, 8);
    raw_edid[8] = 0x36; raw_edid[9] = 0x74; /* MYO */
    raw_edid[18] = 1; raw_edid[19] = 4;
    /* 1920x1080@60Hz DTD: pclk=148.5MHz (14850=0x3A02), h_act=1920(0x780), h_blk=280(0x118), v_act=1080(0x438), v_blk=45(0x02D) */
    raw_edid[54] = 0x02; raw_edid[55] = 0x3A;
    raw_edid[56] = 0x80; raw_edid[57] = 0x18; raw_edid[58] = 0x71;
    raw_edid[59] = 0x38; raw_edid[60] = 0x2D; raw_edid[61] = 0x40;
    uint8_t sum = 0;
    for (int i = 0; i < 127; i++) sum = (uint8_t)(sum + raw_edid[i]);
    raw_edid[127] = (uint8_t)(0U - sum);
    edid_info_t einfo;
    TEST_ASSERT(edid_parse(raw_edid, &einfo) == 0 && einfo.mode_count == 1);
    TEST_ASSERT(einfo.active_mode.width == 1920 && einfo.active_mode.height == 1080);
    TEST_ASSERT(edid_set_mode(&einfo, 1920, 1080, 0) == 0);

    gpu_device_t gdev;
    TEST_ASSERT(gpu_vendor_identify(GPU_VENDOR_INTEL, 0x9A49, &gdev) == 0 && gdev.arch == GPU_ARCH_INTEL_GEN);
    TEST_ASSERT(gpu_vendor_identify(GPU_VENDOR_AMD, 0x73DF, &gdev) == 0 && gdev.arch == GPU_ARCH_AMD_RDNA);
    TEST_ASSERT(gpu_vendor_identify(GPU_VENDOR_NVIDIA, 0x2684, &gdev) == 0 && gdev.arch == GPU_ARCH_NVIDIA_NV);

    gpu_sched_init(0xD0000000ULL, 0x10000000ULL);
    g_gpu_rec_hits = 0;
    gpu_sched_set_recovery_cb(test_gpu_recover_cb);
    uint32_t bo = gpu_bo_alloc(8192);
    TEST_ASSERT(bo != 0);
    uint32_t f1 = gpu_sched_submit(1, bo, 0, 100, 50);
    TEST_ASSERT(f1 != 0 && gpu_sched_watchdog(120) == 0);
    TEST_ASSERT(gpu_sched_watchdog(160) == 1);
    TEST_ASSERT(g_gpu_rec_hits == 1 && gpu_sched_reset_count() == 1);
    TEST_ASSERT(gpu_sched_ctx_is_guilty(1) == 1);
    TEST_ASSERT(gpu_sched_get_job(f1)->status == -EIO);
    TEST_ASSERT(gpu_bo_free(bo) == 0);

    backlight_init(1000);
    TEST_ASSERT(backlight_set_percent(50) == 0 && backlight_get() == 500 && backlight_get_percent() == 50);

    /* 5. Wi-Fi & Bluetooth */
    wifi_init();
    uint8_t fw_blob[sizeof(wifi_fw_header_t) + 16];
    wifi_fw_header_t *fhdr = (wifi_fw_header_t *)fw_blob;
    fhdr->magic = WIFI_FW_MAGIC;
    fhdr->version = 2;
    fhdr->payload_size = 16;
    memset(fw_blob + sizeof(wifi_fw_header_t), 0xAB, 16);
    sha256(fw_blob + sizeof(wifi_fw_header_t), 16, fhdr->sha256);
    TEST_ASSERT(wifi_load_firmware(fw_blob, sizeof(fw_blob)) == 0);
    TEST_ASSERT(wifi_get_state() == WIFI_STATE_FW_LOADED);
    uint8_t bssid[6] = {0xAA, 0xBB, 0xCC, 0x11, 0x22, 0x33};
    TEST_ASSERT(wifi_add_scan_bss("MyOS-WiFi", bssid, 6, -45, WIFI_SEC_WPA3) == 0);
    TEST_ASSERT(wifi_connect_bss("MyOS-WiFi") == 0 && wifi_get_state() == WIFI_STATE_ASSOCIATED);

    bt_init();
    uint8_t hci_cmd[16];
    TEST_ASSERT(bt_build_hci_cmd(BT_HCI_CMD_RESET, NULL, 0, hci_cmd, sizeof(hci_cmd)) == 3);
    int cid = bt_l2cap_open(0x0001, 672);
    TEST_ASSERT(cid >= 0x40 && bt_l2cap_close((uint16_t)cid) == 0);

    /* 6. HDA, USB Audio, UVC, Printer/Scanner, ACPI PM, Thermal, Biometrics */
    TEST_ASSERT(hda_make_verb(0, 2, 0x70500U) == 0x00270500U);
    TEST_ASSERT(hda_encode_format(48000, 2, 16) == ((1U << 4) | 1U));

    usb_audio_init();
    TEST_ASSERT(usb_audio_attach(1, 0x01, 2, 16, 48000) == 0);
    uint8_t pcm[64] = {0};
    TEST_ASSERT(usb_audio_write_pcm(pcm, sizeof(pcm)) == 64);

    uvc_init();
    uvc_probe_ctrl_t uprobe;
    TEST_ASSERT(uvc_negotiate(640, 480, 30, UVC_FMT_MJPEG, &uprobe) == 0);
    uint8_t uvcpkt[10] = {2, UVC_BFH_EOF, 1, 2, 3, 4, 5, 6, 7, 8};
    TEST_ASSERT(uvc_ingest_payload(uvcpkt, sizeof(uvcpkt)) == 1);
    TEST_ASSERT(uvc_get_camera()->frame_count == 1 && uvc_get_camera()->last_frame_bytes == 8);

    printer_init();
    char mfg[16], mdl[16];
    TEST_ASSERT(printer_parse_ieee1284("MFG:HP;MDL:LaserJet;", mfg, 16, mdl, 16) == 0);
    TEST_ASSERT(strcmp(mfg, "HP") == 0 && strcmp(mdl, "LaserJet") == 0);
    TEST_ASSERT(printer_submit_job("doc.pdf", "PDF", 3, PRINTER_STATUS_NOT_ERR | PRINTER_STATUS_SELECTED) > 0);
    TEST_ASSERT(scanner_start_job(300, 3, 2550, 3300) == 0 && scanner_get_job()->active == 1);

    acpi_pm_init();
    acpi_pm_update_battery(48000, 24000, 12000, 11400, ACPI_BAT_DISCHARGING, 0);
    TEST_ASSERT(acpi_pm_get_battery()->percent == 50);
    acpi_pm_set_lid(0);
    uint8_t aevt = 0;
    TEST_ASSERT(acpi_pm_pop_event(&aevt) == 0 && aevt == ACPI_EVT_LID_CLOSE);

    thermal_init();
    TEST_ASSERT(thermal_update_temp(0, 90000) == 0);
    TEST_ASSERT(thermal_get_zone(0)->throttled == 1 && thermal_get_fan(0)->pwm_pct == 100);

    biometric_sc_init();
    TEST_ASSERT(fp_enroll(1000, (const uint8_t *)"finger1", 7) == 0);
    TEST_ASSERT(fp_verify(1000, (const uint8_t *)"finger1", 7) == 0);
    TEST_ASSERT(fp_verify(1000, (const uint8_t *)"wrong", 5) != 0);
    uint8_t atr[4] = {0x3B, 0x81, 0x01, 0xAA};
    sc_atr_info_t atr_info;
    TEST_ASSERT(sc_parse_atr(atr, sizeof(atr), &atr_info) == 0 && atr_info.protocol == 1);
    uint8_t apdu[16];
    TEST_ASSERT(sc_build_apdu(0x00, 0xA4, 0x04, 0x00, (const uint8_t *)"\xA0\x00", 2, apdu, sizeof(apdu)) == 7);
}

static uint8_t g_ram_disk[128 * 512];

static int ram_blk_read(block_device_t *dev, uint64_t lba, uint32_t count, void *buf) {
    (void)dev;
    if (lba + count > 128) return -1;
    memcpy(buf, g_ram_disk + lba * 512U, count * 512U);
    return 0;
}

static int ram_blk_write(block_device_t *dev, uint64_t lba, uint32_t count, const void *buf) {
    (void)dev;
    if (lba + count > 128) return -1;
    memcpy(g_ram_disk + lba * 512U, buf, count * 512U);
    return 0;
}

static void test_level8_storage_fs(void) {
    block_device_t rdev;
    memset(&rdev, 0, sizeof(rdev));
    rdev.total_sectors = 128;
    rdev.sector_size = 512;
    rdev.read = ram_blk_read;
    rdev.write = ram_blk_write;

    /* 1. FAT32 */
    memset(g_ram_disk, 0, sizeof(g_ram_disk));
    g_ram_disk[11] = 0x00; g_ram_disk[12] = 0x02; /* bps=512 */
    g_ram_disk[13] = 1; /* spc=1 */
    g_ram_disk[14] = 1; /* rsvd=1 */
    g_ram_disk[16] = 1; /* nfats=1 */
    g_ram_disk[32] = 64; /* total_secs=64 */
    g_ram_disk[36] = 1;  /* fat_sz32=1 */
    g_ram_disk[44] = 2;  /* root_clus=2 */
    g_ram_disk[510] = 0x55; g_ram_disk[511] = 0xAA;
    /* FAT[2] = EOC, FAT[3] = EOC */
    g_ram_disk[512 + 8] = 0xFF; g_ram_disk[512 + 9] = 0xFF; g_ram_disk[512 + 10] = 0xFF; g_ram_disk[512 + 11] = 0x0F;
    g_ram_disk[512 + 12] = 0xFF; g_ram_disk[512 + 13] = 0xFF; g_ram_disk[512 + 14] = 0xFF; g_ram_disk[512 + 15] = 0x0F;
    /* Root dir at sector 2: "TEST    TXT", clus=3, size=5 */
    memcpy(g_ram_disk + 2 * 512, "TEST    TXT", 11);
    g_ram_disk[2 * 512 + 26] = 3;
    g_ram_disk[2 * 512 + 28] = 5;
    memcpy(g_ram_disk + 3 * 512, "HELLO", 5);
    fat32_vol_t f32;
    TEST_ASSERT(fat32_mount_vol(&rdev, &f32) == 0);
    char fbuf[16] = {0};
    size_t bread = 0;
    TEST_ASSERT(fat32_read_file(&f32, "TEST    TXT", fbuf, sizeof(fbuf), &bread) == 0);
    TEST_ASSERT(bread == 5 && memcmp(fbuf, "HELLO", 5) == 0);

    /* 2. exFAT */
    memset(g_ram_disk, 0, sizeof(g_ram_disk));
    memcpy(g_ram_disk + 3, "EXFAT   ", 8);
    g_ram_disk[80] = 12; /* fat_offset */
    g_ram_disk[84] = 2;  /* fat_len */
    g_ram_disk[88] = 16; /* cluster_heap_off */
    g_ram_disk[92] = 16; /* cluster_count */
    g_ram_disk[96] = 2;  /* root_clus */
    g_ram_disk[108] = 9; /* 512 bps */
    g_ram_disk[109] = 0; /* 1 spc */
    g_ram_disk[510] = 0x55; g_ram_disk[511] = 0xAA;
    /* Root dir at sector 16 */
    g_ram_disk[16 * 512 + 0] = 0xC0;
    g_ram_disk[16 * 512 + 8] = 4;    /* size=4 */
    g_ram_disk[16 * 512 + 20] = 3;   /* clus=3 */
    g_ram_disk[16 * 512 + 32] = 0xC1;
    g_ram_disk[16 * 512 + 34] = 'A'; g_ram_disk[16 * 512 + 36] = 'B';
    memcpy(g_ram_disk + 17 * 512, "DATA", 4);
    exfat_vol_t exf;
    TEST_ASSERT(exfat_mount_vol(&rdev, &exf) == 0);
    memset(fbuf, 0, sizeof(fbuf));
    TEST_ASSERT(exfat_read_file(&exf, "AB", fbuf, sizeof(fbuf), &bread) == 0);
    TEST_ASSERT(bread == 4 && memcmp(fbuf, "DATA", 4) == 0);

    /* 3. NTFS, ext4, ISO9660, UDF */
    uint8_t mft[512];
    memset(mft, 0, sizeof(mft));
    memcpy(mft, "FILE", 4);
    mft[4] = 40; mft[6] = 2; /* usa_off=40, usa_cnt=2 */
    mft[20] = 48;            /* first attr off */
    mft[40] = 0x01; mft[41] = 0x00; /* USN=1 */
    mft[42] = 0xAA; mft[43] = 0xBB;
    mft[510] = 0x01; mft[511] = 0x00;
    /* Resident $DATA attr at 48 */
    mft[48] = 0x80; mft[52] = 32; mft[64] = 4; mft[68] = 24;
    memcpy(mft + 48 + 24, "NTFS", 4);
    TEST_ASSERT(ntfs_apply_fixup(mft, sizeof(mft)) == 0);
    TEST_ASSERT(mft[510] == 0xAA && mft[511] == 0xBB);
    memset(fbuf, 0, sizeof(fbuf));
    TEST_ASSERT(ntfs_read_resident_data(mft, sizeof(mft), fbuf, sizeof(fbuf), &bread) == 0);
    TEST_ASSERT(bread == 4 && memcmp(fbuf, "NTFS", 4) == 0);

    uint8_t ext_blk[64];
    memset(ext_blk, 0, sizeof(ext_blk));
    ext4_extent_hdr_t *eh = (ext4_extent_hdr_t *)ext_blk;
    eh->eh_magic = EXT4_EXTENT_MAGIC;
    eh->eh_entries = 1;
    eh->eh_max = 4;
    ext4_extent_t *ee = (ext4_extent_t *)(ext_blk + sizeof(ext4_extent_hdr_t));
    ee->ee_block = 0; ee->ee_len = 4; ee->ee_start_lo = 100;
    TEST_ASSERT(ext4_extent_lookup(ext_blk, 2) == 102);
    TEST_ASSERT(ext4_crc32c(0, "ext4", 4) != 0);

    /* 4. LVM + resize */
    lvm_init();
    int pv = lvm_pv_create("pv0", &rdev, 4);
    int vg = lvm_vg_create("vg0", 4, pv);
    int lv = lvm_lv_create(vg, "lv0", 2);
    TEST_ASSERT(lv >= 0 && lvm_get_lv(lv)->total_pes == 2);
    TEST_ASSERT(lvm_lv_resize(lv, 4) == 0 && lvm_get_lv(lv)->total_pes == 4);
    uint8_t secw[512], secr[512];
    memset(secw, 0x5A, sizeof(secw));
    TEST_ASSERT(lvm_lv_write(lv, 5, 1, secw) == 0);
    TEST_ASSERT(lvm_lv_read(lv, 5, 1, secr) == 0 && memcmp(secw, secr, 512) == 0);

    /* 5. Snapshots */
    snapshot_init();
    int s0 = snapshot_create("snap0", &rdev, -1, 0);
    TEST_ASSERT(s0 >= 0);
    memset(secw, 0x77, sizeof(secw));
    TEST_ASSERT(snapshot_write(s0, 5, secw) == 0);
    TEST_ASSERT(snapshot_read(s0, 5, secr) == 0 && secr[0] == 0x77);
    TEST_ASSERT(snapshot_rollback(s0) == 0 && snapshot_delete(s0) == 0);

    /* 6. Quotas */
    quota_init();
    TEST_ASSERT(quota_set_limits(QUOTA_TYPE_UID, 1000, 10, 15, 5, 8, 100) == 0);
    TEST_ASSERT(quota_alloc_blocks(QUOTA_TYPE_UID, 1000, 12, 10) == 0);
    TEST_ASSERT(quota_alloc_blocks(QUOTA_TYPE_UID, 1000, 4, 20) == -QUOTA_EDQUOT);
    TEST_ASSERT(quota_alloc_blocks(QUOTA_TYPE_UID, 1000, 1, 120) == -QUOTA_EDQUOT);
    quota_free_blocks(QUOTA_TYPE_UID, 1000, 12);
}

static void test_level9_networking(void) {
    /* 1. WPA2 & WPA3 */
    uint8_t ap[6] = {1,2,3,4,5,6}, sta[6] = {7,8,9,10,11,12};
    wpa_supplicant_t sup;
    wpa_init(&sup, WPA_MODE_WPA3_SAE, "HomeNet", ap, sta);
    TEST_ASSERT(wpa_derive_pmk(&sup, "supersecret") == 0);
    uint8_t peer_s[32] = {1}, sae_conf[32];
    TEST_ASSERT(wpa3_sae_commit(&sup, peer_s, sae_conf) == 0);
    TEST_ASSERT(wpa3_sae_confirm(&sup, sae_conf) == 0);
    uint8_t anonce[32] = {9}, mic[16], gtk[16] = {0xEE};
    TEST_ASSERT(wpa_handshake_m1_to_m2(&sup, anonce, 1, mic) == 0);
    /* Build M3 MIC over anonce with KCK */
    uint8_t m3_digest[32];
    hmac_sha256(sup.kck, 16, sup.anonce, 32, m3_digest);
    TEST_ASSERT(wpa_handshake_m3_to_m4(&sup, m3_digest, gtk) == 0);
    TEST_ASSERT(sup.state == WPA_STATE_CONNECTED);

    /* 2. VPN */
    vpn_init();
    uint8_t pk[32] = {1}, sk[32] = {2};
    int p0 = vpn_add_peer(pk, sk, sk, 0x0A000002U, 51820, 0x0A0A0000U, 0xFFFF0000U);
    TEST_ASSERT(p0 == 0 && vpn_route_peer(0x0A0A0105U) == 0);
    uint8_t vpnpkt[128], outplain[128];
    size_t vlen = 0, plen = 0;
    TEST_ASSERT(vpn_encapsulate(p0, (const uint8_t *)"tunnel", 6, vpnpkt, sizeof(vpnpkt), &vlen) == 0);
    TEST_ASSERT(vpn_decapsulate(p0, vpnpkt, vlen, outplain, sizeof(outplain), &plen) == 0);
    TEST_ASSERT(plen == 6 && memcmp(outplain, "tunnel", 6) == 0);
    /* Replay rejected */
    TEST_ASSERT(vpn_decapsulate(p0, vpnpkt, vlen, outplain, sizeof(outplain), &plen) != 0);

    /* 3. SMB2/SMB3 */
    smb_client_t smb;
    smb_init(&smb);
    uint8_t smbbuf[256];
    TEST_ASSERT(smb_build_negotiate(&smb, smbbuf, sizeof(smbbuf)) > 64);
    TEST_ASSERT(smb_build_tree_connect(&smb, "\\\\nas\\share", smbbuf, sizeof(smbbuf)) > 64);
    smb2_header_t resp;
    memset(&resp, 0, sizeof(resp));
    resp.protocol_id = SMB2_MAGIC;
    resp.struct_size = 64;
    resp.command = SMB2_CMD_TREE_CONNECT;
    resp.tree_id = 77;
    TEST_ASSERT(smb_parse_response_hdr(&smb, (const uint8_t *)&resp, sizeof(resp), NULL) == 0);
    TEST_ASSERT(smb.connected == 1 && smb.tree_id == 77);
}

static void test_levels_12_to_18(void) {
    /* Level 12: Graphics stack */
    gfx_ext_init();
    gfx_shader_prog_t prog;
    TEST_ASSERT(gfx_shader_compile("vec4 p = mvp * pos; frag = color;", &prog) == 0 && prog.valid);
    gfx_3d_ctx_t ctx3d;
    gfx_3d_init(&ctx3d, 800, 600);
    gfx_vec4_t tri[3] = {{0,0,0,1}, {1,0,0,1}, {0,1,0,1}};
    TEST_ASSERT(gfx_3d_draw_triangle(&ctx3d, tri, 0xFFFFFFFFU) == 0 && ctx3d.draw_calls == 1);
    TEST_ASSERT(display_hotplug(1, "DP-1", 1, 1600, 0, 2560, 1440, 144, 0x18000U) == 0);
    TEST_ASSERT(display_connected_count() == 2);
    TEST_ASSERT(display_scale_px(100, 0x18000U) == 150);
    TEST_ASSERT(color_hdr_tonemap(1000, 1000) > 0 && color_apply_srgb_gamma(128) > 0);
    /* Tamil vowel sign reordering: U+0B95 (ka) + U+0BC6 (e) -> U+0BC6, U+0B95 */
    const char *tamil = "\xE0\xAE\x95\xE0\xAF\x86";
    uint32_t glyphs[8];
    int rtl = 0;
    TEST_ASSERT(text_shape_utf8(tamil, glyphs, 8, &rtl) == 2 && !rtl);
    TEST_ASSERT(glyphs[0] == 0x0BC6U && glyphs[1] == 0x0B95U);

    /* Level 13: GUI toolkit & services */
    tk_rect_t cont = {0, 0, 220, 120}, ch[2];
    tk_layout_vbox(&cont, ch, 2, 10, 10);
    TEST_ASSERT(ch[0].x == 10 && ch[0].y == 10 && ch[0].h == 45 && ch[1].y == 65);
    tk_text_editor_state_t ed;
    tk_editor_init(&ed, "hello");
    TEST_ASSERT(tk_editor_replace_sel(&ed, 5, 5, " world") == 0 && strcmp(ed.text, "hello world") == 0);
    TEST_ASSERT(tk_editor_undo(&ed) == 0 && strcmp(ed.text, "hello") == 0);
    tk_file_dialog_t dlg;
    tk_file_dialog_init(&dlg, 0, "/home", "*.txt");
    tk_file_dialog_accept(&dlg, "/home/a.txt");
    TEST_ASSERT(dlg.accepted && strcmp(dlg.selected, "/home/a.txt") == 0);
    tk_notif_init();
    int nid = tk_notif_push(1, "Update", "Ready");
    TEST_ASSERT(nid >= 0 && tk_notif_active_count() == 1 && tk_notif_dismiss(nid) == 0);
    tk_assoc_init();
    TEST_ASSERT(tk_assoc_register(".pdf", "docviewer") == 0);
    TEST_ASSERT(strcmp(tk_assoc_lookup("a.pdf"), "docviewer") == 0);
    tk_ime_state_t ime;
    tk_ime_init(&ime);
    tk_osk_set_visible(&ime, 1);
    TEST_ASSERT(ime.osk_visible == 1 && tk_ime_feed_key(&ime, 'a', 1) == 0 && strcmp(ime.committed, "a") == 0);
    tk_a11y_init();
    tk_a11y_set_options(1, 1, 200);
    TEST_ASSERT(tk_a11y_add_node(1, "button", "OK") == 0 && tk_a11y_focus_next() == 0);
    TEST_ASSERT(strcmp(tk_a11y_get_focused()->name, "OK") == 0);
    tk_i18n_set_locale("es");
    TEST_ASSERT(strcmp(tk_i18n_tr("Open"), "Abrir") == 0);

    /* Level 14: Desktop shell */
    shell_ext_init();
    TEST_ASSERT(shell_ws_add_window(10, "Term", 0) == 0 && shell_ws_add_window(11, "Files", 0) == 0);
    TEST_ASSERT(shell_alt_tab_next() == 10 && shell_alt_tab_next() == 11);
    TEST_ASSERT(shell_ws_switch_desktop(2) == 0 && shell_ws_current_desktop() == 2);
    TEST_ASSERT(shell_tray_add("net", "Connected") >= 0 && shell_tray_count() == 1);
    shell_quick_set(1, 1, 0, 1);
    TEST_ASSERT(shell_quick_get()->night_light_on == 1);
    TEST_ASSERT(shell_search_index_add("app", "Terminal", "/bin/sh") == 0);
    char sres[4][32];
    TEST_ASSERT(shell_search_query("Term", sres, 4) == 1);
    uint32_t fb_in[4] = {1,2,3,4}, fb_out[4] = {0};
    TEST_ASSERT(shell_screenshot_capture(2, 2, fb_in, fb_out) == 0 && fb_out[3] == 4);
    shell_screenrec_start();
    shell_screenrec_push_frame();
    shell_screenrec_stop();
    TEST_ASSERT(shell_capture_get()->rec_frames == 1);
    while (!shell_oobe_is_complete()) shell_oobe_advance();
    TEST_ASSERT(shell_oobe_is_complete());

    /* Level 15: System apps */
    img_viewer_state_t iv;
    TEST_ASSERT(img_viewer_open(&iv, 1920, 1080) == 0 && iv.zoom_pct == 100);
    const char *pdf_sample = "%PDF-1.7\n1 0 obj << /Type /Page >> endobj\n";
    pdf_doc_info_t pinfo;
    TEST_ASSERT(pdf_parse_header((const uint8_t *)pdf_sample, strlen(pdf_sample), &pinfo) == 0);
    TEST_ASSERT(pinfo.ver_major == 1 && pinfo.ver_minor == 7 && pinfo.page_count == 1);
    media_player_state_t mp;
    TEST_ASSERT(media_player_load(&mp, "song.mp3", CODEC_MP3, 180000) == 0);
    TEST_ASSERT(media_player_seek(&mp, 60000) == 0 && mp.pos_ms == 60000);
    camera_app_state_t cam;
    TEST_ASSERT(camera_app_start(&cam, 1280, 720) == 0 && camera_app_snap(&cam) == 0 && cam.photos_taken == 1);
    uint8_t zip_lfh[36];
    memset(zip_lfh, 0, sizeof(zip_lfh));
    zip_lfh[0] = 0x50; zip_lfh[1] = 0x4B; zip_lfh[2] = 0x03; zip_lfh[3] = 0x04;
    zip_lfh[22] = 100; zip_lfh[26] = 5;
    memcpy(zip_lfh + 30, "a.txt", 5);
    arch_entry_t aent;
    TEST_ASSERT(arch_parse_zip_lfh(zip_lfh, sizeof(zip_lfh), &aent) == 0 && strcmp(aent.name, "a.txt") == 0);

    /* Level 16: Sound & media */
    media_srv_init();
    int s0 = audio_stream_open(100, 64);
    int s1 = audio_stream_open(101, 64);
    TEST_ASSERT(s0 >= 0 && s1 >= 0);
    audio_stream_set_volume(s0, 50, 0);
    audio_stream_set_volume(s1, 50, 0);
    int16_t a0[2] = {1000, -1000}, a1[2] = {1000, -1000}, aout[2];
    TEST_ASSERT(audio_mix_two(s0, a0, s1, a1, aout, 2) == 0 && aout[0] == 1000 && aout[1] == -1000);
    audio_set_device_plug(AUDIO_DEV_USB, 1);
    TEST_ASSERT(audio_get_active_device() == AUDIO_DEV_USB);
    hw_video_dec_t vdec;
    TEST_ASSERT(hw_vdec_open(&vdec, 1, 1920, 1080) == 0);
    uint8_t nal[8] = {0,0,0,1,0x65,0,0,0};
    TEST_ASSERT(hw_vdec_decode_slice(&vdec, nal, sizeof(nal)) == 0 && vdec.frames_decoded == 1);
    uint8_t ipp[64];
    TEST_ASSERT(ipp_build_request(0x0002, 1, "ipp://localhost/printers/p0", ipp, sizeof(ipp)) > 12);

    /* Level 17: Developer platform */
    dev_cc_result_t ccr;
    TEST_ASSERT(dev_cc_compile_ret("int main() { return 42; }", &ccr) == 0 && ccr.code[0] == 0xB8 && ccr.code[1] == 42);
    dev_dbg_session_t dbg;
    TEST_ASSERT(dev_dbg_attach(&dbg, 42, 0x401000ULL) == 0 && dev_dbg_step(&dbg, 0x401000ULL) == 0 && dbg.hits == 1);
    TEST_ASSERT(sdk_get_header_path("libc") != NULL && ddk_validate_driver_abi(1, 2) == 0);
    prof_init();
    TEST_ASSERT(prof_record_sample(0x401000ULL, 1200, "main") == 0 && prof_sample_count() == 1);
    uint8_t pkg[sizeof(mypkg_header_t) + 8];
    mypkg_header_t *ph = (mypkg_header_t *)pkg;
    memset(pkg, 0, sizeof(pkg));
    ph->magic = MYPKG_MAGIC; ph->abi_major = 1; ph->abi_minor = 0; ph->payload_size = 8;
    sha256(pkg + sizeof(mypkg_header_t), 8, ph->sha256);
    TEST_ASSERT(mypkg_verify_bundle(pkg, sizeof(pkg)) == 0);
    TEST_ASSERT(runtime_is_supported("python") && runtime_is_supported("java"));
    TEST_ASSERT(doc_lookup_symbol("sys_open") != NULL);

    /* Level 18: Install & maintenance */
    im_init();
    while (im_installer_step(1) != INST_STEP_DONE) {}
    TEST_ASSERT(im_installer_step(0) == INST_STEP_DONE);
    im_set_live_usb(1);
    TEST_ASSERT(im_is_live_usb() == 1);
    int dp0 = im_pkg_add("libc", -1);
    int dp1 = im_pkg_add("sh", dp0);
    TEST_ASSERT(im_pkg_install_with_deps(dp1) == 0 && im_pkg_is_installed(dp0) && im_pkg_is_installed(dp1));
    uint8_t ota_mac[32];
    hmac_sha256((const uint8_t *)"key", 3, (const uint8_t *)"v2.0", 4, ota_mac);
    TEST_ASSERT(im_ota_verify_signed((const uint8_t *)"v2.0", 4, (const uint8_t *)"key", 3, ota_mac) == 0);
    ab_boot_meta_t ab;
    im_ab_init(&ab);
    TEST_ASSERT(im_ab_stage_update(&ab) == 1);
    TEST_ASSERT(im_ab_boot_tick(&ab) == 1 && im_ab_boot_tick(&ab) == 1);
    TEST_ASSERT(im_ab_boot_tick(&ab) == 0); /* Automatic rollback to slot A */
    fw_esrt_entry_t esrt = {10, 5, 0, 0};
    TEST_ASSERT(im_fw_stage_update(&esrt, 12) == 0 && esrt.update_pending == 1);
    TEST_ASSERT(im_backup_create(1, 4096) == 0 && im_factory_reset(1) == 0);
    im_crash_report_set_optin(1);
    char scrub[32];
    TEST_ASSERT(im_crash_report_submit("sig11", scrub, sizeof(scrub)) == 0);
}

static void test_level19_adv_platform(void) {
    adv_platform_init();

    int vcpu = vmx_vcpu_create(0x1000ULL, 0x8000ULL, 0x200000ULL);
    TEST_ASSERT(vcpu >= 0 && vmx_vcpu_vmexit(vcpu, 10) == 0);
    TEST_ASSERT(vmx_vcpu_get(vcpu)->exit_count == 1 && vmx_vcpu_get(vcpu)->exit_reason == 10);

    int ctr = ctr_create("web", NS_PID | NS_NET | NS_MNT, 4096, 50);
    TEST_ASSERT(ctr >= 0 && ctr_alloc_mem(ctr, 2048) == 0 && ctr_alloc_mem(ctr, 4096) == -ENOMEM);

    uint8_t elf_h[4] = {0x7F, 'E', 'L', 'F'}, pe_h[4] = {'M', 'Z', 0, 0};
    TEST_ASSERT(compat_detect_binary(elf_h, 4) == COMPAT_FMT_LINUX_ELF);
    TEST_ASSERT(compat_detect_binary(pe_h, 4) == COMPAT_FMT_WIN_PE);
    TEST_ASSERT(compat_linux_syscall_map(1) == 4 && compat_linux_syscall_map(60) == 1);

    rfb_session_t rfb;
    TEST_ASSERT(rfb_init_session(&rfb, 2, 2, 32) == 0);
    uint8_t pix[16] = {0}, rfb_out[64];
    TEST_ASSERT(rfb_encode_raw_rect(&rfb, 0, 0, 2, 2, pix, rfb_out, sizeof(rfb_out)) == 28);
    TEST_ASSERT(ssh_parse_banner("SSH-2.0-MyOS_1.0") == 0);

    TEST_ASSERT(mdm_enroll("corp.example", 1, 12, 0) == 0);
    TEST_ASSERT(mdm_check_compliance(0, 12) == -EACCES);
    TEST_ASSERT(mdm_check_compliance(1, 12) == 0);
    mdm_remote_wipe();
    TEST_ASSERT(mdm_get_policy()->remote_wiped == 1);
}

static void test_boot_recovery(void) {
    boot_mgr_init();
    TEST_ASSERT(boot_mgr_add_entry(BOOT_OS_WINDOWS, "Windows", "\\EFI\\Microsoft\\Boot\\bootmgfw.efi") >= 1);
    TEST_ASSERT(boot_mgr_add_entry(BOOT_OS_LINUX, "Linux", "\\EFI\\ubuntu\\grubx64.efi") >= 2);
    TEST_ASSERT(boot_mgr_preserve_other_os() == 2 && boot_mgr_count() == 3);

    ab_boot_meta_t ab;
    im_ab_init(&ab);
    ab.active_slot = 1;
    TEST_ASSERT(boot_recovery_repair(&ab, 1, 1) == 0 && ab.active_slot == 0 && ab.successful[0] == 1);

    uefi_quirk_flags_t q;
    uefi_get_quirk_flags("Dell Inc.", &q);
    TEST_ASSERT(q.retry_exit_boot_services == 1 && q.gop_bitmask_fallback == 1);
}

void run_lib_tests(void) {
    test_string_and_memory();
    test_list_and_ring_buffer();
    test_bitmap_and_id_alloc();
    test_hashtable_and_avl();
    test_sha256();
    test_pmm_stress();
    test_heap_corruption_detector();
    test_deadlock_detector();
    test_workqueue();
    test_rcu();
    test_assert_and_errno();
    test_crypto_and_csprng();
    test_keyring_and_audit();
    test_perm_and_pkg_signing();
    test_zram_compression();
    test_av_dmcrypt_fsnotify();
    test_networking();
    test_cron();
    test_level7_drivers();
    test_level8_storage_fs();
    test_level9_networking();
    test_levels_12_to_18();
    test_level19_adv_platform();
    test_boot_recovery();
}
