#include "libc.h"

#define MAX_ARGS 16
#define MAX_INPUT 256
#define MAX_COMMANDS 64

/* Structure for a command entry in the table. */
typedef struct {
    const char *phrase;
    const char **aliases;
    int (*handler)(int argc, char **argv);
    const char *help;
} command_table_t;

static command_table_t table[MAX_COMMANDS];

/* Get current working directory, update global buf. */
static char g_cwd[256] = "/";

static const char *get_cwd_str(void) {
    if (getcwd(g_cwd, sizeof(g_cwd)) < 0) {
        strcpy(g_cwd, "/");
    }
    return g_cwd;
}

/* Static alias arrays - must be file-scope to avoid lifetime issues with compound literals */
static const char *aliases_no[] = { 0 };
static const char *aliases_list[] = {"list", 0};
static const char *aliases_where_pw[] = {"where", "pw", 0};
static const char *aliases_go_chdir[] = {"go", "chdir", 0};
static const char *aliases_delete_unlink[] = {"delete", "unlink", 0};
static const char *aliases_copy_clone[] = {"copy", "clone", 0};
static const char *aliases_move_rename[] = {"move", "rename", 0};
static const char *aliases_nano_vim_ed[] = {"nano", "vim", "ed", 0};
static const char *aliases_config_control[] = {"config", "control", 0};
static const char *aliases_pci_hardware[] = {"pci", "hardware", 0};
static const char *aliases_driver[] = {"driver", 0};

/* Parse a full input line into args. */
static int parse_args(char *line, char **argv) {
    int argc = 0;
    int in_single = 0, in_double = 0;

    while (*line && argc < MAX_ARGS - 1) {
        while (*line && ((*line == ' ' || *line == '\t') && !in_single && !in_double)) line++;
        if (!*line) break;

        argv[argc++] = line;

        while (*line) {
            if (!in_single && !in_double && (*line == ' ' || *line == '\t')) break;
            if (*line == '\\' && !in_single) {
                line++;
                if (*line) line++;
                continue;
            }
            if (*line == '\'' && !in_double) {
                in_single = !in_single;
                line++;
                continue;
            }
            if (*line == '"' && !in_single) {
                in_double = !in_double;
                line++;
                continue;
            }
            line++;
        }

        if (in_single) { in_single = 0; line--; }
        if (in_double) { in_double = 0; line--; }

        if (*line) {
            *line = '\0';
            line++;
        }
    }
    argv[argc] = NULL;
    return argc;
}

/* Match single-word command (no multi-word phrases). */
static int command_match(const char *input) {
    for (int i = 0; i < MAX_COMMANDS; i++) {
        if (table[i].phrase == NULL) continue;
        if (strcmp(input, table[i].phrase) == 0) {
            return i;
        }
        if (table[i].aliases) {
            for (int j = 0; table[i].aliases[j]; j++) {
                if (strcmp(input, table[i].aliases[j]) == 0) {
                    return i;
                }
            }
        }
    }
    return -1;
}

/* ---------- Command handlers ---------- */

static int cmd_help(int argc, char **argv) {
    (void)argc;
    if (argc > 1) {
        for (int i = 0; i < MAX_COMMANDS; i++) {
            if (table[i].phrase == NULL) continue;
            if (strcmp(argv[1], table[i].phrase) == 0) {
                printf("%s - %s\n", table[i].phrase, table[i].help);
                return 0;
            }
            if (table[i].aliases) {
                for (int j = 0; table[i].aliases[j]; j++) {
                    if (strcmp(argv[1], table[i].aliases[j]) == 0) {
                        printf("%s - %s\n", table[i].phrase, table[i].help);
                        return 0;
                    }
                }
            }
        }
        printf("No help for '%s'.\n", argv[1]);
    } else {
        puts("MyOS Shell Commands:");
        for (int i = 0; i < MAX_COMMANDS; i++) {
            if (table[i].phrase) {
                printf("  %-12s %s\n", table[i].phrase, table[i].help);
            }
        }
    }
    return 0;
}

static int cmd_clear(int argc, char **argv) {
    (void)argc; (void)argv;
    write(1, "\033[2J\033[H", 7);
    return 0;
}

static int cmd_ps(int argc, char **argv) {
    (void)argc; (void)argv;
    ps();
    return 0;
}

static int cmd_uptime(int argc, char **argv) {
    (void)argc; (void)argv;
    printf("Uptime: %d seconds\n", uptime());
    return 0;
}

static int cmd_exit(int argc, char **argv) {
    (void)argc; (void)argv;
    return 1;
}

static int cmd_whoami(int argc, char **argv) {
    (void)argc; (void)argv;
    char name[32];
    name[0] = '\0';
    if (os_control(OS_CMD_AUTH_WHOAMI, (long)name, sizeof(name), 0) == 0 && name[0]) {
        puts(name);
    } else {
        puts("myos");
    }
    return 0;
}

static int cmd_uname_cmd(int argc, char **argv) {
    (void)argc; (void)argv;
    puts("MyOS");
    return 0;
}

/* lspci - list PCI devices */
static int cmd_lspci(int argc, char **argv) {
    (void)argc; (void)argv;
    char out[1024];
    long n = os_control(OS_CMD_PCI_LIST, (long)out, sizeof(out), 0);
    if (n < 0 || out[0] == '\0') {
        puts("lspci: No PCI devices found");
        return 1;
    }
    puts(out);
    return 0;
}

/* drivers - list kernel drivers */
static int cmd_drivers(int argc, char **argv) {
    (void)argc; (void)argv;
    static char out[4096];
    out[0] = '\0';
    long n = os_control(OS_CMD_DRIVER_LIST, (long)out, (long)sizeof(out), 0);
    if (n == 0 || out[0] == '\0') {
        puts("drivers: No drivers registered");
        return 1;
    }
    out[sizeof(out) - 1] = '\0';
    printf("%s", out);
    return 0;
}

/* novafs - NovaFS status and control */
static int cmd_novafs(int argc, char **argv) {
    if (argc < 2) {
        /* No args: show NovaFS status */
        char out[1024];
        long n = os_control(OS_CMD_NOVAFS_STATUS, (long)out, sizeof(out), 0);
        if (n < 0 || out[0] == '\0') {
            puts("novafs: Not mounted");
            return 1;
        }
        puts(out);
        return 0;
    }
    /* novafs fsck */
    if (strcmp(argv[1], "fsck") == 0 || strcmp(argv[1], "-f") == 0) {
        int result = os_control(OS_CMD_NOVAFS_FSCK, 0, 0, 0);
        if (result < 0) {
            puts("novafs fsck: failed");
            return 1;
        }
        puts("novafs fsck: ok");
        return 0;
    }
    printf("novafs: usage: novafs [status|fsck]\n");
    return 1;
}

/* dpkg - package manager */
static int cmd_dpkg(int argc, char **argv) {
    if (argc < 2) {
        puts("Usage: dpkg [-i <file.deb> | -l | -s <pkg> | -r <pkg>]");
        return 1;
    }
    char out[1024];
    out[0] = '\0';
    if (strcmp(argv[1], "-i") == 0 || strcmp(argv[1], "--install") == 0) {
        if (argc < 3) {
            puts("dpkg: missing file argument");
            return 1;
        }
        long n = os_control(OS_CMD_PKG_INSTALL_FILE, (long)argv[2], (long)out, (long)sizeof(out));
        out[sizeof(out) - 1] = '\0';
        if (out[0] != '\0') {
            printf("%s", out);
        } else if (n < 0) {
            puts("dpkg: install failed");
        }
        if (n < 0) {
            return 1;
        }
    } else if (strcmp(argv[1], "-l") == 0 || strcmp(argv[1], "--list") == 0) {
        os_control(OS_CMD_PKG_STATUS, (long)out, (long)sizeof(out), 0);
        out[sizeof(out) - 1] = '\0';
        if (out[0] != '\0') {
            printf("%s", out);
        }
    } else if (strcmp(argv[1], "-s") == 0 || strcmp(argv[1], "--status") == 0) {
        if (argc < 3) {
            puts("dpkg: missing package name");
            return 1;
        }
        long n = os_control(OS_CMD_PKG_SHOW, (long)argv[2], (long)out, (long)sizeof(out));
        out[sizeof(out) - 1] = '\0';
        if (out[0] != '\0') {
            printf("%s", out);
        }
        if (n < 0) {
            return 1;
        }
    } else if (strcmp(argv[1], "-r") == 0 || strcmp(argv[1], "--remove") == 0) {
        if (argc < 3) {
            puts("dpkg: missing package name");
            return 1;
        }
        long n = os_control(OS_CMD_PKG_REMOVE, (long)argv[2], (long)out, (long)sizeof(out));
        out[sizeof(out) - 1] = '\0';
        if (out[0] != '\0') {
            printf("%s", out);
        }
        if (n < 0) {
            return 1;
        }
    } else {
        printf("dpkg: unknown option '%s'\n", argv[1]);
    }
    return 0;
}

static int cmd_date(int argc, char **argv) {
    (void)argc; (void)argv;
    printf("2026-12-30\n");
    return 0;
}

static int cmd_echo(int argc, char **argv) {
    int nl = 1;
    int start = 1;
    if (argc > 1 && strcmp(argv[1], "-n") == 0) {
        nl = 0;
        start = 2;
    }
    for (int i = start; i < argc; i++) {
        write(1, argv[i], strlen(argv[i]));
        if (i < argc - 1) putchar(' ');
    }
    if (nl) putchar('\n');
    return 0;
}

/* pwd - print working directory */
static int cmd_pwd(int argc, char **argv) {
    (void)argc; (void)argv;
    get_cwd_str();
    printf("%s\n", g_cwd);
    return 0;
}

/* ls [path] - list directory contents */
static int cmd_ls(int argc, char **argv) {
    const char *path = "/";
    if (argc > 1 && argv[1] && argv[1][0] != '\0') path = argv[1];

    int fd = open(path, O_RDONLY);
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

/* cd [dir] - change directory */
static int cmd_cd(int argc, char **argv) {
    const char *path;
    if (argc < 2) {
        path = "/";
    } else {
        path = argv[1];
    }
    if (chdir(path) < 0) {
        printf("cd: cannot change to '%s': No such file or directory\n", path);
        return 1;
    }
    get_cwd_str();  /* Update g_cwd cache */
    return 0;
}

/* mkdir <dir> - create directory */
static int cmd_mkdir(int argc, char **argv) {
    if (argc < 2) {
        puts("Usage: mkdir <directory>");
        return 1;
    }
    if (mkdir(argv[1], 0) < 0) {
        printf("mkdir: cannot create '%s'\n", argv[1]);
        return 1;
    }
    printf("mkdir: created '%s'\n", argv[1]);
    return 0;
}

/* touch <file> - create empty file */
static int cmd_touch(int argc, char **argv) {
    if (argc < 2) {
        puts("Usage: touch <file>");
        return 1;
    }
    int fd = open(argv[1], O_CREAT | O_WRONLY);
    if (fd < 0) {
        printf("touch: cannot create '%s'\n", argv[1]);
        return 1;
    }
    close(fd);
    return 0;
}

/* rm <file> - remove file */
static int cmd_rm(int argc, char **argv) {
    if (argc < 2) {
        puts("Usage: rm <file>");
        return 1;
    }
    if (unlink(argv[1]) < 0) {
        printf("rm: cannot remove '%s'\n", argv[1]);
        return 1;
    }
    return 0;
}

/* cat <file> - concatenate and print */
static int cmd_cat(int argc, char **argv) {
    (void)argc;
    if (argc < 2) {
        puts("Usage: cat <file>");
        return 1;
    }
    int fd = open(argv[1], O_RDONLY);
    if (fd < 0) {
        printf("cat: cannot open '%s'\n", argv[1]);
        return 1;
    }
    char buf[512];
    int n;
    while ((n = read(fd, buf, sizeof(buf))) > 0) {
        write(1, buf, n);
    }
    close(fd);
    return 0;
}

/* cp <src> <dst> - copy file */
static int cmd_cp(int argc, char **argv) {
    if (argc < 3) {
        puts("Usage: cp <src> <dst>");
        return 1;
    }
    int src = open(argv[1], O_RDONLY);
    if (src < 0) {
        printf("cp: cannot open '%s'\n", argv[1]);
        return 1;
    }
    int dst = open(argv[2], O_CREAT | O_WRONLY);
    if (dst < 0) {
        printf("cp: cannot create '%s'\n", argv[2]);
        close(src);
        return 1;
    }
    char buf[512];
    int n;
    while ((n = read(src, buf, sizeof(buf))) > 0) {
        write(dst, buf, n);
    }
    close(src);
    close(dst);
    return 0;
}

/* mv <src> <dst> - move file */
static int cmd_mv(int argc, char **argv) {
    if (argc < 3) {
        puts("Usage: mv <src> <dst>");
        return 1;
    }
    int src = open(argv[1], O_RDONLY);
    if (src < 0) {
        printf("mv: cannot open '%s'\n", argv[1]);
        return 1;
    }
    int dst = open(argv[2], O_CREAT | O_WRONLY);
    if (dst < 0) {
        printf("mv: cannot create '%s'\n", argv[2]);
        close(src);
        return 1;
    }
    char buf[512];
    int n;
    while ((n = read(src, buf, sizeof(buf))) > 0) {
        write(dst, buf, n);
    }
    close(src);
    close(dst);
    if (unlink(argv[1]) < 0) {
        printf("mv: warning: could not delete '%s'\n", argv[1]);
    }
    return 0;
}

/* df - disk space info */
static int cmd_df(int argc, char **argv) {
    (void)argc; (void)argv;
    char out[1024] = "";
    long n = os_control(OS_CMD_STORAGE_INFO, (long)out, sizeof(out), 0);
    if (n < 0) {
        puts("df: cannot read storage info");
        return 1;
    }
    printf("%s\n", out);
    return 0;
}

/* dmesg - kernel message buffer */
static int cmd_dmesg(int argc, char **argv) {
    (void)argc; (void)argv;
    char buf[2048];
    int n = dmesg(buf, sizeof(buf));
    if (n > 0) {
        write(1, buf, n);
    }
    return 0;
}

/* kill <pid> - kill process */
static int cmd_kill(int argc, char **argv) {
    if (argc < 2) {
        puts("Usage: kill <pid>");
        return 1;
    }
    int pid = 0;
    for (int i = 0; argv[1][i]; i++) {
        pid = pid * 10 + (argv[1][i] - '0');
    }
    if (kill(pid, 9) < 0) {
        printf("kill: cannot kill %d\n", pid);
        return 1;
    }
    return 0;
}

/* whois - show users */
static int cmd_whois(int argc, char **argv) {
    (void)argc; (void)argv;
    puts("myos");
    return 0;
}

static void sh_copy_str(char *dst, size_t cap, const char *src);

/* Helper: read a line from stdin (returns length without newline). */
static int sh_prompt_line(const char *prompt, char *buf, int cap) {
    printf("%s", prompt);
    int n = read(0, buf, cap - 1);
    if (n <= 0) { buf[0] = '\0'; return 0; }
    while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r')) n--;
    buf[n] = '\0';
    return n;
}

/* login - authenticate and switch active user session */
static int cmd_login_cmd(int argc, char **argv) {
    char user[32], pass[32];
    user[0] = '\0';
    pass[0] = '\0';
    if (argc >= 2 && argv[1] && argv[1][0]) {
        sh_copy_str(user, sizeof(user), argv[1]);
    } else {
        sh_prompt_line("Username: ", user, sizeof(user));
    }
    if (!user[0]) { puts("login: empty username"); return 1; }
    sh_prompt_line("Password: ", pass, sizeof(pass));
    if (os_control(OS_CMD_AUTH_LOGIN, (long)user, (long)pass, 0) == 0) {
        printf("Logged in as %s\n", user);
        return 0;
    }
    puts("Login incorrect");
    return 1;
}

/* logout - lock/end session */
static int cmd_logout_cmd(int argc, char **argv) {
    (void)argc; (void)argv;
    os_control(OS_CMD_AUTH_LOGOUT, 0, 0, 0);
    puts("Session ended");
    return 0;
}

/* passwd - change password in persistent auth store */
static int cmd_passwd_cmd(int argc, char **argv) {
    char user[32], p1[32], p2[32];
    user[0] = '\0';
    if (argc >= 2 && argv[1] && argv[1][0]) {
        sh_copy_str(user, sizeof(user), argv[1]);
    } else if (os_control(OS_CMD_AUTH_WHOAMI, (long)user, sizeof(user), 0) != 0 || !user[0]) {
        sh_copy_str(user, sizeof(user), "myos");
    }
    printf("Changing password for %s\n", user);
    sh_prompt_line("New password: ", p1, sizeof(p1));
    sh_prompt_line("Confirm password: ", p2, sizeof(p2));
    if (!p1[0]) { puts("passwd: password cannot be empty"); return 1; }
    if (strcmp(p1, p2) != 0) { puts("passwd: passwords do not match"); return 1; }
    if (os_control(OS_CMD_AUTH_PASSWD, (long)user, (long)p1, 0) == 0) {
        puts("Password updated and persisted");
        return 0;
    }
    puts("passwd: failed to update password (user not found or unauthorized)");
    return 1;
}

/* useradd - create a new user account in kernel auth store */
static int cmd_useradd_cmd(int argc, char **argv) {
    if (argc < 2 || !argv[1] || !argv[1][0]) {
        puts("Usage: useradd <username> [password]");
        return 1;
    }
    char pass[32];
    if (argc >= 3 && argv[2] && argv[2][0]) {
        sh_copy_str(pass, sizeof(pass), argv[2]);
    } else {
        sh_prompt_line("Password: ", pass, sizeof(pass));
    }
    if (!pass[0]) { puts("useradd: password cannot be empty"); return 1; }
    if (os_control(OS_CMD_AUTH_ADD_USER, (long)argv[1], (long)pass, 0) == 0) {
        printf("User '%s' created\n", argv[1]);
        return 0;
    }
    printf("useradd: failed to create '%s' (duplicate/invalid or unauthorized)\n", argv[1]);
    return 1;
}

/* users - list users from kernel auth store */
static int cmd_users(int argc, char **argv) {
    (void)argc; (void)argv;
    char out[512];
    out[0] = '\0';
    if (os_control(OS_CMD_AUTH_USERS, (long)out, sizeof(out), 0) >= 0 && out[0]) {
        puts(out);
    } else {
        puts("myos");
    }
    return 0;
}

/* reboot - reboot the system */
static int cmd_reboot(int argc, char **argv) {
    (void)argc; (void)argv;
    puts("Rebooting...");
    _syscall(SYS_REBOOT, 0, 0, 0, 0, 0, 0);
    return 0;
}

/* shutdown - power off the system */
static int cmd_shutdown(int argc, char **argv) {
    (void)argc; (void)argv;
    puts("Shutting down...");
    _syscall(SYS_SHUTDOWN, 0, 0, 0, 0, 0, 0);
    return 0;
}

static int sh_atoi(const char *s) {
    if (!s) return 0;
    int sign = 1;
    int val = 0;
    if (*s == '-') { sign = -1; s++; }
    while (*s >= '0' && *s <= '9') {
        val = val * 10 + (*s - '0');
        s++;
    }
    return sign * val;
}

/* wm - window manager control */
static int cmd_wm(int argc, char **argv) {
    if (argc < 2) {
        puts("Usage: wm <list|close|focus|tile> [id]");
        return 1;
    }
    if (strcmp(argv[1], "list") == 0) {
        char out[1024];
        out[0] = '\0';
        long n = os_control(OS_CMD_WM_LIST, (long)out, sizeof(out), 0);
        if (n >= 0 && out[0]) puts(out);
        else puts("No open windows");
    } else if (strcmp(argv[1], "close") == 0 && argc >= 3) {
        os_control(OS_CMD_WM_CLOSE, sh_atoi(argv[2]), 0, 0);
    } else if (strcmp(argv[1], "focus") == 0 && argc >= 3) {
        os_control(OS_CMD_WM_FOCUS, sh_atoi(argv[2]), 0, 0);
    } else if (strcmp(argv[1], "tile") == 0) {
        os_control(OS_CMD_WM_TILE, 0, 0, 0);
    } else {
        puts("Usage: wm <list|close|focus|tile> [id]");
        return 1;
    }
    return 0;
}

/* editor - launch editor */
static int cmd_editor(int argc, char **argv) {
    (void)argc; (void)argv;
    puts("Launched editor");
    return 0;
}

/* settings - launch settings */
static int cmd_settings(int argc, char **argv) {
    (void)argc; (void)argv;
    puts("Launched settings");
    return 0;
}

/* nslookup - resolve a hostname via DNS */
static int cmd_nslookup(int argc, char **argv) {
    if (argc < 2 || !argv[1] || !argv[1][0]) {
        puts("Usage: nslookup <host>");
        return 1;
    }
    const char *host = argv[1];
    uint32_t srv = 0;
    if (os_control(OS_CMD_DNS_SERVER, (long)&srv, (long)sizeof(srv), 0) == 0 && srv != 0) {
        printf("Server:  %d.%d.%d.%d\n",
               (int)((srv >> 24) & 0xFF), (int)((srv >> 16) & 0xFF),
               (int)((srv >> 8) & 0xFF), (int)(srv & 0xFF));
    } else {
        puts("Server:  (not configured)");
    }
    uint32_t ip = 0;
    if (_syscall(SYS_DNS_RESOLVE, (long)host, (long)&ip, 0, 0, 0, 0) != 0) {
        printf("nslookup: can't resolve '%s'\n", host);
        return 1;
    }
    printf("Name:    %s\n", host);
    printf("Address: %d.%d.%d.%d\n",
           (int)((ip >> 24) & 0xFF), (int)((ip >> 16) & 0xFF),
           (int)((ip >> 8) & 0xFF), (int)(ip & 0xFF));
    return 0;
}

/* Archive & compression helpers (delegate to kernel/archive.c via os_control) */
static void sh_copy_str(char *dst, size_t cap, const char *src) {
    size_t i = 0;
    if (!dst || cap == 0) return;
    if (!src) { dst[0] = '\0'; return; }
    while (src[i] && i + 1 < cap) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

static int sh_archive_call(int cmd, const char *src, const char *dst, int format) {
    os_archive_req_t req;
    memset(&req, 0, sizeof(req));
    sh_copy_str(req.src, sizeof(req.src), src);
    sh_copy_str(req.dst, sizeof(req.dst), dst);
    req.format = format;
    char out[2048];
    out[0] = '\0';
    long rc = os_control(cmd, (long)&req, (long)out, (long)sizeof(out));
    if (out[0]) {
        printf("%s", out);
        size_t l = strlen(out);
        if (l > 0 && out[l - 1] != '\n') puts("");
    }
    return (int)rc;
}

static int cmd_tar(int argc, char **argv) {
    if (argc < 3) {
        puts("Usage: tar -tf <archive> | -xf <archive> [-C <dir>] | -cf <archive> <src>");
        puts("       (also supports -ztf/-zxf/-zcf for .tar.gz / .tgz)");
        return 1;
    }
    const char *flags = argv[1];
    const char *arch = argv[2];
    int has_t = 0, has_x = 0, has_c = 0, has_z = 0;
    for (int i = 0; flags[i]; i++) {
        if (flags[i] == 't') has_t = 1;
        else if (flags[i] == 'x') has_x = 1;
        else if (flags[i] == 'c') has_c = 1;
        else if (flags[i] == 'z') has_z = 1;
    }
    if (has_t) {
        int rc = sh_archive_call(OS_CMD_ARCHIVE_LIST, arch, "", 0);
        if (rc < 0) { printf("tar: list failed (%d): %s\n", rc, arch); return 1; }
        return 0;
    }
    if (has_x) {
        const char *dest = ".";
        if (argc >= 5 && strcmp(argv[3], "-C") == 0) dest = argv[4];
        else if (argc >= 4) dest = argv[3];
        int rc = sh_archive_call(OS_CMD_ARCHIVE_EXTRACT, arch, dest, 0);
        if (rc < 0) { printf("tar: extract failed (%d): %s\n", rc, arch); return 1; }
        return 0;
    }
    if (has_c) {
        if (argc < 4) { puts("tar: missing source path"); return 1; }
        int fmt = has_z ? ARCHIVE_FMT_TAR_GZ : ARCHIVE_FMT_TAR;
        size_t al = strlen(arch);
        if (al >= 7 && strcmp(arch + al - 7, ".tar.gz") == 0) fmt = ARCHIVE_FMT_TAR_GZ;
        if (al >= 4 && strcmp(arch + al - 4, ".tgz") == 0) fmt = ARCHIVE_FMT_TAR_GZ;
        int rc = sh_archive_call(OS_CMD_ARCHIVE_CREATE, arch, argv[3], fmt);
        if (rc < 0) { printf("tar: create failed (%d): %s\n", rc, arch); return 1; }
        return 0;
    }
    puts("tar: specify one of -t, -x, or -c");
    return 1;
}

static int cmd_gzip(int argc, char **argv) {
    if (argc < 2) {
        puts("Usage: gzip <file> [out.gz]");
        return 1;
    }
    char dst[128];
    if (argc >= 3) {
        sh_copy_str(dst, sizeof(dst), argv[2]);
    } else {
        snprintf(dst, sizeof(dst), "%s.gz", argv[1]);
    }
    int rc = sh_archive_call(OS_CMD_ARCHIVE_GZIP, argv[1], dst, ARCHIVE_FMT_GZ);
    if (rc < 0) { printf("gzip: failed (%d): %s\n", rc, argv[1]); return 1; }
    return 0;
}

static int cmd_gunzip(int argc, char **argv) {
    if (argc < 2) {
        puts("Usage: gunzip <file.gz> [out]");
        return 1;
    }
    const char *dst = (argc >= 3) ? argv[2] : "";
    int rc = sh_archive_call(OS_CMD_ARCHIVE_GUNZIP, argv[1], dst, ARCHIVE_FMT_GZ);
    if (rc < 0) { printf("gunzip: failed (%d): %s\n", rc, argv[1]); return 1; }
    return 0;
}

static int cmd_zip(int argc, char **argv) {
    if (argc < 3) {
        puts("Usage: zip <archive.zip> <src>");
        return 1;
    }
    int rc = sh_archive_call(OS_CMD_ARCHIVE_CREATE, argv[1], argv[2], ARCHIVE_FMT_ZIP);
    if (rc < 0) { printf("zip: failed (%d): %s\n", rc, argv[1]); return 1; }
    return 0;
}

static int cmd_unzip(int argc, char **argv) {
    if (argc < 2) {
        puts("Usage: unzip [-l] <archive.zip> [-d <dir>]");
        return 1;
    }
    if (strcmp(argv[1], "-l") == 0) {
        if (argc < 3) { puts("unzip: missing archive path"); return 1; }
        int rc = sh_archive_call(OS_CMD_ARCHIVE_LIST, argv[2], "", ARCHIVE_FMT_ZIP);
        if (rc < 0) { printf("unzip: list failed (%d): %s\n", rc, argv[2]); return 1; }
        return 0;
    }
    const char *dest = ".";
    if (argc >= 4 && strcmp(argv[2], "-d") == 0) dest = argv[3];
    else if (argc >= 3) dest = argv[2];
    int rc = sh_archive_call(OS_CMD_ARCHIVE_EXTRACT, argv[1], dest, ARCHIVE_FMT_ZIP);
    if (rc < 0) { printf("unzip: extract failed (%d): %s\n", rc, argv[1]); return 1; }
    return 0;
}



/* --- Server & Network commands --- */

static uint32_t sh_parse_ipv4(const char *s) {
    if (!s) return 0;
    uint32_t oct[4] = {0, 0, 0, 0};
    int part = 0;
    for (int i = 0; s[i]; i++) {
        if (s[i] == '.') {
            part++;
            if (part >= 4) return 0;
        } else if (s[i] >= '0' && s[i] <= '9') {
            oct[part] = oct[part] * 10u + (uint32_t)(s[i] - '0');
            if (oct[part] > 255u) return 0;
        } else {
            return 0;
        }
    }
    if (part != 3) return 0;
    return (oct[0] << 24) | (oct[1] << 16) | (oct[2] << 8) | oct[3];
}

/* service / systemctl - manage registered services */
static int cmd_service(int argc, char **argv) {
    char out[1024];
    out[0] = '\0';
    if (argc < 2 || strcmp(argv[1], "status") == 0) {
        long rc = os_control(OS_CMD_SERVER_STATUS, (long)out, sizeof(out), 0);
        if (rc >= 0 && out[0]) { puts(out); return 0; }
        puts("service: unavailable");
        return 1;
    }
    if (argc < 3) {
        puts("Usage: service <name> <start|stop|restart|status>");
        return 1;
    }
    const char *name = argv[1];
    const char *act = argv[2];
    int op = -1;
    if (strcmp(act, "status") == 0) op = 0;
    else if (strcmp(act, "start") == 0) op = 1;
    else if (strcmp(act, "stop") == 0) op = 2;
    else if (strcmp(act, "restart") == 0) op = 3;
    if (op < 0) {
        puts("Usage: service <name> <start|stop|restart|status>");
        return 1;
    }
    long rc = os_control(OS_CMD_SERVER_SVC_CTL, (long)name, op, (long)out);
    if (out[0]) puts(out);
    return (rc == 0) ? 0 : 1;
}

/* httpd - control embedded HTTP server */
static int cmd_httpd(int argc, char **argv) {
    char out[512];
    out[0] = '\0';
    if (argc < 2 || strcmp(argv[1], "status") == 0) {
        long rc = os_control(OS_CMD_HTTPD_CTL, 0, 0, (long)out);
        if (out[0]) puts(out);
        return (rc == 0) ? 0 : 1;
    }
    if (strcmp(argv[1], "start") == 0) {
        long port = (argc >= 3) ? sh_atoi(argv[2]) : 0;
        long rc = os_control(OS_CMD_HTTPD_CTL, 1, port, (long)out);
        if (out[0]) puts(out);
        return (rc == 0) ? 0 : 1;
    }
    if (strcmp(argv[1], "stop") == 0) {
        long rc = os_control(OS_CMD_HTTPD_CTL, 2, 0, (long)out);
        if (out[0]) puts(out);
        return (rc == 0) ? 0 : 1;
    }
    if (strcmp(argv[1], "port") == 0 && argc >= 3) {
        long port = sh_atoi(argv[2]);
        long rc = os_control(OS_CMD_HTTPD_CTL, 3, port, (long)out);
        if (out[0]) puts(out);
        return (rc == 0) ? 0 : 1;
    }
    puts("Usage: httpd <start [port]|stop|status|port <n>>");
    return 1;
}

/* ping - real ICMP echo request */
static int cmd_ping(int argc, char **argv) {
    if (argc < 2 || !argv[1] || !argv[1][0]) {
        puts("Usage: ping <ip|host>");
        return 1;
    }
    uint32_t ip = sh_parse_ipv4(argv[1]);
    if (ip == 0) {
        if (_syscall(SYS_DNS_RESOLVE, (long)argv[1], (long)&ip, 0, 0, 0, 0) != 0 || ip == 0) {
            printf("ping: cannot resolve '%s'\n", argv[1]);
            return 1;
        }
    }
    printf("PING %u.%u.%u.%u\n",
           (unsigned)((ip >> 24) & 0xFF), (unsigned)((ip >> 16) & 0xFF),
           (unsigned)((ip >> 8) & 0xFF), (unsigned)(ip & 0xFF));
    int ok = 0;
    for (int seq = 1; seq <= 3; seq++) {
        uint32_t rtt = 0;
        long rc = os_control(OS_CMD_NET_PING, (long)ip, (long)&rtt, 0);
        if (rc == 0) {
            printf("Reply from %u.%u.%u.%u: icmp_seq=%d time=%u ms\n",
                   (unsigned)((ip >> 24) & 0xFF), (unsigned)((ip >> 16) & 0xFF),
                   (unsigned)((ip >> 8) & 0xFF), (unsigned)(ip & 0xFF),
                   seq, (unsigned)rtt);
            ok++;
        } else {
            printf("Request timed out (icmp_seq=%d)\n", seq);
        }
    }
    return ok > 0 ? 0 : 1;
}

/* ss / netstat - list listening TCP/UDP ports & active connections */
static int cmd_ss(int argc, char **argv) {
    (void)argc; (void)argv;
    char out[1024];
    out[0] = '\0';
    long n = os_control(OS_CMD_NET_LISTENERS, (long)out, sizeof(out), 0);
    if (n < 0 || out[0] == '\0') {
        puts("ss: No active listeners");
        return 0;
    }
    puts(out);
    return 0;
}

/* ifconfig / ip - show interface status */
static int cmd_ifconfig(int argc, char **argv) {
    (void)argc; (void)argv;
    char out[1024];
    out[0] = '\0';
    long n = os_control(OS_CMD_NET_STATUS, (long)out, sizeof(out), 0);
    if (n < 0 || out[0] == '\0') {
        puts("ifconfig: Network status unavailable");
        return 1;
    }
    puts(out);
    return 0;
}

/* curl - simple HTTP GET to stdout */
static int cmd_curl(int argc, char **argv) {
    if (argc < 2 || !argv[1] || !argv[1][0]) {
        puts("Usage: curl <http-url>");
        return 1;
    }
    char out[2048];
    out[0] = '\0';
    long n = os_control(OS_CMD_NET_HTTP_GET, (long)argv[1], (long)out, sizeof(out) - 1);
    if (n < 0) {
        printf("curl: failed to fetch %s\n", argv[1]);
        return 1;
    }
    if (n > 0) {
        if ((size_t)n >= sizeof(out)) n = (long)(sizeof(out) - 1);
        out[n] = '\0';
        puts(out);
    }
    return 0;
}

/* --- System & File commands --- */

/* top - live snapshot of PID/CPU/RAM/state */
static int cmd_top(int argc, char **argv) {
    (void)argc; (void)argv;
    char out[2048];
    out[0] = '\0';
    long n = os_control(OS_CMD_SYS_TOP, (long)out, sizeof(out), 0);
    if (n < 0 || out[0] == '\0') {
        puts("top: Process information not available");
        return 1;
    }
    puts(out);
    return 0;
}

/* free - show memory info */
static int cmd_free(int argc, char **argv) {
    (void)argc; (void)argv;
    char out[512];
    out[0] = '\0';
    long n = os_control(OS_CMD_SYS_MEMINFO_STR, (long)out, sizeof(out), 0);
    if (n < 0 || out[0] == '\0') {
        puts("free: Memory info not available");
        return 1;
    }
    puts(out);
    return 0;
}

/* stat <file> - display file status */
static int cmd_stat(int argc, char **argv) {
    if (argc < 2 || !argv[1] || !argv[1][0]) {
        puts("Usage: stat <file>");
        return 1;
    }
    char out[512];
    out[0] = '\0';
    long n = os_control(OS_CMD_SYS_STAT, (long)argv[1], (long)out, sizeof(out));
    if (n < 0 || out[0] == '\0') {
        printf("stat: cannot stat '%s': No such file\n", argv[1]);
        return 1;
    }
    puts(out);
    return 0;
}

/* head - output first 10 lines of a file */
static int cmd_head(int argc, char **argv) {
    if (argc < 2 || !argv[1] || !argv[1][0]) {
        puts("Usage: head <file>");
        return 1;
    }
    int fd = open(argv[1], O_RDONLY);
    if (fd < 0) {
        printf("head: cannot open '%s'\n", argv[1]);
        return 1;
    }
    char buf[1024];
    long n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) return 0;
    int lines = 0;
    for (long i = 0; i < n; i++) {
        putchar(buf[i]);
        if (buf[i] == '\n') {
            lines++;
            if (lines >= 10) break;
        }
    }
    return 0;
}

/* tail - output last 10 lines of a file */
static int cmd_tail(int argc, char **argv) {
    if (argc < 2 || !argv[1] || !argv[1][0]) {
        puts("Usage: tail <file>");
        return 1;
    }
    int fd = open(argv[1], O_RDONLY);
    if (fd < 0) {
        printf("tail: cannot open '%s'\n", argv[1]);
        return 1;
    }
    static char buf[4096];
    long n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) return 0;
    buf[n] = '\0';
    int lines = 0;
    long pos = n;
    while (pos > 0) {
        pos--;
        if (buf[pos] == '\n') {
            lines++;
            if (lines > 10) { pos++; break; }
        }
    }
    printf("%s", buf + pos);
    return 0;
}

/* wc - count lines, words, bytes */
static int cmd_wc(int argc, char **argv) {
    if (argc < 2 || !argv[1] || !argv[1][0]) {
        puts("Usage: wc <file>");
        return 1;
    }
    int fd = open(argv[1], O_RDONLY);
    if (fd < 0) {
        printf("wc: cannot open '%s'\n", argv[1]);
        return 1;
    }
    char buf[512];
    long n;
    int lines = 0, words = 0, bytes = 0, in_word = 0;
    while ((n = read(fd, buf, sizeof(buf))) > 0) {
        bytes += (int)n;
        for (long i = 0; i < n; i++) {
            char c = buf[i];
            if (c == '\n') lines++;
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
                in_word = 0;
            } else if (!in_word) {
                in_word = 1;
                words++;
            }
        }
    }
    close(fd);
    printf("%d %d %d %s\n", lines, words, bytes, argv[1]);
    return 0;
}

/* grep - search text in file */
static int cmd_grep(int argc, char **argv) {
    if (argc < 3 || !argv[1] || !argv[2] || !argv[1][0] || !argv[2][0]) {
        puts("Usage: grep <pattern> <file>");
        return 1;
    }
    int fd = open(argv[2], O_RDONLY);
    if (fd < 0) {
        printf("grep: cannot open '%s'\n", argv[2]);
        return 1;
    }
    static char buf[4096];
    long n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) return 0;
    buf[n] = '\0';
    char *line = buf;
    while (line && *line) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = '\0';
        if (strstr(line, argv[1]) != NULL) puts(line);
        line = nl ? (nl + 1) : NULL;
    }
    return 0;
}

/* history - show recent commands */
#define SH_HIST_CAP 16
static char g_hist[SH_HIST_CAP][128];
static int  g_hist_count = 0;
static int  g_hist_head = 0;

static void sh_hist_add(const char *cmd) {
    if (!cmd || !cmd[0]) return;
    int idx = g_hist_head % SH_HIST_CAP;
    sh_copy_str(g_hist[idx], sizeof(g_hist[idx]), cmd);
    g_hist_head = (idx + 1) % SH_HIST_CAP;
    if (g_hist_count < SH_HIST_CAP) g_hist_count++;
}

static int cmd_history(int argc, char **argv) {
    (void)argc; (void)argv;
    int start = (g_hist_head + SH_HIST_CAP - g_hist_count) % SH_HIST_CAP;
    for (int i = 0; i < g_hist_count; i++) {
        int idx = (start + i) % SH_HIST_CAP;
        printf("%2d  %s\n", i + 1, g_hist[idx]);
    }
    return 0;
}

/* 3dinfo - 3D hardware info */
static int cmd_3dinfo(int argc, char **argv) {
    (void)argc; (void)argv;
    char out[1024];
    out[0] = '\0';
    long n = os_control(OS_CMD_SYS_3DINFO, (long)out, sizeof(out), 0);
    if (n < 0 || out[0] == '\0') {
        puts("3dinfo: No 3D hardware information available");
        return 1;
    }
    puts(out);
    return 0;
}

static int cmd_fw(int argc, char **argv) {
    if (argc < 2 || strcmp(argv[1], "status") == 0) {
        char buf[128];
        buf[0] = '\0';
        if (os_control(OS_CMD_FW, 0, 0, (long)buf) < 0) {
            puts("fw: status failed");
            return 1;
        }
        puts(buf);
        return 0;
    }
    if ((strcmp(argv[1], "allow") == 0 || strcmp(argv[1], "deny") == 0) && argc >= 4) {
        int op = strcmp(argv[1], "deny") == 0 ? 2 : 1;
        int proto = (strcmp(argv[2], "tcp") == 0) ? 6 :
                    (strcmp(argv[2], "udp") == 0) ? 17 :
                    (strcmp(argv[2], "icmp") == 0) ? 1 : 0;
        int port = sh_atoi(argv[3]);
        long r = os_control(OS_CMD_FW, op, ((long)proto << 16) | (port & 0xFFFF), 0);
        if (r < 0) { puts("fw: rule failed"); return 1; }
        printf("fw: added %s rule proto=%s port=%d (id=%ld)\n",
               argv[1], argv[2], port, r);
        return 0;
    }
    puts("Usage: fw status | fw allow|deny <tcp|udp|icmp> <port>");
    return 1;
}

/* hostname - show system hostname */
static int cmd_hostname(int argc, char **argv) {
    (void)argc; (void)argv;
    puts("myos");
    return 0;
}
static int cmd_archive(int argc, char **argv) {
    if (argc < 3) {
        puts("Usage: archive list <file>");
        puts("       archive extract <file> [dest]");
        puts("       archive create <out.{tar|tar.gz|tgz|zip|gz|rle}> <src>");
        puts("       archive rle-pack <src> <out.rle>");
        puts("       archive rle-unpack <in.rle> <out>");
        return 1;
    }
    if (strcmp(argv[1], "list") == 0) {
        int rc = sh_archive_call(OS_CMD_ARCHIVE_LIST, argv[2], "", 0);
        if (rc < 0) { printf("archive: list failed (%d)\n", rc); return 1; }
        return 0;
    }
    if (strcmp(argv[1], "extract") == 0) {
        const char *dest = (argc >= 4) ? argv[3] : ".";
        int rc = sh_archive_call(OS_CMD_ARCHIVE_EXTRACT, argv[2], dest, 0);
        if (rc < 0) { printf("archive: extract failed (%d)\n", rc); return 1; }
        return 0;
    }
    if (strcmp(argv[1], "create") == 0) {
        if (argc < 4) { puts("archive: missing source path"); return 1; }
        int fmt = ARCHIVE_FMT_TAR_GZ;
        size_t l = strlen(argv[2]);
        if (l >= 4 && strcmp(argv[2] + l - 4, ".zip") == 0) fmt = ARCHIVE_FMT_ZIP;
        else if (l >= 4 && strcmp(argv[2] + l - 4, ".tar") == 0) fmt = ARCHIVE_FMT_TAR;
        else if (l >= 4 && strcmp(argv[2] + l - 4, ".rle") == 0) fmt = ARCHIVE_FMT_RLE;
        else if (l >= 7 && strcmp(argv[2] + l - 7, ".tar.gz") == 0) fmt = ARCHIVE_FMT_TAR_GZ;
        else if (l >= 4 && strcmp(argv[2] + l - 4, ".tgz") == 0) fmt = ARCHIVE_FMT_TAR_GZ;
        else if (l >= 3 && strcmp(argv[2] + l - 3, ".gz") == 0) fmt = ARCHIVE_FMT_GZ;
        int rc = sh_archive_call(OS_CMD_ARCHIVE_CREATE, argv[2], argv[3], fmt);
        if (rc < 0) { printf("archive: create failed (%d)\n", rc); return 1; }
        return 0;
    }
    if (strcmp(argv[1], "rle-pack") == 0) {
        if (argc < 4) { puts("Usage: archive rle-pack <src> <out.rle>"); return 1; }
        int rc = sh_archive_call(OS_CMD_ARCHIVE_RLE, argv[2], argv[3], 0);
        if (rc < 0) { printf("archive: rle-pack failed (%d)\n", rc); return 1; }
        return 0;
    }
    if (strcmp(argv[1], "rle-unpack") == 0) {
        if (argc < 4) { puts("Usage: archive rle-unpack <in.rle> <out>"); return 1; }
        int rc = sh_archive_call(OS_CMD_ARCHIVE_RLE, argv[2], argv[3], 1);
        if (rc < 0) { printf("archive: rle-unpack failed (%d)\n", rc); return 1; }
        return 0;
    }
    printf("archive: unknown subcommand '%s'\n", argv[1]);
    return 1;
}

/* Shell initialization: populate the command table. */
static void init_command_table(void) {
    int idx = 0;

    table[idx].phrase = "help";
    table[idx].aliases = aliases_no;
    table[idx].handler = cmd_help;
    table[idx].help = "Show help information";
    idx++;

    table[idx].phrase = "clear";
    table[idx].aliases = aliases_no;
    table[idx].handler = cmd_clear;
    table[idx].help = "Clear terminal screen";
    idx++;

    table[idx].phrase = "ls";
    table[idx].aliases = aliases_list;
    table[idx].handler = cmd_ls;
    table[idx].help = "List directory contents";
    idx++;

    table[idx].phrase = "pwd";
    table[idx].aliases = aliases_where_pw;
    table[idx].handler = cmd_pwd;
    table[idx].help = "Print working directory";
    idx++;

    table[idx].phrase = "cd";
    table[idx].aliases = aliases_go_chdir;
    table[idx].handler = cmd_cd;
    table[idx].help = "Change directory";
    idx++;

    table[idx].phrase = "mkdir";
    table[idx].aliases = aliases_no;
    table[idx].handler = cmd_mkdir;
    table[idx].help = "Create a directory";
    idx++;

    table[idx].phrase = "touch";
    table[idx].aliases = aliases_no;
    table[idx].handler = cmd_touch;
    table[idx].help = "Create an empty file";
    idx++;

    table[idx].phrase = "rm";
    table[idx].aliases = aliases_delete_unlink;
    table[idx].handler = cmd_rm;
    table[idx].help = "Remove a file";
    idx++;

    table[idx].phrase = "cat";
    table[idx].aliases = aliases_no;
    table[idx].handler = cmd_cat;
    table[idx].help = "Concatenate and print files";
    idx++;

    table[idx].phrase = "cp";
    table[idx].aliases = aliases_copy_clone;
    table[idx].handler = cmd_cp;
    table[idx].help = "Copy files";
    idx++;

    table[idx].phrase = "mv";
    table[idx].aliases = aliases_move_rename;
    table[idx].handler = cmd_mv;
    table[idx].help = "Move files";
    idx++;

    table[idx].phrase = "df";
    table[idx].aliases = aliases_no;
    table[idx].handler = cmd_df;
    table[idx].help = "Disk space usage";
    idx++;

    table[idx].phrase = "ps";
    table[idx].aliases = aliases_no;
    table[idx].handler = cmd_ps;
    table[idx].help = "List active processes";
    idx++;

    table[idx].phrase = "uptime";
    table[idx].aliases = aliases_no;
    table[idx].handler = cmd_uptime;
    table[idx].help = "Show system uptime";
    idx++;

    table[idx].phrase = "whoami";
    table[idx].aliases = aliases_no;
    table[idx].handler = cmd_whoami;
    table[idx].help = "Display current user";
    idx++;

    table[idx].phrase = "uname";
    table[idx].aliases = aliases_no;
    table[idx].handler = cmd_uname_cmd;
    table[idx].help = "Print system information";
    idx++;

    table[idx].phrase = "date";
    table[idx].aliases = aliases_no;
    table[idx].handler = cmd_date;
    table[idx].help = "Print current date";
    idx++;

    table[idx].phrase = "echo";
    table[idx].aliases = aliases_no;
    table[idx].handler = cmd_echo;
    table[idx].help = "Display a message";
    idx++;

    table[idx].phrase = "dmesg";
    table[idx].aliases = aliases_no;
    table[idx].handler = cmd_dmesg;
    table[idx].help = "Print kernel messages";
    idx++;

    table[idx].phrase = "kill";
    table[idx].aliases = aliases_no;
    table[idx].handler = cmd_kill;
    table[idx].help = "Send signal to a process";
    idx++;

    table[idx].phrase = "users";
    table[idx].aliases = aliases_no;
    table[idx].handler = cmd_users;
    table[idx].help = "List logged-in users";
    idx++;

    table[idx].phrase = "who";
    table[idx].aliases = aliases_no;
    table[idx].handler = cmd_whois;
    table[idx].help = "Show logged-in users";
    idx++;

    table[idx].phrase = "login";
    table[idx].aliases = aliases_no;
    table[idx].handler = cmd_login_cmd;
    table[idx].help = "Log in as another user";
    idx++;

    table[idx].phrase = "logout";
    table[idx].aliases = aliases_no;
    table[idx].handler = cmd_logout_cmd;
    table[idx].help = "Log out of user session";
    idx++;

    table[idx].phrase = "passwd";
    table[idx].aliases = aliases_no;
    table[idx].handler = cmd_passwd_cmd;
    table[idx].help = "Change user password";
    idx++;

    table[idx].phrase = "useradd";
    table[idx].aliases = aliases_no;
    table[idx].handler = cmd_useradd_cmd;
    table[idx].help = "Create a new user";
    idx++;

    table[idx].phrase = "reboot";
    table[idx].aliases = aliases_no;
    table[idx].handler = cmd_reboot;
    table[idx].help = "Reboot the system";
    idx++;

    table[idx].phrase = "shutdown";
    table[idx].aliases = aliases_no;
    table[idx].handler = cmd_shutdown;
    table[idx].help = "Shutdown the system";
    idx++;

    table[idx].phrase = "wm";
    table[idx].aliases = aliases_no;
    table[idx].handler = cmd_wm;
    table[idx].help = "Window manager control";
    idx++;

    table[idx].phrase = "exit";
    table[idx].aliases = aliases_no;
    table[idx].handler = cmd_exit;
    table[idx].help = "Exit the shell";
    idx++;

    table[idx].phrase = "editor";
    table[idx].aliases = aliases_nano_vim_ed;
    table[idx].handler = cmd_editor;
    table[idx].help = "Launch text editor";
    idx++;

    table[idx].phrase = "settings";
    table[idx].aliases = aliases_config_control;
    table[idx].handler = cmd_settings;
    table[idx].help = "Launch settings";
    idx++;

    table[idx].phrase = "lspci";
    table[idx].aliases = aliases_pci_hardware;
    table[idx].handler = cmd_lspci;
    table[idx].help = "List PCI devices";
    idx++;

    table[idx].phrase = "drivers";
    table[idx].aliases = aliases_driver;
    table[idx].handler = cmd_drivers;
    table[idx].help = "List kernel drivers";
    idx++;

    table[idx].phrase = "novafs";
    table[idx].aliases = aliases_no;
    table[idx].handler = cmd_novafs;
    table[idx].help = "NovaFS filesystem control";
    idx++;

    table[idx].phrase = "dpkg";
    table[idx].aliases = aliases_no;
    table[idx].handler = cmd_dpkg;
    table[idx].help = "Package manager";
    idx++;

    table[idx].phrase = "nslookup";
    table[idx].aliases = aliases_no;
    table[idx].handler = cmd_nslookup;
    table[idx].help = "Resolve hostname via DNS";
    idx++;

    table[idx].phrase = "tar";
    table[idx].aliases = aliases_no;
    table[idx].handler = cmd_tar;
    table[idx].help = "Create, list, or extract .tar/.tar.gz archives";
    idx++;

    table[idx].phrase = "gzip";
    table[idx].aliases = aliases_no;
    table[idx].handler = cmd_gzip;
    table[idx].help = "Compress a file to .gz (RFC 1952)";
    idx++;

    table[idx].phrase = "gunzip";
    table[idx].aliases = aliases_no;
    table[idx].handler = cmd_gunzip;
    table[idx].help = "Decompress a .gz file";
    idx++;

    table[idx].phrase = "zip";
    table[idx].aliases = aliases_no;
    table[idx].handler = cmd_zip;
    table[idx].help = "Create a .zip archive";
    idx++;

    table[idx].phrase = "unzip";
    table[idx].aliases = aliases_no;
    table[idx].handler = cmd_unzip;
    table[idx].help = "List or extract a .zip archive";
    idx++;

    table[idx].phrase = "archive";
    table[idx].aliases = aliases_no;
    table[idx].handler = cmd_archive;
    table[idx].help = "Unified archive tool (tar/gz/zip/rle)";
    idx++;

    table[idx].phrase = "service";
    table[idx].aliases = aliases_no;
    table[idx].handler = cmd_service;
    table[idx].help = "Manage system services";
    idx++;

    table[idx].phrase = "systemctl";
    table[idx].aliases = aliases_no;
    table[idx].handler = cmd_service;
    table[idx].help = "Alias for service";
    idx++;

    table[idx].phrase = "httpd";
    table[idx].aliases = aliases_no;
    table[idx].handler = cmd_httpd;
    table[idx].help = "Control embedded HTTP server";
    idx++;

    table[idx].phrase = "ping";
    table[idx].aliases = aliases_no;
    table[idx].handler = cmd_ping;
    table[idx].help = "Send ICMP echo requests";
    idx++;

    table[idx].phrase = "ss";
    table[idx].aliases = aliases_no;
    table[idx].handler = cmd_ss;
    table[idx].help = "List listening TCP/UDP ports";
    idx++;

    table[idx].phrase = "netstat";
    table[idx].aliases = aliases_no;
    table[idx].handler = cmd_ss;
    table[idx].help = "Alias for ss";
    idx++;

    table[idx].phrase = "ifconfig";
    table[idx].aliases = aliases_no;
    table[idx].handler = cmd_ifconfig;
    table[idx].help = "Show network interface status";
    idx++;

    table[idx].phrase = "ip";
    table[idx].aliases = aliases_no;
    table[idx].handler = cmd_ifconfig;
    table[idx].help = "Alias for ifconfig";
    idx++;

    table[idx].phrase = "curl";
    table[idx].aliases = aliases_no;
    table[idx].handler = cmd_curl;
    table[idx].help = "HTTP GET URL to stdout";
    idx++;

    table[idx].phrase = "top";
    table[idx].aliases = aliases_no;
    table[idx].handler = cmd_top;
    table[idx].help = "Process snapshot (PID/CPU/RAM)";
    idx++;

    table[idx].phrase = "free";
    table[idx].aliases = aliases_no;
    table[idx].handler = cmd_free;
    table[idx].help = "Show memory usage";
    idx++;

    table[idx].phrase = "stat";
    table[idx].aliases = aliases_no;
    table[idx].handler = cmd_stat;
    table[idx].help = "Display file status";
    idx++;

    table[idx].phrase = "head";
    table[idx].aliases = aliases_no;
    table[idx].handler = cmd_head;
    table[idx].help = "Output first lines of a file";
    idx++;

    table[idx].phrase = "tail";
    table[idx].aliases = aliases_no;
    table[idx].handler = cmd_tail;
    table[idx].help = "Output last lines of a file";
    idx++;

    table[idx].phrase = "wc";
    table[idx].aliases = aliases_no;
    table[idx].handler = cmd_wc;
    table[idx].help = "Count lines, words, and bytes";
    idx++;

    table[idx].phrase = "grep";
    table[idx].aliases = aliases_no;
    table[idx].handler = cmd_grep;
    table[idx].help = "Search pattern in a file";
    idx++;

    table[idx].phrase = "history";
    table[idx].aliases = aliases_no;
    table[idx].handler = cmd_history;
    table[idx].help = "Show command history";
    idx++;

    table[idx].phrase = "fw";
    table[idx].aliases = aliases_no;
    table[idx].handler = cmd_fw;
    table[idx].help = "Firewall status and allow/deny rules";
    idx++;

    table[idx].phrase = "3dinfo";
    table[idx].aliases = aliases_no;
    table[idx].handler = cmd_3dinfo;
    table[idx].help = "Show 3D graphics hardware info";
    idx++;

    table[idx].phrase = "hostname";
    table[idx].aliases = aliases_no;
    table[idx].handler = cmd_hostname;
    table[idx].help = "Show system hostname";
    idx++;
}

/* Main shell loop */
int main(void) {
    char input[MAX_INPUT];
    char *argv[MAX_ARGS];

    init_command_table();

    /* Shell banner */
    puts("MyOS Shell (x86-64)");
    puts("Type 'help' for command list\n");

    while (1) {
        get_cwd_str();
        printf("myos:%s$ ", g_cwd);

        int n = read(0, input, MAX_INPUT - 1);
        if (n <= 0) continue;
        while (n > 0 && (input[n - 1] == '\n' || input[n - 1] == '\r')) n--;
        input[n] = '\0';
        if (n == 0) continue;
        sh_hist_add(input);

        char line[MAX_INPUT];
        strcpy(line, input);
        int argc = parse_args(line, argv);
        if (argc == 0 || !argv[0]) continue;

        if (strcmp(argv[0], "exit") == 0 || strcmp(argv[0], "quit") == 0) {
            break;
        }

        int match = command_match(argv[0]);

        if (match >= 0) {
            table[match].handler(argc, argv);
            continue;
        }

        /* Fallback: try as external command */
        char path[128];
        if (argv[0][0] == '/') {
            strcpy(path, argv[0]);
        } else {
            snprintf(path, sizeof(path), "/bin/%s", argv[0]);
        }
        int pid = execve(path, &argv[1], NULL);
        if (pid < 0) {
            printf("Unknown command: '%s'\n", argv[0]);
        } else {
            int status;
            wait(pid, &status);
        }
    }

    return 0;
}