#include "../include/types.h"
#include "libc.h"

#define SYS_IPC_PORT_CREATE 70
#define SYS_IPC_PORT_RECV   73
#define OS_CMD_PLAY_SOUND   23

int main(int argc, char **argv) {
    (void)argc;
    (void)argv;

    long port = _syscall(SYS_IPC_PORT_CREATE, (long)"audiosrv", 0, 0, 0, 0, 0);
    printf("[audiosrv] Audio service online (ipc_port=%d)\n", (int)port);

    uint8_t msg[320];
    for (;;) {
        if (port >= 0) {
            long r = _syscall(SYS_IPC_PORT_RECV, port, (long)msg, 0, 0, 0, 0);
            if (r == 0) {
                os_control(OS_CMD_PLAY_SOUND, 440, 100, 0);
            }
        }
        sleep_ms(200);
    }
    return 0;
}
