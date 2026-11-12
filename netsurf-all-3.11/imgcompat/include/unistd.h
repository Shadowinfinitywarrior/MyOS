/* Freestanding stand-in for <unistd.h>. Only the prototypes the vendored
 * netsurf sources actually call are declared; the kernel provides none of
 * these file-descriptor services, so any caller outside the ported code
 * would fail to link (see nscompat/NSPORT_NOTES.md). */
#ifndef IMGCOMPAT_UNISTD_H
#define IMGCOMPAT_UNISTD_H

#include <stddef.h>
#include <sys/types.h>

#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2

ssize_t read(int fd, void *buf, size_t count);
ssize_t write(int fd, const void *buf, size_t count);
off_t   lseek(int fd, off_t offset, int whence);
ssize_t pread(int fd, void *buf, size_t count, off_t offset);
ssize_t pwrite(int fd, const void *buf, size_t count, off_t offset);

#endif
