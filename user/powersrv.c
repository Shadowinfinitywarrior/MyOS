#include "../include/types.h"
#include "libc.h"

#define OS_CMD_POWER_STATUS 26

int main(int argc, char **argv) {
    (void)argc;
    (void)argv;

    char pbuf[512];
    memset(pbuf, 0, sizeof(pbuf));
    long ok = os_control(OS_CMD_POWER_STATUS, (long)pbuf, sizeof(pbuf), 0);
    printf("[powersrv] Power management service online (status=%d)\n", (int)ok);

    const char *status_path = "/tmp/powersrv.status";
    int status_writable = 1;
    for (;;) {
        if (status_writable) {
            int fd = open(status_path, O_CREAT | O_WRONLY | 0x0200);
            if (fd >= 0) {
                if (ok == 0 && pbuf[0]) write(fd, pbuf, strlen(pbuf));
                close(fd);
            } else {
                status_writable = 0; /* file already exists or VFS read-only; stop spamming */
            }
        }
        sleep_ms(5000);
        ok = os_control(OS_CMD_POWER_STATUS, (long)pbuf, sizeof(pbuf), 0);
    }
    return 0;
}
