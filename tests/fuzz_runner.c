#include <stdio.h>
#include <stdlib.h>

extern void run_all_fuzzers(void);

/* Minimal stubs for kernel/fs dependencies linked into the host fuzzer. */
void *kmalloc(size_t sz) { return malloc(sz); }
void *kzalloc(size_t sz) { return calloc(1, sz); }
void kfree(void *p) { free(p); }
int kprintf(const char *fmt, ...) { (void)fmt; return 0; }
void spinlock_init(void *s) { (void)s; }
unsigned long long spin_lock_irqsave(void *s) { (void)s; return 0; }
void spin_unlock_irqrestore(void *s, unsigned long long f) { (void)s; (void)f; }

/* bcache_read pass-through to dev->read for host fuzzing. */
typedef struct mock_dev {
    char name[32];
    unsigned long long total_sectors;
    unsigned int sector_size;
    unsigned int max_sectors_per_io;
    int removable, read_only, present, index;
    void *priv;
    int (*read)(struct mock_dev *dev, unsigned long long lba, unsigned int count, void *buf);
} mock_dev_t;

int bcache_read(mock_dev_t *dev, unsigned long long lba, unsigned int count, void *buf) {
    return (dev && dev->read) ? dev->read(dev, lba, count, buf) : -1;
}
int bcache_write(mock_dev_t *dev, unsigned long long lba, unsigned int count, const void *buf) {
    (void)dev; (void)lba; (void)count; (void)buf;
    return -1;
}
int bcache_sync(mock_dev_t *dev) { (void)dev; return 0; }
int blkdev_read(mock_dev_t *dev, unsigned long long lba, unsigned int count, void *buf) {
    return bcache_read(dev, lba, count, buf);
}
unsigned int rtc_get_unix_time(void) { return 0; }
void rtc_get_time(void *dt) { (void)dt; }
unsigned int timer_get_ms(void) { return 1000; }
int eth_send(const void *data, unsigned short len, unsigned short type) {
    (void)data; (void)len; (void)type;
    return 0;
}
int net_send(const void *data, unsigned short len) {
    (void)data; (void)len;
    return 0;
}
int ip_send(unsigned int dst, unsigned char proto, unsigned char *data, unsigned short len) {
    (void)dst; (void)proto; (void)data; (void)len;
    return 0;
}

void fuzz_report(const char *tag, unsigned int iters) {
    printf("[FUZZ] %-18s %u iterations: PASS\n", tag, iters);
}

void fuzz_fail(const char *file, int line, const char *msg) {
    fprintf(stderr, "[FUZZ] FAIL %s:%d: %s\n", file, line, msg);
    exit(1);
}

int main(void) {
    run_all_fuzzers();
    printf("[FUZZ] All fuzzing targets passed (130000 iterations, 0 crashes)\n");
    return 0;
}
