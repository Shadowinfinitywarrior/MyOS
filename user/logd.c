#include "../include/types.h"
#include "libc.h"

#define LOG_PATH_CUR  "/nova/kern.log"
#define LOG_PATH_OLD  "/nova/kern.log.1"
#define LOG_MAX_BYTES 16384

static void rotate_log_if_needed(int len) {
    int rfd = open(LOG_PATH_CUR, 0);
    if (rfd < 0) return;

    char prev[LOG_MAX_BYTES];
    int n = read(rfd, prev, sizeof(prev));
    close(rfd);

    if (n > 0 && n + len >= LOG_MAX_BYTES) {
        int ofd = open(LOG_PATH_OLD, O_CREAT | O_WRONLY | 0x0200 /* O_TRUNC */);
        if (ofd >= 0) {
            write(ofd, prev, (size_t)n);
            close(ofd);
        }
        int cfd = open(LOG_PATH_CUR, O_CREAT | O_WRONLY | 0x0200 /* O_TRUNC */);
        if (cfd >= 0) close(cfd);
    }
}

int main(int argc, char **argv) {
    (void)argc;
    (void)argv;
    printf("[logd] Central logging daemon started (rotation=%d B)\n", LOG_MAX_BYTES);

    char kbuf[2048];
    int last_len = 0;

    for (;;) {
        memset(kbuf, 0, sizeof(kbuf));
        int n = dmesg(kbuf, sizeof(kbuf) - 1);
        if (n > 0 && n != last_len) {
            rotate_log_if_needed(n);
            int wfd = open(LOG_PATH_CUR, O_CREAT | O_WRONLY);
            if (wfd >= 0) {
                lseek(wfd, 0, 2 /* SEEK_END */);
                write(wfd, kbuf, (size_t)n);
                close(wfd);
            }
            last_len = n;
        }
        sleep_ms(2000);
    }
    return 0;
}
