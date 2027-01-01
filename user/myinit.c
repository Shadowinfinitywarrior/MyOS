#include "libc.h"

#define MAX_SERVICES 8

typedef struct {
    const char *path;
    pid_t pid;
} service_entry_t;

static service_entry_t services[MAX_SERVICES];
static int service_count = 0;

void spawn_daemon(const char *path) {
    printf("[myinit] Starting %s...\n", path);
    int ret = exec(path);
    if (ret < 0) {
        printf("[myinit] Failed to start %s\n", path);
    } else {
        printf("[myinit] Started %s with PID %d\n", path, ret);
        if (service_count < MAX_SERVICES) {
            services[service_count].path = path;
            services[service_count].pid = (pid_t)ret;
            service_count++;
        }
    }
}

int main(void) {
    puts("[myinit] PID 1 system daemon initialized.");

    int fd = open("/bin/installer", 0);
    if (fd >= 0) {
        printf("[myinit] /bin/installer exists (fd=%d)\n", fd);
        close(fd);
    } else {
        printf("[myinit] /bin/installer NOT FOUND\n");
    }

    spawn_daemon("/sbin/logd");
    spawn_daemon("/sbin/devmgr");
    spawn_daemon("/sbin/mountd");
    spawn_daemon("/sbin/netmgr");
    spawn_daemon("/sbin/audiosrv");
    spawn_daemon("/sbin/powersrv");

    while (1) {
        int status;
        pid_t pid = wait(-1, &status);
        if (pid > 0) {
            printf("[myinit] Process %d exited with status %d\n", pid, status);
            for (int i = 0; i < service_count; i++) {
                if (services[i].pid == pid) {
                    printf("[myinit] Restarting failed service %s...\n", services[i].path);
                    int nret = exec(services[i].path);
                    services[i].pid = (nret > 0) ? (pid_t)nret : -1;
                    break;
                }
            }
        } else {
            sleep_ms(100);
        }
    }
    return 0;
}
