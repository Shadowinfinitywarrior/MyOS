#define _POSIX_C_SOURCE 200809L

#include <dirent.h>
#include <errno.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#define FALLBACK_MAX_INPUT (1U << 20)
#define FALLBACK_MAX_FILES 4096
#define FALLBACK_PATH_SIZE 4096

extern int LLVMFuzzerTestOneInput(const unsigned char *data, unsigned long size);
extern int LLVMFuzzerInitialize(int *argc, char ***argv) __attribute__((weak));

static uint64_t random_state = 0x9e3779b97f4a7c15ULL;
static char artifact_path[FALLBACK_PATH_SIZE];

static void timeout_handler(int signal_number) {
    (void)signal_number;
    _exit(124);
}

static int compare_paths(const void *left, const void *right) {
    const char *a = *(const char *const *)left;
    const char *b = *(const char *const *)right;
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

static uint64_t next_random(void) {
    uint64_t value = random_state;
    value ^= value >> 12;
    value ^= value << 25;
    value ^= value >> 27;
    random_state = value;
    return value * 0x2545f4914f6cdd1dULL;
}

static double monotonic_seconds(void) {
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) return 0.0;
    return (double)now.tv_sec + (double)now.tv_nsec / 1000000000.0;
}

static int make_directories(const char *path) {
    char buffer[FALLBACK_PATH_SIZE];
    size_t length = strlen(path);
    size_t i;

    if (length == 0 || length >= sizeof(buffer)) return -1;
    memcpy(buffer, path, length + 1);
    for (i = 1; i < length; i++) {
        if (buffer[i] != '/') continue;
        buffer[i] = '\0';
        if (mkdir(buffer, 0755) != 0 && errno != EEXIST) return -1;
        buffer[i] = '/';
    }
    if (mkdir(buffer, 0755) != 0 && errno != EEXIST) return -1;
    return 0;
}

static unsigned long load_seed(const char *path, unsigned char *buffer) {
    FILE *file = fopen(path, "rb");
    unsigned long size;

    if (!file) return 0;
    size = (unsigned long)fread(buffer, 1, FALLBACK_MAX_INPUT, file);
    fclose(file);
    return size;
}

static void save_artifact(const unsigned char *data, unsigned long size) {
    FILE *file;

    if (!artifact_path[0]) return;
    file = fopen(artifact_path, "wb");
    if (!file) return;
    if (size) (void)fwrite(data, 1, (size_t)size, file);
    fclose(file);
}

static void execute_input(const unsigned char *data, unsigned long size) {
    save_artifact(data, size);
    alarm(2);
    (void)LLVMFuzzerTestOneInput(data, size);
    alarm(0);
}

static unsigned long mutate_input(const unsigned char *seed, unsigned long seed_size,
                                  unsigned char *output) {
    unsigned long size = seed_size;
    unsigned long position;
    unsigned long amount;
    unsigned int operation;

    memcpy(output, seed, (size_t)seed_size);
    operation = (unsigned int)(next_random() % 8U);

    switch (operation) {
        case 0:
            if (size) {
                position = (unsigned long)(next_random() % size);
                output[position] ^= (unsigned char)(1U << (next_random() % 8U));
            }
            break;
        case 1:
            if (size) {
                position = (unsigned long)(next_random() % size);
                output[position] = (unsigned char)next_random();
            }
            break;
        case 2:
            if (size + 16 <= FALLBACK_MAX_INPUT && size) {
                position = (unsigned long)(next_random() % size);
                amount = 1 + (unsigned long)(next_random() % 16U);
                memmove(output + position + amount, output + position, (size_t)(size - position));
                memset(output + position, (int)(next_random() & 0xffU), (size_t)amount);
                size += amount;
            }
            break;
        case 3:
            if (size > 1) {
                position = (unsigned long)(next_random() % size);
                amount = 1 + (unsigned long)(next_random() % (size - position));
                memmove(output + position, output + position + amount, (size_t)(size - position - amount));
                size -= amount;
            }
            break;
        case 4:
            if (size && size * 2 <= FALLBACK_MAX_INPUT) {
                position = (unsigned long)(next_random() % size);
                amount = size - position;
                memmove(output + position + amount, output + position, (size_t)amount);
                memcpy(output + position, output + position, (size_t)amount);
                size += amount;
            }
            break;
        case 5:
            if (size >= 4) {
                position = (unsigned long)(next_random() % (size - 3));
                position &= ~3UL;
                output[position] = 0xff;
                output[position + 1] = 0xff;
                output[position + 2] = 0xff;
                output[position + 3] = 0x7f;
            }
            break;
        case 6:
            if (size > 1) size = (unsigned long)(next_random() % size);
            break;
        default:
            if (size + 16 <= FALLBACK_MAX_INPUT) {
                amount = 1 + (unsigned long)(next_random() % 16U);
                memset(output + size, (int)(next_random() & 0xffU), (size_t)amount);
                size += amount;
            }
            break;
    }

    return size;
}

int main(int argc, char **argv) {
    DIR *directory;
    struct dirent *entry;
    char **paths;
    unsigned char *seed;
    unsigned char *mutated;
    size_t path_count = 0;
    size_t i;
    unsigned long seed_size;
    unsigned long mutated_size;
    unsigned long long executed = 0;
    unsigned long duration;
    double deadline;
    int fuzz_argc = 1;
    char **fuzz_argv = argv;

    if (argc < 3) {
        fprintf(stderr, "usage: %s CORPUS_DIR SECONDS [ARTIFACT_DIR]\n", argv[0]);
        return 2;
    }

    duration = strtoul(argv[2], NULL, 10);
    if (duration == 0) {
        fprintf(stderr, "SECONDS must be positive\n");
        return 2;
    }

    if (argc >= 4) {
        if (make_directories(argv[3]) != 0) {
            fprintf(stderr, "cannot create artifact directory: %s\n", argv[3]);
            return 2;
        }
        if (snprintf(artifact_path, sizeof(artifact_path), "%s/current-input",
                     argv[3]) >= (int)sizeof(artifact_path)) {
            artifact_path[0] = '\0';
        }
    }

    if (LLVMFuzzerInitialize) {
        if (LLVMFuzzerInitialize(&fuzz_argc, &fuzz_argv) != 0) {
            fprintf(stderr, "LLVMFuzzerInitialize failed\n");
            return 2;
        }
    }

    signal(SIGALRM, timeout_handler);
    directory = opendir(argv[1]);
    if (!directory) {
        fprintf(stderr, "cannot open corpus directory: %s\n", argv[1]);
        return 2;
    }

    paths = (char **)calloc(FALLBACK_MAX_FILES, sizeof(char *));
    seed = (unsigned char *)malloc(FALLBACK_MAX_INPUT);
    mutated = (unsigned char *)malloc(FALLBACK_MAX_INPUT + 16);
    if (!paths || !seed || !mutated) {
        free(paths);
        free(seed);
        free(mutated);
        closedir(directory);
        return 2;
    }

    while ((entry = readdir(directory)) != NULL && path_count < FALLBACK_MAX_FILES) {
        char path[FALLBACK_PATH_SIZE];
        int written;

        if (entry->d_name[0] == '.') continue;
        written = snprintf(path, sizeof(path), "%s/%s", argv[1], entry->d_name);
        if (written < 0 || (size_t)written >= sizeof(path)) continue;
        paths[path_count] = (char *)malloc((size_t)written + 1);
        if (!paths[path_count]) continue;
        memcpy(paths[path_count], path, (size_t)written + 1);
        path_count++;
    }
    closedir(directory);
    qsort(paths, path_count, sizeof(char *), compare_paths);

    if (!path_count) {
        fprintf(stderr, "corpus directory is empty: %s\n", argv[1]);
        free(paths);
        free(seed);
        free(mutated);
        return 2;
    }

    for (i = 0; i < path_count; i++) {
        seed_size = load_seed(paths[i], seed);
        execute_input(seed, seed_size);
        executed++;
    }

    deadline = monotonic_seconds() + (double)duration;
    while (monotonic_seconds() < deadline) {
        size_t seed_index = (size_t)(next_random() % path_count);
        seed_size = load_seed(paths[seed_index], seed);
        if (!seed_size) continue;
        mutated_size = mutate_input(seed, seed_size, mutated);
        execute_input(mutated, mutated_size);
        executed++;
    }

    for (i = 0; i < path_count; i++) free(paths[i]);
    free(paths);
    free(seed);
    free(mutated);
    printf("fallback runner executed %llu inputs\n", executed);
    return 0;
}
