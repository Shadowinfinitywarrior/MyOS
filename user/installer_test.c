#include "libc.h"

int main(void) {
    printf("[INSTALLER_TEST] Testing installer (no args - should show usage)\n");
    
    int pid = fork();
    if (pid == 0) {
        exec("/bin/installer");
        printf("[INSTALLER_TEST] exec failed\n");
        return 1;
    } else if (pid > 0) {
        int status;
        wait(pid, &status);
        printf("[INSTALLER_TEST] installer exited with status %d\n", status);
    } else {
        printf("[INSTALLER_TEST] fork failed\n");
        return 1;
    }
    
    printf("[INSTALLER_TEST] Test complete\n");
    return 0;
}
