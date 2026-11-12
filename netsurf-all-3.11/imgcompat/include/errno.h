/* Freestanding stand-in for <errno.h>. There is no errno in the kernel, so
 * only the constants the vendored sources compare against are provided. */
#ifndef IMGCOMPAT_ERRNO_H
#define IMGCOMPAT_ERRNO_H

#define EPERM   1
#define ENOENT  2
#define EINTR   4
#define EIO     5
#define ENOMEM 12
#define EACCES 13
#define EFAULT 14
#define EBUSY  16
#define EEXIST 17
#define EINVAL 22
#define ENOSPC 28
#define ESPIPE 29
#define ENOSYS 38

#endif
