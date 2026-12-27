#include "../include/types.h"
#include "libc.h"

#define OS_CMD_NET_STATUS 29

int main(int argc, char **argv) {
    (void)argc;
    (void)argv;

    char netbuf[512];
    memset(netbuf, 0, sizeof(netbuf));
    long ok = os_control(OS_CMD_NET_STATUS, (long)netbuf, sizeof(netbuf), 0);
    printf("[netmgr] Network manager online (status=%d)\n", (int)ok);

    for (;;) {
        int fd = open("/nova/netmgr.status", O_CREAT | O_WRONLY | 0x0200);
        if (fd >= 0) {
            if (ok == 0 && netbuf[0]) write(fd, netbuf, strlen(netbuf));
            close(fd);
        }
        sleep_ms(5000);
        ok = os_control(OS_CMD_NET_STATUS, (long)netbuf, sizeof(netbuf), 0);
    }
    return 0;
}
