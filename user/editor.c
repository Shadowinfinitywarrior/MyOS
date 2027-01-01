#include "libc.h"
#include "vfs.h"
#include "string.h"
#include "printf.h"

/* Simple line input from stdin (console/vtty) */
static int scanf_input(char *buf, int max_len) {
    if (!buf || max_len <= 0) return -1;
    int i = 0;
    while (i < max_len - 1) {
        char c = getchar();  /* blocking read from stdin */
        if (c == '\r' || c == '\n') {
            buf[i] = '\0';
            puts("");  /* newline */
            return i;
        }
        if (c == '\x7f' || c == 127) {  /* backspace */
            if (i > 0) {
                i--;
                putchar('\b');
                putchar(' ');
                putchar('\b');
            }
            continue;
        }
        if (c >= 32 && c < 127) {
            buf[i++] = c;
            putchar(c);
        }
    }
    buf[i] = '\0';
    puts("");
    return i;
}

#define MAX_PATH 256
#define MAX_CONTENT 65536

static char g_path[MAX_PATH] = "";
static char g_content[MAX_CONTENT] = "";
static int  g_cursor_x = 0;
static int  g_cursor_y = 0;
static bool g_dirty = false;
static window_t *g_win = NULL;

static void clear_screen(void) {
    for (int y = 0; y < 30; y++) {
        for (int x = 0; x < 80; x++) printf(" ");
        printf("\n");
    }
    printf("\033[H"); /* ANSI cursor home */
}

static void draw_editor(void) {
    int line = 0;
    for (int i = 0; i < 30 && g_content[i] != '\0'; line++, i += 80) {
        char buf[81];
        for (int j = 0; j < 80 && g_content[i+j] != '\0'; j++) {
            buf[j] = g_content[i+j];
        }
        buf[80] = '\0';
        printf("%4d: %s", line+1, buf);
    }
    printf("\n\033[7m"); /* Reverse video for status line */
    if (g_dirty) {
        printf("[DIRTY] Path: %s  Ctrl+S=Save  Ctrl+O=Open  Ctrl+Q=Exit", 
               g_path[0] ? g_path : "(untitled)");
    } else {
        printf("[SAVED] Path: %s  Ctrl+S=Save  Ctrl+O=Open  Ctrl+Q=Exit",
               g_path[0] ? g_path : "(untitled)");
    }
    printf("\033[m\n");
}

static bool load_file(const char *path) {
    if (!path || !path[0]) return false;
    vfs_node_t *n = vfs_resolve_path(path);
    if (!n || n->length == 0 || n->length > MAX_CONTENT) return false;
    
    int r = vfs_read(n, 0, (uint32_t)n->length, (uint8_t *)g_content);
    if (r <= 0) return false;
    g_content[r] = '\0';
    
    strncpy(g_path, path, MAX_PATH-1);
    g_path[MAX_PATH-1] = '\0';
    g_dirty = false;
    g_cursor_x = 0;
    g_cursor_y = 0;
    return true;
}

static bool save_file(void) {
    if (!g_path[0]) return false;
    vfs_node_t *dir = vfs_resolve_path(g_path);
    if (!dir) {
        /* Try parent directory */
        char parent[MAX_PATH];
        strncpy(parent, g_path, MAX_PATH-1);
        char *last_slash = strrchr(parent, '/');
        if (last_slash && last_slash != parent) {
            *last_slash = '\0';
            dir = vfs_resolve_path(parent);
        }
        if (!dir) return false;
    }
    
    /* Create or overwrite file */
    vfs_node_t *f = NULL;
    if (dir->finddir) {
        char *name = strrchr(g_path, '/');
        if (name) name++; else name = g_path;
        f = dir->finddir(dir, name);
    }
    
    if (!f && dir->create) {
        char *name = strrchr(g_path, '/');
        if (name) {
            *name = '\0';
            f = dir->create(dir, name + 1, 0);
            *name = '/';
        } else {
            f = dir->create(dir, g_path, 0);
        }
    }
    
    if (!f || !f->write) return false;
    
    int len = strlen(g_content);
    vfs_write(f, 0, (uint32_t)len, (uint8_t *)g_content);
    g_dirty = false;
    return true;
}

static void prompt_open(void) {
    printf("Open: ");
    char path[MAX_PATH];
    if (scanf_input(path, MAX_PATH) > 0) {
        /* Prepend /nova or /home if no leading slash */
        if (path[0] != '/') {
            memmove(path + 5, path, strlen(path) + 1);
            path[0] = '/';
            path[1] = 'n';
            path[2] = 'o';
            path[3] = 'v';
            path[4] = 'a';
        }
        if (load_file(path)) {
            clear_screen();
            draw_editor();
        } else {
            printf("\nFailed to open: %s\n", path);
        }
    }
}

static void prompt_save(void) {
    if (g_dirty) {
        printf("Save (y/n)? ");
        char resp[8];
        if (scanf_input(resp, 8) > 0 && (resp[0] == 'y' || resp[0] == 'Y')) {
            if (save_file()) {
                printf("Saved: %s\n", g_path);
            } else {
                printf("Save failed\n");
            }
        }
    } else {
        printf("No changes to save\n");
    }
}

static void handle_key(int key) {
    if (key == 'q' - 'a' + 128 && keyboard_state.ctrl) {
        if (g_dirty) {
            printf("Unsaved changes! Exit anyway? (y/n): ");
            char resp[8];
            if (scanf_input(resp, 8) > 0 && (resp[0] == 'y' || resp[0] == 'Y')) {
                exit(0);
            }
        } else {
            exit(0);
        }
        return;
    }
    
    if (key == 's' - 'a' + 128 && keyboard_state.ctrl) {
        prompt_save();
        return;
    }
    
    if (key == 'o' - 'a' + 128 && keyboard_state.ctrl) {
        prompt_open();
        return;
    }
    
    if (key == '\n' || key == '\r') {
        printf("\n");
        if (g_dirty || g_cursor_x < strlen(g_content)) {
            memmove(g_content + g_cursor_x + 61, g_content + g_cursor_x, 
                    strlen(g_content) - g_cursor_x + 1);
            memcpy(g_content + g_cursor_x, "                ", 16);
        }
        g_cursor_y++;
        g_dirty = true;
        return;
    }
    
    if (key >= 32 && key < 127) {
        memmove(g_content + g_cursor_x + 1, g_content + g_cursor_x,
                strlen(g_content) - g_cursor_x + 1);
        g_content[g_cursor_x] = (char)key;
        g_cursor_x++;
        g_dirty = true;
    }
}

int main(int argc, char **argv) {
    clear_screen();
    printf("MyOS Text Editor\n");
    printf("==================\n\n");
    
    /* Load file from argv if provided */
    if (argc > 1 && argv[1]) {
        if (load_file(argv[1])) {
            printf("Loaded: %s (%d bytes)\n", g_path, strlen(g_content));
        } else {
            printf("Failed to load: %s\n", argv[1]);
        }
    }
    
    draw_editor();
    
    while (1) {
        int key = keyboard_read();
        if (key >= 0) {
            handle_key(key);
            clear_screen();
            draw_editor();
        }
        vtty_poll();
    }
    
    return 0;
}