#include "../include/types.h"
#include "libc.h"

#define OS_CMD_STORAGE_INFO 20

int main(int argc, char **argv) {
    (void)argc;
    (void)argv;

    char sbuf[512];
    memset(sbuf, 0, sizeof(sbuf));
    long ok = os_control(OS_CMD_STORAGE_INFO, (long)sbuf, sizeof(sbuf), 0);
    printf("[mountd] Mount daemon online (storage=%d)\n", (int)ok);

    for (;;) {
        int fd = open("/nova/mountd.status", O_CREAT | O_WRONLY | 0x0200);
        if (fd >= 0) {
            if (ok == 0 && sbuf[0]) write(fd, sbuf, strlen(sbuf));
            close(fd);
        }
        sleep_ms(5000);
        ok = os_control(OS_CMD_STORAGE_INFO, (long)sbuf, sizeof(sbuf), 0);
    }
    return 0;
}
