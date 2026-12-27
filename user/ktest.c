#include "libc.h"

#define SYS_MMAP_NUM         14
#define SYS_MUNMAP_NUM       15
#define SYS_SHMGET_NUM       21
#define SYS_SHMCTL_NUM       22
#define SYS_OS_CONTROL_NUM   65
#define OS_CMD_AUTH_LOGIN_NUM 1
#define SYS_IPC_PORT_CREATE  70
#define SYS_IPC_PORT_DESTROY 71
#define SYS_IPC_PORT_SEND    72
#define SYS_IPC_PORT_RECV    73
#define SYS_IPC_PORT_FIND    74
#define SYS_ABI_VERSION_NUM  103
#define SYS_GETRANDOM_NUM    104
#define SYS_SOCKET_NUM       105

#define PROT_READ   0x1
#define PROT_WRITE  0x2
#define MAP_SHARED  0x01
#define MAP_PRIVATE 0x02
#define MAP_ANON    0x20

int main(void) {
    int fails = 0;

    /* 1. Stable, versioned syscall ABI */
    long ver = _syscall(SYS_ABI_VERSION_NUM, 0, 0, 0, 0, 0, 0);
    printf_simple("ktest: abi_version=0x%x\n", (unsigned int)ver);
    if (ver != 0x010000) fails++;

    /* 2. User pointer validation (kernel pointer rejected with < 0) */
    long bad = _syscall(SYS_GETRANDOM_NUM, 0x100000L, 16, 0, 0, 0, 0);
    printf_simple("ktest: bad_ptr_ret=%d\n", (int)bad);
    if (bad >= 0) fails++;

    uint8_t rnd[16];
    memset(rnd, 0, sizeof(rnd));
    long good = _syscall(SYS_GETRANDOM_NUM, (long)rnd, 16, 0, 0, 0, 0);
    int nonzero = 0;
    for (int i = 0; i < 16; i++) if (rnd[i]) nonzero++;
    printf_simple("ktest: getrandom_ret=%d nonzero=%d\n", (int)good, nonzero);
    if (good != 16 || nonzero == 0) fails++;

    /* 3. Anonymous mmap + demand paging + munmap */
    long maddr = _syscall(SYS_MMAP_NUM, 0, 4096, PROT_READ | PROT_WRITE,
                          MAP_PRIVATE | MAP_ANON, -1, 0);
    printf_simple("ktest: mmap=0x%x\n", (unsigned int)maddr);
    if (maddr <= 0) {
        fails++;
    } else {
        volatile uint32_t *p = (volatile uint32_t *)(uintptr_t)maddr;
        *p = 0xCAFEBABEU;
        if (*p != 0xCAFEBABEU) fails++;
        long uret = _syscall(SYS_MUNMAP_NUM, maddr, 4096, 0, 0, 0, 0);
        printf_simple("ktest: munmap=%d\n", (int)uret);
        if (uret != 0) fails++;
    }

    /* 4. Shared memory via shmget + mmap(MAP_SHARED) + fork() */
    long shm_fd = _syscall(SYS_SHMGET_NUM, (long)"ktest_shm", 4096, 0, 0, 0, 0);
    printf_simple("ktest: shmget fd=%d\n", (int)shm_fd);
    if (shm_fd < 0) {
        fails++;
    } else {
        long saddr = _syscall(SYS_MMAP_NUM, 0, 4096, PROT_READ | PROT_WRITE,
                              MAP_SHARED, shm_fd, 0);
        printf_simple("ktest: shm_mmap=0x%x\n", (unsigned int)saddr);
        if (saddr <= 0) {
            fails++;
        } else {
            volatile uint32_t *sp = (volatile uint32_t *)(uintptr_t)saddr;
            *sp = 0x12345678U;
            pid_t c = fork();
            if (c == 0) {
                if (*sp == 0x12345678U) *sp = 0x87654321U;
                exit(0);
            }
            if (c > 0) {
                int st = -1;
                wait(c, &st);
            } else {
                fails++;
            }
            printf_simple("ktest: shm_after_fork=0x%x\n", *sp);
            if (*sp != 0x87654321U) fails++;
            if (_syscall(SYS_MUNMAP_NUM, saddr, 4096, 0, 0, 0, 0) != 0) fails++;
        }
        if (_syscall(SYS_SHMCTL_NUM, shm_fd, 2, 0, 0, 0, 0) != 0) fails++;
    }

    /* 5. File-backed mmap of /bin/hello (verify ELF magic bytes) */
    int hfd = open("/bin/hello", 0);
    printf_simple("ktest: open /bin/hello=%d\n", hfd);
    if (hfd < 0) {
        fails++;
    } else {
        long faddr = _syscall(SYS_MMAP_NUM, 0, 4096, PROT_READ, MAP_PRIVATE, hfd, 0);
        printf_simple("ktest: file_mmap=0x%x\n", (unsigned int)faddr);
        if (faddr <= 0) {
            fails++;
        } else {
            const uint8_t *elf = (const uint8_t *)(uintptr_t)faddr;
            printf_simple("ktest: file_magic=%x %c%c%c\n",
                          elf[0], elf[1], elf[2], elf[3]);
            if (elf[0] != 0x7F || elf[1] != 'E' || elf[2] != 'L' || elf[3] != 'F') {
                fails++;
            }
            if (_syscall(SYS_MUNMAP_NUM, faddr, 4096, 0, 0, 0, 0) != 0) fails++;
        }
        close(hfd);
    }

    /* 6. File descriptors: open, lseek, read, close, invalid fd */
    int badfd = open("/does_not_exist_12345", 0);
    if (badfd >= 0) fails++;
    int rfd = open("/bin/hello", 0);
    if (rfd < 0) {
        fails++;
    } else {
        uint8_t hdr[4] = {0};
        if (lseek(rfd, 1, 0 /* SEEK_SET */) != 1) fails++;
        if (read(rfd, hdr, 3) != 3) fails++;
        printf_simple("ktest: fd_lseek_read=%c%c%c\n", hdr[0], hdr[1], hdr[2]);
        if (hdr[0] != 'E' || hdr[1] != 'L' || hdr[2] != 'F') fails++;
        if (close(rfd) != 0) fails++;
        if (read(rfd, hdr, 1) >= 0) fails++; /* closed fd must fail */
    }

    /* 7. IPC message passing across fork() */
    struct {
        int      type;
        uint32_t len;
        uint32_t flags;
        uint64_t seq;
        pid_t    sender_pid;
        uint8_t  data[256];
    } msg_tx, msg_rx;

    long port = _syscall(SYS_IPC_PORT_CREATE, (long)"ktest_port", 0, 0, 0, 0, 0);
    printf_simple("ktest: ipc_port=%d\n", (int)port);
    if (port < 0) {
        fails++;
    } else {
        long p2 = _syscall(SYS_IPC_PORT_FIND, (long)"ktest_port", 0, 0, 0, 0, 0);
        memset(&msg_tx, 0, sizeof(msg_tx));
        msg_tx.type = 1;
        msg_tx.len = 4;
        memcpy(msg_tx.data, "ping", 4);
        long sret = _syscall(SYS_IPC_PORT_SEND, p2, (long)&msg_tx, 0, 0, 0, 0);
        memset(&msg_rx, 0, sizeof(msg_rx));
        long rret = _syscall(SYS_IPC_PORT_RECV, port, (long)&msg_rx, 0, 0, 0, 0);
        printf_simple("ktest: ipc_send=%d recv=%d data=%c%c%c%c\n",
                      (int)sret, (int)rret, msg_rx.data[0], msg_rx.data[1],
                      msg_rx.data[2], msg_rx.data[3]);
        if (sret != 0 || rret != 0 || memcmp(msg_rx.data, "ping", 4) != 0) fails++;
        if (_syscall(SYS_IPC_PORT_DESTROY, port, 0, 0, 0, 0, 0) != 0) fails++;
    }

    /* 8. Local socket creation (AF_UNIX=1, SOCK_STREAM=1) */
    long sfd = _syscall(SYS_SOCKET_NUM, 1, 1, 0, 0, 0, 0);
    printf_simple("ktest: unix_socket=%d\n", (int)sfd);
    if (sfd < 0) fails++;

    /* 9. Real-time clock (/dev/rtc) */
    int rtc_fd = open("/dev/rtc", 0);
    if (rtc_fd < 0) {
        fails++;
    } else {
        char rtcbuf[32];
        memset(rtcbuf, 0, sizeof(rtcbuf));
        int rn = read(rtc_fd, rtcbuf, sizeof(rtcbuf) - 1);
        close(rtc_fd);
        printf_simple("ktest: rtc=%s", rtcbuf);
        if (rn < 19 || rtcbuf[4] != '-' || rtcbuf[7] != '-') fails++;
    }

    /* 10. Users/groups, syscall permissions, elevation, sandbox, getrandom */
    {
        uint8_t rnd1[16], rnd2[16];
        memset(rnd1, 0, sizeof(rnd1));
        memset(rnd2, 0, sizeof(rnd2));
        if (getrandom(rnd1, sizeof(rnd1), 0) != 16 ||
            getrandom(rnd2, sizeof(rnd2), 0) != 16 ||
            memcmp(rnd1, rnd2, sizeof(rnd1)) == 0) {
            fails++;
        }

        pid_t sp = fork();
        if (sp == 0) {
            int cf = 0;
            if (setgid(1000) != 0 || setuid(1000) != 0) cf++;
            if (getuid() != 1000 || geteuid() != 1000 ||
                getgid() != 1000 || getegid() != 1000) cf++;
            /* Non-root cannot setuid(0) or kill root PID 1 */
            if (setuid(0) == 0) cf++;
            if (kill(1, 0) == 0) cf++;
            /* Wrong password fails elevation; valid password restores euid=0 */
            if (elevate_admin("myos", "badpass") == 0) cf++;
            if (elevate_admin("myos", "myos") != 0) cf++;
            if (geteuid() != 0) cf++;
            /* Sandbox drops NET cap and blocks socket() */
            sandbox_enter(SANDBOX_CAP_FS);
            if (_syscall(SYS_SOCKET_NUM, 1, 1, 0, 0, 0, 0) >= 0) cf++;
            exit(cf);
        } else if (sp > 0) {
            int sst = 1;
            wait(sp, &sst);
            printf_simple("ktest: sec_status=%d\n", sst);
            if (sst != 0) fails++;
        } else {
            fails++;
        }
    }

    /* 11. Password hashing & login rate limit (5 bad attempts -> lockout) */
    for (int i = 0; i < 5; i++) {
        long badl = _syscall(SYS_OS_CONTROL_NUM, OS_CMD_AUTH_LOGIN_NUM,
                             (long)"myos", (long)"wrongpass", 0, 0, 0);
        if (badl == 0) fails++;
    }
    long locked_ret = _syscall(SYS_OS_CONTROL_NUM, OS_CMD_AUTH_LOGIN_NUM,
                               (long)"myos", (long)"myos", 0, 0, 0);
    printf_simple("ktest: auth_lockout_ret=%d\n", (int)locked_ret);
    if (locked_ret == 0) fails++;

    printf_simple("ktest: done fails=%d\n", fails);
    return fails == 0 ? 0 : 1;
}
