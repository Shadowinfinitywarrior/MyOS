#ifndef SYSCALL_H
#define SYSCALL_H

#include "../include/types.h"
#include "../include/system.h"

/* System call numbers */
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
#define SYS_REBOOT        29
#define SYS_SHUTDOWN      30
#define SYS_MEMINFO       31
#define SYS_READDIR       32
#define SYS_LSEEK         33
#define SYS_SHUTDOWN_SOCK 117  /* socket shutdown */
#define SYS_GUI_CREATE_SURFACE 40
#define SYS_GUI_BLIT_SURFACE   41
#define SYS_GUI_INVALIDATE     42
#define SYS_GUI_GET_FB_INFO    43

/* Extended GUI syscalls for window management (Phase 4: Java/GraalVM) */
#define SYS_GUI_INIT                  50
#define SYS_GUI_CREATE_WINDOW         51
#define SYS_GUI_DESTROY_WINDOW        52
#define SYS_GUI_RENDER_FRAME          53
#define SYS_GUI_SET_FRAMEBUFFER       54
#define SYS_GUI_WINDOW_COUNT          55
/* SYS_GUI_GET_WINDOW REMOVED - violated FFI invariant 4 (returned raw kernel pointer) */
#define SYS_GUI_PUSH_KEY_EVENT        57
#define SYS_GUI_PUSH_MOUSE_EVENT      58
#define SYS_GUI_FOCUS_WINDOW          59
#define SYS_GUI_SET_WINDOW_TITLE      60
#define SYS_GUI_GET_WINDOW_RECT       61
#define SYS_GUI_SET_WINDOW_RECT       62
#define SYS_OS_CONTROL                65

/* OS control command opcodes for SYS_OS_CONTROL */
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

typedef struct {
    char    src[128];
    char    dst[128];
    int32_t format; /* ARCHIVE_FMT_* or 0=compress, 1=decompress for RLE */
} os_archive_req_t;

/* IPC/MYDP syscalls for cross-language integration */
#define SYS_IPC_PORT_CREATE       70
#define SYS_IPC_PORT_DESTROY      71
#define SYS_IPC_PORT_SEND         72
#define SYS_IPC_PORT_RECV         73
#define SYS_IPC_PORT_FIND         74
#define SYS_IPC_CAP_GRANT         75
#define SYS_IPC_CAP_REVOKE        76
#define SYS_IPC_SHM_CREATE        77
#define SYS_IPC_SHM_ATTACH        78
#define SYS_IPC_SHM_DETACH        79
#define SYS_IPC_SHM_DESTROY       80
#define SYS_IPC_EVENT_SUBSCRIBE   81
#define SYS_IPC_EVENT_PUBLISH     82

/* MYDP protocol syscalls */
#define SYS_MYDP_CREATE_SURFACE   90
#define SYS_MYDP_ATTACH_BUFFER    91
#define SYS_MYDP_COMMIT           92
#define SYS_MYDP_DAMAGE           93
#define SYS_MYDP_CLOSE_SURFACE    94
#define SYS_MYDP_GET_FB_INFO      95

/* Signal handling syscalls */
#define SYS_SIGACTION      100
#define SYS_SIGRETURN      101
#define SYS_SIGPROCMASK    102

/* User-space file operations */
#define SYS_FILE_READ       115
#define SYS_FILE_WRITE      116
#define SYS_FILE_CREATE     117
#define SYS_FILE_DELETE     118
#define SYS_FILE_LIST       119
#define SYS_FILE_INFO       120
#define SYS_DMESG           121

/* Professional ABI Versioning & Extended Subsystems */
#define ABI_VERSION_MAJOR 1
#define ABI_VERSION_MINOR 0
#define ABI_VERSION_PATCH 0

#define SYS_ABI_VERSION    103
#define SYS_GETRANDOM      104
#define SYS_SOCKET         105
#define SYS_BIND           106
#define SYS_LISTEN         107
#define SYS_ACCEPT         108
#define SYS_CONNECT        109
#define SYS_POLL           110
#define SYS_DNS_RESOLVE    111
#define SYS_DLOPEN         112
#define SYS_DLSYM          113
#define SYS_DLCLOSE        114

/* Section D: processes, scheduling, signals, threads, sync, limits (150-177).
 * SYS_SIGACTION (100), SYS_SIGPROCMASK (102) and SYS_SIGRETURN (101) already
 * exist and are reused. */
#define SYS_NICE           150
#define SYS_GETPRIORITY    151
#define SYS_SETPRIORITY    152
#define SYS_SIGSUSPEND     153
#define SYS_SIGTIMEDWAIT   154
#define SYS_SETPGID        155
#define SYS_GETPGRP        156
#define SYS_SETSID         157
#define SYS_GETSID         158
#define SYS_KILLPG         159
#define SYS_WAITPID        160
#define SYS_CLONE          161   /* thread creation */
#define SYS_SET_TLS        162
#define SYS_SEM_INIT       163
#define SYS_SEM_WAIT       164
#define SYS_SEM_POST       165
#define SYS_SEM_DESTROY    166
#define SYS_COND_INIT      167
#define SYS_COND_WAIT      168
#define SYS_COND_SIGNAL    169
#define SYS_COND_BROADCAST 170
#define SYS_FUTEX          171   /* futex(wait/wake) */
#define SYS_GETRLIMIT      172
#define SYS_SETRLIMIT      173
#define SYS_SCHED_SETAFFINITY 174
#define SYS_SCHED_GETAFFINITY 175
#define SYS_SET_THREAD_AREA  176  /* set FS base (TLS) */
#define SYS_CPUTIME        177   /* D10 accounting readout */
#define SYS_GETUID         178
#define SYS_SETUID         179
#define SYS_GETGID         180
#define SYS_SETGID         181
#define SYS_GETEUID        182
#define SYS_GETEGID        183
#define SYS_ELEVATE        184
#define SYS_SANDBOX        185
#define SYS_PERM_REQUEST   186

/* Real-time scheduling syscalls (187-200) */
#define SYS_SCHED_SETSCHEDULER  187
#define SYS_SCHED_GETHSCHEDULER 188
#define SYS_SCHED_SETATTRIBUTES 189
#define SYS_SCHED_GETATTRIBUTES 190
#define SYS_TIMER_CREATE        191
#define SYS_TIMER_SETTIME       192
#define SYS_TIMER_GETTIME       193
#define SYS_TIMER_DELETE        194
#define SYS_RT_PRIORITY_SET     195
#define SYS_RT_PRIORITY_GET     196
#define SYS_DEADLINE_INIT       197
#define SYS_DEADLINE_CHECK      198

#define SANDBOX_CAP_FS     (1U << 0)
#define SANDBOX_CAP_NET    (1U << 1)
#define SANDBOX_CAP_AUDIO  (1U << 2)
#define SANDBOX_CAP_CAM    (1U << 3)
#define SANDBOX_CAP_LOC    (1U << 4)
#define SANDBOX_CAP_PROC   (1U << 5)
#define SANDBOX_CAP_ALL    0xFFFFFFFFU

#define NUM_SYSCALLS 256

/* errno values (kernel side) — mirrored in user/libc.h */
#define EPERM   1
#define ENOENT  2
#define ESRCH   3
#define EBADF   9
#define ECHILD  10
#define EAGAIN  11
#define EFAULT  14
#define EINVAL  22
#define ENOSYS  38
#define EHOSTUNREACH  119
#define ENETUNREACH  120
#define ENOMEM       12

void syscall_init(void);
void syscall_dispatch(registers_t *regs);
extern registers_t *g_current_regs;

#endif

