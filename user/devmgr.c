#include "../include/types.h"
#include "libc.h"

#define OS_CMD_DRIVER_LIST 24
#define OS_CMD_PCI_LIST    25

int main(int argc, char **argv) {
    (void)argc;
    (void)argv;

    char drv[1024];
    char pci[1024];
    memset(drv, 0, sizeof(drv));
    memset(pci, 0, sizeof(pci));

    long d_ok = os_control(OS_CMD_DRIVER_LIST, (long)drv, sizeof(drv), 0);
    long p_ok = os_control(OS_CMD_PCI_LIST, (long)pci, sizeof(pci), 0);

    printf("[devmgr] Device manager online (drivers=%d, pci=%d)\n", (int)d_ok, (int)p_ok);

    for (;;) {
        int fd = open("/nova/devmgr.status", O_CREAT | O_WRONLY | 0x0200);
        if (fd >= 0) {
            if (d_ok == 0 && drv[0]) write(fd, drv, strlen(drv));
            if (p_ok == 0 && pci[0]) write(fd, pci, strlen(pci));
            close(fd);
        }
        sleep_ms(5000);
        d_ok = os_control(OS_CMD_DRIVER_LIST, (long)drv, sizeof(drv), 0);
        p_ok = os_control(OS_CMD_PCI_LIST, (long)pci, sizeof(pci), 0);
    }
    return 0;
}
