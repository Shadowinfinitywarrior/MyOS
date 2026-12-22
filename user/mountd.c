#include "../include/types.h"
#include "libc.h"

int main(int argc, char **argv) {
    (void)argc;
    (void)argv;
    printf("[mountd] Mount daemon started (stub)\n");
    for(;;) {
        yield();
    }
    return 0;
}