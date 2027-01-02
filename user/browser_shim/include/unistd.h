#ifndef _SHIM_UNISTD_H
#define _SHIM_UNISTD_H
#include <sys/types.h>
int read(int fd, void *buf, size_t count);
int write(int fd, const void *buf, size_t count);
int close(int fd);
pid_t getpid(void);
int unlink(const char *path);
#endif
