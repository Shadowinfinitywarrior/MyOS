#ifndef MYOS_SYSABI_H
#define MYOS_SYSABI_H

/* Stable structures shared by the kernel syscall layer and user libc.
 * Keep field order and widths identical on both sides. */
#include "types.h"

#define MYOS_NAME_MAX 64

/* File types and permission bits for stat. */
#define S_IFMT   0170000
#define S_IFSOCK 0140000
#define S_IFLNK  0120000
#define S_IFREG  0100000
#define S_IFBLK  0060000
#define S_IFDIR  0040000
#define S_IFCHR  0020000
#define S_IFIFO  0010000
#define S_ISUID  0004000
#define S_ISGID  0002000
#define S_ISVTX  0001000
#define S_ISREG(m)  (((m) & S_IFMT) == S_IFREG)
#define S_ISDIR(m)  (((m) & S_IFMT) == S_IFDIR)
#define S_ISCHR(m)  (((m) & S_IFMT) == S_IFCHR)
#define S_ISFIFO(m) (((m) & S_IFMT) == S_IFIFO)
#define S_ISSOCK(m) (((m) & S_IFMT) == S_IFSOCK)

struct myos_stat {
    uint32_t st_dev;
    uint32_t st_ino;
    uint32_t st_mode;
    uint32_t st_nlink;
    uint16_t st_uid;
    uint16_t st_gid;
    uint32_t st_rdev;
    uint64_t st_size;
    uint64_t st_blksize;
    uint64_t st_blocks;
    uint32_t st_atime;
    uint32_t st_mtime;
    uint32_t st_ctime;
};

/* lseek() whence values. */
#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2

/* uname() / utsname structure (ARCHITECTURE.md Section 24). */
struct myos_utsname {
    char sysname[MYOS_NAME_MAX];
    char nodename[MYOS_NAME_MAX];
    char release[MYOS_NAME_MAX];
    char version[MYOS_NAME_MAX];
    char machine[MYOS_NAME_MAX];
    char domainname[MYOS_NAME_MAX];
};

#endif
