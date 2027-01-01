#include <stdio.h>
#include <pthread.h>

extern void run_lib_tests(void);
extern void *atomic_worker_entry(void *arg);
extern void verify_atomic_and_refcount(int *out_run, int *out_failed);

char __kernel_end[1];
int kprintf(const char *fmt, ...) { (void)fmt; return 0; }
int ksprintf(char *buf, unsigned long sz, const char *fmt, ...) {
    (void)buf; (void)sz; (void)fmt;
    return 0;
}
unsigned int timer_get_ms(void) { return 1000; }
void wait_queue_init(void *wq) { (void)wq; }

void test_report_failure(const char *file, int line, const char *expr) {
    fprintf(stderr, "FAIL: %s:%d: %s\n", file, line, expr);
}

int main(void) {
    run_lib_tests();

    pthread_t th[4];
    for (int i = 0; i < 4; i++) {
        if (pthread_create(&th[i], NULL, atomic_worker_entry, NULL) != 0) {
            fprintf(stderr, "FAIL: pthread_create\n");
            return 1;
        }
    }
    for (int i = 0; i < 4; i++) {
        pthread_join(th[i], NULL);
    }

    int run = 0, failed = 0;
    verify_atomic_and_refcount(&run, &failed);
    printf("[UNIT-TEST] %d/%d assertions passed (%d failed)\n",
           run - failed, run, failed);
    return failed == 0 ? 0 : 1;
}
