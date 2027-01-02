#ifndef USER_LIBC_H
#define USER_LIBC_H
#include "../include/system.h"

/* errno values (user side) — must match kernel/syscall.h */
#define EPERM   1
#define ENOENT  2
#define ESRCH   3
#define EBADF   9
#define ECHILD  10
#define EAGAIN  11
#define EFAULT  14
#define EINVAL  22
#define ENOSYS  38

extern int errno;

/* System call numbers (must match kernel) */
#define SYS_EXIT     1
#define SYS_FORK     2
#define SYS_READ     3
#define SYS_WRITE    4
#define SYS_OPEN     5
#define SYS_CLOSE    6
#define SYS_WAIT     7
#define SYS_EXEC     8
#define SYS_GETPID   9
#define SYS_SLEEP    10
#define SYS_YIELD    11
#define SYS_KILL     12
#define SYS_BRK      13
#define SYS_MMAP     14
#define SYS_MUNMAP   15
#define SYS_MPROTECT 16
#define SYS_GETCWD   17
#define SYS_CHDIR    18
#define SYS_MKDIR    19
#define SYS_UNLINK   20
#define SYS_SHMGET   21
#define SYS_SHMCTL   22
#define SYS_TIME     23
#define SYS_GETCHAR  24
#define SYS_PUTCHAR  25
#define SYS_PS       26
#define SYS_UPTIME   27
#define SYS_EXECVE   28
#define SYS_REBOOT   29
#define SYS_SHUTDOWN 30
#define SYS_MEMINFO  31
#define SYS_READDIR  32
#define SYS_LSEEK    33
#define SYS_DMESG    121
#define SYS_GUI_CREATE_SURFACE 40
#define SYS_GUI_BLIT_SURFACE   41
#define SYS_GUI_INVALIDATE     42
#define SYS_GUI_GET_FB_INFO    43
#define SYS_OS_CONTROL         65

/* OS control command opcodes */
#define OS_CMD_AUTH_LOGIN     1
#define OS_CMD_AUTH_ADD_USER  2
#define OS_CMD_AUTH_PASSWD    3
#define OS_CMD_AUTH_WHOAMI    4
#define OS_CMD_AUTH_USERS     5
#define OS_CMD_AUTH_LOCK      6
#define OS_CMD_AUTH_LOGOUT    7
#define OS_CMD_WM_LIST        10
#define OS_CMD_WM_CLOSE       11
#define OS_CMD_WM_FOCUS       12
#define OS_CMD_WM_TILE        13
#define OS_CMD_APP_LAUNCH     14
#define OS_CMD_SET_THEME      15
#define OS_CMD_SET_MOUSE      16
#define OS_CMD_GET_MOUSE      17
#define OS_CMD_SET_DPI        18
#define OS_CMD_GET_DPI        19
#define OS_CMD_STORAGE_INFO   20
#define OS_CMD_STORAGE_SYNC   21
#define OS_CMD_PORTABLE_LIST  22
#define OS_CMD_PLAY_SOUND     23
#define OS_CMD_DRIVER_LIST    24
#define OS_CMD_PCI_LIST       25
#define OS_CMD_POWER_STATUS   26
#define OS_CMD_POWER_STANDBY  27
#define OS_CMD_POWER_CHARGING 28
#define OS_CMD_NET_STATUS     29
#define OS_CMD_NET_WIFI       30
#define OS_CMD_NET_BT         31
#define OS_CMD_NET_ETH        32
#define OS_CMD_GET_TIME       33
#define OS_CMD_PKG_INSTALL    40
#define OS_CMD_PKG_REMOVE     41
#define OS_CMD_PKG_UPDATE     42
#define OS_CMD_PKG_LIST       43
#define OS_CMD_PKG_SHOW       44
#define OS_CMD_PKG_STATUS     45
#define OS_CMD_PKG_INSTALL_FILE 46
#define OS_CMD_NOVAFS_STATUS  47
#define OS_CMD_NOVAFS_FSCK    48
#define OS_CMD_TTY_SIZE       49
#define OS_CMD_DNS_SERVER     50
#define OS_CMD_ARCHIVE_LIST   51
#define OS_CMD_ARCHIVE_EXTRACT 52
#define OS_CMD_ARCHIVE_CREATE 53
#define OS_CMD_ARCHIVE_GZIP   54
#define OS_CMD_ARCHIVE_GUNZIP 55
#define OS_CMD_ARCHIVE_RLE    56
#define OS_CMD_SERVER_STATUS   60  /* a1=char* out_buf, a2=len -> formats server/svc/httpd status */
#define OS_CMD_SERVER_SVC_CTL  61  /* a1=const char* name, a2=op (0=status,1=start,2=stop,3=restart), a3=char* out_buf */
#define OS_CMD_SERVER_MODE     62  /* a1=-1 get / 0 off / 1 on -> returns 0/1 */
#define OS_CMD_HTTPD_CTL       63  /* a1=op (0=status,1=start,2=stop,3=port), a2=port, a3=char* out_buf */
#define OS_CMD_NET_LISTENERS   64  /* a1=char* out_buf, a2=len -> ss/netstat output */
#define OS_CMD_NET_PING        65  /* a1=uint32_t ip_be, a2=uint32_t* rtt_ms_out -> 0 ok, <0 err */
#define OS_CMD_NET_HTTP_GET    66  /* a1=const char* url, a2=char* out_buf, a3=len -> bytes or <0 */
#define OS_CMD_SYS_TOP         67  /* a1=char* out_buf, a2=len -> top snapshot */
#define OS_CMD_SYS_STAT        68  /* a1=const char* path, a2=char* out_buf, a3=len -> stat output */
#define OS_CMD_SYS_DF          69  /* a1=char* out_buf, a2=len -> df output */
#define OS_CMD_SYS_MEMINFO_STR 70  /* a1=char* out_buf, a2=len -> free output */
#define OS_CMD_SYS_3DINFO      71  /* a1=char* out_buf, a2=len -> 3dinfo output */
#define OS_CMD_INSTALLER_UNLOCK 72 /* a1=const char* dev_name -> explicit YES-confirmed single-target unlock */
#define OS_CMD_FW               73 /* a1=op(0=status,1=allow,2=deny), a2=(proto<<16)|port, a3=out_buf */

#define ARCHIVE_FMT_UNKNOWN 0
#define ARCHIVE_FMT_GZ      1
#define ARCHIVE_FMT_TAR     2
#define ARCHIVE_FMT_TAR_GZ  3
#define ARCHIVE_FMT_ZIP     4
#define ARCHIVE_FMT_RLE     5

typedef struct {
    char    src[128];
    char    dst[128];
    int32_t format; /* ARCHIVE_FMT_* or 0=compress, 1=decompress for RLE */
} os_archive_req_t;

/* Signal handling syscalls */
#define SYS_SIGACTION      100
#define SYS_SIGRETURN      101
#define SYS_SIGPROCMASK    102
#define SYS_GETRANDOM      104
#define SYS_DNS_RESOLVE    111
#define SYS_GETUID         178
#define SYS_SETUID         179
#define SYS_GETGID         180
#define SYS_SETGID         181
#define SYS_GETEUID        182
#define SYS_GETEGID        183
#define SYS_ELEVATE        184
#define SYS_SANDBOX        185
#define SYS_PERM_REQUEST   186

#define SANDBOX_CAP_FS     (1U << 0)
#define SANDBOX_CAP_NET    (1U << 1)
#define SANDBOX_CAP_AUDIO  (1U << 2)
#define SANDBOX_CAP_CAM    (1U << 3)
#define SANDBOX_CAP_LOC    (1U << 4)
#define SANDBOX_CAP_PROC   (1U << 5)

/* Syscall wrapper (SYSCALL instruction, SysV argument slots).
 * Returns -1 and sets errno on negative-errno results. */
long _syscall(long num, long a1, long a2, long a3, long a4, long a5, long a6);
long os_control(long cmd, long a1, long a2, long a3);

/* Standard functions */
void exit(int code);
pid_t fork(void);
pid_t exec(const char *path);
pid_t execv(const char *path, char *const argv[]);
pid_t execve(const char *path, char *const argv[], char *const envp[]);
pid_t wait(pid_t pid, int *status);
int kill(pid_t pid, int sig);
pid_t getpid(void);
ssize_t getrandom(void *buf, size_t len, unsigned int flags);
uint32_t getuid(void);
int setuid(uint32_t uid);
uint32_t getgid(void);
int setgid(uint32_t gid);
uint32_t geteuid(void);
uint32_t getegid(void);
int elevate_admin(const char *username, const char *password);
int sandbox_enter(uint32_t caps);
int perm_request_res(const char *app, uint32_t resource);
void ps(void);
int uptime(void);
int reboot(void);
int shutdown(void);
void meminfo(void);
int readdir(int fd, int index, char *name_buf);
int read(int fd, void *buf, size_t count);
int write(int fd, const void *buf, size_t count);
int open(const char *path, int flags);
int close(int fd);

/* Directory operations (syscall numbers SYS_GETCWD/SYS_CHDIR/SYS_MKDIR/SYS_UNLINK) */
int getcwd(char *buf, size_t size);
int chdir(const char *path);
int mkdir(const char *path, int mode);
int unlink(const char *path);
void sleep_ms(unsigned int ms);
void yield(void);
void putchar(char c);
char getchar(void);

/* Kernel log (dmesg) */
int dmesg(char *buf, size_t len);

/* Memory mapping */
void *mmap(void *addr, size_t length, int prot, int flags, int fd, off_t offset);
int munmap(void *addr, size_t length);
int mprotect(void *addr, size_t length, int prot);

/* Shared memory */
#define SHM_RDONLY 0x01
#define SHM_RND    0x02
int shmget(const char *name, size_t size, int flags);
int shmctl(int fd, int cmd, void *arg);

/* Signal handling - types and constants from kernel types.h */
#define SIGHUP     1
#define SIGINT     2
#define SIGQUIT    3
#define SIGILL     4
#define SIGTRAP    5
#define SIGABRT    6
#define SIGBUS     7
#define SIGFPE     8
#define SIGKILL    9
#define SIGUSR1    10
#define SIGSEGV    11
#define SIGUSR2    12
#define SIGPIPE    13
#define SIGALRM    14
#define SIGTERM    15
#define SIGCHLD    17
#define SIGCONT    18
#define SIGSTOP    19

#define NSIGNALS   32

#define SIG_DFL    ((void *)0)
#define SIG_IGN    ((void *)1)

#define SA_NOCLDSTOP  0x00000001
#define SA_NOCLDWAIT  0x00000002
#define SA_SIGINFO    0x00000004
#define SA_ONSTACK    0x00000008
#define SA_RESTART    0x00000010
#define SA_NODEFER    0x00000020
#define SA_RESETHAND  0x00000040
#define SA_NOMASK     SA_NODEFER
#define SA_ONESHOT    SA_RESETHAND

#define SIG_BLOCK     0
#define SIG_UNBLOCK   1
#define SIG_SETMASK   2

typedef void (*sighandler_t)(int);

/* siginfo_t, sigaction structures defined in kernel types.h */
typedef void (*sigaction_handler_t)(int, siginfo_t *, void *);

int sigaction(int signum, const struct sigaction *act, struct sigaction *oldact);
int sigprocmask(int how, const uint32_t *set, uint32_t *oldset);

/* String functions (self-contained) */
size_t strlen(const char *s);
int strcmp(const char *s1, const char *s2);
int strncmp(const char *s1, const char *s2, size_t n);
char *strcpy(char *dest, const char *src);
char *strncpy(char *dest, const char *src, size_t n);
char *strcat(char *dest, const char *src);
char *strchr(const char *s, int c);
char *strstr(const char *haystack, const char *needle);
void *memset(void *s, int c, size_t n);
void *memcpy(void *dest, const void *src, size_t n);
void *memmove(void *dest, const void *src, size_t n);
int memcmp(const void *s1, const void *s2, size_t n);

/* Memory allocation */
void *malloc(size_t size);
void free(void *ptr);
void *calloc(size_t nmemb, size_t size);
void *realloc(void *ptr, size_t size);

/* Formatted input */
int sscanf(const char *str, const char *format, ...);

/* Open flags */
#define O_RDONLY    0x0000
#define O_WRONLY    0x0001
#define O_RDWR      0x0002
#define O_CREAT     0x0040
#define O_TRUNC     0x0200
#define O_APPEND    0x0400

/* lseek whence values */
#define SEEK_SET    0
#define SEEK_CUR    1
#define SEEK_END    2

/* off_t type for lseek */
typedef int64_t off_t;

/* lseek */
off_t lseek(int fd, off_t offset, int whence);

/* I/O helpers */
void puts(const char *s);
void print_int(int n);
void print_hex(unsigned int n);
void printf_simple(const char *fmt, ...);
int printf(const char *fmt, ...);
int snprintf(char *str, size_t size, const char *format, ...);

/* Userspace threading (over SYS_CLONE) */
typedef struct {
    int tid;
    volatile int done;
    void *(*start)(void *);
    void *arg;
    void *ret;
    uint8_t *stack;
} pthread_t;

int pthread_create(pthread_t *thread, const void *attr,
                   void *(*start_routine)(void *), void *arg);
int pthread_join(pthread_t *thread, void **retval);

/* Time zones and locales */
#define LC_ALL 0
const char *setlocale(int category, const char *locale);
void tz_set(int offset_minutes, const char *name);
int  tz_get_offset(void);
const char *tz_get_name(void);

#endif