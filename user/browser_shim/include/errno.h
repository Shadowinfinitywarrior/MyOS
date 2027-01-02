#ifndef _SHIM_ERRNO_H
#define _SHIM_ERRNO_H
extern int errno;
#define EPERM   1
#define ENOENT  2
#define ESRCH   3
#define EINTR   4
#define EIO     5
#define EBADF   9
#define ECHILD  10
#define EAGAIN  11
#define ENOMEM  12
#define EACCES  13
#define EFAULT  14
#define EEXIST  17
#define EINVAL  22
#define ERANGE  34
#define ENOSYS  38
#define ETIMEDOUT 110
#endif
