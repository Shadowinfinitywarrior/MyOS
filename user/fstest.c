#include "libc.h"
#pragma GCC diagnostic ignored "-Wint-to-pointer-cast"
#pragma GCC diagnostic ignored "-Wpointer-to-int-cast"

#define TEST_FILE_DATA "hello vfs\n"
#define TEST_FILE_LEN  (sizeof(TEST_FILE_DATA) - 1)

static int fail(const char *what) {
    printf("[FSTEST] FAIL: %s\n", what);
    return 1;
}

int main(int argc, char **argv) {
    /* Child mode used to verify that execv() propagates argv correctly. */
    if (argc == 4 && strcmp(argv[1], "argcheck") == 0) {
        if (strcmp(argv[2], "alpha") != 0) return fail("argv[2] value");
        if (strcmp(argv[3], "beta") != 0) return fail("argv[3] value");
        puts("[FSTEST] argv propagation passed");
        return 0;
    }

    puts("[FSTEST] starting VFS syscall test");

    if (mkdir("/tmp/fstest", 0755) != 0) return fail("mkdir /tmp/fstest");
    if (chdir("/tmp/fstest") != 0) return fail("chdir /tmp/fstest");

    char cwd[256];
    if (!getcwd(cwd, sizeof(cwd))) return fail("getcwd");
    if (strcmp(cwd, "/tmp/fstest") != 0) return fail("getcwd value");

    int fd = open("hello.txt", O_CREAT | O_WRONLY | O_TRUNC);
    if (fd < 0) return fail("create hello.txt");
    if (write(fd, TEST_FILE_DATA, TEST_FILE_LEN) != (int)TEST_FILE_LEN)
        return fail("write hello.txt");
    close(fd);

    fd = open("hello.txt", O_RDONLY);
    if (fd < 0) return fail("open hello.txt");
    char buf[64];
    int n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n != (int)TEST_FILE_LEN) return fail("read hello.txt length");
    buf[n] = '\0';
    if (strcmp(buf, TEST_FILE_DATA) != 0) return fail("read hello.txt contents");

    if (mkdir("sub", 0755) != 0) return fail("mkdir sub");

    fd = open(".", O_RDONLY);
    if (fd < 0) return fail("open .");
    int found_file = 0, found_dir = 0;
    char name[256];
    for (int i = 0; readdir(fd, i, name) > 0; i++) {
        if (strcmp(name, "hello.txt") == 0) found_file = 1;
        if (strcmp(name, "sub") == 0) found_dir = 1;
    }
    close(fd);
    if (!found_file) return fail("readdir hello.txt");
    if (!found_dir) return fail("readdir sub");

    /* stat/fstat, lseek, dup, pipe */
    struct myos_stat st;
    if (stat("hello.txt", &st) != 0) return fail("stat hello.txt");
    if (!S_ISREG(st.st_mode)) return fail("stat mode is not regular");
    if (st.st_size != TEST_FILE_LEN) return fail("stat size");
    fd = open("hello.txt", O_RDONLY);
    if (fd < 0) return fail("reopen hello.txt");
    if (fstat(fd, &st) != 0) return fail("fstat hello.txt");
    if (lseek(fd, 6, SEEK_SET) != 6) return fail("lseek SEEK_SET");
    n = read(fd, buf, 3);
    if (n != 3 || strncmp(buf, "vfs", 3) != 0) return fail("lseek read");
    if (lseek(fd, 0, SEEK_END) != (int)TEST_FILE_LEN) return fail("lseek SEEK_END");
    int dupfd = dup(fd);
    if (dupfd < 0) return fail("dup");
    if (lseek(dupfd, 0, SEEK_SET) != 0) return fail("lseek dup");
    n = read(dupfd, buf, 5);
    if (n != 5 || strncmp(buf, "hello", 5) != 0) return fail("read dup");
    close(dupfd);
    close(fd);

    int pfds[2];
    if (pipe(pfds) != 0) return fail("pipe");
    if (write(pfds[1], "pipe ok", 7) != 7) return fail("pipe write");
    n = read(pfds[0], buf, 7);
    if (n != 7 || strncmp(buf, "pipe ok", 7) != 0) return fail("pipe read");
    close(pfds[0]);
    close(pfds[1]);

    /* Process credentials, environment and uname */
    if (getpid() <= 0) return fail("getpid");
    if (getppid() < 0) return fail("getppid");
    if (getuid() < 0 || getgid() < 0) return fail("getuid/getgid");
    if (getenv("PATH", buf, sizeof(buf)) <= 0) return fail("getenv PATH");
    if (setenv("FSTEST", "yes", 1) != 0) return fail("setenv");
    if (getenv("FSTEST", buf, sizeof(buf)) <= 0 ||
        strcmp(buf, "yes") != 0) return fail("getenv FSTEST");
    int env_seen = 0;
    for (int i = 0; env_entry(i, buf, sizeof(buf)) > 0; i++) {
        if (strcmp(buf, "FSTEST=yes") == 0) env_seen = 1;
    }
    if (!env_seen) return fail("env_entry");
    if (unsetenv("FSTEST") != 0) return fail("unsetenv");
    if (getenv("FSTEST", buf, sizeof(buf)) >= 0) return fail("getenv after unsetenv");
    struct myos_utsname uts;
    if (uname(&uts) != 0) return fail("uname");
    if (strcmp(uts.sysname, "MyOS") != 0) return fail("uname sysname");

    if (unlink("hello.txt") != 0) return fail("unlink hello.txt");
    fd = open("hello.txt", O_RDONLY);
    if (fd >= 0) {
        close(fd);
        return fail("hello.txt still exists");
    }

    if (unlink("sub") != 0) return fail("unlink empty dir sub");
    if (chdir("/tmp") != 0) return fail("chdir /tmp");
    if (unlink("fstest") != 0) return fail("unlink /tmp/fstest");
    if (chdir("/") != 0) return fail("chdir /");

    char *args[5];
    args[0] = "/bin/fstest";
    args[1] = "argcheck";
    args[2] = "alpha";
    args[3] = "beta";
    args[4] = 0;
    int pid = execv("/bin/fstest", args);
    if (pid < 0) return fail("execv /bin/fstest");
    int status = -1;
    if (wait(pid, &status) != pid) return fail("wait for argv child");
    if (status != 0) return fail("argv propagation");

    /* Exercise the real /bin commands through execv (argv + VFS mutation). */
    char *mkdir_args[3];
    mkdir_args[0] = "/bin/mkdir";
    mkdir_args[1] = "/tmp/extdir";
    mkdir_args[2] = 0;
    pid = execv("/bin/mkdir", mkdir_args);
    if (pid < 0) return fail("execv /bin/mkdir");
    if (wait(pid, &status) != pid || status != 0) return fail("/bin/mkdir");

    int dfd = open("/tmp/extdir", O_RDONLY);
    if (dfd < 0) return fail("/bin/mkdir created no directory");
    close(dfd);

    char *touch_args[3];
    touch_args[0] = "/bin/touch";
    touch_args[1] = "/tmp/extfile";
    touch_args[2] = 0;
    pid = execv("/bin/touch", touch_args);
    if (pid < 0) return fail("execv /bin/touch");
    if (wait(pid, &status) != pid || status != 0) return fail("/bin/touch");

    char *rm_args[4];
    rm_args[0] = "/bin/rm";
    rm_args[1] = "/tmp/extfile";
    rm_args[2] = "/tmp/extdir";
    rm_args[3] = 0;
    pid = execv("/bin/rm", rm_args);
    if (pid < 0) return fail("execv /bin/rm");
    if (wait(pid, &status) != pid || status != 0) return fail("/bin/rm");

    puts("[FSTEST] all filesystem tests passed");
    return 0;
}
