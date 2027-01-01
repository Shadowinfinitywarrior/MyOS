#include "libc.h"

int main(void) {
    char buf[8192];
    int ret = dmesg(buf, sizeof(buf) - 1);
    if (ret < 0) {
        printf("dmesg: failed to read kernel log (err=%d)\n", ret);
        return 1;
    }
    buf[ret] = '\0';
    puts(buf);
    return 0;
}
