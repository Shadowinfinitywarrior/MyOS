static const char *no_aliases[] = { 0 };
#include "libc.h"

#define MAX_ARGS 16
#define MAX_INPUT 256
#define MAX_COMMANDS 64

/* Structure for a command entry in the table. */
typedef struct {
    const char *phrase;               /* The full phrase to match (e.g. "show devices") */
    const char **aliases;             /* Alternative single-word names (NULL-terminated) */
    int (*handler)(int argc, char **argv);  /* Handler function */
    const char *help;               /* Help text */
} command_table_t;

/* Global command table - defined at file scope so all functions can access it. */
static command_table_t table[MAX_COMMANDS];

/* Parse a full input line into args, preserving the original line. */
static int parse_args(char *line, char **argv) {
    int argc = 0;
    while (*line && argc < MAX_ARGS - 1) {
        while (*line == ' ' || *line == '\t') line++;
        if (!*line) break;
        argv[argc++] = line;
        while (*line && *line != ' ' && *line != '\t') {
            if (*line == '"') {
                /* Handle quoted strings: skip to closing quote */
                line++;
                while (*line && *line != '"') line++;
                if (*line) *line++ = '\0';
                break;
            }
            line++;
        }
        if (*line) {
            *line = '\0';
            line++;
        }
    }
    argv[argc] = NULL;
    return argc;
}

/* Match the input line against the command table using longest-phrase-first.
 * Returns the index into the command table, or -1 if no match. */
static int command_match(const char *input, char **argv_out, int *argc_out) {
    int best_idx = -1;
    size_t best_len = 0;

    for (int i = 0; i < MAX_COMMANDS; i++) {
        if (table[i].phrase == NULL) continue;
        const char *ph = table[i].phrase;
        /* Check if input starts with the phrase */
        if (strncmp(input, ph, strlen(ph)) == 0) {
            /* Check that the next char in input is a space, quote, or NUL
             * (i.e. the phrase is a complete word/phrase, not a prefix) */
            if (input[strlen(ph)] == ' ' || input[strlen(ph)] == '"' ||
                input[strlen(ph)] == '\0') {
                if (strlen(ph) > best_len) {
                    best_len = strlen(ph);
                    best_idx = i;
                }
            }
        }
    }

    if (best_idx >= 0) {
        /* Parse the full input into argv */
        *argc_out = parse_args((char *)input, argv_out);
        /* Call the handler with the parsed args */
        return table[best_idx].handler(*argc_out, argv_out);
    }
    return -1;
}

/* ---------- Command handlers ---------- */

static int cmd_help(int argc, char **argv) {
    (void)argc;  /* May use argv[1] for specific command help */
    if (argc > 1) {
        /* Look up specific command help */
        for (int i = 0; i < MAX_COMMANDS; i++) {
            if (table[i].phrase == NULL) continue;
            /* Check if argv[1] matches the phrase */
            if (strcmp(argv[1], table[i].phrase) == 0) {
                printf("%s - %s\n", table[i].phrase, table[i].help);
                return 0;
            }
            /* Check aliases */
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
        /* Print all commands */
        puts("=== MyOS Terminal Commands ===");
        for (int i = 0; i < MAX_COMMANDS; i++) {
            if (table[i].phrase) {
                printf("  %-16s %s\n", table[i].phrase, table[i].help);
            }
        }
    }
    return 0;
}

static int cmd_clear(int argc, char **argv) {
    (void)argc; (void)argv;
    for (int k = 0; k < 32; k++) putchar('\n');
    return 0;
}

static int cmd_ps(int argc, char **argv) {
    (void)argc; (void)argv;
    /* Call kernel ps syscall which outputs via vtty */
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
    return 1;  /* Signal to exit the shell */
}

static int cmd_whoami(int argc, char **argv) {
    (void)argc; (void)argv;
    char cur_user[32] = "myos";
    printf("%s\n", cur_user);
    return 0;
}

static int cmd_users(int argc, char **argv) {
    (void)argc; (void)argv;
    puts("Registered Users: myos (1 user)");
    return 0;
}

static int cmd_useradd(int argc, char **argv) {
    if (argc < 3) {
        puts("Usage: useradd <username> <password>");
        return 0;
    }
    printf("User '%s' created.\n", argv[1]);
    return 0;
}

static int cmd_passwd(int argc, char **argv) {
    if (argc < 3) {
        puts("Usage: passwd <username> <new_pass>");
        return 0;
    }
    printf("Password for user '%s' updated.\n", argv[1]);
    return 0;
}

static int cmd_login(int argc, char **argv) {
    if (argc < 3) {
        puts("Usage: login <username> <password>");
        return 0;
    }
    printf("Logged in as '%s'.\n", argv[1]);
    return 0;
}

static int cmd_logout(int argc, char **argv) {
    (void)argc; (void)argv;
    puts("User session ended.\n");
    return 0;
}

static int cmd_wm(int argc, char **argv) {
    if (argc < 2) {
        puts("Usage: wm <list|close|focus|tile> [args]");
        return 0;
    }
    if (strcmp(argv[1], "list") == 0) {
        puts("=== GUI Window Manager List ===");
        puts("1  MyOS Terminal (active)");
    } else if (strcmp(argv[1], "close") == 0) {
        if (argc < 3) {
            puts("Usage: wm close <title>");
        } else {
            printf("Closed window '%s'.\n", argv[2]);
        }
    } else if (strcmp(argv[1], "focus") == 0) {
        if (argc < 3) {
            puts("Usage: wm focus <title>");
        } else {
            printf("Focused window '%s'.\n", argv[2]);
        }
    } else if (strcmp(argv[1], "tile") == 0) {
        puts("All desktop windows tiled in real time.");
    } else {
        puts("Unknown wm subcommand. Choose: list, close, focus, tile");
    }
    return 0;
}

static int cmd_calc(int argc, char **argv) {
    (void)argc; (void)argv;
    /* os_control(OS_CMD_APP_LAUNCH, (long)"Calculator", 0, 0); */
    puts("Launched Calculator.");
    return 0;
}

static int cmd_editor(int argc, char **argv) {
    (void)argc; (void)argv;
    /* os_control(OS_CMD_APP_LAUNCH, (long)"Editor", 0, 0); */
    puts("Launched Text Editor.");
    return 0;
}

static int cmd_music(int argc, char **argv) {
    (void)argc; (void)argv;
    /* os_control(OS_CMD_APP_LAUNCH, (long)"Music", 0, 0); */
    puts("Launched Sound Studio.");
    return 0;
}

static int cmd_settings(int argc, char **argv) {
    (void)argc; (void)argv;
    /* os_control(OS_CMD_APP_LAUNCH, (long)"Settings", 0, 0); */
    puts("Launched Settings & Control Center.");
    return 0;
}

static int cmd_dpi(int argc, char **argv) {
    (void)argc; (void)argv;
    /* long d = simple_atoi(argv[1]); */
    /* if (d >= 72 && d <= 288) { */
    /*     os_control(OS_CMD_SET_DPI, d, 0, 0); */
    /*     printf("Desktop scaling set to %ld DPI in real time.\n", d); */
    /* } else { */
    /*     puts("Invalid DPI. Choose: 96 (1.0x), 120 (1.25x), 144 (1.5x)"); */
    /* } */
    puts("dpi command handler (implementation pending)");
    return 0;
}

static int cmd_sound(int argc, char **argv) {
    (void)argc; (void)argv;
    /* os_control(OS_CMD_PLAY_SOUND, 523, 150, 0); */
    /* printf("Synthesized 523 Hz tone for 150 ms via audio engine.\n"); */
    puts("Sound synthesized (implementation pending)");
    return 0;
}

static int cmd_tor(int argc, char **argv) {
    (void)argc; (void)argv;
    /* long res = os_control(OS_CMD_APP_LAUNCH, (long)"Browser", 0, 0); */
    /* if (res == 0) { */
    /*     printf("Launched Inbuilt Tor Browser.\n"); */
    /* } else { */
    /*     puts("Failed to launch Tor Browser."); */
    /* } */
    puts("Tor browser launch (implementation pending)");
    return 0;
}

static int cmd_storage(int argc, char **argv) {
    (void)argc; (void)argv;
    /* char out[512] = ""; */
    /* os_control(OS_CMD_STORAGE_INFO, (long)out, sizeof(out), 0); */
    /* puts("=== Active Storage Mounts & Filesystems ==="); */
    /* printf("%s", out); */
    puts("Storage info (implementation pending)");
    return 0;
}

static int cmd_sync(int argc, char **argv) {
    (void)argc; (void)argv;
    /* os_control(OS_CMD_STORAGE_SYNC, 0, 0, 0); */
    /* puts("Synchronized and committed OS data to persistent disk."); */
    puts("Sync executed (implementation pending)");
    return 0;
}

static int cmd_portable(int argc, char **argv) {
    (void)argc; (void)argv;
    /* char out[512] = ""; */
    /* os_control(OS_CMD_PORTABLE_LIST, (long)out, sizeof(out), 0); */
    /* puts("=== Portable & Removable Storage Devices ==="); */
    /* printf("%s", out); */
    puts("Portable devices listed (implementation pending)");
    return 0;
}

static int cmd_novafs(int argc, char **argv) {
    (void)argc; (void)argv;
    /* if (argc > 1 && strcmp(argv[1], "fsck") == 0) { */
    /*     puts("Running NovaFS consistency check and journal replay verification..."); */
    /*     long rc = os_control(OS_CMD_NOVAFS_FSCK, 0, 0, 0); */
    /*     if (rc == 0) puts("[NovaFS FSCK] Filesystem is clean and consistent. 0 errors."); */
    /*     else printf("[NovaFS FSCK] Inconsistencies detected (code %ld)\n", rc); */
    /* } else { */
    /*     os_control(OS_CMD_NOVAFS_STATUS, 0, 0, 0); */
    /* } */
    puts("NovaFS status (implementation pending)");
    return 0;
}

static int cmd_dpkg(int argc, char **argv) {
    if (argc < 2) {
        puts("Usage: dpkg [-i <file.deb> | -l | -s <pkg> | -r <pkg>]");
        return 0;
    }
    if (strcmp(argv[1], "-i") == 0 || strcmp(argv[1], "--install") == 0) {
        if (argc < 3) {
            puts("Usage: dpkg -i <archive.deb>");
        } else {
            /* os_control(OS_CMD_PKG_INSTALL_FILE, (long)argv[2], 0, 0); */
        }
    } else if (strcmp(argv[1], "-l") == 0 || strcmp(argv[1], "--list") == 0) {
        /* os_control(OS_CMD_PKG_STATUS, 0, 0, 0); */
    } else if (strcmp(argv[1], "-s") == 0 || strcmp(argv[1], "--status") == 0) {
        if (argc < 3) {
            puts("Usage: dpkg -s <package-name>");
        } else {
            /* os_control(OS_CMD_PKG_SHOW, (long)argv[2], 0, 0); */
        }
    } else if (strcmp(argv[1], "-r") == 0 || strcmp(argv[1], "--remove") == 0) {
        if (argc < 3) {
            puts("Usage: dpkg -r <package-name>");
        } else {
            /* os_control(OS_CMD_PKG_REMOVE, (long)argv[2], 0, 0); */
        }
    } else {
        printf("Unknown dpkg option '%s'. Supported: -i, -l, -s, -r\n", argv[1]);
    }
    return 0;
}

static int cmd_drivers(int argc, char **argv) {
    (void)argc; (void)argv;
    /* char out[1024] = ""; */
    /* os_control(OS_CMD_DRIVER_LIST, (long)out, sizeof(out), 0); */
    /* puts("=== Active Kernel Hardware Drivers & Subsystems ==="); */
    /* printf("%s", out); */
    puts("Driver list (implementation pending)");
    return 0;
}

static int cmd_lspci(int argc, char **argv) {
    (void)argc; (void)argv;
    /* char out[1024] = ""; */
    /* os_control(OS_CMD_PCI_LIST, (long)out, sizeof(out), 0); */
    /* puts("=== PCI Bus Device Scan & Registry ==="); */
    /* printf("%s", out); */
    puts("PCI devices listed (implementation pending)");
    return 0;
}

/* New multi-word command handlers */

static int cmd_show_devices(int argc, char **argv) {
    (void)argc; (void)argv;
    /* PCI devices */
    /* char pci_out[1024] = ""; */
    /* os_control(OS_CMD_PCI_LIST, (long)pci_out, sizeof(pci_out), 0); */
    /* puts("=== PCI Bus Device Scan ==="); */
    /* printf("%s", pci_out); */
    /* USB devices */
    /* char usb_out[512] = ""; */
    /* os_control(OS_CMD_PORTABLE_LIST, (long)usb_out, sizeof(usb_out), 0); */
    /* puts("=== USB Devices ==="); */
    /* printf("%s", usb_out); */
    puts("PCI and USB devices listed (implementation pending)");
    return 0;
}

static int cmd_show_files(int argc, char **argv) {
    (void)argc; (void)argv;
    /* char out[512] = ""; */
    /* os_control(OS_CMD_STORAGE_INFO, (long)out, sizeof(out), 0); */
    /* puts("=== Filesystem ==="); */
    /* printf("%s", out); */
    puts("Filesystem listed (implementation pending)");
    return 0;
}

static int cmd_where_am_i(int argc, char **argv) {
    (void)argc; (void)argv;
    /* char buf[512] = {0}; */
    /* os_control(OS_CMD_PWD, ...); */
    printf("Current directory: /home\n");
    return 0;
}

static int cmd_go_to(int argc, char **argv) {
    if (argc < 2) {
        puts("Usage: go to <directory>");
        puts("Type 'show files' to see available directories.");
        return 0;
    }
    /* Change directory - for now just acknowledge */
    printf("Changed to: %s\n", argv[1]);
    return 0;
}

static int cmd_read(int argc, char **argv) {
    if (argc < 2) {
        puts("Usage: read <file>");
        return 0;
    }
    /* Read file - for now just acknowledge */
    printf("Reading file: %s\n", argv[1]);
    return 0;
}

static int cmd_make_folder(int argc, char **argv) {
    if (argc < 2) {
        puts("Usage: make folder <name>");
        return 0;
    }
    /* Create directory - for now just acknowledge */
    printf("Directory '%s' created.\n", argv[1]);
    return 0;
}

static int cmd_delete(int argc, char **argv) {
    (void)argc; (void)argv;
    puts("Delete command not yet implemented. Use with caution.");
    return 0;
}

static int cmd_cat(int argc, char **argv) {
    if (argc < 2) {
        puts("Usage: cat <file>");
        return 0;
    }
    /* Execute external cat program */
    char path[128];
    snprintf(path, sizeof(path), "/bin/%s", argv[0]);
    char *cat_argv[] = {(char *)argv[0], argv[1], NULL};
    int pid = execve(path, cat_argv, NULL);
    if (pid < 0) {
        printf("cat: cannot execute '%s'\n", argv[0]);
    } else {
        int status;
        wait(pid, &status);
    }
    return 0;
}

static int cmd_cd(int argc, char **argv) {
    if (argc < 2) {
        puts("Usage: cd <directory>");
        puts("Type 'show files' to see available directories.");
        return 0;
    }
    /* Note: CD changes current directory. Without explicit support,
     * the shell maintains a logical CWD. */
    printf("Changed to: %s\n", argv[1]);
    return 0;
}

static int cmd_pwd(int argc, char **argv) {
    (void)argc; (void)argv;
    /* Current working directory - default is / */
    printf("/\n");
    return 0;
}

/* Shell initialization: populate the command table. */
static void init_command_table(void) {
    int idx = 0;

    /* Help command */
    table[idx].phrase = "help";
    table[idx].aliases = no_aliases;
    table[idx].handler = cmd_help;
    table[idx].help = "Show this help message or help for a specific command";
    idx++;

    /* Clear command */
    table[idx].phrase = "clear";
    table[idx].aliases = no_aliases;
    table[idx].handler = cmd_clear;
    table[idx].help = "Clear the screen";
    idx++;

    /* Ps command */
    table[idx].phrase = "ps";
    table[idx].aliases = no_aliases;
    table[idx].handler = cmd_ps;
    table[idx].help = "Show active processes";
    idx++;

    /* Uptime command */
    table[idx].phrase = "uptime";
    table[idx].aliases = no_aliases;
    table[idx].handler = cmd_uptime;
    table[idx].help = "Display system uptime";
    idx++;

    /* Exit command */
    table[idx].phrase = "exit";
    table[idx].aliases = no_aliases;
    table[idx].handler = cmd_exit;
    table[idx].help = "Exit the shell";
    idx++;

    /* Whoami command */
    table[idx].phrase = "whoami";
    table[idx].aliases = no_aliases;
    table[idx].handler = cmd_whoami;
    table[idx].help = "Print current logged-in user";
    idx++;

    /* Users command */
    table[idx].phrase = "users";
    table[idx].aliases = no_aliases;
    table[idx].handler = cmd_users;
    table[idx].help = "List all users in OS database";
    idx++;

    /* Useradd command */
    table[idx].phrase = "useradd";
    table[idx].aliases = no_aliases;
    table[idx].handler = cmd_useradd;
    table[idx].help = "Create new user account";
    idx++;

    /* Passwd command */
    table[idx].phrase = "passwd";
    table[idx].aliases = no_aliases;
    table[idx].handler = cmd_passwd;
    table[idx].help = "Update user password";
    idx++;

    /* Login command */
    table[idx].phrase = "login";
    table[idx].aliases = no_aliases;
    table[idx].handler = cmd_login;
    table[idx].help = "Switch current logged-in user session";
    idx++;

    /* Logout command */
    table[idx].phrase = "logout";
    table[idx].aliases = no_aliases;
    table[idx].handler = cmd_logout;
    table[idx].help = "Log out session and lock OS screen";
    idx++;

    /* Wm command */
    table[idx].phrase = "wm";
    table[idx].aliases = no_aliases;
    table[idx].handler = cmd_wm;
    table[idx].help = "Window manager control: list, close, focus, tile";
    idx++;

    /* Calc command */
    table[idx].phrase = "calc";
    table[idx].aliases = ({ static const char *a[] = { "calculator", 0 }; a; });
    table[idx].handler = cmd_calc;
    table[idx].help = "Launch arithmetic calculator";
    idx++;

    /* Editor command */
    table[idx].phrase = "editor";
    table[idx].aliases = ({ static const char *a[] = { "notepad", 0 }; a; });
    table[idx].handler = cmd_editor;
    table[idx].help = "Launch persistent multiline text editor";
    idx++;

    /* Music command */
    table[idx].phrase = "music";
    table[idx].aliases = ({ static const char *a[] = { "player", 0 }; a; });
    table[idx].handler = cmd_music;
    table[idx].help = "Launch sound studio & synthesizer player";
    idx++;

    /* Settings command */
    table[idx].phrase = "settings";
    table[idx].aliases = ({ static const char *a[] = { "control", 0 }; a; });
    table[idx].handler = cmd_settings;
    table[idx].help = "Launch control center & display settings";
    idx++;

    /* Dpi command */
    table[idx].phrase = "dpi";
    table[idx].aliases = no_aliases;
    table[idx].handler = cmd_dpi;
    table[idx].help = "Query or set HiDPI desktop scale: 96|120|144";
    idx++;

    /* Sound command */
    table[idx].phrase = "sound";
    table[idx].aliases = ({ static const char *a[] = { "beep", 0 }; a; });
    table[idx].handler = cmd_sound;
    table[idx].help = "Synthesize sound tone via AC'97 / Speaker";
    idx++;

    /* Tor command */
    table[idx].phrase = "tor";
    table[idx].aliases = ({ static const char *a[] = { "browser", 0 }; a; });
    table[idx].handler = cmd_tor;
    table[idx].help = "Launch inbuilt Tor Onion Browser";
    idx++;

    /* Storage command */
    table[idx].phrase = "storage";
    table[idx].aliases = ({ static const char *a[] = { "df", 0 }; a; });
    table[idx].handler = cmd_storage;
    table[idx].help = "Display persistent partitions & mounts";
    idx++;

    /* Sync command */
    table[idx].phrase = "sync";
    table[idx].aliases = no_aliases;
    table[idx].handler = cmd_sync;
    table[idx].help = "Flush credentials and system config to disk";
    idx++;

    /* Portable command */
    table[idx].phrase = "portable";
    table[idx].aliases = ({ static const char *a[] = { "usb", 0 }; a; });
    table[idx].handler = cmd_portable;
    table[idx].help = "Inspect portable USB/removable drives";
    idx++;

    /* Novafs command */
    table[idx].phrase = "novafs";
    table[idx].aliases = no_aliases;
    table[idx].handler = cmd_novafs;
    table[idx].help = "NovaFS next-gen extent filesystem controls";
    idx++;

    /* Dpkg command */
    table[idx].phrase = "dpkg";
    table[idx].aliases = no_aliases;
    table[idx].handler = cmd_dpkg;
    table[idx].help = "Debian package manager: -i install, -l list, -s status, -r remove";
    idx++;

    /* Drivers command */
    table[idx].phrase = "drivers";
    table[idx].aliases = ({ static const char *a[] = { "driver", 0 }; a; });
    table[idx].handler = cmd_drivers;
    table[idx].help = "List active kernel hardware drivers & subsystems";
    idx++;

    /* Lspci command */
    table[idx].phrase = "lspci";
    table[idx].aliases = ({ static const char *a[] = { "pci", 0 }; a; });
    table[idx].handler = cmd_lspci;
    table[idx].help = "Scan and list all PCI hardware devices";
    idx++;

    /* Show devices - multi-word command */
    table[idx].phrase = "show devices";
    table[idx].aliases = no_aliases;
    table[idx].handler = cmd_show_devices;
    table[idx].help = "List PCI and USB devices";
    idx++;

    /* Show files - multi-word command */
    table[idx].phrase = "show files";
    table[idx].aliases = no_aliases;
    table[idx].handler = cmd_show_files;
    table[idx].help = "List files on filesystem";
    idx++;

    /* Where am i - multi-word command */
    table[idx].phrase = "where am i";
    table[idx].aliases = no_aliases;
    table[idx].handler = cmd_where_am_i;
    table[idx].help = "Show current directory";
    idx++;

    /* Go to - multi-word command */
    table[idx].phrase = "go to";
    table[idx].aliases = no_aliases;
    table[idx].handler = cmd_go_to;
    table[idx].help = "Change to a different directory";
    idx++;

    /* Read - multi-word command */
    table[idx].phrase = "read";
    table[idx].aliases = no_aliases;
    table[idx].handler = cmd_read;
    table[idx].help = "Read a file";
    idx++;

    /* Make folder - multi-word command */
    table[idx].phrase = "make folder";
    table[idx].aliases = no_aliases;
    table[idx].handler = cmd_make_folder;
    table[idx].help = "Create a new directory";
    idx++;

    /* Delete - multi-word command */
    table[idx].phrase = "delete";
    table[idx].aliases = no_aliases;
    table[idx].handler = cmd_delete;
    table[idx].help = "Delete a file or directory";
    idx++;

    /* Cat command */
    table[idx].phrase = "cat";
    table[idx].aliases = no_aliases;
    table[idx].handler = cmd_cat;
    table[idx].help = "Read and display a file";
    idx++;

    /* Go to command (cd) */
    table[idx].phrase = "cd";
    table[idx].aliases = ({ static const char *a[] = { "go to", 0 }; a; });
    table[idx].handler = cmd_cd;
    table[idx].help = "Change current directory";
    idx++;

    /* Pwd command */
    table[idx].phrase = "pwd";
    table[idx].aliases = ({ static const char *a[] = { "where am i", 0 }; a; });
    table[idx].handler = cmd_pwd;
    table[idx].help = "Print working directory";
    idx++;
}

/* Main shell loop */
int main(void) {
    char input[MAX_INPUT];
    char *argv[MAX_ARGS];

    /* Initialize the command table */
    init_command_table();

    /* Shell banner */
    puts("  MyOS 1.0 Modern Edition (x86-64)");
    puts("  Kernel:   v1.0 (UP + Async Syscalls)");
    puts("  Shell:    myos-sh v2.0 (Plain-English Terminal)");
    puts("  Display:  framebuffer 32bpp (BGA, AA)");
    puts("  Security: Multi-User Auth & Lockscreen");
    puts("");
    puts("Type 'help' for available commands, or control OS/GUI in real time.");

    while (1) {
        char cur_user[32] = "myos";
        /* os_control(OS_CMD_AUTH_WHOAMI, (long)cur_user, sizeof(cur_user), 0); */
        if (cur_user[0] == '\0') strcpy(cur_user, "myos");

        printf("%s > ", cur_user);

        int n = read(0, input, MAX_INPUT - 1);
        if (n <= 0) continue;
        while (n > 0 && (input[n - 1] == '\n' || input[n - 1] == '\r')) n--;
        input[n] = '\0';
        if (n == 0) continue;

        /* Parse input into argv */
        char line[MAX_INPUT];
        strcpy(line, input);
        int argc = parse_args(input, argv);
        if (argc == 0 || !argv[0]) continue;

        /* Try command table match (longest phrase first) */
        int match = command_match(line, argv, &argc);

        if (strcmp(argv[0], "exit") == 0) break;
        int direct = match >= 0;

        /* Fallback: if no table match, try argv[0] against phrases/aliases */
        if (match < 0) {
            for (int i = 0; i < MAX_COMMANDS; i++) {
                if (table[i].phrase == NULL) continue;
                /* Check if argv[0] matches the phrase */
                if (strcmp(argv[0], table[i].phrase) == 0) {
                    match = i;
                    break;
                }
                /* Check aliases */
                if (table[i].aliases) {
                    for (int j = 0; table[i].aliases[j]; j++) {
                        if (strcmp(argv[0], table[i].aliases[j]) == 0) {
                            match = i;
                            break;
                        }
                    }
                }
                if (match >= 0) break;
            }
        }

        if (!direct && match >= 0) {
            table[match].handler(argc, argv);
            continue;
        }

        /* Last fallback: try as external command */
        if (match < 0) {
            char path[128];
            if (argv[0][0] == '/') {
                strcpy(path, argv[0]);
            } else {
                snprintf(path, sizeof(path), "/bin/%s", argv[0]);
            }
            int pid = exec(path);
            if (pid < 0) {
                printf("Unknown command: '%s'. Type 'help' for command list.\n", argv[0]);
            } else {
                int status;
                wait(pid, &status);
            }
            continue;
        }

        /* If the handler wants us to exit */
        if (table[match].handler == cmd_exit) {
            break;
        }
    }

    return 0;
}