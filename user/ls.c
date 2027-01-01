#include "libc.h"
#pragma GCC diagnostic ignored "-Wint-to-pointer-cast"
#pragma GCC diagnostic ignored "-Wpointer-to-int-cast"

int main(int argc, char **argv) {
    /* ls [path] - list directory contents */
    const char *path = "/";
    if (argc > 1 && argv[1] && argv[1][0] != '\0') path = argv[1];

    int fd = open(path, 0);  /* O_RDONLY = 0 */
    if (fd < 0) {
        printf("ls: cannot open '%s': No such file or directory\n", path);
        return 1;
    }

    char name[256];
    int index = 0;
    while (1) {
        int n = readdir(fd, index, name);
        if (n <= 0) break;
        name[n] = '\0';
        printf("  %s\n", name);
        index++;
    }
    close(fd);
    return 0;
}