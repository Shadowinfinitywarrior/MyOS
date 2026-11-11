/*
 * pkg - MyOS Package Manager
 * Command-line interface for the MyOS package management subsystem (ARCHITECTURE.md Section 25)
 */

#include "libc.h"
#include "../include/myosversion.h"

static void pkg_help(void) {
    printf("MyOS Package Manager (pkg) - version %s (build %s)\n", MYOS_VERSION_STRING, MYOS_BUILD_STRING);
    puts("Usage: pkg <command> [args]");
    puts("\nCommands:");
    puts("  list [--installed]  List available or installed packages");
    puts("  install <pkg>       Install package into /bin and update database");
    puts("  remove <pkg>        Remove package and associated binaries");
    puts("  show <pkg>          Display detailed RFC822 package metadata");
    puts("  search <term>       Search available package repository");
    puts("  update              Synchronize repository indices and status database");
    puts("  status              Query /var/lib/dpkg/status package database");
}

int main(int argc, char **argv) {
    if (argc < 2) {
        pkg_help();
        return 0;
    }

    const char *cmd = argv[1];

    if (strcmp(cmd, "list") == 0) {
        bool installed = (argc > 2 && (strcmp(argv[2], "--installed") == 0 || strcmp(argv[2], "-i") == 0));
        os_control(OS_CMD_PKG_LIST, (long)installed, 0, 0);
        return 0;
    } else if (strcmp(cmd, "install") == 0) {
        if (argc < 3) {
            puts("Usage: pkg install <package-name>");
            return 1;
        }
        long rc = os_control(OS_CMD_PKG_INSTALL, (long)argv[2], 0, 0);
        return (int)rc;
    } else if (strcmp(cmd, "remove") == 0 || strcmp(cmd, "purge") == 0) {
        if (argc < 3) {
            puts("Usage: pkg remove <package-name>");
            return 1;
        }
        long rc = os_control(OS_CMD_PKG_REMOVE, (long)argv[2], 0, 0);
        return (int)rc;
    } else if (strcmp(cmd, "show") == 0 || strcmp(cmd, "info") == 0) {
        if (argc < 3) {
            puts("Usage: pkg show <package-name>");
            return 1;
        }
        os_control(OS_CMD_PKG_SHOW, (long)argv[2], 0, 0);
        return 0;
    } else if (strcmp(cmd, "update") == 0) {
        os_control(OS_CMD_PKG_UPDATE, 0, 0, 0);
        return 0;
    } else if (strcmp(cmd, "status") == 0) {
        os_control(OS_CMD_PKG_STATUS, 0, 0, 0);
        return 0;
    } else if (strcmp(cmd, "search") == 0) {
        if (argc < 3) {
            puts("Usage: pkg search <term>");
            return 1;
        }
        printf("Searching packages matching '%s'...\n", argv[2]);
        os_control(OS_CMD_PKG_SHOW, (long)argv[2], 0, 0);
        return 0;
    } else {
        printf("Unknown command: %s\n", cmd);
        pkg_help();
        return 1;
    }
}