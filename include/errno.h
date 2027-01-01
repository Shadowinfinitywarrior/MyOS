#ifndef ERRNO_H
#define ERRNO_H

extern int errno;

#define EPERM    1
#define ENOENT   2
#define ESRCH    3
#define EINTR    4
#define EIO      5
#define ENXIO    6
#define E2BIG    7
#define ENOEXEC  8
#define EBADF    9
#define ECHILD  10
#define EAGAIN  11
#define ENOMEM  12
#define EACCES  13
#define EFAULT  14
#define EBUSY   16
#define EEXIST  17
#define EXDEV   18
#define ENODEV  19
#define ENOTDIR 20
#define EISDIR  21
#define EINVAL  22
#define ENFILE  23
#define EMFILE  24
#define ENOTTY  25
#define EFBIG   27
#define ENOSPC  28
#define ESPIPE  29
#define EROFS   30
#define EMLINK  31
#define EPIPE   32
#define EDOM    33
#define ERANGE  34
#ifndef ENOSYS
#define ENOSYS      38
#endif
#define ENOTEMPTY   39
#define EOVERFLOW   75
#define ENOTSUP     95
#define ETIMEDOUT   110
#define ECONNREFUSED 111
#define EWOULDBLOCK EAGAIN

/* Kernel pointer-encoded error helpers (-MAX_ERRNO .. -1). */
#define MAX_ERRNO 4095
#define IS_ERR_VALUE(x) ((unsigned long)(void *)(x) >= (unsigned long)(-MAX_ERRNO))

static inline void *ERR_PTR(long error) {
    return (void *)(unsigned long)error;
}

static inline long PTR_ERR(const void *ptr) {
    return (long)(unsigned long)ptr;
}

static inline int IS_ERR(const void *ptr) {
    return IS_ERR_VALUE(ptr);
}

#endif