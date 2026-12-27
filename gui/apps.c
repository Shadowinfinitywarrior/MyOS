#include "apps.h"
#include "logo.h"
#include "theme.h"
#include "clipboard.h"
#include "text.h"
#include "term.h"
#include "util.h"
#include "../lib/string.h"
#include "../lib/printf.h"
#include "../kernel/heap.h"
#include "../fs/vfs.h"
#include "../kernel/process.h"
#include "../kernel/pmm.h"
#include "../kernel/timer.h"
#include "../drivers/rtc.h"
#include "../drivers/framebuffer.h"
#include "../drivers/speaker.h"
#include "../drivers/ac97.h"
#include "../drivers/mouse.h"
#include "../drivers/ata.h"
#include "../kernel/storage.h"
#include "../fs/ramfs.h"
#include "../drivers/virtio_blk.h"
#include "../drivers/driver.h"
#include "../kernel/power_net.h"
#include "../drivers/keyboard.h"
#include "desktop.h"
#include "login.h"
#include "widgets/widget.h"
#include "../net/dhcp.h"
#include "../drivers/virtio_net.h"
/***** file copy state *****/
typedef struct files_state {
    char        path[128];
    vfs_node_t *node;
    int         sel;
    int         sidebar_sel;
    uint32_t    last_click_time;
    int         last_click_row;
    char        status_msg[96];
    char        selected_filename[64];
    bool        selected_is_deb;
    bool        drop_highlight;   /* a drag-and-drop is hovering over us */
    char        edit_buf[64];     /* inline rename / new-file name buffer  */
    bool        editing;          /* an inline name edit owns the keyboard */
    bool        edit_new;         /* editing a brand-new file's name       */
    bool        confirm_delete;   /* Enter will delete the selection       */
} files_state_t;
/* *****/


/* A titled card panel inside a window */
static void panel(surface_t *s, const rect_t *area, const char *title) {
    ui_surface_card(s, area, title);
}

static int kv_line(surface_t *s, int y, const char *k, const char *v, int x, int w) {
    text_draw(s, font_ui(), x, y, k, TH_TEXT_SECONDARY);
    text_draw(s, font_mono(), x + w - text_width(font_mono(), v), y, v, TH_TEXT_PRIMARY);
    return y + 19;
}

/* Join a directory path and a child name into `out`. */
static void path_join(char *out, int cap, const char *dir, const char *name) {
    int n = 0;
    while (dir[n] && n < cap - 2) { out[n] = dir[n]; n++; }
    if (n > 0 && out[n - 1] != '/') out[n++] = '/';
    for (int i = 0; name[i] && n < cap - 1; i++) out[n++] = name[i];
    out[n] = 0;
}

/* ---- file copy (drag-and-drop / clipboard paste) ------------------------- */

/* Pick a destination name that does not collide with an existing entry. */
static void files_unique_name(vfs_node_t *dir, const char *base,
                              char *out, size_t cap) {
    if (cap == 0) return;
    if (!dir->finddir || !dir->finddir(dir, base)) {
        strncpy(out, base, cap - 1);
        out[cap - 1] = '\0';
        return;
    }
    char stem[48];
    size_t n = 0;
    while (base[n] && n + 1 < sizeof(stem)) { stem[n] = base[n]; n++; }
    stem[n] = '\0';
    for (int suffix = 1; suffix < 100; suffix++) {
        snprintf(out, cap, "%s.copy%d", stem, suffix);
        if (out[0] && (!dir->finddir || !dir->finddir(dir, out))) return;
    }
    snprintf(out, cap, "%s.copy", stem);
}

/* Copy the contents of `src` into a fresh entry in `dir`. */
static bool files_copy_into(vfs_node_t *dir, const char *name, vfs_node_t *src) {
    if (!dir || !name || !src || !(src->flags & VFS_FILE)) return false;
    if (src->length > 8u * 1024u * 1024u) return false;

    vfs_node_t *dst = NULL;
    if (dir->create) {
        if (dir->create(dir, name, 0644) != 0) return false;
        if (dir->finddir) dst = dir->finddir(dir, name);
    } else {
        /* ramfs directories expose no create hook; use its helper directly. */
        dst = ramfs_create_file(dir, name);
    }
    if (!dst) return false;

    uint8_t buf[512];
    uint32_t off = 0;
    while (off < src->length) {
        uint32_t chunk = src->length - off;
        if (chunk > sizeof(buf)) chunk = sizeof(buf);
        int got = vfs_read(src, off, chunk, buf);
        if (got <= 0) return false;
        if (vfs_write(dst, off, (uint32_t)got, buf) != got) return false;
        off += (uint32_t)got;
        if ((uint32_t)got < chunk) break;
    }
    return true;
}

extern int pkg_install_deb_file(const char *filepath);

/* Window title prefix, so the desktop drop hook can find the window. */
#define FILES_TITLE "Files"

static wm_window_t *files_window(void) {
    return wm_find_prefix(FILES_TITLE);
}

/* Copy the file at the VFS path `src` into the open Files directory. */
void app_files_drop_path(const char *src) {
    if (!src || !src[0]) return;

    wm_window_t *w = files_window();
    if (!w) {
        app_open_files();                 /* open one so the drop always lands */
        w = files_window();
        if (!w) return;
    }
    files_state_t *st = (files_state_t *)w->user;
    if (!st) return;

    vfs_node_t *node = vfs_resolve_path(src);
    if (!node) {
        snprintf(st->status_msg, sizeof(st->status_msg), "Drop failed: %s not found", src);
        wm_invalidate(w);
        return;
    }
    if (node->flags & VFS_DIRECTORY) {
        snprintf(st->status_msg, sizeof(st->status_msg), "Drop: %s is a folder", src);
        wm_invalidate(w);
        return;
    }

    const char *base = strrchr(src, '/');
    base = base ? base + 1 : src;
    char dstname[64];
    files_unique_name(st->node, base, dstname, sizeof(dstname));

    if (files_copy_into(st->node, dstname, node)) {
        snprintf(st->status_msg, sizeof(st->status_msg), "Copied %s to %s", dstname, st->path);
        st->sel = 0;
        st->drop_highlight = false;
        wm_invalidate(w);
    } else {
        snprintf(st->status_msg, sizeof(st->status_msg), "Copy failed: %s", dstname);
        wm_invalidate(w);
    }
}

void app_files_set_drop_highlight(bool on) {
    wm_window_t *w = files_window();
    if (!w) return;
    files_state_t *st = (files_state_t *)w->user;
    if (!st || st->drop_highlight == on) return;
    st->drop_highlight = on;
    wm_invalidate(w);
}


/* ---- Modern File Manager (NovaFS & Debian Package Integration) --------- */

/* Window title prefix, so the desktop drop hook can find the window. */
#define FILES_TITLE "Files"

typedef struct file_place {
    const char *name;
    const char *path;
    const char *badge;
    color_t     color;
} file_place_t;

static const file_place_t file_places[] = {
    { "NovaFS",   "/nova",                   "NOVA", RGB(0x00, 0xE5, 0xFF) },
    { "Root",     "/",                       "ROOT", RGB(0x7A, 0xA2, 0xF7) },
    { "Binaries", "/bin",                    "BIN",  RGB(0x2E, 0xCC, 0x71) },
    { "Packages", "/var/cache/apt/archives", "DEB",  RGB(0xE7, 0x4C, 0x3C) },
    { "Docs",     "/nova/docs",              "DOC",  RGB(0xF1, 0xC4, 0x0F) },
    { "Devices",  "/dev",                    "DEV",  RGB(0xBB, 0x9A, 0xF7) }
};
#define FILE_PLACES_COUNT 6

/* ---- Files CRUD: toolbar, context menu, inline rename -------------------- */

#define FILES_TOOL_H   30                  /* toolbar strip under the header */
#define FILES_BTN_W    76
#define FILES_BTN_H    22

/* A wg_menubar_t is the toolkit's routing + paint vehicle for dropdown menus.
 * The Files window keeps one with no tabs purely to host its context menu. */
static wg_menubar_t files_bar;
static wg_menu_t    files_ctx_menu;

/* The child directory entry shown on list row `row`, or NULL. */
static vfs_node_t *files_child_at(files_state_t *st, int row) {
    if (!st || !st->node || !st->node->readdir || row < 0) return NULL;
    /* Safety: verify row is within reasonable bounds */
    if (row > 1000) return NULL;
    return st->node->readdir(st->node, (uint32_t)row);
}

/* Re-resolve the directory after its entries changed and repaint. */
static void files_refresh(files_state_t *st, wm_window_t *w) {
    st->node = vfs_resolve_path(st->path);
    st->sel = 0;
    st->selected_filename[0] = '\0';
    st->selected_is_deb = false;
    wm_invalidate(w);
}

/* Create `name` in the open directory (novafs create hook, ramfs fallback).
 * Returns false when the inline editor should stay open for a retry. */
static bool files_commit_new(wm_window_t *w, files_state_t *st, const char *name) {
    if (!st->node) {
        snprintf(st->status_msg, sizeof(st->status_msg), "No directory open");
        return true;
    }
    if (!name || !name[0]) {
        snprintf(st->status_msg, sizeof(st->status_msg), "Name cannot be empty");
        return false;
    }
    if (st->node->finddir && st->node->finddir(st->node, name)) {
        snprintf(st->status_msg, sizeof(st->status_msg), "Already exists: %s", name);
        return false;
    }
    bool ok = false;
    if (st->node->create) {
        ok = (st->node->create(st->node, name, 0644) == 0);
    } else {
        ok = (ramfs_create_file(st->node, name) != NULL);
    }
    if (!ok) {
        snprintf(st->status_msg, sizeof(st->status_msg), "Create failed: %s", name);
        return false;
    }
    files_refresh(st, w);
    snprintf(st->status_msg, sizeof(st->status_msg), "Created %s", name);
    return true;
}

/* Rename the selected entry. No VFS rename hook exists, so copy the old entry
 * to the new name and unlink the original (which needs an unlink hook).
 * Returns false when the inline editor should stay open for a retry. */
static bool files_commit_rename(wm_window_t *w, files_state_t *st, const char *name) {
    vfs_node_t *child = files_child_at(st, st->sel);
    if (!child) {
        snprintf(st->status_msg, sizeof(st->status_msg), "Nothing selected");
        return true;
    }
    if (!name || !name[0]) {
        snprintf(st->status_msg, sizeof(st->status_msg), "Name cannot be empty");
        return false;
    }
    if (strcmp(name, child->name) == 0) return true;
    if (st->node->finddir && st->node->finddir(st->node, name)) {
        snprintf(st->status_msg, sizeof(st->status_msg), "Already exists: %s", name);
        return false;
    }
    if (!st->node->unlink) {
        snprintf(st->status_msg, sizeof(st->status_msg), "Rename not supported on this volume");
        return true;
    }
    if (!files_copy_into(st->node, name, child)) {
        snprintf(st->status_msg, sizeof(st->status_msg), "Rename failed: %s", name);
        return true;
    }
    if (st->node->unlink(st->node, child->name) != 0) {
        snprintf(st->status_msg, sizeof(st->status_msg), "Rename failed: %s", name);
        return true;
    }
    files_refresh(st, w);
    snprintf(st->status_msg, sizeof(st->status_msg), "Renamed to %s", name);
    return true;
}

/* Delete the selected entry (files only; deleting a folder is refused). */
static void files_commit_delete(wm_window_t *w, files_state_t *st) {
    vfs_node_t *child = files_child_at(st, st->sel);
    if (!child) {
        snprintf(st->status_msg, sizeof(st->status_msg), "Nothing to delete");
        return;
    }
    if (child->flags & VFS_DIRECTORY) {
        snprintf(st->status_msg, sizeof(st->status_msg), "Folders cannot be deleted");
        return;
    }
    if (!st->node->unlink) {
        snprintf(st->status_msg, sizeof(st->status_msg), "Delete not supported on this volume");
        return;
    }
    if (st->node->unlink(st->node, child->name) != 0) {
        snprintf(st->status_msg, sizeof(st->status_msg), "Delete failed: %s", child->name);
        return;
    }
    char gone[64];
    strncpy(gone, child->name, sizeof(gone) - 1);
    gone[sizeof(gone) - 1] = '\0';
    files_refresh(st, w);
    snprintf(st->status_msg, sizeof(st->status_msg), "Deleted %s", gone);
}

/* Arm the inline editor for the selected row, or for a brand-new file. */
static void files_begin_edit(wm_window_t *w, files_state_t *st, bool new_file) {
    st->edit_new = new_file;
    st->editing = true;
    st->confirm_delete = false;
    st->edit_buf[0] = '\0';
    if (!new_file) {
        vfs_node_t *child = files_child_at(st, st->sel);
        if (!child) {
            st->editing = false;
            snprintf(st->status_msg, sizeof(st->status_msg), "Select a file to rename");
            wm_invalidate(w);
            return;
        }
        strncpy(st->edit_buf, child->name, sizeof(st->edit_buf) - 1);
        st->edit_buf[sizeof(st->edit_buf) - 1] = '\0';
        snprintf(st->status_msg, sizeof(st->status_msg),
                 "Rename %s: Enter commits, Esc cancels", child->name);
    } else {
        snprintf(st->status_msg, sizeof(st->status_msg),
                 "New file: type a name, Enter creates");
    }
    wm_invalidate(w);
}

/* "name • type • size" for the selected row, for the properties line. */
static void files_properties(files_state_t *st, char *out, size_t cap) {
    if (!out || cap == 0) return;
    vfs_node_t *child = files_child_at(st, st->sel);
    if (!child) { out[0] = '\0'; return; }
    bool is_dir = (child->flags & VFS_DIRECTORY) != 0;
    const char *type = is_dir ? "Folder"
                    : (strstr(child->name, ".deb") ? "Debian Package" : "Document");
    char size[24];
    if (is_dir) {
        strcpy(size, "--");
    } else if (child->length >= 1024u * 1024u) {
        snprintf(size, sizeof(size), "%u MB", child->length / (1024u * 1024u));
    } else if (child->length >= 1024u) {
        snprintf(size, sizeof(size), "%u KB", child->length / 1024u);
    } else {
        snprintf(size, sizeof(size), "%u B", child->length);
    }
    snprintf(out, cap, "%s  •  %s  •  %s", child->name, type, size);
}

static void files_ctx_open(wg_widget_t *w, void *user) {
    (void)w;
    wm_window_t *win = (wm_window_t *)user;
    if (!win || !win->user) return;
    files_state_t *st = (files_state_t *)win->user;
    vfs_node_t *child = files_child_at(st, st->sel);
    if (!child) {
        snprintf(st->status_msg, sizeof(st->status_msg), "Nothing selected");
        wm_invalidate(win);
        return;
    }
    if (child->flags & VFS_DIRECTORY) {
        char newpath[128];
        path_join(newpath, sizeof(newpath), st->path, child->name);
        vfs_node_t *n = vfs_resolve_path(newpath);
        if (n) {
            strncpy(st->path, newpath, sizeof(st->path) - 1);
            st->path[sizeof(st->path) - 1] = '\0';
            st->node = n;
            st->sel = 0;
            st->selected_filename[0] = '\0';
            st->status_msg[0] = '\0';
        } else {
            snprintf(st->status_msg, sizeof(st->status_msg), "Cannot open %s", child->name);
        }
    } else if (strstr(child->name, ".deb") != NULL) {
        char deb_path[160];
        path_join(deb_path, sizeof(deb_path), st->path, child->name);
        pkg_install_deb_file(deb_path);
        snprintf(st->status_msg, sizeof(st->status_msg), "Package installed: %s", child->name);
    } else {
        snprintf(st->status_msg, sizeof(st->status_msg), "No application opens %s", child->name);
    }
    wm_invalidate(win);
}

static void files_ctx_rename(wg_widget_t *w, void *user) {
    (void)w;
    wm_window_t *win = (wm_window_t *)user;
    if (win && win->user) files_begin_edit(win, (files_state_t *)win->user, false);
}

static void files_ctx_delete(wg_widget_t *w, void *user) {
    (void)w;
    wm_window_t *win = (wm_window_t *)user;
    if (!win || !win->user) return;
    files_state_t *st = (files_state_t *)win->user;
    st->confirm_delete = true;
    snprintf(st->status_msg, sizeof(st->status_msg), "Press Enter to confirm delete");
    wm_invalidate(win);
}

static void files_ctx_copy_path(wg_widget_t *w, void *user) {
    (void)w;
    wm_window_t *win = (wm_window_t *)user;
    if (!win || !win->user) return;
    files_state_t *st = (files_state_t *)win->user;
    vfs_node_t *child = files_child_at(st, st->sel);
    if (!child) {
        snprintf(st->status_msg, sizeof(st->status_msg), "Nothing selected");
        wm_invalidate(win);
        return;
    }
    char full[160];
    path_join(full, sizeof(full), st->path, child->name);
    clipboard_set_text(full);
    snprintf(st->status_msg, sizeof(st->status_msg), "Copied path: %s", full);
    wm_invalidate(win);
}

/* Open the right-click context menu for a file row at (x, y) screen coords. */
static void files_open_ctx(wm_window_t *w, int x, int y) {
    wg_menu_t *m = &files_ctx_menu;
    m->title = "File"; m->item_count = 0;
    m->items[m->item_count++] = (wg_menu_item_t){ "Open", NULL, false, false, true, NULL, files_ctx_open, w };
    m->items[m->item_count++] = (wg_menu_item_t){ "Rename", NULL, false, false, true, NULL, files_ctx_rename, w };
    m->items[m->item_count++] = (wg_menu_item_t){ "Delete", NULL, false, false, true, NULL, files_ctx_delete, w };
    m->items[m->item_count++] = (wg_menu_item_t){ "", NULL, true, false, true, NULL, NULL, NULL };
    m->items[m->item_count++] = (wg_menu_item_t){ "Copy Path", NULL, false, false, true, NULL, files_ctx_copy_path, w };
    /* Keep g_active_bar NULL: the bar hosts no tabs, and the toolkit's
     * arrow-key tab switch divides by the tab count. */
    wg_menubar_activate(NULL);
    wg_menu_open(m, x, y);
    wm_invalidate(w);
}

static void files_paint(wm_window_t *w, surface_t *s, const rect_t *c) {
    files_state_t *st = (files_state_t *)w->user;
    if (!st) return;

    /* Base Window Background */
    surface_fill_rect(s, c, RGB(0x13, 0x16, 0x20));

    /* Drop highlight while a drag-and-drop hovers over this window. */
    if (st->drop_highlight) {
        rect_t hl = { c->x + 2, c->y + 2, c->w - 4, c->h - 4 };
        surface_rounded_outline(s, &hl, 6, TH_ACCENT_PRIMARY, 2);
    }

    /* 1. Header & Navigation Toolbar (y: 0 to 36) */
    rect_t hdr = { c->x, c->y, c->w, 36 };
    surface_fill_rect(s, &hdr, RGB(0x1A, 0x1F, 0x2C));
    rect_t hdr_line = { c->x, c->y + 35, c->w, 1 };
    surface_fill_rect(s, &hdr_line, RGB(0x2B, 0x33, 0x47));

    /* "Up" Navigation Button */
    rect_t btn_up = { c->x + 8, c->y + 6, 32, 24 };
    surface_rounded_fill(s, &btn_up, 4, RGB(0x25, 0x2C, 0x3D));
    surface_rounded_outline(s, &btn_up, 4, RGB(0x3B, 0x46, 0x5E), 1);
    text_draw(s, font_bold(), btn_up.x + 10, btn_up.y + 4, "^", RGB(0x00, 0xD2, 0xFF));

    /* Refresh Button */
    rect_t btn_ref = { c->x + 44, c->y + 6, 28, 24 };
    surface_rounded_fill(s, &btn_ref, 4, RGB(0x25, 0x2C, 0x3D));
    surface_rounded_outline(s, &btn_ref, 4, RGB(0x3B, 0x46, 0x5E), 1);
    text_draw(s, font_bold(), btn_ref.x + 8, btn_ref.y + 4, "o", RGB(0x2E, 0xCC, 0x71));

    /* Path Breadcrumb Box */
    int path_w = c->w - 200;
    if (path_w < 120) path_w = 120;
    rect_t pathbar = { c->x + 76, c->y + 6, path_w, 24 };
    surface_rounded_fill(s, &pathbar, 5, RGB(0x0F, 0x12, 0x19));
    surface_rounded_outline(s, &pathbar, 5, RGB(0x2F, 0x3A, 0x50), 1);
    text_draw(s, font_mono(), pathbar.x + 8, pathbar.y + 5, st->path, RGB(0x00, 0xE5, 0xFF));

    /* "Install .deb" Action Button */
    rect_t btn_inst = { c->x + 80 + path_w, c->y + 6, c->w - (88 + path_w), 24 };
    if (btn_inst.w > 40) {
        color_t inst_bg = st->selected_is_deb ? RGB(0x1B, 0x6E, 0x3E) : RGB(0x22, 0x28, 0x38);
        color_t inst_txt = st->selected_is_deb ? RGB(0x52, 0xE8, 0x8C) : RGB(0x6E, 0x7E, 0x94);
        surface_rounded_fill(s, &btn_inst, 4, inst_bg);
        surface_rounded_outline(s, &btn_inst, 4, st->selected_is_deb ? RGB(0x2E, 0xCC, 0x71) : RGB(0x35, 0x40, 0x54), 1);
        text_draw(s, font_bold(), btn_inst.x + (btn_inst.w - 76) / 2, btn_inst.y + 5, "Install .deb", inst_txt);
    }

    /* 1b. CRUD Toolbar (y: 36 to 66): New File / Rename / Delete + properties */
    rect_t toolbar = { c->x, c->y + 36, c->w, FILES_TOOL_H };
    surface_fill_rect(s, &toolbar, RGB(0x15, 0x18, 0x22));
    rect_t tb_line = { c->x, c->y + 66, c->w, 1 };
    surface_fill_rect(s, &tb_line, RGB(0x2B, 0x33, 0x47));

    int tb_main_x = c->x + 140;
    vfs_node_t *tb_sel = files_child_at(st, st->sel);
    bool tb_has_file = (tb_sel != NULL) && !(tb_sel->flags & VFS_DIRECTORY);

    rect_t btn_new = { tb_main_x + 8,   c->y + 40, FILES_BTN_W, FILES_BTN_H };
    rect_t btn_ren = { tb_main_x + 92,  c->y + 40, FILES_BTN_W, FILES_BTN_H };
    rect_t btn_del = { tb_main_x + 176, c->y + 40, FILES_BTN_W, FILES_BTN_H };

    surface_rounded_fill(s, &btn_new, 4, RGB(0x25, 0x2C, 0x3D));
    surface_rounded_outline(s, &btn_new, 4, RGB(0x3B, 0x46, 0x5E), 1);
    text_draw(s, font_bold(), btn_new.x + (btn_new.w - text_width(font_bold(), "New File")) / 2,
              btn_new.y + 4, "New File", RGB(0x52, 0xE8, 0x8C));

    surface_rounded_fill(s, &btn_ren, 4, tb_has_file ? RGB(0x25, 0x2C, 0x3D) : RGB(0x22, 0x28, 0x38));
    surface_rounded_outline(s, &btn_ren, 4, tb_has_file ? RGB(0x3B, 0x46, 0x5E) : RGB(0x35, 0x40, 0x54), 1);
    text_draw(s, font_bold(), btn_ren.x + (btn_ren.w - text_width(font_bold(), "Rename")) / 2,
              btn_ren.y + 4, "Rename", tb_has_file ? RGB(0xF1, 0xC4, 0x0F) : RGB(0x6E, 0x7E, 0x94));

    bool del_armed = st->confirm_delete;
    surface_rounded_fill(s, &btn_del, 4,
                         del_armed ? RGB(0x3A, 0x22, 0x28) : (tb_has_file ? RGB(0x25, 0x2C, 0x3D) : RGB(0x22, 0x28, 0x38)));
    surface_rounded_outline(s, &btn_del, 4,
                            del_armed ? RGB(0xE7, 0x4C, 0x3C) : (tb_has_file ? RGB(0x3B, 0x46, 0x5E) : RGB(0x35, 0x40, 0x54)), 1);
    text_draw(s, font_bold(), btn_del.x + (btn_del.w - text_width(font_bold(), "Delete")) / 2,
              btn_del.y + 4, "Delete",
              del_armed ? RGB(0xFF, 0x7B, 0x72) : (tb_has_file ? RGB(0xFF, 0x7B, 0x72) : RGB(0x6E, 0x7E, 0x94)));

    /* Properties line for the selection, right-aligned past the buttons. */
    char props[96];
    files_properties(st, props, sizeof(props));
    if (props[0]) {
        int px = c->x + c->w - 12 - text_width(font_mono(), props);
        if (px >= btn_del.x + btn_del.w + 16)
            text_draw(s, font_mono(), px, c->y + 45, props, RGB(0x9E, 0xAE, 0xC4));
    }

    /* 2. Left Places / Bookmarks Sidebar (Width: 140px) */
    int sb_w = 140;
    rect_t sidebar = { c->x, c->y + 66, sb_w, c->h - 90 };
    surface_fill_rect(s, &sidebar, RGB(0x15, 0x18, 0x22));
    rect_t sb_line = { c->x + sb_w - 1, c->y + 66, 1, c->h - 90 };
    surface_fill_rect(s, &sb_line, RGB(0x25, 0x2D, 0x3D));

    text_draw(s, font_bold(), c->x + 12, c->y + 76, "PLACES", RGB(0x6A, 0x7B, 0x94));

    int s_y = c->y + 96;
    for (int i = 0; i < FILE_PLACES_COUNT; i++) {
        rect_t item = { c->x + 6, s_y, sb_w - 12, 26 };
        bool active = (strcmp(st->path, file_places[i].path) == 0);
        if (active) {
            surface_rounded_fill(s, &item, 5, RGB(0x23, 0x2C, 0x3F));
            surface_rounded_outline(s, &item, 5, RGB(0x00, 0xD2, 0xFF), 1);
        }

        /* Badge */
        rect_t badge = { item.x + 6, item.y + 5, 34, 16 };
        surface_rounded_fill(s, &badge, 3, RGB(0x10, 0x14, 0x1D));
        text_draw(s, font_mono(), badge.x + 4, badge.y + 2, file_places[i].badge, file_places[i].color);

        text_draw(s, font_ui(), item.x + 46, item.y + 5, file_places[i].name,
                  active ? RGB(0xFF, 0xFF, 0xFF) : RGB(0x9E, 0xAE, 0xC4));

        s_y += 30;
    }

    /* 3. Main File List View */
    int main_x = c->x + sb_w;
    int main_w = c->w - sb_w;
    int main_y = c->y + 66;
    int main_h = c->h - 90;

    /* Column Header */
    rect_t list_hdr = { main_x, main_y, main_w, 22 };
    surface_fill_rect(s, &list_hdr, RGB(0x18, 0x1D, 0x28));
    text_draw(s, font_bold(), main_x + 12, main_y + 4, "Name", RGB(0x76, 0x88, 0xA2));
    text_draw(s, font_bold(), main_x + main_w - 180, main_y + 4, "Type", RGB(0x76, 0x88, 0xA2));
    text_draw(s, font_bold(), main_x + main_w - 75, main_y + 4, "Size", RGB(0x76, 0x88, 0xA2));

    if (!st->node) {
        text_draw(s, font_ui(), main_x + 20, main_y + 36, "Cannot open directory", RGB(0xE7, 0x4C, 0x3C));
        return;
    }

    int row_y = main_y + 26;
    int row_h = 24;
    int max_rows = (main_h - 30) / row_h;
    if (max_rows < 1) max_rows = 1;
    int idx = 0;
    int total_files = 0;

    /* Safety limit on directory enumeration */
    for (int i = 0; st->node && st->node->readdir && i < 1000; i++) {
        vfs_node_t *child = st->node->readdir(st->node, (uint32_t)i);
        if (!child) break;
        total_files++;

        if (idx < max_rows) {
            bool is_sel = (idx == st->sel);
            if (is_sel) {
                rect_t hl = { main_x + 4, row_y - 2, main_w - 8, row_h };
                surface_rounded_fill(s, &hl, 4, RGB(0x22, 0x2E, 0x44));
                surface_rounded_outline(s, &hl, 4, RGB(0x00, 0xD2, 0xFF), 1);
                strncpy(st->selected_filename, child->name, sizeof(st->selected_filename) - 1);
                st->selected_filename[sizeof(st->selected_filename) - 1] = '\0';
                st->selected_is_deb = (strstr(child->name, ".deb") != NULL);
            }

            bool is_dir = (child->flags & VFS_DIRECTORY) != 0;
            bool is_deb = (strstr(child->name, ".deb") != NULL);
            bool is_exec = (!is_dir && !is_deb && (strcmp(st->path, "/bin") == 0 || strcmp(st->path, "/nova/apps") == 0));

            /* Colorful File Type Icons */
            if (is_dir) {
                /* Folder Icon */
                rect_t folder = { main_x + 12, row_y + 4, 14, 10 };
                surface_rounded_fill(s, &folder, 2, RGB(0xFA, 0xB0, 0x05));
                rect_t tab = { main_x + 13, row_y + 2, 6, 4 };
                surface_fill_rect(s, &tab, RGB(0xFA, 0xB0, 0x05));
            } else if (is_deb) {
                /* Package Icon */
                rect_t box = { main_x + 12, row_y + 2, 13, 13 };
                surface_rounded_fill(s, &box, 2, RGB(0xE7, 0x4C, 0x3C));
                text_draw(s, font_mono(), main_x + 14, row_y + 3, "P", RGB(0xFF, 0xFF, 0xFF));
            } else if (is_exec) {
                /* Executable Binary Icon */
                rect_t exe = { main_x + 12, row_y + 2, 13, 13 };
                surface_rounded_fill(s, &exe, 3, RGB(0x2E, 0xCC, 0x71));
                text_draw(s, font_bold(), main_x + 15, row_y + 2, "*", RGB(0xFF, 0xFF, 0xFF));
            } else {
                /* Document File Icon */
                rect_t page = { main_x + 13, row_y + 2, 11, 13 };
                surface_rounded_fill(s, &page, 1, RGB(0x3B, 0x82, 0xF6));
            }

            /* Filename (swapped for an inline field while renaming this row) */
            bool row_editing = st->editing && !st->edit_new && idx == st->sel;
            color_t name_color = is_deb ? RGB(0xFF, 0x7B, 0x72) : (is_dir ? RGB(0xFF, 0xE0, 0x82) : RGB(0xF0, 0xF6, 0xFC));
            if (!row_editing)
                text_draw(s, font_ui(), main_x + 34, row_y + 2, child->name, name_color);

            /* File Type String */
            const char *type_str = is_dir ? "Folder" : (is_deb ? "Debian Package" : (is_exec ? "Executable" : "Document"));
            text_draw(s, font_ui(), main_x + main_w - 180, row_y + 2, type_str, RGB(0x7D, 0x8D, 0xA2));

            /* Size String */
            char sizebuf[32];
            if (!is_dir) {
                if (child->length >= 1024 * 1024)
                    snprintf(sizebuf, sizeof(sizebuf), "%u MB", child->length / (1024 * 1024));
                else if (child->length >= 1024)
                    snprintf(sizebuf, sizeof(sizebuf), "%u KB", child->length / 1024);
                else
                    snprintf(sizebuf, sizeof(sizebuf), "%u B", child->length);
            } else {
                strcpy(sizebuf, "--");
            }
            text_draw(s, font_mono(), main_x + main_w - 75, row_y + 2, sizebuf, RGB(0x7D, 0x8D, 0xA2));

            /* Inline rename field over this row */
            if (row_editing) {
                int fw = main_w - 228;
                if (fw < 60) fw = 60;
                rect_t fld = { main_x + 32, row_y - 2, fw, 20 };
                surface_rounded_fill(s, &fld, 3, RGB(0x0F, 0x12, 0x19));
                surface_rounded_outline(s, &fld, 3, TH_ACCENT_PRIMARY, 1);
                text_draw(s, font_mono(), fld.x + 6, fld.y + 3, st->edit_buf, RGB(0xF0, 0xF6, 0xFC));
                if ((timer_get_ms() / 500) % 2 == 0) {
                    rect_t crt = { fld.x + 6 + text_width(font_mono(), st->edit_buf),
                                   fld.y + 4, 2, fld.h - 8 };
                    surface_fill_rect(s, &crt, TH_ACCENT_PRIMARY);
                }
            }

            row_y += row_h;
            idx++;
        }
    }

    if (total_files == 0) {
        text_draw(s, font_ui(), main_x + 20, main_y + 36, "(Folder is empty)", RGB(0x6E, 0x7E, 0x94));
    }

    /* Inline "New File" entry: an extra editable row below the list. */
    if (st->editing && st->edit_new && row_y + 24 < c->y + c->h - 30) {
        rect_t hl = { main_x + 4, row_y - 2, main_w - 8, row_h };
        surface_rounded_fill(s, &hl, 4, RGB(0x22, 0x2E, 0x44));
        surface_rounded_outline(s, &hl, 4, TH_ACCENT_PRIMARY, 1);
        int fw = main_w - 228;
        if (fw < 60) fw = 60;
        rect_t fld = { main_x + 32, row_y - 2, fw, 20 };
        surface_rounded_fill(s, &fld, 3, RGB(0x0F, 0x12, 0x19));
        surface_rounded_outline(s, &fld, 3, TH_ACCENT_PRIMARY, 1);
        bool typed = st->edit_buf[0] != '\0';
        text_draw(s, font_mono(), fld.x + 6, fld.y + 3,
                  typed ? st->edit_buf : "(new file name)",
                  typed ? RGB(0xF0, 0xF6, 0xFC) : RGB(0x6E, 0x7E, 0x94));
        if ((timer_get_ms() / 500) % 2 == 0) {
            rect_t crt = { fld.x + 6 + text_width(font_mono(),
                               typed ? st->edit_buf : "(new file name)"),
                           fld.y + 4, 2, fld.h - 8 };
            surface_fill_rect(s, &crt, TH_ACCENT_PRIMARY);
        }
    }

    /* 4. Footer & Status Bar */
    rect_t footer = { c->x, c->y + c->h - 24, c->w, 24 };
    surface_fill_rect(s, &footer, RGB(0x16, 0x19, 0x24));
    rect_t ft_line = { c->x, c->y + c->h - 24, c->w, 1 };
    surface_fill_rect(s, &ft_line, RGB(0x28, 0x30, 0x42));

    if (st->status_msg[0] != '\0') {
        text_draw(s, font_bold(), c->x + 12, footer.y + 4, st->status_msg, RGB(0x2E, 0xCC, 0x71));
    } else if (strncmp(st->path, "/nova", 5) == 0) {
        text_draw(s, font_ui(), c->x + 12, footer.y + 4,
                  "Volume: NovaFS Extent Volume (4 MB Unified Filesystem)", RGB(0x00, 0xD2, 0xFF));
    } else {
        text_draw(s, font_ui(), c->x + 12, footer.y + 4, "Ready", RGB(0x7D, 0x8D, 0xA2));
    }

    char count_str[32];
    snprintf(count_str, sizeof(count_str), "%d items", total_files);
    text_draw(s, font_ui(), c->x + c->w - 80, footer.y + 4, count_str, RGB(0x7D, 0x8D, 0xA2));
}

static bool files_event(wm_window_t *w, const gui_event_t *e) {
    files_state_t *st = (files_state_t *)w->user;
    if (!st || !e) return false;
    rect_t c;
    wm_client_screen_rect(w, &c);

    /* The right-click context menu (or an inline edit) owns input while open.
     * The desktop routes menu events first when this window hosts the bar;
     * this is the fallback for when no other bar is installed. */
    if (wg_menu_any_open() && wg_menubar_event(&files_bar, e)) {
        wm_invalidate(w);
        return true;
    }

    if (e->type == EV_MOUSE_DOWN) {
        int mx = e->x, my = e->y;

        /* A click anywhere cancels an inline edit or an armed delete. */
        st->confirm_delete = false;
        if (st->editing) {
            st->editing = false;
            snprintf(st->status_msg, sizeof(st->status_msg),
                     st->edit_new ? "New file cancelled" : "Rename cancelled");
            wm_invalidate(w);
        }

        /* Right click on a file row: select it and open its context menu. */
        if (e->button == 1) {
            int rmx = c.x + 140;
            int rly = c.y + 66 + 26;
            if (mx >= rmx && mx < c.x + c.w && my >= rly && my < c.y + c.h - 24 &&
                st->node && st->node->readdir) {
                int row = (my - rly) / 24;
                vfs_node_t *child = st->node->readdir(st->node, (uint32_t)row);
                if (child) {
                    st->sel = row;
                    files_open_ctx(w, mx, my);
                    return true;
                }
            }
            return true;    /* swallow right clicks elsewhere in the client */
        }

        /* Click on "Up" button (c->x + 8, c->y + 6, 32, 24) */
        if (mx >= c.x + 8 && mx <= c.x + 40 && my >= c.y + 6 && my <= c.y + 30) {
            int n = (int)strlen(st->path);
            while (n > 1 && st->path[n - 1] != '/') n--;
            if (n > 1) n--;
            st->path[n] = '\0';
            if (st->path[0] == '\0') strcpy(st->path, "/");
            st->node = vfs_resolve_path(st->path);
            st->sel = 0;
            st->status_msg[0] = '\0';
            wm_invalidate(w);
            return true;
        }

        /* Click on Refresh button (c->x + 44, c->y + 6, 28, 24) */
        if (mx >= c.x + 44 && mx <= c.x + 72 && my >= c.y + 6 && my <= c.y + 30) {
            st->node = vfs_resolve_path(st->path);
            st->status_msg[0] = '\0';
            wm_invalidate(w);
            return true;
        }

        /* Click on "Install .deb" button */
        int path_w = c.w - 200;
        if (path_w < 120) path_w = 120;
        rect_t btn_inst = { c.x + 80 + path_w, c.y + 6, c.w - (88 + path_w), 24 };
        if (rect_contains_point(&btn_inst, mx, my) && st->selected_is_deb) {
            char deb_path[160];
            path_join(deb_path, sizeof(deb_path), st->path, st->selected_filename);
            pkg_install_deb_file(deb_path);
            snprintf(st->status_msg, sizeof(st->status_msg), "Package installed: %s", st->selected_filename);
            wm_invalidate(w);
            return true;
        }

        /* CRUD toolbar buttons (strip below the header, y: 40 to 62) */
        int tmx = c.x + 148;
        if (my >= c.y + 40 && my <= c.y + 62) {
            if (mx >= tmx && mx <= tmx + FILES_BTN_W) {                 /* New File */
                files_begin_edit(w, st, true);
                return true;
            }
            if (mx >= tmx + 84 && mx <= tmx + 84 + FILES_BTN_W) {       /* Rename */
                files_begin_edit(w, st, false);
                return true;
            }
            if (mx >= tmx + 168 && mx <= tmx + 168 + FILES_BTN_W) {     /* Delete */
                vfs_node_t *child = files_child_at(st, st->sel);
                if (child) {
                    st->confirm_delete = true;
                    snprintf(st->status_msg, sizeof(st->status_msg), "Press Enter to confirm delete");
                } else {
                    snprintf(st->status_msg, sizeof(st->status_msg), "Nothing to delete");
                }
                wm_invalidate(w);
                return true;
            }
        }

        /* Click on Left Places / Bookmarks Sidebar (x < c.x + 140) */
        if (mx >= c.x && mx < c.x + 140 && my >= c.y + 96 && my < c.y + 96 + FILE_PLACES_COUNT * 30) {
            int place_idx = (my - (c.y + 96)) / 30;
            if (place_idx >= 0 && place_idx < FILE_PLACES_COUNT) {
                strncpy(st->path, file_places[place_idx].path, sizeof(st->path) - 1);
                st->path[sizeof(st->path) - 1] = '\0';
                st->node = vfs_resolve_path(st->path);
                st->sel = 0;
                st->status_msg[0] = '\0';
                wm_invalidate(w);
                return true;
            }
        }

        /* Click on File Row in Main List View */
        int main_x = c.x + 140;
        int list_y0 = c.y + 66 + 26;
        if (mx >= main_x && mx < c.x + c.w && my >= list_y0 && my < c.y + c.h - 24) {
            int row = (my - list_y0) / 24;
            if (row < 0) row = 0;
            if (st->node && st->node->readdir) {
                vfs_node_t *child = st->node->readdir(st->node, (uint32_t)row);
                if (child) {
                    uint32_t now = timer_get_ticks();
                    bool is_double_click = (row == st->last_click_row && (now - st->last_click_time < 35));
                    st->last_click_time = now;
                    st->last_click_row = row;
                    st->sel = row;

                    if (is_double_click) {
                        if (child->flags & VFS_DIRECTORY) {
                            /* Open directory */
                            char newpath[128];
                            path_join(newpath, sizeof(newpath), st->path, child->name);
                            vfs_node_t *n = vfs_resolve_path(newpath);
                            if (n) {
                                strncpy(st->path, newpath, sizeof(st->path) - 1);
                                st->path[sizeof(st->path) - 1] = '\0';
                                st->node = n;
                                st->sel = 0;
                                st->status_msg[0] = '\0';
                            } else {
                                snprintf(st->status_msg, sizeof(st->status_msg), "Cannot open %s", child->name);
                            }
                        } else if (strstr(child->name, ".deb") != NULL) {
                            /* Double click on .deb installs the package! */
                            char deb_path[160];
                            path_join(deb_path, sizeof(deb_path), st->path, child->name);
                            pkg_install_deb_file(deb_path);
                            snprintf(st->status_msg, sizeof(st->status_msg), "Installed: %s", child->name);
                        }
                    }
                    wm_invalidate(w);
                    return true;
                }
            }
        }
    }

    /* Inline name editing swallows every key until Enter or Esc. */
    if (e->type == EV_KEY_DOWN && st->editing) {
        if (e->keycode == GUIKEY_ESCAPE) {
            st->editing = false;
            snprintf(st->status_msg, sizeof(st->status_msg),
                     st->edit_new ? "New file cancelled" : "Rename cancelled");
            wm_invalidate(w);
            return true;
        }
        if (e->keycode == GUIKEY_ENTER || e->ascii == '\r') {
            bool new_file = st->edit_new;
            bool done = new_file ? files_commit_new(w, st, st->edit_buf)
                                 : files_commit_rename(w, st, st->edit_buf);
            st->editing = !done;    /* keep the field open on a retryable error */
            wm_invalidate(w);
            return true;
        }
        if (e->keycode == GUIKEY_BACKSPACE || e->ascii == '\b') {
            int n = (int)strlen(st->edit_buf);
            if (n > 0) st->edit_buf[n - 1] = '\0';
            wm_invalidate(w);
            return true;
        }
        if (e->ascii >= 32 && e->ascii < 127) {
            int n = (int)strlen(st->edit_buf);
            if (n < (int)sizeof(st->edit_buf) - 1) {
                st->edit_buf[n] = (char)e->ascii;
                st->edit_buf[n + 1] = '\0';
            }
            wm_invalidate(w);
            return true;
        }
        return true;    /* swallow the rest (arrows, tab, ...) */
    }

    /* Delete confirmation: Enter removes the selection, Esc cancels. */
    if (e->type == EV_KEY_DOWN && st->confirm_delete) {
        if (e->keycode == GUIKEY_ENTER || e->ascii == '\r') {
            st->confirm_delete = false;
            files_commit_delete(w, st);
            wm_invalidate(w);
            return true;
        }
        if (e->keycode == GUIKEY_ESCAPE) {
            st->confirm_delete = false;
            snprintf(st->status_msg, sizeof(st->status_msg), "Delete cancelled");
            wm_invalidate(w);
            return true;
        }
    }

    /* Keyboard clipboard support: Ctrl+C copies the selected file's path and
     * Ctrl+V pastes it into the open directory (the keyboard fallback for a
     * drop, since a copy of a file needs no mouse). */
    if (e->type == EV_KEY_DOWN && (e->modifiers & KMOD_CTRL)) {
        if (e->keycode == KEY_C) {
            if (st->selected_filename[0] == '\0') {
                snprintf(st->status_msg, sizeof(st->status_msg), "Nothing selected");
                wm_invalidate(w);
                return true;
            }
            char full[160];
            path_join(full, sizeof(full), st->path, st->selected_filename);
            clipboard_set_text(full);
            snprintf(st->status_msg, sizeof(st->status_msg), "Copied path: %s", full);
            wm_invalidate(w);
            return true;
        }
        if (e->keycode == KEY_V) {
            const char *clip = clipboard_get_text();
            if (clip && clip[0] && vfs_resolve_path(clip) &&
                !(vfs_resolve_path(clip)->flags & VFS_DIRECTORY)) {
                app_files_drop_path(clip);
                return true;
            }
            snprintf(st->status_msg, sizeof(st->status_msg), "No file in clipboard");
            wm_invalidate(w);
            return true;
        }
    }

    return false;
}

static void files_on_close(wm_window_t *w) {
    files_state_t *st = (files_state_t *)w->user;
    if (!st) return;
    kfree(st);
    w->user = NULL;
}

void app_open_files(void) {
    wm_window_t *w = wm_create("Files — Storage & Package Manager", 160, 120, 560, 400);
    if (!w) {
        kprintf("[FILES] Failed to create window\n");
        return;
    }
    files_state_t *st = kzalloc(sizeof(files_state_t));
    if (!st) {
        kprintf("[FILES] Failed to allocate state\n");
        wm_destroy(w);
        return;
    }
    strcpy(st->path, "/nova");
    st->node = vfs_resolve_path("/nova");
    if (!st->node) {
        kprintf("[FILES] Failed to resolve /nova, trying /\n");
        strcpy(st->path, "/");
        st->node = vfs_resolve_path("/");
    }
    if (!st->node) {
        kprintf("[FILES] Failed to resolve root directory\n");
        kfree(st);
        wm_destroy(w);
        return;
    }
    w->user = st;
    w->paint = files_paint;
    w->event = files_event;
    w->on_close = files_on_close;
    /* Host the right-click menu: the bar itself has no tabs and stays blank,
     * but the desktop paints and routes the open menu stack through it. */
    wg_menubar_init(&files_bar, rect_make(0, 0, 1, WM_MENUBAR_H));
    desktop_set_menu_bar(w, &files_bar);
    kprintf("[FILES] Window opened successfully\n");
}

/* ---- About --------------------------------------------------------------- */

/* ---- About: menu bar demo ---------------------------------------------- */

static wm_window_t    *about_win;
static wg_menubar_t    about_bar;
static wg_menu_t       about_file_menu;
static wg_menu_t       about_view_menu;
static wg_menu_t       about_help_menu;
static bool            about_grid_on;

static void about_close_action(wg_widget_t *w, void *user) {
    (void)w; (void)user;
    if (about_win) wm_destroy(about_win);
    about_win = NULL;
    desktop_set_menu_bar(NULL, NULL);
}

static void about_grid_action(wg_widget_t *w, void *user) {
    (void)w; (void)user;
    about_grid_on = !about_grid_on;
    for (int i = 0; i < about_view_menu.item_count; i++)
        if (strcmp(about_view_menu.items[i].label, "Show Grid") == 0)
            about_view_menu.items[i].checkmark = about_grid_on;
    if (about_win) wm_invalidate(about_win);
}

static void about_about_action(wg_widget_t *w, void *user) {
    (void)w; (void)user;
    desktop_show_notification("MyOS", "MyOS Modern Edition - flat theme build", TH_ACCENT_PRIMARY);
}

static void about_build_menus(void) {
    wg_menubar_init(&about_bar, rect_make(0, 0, 1, WM_MENUBAR_H));

    wg_menu_t *m = &about_file_menu;
    m->title = "File"; m->item_count = 0;
    m->items[m->item_count++] = (wg_menu_item_t){ "Close", "Ctrl+W", false, false, true, NULL, about_close_action, NULL };
    m->items[m->item_count++] = (wg_menu_item_t){ "", NULL, true, false, true, NULL, NULL, NULL };
    m->items[m->item_count++] = (wg_menu_item_t){ "Exit Session", NULL, false, false, true, NULL, about_close_action, NULL };
    wg_menubar_add(&about_bar, "File", m);

    m = &about_view_menu;
    m->title = "View"; m->item_count = 0;
    m->items[m->item_count++] = (wg_menu_item_t){ "Show Grid", NULL, false, false, true, NULL, about_grid_action, NULL };
    m->items[m->item_count++] = (wg_menu_item_t){ "", NULL, true, false, true, NULL, NULL, NULL };
    m->items[m->item_count++] = (wg_menu_item_t){ "Zoom In", "Ctrl+=", false, false, true, NULL, NULL, NULL };
    wg_menubar_add(&about_bar, "View", m);

    m = &about_help_menu;
    m->title = "Help"; m->item_count = 0;
    m->items[m->item_count++] = (wg_menu_item_t){ "About MyOS", "F1", false, false, true, NULL, about_about_action, NULL };
    m->items[m->item_count++] = (wg_menu_item_t){ "Shortcuts", NULL, false, false, true, &about_view_menu, NULL, NULL };
    wg_menubar_add(&about_bar, "Help", m);

    about_grid_on = false;
    about_view_menu.items[0].checkmark = false;
}

/* Live framebuffer description, e.g. "1280x720 32bpp (BGA, configurable)". */
static void fb_mode_string(char *out, int cap) {
    fb_info_t *fb = fb_get_info();
    if (!fb || !fb->width || !fb->height) {
        ui_strcpy(out, cap, "text console (no BGA)");
        return;
    }
    char w[16], h[16], b[16];
    ui_utoa(fb->width,  w, sizeof(w));
    ui_utoa(fb->height, h, sizeof(h));
    ui_utoa(fb->bpp ? fb->bpp : 32, b, sizeof(b));
    snprintf(out, cap, "%sx%s %sbpp (BGA, configurable)", w, h, b);
}

static void about_paint(wm_window_t *w, surface_t *s, const rect_t *c) {
    (void)w;
    surface_fill_rect(s, c, TH_SURFACE);

    /* client area content starts below the menu bar */
    rect_t cbar = { c->x, c->y, c->w, WM_MENUBAR_H };
    rect_t body = *c;
    body.y = c->y + WM_MENUBAR_H;
    body.h = c->h - WM_MENUBAR_H;
    rect_t cb = body;
    surface_fill_rect(s, &cbar, TH_SURFACE_ALT);
    surface_fill_rect(s, &(rect_t){ c->x, c->y + WM_MENUBAR_H - 1, c->w, 1 }, TH_BORDER);
    if (about_grid_on) {
        for (int gx = cb.x + 16; gx < cb.x + cb.w; gx += 16)
            surface_fill_rect(s, &(rect_t){ gx, cb.y, 1, cb.h }, TH_SURFACE_ALT);
        for (int gy = cb.y + 16; gy < cb.y + cb.h; gy += 16)
            surface_fill_rect(s, &(rect_t){ cb.x, gy, cb.w, 1 }, TH_SURFACE_ALT);
    }

    /* Header band with product name and glowing badge */
    rect_t band = { body.x, body.y, body.w, 92 };
    surface_gradient_v(s, &band, RGB(0x1E, 0x2A, 0x44), RGB(0x10, 0x16, 0x22));
    rect_t band_line = { c->x, c->y + 91, c->w, 1 };
    surface_fill_rect(s, &band_line, RGB(0x2E, 0x38, 0x4A));

    /* Planetary Orbital Ribbon 'M' Logo */
    logo_draw_surface(s, body.x + 44, body.y + 46, 56);

    text_draw(s, font_bold(), body.x + 82, body.y + 20, "MyOS Modern Edition", RGB(0xFF, 0xFF, 0xFF));
    text_draw(s, font_ui(), body.x + 82, body.y + 42, "FREEDOM • PRIVACY • PERFORMANCE", RGB(0x00, 0xD2, 0xFF));
    text_draw(s, font_ui(), body.x + 82, body.y + 62, "A Cleaner, Smarter, Faster Operating System", RGB(0x8A, 0x9B, 0xB5));

    int y = body.y + 104;
    rect_t p1 = { c->x + 16, y, c->w - 32, 134 };
    panel(s, &p1, "System Architecture");
    y = p1.y + 36;
    char fb_mode[48];
    fb_mode_string(fb_mode, sizeof(fb_mode));
    y = kv_line(s, y, "Architecture", "x86-64 Long Mode", p1.x + 14, p1.w - 28);
    y = kv_line(s, y, "Memory & Paging", "Higher-Half Paged COW", p1.x + 14, p1.w - 28);
    y = kv_line(s, y, "Display Engine", fb_mode, p1.x + 14, p1.w - 28);
    y = kv_line(s, y, "Mouse Engine", "PS/2 Mouse", p1.x + 14, p1.w - 28);

    y = p1.y + p1.h + 12;
    rect_t p2 = { c->x + 16, y, c->w - 32, 126 };
    panel(s, &p2, "Core Pillars (Reference Design)");
    y = p2.y + 36;
    y = kv_line(s, y, "Privacy First", "NetSurf Browser (open web, no Tor)", p2.x + 14, p2.w - 28);
    y = kv_line(s, y, "Secure By Design", "Multi-User & Screen Lock", p2.x + 14, p2.w - 28);
    y = kv_line(s, y, "Persistent Storage", "Auto-Sync & Portable Media", p2.x + 14, p2.w - 28);
    y = kv_line(s, y, "Lightweight & Fast", "MyOS Monolithic Kernel", p2.x + 14, p2.w - 28);
}

void app_open_about(void) {
    wm_window_t *w = wm_create("About MyOS", 560, 36, 440, 500);
    if (!w) return;
    w->paint = about_paint;
    about_win = w;
    about_build_menus();
    desktop_set_menu_bar(w, &about_bar);
}

/* ---- Help ---------------------------------------------------------------- */

static const char *help_rows[] = {
    "Moving and sizing",
    "    Drag a window by its title bar to move it.",
    "    Drag any edge or corner to resize it.",
    "    Double-click the title bar to maximize or restore.",
    "",
    "Window buttons",
    "    [x] close      [-] minimize      [box] maximize",
    "    Middle-click a title bar closes that window.",
    "",
    "Keyboard",
    "    Ctrl+C  interrupt      Ctrl+L  clear screen",
    "    Ctrl+U  clear line     Up/Down scroll history in the shell",
    "",
    "Window shortcuts",
    "    Ctrl+W  close          Ctrl+M  minimize/restore",
    "    Ctrl+Tab  next window  Alt+F4  close focused",
    "    Ctrl+Alt+T terminal    Ctrl+Alt+B browser",
    "    Ctrl+Alt+F files       Ctrl+Alt+E editor",
    "    PrintScreen  screenshot",
    "",
    "Mouse",
    "    Scroll wheel pages a terminal's output.",
};

static void help_paint(wm_window_t *w, surface_t *s, const rect_t *c) {
    (void)w;
    surface_fill_rect(s, c, TH_SURFACE_ALT);
    rect_t p = { c->x + 20, c->y + 16, c->w - 40, c->h - 32 };
    panel(s, &p, "Keyboard and mouse");
    int y = p.y + 38;
    for (int i = 0; i < (int)ARRAY_SIZE(help_rows); i++) {
        const char *row = help_rows[i];
        if (row[0] == '\0') { y += 8; continue; }
        bool is_heading = (row[0] != ' ');
        text_draw(s, is_heading ? font_bold() : font_ui(), p.x + 16, y, row,
                  is_heading ? TH_ACCENT_PRIMARY : TH_TEXT_PRIMARY);
        y += 20;
    }
}

void app_open_help(void) {
    wm_window_t *w = wm_create("Help", 340, 180, 500, 420);
    if (!w) return;
    w->paint = help_paint;
}

/* ---- System monitor ------------------------------------------------------ */

#define SYSINFO_ROWS 12
#define SYSINFO_SCAN 256   /* process_t slots scanned and sorted per paint */

typedef struct {
    int      sel_pid;                /* 0 = nothing selected                */
    int      row_count;              /* live rows in rows[]/row_pids[]      */
    uint64_t last_ms;                /* timestamp of the last 1 Hz refresh   */
    rect_t   rows[SYSINFO_ROWS];     /* hit-test rects, surface-local        */
    pid_t    row_pids[SYSINFO_ROWS]; /* pid behind each hit-test row         */
    rect_t   kill_btn;
} sysinfo_state_t;

static sysinfo_state_t *sysinfo_of(wm_window_t *w) {
    return (sysinfo_state_t *)w->user;
}

static const char *sysinfo_state_name(const process_t *p) {
    switch (p->state) {
    case PROC_RUNNING: return "running";
    case PROC_READY:   return "ready";
    case PROC_BLOCKED: return "blocked";
    case PROC_SLEEPING:return "sleeping";
    case PROC_ZOMBIE:  return "zombie";
    default:           return "other";
    }
}

/* Arrow-key bridge: the table is rebuilt and re-sorted on every paint, so back
 * the selection onto whatever now occupies that slot. */
static bool sysinfo_move(sysinfo_state_t *st, int delta);

/* Repaint at most once per second so the counters and the table live-update. */
static void sysinfo_autorefresh(wm_window_t *w, sysinfo_state_t *st) {
    uint64_t now = timer_get_ms64();
    if (now - st->last_ms >= 1000) {
        st->last_ms = now;
        wm_invalidate(w);
    }
}

static void sysinfo_paint(wm_window_t *w, surface_t *s, const rect_t *c) {
    sysinfo_state_t *st = sysinfo_of(w);
    if (!st) return;
    surface_fill_rect(s, c, TH_SURFACE_ALT);
    int pad = 20;
    rect_t p = { c->x + pad, c->y + pad, c->w - pad * 2, c->h - pad * 2 };
    panel(s, &p, "System monitor");

    int y = p.y + 38;
    uint64_t total = pmm_get_total_pages() * 4096ULL / (1024 * 1024);
    uint64_t used  = (pmm_get_total_pages() - pmm_get_free_pages()) * 4096ULL / (1024 * 1024);
    char buf[64];

    ui_utoa(process_count(), buf, sizeof(buf));
    y = kv_line(s, y, "Processes", buf, p.x + 16, p.w - 32);

    ui_strcpy(buf, sizeof(buf), "");
    ui_cat_num(buf, sizeof(buf), used, " / ");
    ui_cat_num(buf, sizeof(buf), total, " MiB");
    y = kv_line(s, y, "Physical memory", buf, p.x + 16, p.w - 32);

    /* Kernel heap (grows on demand; see kernel/heap.c) */
    size_t heap_used = 0, heap_free = 0;
    heap_stats(&heap_used, &heap_free);
    ui_strcpy(buf, sizeof(buf), "");
    ui_cat_num(buf, sizeof(buf), heap_used / 1024, " / ");
    ui_cat_num(buf, sizeof(buf), (heap_used + heap_free) / 1024, " KiB");
    y = kv_line(s, y, "Kernel heap", buf, p.x + 16, p.w - 32);

    /* Memory usage bar: track, percentage fill, label on the right */
    int pct = (total > 0) ? (int)((used * 100) / total) : 0;
    rect_t bar = { p.x + 16, y + 3, p.w - 32 - 64, 12 };
    surface_rounded_fill(s, &bar, 6, TH_BORDER);
    rect_t fill = { bar.x + 1, bar.y + 1, (bar.w - 2) * pct / 100, bar.h - 2 };
    if (fill.w > 0)
        surface_rounded_fill(s, &fill, 5, pct >= 85 ? TH_TERM_ERR : TH_ACCENT_PRIMARY);
    char pcb[16];
    ui_utoa((uint64_t)pct, pcb, sizeof(pcb));
    strcat(pcb, "%");
    text_draw(s, font_mono(), p.x + p.w - 16 - text_width(font_mono(), pcb), y + 1, pcb,
              pct >= 85 ? TH_TERM_ERR : TH_TEXT_SECONDARY);
    y += 12 + 8;

    uint32_t secs = timer_get_seconds();
    ui_strcpy(buf, sizeof(buf), "");
    ui_cat_num(buf, sizeof(buf), secs / 3600, "h ");
    ui_cat_num(buf, sizeof(buf), (secs / 60) % 60, "m ");
    ui_cat_num(buf, sizeof(buf), secs % 60, "s");
    y = kv_line(s, y, "Uptime", buf, p.x + 16, p.w - 32);

    y += 12;
    text_draw(s, font_bold(), p.x + 16, y, "Process table", TH_ACCENT_PRIMARY);
    y += 22;
    text_draw(s, font_mono(), p.x + 16, y,
              "  PID  STATE       NAME            CPU    NICE/PRIO", TH_TEXT_SECONDARY);
    y += 20;

    /* Snapshot the live table and sort it by CPU time so the heavy hitters
     * stay on top. The scan is quadratic worst case but the pool is small
     * and a paint runs at most once per second. */
    process_t *sorted[SYSINFO_SCAN];
    int nprocs = 0;
    for (int i = 0; i < process_table_capacity() && nprocs < SYSINFO_SCAN; i++) {
        process_t *pr = process_table_get(i);
        if (!pr || pr->pid < 0) continue;
        sorted[nprocs++] = pr;
    }
    for (int i = 1; i < nprocs; i++) {
        process_t *key = sorted[i];
        int j = i - 1;
        while (j >= 0 && sorted[j]->cpu_time_ms < key->cpu_time_ms) {
            sorted[j + 1] = sorted[j];
            j--;
        }
        sorted[j + 1] = key;
    }

    st->row_count = 0;
    for (int i = 0; i < nprocs && i < SYSINFO_ROWS && y < p.y + p.h - 44; i++) {
        process_t *p2 = sorted[i];
        rect_t row = { p.x + 16, y - 2, p.w - 32, 18 };
        bool sel = (st->sel_pid == p2->pid);
        if (sel) {
            surface_rounded_fill(s, &row, 4, TH_SELECTION);
            surface_rounded_outline(s, &row, 4, TH_ACCENT_PRIMARY, 1);
        }
        const char *st_name = sysinfo_state_name(p2);
        char pid[8];
        ui_utoa((uint64_t)p2->pid, pid, sizeof(pid));
        char line[96];
        int n = 0;
        for (int i2 = 0; i2 < 5; i2++) line[n++] = ' ';
        for (int i2 = 0; pid[i2] && n < 20; i2++) line[n++] = pid[i2];
        while (n < 22) line[n++] = ' ';
        for (int i2 = 0; st_name[i2] && n < 34; i2++) line[n++] = st_name[i2];
        while (n < 36) line[n++] = ' ';

        char cput[12] = "";
        if (p2->cpu_time_ms >= 1000)
            ui_cat_num(cput, sizeof(cput), p2->cpu_time_ms / 1000, "s");
        else
            ui_cat_num(cput, sizeof(cput), p2->cpu_time_ms, "ms");
        for (int i2 = 0; cput[i2] && n < 44; i2++) line[n++] = cput[i2];
        while (n < 46) line[n++] = ' ';

        int nice = (int)p2->nice;
        char np[16] = "";
        if (nice < 0) {
            np[0] = '-';
            ui_utoa((uint64_t)(-nice), np + 1, 4);
        } else {
            ui_utoa((uint64_t)nice, np, 16);
        }
        int plen = 0;
        while (np[plen]) plen++;
        np[plen++] = '/';
        char pv[8];
        ui_utoa(p2->priority, pv, sizeof(pv));
        for (int i2 = 0; pv[i2] && plen < 15; i2++) np[plen++] = pv[i2];
        np[plen] = 0;
        for (int i2 = 0; np[i2] && n < 58; i2++) line[n++] = np[i2];
        while (n < 60) line[n++] = ' ';

        for (int i2 = 0; p2->name[i2] && n < 90; i2++) line[n++] = p2->name[i2];
        line[n] = 0;
        color_t col = p2->is_user ? TH_TEXT_PRIMARY : TH_TERM_WARN;
        text_draw(s, font_mono(), p.x + 20, y, line, col);
        st->rows[st->row_count] = row;
        st->row_pids[st->row_count] = p2->pid;
        st->row_count++;
        y += 19;
    }

    /* Kill button: armed once a killable (ring-3) process is selected */
    rect_t btn = { p.x + p.w - 16 - 110, p.y + p.h - 36, 110, 26 };
    st->kill_btn = btn;
    process_t *victim = (st->sel_pid > 0) ? process_get_by_pid((pid_t)st->sel_pid) : NULL;
    bool killable = (victim && victim->is_user);
    surface_rounded_fill(s, &btn, 6, killable ? TH_BTN_CLOSE : TH_BORDER);
    surface_rounded_outline(s, &btn, 6, TH_BORDER, 1);
    const char *kl = "Kill";
    int kw = text_width(font_bold(), kl);
    text_draw(s, font_bold(), btn.x + (btn.w - kw) / 2, btn.y + 7, kl,
              killable ? TH_TEXT_PRIMARY : TH_TEXT_MUTED);

    if (victim) {
        /* kv_line-style readout of the live scheduling knobs for the pick */
        char val[32];
        ui_strcpy(val, sizeof(val), "");
        ui_cat_num(val, sizeof(val), victim->cpu_time_ms, " ms");
        kv_line(s, p.y + p.h - 72, "CPU time", val, p.x + 16, 96);
        ui_strcpy(val, sizeof(val), "");
        ui_cat_num(val, sizeof(val), victim->cpu_ticks, " ticks");
        kv_line(s, p.y + p.h - 53, "CPU ticks", val, p.x + 16, 96);
    }

    ui_strcpy(buf, sizeof(buf), "");
    ui_cat(buf, sizeof(buf), "Sel ");
    if (victim) {
        ui_cat_num(buf, sizeof(buf), (uint64_t)victim->pid, " ");
        ui_cat(buf, sizeof(buf), victim->name);
    } else {
        ui_cat(buf, sizeof(buf), "none");
    }
    ui_cat(buf, sizeof(buf), "   +/- prio  n/N nice  0-7 CPU");
    text_draw(s, font_ui(), p.x + 16, p.y + p.h - 31, buf, TH_TEXT_SECONDARY);
}

static bool sysinfo_event(wm_window_t *w, const gui_event_t *e) {
    sysinfo_state_t *st = sysinfo_of(w);
    if (!st) return false;

    if (e->type == EV_MOUSE_DOWN || e->type == EV_MOUSE_MOVE)
        wm_invalidate(w);

    sysinfo_autorefresh(w, st);

    if (e->type == EV_MOUSE_DOWN && e->button == 0) {
        rect_t sc;
        wm_client_screen_rect(w, &sc);
        int lx = e->x - sc.x, ly = e->y - sc.y;

        for (int i = 0; i < st->row_count; i++) {
            if (rect_contains_point(&st->rows[i], lx, ly)) {
                st->sel_pid = st->row_pids[i];
                wm_invalidate(w);
                return true;
            }
        }
        if (rect_contains_point(&st->kill_btn, lx, ly)) {
            process_t *victim = (st->sel_pid > 0)
                              ? process_get_by_pid((pid_t)st->sel_pid) : NULL;
            if (victim && victim->is_user)
                process_kill(victim->pid, 9);   /* SIGKILL, as user/kill.c sends */
            st->sel_pid = 0;
            wm_invalidate(w);
            return true;
        }
    }

    if (e->type == EV_KEY_DOWN) {
        switch (e->keycode) {
        case GUIKEY_UP:
        case GUIKEY_DOWN: {
            if (sysinfo_move(st, e->keycode == GUIKEY_UP ? -1 : 1)) return true;
            break;
        }
        default:
            break;
        }
        if (!e->ascii) return false;
        process_t *victim = (st->sel_pid > 0)
                          ? process_get_by_pid((pid_t)st->sel_pid) : NULL;
        /* Idle (pid 0) and kernel threads are not ours to retune. */
        if (!victim || !victim->is_user) return false;
        if (e->ascii == '+' || e->ascii == '-') {
            int prio = (int)victim->priority;
            prio += (e->ascii == '+') ? -1 : 1;      /* lower number = higher */
            if (prio < 0) prio = 0;
            if (prio > 255) prio = 255;
            victim->priority = (uint32_t)prio;
            wm_invalidate(w);
            return true;
        }
        if (e->ascii == 'n' || e->ascii == 'N') {
            int nice = (int)victim->nice;
            nice += (e->ascii == 'n') ? 1 : -1;
            if (nice < -20) nice = -20;
            if (nice > 19) nice = 19;
            victim->nice = nice;
            wm_invalidate(w);
            return true;
        }
        if (e->ascii >= '0' && e->ascii <= '7') {
            int cpu = e->ascii - '0';
            uint64_t bit = 1ULL << cpu;
            victim->cpu_affinity &= ~bit;
            if (victim->cpu_affinity == 0) victim->cpu_affinity = 0xFF;
            else if (victim->cpu_affinity == 0xFF) victim->cpu_affinity = bit;
            else victim->cpu_affinity |= bit;
            wm_invalidate(w);
            return true;
        }
    }

    return false;
}

/* Arrow-key bridge: the table is rebuilt and re-sorted on every paint, so back
 * the selection onto whatever now occupies that slot. Up to
 * SYSINFO_ROWS tries keeps every row that disappears from under the cursor
 * landing somewhere sensible instead of clearing the pick. */
static bool sysinfo_move(sysinfo_state_t *st, int delta) {
    int tries = st->row_count;
    while (tries-- > 0) {
        int idx = -1;
        for (int i = 0; i < st->row_count; i++) {
            if (st->row_pids[i] == st->sel_pid) {
                idx = i;
                break;
            }
        }
        int next;
        if (idx < 0)
            next = (delta > 0) ? 0 : st->row_count - 1;   /* nothing/local */
        else
            next = idx + delta;
        if (next < 0) { st->sel_pid = 0; return true; }
        if (next >= st->row_count) { st->sel_pid = 0; return true; }
        st->sel_pid = st->row_pids[next];
        process_t *p = process_get_by_pid((pid_t)st->sel_pid);
        if (p && p->pid != 0 && p->is_user) return true;
    }
    return false;
}

static void sysinfo_on_close(wm_window_t *w) {
    sysinfo_state_t *st = (sysinfo_state_t *)w->user;
    if (!st) return;
    kfree(st);
    w->user = NULL;
}

void app_open_sysinfo(void) {
    wm_window_t *w = wm_create("System Monitor", 220, 120, 520, 460);
    if (!w) return;
    sysinfo_state_t *st = kmalloc_tagged(sizeof(sysinfo_state_t), HEAP_TAG_GUI);
    if (!st) return;
    memset(st, 0, sizeof(*st));
    st->last_ms = timer_get_ms64();
    w->user = st;
    w->paint = sysinfo_paint;
    w->event = sysinfo_event;
    w->on_close = sysinfo_on_close;
}

/* ---- Calculator ---------------------------------------------------------- */

typedef struct {
    char    display[32];
    int64_t acc;
    char    pending_op;
    bool    clear_on_next;      /* next digit starts a fresh operand */
    int     hover_idx;
} calc_state_t;

#define CALC_COLS 4
#define CALC_ROWS 6
#define CALC_KEYS (CALC_COLS * CALC_ROWS)

static const char *calc_btn_labels[CALC_KEYS] = {
    "C",    "<-",   "^2",   "/",
    "7",    "8",    "9",    "*",
    "4",    "5",    "6",    "-",
    "1",    "2",    "3",    "+",
    "0",    "00",   ".",    "=",
    "sqrt", "%",    "+/-",  "abs"
};

static int64_t calc_parse(const char *display) {
    int64_t v = 0;
    int sign = 1, i = 0;
    if (display[0] == '-') { sign = -1; i = 1; }
    for (; display[i]; i++) {
        if (display[i] >= '0' && display[i] <= '9')
            v = v * 10 + (display[i] - '0');
    }
    return v * sign;
}

static void calc_format(calc_state_t *st, int64_t v) {
    char buf[32];
    ui_utoa((uint64_t)(v < 0 ? -v : v), buf, sizeof(buf));
    if (v < 0) {
        st->display[0] = '-';
        ui_strcpy(st->display + 1, (int)sizeof(st->display) - 1, buf);
    } else {
        ui_strcpy(st->display, sizeof(st->display), buf);
    }
}

/* Integer square root (bitwise descent) — no libm in the kernel. */
static int64_t calc_isqrt(int64_t v) {
    if (v <= 0) return 0;
    int64_t root = 0;
    int64_t bit = 1LL << 62;
    while (bit > v) bit >>= 2;
    while (bit != 0) {
        if (v >= root + bit) {
            v -= root + bit;
            root = (root >> 1) + bit;
        } else {
            root >>= 1;
        }
        bit >>= 2;
    }
    return root;
}

static void calc_eval(calc_state_t *st) {
    int64_t rhs = calc_parse(st->display);

    switch (st->pending_op) {
        case '+': st->acc += rhs; break;
        case '-': st->acc -= rhs; break;
        case '*': st->acc *= rhs; break;
        case '/': st->acc = (rhs != 0) ? (st->acc / rhs) : 0; break;
        default:  st->acc = rhs; break;
    }

    calc_format(st, st->acc);
    st->pending_op = 0;
    st->clear_on_next = true;
}

static void calc_press(calc_state_t *st, const char *label) {
    sound_play_click();

    if (strcmp(label, "C") == 0) {
        ui_strcpy(st->display, sizeof(st->display), "0");
        st->acc = 0;
        st->pending_op = 0;
        st->clear_on_next = true;
        return;
    }
    if (strcmp(label, "<-") == 0) {
        int len = (int)strlen(st->display);
        if (len > 1) {
            st->display[len - 1] = 0;
        } else if (st->display[0] != '0') {
            ui_strcpy(st->display, sizeof(st->display), "0");
        }
        return;
    }
    if (strcmp(label, "^2") == 0) {
        int64_t v = calc_parse(st->display);
        if (v > -3037000500LL && v < 3037000500LL)   /* sqrt(INT64_MAX) bound */
            calc_format(st, v * v);
        return;
    }
    if (strcmp(label, "sqrt") == 0) {
        calc_format(st, calc_isqrt(calc_parse(st->display)));
        return;
    }
    if (strcmp(label, "abs") == 0) {
        int64_t v = calc_parse(st->display);
        calc_format(st, v < 0 ? -v : v);
        return;
    }
    if (strcmp(label, "+/-") == 0) {
        if (st->display[0] == '-') {
            char tmp[32];
            ui_strcpy(tmp, sizeof(tmp), st->display + 1);
            ui_strcpy(st->display, sizeof(st->display), tmp);
        } else if (strcmp(st->display, "0") != 0) {
            char tmp[32];
            tmp[0] = '-';
            ui_strcpy(tmp + 1, (int)sizeof(tmp) - 1, st->display);
            ui_strcpy(st->display, sizeof(st->display), tmp);
        }
        return;
    }
    if (strcmp(label, "%") == 0) {
        calc_format(st, calc_parse(st->display) / 100);
        return;
    }
    if (strcmp(label, "=") == 0) {
        calc_eval(st);
        return;
    }
    if (label[1] == 0 && (label[0] == '+' || label[0] == '-' ||
                          label[0] == '*' || label[0] == '/')) {
        /* Classic pending-op machine: a second operator in a row just swaps
         * the pending op; otherwise the accumulated value folds into acc. */
        if (st->pending_op && !st->clear_on_next) calc_eval(st);
        else st->acc = calc_parse(st->display);
        st->pending_op = label[0];
        st->clear_on_next = true;
        return;
    }

    /* Digit or number string */
    if (st->clear_on_next || strcmp(st->display, "0") == 0) {
        st->display[0] = 0;
        st->clear_on_next = false;
    }
    int len = strlen(st->display);
    if (len < 16 && !(label[0] == '.' && strchr(st->display, '.'))) {
        strcat(st->display, label);
    }
}

static void calc_paint(wm_window_t *w, surface_t *s, const rect_t *c) {
    calc_state_t *st = (calc_state_t *)w->user;
    surface_fill_rect(s, c, RGB(0x13, 0x17, 0x20));

    /* LCD Digital Readout Box */
    rect_t disp_box = { c->x + 12, c->y + 12, c->w - 24, 48 };
    surface_rounded_fill(s, &disp_box, 8, RGB(0x0A, 0x0D, 0x14));
    surface_rounded_outline(s, &disp_box, 8, RGB(0x21, 0x29, 0x38), 1);

    /* Operation indicator */
    if (st->pending_op) {
        char op_str[4] = { st->pending_op, 0 };
        text_draw(s, font_bold(), disp_box.x + 10, disp_box.y + 16, op_str, TH_ACCENT_PRIMARY);
    }

    int tw = text_width(font_bold(), st->display);
    int tx = disp_box.x + disp_box.w - 14 - tw;
    if (tx < disp_box.x + 28) tx = disp_box.x + 28;
    text_draw(s, font_bold(), tx, disp_box.y + 14, st->display, TH_TEXT_PRIMARY);

    /* 4x6 Button Grid (bottom row is the scientific strip) */
    int start_y = c->y + 70;
    int gap = 6;
    int bw = (c->w - 24 - (CALC_COLS - 1) * gap) / CALC_COLS;
    int bh = (c->h - 70 - 12 - (CALC_ROWS - 1) * gap) / CALC_ROWS;

    for (int idx = 0; idx < CALC_KEYS; idx++) {
        int row = idx / CALC_COLS;
        int col = idx % CALC_COLS;
        rect_t br = {
            c->x + 12 + col * (bw + gap),
            start_y + row * (bh + gap),
            bw, bh
        };

        bool is_op  = (col == CALC_COLS - 1);
        bool is_top = (row == 0);
        bool is_sci = (row == CALC_ROWS - 1);
        bool hover = (st->hover_idx == idx);

        color_t bg = is_op ? (hover ? RGB(0x38, 0x8B, 0xFD) : RGB(0x1F, 0x6F, 0xEB))
                   : is_sci ? (hover ? RGB(0x35, 0x3F, 0x52) : RGB(0x26, 0x2E, 0x3D))
                   : is_top ? (hover ? RGB(0x40, 0x4B, 0x5E) : RGB(0x2E, 0x36, 0x46))
                   : (hover ? RGB(0x2F, 0x39, 0x4A) : RGB(0x1E, 0x24, 0x31));

        surface_rounded_fill(s, &br, 6, bg);
        surface_rounded_outline(s, &br, 6, RGB(0x35, 0x3F, 0x52), 1);

        const char *lbl = calc_btn_labels[idx];
        int lw = text_width(font_bold(), lbl);
        text_draw(s, font_bold(), br.x + (br.w - lw) / 2, br.y + (br.h - 14) / 2, lbl,
                  TH_TEXT_PRIMARY);
    }
}

static bool calc_event(wm_window_t *w, const gui_event_t *e) {
    calc_state_t *st = (calc_state_t *)w->user;
    rect_t c;
    wm_client_screen_rect(w, &c);

    int start_y = c.y + 70;
    int gap = 6;
    int bw = (c.w - 24 - (CALC_COLS - 1) * gap) / CALC_COLS;
    int bh = (c.h - 70 - 12 - (CALC_ROWS - 1) * gap) / CALC_ROWS;

    if (e->type == EV_MOUSE_MOVE) {
        int old_hover = st->hover_idx;
        st->hover_idx = -1;
        for (int idx = 0; idx < CALC_KEYS; idx++) {
            int row = idx / CALC_COLS;
            int col = idx % CALC_COLS;
            rect_t br = { c.x + 12 + col * (bw + gap), start_y + row * (bh + gap), bw, bh };
            if (rect_contains_point(&br, e->x, e->y)) {
                st->hover_idx = idx;
                break;
            }
        }
        if (old_hover != st->hover_idx) wm_invalidate(w);
        return false;
    }

    if (e->type == EV_MOUSE_DOWN && e->button == 0) {
        for (int idx = 0; idx < CALC_KEYS; idx++) {
            int row = idx / CALC_COLS;
            int col = idx % CALC_COLS;
            rect_t br = { c.x + 12 + col * (bw + gap), start_y + row * (bh + gap), bw, bh };
            if (rect_contains_point(&br, e->x, e->y)) {
                calc_press(st, calc_btn_labels[idx]);
                wm_invalidate(w);
                return true;
            }
        }
    }

    if (e->type == EV_KEY_DOWN) {
        if (e->ascii >= '0' && e->ascii <= '9') {
            char d[2] = { (char)e->ascii, 0 };
            calc_press(st, d);
            wm_invalidate(w);
            return true;
        }
        if (e->ascii == '+' || e->ascii == '-' || e->ascii == '*' || e->ascii == '/') {
            char op[2] = { (char)e->ascii, 0 };
            calc_press(st, op);
            wm_invalidate(w);
            return true;
        }
        if (e->ascii == '.') {
            calc_press(st, ".");
            wm_invalidate(w);
            return true;
        }
        if (e->ascii == '=' || e->keycode == GUIKEY_ENTER) {
            calc_press(st, "=");
            wm_invalidate(w);
            return true;
        }
        if (e->keycode == GUIKEY_BACKSPACE) {
            calc_press(st, "<-");
            wm_invalidate(w);
            return true;
        }
        if (e->ascii == 'c' || e->ascii == 'C') {
            calc_press(st, "C");
            wm_invalidate(w);
            return true;
        }
        if (e->ascii == '%') {
            calc_press(st, "%");
            wm_invalidate(w);
            return true;
        }
        if (e->ascii == '^') {
            calc_press(st, "^2");
            wm_invalidate(w);
            return true;
        }
        if (e->ascii == 's' || e->ascii == 'S') {
            calc_press(st, "sqrt");
            wm_invalidate(w);
            return true;
        }
        if (e->ascii == 'a' || e->ascii == 'A') {
            calc_press(st, "abs");
            wm_invalidate(w);
            return true;
        }
        if (e->ascii == 'n' || e->ascii == 'N') {
            calc_press(st, "+/-");
            wm_invalidate(w);
            return true;
        }
        if (e->keycode == GUIKEY_ESCAPE) {
            wm_close(w);
            return true;
        }
    }

    return false;
}

static void calc_on_close(wm_window_t *w) {
    calc_state_t *st = (calc_state_t *)w->user;
    if (!st) return;
    kfree(st);
    w->user = NULL;
}

void app_open_calculator(void) {
    wm_window_t *w = wm_create("Calculator", 240, 100, 260, 360);
    if (!w) return;
    calc_state_t *st = (calc_state_t *)kmalloc(sizeof(calc_state_t));
    if (!st) return;
    memset(st, 0, sizeof(calc_state_t));
    ui_strcpy(st->display, sizeof(st->display), "0");
    st->clear_on_next = true;
    st->hover_idx = -1;
    w->user = st;
    w->paint = calc_paint;
    w->event = calc_event;
    w->on_close = calc_on_close;
}

/* ---- Text Editor / Notepad ----------------------------------------------- */

#define ED_UNDO_MAX  64
#define ED_TEXT_MAX  4096
#define ED_LINE_H    18
#define ED_GUTTER_W  36

typedef struct {
    char   text[ED_TEXT_MAX];
    int    len;
    int    cursor;
    char   path[64];
    bool   dirty;
    char   status[96];
    int    hover_action;   /* 0 none, 1 new, 2 open, 3 save, 4 save as, 5 clear, 6 undo, 7 redo */
    bool   sel_active;     /* shift+arrows selection is live                     */
    int    sel_anchor;     /* selection start (caret may be either end)          */
    wg_textfield_t path_field;
    wm_window_t   *win;
    /* Syntax highlighting (View > Syntax Highlighting). The per-character
     * classes are re-scanned only when the text (or the mode) changes. */
    bool     syntax_on;
    bool     hl_valid;
    bool     hl_on;        /* highlighting was applied for the last scan     */
    uint32_t hl_hash;      /* FNV-1a of the buffer that produced hl_kind[]   */
    int      hl_len;
    uint8_t  hl_kind[ED_TEXT_MAX];
    /* Undo / redo rings: lazily allocated text snapshots. */
    char  *undo_text[ED_UNDO_MAX];
    int    undo_len[ED_UNDO_MAX];
    int    undo_cursor[ED_UNDO_MAX];
    int    undo_head, undo_count;
    char  *redo_text[ED_UNDO_MAX];
    int    redo_len[ED_UNDO_MAX];
    int    redo_cursor[ED_UNDO_MAX];
    int    redo_head, redo_count;
} editor_state_t;

/* Menu bar owned by the desktop (same static pattern as About). */
static wm_window_t *editor_win;
static wg_menubar_t editor_bar;
static wg_menu_t    editor_file_menu;
static wg_menu_t    editor_edit_menu;
static wg_menu_t    editor_view_menu;
static char         editor_view_lang[24];

/* Window chrome layout, client-relative (origin 0,0 = client top-left). */
typedef struct {
    rect_t r_new, r_open, r_save, r_saveas, r_clear, r_undo, r_redo;
    rect_t r_path, r_gutter, r_body, r_status;
} editor_layout_t;

static void editor_layout(editor_layout_t *L, int w, int h) {
    int y0 = WM_MENUBAR_H;
    int by = y0 + 6;
    int bh = h - y0 - 100;
    if (bh < 16) bh = 16;

    L->r_new    = rect_make(12, by, 52, 28);
    L->r_open   = rect_make(72, by, 52, 28);
    L->r_save   = rect_make(132, by, 52, 28);
    L->r_saveas = rect_make(192, by, 68, 28);
    L->r_clear  = rect_make(268, by, 52, 28);
    L->r_undo   = rect_make(w - 124, by, 52, 28);
    L->r_redo   = rect_make(w - 64, by, 52, 28);
    if (L->r_undo.x < L->r_clear.x + L->r_clear.w + 8)
        L->r_undo.x = L->r_clear.x + L->r_clear.w + 8;
    L->r_redo.x = L->r_undo.x + 60;
    L->r_path   = rect_make(56, y0 + 42, w - 68, 26);
    L->r_gutter = rect_make(0, y0 + 76, ED_GUTTER_W, bh);
    L->r_body   = rect_make(ED_GUTTER_W, y0 + 76, w - ED_GUTTER_W, bh);
    L->r_status = rect_make(0, h - 24, w, 24);
}

static rect_t editor_at(rect_t r, int dx, int dy) {
    r.x += dx;
    r.y += dy;
    return r;
}

static int editor_button_at(const editor_layout_t *L, int x, int y) {
    if (rect_contains_point(&L->r_new, x, y)) return 1;
    if (rect_contains_point(&L->r_open, x, y)) return 2;
    if (rect_contains_point(&L->r_save, x, y)) return 3;
    if (rect_contains_point(&L->r_saveas, x, y)) return 4;
    if (rect_contains_point(&L->r_clear, x, y)) return 5;
    if (rect_contains_point(&L->r_undo, x, y)) return 6;
    if (rect_contains_point(&L->r_redo, x, y)) return 7;
    return 0;
}

/* ---- syntax highlighting -------------------------------------------------- */

/* Per-character class, painted with a theme token. Plain keeps TH_TEXT_PRIMARY. */
#define ED_HL_PLAIN    0
#define ED_HL_KEYWORD  1
#define ED_HL_TYPE     2
#define ED_HL_STRING   3
#define ED_HL_COMMENT  4
#define ED_HL_NUMBER   5
#define ED_HL_PREPROC  6

static const char *const ed_keywords[] = {
    "int", "char", "void", "if", "else", "for", "while", "return", "struct",
    "typedef", "static", "const", "unsigned", "sizeof", "break", "continue",
    "switch", "case", "default", "do", "enum", "union", "goto",
};

static const char *const ed_types[] = {
    "uint8_t", "uint16_t", "uint32_t", "uint64_t", "size_t", "bool",
    "true", "false", "NULL",
};

static bool ed_ident_start(char ch) {
    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || ch == '_';
}

static bool ed_ident_char(char ch) {
    return ed_ident_start(ch) || (ch >= '0' && ch <= '9');
}

static bool ed_hex_digit(char ch) {
    return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f') ||
           (ch >= 'A' && ch <= 'F') || ch == 'x' || ch == 'X';
}

static bool ed_word_in(const char *const *list, int n, const char *w, int len) {
    for (int i = 0; i < n; i++) {
        if ((int)strlen(list[i]) == len && strncmp(list[i], w, (size_t)len) == 0)
            return true;
    }
    return false;
}

static void ed_mark(uint8_t *hl, int from, int to, uint8_t kind) {
    for (int k = from; k < to; k++) hl[k] = kind;
}

/* Cheap content fingerprint so an unchanged buffer is not re-scanned. */
static uint32_t ed_hash(const char *t, int n) {
    uint32_t h = 2166136261u;
    for (int i = 0; i < n; i++) {
        h ^= (uint8_t)t[i];
        h *= 16777619u;
    }
    return h;
}

/* Highlighting applies to C sources only: .c / .h, with the toggle on. */
static bool editor_source_is_c(const editor_state_t *st) {
    const char *dot = strrchr(st->path, '.');
    if (!dot) return false;
    return strcmp(dot, ".c") == 0 || strcmp(dot, ".h") == 0 ||
           strcmp(dot, ".C") == 0 || strcmp(dot, ".H") == 0;
}

static bool editor_highlight_on(const editor_state_t *st) {
    return st->syntax_on && editor_source_is_c(st);
}

/* One pass over the buffer: comments, strings, numbers, preprocessor lines,
 * and word classification. Everything else stays ED_HL_PLAIN. */
static void editor_hl_scan(editor_state_t *st) {
    const char *t = st->text;
    int n = st->len;
    uint8_t *hl = st->hl_kind;
    if (n > (int)sizeof(st->hl_kind)) n = (int)sizeof(st->hl_kind);
    for (int i = 0; i < n; i++) hl[i] = ED_HL_PLAIN;

    int i = 0;
    while (i < n) {
        if (t[i] == ' ' || t[i] == '\t' || t[i] == '\r' || t[i] == '\n') {
            i++;
            continue;
        }

        /* Preprocessor directive: '#' preceded only by whitespace on its line,
         * joined across backslash-continued physical lines. */
        if (t[i] == '#') {
            int ls = i;
            while (ls > 0 && t[ls - 1] != '\n') ls--;
            bool lead_only = true;
            for (int k = ls; k < i; k++) {
                if (t[k] != ' ' && t[k] != '\t') { lead_only = false; break; }
            }
            if (lead_only) {
                int j = i, e = i;
                for (;;) {
                    while (e < n && t[e] != '\n') e++;
                    ed_mark(hl, j, e, ED_HL_PREPROC);
                    if (e < n && e > j && t[e - 1] == '\\') {
                        hl[e] = ED_HL_PREPROC;
                        e = j = e + 1;
                        continue;
                    }
                    break;
                }
                i = e;
                continue;
            }
        }

        if (t[i] == '/' && i + 1 < n && t[i + 1] == '/') {
            int e = i;
            while (e < n && t[e] != '\n') e++;
            ed_mark(hl, i, e, ED_HL_COMMENT);
            i = e;
            continue;
        }
        if (t[i] == '/' && i + 1 < n && t[i + 1] == '*') {
            int e = i + 2;
            while (e + 1 < n && !(t[e] == '*' && t[e + 1] == '/')) e++;
            e = (e + 1 < n) ? e + 2 : n;
            ed_mark(hl, i, e, ED_HL_COMMENT);
            i = e;
            continue;
        }

        if (t[i] == '"' || t[i] == '\'') {
            char q = t[i];
            int e = i + 1;
            while (e < n && t[e] != q && t[e] != '\n') {
                if (t[e] == '\\' && e + 1 < n && t[e + 1] != '\n') e++;
                e++;
            }
            if (e < n && t[e] == q) e++;
            ed_mark(hl, i, e, ED_HL_STRING);
            i = e;
            continue;
        }

        if (t[i] >= '0' && t[i] <= '9') {
            int e = i;
            while (e < n && t[e] >= '0' && t[e] <= '9') e++;
            if (e < n && (t[e] == 'x' || t[e] == 'X')) {
                e++;
                while (e < n && ed_hex_digit(t[e])) e++;
            } else {
                if (e < n && t[e] == '.') {
                    e++;
                    while (e < n && t[e] >= '0' && t[e] <= '9') e++;
                }
                if (e < n && (t[e] == 'e' || t[e] == 'E')) {
                    e++;
                    if (e < n && (t[e] == '+' || t[e] == '-')) e++;
                    while (e < n && t[e] >= '0' && t[e] <= '9') e++;
                }
            }
            while (e < n && (t[e] == 'u' || t[e] == 'U' || t[e] == 'l' ||
                             t[e] == 'L' || t[e] == 'f' || t[e] == 'F')) e++;
            ed_mark(hl, i, e, ED_HL_NUMBER);
            i = e;
            continue;
        }

        if (ed_ident_start(t[i])) {
            int e = i;
            while (e < n && ed_ident_char(t[e])) e++;
            int wlen = e - i;
            if (ed_word_in(ed_keywords, (int)(sizeof(ed_keywords) / sizeof(ed_keywords[0])),
                           t + i, wlen))
                ed_mark(hl, i, e, ED_HL_KEYWORD);
            else if (ed_word_in(ed_types, (int)(sizeof(ed_types) / sizeof(ed_types[0])),
                                t + i, wlen))
                ed_mark(hl, i, e, ED_HL_TYPE);
            i = e;
            continue;
        }

        i++;
    }
}

/* Re-scan on edit only: the fingerprint plus the mode decide staleness. */
static void editor_hl_refresh(editor_state_t *st) {
    int n = st->len;
    if (n > (int)sizeof(st->hl_kind)) n = (int)sizeof(st->hl_kind);
    bool want = editor_highlight_on(st);
    if (st->hl_valid && st->hl_on == want) {
        uint32_t h = ed_hash(st->text, n);
        if (h == st->hl_hash) return;
        st->hl_hash = h;
    }
    if (want) {
        editor_hl_scan(st);
        int cap = (int)sizeof(st->hl_kind);
        st->hl_len = st->len;
        if (st->hl_len > cap) st->hl_len = cap;
    } else {
        st->hl_len = 0;
    }
    st->hl_on = want;
    st->hl_valid = true;
}

static color_t editor_char_color(const editor_state_t *st, int i) {
    if (!st->hl_on || i < 0 || i >= st->hl_len) return TH_TEXT_PRIMARY;
    switch (st->hl_kind[i]) {
        case ED_HL_KEYWORD: return TH_ACCENT_PRIMARY;
        case ED_HL_TYPE:    return TH_TERM_WARN;
        case ED_HL_STRING:  return TH_TERM_OK;
        case ED_HL_COMMENT: return TH_TEXT_MUTED;
        case ED_HL_NUMBER:  return TH_TERM_ERR;
        case ED_HL_PREPROC: return TH_TEXT_DIM;
        default:            return TH_TEXT_PRIMARY;
    }
}

/* ---- undo / redo ring buffers -------------------------------------------- */

static void editor_snap_push(char *texts[ED_UNDO_MAX], int *lens, int *cursors,
                             int *head, int *count,
                             const char *buf, int len, int cursor) {
    char *copy = (char *)kmalloc((size_t)len + 1);
    if (!copy) return;
    int idx = *head;
    if (*count == ED_UNDO_MAX) {
        if (texts[idx]) kfree(texts[idx]);
    } else {
        (*count)++;
    }
    memcpy(copy, buf, (size_t)len);
    copy[len] = '\0';
    texts[idx] = copy;
    lens[idx] = len;
    cursors[idx] = cursor;
    *head = (idx + 1) % ED_UNDO_MAX;
}

static bool editor_snap_pop(char *texts[ED_UNDO_MAX], int *lens, int *cursors,
                            int *head, int *count, editor_state_t *st) {
    if (*count <= 0) return false;
    int idx = (*head - 1 + ED_UNDO_MAX) % ED_UNDO_MAX;
    char *buf = texts[idx];
    if (!buf) {
        *head = idx;
        (*count)--;
        return false;
    }
    int len = lens[idx];
    if (len > (int)sizeof(st->text) - 1) len = (int)sizeof(st->text) - 1;
    memcpy(st->text, buf, (size_t)len);
    st->text[len] = '\0';
    st->len = len;
    st->cursor = cursors[idx];
    if (st->cursor > st->len) st->cursor = st->len;
    if (st->cursor < 0) st->cursor = 0;
    kfree(buf);
    texts[idx] = NULL;
    *head = idx;
    (*count)--;
    return true;
}

static void editor_snap_discard_all(char *texts[ED_UNDO_MAX], int *count, int *head) {
    for (int i = 0; i < ED_UNDO_MAX; i++)
        if (texts[i]) { kfree(texts[i]); texts[i] = NULL; }
    *count = 0;
    *head = 0;
}

/* Snapshot before an edit boundary and drop the redo future. */
static void editor_snapshot(editor_state_t *st) {
    editor_snap_push(st->undo_text, st->undo_len, st->undo_cursor,
                     &st->undo_head, &st->undo_count, st->text, st->len, st->cursor);
    editor_snap_discard_all(st->redo_text, &st->redo_count, &st->redo_head);
}

static void editor_undo(editor_state_t *st) {
    if (st->undo_count <= 0) {
        ui_strcpy(st->status, sizeof(st->status), "Nothing to undo");
        sound_play_click();
        return;
    }
    editor_snap_push(st->redo_text, st->redo_len, st->redo_cursor,
                     &st->redo_head, &st->redo_count, st->text, st->len, st->cursor);
    if (!editor_snap_pop(st->undo_text, st->undo_len, st->undo_cursor,
                         &st->undo_head, &st->undo_count, st))
        return;
    st->sel_active = false;
    ui_strcpy(st->status, sizeof(st->status), "Undo");
    sound_play_click();
}

static void editor_redo(editor_state_t *st) {
    if (st->redo_count <= 0) {
        ui_strcpy(st->status, sizeof(st->status), "Nothing to redo");
        sound_play_click();
        return;
    }
    editor_snap_push(st->undo_text, st->undo_len, st->undo_cursor,
                     &st->undo_head, &st->undo_count, st->text, st->len, st->cursor);
    if (!editor_snap_pop(st->redo_text, st->redo_len, st->redo_cursor,
                         &st->redo_head, &st->redo_count, st))
        return;
    st->sel_active = false;
    ui_strcpy(st->status, sizeof(st->status), "Redo");
    sound_play_click();
}

/* ---- selection / clipboard ------------------------------------------------ */

static void editor_sel_range(const editor_state_t *st, int *lo, int *hi) {
    if (!st->sel_active || st->sel_anchor == st->cursor) {
        *lo = *hi = st->cursor;
        return;
    }
    if (st->sel_anchor < st->cursor) {
        *lo = st->sel_anchor;
        *hi = st->cursor;
    } else {
        *lo = st->cursor;
        *hi = st->sel_anchor;
    }
}

/* Remove the selected span; call editor_snapshot() first. */
static void editor_sel_delete(editor_state_t *st) {
    int lo, hi;
    editor_sel_range(st, &lo, &hi);
    st->sel_active = false;
    if (lo >= hi) return;
    int span = hi - lo;
    for (int i = lo; i + span <= st->len; i++) st->text[i] = st->text[i + span];
    st->len -= span;
    st->text[st->len] = '\0';
    st->cursor = lo;
    st->dirty = true;
}

static bool editor_word_char(char ch) {
    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
           (ch >= '0' && ch <= '9') || ch == '_';
}

/* Word under the caret (used when there is no active selection). */
static void editor_word_at(editor_state_t *st, int *lo, int *hi) {
    int i = st->cursor;
    if (i > st->len) i = st->len;
    int s = i, e = i;
    while (s > 0 && editor_word_char(st->text[s - 1])) s--;
    while (e < st->len && editor_word_char(st->text[e])) e++;
    if (s == e) s = e = i;
    *lo = s;
    *hi = e;
}

static void editor_insert(editor_state_t *st, char ch) {
    if (st->len >= (int)sizeof(st->text) - 2) return;
    for (int i = st->len; i >= st->cursor; i--) st->text[i + 1] = st->text[i];
    st->text[st->cursor++] = ch;
    st->len++;
    st->dirty = true;
}

static void editor_copy(editor_state_t *st) {
    int lo, hi;
    if (st->sel_active) editor_sel_range(st, &lo, &hi);
    else editor_word_at(st, &lo, &hi);
    if (hi <= lo) {
        ui_strcpy(st->status, sizeof(st->status), "Nothing to copy");
        sound_play_click();
        return;
    }
    int n = hi - lo;
    char *buf = (char *)kmalloc((size_t)n + 1);
    if (!buf) {
        ui_strcpy(st->status, sizeof(st->status), "Out of memory");
        return;
    }
    memcpy(buf, st->text + lo, (size_t)n);
    buf[n] = '\0';
    clipboard_set(buf, (size_t)n);
    kfree(buf);
    snprintf(st->status, sizeof(st->status), "Copied %d chars", n);
    sound_play_click();
}

static void editor_cut(editor_state_t *st) {
    int lo, hi;
    if (st->sel_active) editor_sel_range(st, &lo, &hi);
    else editor_word_at(st, &lo, &hi);
    if (hi <= lo) {
        ui_strcpy(st->status, sizeof(st->status), "Nothing to cut");
        sound_play_click();
        return;
    }
    int n = hi - lo;
    char *buf = (char *)kmalloc((size_t)n + 1);
    if (!buf) {
        ui_strcpy(st->status, sizeof(st->status), "Out of memory");
        return;
    }
    memcpy(buf, st->text + lo, (size_t)n);
    buf[n] = '\0';
    clipboard_set(buf, (size_t)n);
    kfree(buf);
    editor_snapshot(st);
    st->sel_active = true;
    st->sel_anchor = lo;
    st->cursor = hi;
    editor_sel_delete(st);
    snprintf(st->status, sizeof(st->status), "Cut %d chars", n);
    sound_play_click();
}

static void editor_paste(editor_state_t *st) {
    const char *clip = clipboard_get_text();
    if (!clip || !*clip) {
        ui_strcpy(st->status, sizeof(st->status), "Clipboard is empty");
        sound_play_click();
        return;
    }
    editor_snapshot(st);
    if (st->sel_active) editor_sel_delete(st);
    int pasted = 0;
    for (const char *p = clip; *p; p++) {
        char ch = *p;
        if (ch == '\r') {
            if (p[1] == '\n') continue;
            ch = '\n';
        }
        if (st->len < (int)sizeof(st->text) - 2) {
            editor_insert(st, ch);
            pasted++;
        }
    }
    snprintf(st->status, sizeof(st->status), "Pasted %d chars", pasted);
    sound_play_click();
}

static void editor_select_all(editor_state_t *st) {
    st->sel_active = true;
    st->sel_anchor = 0;
    st->cursor = st->len;
    ui_strcpy(st->status, sizeof(st->status), "Selected all");
    sound_play_click();
}

/* ---- caret movement ------------------------------------------------------ */

static int editor_line_start(const editor_state_t *st, int pos) {
    while (pos > 0 && st->text[pos - 1] != '\n') pos--;
    return pos;
}

static int editor_line_end(const editor_state_t *st, int pos) {
    while (pos < st->len && st->text[pos] != '\n') pos++;
    return pos;
}

static int editor_col(const editor_state_t *st, int pos) {
    return pos - editor_line_start(st, pos);
}

static int editor_caret_up(editor_state_t *st) {
    int col = editor_col(st, st->cursor);
    int ls = editor_line_start(st, st->cursor);
    if (ls == 0) return st->cursor;
    int prev_end = ls - 1;
    int prev_start = editor_line_start(st, prev_end);
    int plen = prev_end - prev_start;
    return prev_start + (col < plen ? col : plen);
}

static int editor_caret_down(editor_state_t *st) {
    int col = editor_col(st, st->cursor);
    int le = editor_line_end(st, st->cursor);
    if (le >= st->len) return st->cursor;
    int next_start = le + 1;
    int next_end = editor_line_end(st, next_start);
    int nlen = next_end - next_start;
    return next_start + (col < nlen ? col : nlen);
}

/* Map a click inside the body rect to a character index. */
static int editor_index_at(editor_state_t *st, int x, int y, const rect_t *body) {
    int row = (y - (body->y + 8)) / ED_LINE_H;
    int col = (x - (body->x + 10)) / 8;
    if (row < 0) row = 0;
    if (col < 0) col = 0;
    int r = 0, c = 0;
    for (int i = 0; i < st->len; i++) {
        if (r == row && c >= col) return i;
        if (st->text[i] == '\n') {
            if (r == row) return i;
            r++;
            c = 0;
            continue;
        }
        c++;
    }
    return st->len;
}

/* ---- document operations ------------------------------------------------- */

static void editor_new_doc(editor_state_t *st) {
    editor_snapshot(st);
    memset(st->text, 0, sizeof(st->text));
    st->len = 0;
    st->cursor = 0;
    st->sel_active = false;
    st->dirty = false;
    ui_strcpy(st->status, sizeof(st->status), "New document created");
    sound_play_click();
}

static void editor_clear_doc(editor_state_t *st) {
    editor_snapshot(st);
    memset(st->text, 0, sizeof(st->text));
    st->len = 0;
    st->cursor = 0;
    st->sel_active = false;
    st->dirty = true;
    ui_strcpy(st->status, sizeof(st->status), "Buffer cleared");
    sound_play_click();
}

static void editor_open(editor_state_t *st) {
    vfs_node_t *n = vfs_resolve_path(st->path);
    if (!n || !(n->flags & VFS_FILE)) {
        snprintf(st->status, sizeof(st->status), "Cannot open %s", st->path);
        sound_play_click();
        return;
    }
    editor_snapshot(st);
    st->len = 0;
    st->text[0] = '\0';
    uint8_t buf[512];
    uint32_t off = 0;
    while (off < n->length && st->len < (int)sizeof(st->text) - 1) {
        uint32_t chunk = n->length - off;
        if (chunk > sizeof(buf)) chunk = sizeof(buf);
        int got = vfs_read(n, off, chunk, buf);
        if (got <= 0) break;
        if (st->len + got >= (int)sizeof(st->text))
            got = (int)sizeof(st->text) - 1 - st->len;
        memcpy(st->text + st->len, buf, (size_t)got);
        st->len += got;
        off += (uint32_t)got;
    }
    st->text[st->len] = '\0';
    st->cursor = 0;
    st->sel_active = false;
    st->dirty = false;
    snprintf(st->status, sizeof(st->status), "Opened %s", st->path);
    sound_play_chime();
}

/* Write the buffer to st->path: overwrite an existing file, otherwise create
 * it in the parent directory (ramfs helper, same as the file copy path). */
static void editor_save(editor_state_t *st) {
    vfs_node_t *f = vfs_resolve_path(st->path);
    if (!f || !(f->flags & VFS_FILE)) {
        char dirpath[64];
        const char *name;
        const char *slash = strrchr(st->path, '/');
        if (!slash) {
            ui_strcpy(dirpath, sizeof(dirpath), "/");
            name = st->path;
        } else if (slash == st->path) {
            dirpath[0] = '/';
            dirpath[1] = '\0';
            name = slash + 1;
        } else {
            size_t dlen = (size_t)(slash - st->path);
            if (dlen > sizeof(dirpath) - 1) dlen = sizeof(dirpath) - 1;
            memcpy(dirpath, st->path, dlen);
            dirpath[dlen] = '\0';
            name = slash + 1;
        }
        if (!*name) {
            ui_strcpy(st->status, sizeof(st->status), "Path names a directory");
            sound_play_click();
            return;
        }
        vfs_node_t *dir = vfs_resolve_path(dirpath);
        if (!dir || !(dir->flags & VFS_DIRECTORY)) {
            ui_strcpy(st->status, sizeof(st->status), "No such directory");
            sound_play_click();
            /* Show error in Editor window */
            snprintf(st->status, sizeof(st->status), "Save error: dir not found %s", st->path);
            return;
        }
        if (dir->create) {
            if (dir->create(dir, name, 0644) == 0 && dir->finddir) {
                f = dir->finddir(dir, name);
            }
        }
        /* Remove ramfs fallback: /home is mounted on FAT persistent storage.
         * If create failed, f remains NULL and the caller will report an error. */
        /* Old fallback: } else {
            f = ramfs_create_file(dir, name);
        } */
        if (!f) {
            ui_strcpy(st->status, sizeof(st->status), "Cannot create file");
            /* Show error in Editor window */
            snprintf(st->status, sizeof(st->status), "Save error: cannot create %s", st->path);
            sound_play_click();
            return;
        }
    }
    int bytes_written = vfs_write(f, 0, (uint32_t)st->len, (const uint8_t *)st->text);
    if (bytes_written != st->len) {
        ui_strcpy(st->status, sizeof(st->status), "Write failed");
        /* Show error in Editor window */
        snprintf(st->status, sizeof(st->status), "Save error: wrote %d of %d bytes", bytes_written, st->len);
        sound_play_click();
        return;
    }
    {
        extern int bcache_sync(void *dev);
        bcache_sync(NULL);
    }
    st->dirty = false;
    snprintf(st->status, sizeof(st->status), "Saved to %s", st->path);
    /* Log save: path, bytes written, result */
    kprintf("[EDITOR] save: path=%s bytes=%d result=success\n", st->path, st->len);
    sound_play_chime();
}

/* Save As: hand the caret to the path field, then Save writes the new path. */
static void editor_save_as(editor_state_t *st) {
    st->path_field.w.focused = true;
    ui_strcpy(st->status, sizeof(st->status), "Edit path, then press Save");
    sound_play_click();
}

static void editor_path_changed(wg_widget_t *w, void *user) {
    (void)w;
    editor_state_t *st = (editor_state_t *)user;
    ui_strcpy(st->path, sizeof(st->path), wg_textfield_text(&st->path_field));
    ui_strcpy(editor_view_lang, sizeof(editor_view_lang),
              editor_source_is_c(st) ? "Language: C source" : "Language: Plain text");
}

/* ---- lifecycle ----------------------------------------------------------- */

static void editor_release_state(editor_state_t *st) {
    if (!st) return;
    for (int i = 0; i < ED_UNDO_MAX; i++) {
        if (st->undo_text[i]) { kfree(st->undo_text[i]); st->undo_text[i] = NULL; }
        if (st->redo_text[i]) { kfree(st->redo_text[i]); st->redo_text[i] = NULL; }
    }
    kfree(st);
}

static void editor_detach_menu_bar(wm_window_t *w) {
    if (editor_win == w) {
        editor_win = NULL;
        desktop_set_menu_bar(NULL, NULL);
    }
}

static void editor_close(wm_window_t *w) {
    editor_state_t *st = (editor_state_t *)w->user;
    editor_detach_menu_bar(w);
    w->user = NULL;
    editor_release_state(st);
    wm_destroy(w);
}

static void editor_on_close(wm_window_t *w) {
    editor_state_t *st = (editor_state_t *)w->user;
    editor_detach_menu_bar(w);
    w->user = NULL;
    editor_release_state(st);
}

/* ---- menu bar (About pattern) -------------------------------------------- */

static void editor_after_action(editor_state_t *st) {
    if (st->win) wm_invalidate(st->win);
}

static void editor_menu_new(wg_widget_t *w, void *user) {
    (void)w;
    editor_state_t *st = (editor_state_t *)user;
    editor_new_doc(st);
    editor_after_action(st);
}

static void editor_menu_open(wg_widget_t *w, void *user) {
    (void)w;
    editor_state_t *st = (editor_state_t *)user;
    editor_open(st);
    editor_after_action(st);
}

static void editor_menu_save(wg_widget_t *w, void *user) {
    (void)w;
    editor_state_t *st = (editor_state_t *)user;
    editor_save(st);
    editor_after_action(st);
}

static void editor_menu_save_as(wg_widget_t *w, void *user) {
    (void)w;
    editor_state_t *st = (editor_state_t *)user;
    editor_save_as(st);
    editor_after_action(st);
}

static void editor_menu_close_win(wg_widget_t *w, void *user) {
    (void)w;
    editor_state_t *st = (editor_state_t *)user;
    if (st->win) editor_close(st->win);
}

static void editor_menu_undo(wg_widget_t *w, void *user) {
    (void)w;
    editor_state_t *st = (editor_state_t *)user;
    editor_undo(st);
    editor_after_action(st);
}

static void editor_menu_redo(wg_widget_t *w, void *user) {
    (void)w;
    editor_state_t *st = (editor_state_t *)user;
    editor_redo(st);
    editor_after_action(st);
}

static void editor_menu_cut(wg_widget_t *w, void *user) {
    (void)w;
    editor_state_t *st = (editor_state_t *)user;
    editor_cut(st);
    editor_after_action(st);
}

static void editor_menu_copy(wg_widget_t *w, void *user) {
    (void)w;
    editor_state_t *st = (editor_state_t *)user;
    editor_copy(st);
    editor_after_action(st);
}

static void editor_menu_paste(wg_widget_t *w, void *user) {
    (void)w;
    editor_state_t *st = (editor_state_t *)user;
    editor_paste(st);
    editor_after_action(st);
}

static void editor_menu_select_all(wg_widget_t *w, void *user) {
    (void)w;
    editor_state_t *st = (editor_state_t *)user;
    editor_select_all(st);
    editor_after_action(st);
}

static void editor_menu_syntax_toggle(wg_widget_t *w, void *user) {
    (void)w;
    editor_state_t *st = (editor_state_t *)user;
    st->syntax_on = !st->syntax_on;
    st->hl_valid = false;
    for (int i = 0; i < editor_view_menu.item_count; i++)
        if (strcmp(editor_view_menu.items[i].label, "Syntax Highlighting") == 0)
            editor_view_menu.items[i].checkmark = st->syntax_on;
    if (editor_highlight_on(st))
        ui_strcpy(st->status, sizeof(st->status), "Syntax highlighting on");
    else if (st->syntax_on)
        ui_strcpy(st->status, sizeof(st->status), "Syntax highlighting on (C sources only)");
    else
        ui_strcpy(st->status, sizeof(st->status), "Syntax highlighting off");
    sound_play_click();
    editor_after_action(st);
}

static void editor_build_menus(editor_state_t *st) {
    wg_menubar_init(&editor_bar, rect_make(0, 0, 1, WM_MENUBAR_H));

    wg_menu_t *m = &editor_file_menu;
    m->title = "File";
    m->item_count = 0;
    m->items[m->item_count++] = (wg_menu_item_t){ "New", NULL, false, false, true, NULL, editor_menu_new, st };
    m->items[m->item_count++] = (wg_menu_item_t){ "Open", NULL, false, false, true, NULL, editor_menu_open, st };
    m->items[m->item_count++] = (wg_menu_item_t){ "Save", NULL, false, false, true, NULL, editor_menu_save, st };
    m->items[m->item_count++] = (wg_menu_item_t){ "Save As", NULL, false, false, true, NULL, editor_menu_save_as, st };
    m->items[m->item_count++] = (wg_menu_item_t){ "", NULL, true, false, true, NULL, NULL, NULL };
    m->items[m->item_count++] = (wg_menu_item_t){ "Close", NULL, false, false, true, NULL, editor_menu_close_win, st };
    wg_menubar_add(&editor_bar, "File", m);

    m = &editor_edit_menu;
    m->title = "Edit";
    m->item_count = 0;
    m->items[m->item_count++] = (wg_menu_item_t){ "Undo", "Ctrl+Z", false, false, true, NULL, editor_menu_undo, st };
    m->items[m->item_count++] = (wg_menu_item_t){ "Redo", "Ctrl+Y", false, false, true, NULL, editor_menu_redo, st };
    m->items[m->item_count++] = (wg_menu_item_t){ "", NULL, true, false, true, NULL, NULL, NULL };
    m->items[m->item_count++] = (wg_menu_item_t){ "Cut", "Ctrl+X", false, false, true, NULL, editor_menu_cut, st };
    m->items[m->item_count++] = (wg_menu_item_t){ "Copy", "Ctrl+C", false, false, true, NULL, editor_menu_copy, st };
    m->items[m->item_count++] = (wg_menu_item_t){ "Paste", "Ctrl+V", false, false, true, NULL, editor_menu_paste, st };
    m->items[m->item_count++] = (wg_menu_item_t){ "", NULL, true, false, true, NULL, NULL, NULL };
    m->items[m->item_count++] = (wg_menu_item_t){ "Select All", "Ctrl+A", false, false, true, NULL, editor_menu_select_all, st };
    wg_menubar_add(&editor_bar, "Edit", m);

    m = &editor_view_menu;
    m->title = "View";
    m->item_count = 0;
    m->items[m->item_count++] = (wg_menu_item_t){ "Syntax Highlighting", NULL, false, st->syntax_on, true, NULL, editor_menu_syntax_toggle, st };
    m->items[m->item_count++] = (wg_menu_item_t){ "", NULL, true, false, true, NULL, NULL, NULL };
    ui_strcpy(editor_view_lang, sizeof(editor_view_lang),
              editor_source_is_c(st) ? "Language: C source" : "Language: Plain text");
    m->items[m->item_count++] = (wg_menu_item_t){ editor_view_lang, NULL, false, false, false, NULL, NULL, NULL };
    wg_menubar_add(&editor_bar, "View", m);
}

/* ---- painting ------------------------------------------------------------ */

static void editor_paint(wm_window_t *w, surface_t *s, const rect_t *c) {
    editor_state_t *st = (editor_state_t *)w->user;
    if (!st) return;
    surface_fill_rect(s, c, RGB(0x12, 0x16, 0x1F));

    editor_layout_t L;
    editor_layout(&L, c->w, c->h);

    /* Menu bar strip (the desktop paints the bar itself on top of it). */
    rect_t band = { c->x, c->y, c->w, WM_MENUBAR_H };
    surface_fill_rect(s, &band, TH_SURFACE_ALT);
    surface_fill_rect(s, &(rect_t){ c->x, c->y + WM_MENUBAR_H - 1, c->w, 1 }, TH_BORDER);

    /* Toolbar row: [ New ] [ Open ] [ Save ] [ Save As ] [ Clear ] ... [ Undo ] [ Redo ] */
    rect_t bar = { c->x, c->y + WM_MENUBAR_H, c->w, 36 };
    surface_fill_rect(s, &bar, RGB(0x1A, 0x20, 0x2C));
    surface_rect_outline(s, &bar, RGB(0x28, 0x32, 0x44), 1);

    rect_t b_new = editor_at(L.r_new, c->x, c->y);
    rect_t b_open = editor_at(L.r_open, c->x, c->y);
    rect_t b_save = editor_at(L.r_save, c->x, c->y);
    rect_t b_saveas = editor_at(L.r_saveas, c->x, c->y);
    rect_t b_clear = editor_at(L.r_clear, c->x, c->y);
    rect_t b_undo = editor_at(L.r_undo, c->x, c->y);
    rect_t b_redo = editor_at(L.r_redo, c->x, c->y);

    surface_rounded_fill(s, &b_new, 4, st->hover_action == 1 ? RGB(0x35, 0x40, 0x54) : RGB(0x25, 0x2E, 0x3E));
    surface_rounded_fill(s, &b_open, 4, st->hover_action == 2 ? RGB(0x35, 0x40, 0x54) : RGB(0x25, 0x2E, 0x3E));
    surface_rounded_fill(s, &b_save, 4, st->hover_action == 3 ? RGB(0x38, 0x8B, 0xFD) : RGB(0x1F, 0x6F, 0xEB));
    surface_rounded_fill(s, &b_saveas, 4, st->hover_action == 4 ? RGB(0x35, 0x40, 0x54) : RGB(0x25, 0x2E, 0x3E));
    surface_rounded_fill(s, &b_clear, 4, st->hover_action == 5 ? RGB(0x35, 0x40, 0x54) : RGB(0x25, 0x2E, 0x3E));
    surface_rounded_fill(s, &b_undo, 4, st->hover_action == 6 ? RGB(0x35, 0x40, 0x54) : RGB(0x25, 0x2E, 0x3E));
    surface_rounded_fill(s, &b_redo, 4, st->hover_action == 7 ? RGB(0x35, 0x40, 0x54) : RGB(0x25, 0x2E, 0x3E));

    text_draw(s, font_ui(), b_new.x + 14, b_new.y + 5, "New", TH_TEXT_PRIMARY);
    text_draw(s, font_ui(), b_open.x + 14, b_open.y + 5, "Open", TH_TEXT_PRIMARY);
    text_draw(s, font_bold(), b_save.x + 11, b_save.y + 5, "Save", TH_TEXT_PRIMARY);
    text_draw(s, font_ui(), b_saveas.x + 8, b_saveas.y + 5, "Save As", TH_TEXT_PRIMARY);
    text_draw(s, font_ui(), b_clear.x + 11, b_clear.y + 5, "Clear", TH_TEXT_PRIMARY);
    text_draw(s, font_ui(), b_undo.x + 6, b_undo.y + 5, "Undo", TH_TEXT_PRIMARY);
    text_draw(s, font_ui(), b_redo.x + 6, b_redo.y + 5, "Redo", TH_TEXT_PRIMARY);

    /* Editable path field (real open / save-as target). */
    text_draw(s, font_ui(), c->x + 12, c->y + L.r_path.y + 6, "Path", TH_TEXT_SECONDARY);
    st->path_field.w.r = editor_at(L.r_path, c->x, c->y);
    wg_paint(&st->path_field.w, s);

    /* Line-number gutter */
    rect_t gutter = editor_at(L.r_gutter, c->x, c->y);
    rect_t body = editor_at(L.r_body, c->x, c->y);
    if (L.r_gutter.h > 0) {
        surface_fill_rect(s, &gutter, RGB(0x10, 0x13, 0x1A));
        rect_t div = { c->x + ED_GUTTER_W, body.y, 1, L.r_body.h };
        surface_fill_rect(s, &div, RGB(0x22, 0x2A, 0x38));
    }

    /* Multi-line text with line numbers, selection and caret */
    int text_x = body.x + 10;
    int cur_x = text_x;
    int cur_y = body.y + 8;
    int line_no = 1;

    int sel_lo = 0, sel_hi = 0;
    editor_sel_range(st, &sel_lo, &sel_hi);
    bool sel_on = st->sel_active && sel_hi > sel_lo;

    /* Syntax highlighting: rescanned only when the buffer changed. */
    editor_hl_refresh(st);

    char lno_buf[8];
    if (cur_y < body.y + body.h) {
        ui_utoa((uint64_t)line_no, lno_buf, sizeof(lno_buf));
        text_draw(s, font_mono(), c->x + 8, cur_y, lno_buf, RGB(0x4A, 0x55, 0x68));
    }

    int caret_px = cur_x, caret_py = cur_y;

    for (int i = 0; i <= st->len; i++) {
        if (i == st->cursor) {
            caret_px = cur_x;
            caret_py = cur_y;
        }
        if (i == st->len) break;

        char ch = st->text[i];
        if (ch == '\n') {
            line_no++;
            cur_x = text_x;
            cur_y += ED_LINE_H;
            if (cur_y < body.y + body.h) {
                ui_utoa((uint64_t)line_no, lno_buf, sizeof(lno_buf));
                text_draw(s, font_mono(), c->x + 8, cur_y, lno_buf, RGB(0x4A, 0x55, 0x68));
            }
        } else {
            if (cur_y < body.y + body.h) {
                if (sel_on && i >= sel_lo && i < sel_hi)
                    surface_fill_rect(s, &(rect_t){ cur_x, cur_y, 8, ED_LINE_H }, TH_SELECTION);
                char s_one[2] = { ch, 0 };
                text_draw(s, font_mono(), cur_x, cur_y, s_one, editor_char_color(st, i));
            }
            cur_x += 8; /* monospace character width */
        }
    }

    /* Blinking caret cursor */
    if ((timer_get_ticks() / 300) % 2 == 0) {
        rect_t caret_r = { caret_px, caret_py + 1, 2, 14 };
        surface_fill_rect(s, &caret_r, TH_ACCENT_PRIMARY);
    }

    /* Bottom status bar */
    rect_t status_bar = editor_at(L.r_status, c->x, c->y);
    surface_fill_rect(s, &status_bar, RGB(0x0E, 0x12, 0x18));
    surface_rect_outline(s, &status_bar, RGB(0x1F, 0x26, 0x33), 1);

    int caret_line = 1, caret_col = 0;
    for (int i = 0; i < st->cursor && i < st->len; i++) {
        if (st->text[i] == '\n') { caret_line++; caret_col = 0; }
        else caret_col++;
    }
    char meta_buf[96];
    snprintf(meta_buf, sizeof(meta_buf), "Ln %d, Col %d, Chars %d", caret_line, caret_col + 1, st->len);
    if (sel_on) {
        char sel_buf[24];
        snprintf(sel_buf, sizeof(sel_buf), ", Sel %d", sel_hi - sel_lo);
        ui_cat(meta_buf, sizeof(meta_buf), sel_buf);
    }
    if (st->dirty) ui_cat(meta_buf, sizeof(meta_buf), ", unsaved");
    text_draw(s, font_mono(), c->x + 12, status_bar.y + 7, meta_buf, TH_TEXT_SECONDARY);
    text_draw(s, font_ui(), c->x + c->w - 12 - text_width(font_ui(), st->status),
              status_bar.y + 7, st->status, TH_ACCENT_PRIMARY);
}

/* ---- events -------------------------------------------------------------- */

static bool editor_event(wm_window_t *w, const gui_event_t *e) {
    editor_state_t *st = (editor_state_t *)w->user;
    if (!st) return false;
    rect_t sc;
    wm_client_screen_rect(w, &sc);
    editor_layout_t L;
    editor_layout(&L, sc.w, sc.h);

    rect_t r_new = editor_at(L.r_new, sc.x, sc.y);
    rect_t r_open = editor_at(L.r_open, sc.x, sc.y);
    rect_t r_save = editor_at(L.r_save, sc.x, sc.y);
    rect_t r_saveas = editor_at(L.r_saveas, sc.x, sc.y);
    rect_t r_clear = editor_at(L.r_clear, sc.x, sc.y);
    rect_t r_undo = editor_at(L.r_undo, sc.x, sc.y);
    rect_t r_redo = editor_at(L.r_redo, sc.x, sc.y);
    rect_t r_path = editor_at(L.r_path, sc.x, sc.y);
    rect_t r_body = editor_at(L.r_body, sc.x, sc.y);

    if (e->type == EV_MOUSE_MOVE) {
        int old_act = st->hover_action;
        st->hover_action = editor_button_at(&L, e->x - sc.x, e->y - sc.y);
        if (old_act != st->hover_action) wm_invalidate(w);
        return false;
    }

    if (e->type == EV_MOUSE_DOWN && e->button == 0) {
        if (rect_contains_point(&r_new, e->x, e->y)) {
            editor_new_doc(st);
            wm_invalidate(w);
            return true;
        }
        if (rect_contains_point(&r_open, e->x, e->y)) {
            editor_open(st);
            wm_invalidate(w);
            return true;
        }
        if (rect_contains_point(&r_save, e->x, e->y)) {
            editor_save(st);
            wm_invalidate(w);
            return true;
        }
        if (rect_contains_point(&r_saveas, e->x, e->y)) {
            editor_save_as(st);
            wm_invalidate(w);
            return true;
        }
        if (rect_contains_point(&r_clear, e->x, e->y)) {
            editor_clear_doc(st);
            wm_invalidate(w);
            return true;
        }
        if (rect_contains_point(&r_undo, e->x, e->y)) {
            editor_undo(st);
            wm_invalidate(w);
            return true;
        }
        if (rect_contains_point(&r_redo, e->x, e->y)) {
            editor_redo(st);
            wm_invalidate(w);
            return true;
        }
        if (rect_contains_point(&r_path, e->x, e->y)) {
            st->path_field.w.focused = true;
            wm_invalidate(w);
            return true;
        }
        if (e->y >= r_body.y) {
            /* Click places the caret; the path field loses focus. */
            st->path_field.w.focused = false;
            st->sel_active = false;
            st->cursor = editor_index_at(st, e->x, e->y, &r_body);
            sound_play_click();
            wm_invalidate(w);
            return true;
        }
        st->path_field.w.focused = false;
        wm_invalidate(w);
        return true;
    }

    if (e->type == EV_KEY_DOWN) {
        bool ctrl = (e->modifiers & KMOD_CTRL) != 0;
        bool shift = (e->modifiers & KMOD_SHIFT) != 0;

        if (ctrl) {
            switch (e->keycode) {
                case KEY_S:
                    if (shift) editor_save_as(st);
                    else editor_save(st);
                    wm_invalidate(w);
                    return true;
                case KEY_O: editor_open(st); wm_invalidate(w); return true;
                case KEY_N: editor_new_doc(st); wm_invalidate(w); return true;
                case KEY_C: editor_copy(st); wm_invalidate(w); return true;
                case KEY_X: editor_cut(st); wm_invalidate(w); return true;
                case KEY_V: editor_paste(st); wm_invalidate(w); return true;
                case KEY_Z: editor_undo(st); wm_invalidate(w); return true;
                case KEY_Y: editor_redo(st); wm_invalidate(w); return true;
                case KEY_A: editor_select_all(st); wm_invalidate(w); return true;
                default: return false;
            }
        }

        /* While the path field has focus it takes the editing keys. */
        if (st->path_field.w.focused) {
            if (e->keycode == GUIKEY_TAB || e->keycode == GUIKEY_ESCAPE) {
                st->path_field.w.focused = false;
                wm_invalidate(w);
                return true;
            }
            if (wg_event(&st->path_field.w, e)) {
                ui_strcpy(st->path, sizeof(st->path), wg_textfield_text(&st->path_field));
                wm_invalidate(w);
                return true;
            }
        }

        if (e->keycode == GUIKEY_ESCAPE) {
            editor_close(w);
            return true;
        }

        if (e->keycode == GUIKEY_LEFT) {
            if (shift && !st->sel_active) {
                st->sel_anchor = st->cursor;
                st->sel_active = true;
            }
            if (st->cursor > 0) st->cursor--;
            if (!shift) st->sel_active = false;
            wm_invalidate(w);
            return true;
        }
        if (e->keycode == GUIKEY_RIGHT) {
            if (shift && !st->sel_active) {
                st->sel_anchor = st->cursor;
                st->sel_active = true;
            }
            if (st->cursor < st->len) st->cursor++;
            if (!shift) st->sel_active = false;
            wm_invalidate(w);
            return true;
        }
        if (e->keycode == GUIKEY_UP) {
            if (shift && !st->sel_active) {
                st->sel_anchor = st->cursor;
                st->sel_active = true;
            }
            st->cursor = editor_caret_up(st);
            if (!shift) st->sel_active = false;
            wm_invalidate(w);
            return true;
        }
        if (e->keycode == GUIKEY_DOWN) {
            if (shift && !st->sel_active) {
                st->sel_anchor = st->cursor;
                st->sel_active = true;
            }
            st->cursor = editor_caret_down(st);
            if (!shift) st->sel_active = false;
            wm_invalidate(w);
            return true;
        }
        if (e->keycode == GUIKEY_HOME) {
            if (shift && !st->sel_active) {
                st->sel_anchor = st->cursor;
                st->sel_active = true;
            }
            st->cursor = editor_line_start(st, st->cursor);
            if (!shift) st->sel_active = false;
            wm_invalidate(w);
            return true;
        }
        if (e->keycode == GUIKEY_END) {
            if (shift && !st->sel_active) {
                st->sel_anchor = st->cursor;
                st->sel_active = true;
            }
            st->cursor = editor_line_end(st, st->cursor);
            if (!shift) st->sel_active = false;
            wm_invalidate(w);
            return true;
        }

        if (e->keycode == GUIKEY_BACKSPACE) {
            if (st->sel_active) {
                editor_snapshot(st);
                editor_sel_delete(st);
            } else if (st->cursor > 0) {
                editor_snapshot(st);
                for (int i = st->cursor - 1; i < st->len; i++)
                    st->text[i] = st->text[i + 1];
                st->cursor--;
                st->len--;
                st->text[st->len] = '\0';
                st->dirty = true;
            }
            sound_play_click();
            wm_invalidate(w);
            return true;
        }
        if (e->keycode == GUIKEY_DELETE) {
            if (st->sel_active) {
                editor_snapshot(st);
                editor_sel_delete(st);
            } else if (st->cursor < st->len) {
                editor_snapshot(st);
                for (int i = st->cursor; i < st->len; i++)
                    st->text[i] = st->text[i + 1];
                st->len--;
                st->text[st->len] = '\0';
                st->dirty = true;
            }
            sound_play_click();
            wm_invalidate(w);
            return true;
        }
        if (e->keycode == GUIKEY_ENTER) {
            if (st->sel_active) {
                editor_snapshot(st);
                editor_sel_delete(st);
            } else {
                editor_snapshot(st);
            }
            editor_insert(st, '\n');
            sound_play_click();
            wm_invalidate(w);
            return true;
        }
        if (e->keycode == GUIKEY_TAB) {
            if (st->sel_active) {
                editor_snapshot(st);
                editor_sel_delete(st);
            } else {
                editor_snapshot(st);
            }
            for (int i = 0; i < 4; i++) editor_insert(st, ' ');
            sound_play_click();
            wm_invalidate(w);
            return true;
        }
        if (e->ascii >= 32 && e->ascii <= 126) {
            if (st->sel_active) {
                editor_snapshot(st);
                editor_sel_delete(st);
            } else {
                editor_snapshot(st);
            }
            editor_insert(st, (char)e->ascii);
            sound_play_click();
            wm_invalidate(w);
            return true;
        }
    }

    return false;
}

void app_open_editor(void) {
    wm_window_t *w = wm_create("Text Editor", 180, 100, 640, 460);
    if (!w) return;
    editor_state_t *st = (editor_state_t *)kmalloc(sizeof(editor_state_t));
    if (!st) return;
    memset(st, 0, sizeof(editor_state_t));
    if (vfs_resolve_path("/home"))
        ui_strcpy(st->path, sizeof(st->path), "/home/notes.txt");
    else if (vfs_resolve_path("/nova"))
        ui_strcpy(st->path, sizeof(st->path), "/nova/notes.txt");
    else
        ui_strcpy(st->path, sizeof(st->path), "/notes.txt");
    ui_strcpy(st->status, sizeof(st->status), "Ready");
    st->syntax_on = true;

    wg_textfield_init(&st->path_field, rect_make(0, 0, 1, 1),
                      "/path/to/file.txt", editor_path_changed, st);
    wg_textfield_set(&st->path_field, st->path);

    /* Default welcome text */
    const char *welcome = "Welcome to MyOS Text Editor!\n"
                          "Type a path above, press Open to load a file,\n"
                          "and Save to write it back to the filesystem.\n"
                          "Ctrl+Z undo, Ctrl+Y redo, Ctrl+C/X/V clipboard.\n";
    ui_strcpy(st->text, sizeof(st->text), welcome);
    st->len = strlen(st->text);
    st->cursor = st->len;
    st->win = w;

    w->user = st;
    w->paint = editor_paint;
    w->event = editor_event;
    w->on_close = editor_on_close;

    editor_win = w;
    editor_build_menus(st);
    desktop_set_menu_bar(w, &editor_bar);
}

/* ---- Sound Studio / Music Player ---------------------------------------- */

typedef struct {
    int  active_note;
    bool is_playing;
    int  bars[16];
    int  hover_key;
    int  hover_action; /* 1: Chime, 2: Scale, 3: Fanfare, 4: Stop */
} player_state_t;

static const struct {
    const char *name;
    uint32_t   freq;
    bool       is_black;
} piano_keys[17] = {
    { "C4",  262, false },
    { "C#4", 277, true  },
    { "D4",  294, false },
    { "D#4", 311, true  },
    { "E4",  330, false },
    { "F4",  349, false },
    { "F#4", 370, true  },
    { "G4",  392, false },
    { "G#4", 415, true  },
    { "A4",  440, false },
    { "A#4", 466, true  },
    { "B4",  494, false },
    { "C5",  523, false },
    { "C#5", 554, true  },
    { "D5",  587, false },
    { "D#5", 622, true  },
    { "E5",  659, false },
};

static void player_play_scale(void) {
    uint32_t scale[8] = { 262, 294, 330, 349, 392, 440, 494, 523 };
    for (int i = 0; i < 8; i++) {
        sound_play_tone(scale[i], 90);
    }
}

static void player_play_fanfare(void) {
    sound_play_tone(392, 80);  /* G4 */
    sound_play_tone(523, 80);  /* C5 */
    sound_play_tone(659, 80);  /* E5 */
    sound_play_tone(784, 160); /* G5 */
}

static void player_paint(wm_window_t *w, surface_t *s, const rect_t *c) {
    player_state_t *st = (player_state_t *)w->user;
    surface_fill_rect(s, c, RGB(0x11, 0x14, 0x1D));

    /* Header audio badge */
    rect_t hdr = { c->x + 12, c->y + 12, c->w - 24, 38 };
    surface_rounded_fill(s, &hdr, 6, RGB(0x19, 0x20, 0x2C));
    surface_rounded_outline(s, &hdr, 6, RGB(0x2A, 0x34, 0x47), 1);

    const char *hw_str = ac97_is_available() ? "Audio Device: Intel AC'97 HD Codec (48kHz DAC)"
                                             : "Audio Device: PC Speaker (PIT Timer 2 / Port 0x61)";
    text_draw(s, font_bold(), hdr.x + 14, hdr.y + 11, hw_str, TH_ACCENT_PRIMARY);

    /* Melodies Preset Bar */
    rect_t btn_chime = { c->x + 14, c->y + 60, 94, 26 };
    rect_t btn_scale = { c->x + 116, c->y + 60, 94, 26 };
    rect_t btn_fan   = { c->x + 218, c->y + 60, 94, 26 };
    rect_t btn_stop  = { c->x + 320, c->y + 60, 74, 26 };

    surface_rounded_fill(s, &btn_chime, 4, st->hover_action == 1 ? RGB(0x38, 0x8B, 0xFD) : RGB(0x1F, 0x6F, 0xEB));
    surface_rounded_fill(s, &btn_scale, 4, st->hover_action == 2 ? RGB(0x38, 0x8B, 0xFD) : RGB(0x1F, 0x6F, 0xEB));
    surface_rounded_fill(s, &btn_fan,   4, st->hover_action == 3 ? RGB(0x38, 0x8B, 0xFD) : RGB(0x1F, 0x6F, 0xEB));
    surface_rounded_fill(s, &btn_stop,  4, st->hover_action == 4 ? RGB(0x40, 0x4C, 0x60) : RGB(0x2A, 0x33, 0x43));

    text_draw(s, font_bold(), btn_chime.x + 14, btn_chime.y + 6, "> Chime", TH_TEXT_PRIMARY);
    text_draw(s, font_bold(), btn_scale.x + 18, btn_scale.y + 6, "> Scale", TH_TEXT_PRIMARY);
    text_draw(s, font_bold(), btn_fan.x + 14,   btn_fan.y + 6,   "> Fanfare", TH_TEXT_PRIMARY);
    text_draw(s, font_bold(), btn_stop.x + 18,  btn_stop.y + 6,  "|| Stop", TH_TEXT_PRIMARY);

    /* Animated Spectrum Visualizer (16 gradient bars) */
    rect_t viz_box = { c->x + 12, c->y + 96, c->w - 24, 76 };
    surface_rounded_fill(s, &viz_box, 6, RGB(0x0C, 0x0E, 0x14));
    surface_rounded_outline(s, &viz_box, 6, RGB(0x22, 0x2A, 0x39), 1);

    uint32_t ticks = timer_get_ticks();
    int bar_w = (viz_box.w - 20 - 15 * 4) / 16;
    for (int b = 0; b < 16; b++) {
        /* Pseudo-wave bounce */
        int wave = ((ticks / 40 + b * 5) % 20);
        if (wave > 10) wave = 20 - wave;
        int bar_h = 10 + wave * 5;
        if (bar_h > 60) bar_h = 60;

        rect_t bar_r = {
            viz_box.x + 10 + b * (bar_w + 4),
            viz_box.y + viz_box.h - 8 - bar_h,
            bar_w, bar_h
        };
        surface_rounded_fill(s, &bar_r, 2, RGB(0x38, 0x8B, 0xFD));
    }

    /* Piano Keyboard: 10 White Keys */
    int white_count = 10;
    int kw = (c->w - 24) / white_count;
    int kh = 120;
    int ky = c->y + 186;

    int white_idx = 0;
    for (int k = 0; k < 17; k++) {
        if (!piano_keys[k].is_black) {
            rect_t wr = { c->x + 12 + white_idx * kw, ky, kw - 2, kh };
            bool hover = (st->hover_key == k);
            color_t wc = hover ? RGB(0x58, 0xA6, 0xFF) : RGB(0xF0, 0xF4, 0xF8);
            surface_rounded_fill(s, &wr, 4, wc);
            surface_rounded_outline(s, &wr, 4, RGB(0x3A, 0x44, 0x54), 1);

            int lw = text_width(font_bold(), piano_keys[k].name);
            text_draw(s, font_bold(), wr.x + (wr.w - lw) / 2, wr.y + wr.h - 22, piano_keys[k].name, RGB(0x15, 0x1A, 0x23));
            white_idx++;
        }
    }

    /* Piano Keyboard: Black Keys overlaid on top */
    white_idx = 0;
    for (int k = 0; k < 17; k++) {
        if (piano_keys[k].is_black) {
            int bx = c->x + 12 + white_idx * kw - (kw / 3);
            rect_t bkr = { bx, ky, (kw * 2) / 3, (kh * 3) / 5 };
            bool hover = (st->hover_key == k);
            color_t bc = hover ? RGB(0x38, 0x8B, 0xFD) : RGB(0x1B, 0x20, 0x2B);
            surface_rounded_fill(s, &bkr, 3, bc);
            surface_rounded_outline(s, &bkr, 3, RGB(0x40, 0x4C, 0x5E), 1);
        } else {
            white_idx++;
        }
    }
}

static bool player_event(wm_window_t *w, const gui_event_t *e) {
    player_state_t *st = (player_state_t *)w->user;
    rect_t c;
    wm_client_screen_rect(w, &c);

    rect_t btn_chime = { c.x + 14, c.y + 60, 94, 26 };
    rect_t btn_scale = { c.x + 116, c.y + 60, 94, 26 };
    rect_t btn_fan   = { c.x + 218, c.y + 60, 94, 26 };
    rect_t btn_stop  = { c.x + 320, c.y + 60, 74, 26 };

    int white_count = 10;
    int kw = (c.w - 24) / white_count;
    int kh = 120;
    int ky = c.y + 186;

    if (e->type == EV_MOUSE_MOVE) {
        int old_act = st->hover_action;
        int old_key = st->hover_key;

        st->hover_action = rect_contains_point(&btn_chime, e->x, e->y) ? 1
                         : rect_contains_point(&btn_scale, e->x, e->y) ? 2
                         : rect_contains_point(&btn_fan, e->x, e->y)   ? 3
                         : rect_contains_point(&btn_stop, e->x, e->y)  ? 4 : 0;

        st->hover_key = -1;
        /* Black keys have click priority */
        int w_idx = 0;
        for (int k = 0; k < 17; k++) {
            if (piano_keys[k].is_black) {
                int bx = c.x + 12 + w_idx * kw - (kw / 3);
                rect_t bkr = { bx, ky, (kw * 2) / 3, (kh * 3) / 5 };
                if (rect_contains_point(&bkr, e->x, e->y)) {
                    st->hover_key = k;
                    break;
                }
            } else {
                w_idx++;
            }
        }
        if (st->hover_key == -1) {
            w_idx = 0;
            for (int k = 0; k < 17; k++) {
                if (!piano_keys[k].is_black) {
                    rect_t wr = { c.x + 12 + w_idx * kw, ky, kw - 2, kh };
                    if (rect_contains_point(&wr, e->x, e->y)) {
                        st->hover_key = k;
                        break;
                    }
                    w_idx++;
                }
            }
        }

        if (old_act != st->hover_action || old_key != st->hover_key)
            wm_invalidate(w);
        return false;
    }

    if (e->type == EV_MOUSE_DOWN && e->button == 0) {
        if (rect_contains_point(&btn_chime, e->x, e->y)) {
            sound_play_chime();
            wm_invalidate(w);
            return true;
        }
        if (rect_contains_point(&btn_scale, e->x, e->y)) {
            player_play_scale();
            wm_invalidate(w);
            return true;
        }
        if (rect_contains_point(&btn_fan, e->x, e->y)) {
            player_play_fanfare();
            wm_invalidate(w);
            return true;
        }
        if (rect_contains_point(&btn_stop, e->x, e->y)) {
            ac97_stop();
            wm_invalidate(w);
            return true;
        }

        if (st->hover_key >= 0 && st->hover_key < 17) {
            sound_play_tone(piano_keys[st->hover_key].freq, 120);
            wm_invalidate(w);
            return true;
        }
    }

    if (e->type == EV_KEY_DOWN && e->keycode == GUIKEY_ESCAPE) {
        wm_close(w);
        return true;
    }

    return false;
}

static void player_on_close(wm_window_t *w) {
    player_state_t *st = (player_state_t *)w->user;
    if (!st) return;
    kfree(st);
    w->user = NULL;
}

void app_open_player(void) {
    wm_window_t *w = wm_create("Sound Studio", 190, 90, 500, 350);
    if (!w) return;
    player_state_t *st = (player_state_t *)kmalloc(sizeof(player_state_t));
    if (!st) return;
    memset(st, 0, sizeof(player_state_t));
    st->hover_key = -1;
    w->user = st;
    w->paint = player_paint;
    w->event = player_event;
    w->on_close = player_on_close;
}

/* ---- Settings / Control Center ------------------------------------------- */

#define SETTINGS_TABS      6
#define SETTINGS_USER_ROWS 6   /* account rows visible on the Users page */

typedef struct {
    int  tab; /* 0: Display & DPI, 1: Audio, 2: Mouse & Input, 3: Storage,
                 4: Network, 5: Users */
    int  hover_btn;
    char msg[64];
    /* Appearance section (tab 0) — toolkit widgets in card space. */
    wg_widget_t appear_root;
    wg_label_t   mode_label;      /* "Theme Mode: Dark" / "Theme Mode: Light" */
    wg_button_t  theme_btn;       /* toggles the palette                     */
    wg_row_t     wallpaper_row;   /* wallpaper choices                       */
    wg_label_t   fb_label;        /* live video mode                         */
    char mode_text[24];
    char btn_text[32];
    char fb_text[64];
    /* Sound page (tab 1) — master volume driven by the real sound layer. */
    int  vol_drag;                /* a slider drag is in progress            */
    char vol_text[8];             /* "80%"                                  */
    /* Network page (tab 4) — live link + DHCP lease. */
    wg_widget_t net_root;
    wg_button_t  net_renew_btn;   /* real dhcp_renew()/dhcp_discover()       */
    /* Users page (tab 5) — accounts over the auth layer. */
    wg_widget_t    users_root;
    wg_label_t     add_title;      /* "Add user"                          */
    wg_label_t     pw_title;       /* "Change password for '<user>'"      */
    wg_row_t       users_rows[SETTINGS_USER_ROWS];
    wg_textfield_t add_user_field;
    wg_textfield_t add_pass_field;
    wg_button_t    add_user_btn;
    wg_textfield_t newpass_field;
    wg_button_t    change_pass_btn;
    char user_names[SETTINGS_USER_ROWS][AUTH_NAME_MAX];
    char user_desc[SETTINGS_USER_ROWS][24];
    char pw_title_text[64];
} settings_state_t;

/* theme toggle: theme_toggle_mode() is not in this tree's theme.h, so use the
 * same ui_theme_set_dark(!ui_theme_is_dark()) the rest of the GUI uses. */
static void settings_theme_click(wg_widget_t *w, void *user) {
    (void)w;
    settings_state_t *st = (settings_state_t *)user;
    if (!st) return;
    ui_theme_set_dark(!ui_theme_is_dark());
    ui_strcpy(st->msg, sizeof(st->msg),
              ui_theme_is_dark() ? "Dark theme enabled" : "Light theme enabled");
}

/* gui/desktop.c exposes no wallpaper selection API (only the internal
 * gradient background), so the single built-in entry only reports itself. */
static void settings_wallpaper_click(wg_widget_t *w, void *user) {
    (void)w;
    settings_state_t *st = (settings_state_t *)user;
    if (!st) return;
    ui_strcpy(st->msg, sizeof(st->msg), "Wallpaper: Gradient Mountains (default)");
}

/* Place the appearance widgets inside `card` (window-surface coordinates).
 * Live strings are refreshed here so labels never go stale. */
static void settings_layout_appearance(settings_state_t *st, const rect_t *card, int y) {
    ui_strcpy(st->mode_text, sizeof(st->mode_text),
              ui_theme_is_dark() ? "Theme Mode: Dark" : "Theme Mode: Light");
    st->mode_label.text = st->mode_text;

    ui_strcpy(st->btn_text, sizeof(st->btn_text),
              ui_theme_is_dark() ? "Switch to Light Theme" : "Switch to Dark Theme");
    st->theme_btn.label = st->btn_text;
    st->theme_btn.active = ui_theme_is_dark();

    ui_strcpy(st->fb_text, sizeof(st->fb_text), "Video Mode: ");
    char mode[48];
    fb_mode_string(mode, sizeof(mode));
    ui_cat(st->fb_text, sizeof(st->fb_text), mode);
    st->fb_label.text = st->fb_text;

    rect_t r;
    r = rect_make(card->x + 20, y + 6, 160, 16);        st->mode_label.w.r = r;
    r = rect_make(card->x + 190, y, 190, 30);           st->theme_btn.w.r = r;
    r = rect_make(card->x + 20, y + 42, card->w - 40, 38); st->wallpaper_row.w.r = r;
    r = rect_make(card->x + 20, y + 92, card->w - 40, 16); st->fb_label.w.r = r;
    st->appear_root.r = *card;
}

/* ---- Settings: master volume (tab 1) ------------------------------------- */

/* Offset (from the card top) of the volume groove on the Sound page: the
 * codec block, the chime button, the sample-rate line and the volume title. */
#define SETTINGS_VOL_OY 200

/* Groove rect of the volume slider, in whatever space `card` is in. */
static rect_t settings_vol_groove(const rect_t *card, int oy) {
    rect_t g = { card->x + 20, card->y + oy, card->w - 40, 14 };
    return g;
}

/* Map a pointer x onto the groove to a 0..100 volume level. */
static int settings_vol_from_x(const rect_t *groove, int x) {
    int inset = 7, span = groove->w - inset * 2;
    int rel = x - (groove->x + inset);
    if (span <= 0) return 0;
    if (rel < 0) rel = 0;
    if (rel > span) rel = span;
    return (rel * 100 + span / 2) / span;
}

/* Apply a level through the real sound layer and report it on the status line. */
static void settings_set_volume(settings_state_t *st, int v) {
    if (!st) return;
    if (v < 0) v = 0;
    if (v > 100) v = 100;
    sound_set_volume(v);
    snprintf(st->msg, sizeof(st->msg), "Master volume set to %d%%", v);
}

/* ---- Settings: network page (tab 4) -------------------------------------- */

/* The DHCP parser keeps addresses in network order, so the first octet is the
 * most significant byte of the value. */
static void settings_ipv4(uint32_t ip, char *out, int cap) {
    snprintf(out, cap, "%u.%u.%u.%u",
             (unsigned)((ip >> 24) & 0xFF), (unsigned)((ip >> 16) & 0xFF),
             (unsigned)((ip >> 8) & 0xFF), (unsigned)(ip & 0xFF));
}

static void settings_dhcp_click(wg_widget_t *w, void *user) {
    (void)w;
    settings_state_t *st = (settings_state_t *)user;
    if (!st) return;
    /* dhcp_renew() is the real refresh path; with no live lease there is
     * nothing to renew, so fall back to a full discover and say so. */
    if (dhcp_renew() == 0) {
        ui_strcpy(st->msg, sizeof(st->msg), "DHCP lease renewed");
        return;
    }
    if (dhcp_discover() == 0) {
        char quad[20];
        settings_ipv4(dhcp_get_ip(), quad, sizeof(quad));
        snprintf(st->msg, sizeof(st->msg), "DHCP lease acquired: %s", quad);
        return;
    }
    ui_strcpy(st->msg, sizeof(st->msg), "DHCP: no server response");
}

/* Place the Renew DHCP button inside `card` (window-surface coordinates). */
static void settings_layout_net(settings_state_t *st, const rect_t *card, int y) {
    rect_t r = rect_make(card->x + 20, y, 176, 32);
    st->net_renew_btn.w.r = r;
    st->net_renew_btn.w.visible = true;
    st->net_root.r = *card;
}

/* Offset (from the card top) of the Renew DHCP button on the Network page:
 * the page title, the six kv rows and the gap before the button. */
static int settings_net_btn_oy(void) {
    return 20 + 28 + 6 * 19 + 18;
}

/* Offset (from the card top) where the Users widget block starts: page title,
 * signed-in line, and the "Registered accounts" section label. */
static int settings_users_oy(void) {
    return 20 + 26 + 30 + 20;
}

/* ---- Settings: users page (tab 5) ---------------------------------------- */

static void settings_add_user_click(wg_widget_t *w, void *user) {
    (void)w;
    settings_state_t *st = (settings_state_t *)user;
    if (!st) return;
    const char *name = wg_textfield_text(&st->add_user_field);
    const char *pass = wg_textfield_text(&st->add_pass_field);
    if (!name[0] || !pass[0]) {
        ui_strcpy(st->msg, sizeof(st->msg), "Enter a username and password");
        return;
    }
    if (auth_add_user(name, pass)) {
        storage_save_users();
        wg_textfield_set(&st->add_user_field, "");
        wg_textfield_set(&st->add_pass_field, "");
        snprintf(st->msg, sizeof(st->msg), "User '%s' saved", name);
    } else {
        ui_strcpy(st->msg, sizeof(st->msg), "User table is full (16 max)");
    }
}

static void settings_change_pass_click(wg_widget_t *w, void *user) {
    (void)w;
    settings_state_t *st = (settings_state_t *)user;
    if (!st) return;
    const char *user_name = auth_get_current_user();
    const char *pass = wg_textfield_text(&st->newpass_field);
    if (!user_name || !user_name[0]) {
        ui_strcpy(st->msg, sizeof(st->msg), "No user is signed in");
        return;
    }
    if (!pass[0]) {
        ui_strcpy(st->msg, sizeof(st->msg), "Enter a new password");
        return;
    }
    if (auth_change_password(user_name, pass)) {
        wg_textfield_set(&st->newpass_field, "");
        snprintf(st->msg, sizeof(st->msg), "Password changed for '%s'", user_name);
    } else {
        ui_strcpy(st->msg, sizeof(st->msg), "Password change failed");
    }
}

/* Lay out the toolkit block of the Users page inside `card` (window-surface
 * coordinates) and return the y just past it. Live strings are refreshed here
 * so the account list never goes stale. */
static int settings_layout_users(settings_state_t *st, const rect_t *card, int y) {
    const char *cur = auth_get_current_user();
    int count = auth_get_users(st->user_names, SETTINGS_USER_ROWS);

    for (int i = 0; i < SETTINGS_USER_ROWS; i++) {
        bool live = (i < count);
        st->users_rows[i].w.visible = live;
        st->users_rows[i].w.r = rect_make(card->x + 20, y, card->w - 40, 36);
        if (!live) st->users_rows[i].w.hovered = false;
        if (live) {
            st->users_rows[i].title = st->user_names[i];
            ui_strcpy(st->user_desc[i], sizeof(st->user_desc[i]),
                      (cur && strcmp(cur, st->user_names[i]) == 0)
                          ? "Signed-in account" : "Local account");
            st->users_rows[i].desc = st->user_desc[i];
        }
    }
    int rows_h = SETTINGS_USER_ROWS * 36;
    y += rows_h + 14;

    st->add_user_field.w.visible = true;
    st->add_pass_field.w.visible = true;
    st->add_user_btn.w.visible  = true;
    st->newpass_field.w.visible = true;
    st->change_pass_btn.w.visible = true;

    ui_strcpy(st->pw_title_text, sizeof(st->pw_title_text), "Change password for '");
    if (cur && cur[0]) ui_cat(st->pw_title_text, sizeof(st->pw_title_text), cur);
    else               ui_cat(st->pw_title_text, sizeof(st->pw_title_text), "nobody");
    ui_cat(st->pw_title_text, sizeof(st->pw_title_text), "'");
    st->add_title.text = "Add user";
    st->add_title.w.r = rect_make(card->x + 20, y, card->w - 40, 16);
    st->add_title.w.visible = true;
    st->pw_title.text = st->pw_title_text;
    y += 20;

    int fw = (card->w - 40 - 20) / 3;
    rect_t r = rect_make(card->x + 20, y, fw, 30);
    st->add_user_field.w.r = r;
    r = rect_make(card->x + 20 + fw + 10, y, fw, 30);
    st->add_pass_field.w.r = r;
    r = rect_make(card->x + 20 + (fw + 10) * 2, y, card->w - 40 - (fw + 10) * 2, 30);
    st->add_user_btn.w.r = r;
    y += 30 + 16;

    st->pw_title.w.r = rect_make(card->x + 20, y, card->w - 40, 16);
    st->pw_title.w.visible = true;
    y += 20;

    r = rect_make(card->x + 20, y, fw * 2 + 10, 30);
    st->newpass_field.w.r = r;
    r = rect_make(card->x + 20 + (fw + 10) * 2, y, card->w - 40 - (fw + 10) * 2, 30);
    st->change_pass_btn.w.r = r;
    y += 30;

    st->users_root.r = *card;
    return y;
}

static void settings_paint(wm_window_t *w, surface_t *s, const rect_t *c) {
    settings_state_t *st = (settings_state_t *)w->user;
    surface_fill_rect(s, c, RGB(0x13, 0x17, 0x22));

    /* Appearance widgets live on the first tab only. */
    bool appear = (st->tab == 0);
    st->mode_label.w.visible    = appear;
    st->theme_btn.w.visible     = appear;
    st->wallpaper_row.w.visible = appear;
    st->fb_label.w.visible      = appear;
    if (!appear) {
        st->theme_btn.w.hovered = false;
        st->wallpaper_row.w.hovered = false;
    }

    /* Page widgets of the newer tabs only live on their own tab. */
    bool on_net   = (st->tab == 4);
    bool on_users = (st->tab == 5);
    st->net_renew_btn.w.visible  = on_net;
    st->add_title.w.visible      = on_users;
    st->pw_title.w.visible       = on_users;
    st->add_user_field.w.visible  = on_users;
    st->add_pass_field.w.visible  = on_users;
    st->add_user_btn.w.visible    = on_users;
    st->newpass_field.w.visible   = on_users;
    st->change_pass_btn.w.visible = on_users;
    if (!on_users) {
        for (int i = 0; i < SETTINGS_USER_ROWS; i++)
            st->users_rows[i].w.hovered = false;
    }

    /* Top Tab Strip */
    rect_t tab_bar = { c->x, c->y, c->w, 38 };
    surface_fill_rect(s, &tab_bar, RGB(0x1C, 0x22, 0x30));
    surface_rect_outline(s, &tab_bar, RGB(0x2B, 0x35, 0x48), 1);

    const char *tab_names[SETTINGS_TABS] = {
        "Display & DPI", "Audio & Sound", "Mouse & Input",
        "Storage & HW", "Network", "Users"
    };
    int tab_w = c->w / 4;
    for (int t = 0; t < SETTINGS_TABS; t++) {
        rect_t tr = { c->x + t * tab_w, c->y + 4, tab_w - 4, 30 };
        bool active = (st->tab == t);
        if (active) {
            surface_rounded_fill(s, &tr, 5, RGB(0x1F, 0x6F, 0xEB));
            text_draw(s, font_bold(), tr.x + 12, tr.y + 7, tab_names[t], TH_TEXT_PRIMARY);
        } else {
            surface_rounded_fill(s, &tr, 5, RGB(0x23, 0x2B, 0x3B));
            text_draw(s, font_ui(), tr.x + 12, tr.y + 7, tab_names[t], TH_TEXT_SECONDARY);
        }
    }

    int content_y = c->y + 54;
    rect_t card = { c->x + 16, content_y, c->w - 32, c->h - 70 };
    surface_rounded_fill(s, &card, 8, RGB(0x18, 0x1E, 0x2A));
    surface_rounded_outline(s, &card, 8, RGB(0x2B, 0x35, 0x48), 1);

    int y = card.y + 20;

    if (st->tab == 0) {
        /* Display & DPI settings */
        text_draw(s, font_bold(), card.x + 20, y, "HiDPI Display Scaling", TH_ACCENT_PRIMARY);
        y += 24;
        char dpi_msg[64];
        snprintf(dpi_msg, sizeof(dpi_msg), "Current Scale: %d DPI (%d%% native scaling)",
                 theme_get_dpi(), (theme_get_dpi() * 100) / 96);
        text_draw(s, font_ui(), card.x + 20, y, dpi_msg, TH_TEXT_PRIMARY);
        y += 32;

        rect_t b96  = { card.x + 20, y, 120, 32 };
        rect_t b120 = { card.x + 150, y, 130, 32 };
        rect_t b144 = { card.x + 290, y, 130, 32 };

        int cur_dpi = theme_get_dpi();
        surface_rounded_fill(s, &b96, 6, cur_dpi == 96 ? RGB(0x1F, 0x6F, 0xEB) : RGB(0x2C, 0x36, 0x48));
        surface_rounded_fill(s, &b120, 6, cur_dpi == 120 ? RGB(0x1F, 0x6F, 0xEB) : RGB(0x2C, 0x36, 0x48));
        surface_rounded_fill(s, &b144, 6, cur_dpi == 144 ? RGB(0x1F, 0x6F, 0xEB) : RGB(0x2C, 0x36, 0x48));

        text_draw(s, font_bold(), b96.x + 16, b96.y + 8, "96 DPI (1.0x)", TH_TEXT_PRIMARY);
        text_draw(s, font_bold(), b120.x + 14, b120.y + 8, "120 DPI (1.25x)", TH_TEXT_PRIMARY);
        text_draw(s, font_bold(), b144.x + 14, b144.y + 8, "144 DPI (1.5x)", TH_TEXT_PRIMARY);

        y += 48;
        text_draw(s, font_bold(), card.x + 20, y, "Appearance", TH_ACCENT_PRIMARY);
        y += 24;

        /* Theme mode, wallpaper choice and live video mode. */
        settings_layout_appearance(st, &card, y);
        wg_paint(&st->appear_root, s);
        y += 128;

        text_draw(s, font_bold(), card.x + 20, y, "Rendering Quality & Smoothness", TH_ACCENT_PRIMARY);
        y += 20;
        text_draw(s, font_ui(), card.x + 20, y, "- 60 FPS Compositor frame pacing enabled", TH_TEXT_SECONDARY);
        y += 18;
        text_draw(s, font_ui(), card.x + 20, y, "- 4x Subpixel coverage rasterizer", TH_TEXT_SECONDARY);
        y += 18;
        text_draw(s, font_ui(), card.x + 20, y, "- Hardware Double-buffering with LFB zero-tear copy", TH_TEXT_SECONDARY);
    } else if (st->tab == 1) {
        /* Audio settings */
        text_draw(s, font_bold(), card.x + 20, y, "Audio Synthesizer & Codec", TH_ACCENT_PRIMARY);
        y += 24;
        text_draw(s, font_ui(), card.x + 20, y,
                  ac97_is_available() ? "Hardware: Intel 82801 AC'97 Audio Controller active"
                                      : "Hardware: PC Speaker (PIT Timer 2 / 8254) fallback active",
                  TH_TEXT_PRIMARY);
        y += 36;

        rect_t btn_test = { card.x + 20, y, 160, 32 };
        surface_rounded_fill(s, &btn_test, 6, RGB(0x1F, 0x6F, 0xEB));
        text_draw(s, font_bold(), btn_test.x + 18, btn_test.y + 8, "Play Audio Chime", TH_TEXT_PRIMARY);

        y += 56;
        text_draw(s, font_bold(), card.x + 20, y, "Sample Rate: 48,000 Hz | 16-Bit PCM DAC", TH_TEXT_SECONDARY);

        /* Master volume: same sound_set_volume() the tray slider drives. */
        y = card.y + SETTINGS_VOL_OY - 24;
        snprintf(st->vol_text, sizeof(st->vol_text), "%d%%", sound_get_volume());
        text_draw(s, font_bold(), card.x + 20, y, "Master Volume", TH_ACCENT_PRIMARY);
        int vol_w = text_width(font_mono(), st->vol_text);
        text_draw(s, font_mono(), card.x + card.w - 20 - vol_w, y, st->vol_text,
                  TH_TEXT_PRIMARY);

        rect_t groove = settings_vol_groove(&card, SETTINGS_VOL_OY);
        int vol = sound_get_volume();
        int fillw = ((groove.w - 4) * vol) / 100;
        surface_rounded_fill(s, &groove, 7, TH_BORDER);
        if (fillw > 0) {
            rect_t fill = { groove.x + 2, groove.y + 2, fillw, groove.h - 4 };
            surface_rounded_fill(s, &fill, 5, TH_ACCENT_PRIMARY);
        }
        surface_rounded_outline(s, &groove, 7, TH_BORDER, 1);
        text_draw(s, font_ui(), card.x + 20, groove.y + 30,
                  "Click or drag the track to set the output level (0% mutes)",
                  TH_TEXT_SECONDARY);
    } else if (st->tab == 2) {
        /* Mouse & Input settings */
        text_draw(s, font_bold(), card.x + 20, y, "Pointer & Mouse Control", TH_ACCENT_PRIMARY);
        y += 24;
        char sens_str[64];
        snprintf(sens_str, sizeof(sens_str), "Sensitivity Level: %u / 10", (unsigned)mouse_get_sensitivity());
        text_draw(s, font_ui(), card.x + 20, y, sens_str, TH_TEXT_PRIMARY);
        y += 32;

        rect_t btn_slower = { card.x + 20, y, 110, 32 };
        rect_t btn_faster = { card.x + 140, y, 110, 32 };
        surface_rounded_fill(s, &btn_slower, 6, RGB(0x2C, 0x36, 0x48));
        surface_rounded_fill(s, &btn_faster, 6, RGB(0x1F, 0x6F, 0xEB));
        text_draw(s, font_bold(), btn_slower.x + 16, btn_slower.y + 8, "- Slower", TH_TEXT_PRIMARY);
        text_draw(s, font_bold(), btn_faster.x + 16, btn_faster.y + 8, "+ Faster", TH_TEXT_PRIMARY);

        y += 54;
        text_draw(s, font_bold(), card.x + 20, y, "Hardware Reporting Rate: 200 Hz (Smooth Streaming)", TH_TEXT_SECONDARY);
    } else if (st->tab == 3) {
        /* Storage & HW */
        text_draw(s, font_bold(), card.x + 20, y, "Storage & Hardware Registry", TH_ACCENT_PRIMARY);
        y += 26;
        uint64_t total = pmm_get_total_pages() * 4096ULL / (1024 * 1024);
        uint64_t used  = (pmm_get_total_pages() - pmm_get_free_pages()) * 4096ULL / (1024 * 1024);
        char ram_str[64];
        snprintf(ram_str, sizeof(ram_str), "RAM Usage: %llu MiB used / %llu MiB total",
                 (unsigned long long)used, (unsigned long long)total);
        text_draw(s, font_ui(), card.x + 20, y, ram_str, TH_TEXT_PRIMARY);
        y += 24;

        text_draw(s, font_ui(), card.x + 20, y,
                  virtio_blk_get_capacity() ? "Disk: VirtIO-Blk PCI disk active" : "Disk: ATA-IDE PIO hard disk active",
                  TH_TEXT_PRIMARY);
        y += 24;

        char drv_str[64];
        snprintf(drv_str, sizeof(drv_str), "Loaded Kernel Drivers: %d drivers registered", driver_count());
        text_draw(s, font_ui(), card.x + 20, y, drv_str, TH_TEXT_PRIMARY);
    } else if (st->tab == 4) {
        /* Network page — link state + DHCP lease from the real drivers. */
        text_draw(s, font_bold(), card.x + 20, y, "Network & Connectivity", TH_ACCENT_PRIMARY);
        y += 28;

        net_state_t net;
        net_get_state(&net);
        char nv[80];

        ui_strcpy(nv, sizeof(nv), net.eth_connected ? "Up - " : "Down - ");
        if (net.eth_connected) {
            ui_cat(nv, sizeof(nv), net.eth_speed);
            ui_cat(nv, sizeof(nv), " Full Duplex");
        } else {
            ui_cat(nv, sizeof(nv), "cable disconnected");
        }
        y = kv_line(s, y, "Link State", nv, card.x + 20, card.w - 40);

        y = kv_line(s, y, "IPv4 Address",
                    net.eth_ip[0] ? net.eth_ip : "unassigned", card.x + 20, card.w - 40);

        uint32_t lease = dhcp_get_ip();
        if (lease) settings_ipv4(lease, nv, sizeof(nv));
        else       ui_strcpy(nv, sizeof(nv), "no lease");
        y = kv_line(s, y, "DHCP Lease", nv, card.x + 20, card.w - 40);

        const uint8_t *mac = virtio_net_mac();
        bool mac_live = false;
        if (mac) {
            for (int i = 0; i < 6; i++) {
                if (mac[i]) { mac_live = true; break; }
            }
        }
        if (mac_live) {
            snprintf(nv, sizeof(nv), "%02x:%02x:%02x:%02x:%02x:%02x",
                     mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
        } else {
            ui_strcpy(nv, sizeof(nv), "virtio-net device not found");
        }
        y = kv_line(s, y, "MAC Address", nv, card.x + 20, card.w - 40);

        if (net.wifi_enabled) {
            snprintf(nv, sizeof(nv), "%s (%d%%, %d dBm)", net.wifi_ssid,
                     net.wifi_signal_pct, net.wifi_dbm);
        } else {
            ui_strcpy(nv, sizeof(nv), "disabled");
        }
        y = kv_line(s, y, "Wi-Fi", nv, card.x + 20, card.w - 40);

        if (net.bt_enabled) {
            snprintf(nv, sizeof(nv), "%s (%d paired)", net.bt_device, net.bt_paired_count);
        } else {
            ui_strcpy(nv, sizeof(nv), "disabled");
        }
        y = kv_line(s, y, "Bluetooth", nv, card.x + 20, card.w - 40);

        y = card.y + settings_net_btn_oy() - 18;
        rect_t scard = { WM_BORDER_W + 16, WM_BORDER_W + WM_TITLEBAR_H + 54,
                         c->w - 32, c->h - 70 };
        settings_layout_net(st, &scard, scard.y + settings_net_btn_oy());
        wg_paint(&st->net_root, s);
        text_draw(s, font_ui(), card.x + 20, y + 48,
                  "Renew Lease re-runs the DHCP client against the current server.",
                  TH_TEXT_SECONDARY);
    } else if (st->tab == 5) {
        /* Users page — accounts over the auth layer. */
        text_draw(s, font_bold(), card.x + 20, y, "Users & Accounts", TH_ACCENT_PRIMARY);
        y += 26;
        const char *cur = auth_get_current_user();
        char cur_line[80];
        snprintf(cur_line, sizeof(cur_line), "Signed in as: %s",
                  (cur && cur[0]) ? cur : "(none)");
        text_draw(s, font_ui(), card.x + 20, y, cur_line, TH_TEXT_PRIMARY);
        y += 30;

        text_draw(s, font_bold(), card.x + 20, y, "Registered accounts", TH_TEXT_SECONDARY);

        rect_t scard = { WM_BORDER_W + 16, WM_BORDER_W + WM_TITLEBAR_H + 54,
                         c->w - 32, c->h - 70 };
        y = settings_layout_users(st, &scard, scard.y + settings_users_oy());
        wg_paint(&st->users_root, s);
        y += 16;
        text_draw(s, font_ui(), card.x + 20, y,
                  "New accounts are written straight into the stored user table.",
                  TH_TEXT_SECONDARY);
    }

    if (st->msg[0]) {
        text_draw(s, font_bold(), card.x + 20, card.y + card.h - 26, st->msg, TH_TERM_OK);
    }
}

static bool settings_event(wm_window_t *w, const gui_event_t *e) {
    settings_state_t *st = (settings_state_t *)w->user;
    rect_t c;
    wm_client_screen_rect(w, &c);

    int tab_w = c.w / SETTINGS_TABS;

    if (e->type == EV_MOUSE_DOWN && e->button == 0) {
        /* Tab switching */
        if (e->y >= c.y && e->y <= c.y + 38) {
            int clicked_tab = (e->x - c.x) / tab_w;
            if (clicked_tab >= 0 && clicked_tab < SETTINGS_TABS) {
                st->tab = clicked_tab;
                sound_play_click();
                wm_invalidate(w);
                return true;
            }
        }

        int content_y = c.y + 54;
        rect_t card = { c.x + 16, content_y, c.w - 32, c.h - 70 };
        int y = card.y + 20;

        if (st->tab == 0) {
            /* DPI buttons */
            rect_t b96  = { card.x + 20, y + 56, 120, 32 };
            rect_t b120 = { card.x + 150, y + 56, 130, 32 };
            rect_t b144 = { card.x + 290, y + 56, 130, 32 };

            if (rect_contains_point(&b96, e->x, e->y)) {
                theme_set_dpi(96);
                ui_strcpy(st->msg, sizeof(st->msg), "Set to 96 DPI (100% Native)");
                sound_play_click();
                desktop_invalidate();
                wm_invalidate(w);
                return true;
            }
            if (rect_contains_point(&b120, e->x, e->y)) {
                theme_set_dpi(120);
                ui_strcpy(st->msg, sizeof(st->msg), "Set to 120 DPI (125% Medium)");
                sound_play_click();
                desktop_invalidate();
                wm_invalidate(w);
                return true;
            }
            if (rect_contains_point(&b144, e->x, e->y)) {
                theme_set_dpi(144);
                ui_strcpy(st->msg, sizeof(st->msg), "Set to 144 DPI (150% HiDPI)");
                sound_play_click();
                desktop_invalidate();
                wm_invalidate(w);
                return true;
            }

            /* Appearance widgets (rects are in window-surface space). */
            rect_t scard = { WM_BORDER_W + 16, WM_BORDER_W + WM_TITLEBAR_H + 54,
                             c.w - 32, c.h - 70 };
            settings_layout_appearance(st, &scard, scard.y + 148);
            gui_event_t ev = *e;
            ev.x = e->x - c.x + WM_BORDER_W;
            ev.y = e->y - c.y + WM_BORDER_W + WM_TITLEBAR_H;
            if (wg_event(&st->appear_root, &ev)) {
                sound_play_click();
                desktop_invalidate();
                wm_invalidate_all();
                wm_invalidate(w);
                return true;
            }
        } else if (st->tab == 1) {
            /* Test sound button */
            rect_t btn_test = { card.x + 20, y + 60, 160, 32 };
            if (rect_contains_point(&btn_test, e->x, e->y)) {
                sound_play_chime();
                ui_strcpy(st->msg, sizeof(st->msg), "Played audio chime");
                wm_invalidate(w);
                return true;
            }
            /* Master volume groove: click to jump, then drag to fine-tune. */
            rect_t groove = settings_vol_groove(&card, SETTINGS_VOL_OY);
            if (rect_contains_point(&groove, e->x, e->y)) {
                st->vol_drag = true;
                settings_set_volume(st, settings_vol_from_x(&groove, e->x));
                wm_invalidate(w);
                return true;
            }
        } else if (st->tab == 2) {
            /* Mouse speed buttons */
            rect_t btn_slower = { card.x + 20, y + 56, 110, 32 };
            rect_t btn_faster = { card.x + 140, y + 56, 110, 32 };
            uint8_t sens = mouse_get_sensitivity();

            if (rect_contains_point(&btn_slower, e->x, e->y)) {
                if (sens > 1) mouse_set_sensitivity(sens - 1);
                sound_play_click();
                wm_invalidate(w);
                return true;
            }
            if (rect_contains_point(&btn_faster, e->x, e->y)) {
                if (sens < 10) mouse_set_sensitivity(sens + 1);
                sound_play_click();
                wm_invalidate(w);
                return true;
            }
        } else if (st->tab == 4) {
            /* Network widgets (rects are in window-surface space). */
            rect_t scard = { WM_BORDER_W + 16, WM_BORDER_W + WM_TITLEBAR_H + 54,
                             c.w - 32, c.h - 70 };
            settings_layout_net(st, &scard, scard.y + settings_net_btn_oy());
            gui_event_t ev = *e;
            ev.x = e->x - c.x + WM_BORDER_W;
            ev.y = e->y - c.y + WM_BORDER_W + WM_TITLEBAR_H;
            if (wg_event(&st->net_root, &ev)) {
                sound_play_click();
                wm_invalidate(w);
                return true;
            }
        } else if (st->tab == 5) {
            /* User widgets (rects are in window-surface space). */
            rect_t scard = { WM_BORDER_W + 16, WM_BORDER_W + WM_TITLEBAR_H + 54,
                             c.w - 32, c.h - 70 };
            settings_layout_users(st, &scard, scard.y + settings_users_oy());
            gui_event_t ev = *e;
            ev.x = e->x - c.x + WM_BORDER_W;
            ev.y = e->y - c.y + WM_BORDER_W + WM_TITLEBAR_H;
            if (wg_event(&st->users_root, &ev)) {
                sound_play_click();
                wm_invalidate(w);
                return true;
            }
        }
    }

    /* Volume drag keeps tracking while the button stays down. */
    if (e->type == EV_MOUSE_MOVE && st->tab == 1 && st->vol_drag) {
        rect_t card = { c.x + 16, c.y + 54, c.w - 32, c.h - 70 };
        rect_t groove = settings_vol_groove(&card, SETTINGS_VOL_OY);
        if (input_button_down(0)) {
            settings_set_volume(st, settings_vol_from_x(&groove, e->x));
        } else {
            st->vol_drag = false;
        }
        wm_invalidate(w);
        return true;
    }

    if (e->type == EV_MOUSE_UP && e->button == 0)
        st->vol_drag = false;

    /* Wheel over the volume track nudges the level by 5. */
    if (e->type == EV_MOUSE_SCROLL && st->tab == 1) {
        rect_t card = { c.x + 16, c.y + 54, c.w - 32, c.h - 70 };
        rect_t groove = settings_vol_groove(&card, SETTINGS_VOL_OY);
        if (rect_contains_point(&groove, e->x, e->y) && e->scroll != 0) {
            int step = (e->scroll > 0) ? 5 : -5;
            settings_set_volume(st, sound_get_volume() + step);
            wm_invalidate(w);
            return true;
        }
    }

    if (e->type == EV_KEY_DOWN && e->keycode == GUIKEY_ESCAPE) {
        wm_close(w);
        return true;
    }

    if ((e->type == EV_MOUSE_MOVE || e->type == EV_KEY_DOWN) &&
        (st->tab == 0 || st->tab == 4 || st->tab == 5)) {
        /* Keep toolkit hover and focus state fresh; repaint only on real
         * changes (the routing below is what the text fields need for keys). */
        rect_t scard = { WM_BORDER_W + 16, WM_BORDER_W + WM_TITLEBAR_H + 54,
                         c.w - 32, c.h - 70 };
        wg_widget_t *root = (st->tab == 0) ? &st->appear_root
                         : (st->tab == 4) ? &st->net_root
                                          : &st->users_root;
        if (st->tab == 0)      settings_layout_appearance(st, &scard, scard.y + 148);
        else if (st->tab == 4) settings_layout_net(st, &scard, scard.y + settings_net_btn_oy());
        else                   settings_layout_users(st, &scard, scard.y + settings_users_oy());

        bool hot = st->theme_btn.w.hovered || st->wallpaper_row.w.hovered ||
                   st->net_renew_btn.w.hovered || st->add_user_btn.w.hovered ||
                   st->change_pass_btn.w.hovered;
        gui_event_t ev = *e;
        ev.x = e->x - c.x + WM_BORDER_W;
        ev.y = e->y - c.y + WM_BORDER_W + WM_TITLEBAR_H;
        wg_event(root, &ev);
        bool hot_after = st->theme_btn.w.hovered || st->wallpaper_row.w.hovered ||
                         st->net_renew_btn.w.hovered || st->add_user_btn.w.hovered ||
                         st->change_pass_btn.w.hovered;
        if (hot != hot_after) wm_invalidate(w);
        return false;
    }

    return false;
}

static void settings_on_close(wm_window_t *w) {
    settings_state_t *st = (settings_state_t *)w->user;
    if (!st) return;
    kfree(st);
    w->user = NULL;
}

void app_open_settings(void) {
    wm_window_t *w = wm_create("Settings & Control Center", 160, 80, 660, 520);
    if (!w) return;
    settings_state_t *st = (settings_state_t *)kmalloc(sizeof(settings_state_t));
    if (!st) return;
    memset(st, 0, sizeof(settings_state_t));
    w->user = st;
    w->paint = settings_paint;
    w->event = settings_event;
    w->on_close = settings_on_close;

    wg_init(&st->appear_root, rect_make(0, 0, 1, 1));
    wg_label_init(&st->mode_label, rect_make(0, 0, 1, 1), st->mode_text, TH_TEXT_PRIMARY);
    wg_button_init(&st->theme_btn, rect_make(0, 0, 1, 1), st->btn_text,
                   settings_theme_click, st);
    wg_row_init(&st->wallpaper_row, rect_make(0, 0, 1, 1),
                "Gradient Mountains", "Desktop background (default)", 0,
                NULL, NULL, settings_wallpaper_click, st);
    wg_label_init(&st->fb_label, rect_make(0, 0, 1, 1), st->fb_text, TH_TEXT_SECONDARY);
    wg_add(&st->appear_root, &st->mode_label.w);
    wg_add(&st->appear_root, &st->theme_btn.w);
    wg_add(&st->appear_root, &st->wallpaper_row.w);
    wg_add(&st->appear_root, &st->fb_label.w);
    st->mode_label.w.visible    = false;
    st->theme_btn.w.visible     = false;
    st->wallpaper_row.w.visible = false;
    st->fb_label.w.visible      = false;

    /* Network page: one action over the real DHCP client. */
    wg_init(&st->net_root, rect_make(0, 0, 1, 1));
    wg_button_init(&st->net_renew_btn, rect_make(0, 0, 1, 1), "Renew DHCP Lease",
                   settings_dhcp_click, st);
    wg_add(&st->net_root, &st->net_renew_btn.w);
    st->net_renew_btn.w.visible = false;

    /* Users page: account list, create account and change password. */
    wg_init(&st->users_root, rect_make(0, 0, 1, 1));
    wg_label_init(&st->add_title, rect_make(0, 0, 1, 1), "Add user", TH_TEXT_SECONDARY);
    wg_label_init(&st->pw_title, rect_make(0, 0, 1, 1), st->pw_title_text, TH_TEXT_SECONDARY);
    for (int i = 0; i < SETTINGS_USER_ROWS; i++) {
        wg_row_init(&st->users_rows[i], rect_make(0, 0, 1, 1), "", "", i,
                    NULL, NULL, NULL, st);
        wg_add(&st->users_root, &st->users_rows[i].w);
        st->users_rows[i].w.visible = false;
    }
    wg_textfield_init(&st->add_user_field, rect_make(0, 0, 1, 1), "Username",
                      NULL, st);
    wg_textfield_init(&st->add_pass_field, rect_make(0, 0, 1, 1), "Password",
                      NULL, st);
    wg_button_init(&st->add_user_btn, rect_make(0, 0, 1, 1), "Create User",
                   settings_add_user_click, st);
    wg_textfield_init(&st->newpass_field, rect_make(0, 0, 1, 1),
                      "New password", NULL, st);
    wg_button_init(&st->change_pass_btn, rect_make(0, 0, 1, 1), "Change Password",
                   settings_change_pass_click, st);
    wg_add(&st->users_root, &st->add_title.w);
    wg_add(&st->users_root, &st->add_user_field.w);
    wg_add(&st->users_root, &st->add_pass_field.w);
    wg_add(&st->users_root, &st->add_user_btn.w);
    wg_add(&st->users_root, &st->pw_title.w);
    wg_add(&st->users_root, &st->newpass_field.w);
    wg_add(&st->users_root, &st->change_pass_btn.w);
    st->add_title.w.visible      = false;
    st->pw_title.w.visible       = false;
    st->add_user_field.w.visible = false;
    st->add_pass_field.w.visible = false;
    st->add_user_btn.w.visible   = false;
    st->newpass_field.w.visible  = false;
    st->change_pass_btn.w.visible = false;

    snprintf(st->vol_text, sizeof(st->vol_text), "%d%%", sound_get_volume());
}

/* ---- Calendar App ------------------------------------------------------- */

typedef struct cal_state {
    int year;
    int month; /* 1 - 12 */
    int cur_year;
    int cur_month;
    int cur_day;
} cal_state_t;

static int is_leap_year(int y) {
    return (y % 4 == 0 && (y % 100 != 0 || y % 400 == 0));
}

static int days_in_month(int y, int m) {
    static const int d[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    if (m == 2) return 28 + is_leap_year(y);
    if (m >= 1 && m <= 12) return d[m - 1];
    return 30;
}

static int first_day_of_month(int y, int m) {
    static const int t[] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    if (m < 3) y -= 1;
    return (y + y/4 - y/100 + y/400 + t[m-1] + 1) % 7;
}

static const char *month_names[] = {
    "January", "February", "March", "April", "May", "June",
    "July", "August", "September", "October", "November", "December"
};

static void cal_paint(wm_window_t *w, surface_t *s, const rect_t *c) {
    cal_state_t *st = (cal_state_t *)w->user;
    surface_fill_rect(s, c, RGB(0x13, 0x17, 0x22));

    /* Header with Month Year and Prev/Next buttons */
    rect_t hdr = { c->x + 10, c->y + 8, c->w - 20, 34 };
    surface_rounded_fill(s, &hdr, 7, RGB(0x1C, 0x24, 0x36));
    surface_rounded_outline(s, &hdr, 7, RGB(0x32, 0x42, 0x5E), 1);

    rect_t btn_prev = { hdr.x + 8, hdr.y + 5, 28, 24 };
    rect_t btn_next = { hdr.x + hdr.w - 36, hdr.y + 5, 28, 24 };
    surface_rounded_fill(s, &btn_prev, 4, RGB(0x28, 0x36, 0x4D));
    surface_rounded_fill(s, &btn_next, 4, RGB(0x28, 0x36, 0x4D));
    text_draw(s, font_bold(), btn_prev.x + 9, btn_prev.y + 4, "<", TH_TEXT_PRIMARY);
    text_draw(s, font_bold(), btn_next.x + 10, btn_next.y + 4, ">", TH_TEXT_PRIMARY);

    char title_buf[64];
    snprintf(title_buf, sizeof(title_buf), "%s %d", month_names[st->month - 1], st->year);
    int tw = text_width(font_bold(), title_buf);
    text_draw(s, font_bold(), hdr.x + (hdr.w - tw) / 2, hdr.y + 8, title_buf, TH_TEXT_PRIMARY);

    /* Weekday columns */
    static const char *wk_names[] = { "Su", "Mo", "Tu", "We", "Th", "Fr", "Sa" };
    int col_w = (c->w - 24) / 7;
    int row_h = 26;
    int start_y = c->y + 50;

    for (int i = 0; i < 7; i++) {
        int wx = c->x + 12 + i * col_w;
        color_t col = (i == 0 || i == 6) ? RGB(0x6A, 0x8C, 0xBE) : RGB(0x8A, 0xA2, 0xCE);
        int ww = text_width(font_bold(), wk_names[i]);
        text_draw(s, font_bold(), wx + (col_w - ww) / 2, start_y, wk_names[i], col);
    }

    /* Day numbers */
    int fday = first_day_of_month(st->year, st->month);
    int total_days = days_in_month(st->year, st->month);
    int cell_y = start_y + 22;

    for (int d = 1; d <= total_days; d++) {
        int slot = fday + d - 1;
        int row = slot / 7;
        int col = slot % 7;
        int dx = c->x + 12 + col * col_w;
        int dy = cell_y + row * row_h;

        bool is_today = (st->year == st->cur_year && st->month == st->cur_month && d == st->cur_day);

        if (is_today) {
            rect_t pill = { dx + (col_w - 24) / 2, dy - 2, 24, 22 };
            surface_rounded_fill(s, &pill, 11, TH_ACCENT_PRIMARY);
        }

        char num_str[8];
        snprintf(num_str, sizeof(num_str), "%d", d);
        int nw = text_width(is_today ? font_bold() : font_ui(), num_str);
        color_t tc = is_today ? RGB(255, 255, 255) : TH_TEXT_PRIMARY;
        text_draw(s, is_today ? font_bold() : font_ui(), dx + (col_w - nw) / 2, dy + 2, num_str, tc);
    }

    /* Footer: Current accurate RTC time */
    datetime_t dt;
    rtc_get_time(&dt);
    char foot_buf[64];
    snprintf(foot_buf, sizeof(foot_buf), "Clock Sync: %02u:%02u:%02u UTC", dt.hour, dt.minute, dt.second);
    int fw = text_width(font_mono(), foot_buf);
    rect_t foot_box = { c->x + 12, c->y + c->h - 30, c->w - 24, 22 };
    surface_rounded_fill(s, &foot_box, 5, RGB(0x18, 0x1E, 0x2C));
    text_draw(s, font_mono(), foot_box.x + (foot_box.w - fw) / 2, foot_box.y + 4, foot_buf, RGB(0x42, 0xB0, 0xEF));
}

static bool cal_event(wm_window_t *w, const gui_event_t *e) {
    cal_state_t *st = (cal_state_t *)w->user;
    rect_t c;
    wm_client_screen_rect(w, &c);

    if (e->type == EV_MOUSE_DOWN && e->button == 0) {
        rect_t hdr = { c.x + 10, c.y + 8, c.w - 20, 34 };
        rect_t btn_prev = { hdr.x + 8, hdr.y + 5, 28, 24 };
        rect_t btn_next = { hdr.x + hdr.w - 36, hdr.y + 5, 28, 24 };

        if (rect_contains_point(&btn_prev, e->x, e->y)) {
            st->month--;
            if (st->month < 1) {
                st->month = 12;
                st->year--;
            }
            sound_play_click();
            wm_invalidate(w);
            return true;
        }
        if (rect_contains_point(&btn_next, e->x, e->y)) {
            st->month++;
            if (st->month > 12) {
                st->month = 1;
                st->year++;
            }
            sound_play_click();
            wm_invalidate(w);
            return true;
        }
    }

    if (e->type == EV_KEY_DOWN && e->keycode == GUIKEY_ESCAPE) {
        wm_close(w);
        return true;
    }
    return false;
}

static void cal_on_close(wm_window_t *w) {
    cal_state_t *st = (cal_state_t *)w->user;
    if (!st) return;
    kfree(st);
    w->user = NULL;
}

void app_open_calendar(void) {
    wm_window_t *existing = wm_find("Calendar");
    if (existing) {
        wm_focus(existing);
        return;
    }

    datetime_t dt;
    rtc_get_time(&dt);

    wm_window_t *w = wm_create("Calendar", 260, 80, 340, 300);
    if (!w) return;
    cal_state_t *st = (cal_state_t *)kmalloc(sizeof(cal_state_t));
    if (!st) return;
    st->year = dt.year ? dt.year : 2026;
    st->month = dt.month ? dt.month : 10;
    st->cur_year = st->year;
    st->cur_month = st->month;
    st->cur_day = dt.day ? dt.day : 8;

    w->user = st;
    w->paint = cal_paint;
    w->event = cal_event;
    w->on_close = cal_on_close;
}

/* ---- Network Manager App ------------------------------------------------ */

static void net_paint(wm_window_t *w, surface_t *s, const rect_t *c) {
    (void)w;
    surface_fill_rect(s, c, RGB(0x13, 0x17, 0x22));

    net_state_t net;
    net_get_state(&net);

    int card_w = c->w - 24;

    /* Card 1: Ethernet */
    rect_t card_eth = { c->x + 12, c->y + 12, card_w, 76 };
    surface_rounded_fill(s, &card_eth, 8, RGB(0x1B, 0x22, 0x30));
    surface_rounded_outline(s, &card_eth, 8, RGB(0x2D, 0x3A, 0x52), 1);
    text_draw(s, font_bold(), card_eth.x + 12, card_eth.y + 10, "Ethernet (eth0)", TH_TEXT_PRIMARY);
    text_draw(s, font_ui(), card_eth.x + 12, card_eth.y + 30, net.eth_connected ? "Status: Connected (1000 Mbps Full Duplex)" : "Status: Cable Disconnected", net.eth_connected ? RGB(50, 205, 120) : TH_TEXT_SECONDARY);
    char eth_ip_str[64];
    snprintf(eth_ip_str, sizeof(eth_ip_str), "IPv4: %s  |  Gateway: 10.0.2.2", net.eth_ip);
    text_draw(s, font_mono(), card_eth.x + 12, card_eth.y + 50, eth_ip_str, TH_TEXT_SECONDARY);

    rect_t btn_eth = { card_eth.x + card_eth.w - 96, card_eth.y + 10, 84, 24 };
    surface_rounded_fill(s, &btn_eth, 5, net.eth_connected ? RGB(0x3B, 0x50, 0x72) : RGB(0x2A, 0x7B, 0x45));
    text_draw(s, font_ui(), btn_eth.x + 10, btn_eth.y + 4, net.eth_connected ? "Disconnect" : "Connect", TH_TEXT_PRIMARY);

    /* Card 2: Wi-Fi (placeholder - no driver implemented) */
    rect_t card_wifi = { c->x + 12, c->y + 96, card_w, 82 };
    surface_rounded_fill(s, &card_wifi, 8, RGB(0x1B, 0x22, 0x30));
    surface_rounded_outline(s, &card_wifi, 8, RGB(0x2D, 0x3A, 0x52), 1);
    text_draw(s, font_bold(), card_wifi.x + 12, card_wifi.y + 10, "Wi-Fi (wlan0) - No driver installed", TH_TEXT_PRIMARY);
    text_draw(s, font_ui(), card_wifi.x + 12, card_wifi.y + 30, "Wi-Fi hardware not supported", RGB(235, 175, 40));
    text_draw(s, font_mono(), card_wifi.x + 12, card_wifi.y + 50, "Install a compatible 802.11 driver to enable", TH_TEXT_SECONDARY);

    rect_t btn_wifi = { card_wifi.x + card_wifi.w - 84, card_wifi.y + 10, 72, 24 };
    surface_rounded_fill(s, &btn_wifi, 5, RGB(0x3B, 0x50, 0x72));
    text_draw(s, font_ui(), btn_wifi.x + 12, btn_wifi.y + 4, "Unavailable", TH_TEXT_SECONDARY);

    /* Card 3: Bluetooth (placeholder - no driver implemented) */
    rect_t card_bt = { c->x + 12, c->y + 186, card_w, 76 };
    surface_rounded_fill(s, &card_bt, 8, RGB(0x1B, 0x22, 0x30));
    surface_rounded_outline(s, &card_bt, 8, RGB(0x2D, 0x3A, 0x52), 1);
    text_draw(s, font_bold(), card_bt.x + 12, card_bt.y + 10, "Bluetooth (bt0) - No driver installed", TH_TEXT_PRIMARY);
    text_draw(s, font_ui(), card_bt.x + 12, card_bt.y + 30, "Bluetooth hardware not supported", RGB(235, 175, 40));
    text_draw(s, font_mono(), card_bt.x + 12, card_bt.y + 50, "Install a compatible BT driver to enable", TH_TEXT_SECONDARY);

    rect_t btn_bt = { card_bt.x + card_bt.w - 84, card_bt.y + 10, 72, 24 };
    surface_rounded_fill(s, &btn_bt, 5, RGB(0x3B, 0x50, 0x72));
    text_draw(s, font_ui(), btn_bt.x + 12, btn_bt.y + 4, "Unavailable", TH_TEXT_SECONDARY);
}

static bool net_event(wm_window_t *w, const gui_event_t *e) {
    rect_t c;
    wm_client_screen_rect(w, &c);
    int card_w = c.w - 24;

    if (e->type == EV_MOUSE_DOWN && e->button == 0) {
        rect_t btn_eth = { c.x + 12 + card_w - 96, c.y + 12 + 10, 84, 24 };
        /* Wi-Fi and Bluetooth buttons are disabled - no drivers */

        if (rect_contains_point(&btn_eth, e->x, e->y)) {
            net_toggle_eth();
            sound_play_click();
            wm_invalidate(w);
            return true;
        }
        /* Wi-Fi and Bluetooth toggles are placeholders only */
    }

    if (e->type == EV_KEY_DOWN && e->keycode == GUIKEY_ESCAPE) {
        wm_close(w);
        return true;
    }
    return false;
}

void app_open_network(void) {
    wm_window_t *existing = wm_find("Network Connections");
    if (existing) {
        wm_focus(existing);
        return;
    }
    wm_window_t *w = wm_create("Network Connections", 180, 80, 440, 290);
    if (!w) return;
    w->paint = net_paint;
    w->event = net_event;
}

/* ---- Power & Battery Manager App ---------------------------------------- */

static void power_paint(wm_window_t *w, surface_t *s, const rect_t *c) {
    (void)w;
    surface_fill_rect(s, c, RGB(0x13, 0x17, 0x22));

    power_state_t p;
    power_get_state(&p);

    int card_w = c->w - 24;
    bool has_battery = (p.battery_percent > 0 || p.voltage_mv > 0);

    /* Card 1: Battery & Charger status */
    rect_t card_bat = { c->x + 12, c->y + 12, card_w, 110 };
    surface_rounded_fill(s, &card_bat, 8, RGB(0x1B, 0x22, 0x30));
    surface_rounded_outline(s, &card_bat, 8, RGB(0x2D, 0x3A, 0x52), 1);

    text_draw(s, font_bold(), card_bat.x + 14, card_bat.y + 10, "ACPI Battery & Power Source", TH_TEXT_PRIMARY);

    if (has_battery) {
        /* Visual Battery Gauge */
        rect_t b_frame = { card_bat.x + 14, card_bat.y + 36, 56, 24 };
        surface_rounded_outline(s, &b_frame, 4, RGB(140, 160, 190), 2);
        rect_t b_nub = { b_frame.x + b_frame.w, b_frame.y + 6, 3, 12 };
        surface_rounded_fill(s, &b_nub, 2, RGB(140, 160, 190));

        int fill_w = (50 * (int)p.battery_percent) / 100;
        if (fill_w < 2) fill_w = 2;
        rect_t b_fill = { b_frame.x + 3, b_frame.y + 3, fill_w, 18 };
        color_t fill_col = p.is_charging ? RGB(45, 200, 110)
                         : (p.battery_percent > 35 ? RGB(45, 200, 110) : (p.battery_percent > 15 ? RGB(235, 175, 40) : RGB(235, 60, 60)));
        surface_rounded_fill(s, &b_fill, 2, fill_col);

        char pct_buf[32];
        snprintf(pct_buf, sizeof(pct_buf), "%u%% %s", p.battery_percent, p.is_charging ? "(Charging)" : "(Discharging)");
        text_draw(s, font_bold(), card_bat.x + 84, card_bat.y + 34, pct_buf, p.is_charging ? RGB(50, 220, 130) : TH_TEXT_PRIMARY);

        char detail_buf[96];
        snprintf(detail_buf, sizeof(detail_buf), "Voltage: %u mV", p.voltage_mv);
        text_draw(s, font_mono(), card_bat.x + 84, card_bat.y + 54, detail_buf, TH_TEXT_SECONDARY);
    } else {
        /* No battery hardware - show empty gauge with N/A */
        rect_t b_frame = { card_bat.x + 14, card_bat.y + 36, 56, 24 };
        surface_rounded_outline(s, &b_frame, 4, RGB(80, 90, 110), 2);
        rect_t b_nub = { b_frame.x + b_frame.w, b_frame.y + 6, 3, 12 };
        surface_rounded_fill(s, &b_nub, 2, RGB(80, 90, 110));

        text_draw(s, font_bold(), card_bat.x + 84, card_bat.y + 34, "AC Power Online", RGB(50, 220, 130));
        text_draw(s, font_mono(), card_bat.x + 84, card_bat.y + 54, "No ACPI battery (VM / Desktop)", TH_TEXT_SECONDARY);
    }

    text_draw(s, font_ui(), card_bat.x + 14, card_bat.y + 82, p.status_str, TH_ACCENT_PRIMARY);

    /* Card 2: Controls */
    rect_t card_ctrl = { c->x + 12, c->y + 130, card_w, 86 };
    surface_rounded_fill(s, &card_ctrl, 8, RGB(0x1B, 0x22, 0x30));
    surface_rounded_outline(s, &card_ctrl, 8, RGB(0x2D, 0x3A, 0x52), 1);

    text_draw(s, font_bold(), card_ctrl.x + 14, card_ctrl.y + 10, "Power State Actions", TH_TEXT_PRIMARY);

    /* AC charger toggle - disabled when no battery */
    rect_t btn_ac = { card_ctrl.x + 14, card_ctrl.y + 36, 150, 32 };
    if (has_battery) {
        surface_rounded_fill(s, &btn_ac, 6, p.is_charging ? RGB(0x28, 0x58, 0x3C) : RGB(0x3B, 0x50, 0x72));
        text_draw(s, font_ui(), btn_ac.x + 12, btn_ac.y + 8, p.is_charging ? "Unplug AC Charger" : "Plug In AC Charger", TH_TEXT_PRIMARY);
    } else {
        surface_rounded_fill(s, &btn_ac, 6, RGB(0x2A, 0x30, 0x42));
        text_draw(s, font_ui(), btn_ac.x + 12, btn_ac.y + 8, "AC Charger (No Battery)", RGB(100, 110, 130));
    }

    rect_t btn_sleep = { card_ctrl.x + 176, card_ctrl.y + 36, 160, 32 };
    surface_rounded_fill(s, &btn_sleep, 6, RGB(0x56, 0x38, 0x82));
    text_draw(s, font_ui(), btn_sleep.x + 14, btn_sleep.y + 8, "Enter Standby Mode", TH_TEXT_PRIMARY);
}

static bool power_event(wm_window_t *w, const gui_event_t *e) {
    rect_t c;
    wm_client_screen_rect(w, &c);

    power_state_t p;
    power_get_state(&p);
    bool has_battery = (p.battery_percent > 0 || p.voltage_mv > 0);

    if (e->type == EV_MOUSE_DOWN && e->button == 0) {
        rect_t btn_ac = { c.x + 12 + 14, c.y + 130 + 36, 150, 32 };
        rect_t btn_sleep = { c.x + 12 + 176, c.y + 130 + 36, 160, 32 };

        if (has_battery && rect_contains_point(&btn_ac, e->x, e->y)) {
            power_toggle_charging();
            sound_play_click();
            wm_invalidate(w);
            return true;
        }
        if (rect_contains_point(&btn_sleep, e->x, e->y)) {
            power_set_standby(true);
            sound_play_click();
            wm_invalidate(w);
            return true;
        }
    }

    if (e->type == EV_KEY_DOWN && e->keycode == GUIKEY_ESCAPE) {
        wm_close(w);
        return true;
    }
    return false;
}

void app_open_power(void) {
    wm_window_t *existing = wm_find("Power & Battery Manager");
    if (existing) {
        wm_focus(existing);
        return;
    }
    wm_window_t *w = wm_create("Power & Battery Manager", 200, 90, 400, 240);
    if (!w) return;
    w->paint = power_paint;
    w->event = power_event;
}

/* ---- Screenshot ----------------------------------------------------------- */

/* There is no image encoder in the kernel, so a capture is stored as a plain
 * P6 PPM (header followed by raw RGB triples) under /screens. The back buffer
 * holds 32-bit XRGB pixels, which live in memory as B,G,R,X bytes on this
 * little-endian target, so red and blue swap on the way into the file. */
#define SHOT_DIR "/screens"

typedef struct {
    char path[96];       /* VFS path of the most recent capture   */
    char status[96];     /* result of the last operation          */
    int  count;          /* captures written by this window       */
    int  hover;          /* 1 while the pointer is over Capture   */
} shot_state_t;

static void shot_say(shot_state_t *st, const char *msg) {
    ui_strcpy(st->status, sizeof(st->status), msg);
}

/* First unused <n>.ppm slot in `dir` (finddir keeps this cheap). */
static uint32_t shot_free_index(vfs_node_t *dir) {
    for (uint32_t i = 1; i <= 999; i++) {
        char name[32];
        snprintf(name, sizeof(name), "%u.ppm", i);
        if (!vfs_finddir(dir, name)) return i;
    }
    return 0;
}

static void shot_capture(shot_state_t *st) {
    shot_say(st, "");

    fb_info_t *info = fb_get_info();
    uint32_t *bb = fb_get_backbuffer();
    if (!info || !bb || info->bpp < 24 || !info->width || !info->height) {
        shot_say(st, "No framebuffer available");
        sound_play_click();
        return;
    }

    int stride = fb_get_stride();
    if (stride <= 0) stride = (int)info->width;
    uint32_t w = info->width, h = info->height;

    vfs_node_t *root = vfs_resolve_path("/");
    vfs_node_t *dir = vfs_resolve_path(SHOT_DIR);
    if (!dir && root) dir = ramfs_create_dir(root, "screens");
    if (!dir) {
        shot_say(st, "Cannot open /screens");
        sound_play_click();
        return;
    }

    uint32_t idx = shot_free_index(dir);
    if (idx == 0) {
        shot_say(st, "No free slot in /screens");
        sound_play_click();
        return;
    }

    char name[32];
    snprintf(name, sizeof(name), "%u.ppm", idx);
    vfs_node_t *file = ramfs_create_file(dir, name);
    if (!file) {
        snprintf(st->status, sizeof(st->status), "Cannot create %s", name);
        sound_play_click();
        return;
    }

    char header[48];
    int hlen = snprintf(header, sizeof(header), "P6\n%u %u\n255\n", w, h);
    if (ramfs_write(file, 0, (uint32_t)hlen, header) != hlen) {
        shot_say(st, "Write failed");
        sound_play_click();
        return;
    }

    /* One row at a time: a full-frame buffer would be three bytes per pixel
     * of heap on top of the same amount inside the file. */
    uint32_t row_bytes = w * 3;
    uint8_t *row = kmalloc(row_bytes);
    if (!row) {
        shot_say(st, "Out of memory");
        sound_play_click();
        return;
    }

    for (uint32_t y = 0; y < h; y++) {
        const uint32_t *src = bb + (size_t)y * (size_t)stride;
        for (uint32_t x = 0; x < w; x++) {
            uint32_t px = src[x];
            row[x * 3 + 0] = (uint8_t)(px >> 16);
            row[x * 3 + 1] = (uint8_t)(px >> 8);
            row[x * 3 + 2] = (uint8_t)(px);
        }
        if (ramfs_write(file, (uint32_t)hlen + y * row_bytes, row_bytes, row) != (int)row_bytes) {
            kfree(row);
            shot_say(st, "Write failed");
            sound_play_click();
            return;
        }
    }
    kfree(row);

    st->count++;
    path_join(st->path, sizeof(st->path), SHOT_DIR, name);
    snprintf(st->status, sizeof(st->status), "Saved %ux%u RGB", w, h);
    /* The notification toast already chimes. */
    desktop_show_notification("Screenshot", st->path, TH_ACCENT_PRIMARY);
}

static rect_t shot_button_rect(const rect_t *c) {
    rect_t r = { c->x + 24, c->y + 44, 160, 34 };
    return r;
}

static void shot_paint(wm_window_t *w, surface_t *s, const rect_t *c) {
    shot_state_t *st = (shot_state_t *)w->user;
    surface_fill_rect(s, c, TH_BG_LOW);

    rect_t card = { c->x + 12, c->y + 10, c->w - 24, c->h - 20 };
    panel(s, &card, "Screen capture");

    rect_t btn = shot_button_rect(c);
    ui_surface_button(s, &btn, "Capture screen", font_bold(), st->hover == 1, false,
                      TH_TEXT_PRIMARY);

    fb_info_t *info = fb_get_info();
    char res[48];
    if (info) {
        snprintf(res, sizeof(res), "%ux%u, %u bpp", info->width, info->height, info->bpp);
    } else {
        ui_strcpy(res, sizeof(res), "no framebuffer");
    }
    text_draw(s, font_mono(), card.x + 12, card.y + 88, res, TH_TEXT_SECONDARY);

    char last[128];
    if (st->path[0]) {
        snprintf(last, sizeof(last), "Last: %s", st->path);
    } else {
        ui_strcpy(last, sizeof(last), "Last: (nothing captured yet)");
    }
    text_draw(s, font_ui(), card.x + 12, card.y + 112, last, TH_TEXT_PRIMARY);

    char count_line[64];
    snprintf(count_line, sizeof(count_line), "%d capture(s) from this window", st->count);
    text_draw(s, font_ui(), card.x + 12, card.y + 134, count_line, TH_TEXT_SECONDARY);

    if (st->status[0]) {
        text_draw(s, font_ui(), card.x + 12, card.y + card.h - 32, st->status,
                  TH_ACCENT_PRIMARY);
    }
}

static bool shot_event(wm_window_t *w, const gui_event_t *e) {
    shot_state_t *st = (shot_state_t *)w->user;
    rect_t c;
    wm_client_screen_rect(w, &c);
    rect_t btn = shot_button_rect(&c);

    if (e->type == EV_MOUSE_MOVE) {
        int hover = rect_contains_point(&btn, e->x, e->y) ? 1 : 0;
        if (hover != st->hover) {
            st->hover = hover;
            wm_invalidate(w);
        }
        return false;
    }

    if (e->type == EV_MOUSE_DOWN && e->button == 0 &&
        rect_contains_point(&btn, e->x, e->y)) {
        shot_capture(st);
        wm_invalidate(w);
        return true;
    }

    if (e->type == EV_KEY_DOWN && e->keycode == GUIKEY_ESCAPE) {
        wm_close(w);
        return true;
    }
    return false;
}

static void shot_on_close(wm_window_t *w) {
    shot_state_t *st = (shot_state_t *)w->user;
    if (!st) return;
    kfree(st);
    w->user = NULL;
}

void app_open_screenshot(void) {
    wm_window_t *existing = wm_find("Screenshot");
    if (existing) {
        wm_focus(existing);
        return;
    }
    wm_window_t *w = wm_create("Screenshot", 220, 120, 420, 300);
    if (!w) return;
    shot_state_t *st = kmalloc(sizeof(shot_state_t));
    if (!st) return;
    memset(st, 0, sizeof(shot_state_t));
    ui_strcpy(st->status, sizeof(st->status), "Ready");
    w->user = st;
    w->paint = shot_paint;
    w->event = shot_event;
    w->on_close = shot_on_close;
}

/* ---- Notes ---------------------------------------------------------------- */

/* Each note is its own file in /home/notes/. The ramfs carries finddir but no
 * readdir, so the list is rebuilt by probing the sequential names this app
 * hands out instead of by iterating the directory. The VFS also has no unlink:
 * deleting a note zeroes its content, and a note with no visible bytes counts
 * as a free slot again. */
#define NOTES_DIR       "/home/notes"
#define NOTES_MAX         32
#define NOTES_NAME_MAX    24
#define NOTES_TEXT_MAX  2048
#define NOTES_LIST_W     176

typedef struct {
    wg_widget_t root;
    wg_button_t btn_new;
    wg_button_t btn_save;
    wg_button_t btn_delete;
    wg_row_t    rows[NOTES_MAX];

    char names[NOTES_MAX][NOTES_NAME_MAX];
    char preview[NOTES_MAX][48];
    int  count;
    int  sel;                       /* selected row, -1 = new unsaved note */
    char text[NOTES_TEXT_MAX];
    int  len;
    int  cursor;
    bool dirty;
    char status[96];
} notes_state_t;

static vfs_node_t *notes_dir(void) {
    vfs_node_t *dir = vfs_resolve_path(NOTES_DIR);
    if (dir) return dir;

    vfs_node_t *root = vfs_resolve_path("/");
    if (!root) return NULL;
    vfs_node_t *home = vfs_resolve_path("/home");
    if (!home) home = ramfs_create_dir(root, "home");
    if (!home) return NULL;
    return ramfs_create_dir(home, "notes");
}

/* True when the slot holds no visible content, i.e. it can be reused. */
static bool notes_is_empty(vfs_node_t *f) {
    if (!f || (f->flags & VFS_DIRECTORY)) return true;
    if (f->length == 0) return true;
    uint8_t first;
    return ramfs_read(f, 0, 1, &first) <= 0 || first == '\0';
}

static void notes_reload(notes_state_t *st) {
    vfs_node_t *dir = notes_dir();
    st->count = 0;
    if (!dir) {
        ui_strcpy(st->status, sizeof(st->status), "Cannot open /home/notes");
        return;
    }

    for (int i = 1; i <= NOTES_MAX && st->count < NOTES_MAX; i++) {
        char name[NOTES_NAME_MAX];
        snprintf(name, sizeof(name), "note%d.txt", i);
        vfs_node_t *f = vfs_finddir(dir, name);
        if (!f || notes_is_empty(f)) continue;

        int slot = st->count++;
        ui_strcpy(st->names[slot], NOTES_NAME_MAX, name);

        /* One line of preview from the head of the note. */
        char buf[48];
        int got = ramfs_read(f, 0, sizeof(buf) - 1, buf);
        if (got > 0) {
            buf[got] = '\0';
            for (int k = 0; buf[k]; k++) {
                if (buf[k] == '\n' || buf[k] == '\r') {
                    buf[k] = '\0';
                    break;
                }
            }
        } else {
            ui_strcpy(buf, sizeof(buf), "(empty)");
        }
        ui_strcpy(st->preview[slot], sizeof(st->preview[0]), buf);
    }

    if (st->sel >= st->count) st->sel = st->count - 1;

    /* Row titles point into the state, so they survive the copy-free update. */
    for (int i = 0; i < NOTES_MAX; i++) {
        st->rows[i].title = (i < st->count) ? st->names[i] : "";
        st->rows[i].desc = (i < st->count) ? st->preview[i] : "";
    }
}

static void notes_load(notes_state_t *st, int index) {
    st->sel = index;
    st->len = 0;
    st->cursor = 0;
    st->text[0] = '\0';
    st->dirty = false;
    if (index < 0) {
        ui_strcpy(st->status, sizeof(st->status), "New note - Save to keep it");
        return;
    }

    vfs_node_t *dir = notes_dir();
    vfs_node_t *f = dir ? vfs_finddir(dir, st->names[index]) : NULL;
    if (f && f->length > 0) {
        char buf[NOTES_TEXT_MAX];
        int got = ramfs_read(f, 0, sizeof(buf) - 1, buf);
        int n = 0;
        while (n < got && buf[n] != '\0') n++;
        if (n > 0) memcpy(st->text, buf, (size_t)n);
        st->len = n;
        st->cursor = n;
    }
    ui_strcpy(st->status, sizeof(st->status), "Ready");
}

static void notes_save(notes_state_t *st) {
    vfs_node_t *dir = notes_dir();
    if (!dir) {
        ui_strcpy(st->status, sizeof(st->status), "Cannot open /home/notes");
        sound_play_click();
        return;
    }

    char name[NOTES_NAME_MAX];
    if (st->sel >= 0) {
        ui_strcpy(name, sizeof(name), st->names[st->sel]);
    } else {
        int slot = 0;
        for (int i = 1; i <= NOTES_MAX; i++) {
            char probe[NOTES_NAME_MAX];
            snprintf(probe, sizeof(probe), "note%d.txt", i);
            if (notes_is_empty(vfs_finddir(dir, probe))) {
                slot = i;
                break;
            }
        }
        if (slot == 0) {
            ui_strcpy(st->status, sizeof(st->status), "Notes folder is full");
            sound_play_click();
            return;
        }
        snprintf(name, sizeof(name), "note%d.txt", slot);
    }

    vfs_node_t *f = vfs_finddir(dir, name);
    if (!f) f = ramfs_create_file(dir, name);
    if (!f) {
        snprintf(st->status, sizeof(st->status), "Cannot create %s", name);
        sound_play_click();
        return;
    }

    if (ramfs_write(f, 0, (uint32_t)st->len, st->text) != st->len) {
        ui_strcpy(st->status, sizeof(st->status), "Write failed");
        sound_play_click();
        return;
    }
    /* ramfs_write never shrinks a file, so the old tail is padded away. */
    static const uint8_t zeros[32] = { 0 };
    for (uint32_t off = (uint32_t)st->len; off < f->length; off += sizeof(zeros)) {
        uint32_t chunk = f->length - off;
        if (chunk > sizeof(zeros)) chunk = sizeof(zeros);
        ramfs_write(f, off, chunk, zeros);
    }

    notes_reload(st);
    for (int i = 0; i < st->count; i++) {
        if (strcmp(st->names[i], name) == 0) {
            st->sel = i;
            break;
        }
    }
    st->dirty = false;
    snprintf(st->status, sizeof(st->status), "Saved %s", name);
    sound_play_chime();
}

static void notes_delete(notes_state_t *st) {
    if (st->sel < 0) {
        ui_strcpy(st->status, sizeof(st->status), "No note selected");
        sound_play_click();
        return;
    }
    vfs_node_t *dir = notes_dir();
    vfs_node_t *f = dir ? vfs_finddir(dir, st->names[st->sel]) : NULL;
    if (!f) {
        ui_strcpy(st->status, sizeof(st->status), "Cannot open note");
        sound_play_click();
        return;
    }

    /* No unlink in the VFS: blanking the content retires the note and frees
     * its slot for the next Save. */
    static const uint8_t zeros[32] = { 0 };
    for (uint32_t off = 0; off < f->length; off += sizeof(zeros)) {
        uint32_t chunk = f->length - off;
        if (chunk > sizeof(zeros)) chunk = sizeof(zeros);
        ramfs_write(f, off, chunk, zeros);
    }

    ui_strcpy(st->status, sizeof(st->status), "Note deleted");
    st->sel = -1;
    st->len = 0;
    st->cursor = 0;
    st->text[0] = '\0';
    st->dirty = false;
    notes_reload(st);
    sound_play_chime();
}

static void notes_row_click(wg_widget_t *w, void *user) {
    wg_row_t *row = (wg_row_t *)w;
    notes_state_t *st = (notes_state_t *)user;
    notes_load(st, row->tag);
}

static void notes_new_click(wg_widget_t *w, void *user) {
    (void)w;
    notes_load((notes_state_t *)user, -1);
    sound_play_click();
}

static void notes_save_click(wg_widget_t *w, void *user) {
    (void)w;
    notes_save((notes_state_t *)user);
}

static void notes_delete_click(wg_widget_t *w, void *user) {
    (void)w;
    notes_delete((notes_state_t *)user);
}

static rect_t notes_area_rect(const rect_t *c) {
    rect_t r;
    r.x = c->x + 12 + NOTES_LIST_W + 10;
    r.y = c->y + 44;
    r.w = c->w - (12 + NOTES_LIST_W + 10 + 12);
    r.h = c->h - 44 - 30;
    return r;
}

static void notes_layout(notes_state_t *st, const rect_t *c) {
    int ox = c->x, oy = c->y;
    st->root.r = rect_make(ox, oy, c->w, c->h);

    st->btn_new.w.r    = rect_make(ox + 12, oy + 8, 64, 26);
    st->btn_save.w.r   = rect_make(ox + 84, oy + 8, 64, 26);
    st->btn_delete.w.r = rect_make(ox + 156, oy + 8, 64, 26);

    int lx = ox + 12 + 8;
    int ly = oy + 44 + 24;
    for (int i = 0; i < NOTES_MAX; i++) {
        st->rows[i].w.visible = (i < st->count);
        st->rows[i].w.r = rect_make(lx, ly + i * 36, NOTES_LIST_W - 16, 34);
    }
}

static void notes_paint(wm_window_t *w, surface_t *s, const rect_t *c) {
    notes_state_t *st = (notes_state_t *)w->user;
    surface_fill_rect(s, c, TH_BG_LOW);
    notes_layout(st, c);

    /* Note list */
    rect_t list = { c->x + 12, c->y + 44, NOTES_LIST_W, c->h - 44 - 30 };
    surface_rounded_fill(s, &list, RADIUS_CARD, TH_SURFACE);
    surface_rounded_outline(s, &list, RADIUS_CARD, TH_BORDER, 1);
    text_draw(s, font_bold(), list.x + 10, list.y + 6, "NOTES", TH_TEXT_MUTED);
    if (st->count == 0) {
        text_draw(s, font_ui(), list.x + 10, list.y + 34, "(no notes yet)", TH_TEXT_MUTED);
    }

    /* Editing area */
    rect_t area = notes_area_rect(c);
    surface_rounded_fill(s, &area, RADIUS_CARD, TH_SURFACE_ALT);
    surface_rounded_outline(s, &area, RADIUS_CARD, TH_BORDER, 1);

    int line_h = 18;
    int cx = area.x + 8;
    int cy = area.y + 8;
    int caret_x = cx, caret_y = cy;
    for (int i = 0; i <= st->len; i++) {
        if (i == st->cursor) {
            caret_x = cx;
            caret_y = cy;
        }
        if (i == st->len) break;

        char ch = st->text[i];
        if (ch == '\n') {
            cx = area.x + 8;
            cy += line_h;
            if (cy > area.y + area.h - line_h) break;
            continue;
        }
        if (cx <= area.x + area.w - 12) {
            char one[2] = { ch, 0 };
            text_draw(s, font_mono(), cx, cy, one, TH_TEXT_PRIMARY);
            cx += 8;
        }
    }

    if ((timer_get_ticks() / 300) % 2 == 0) {
        rect_t caret = { caret_x, caret_y + 1, 2, 14 };
        surface_fill_rect(s, &caret, TH_ACCENT_PRIMARY);
    }

    /* Buttons and rows on top of the panels */
    wg_paint(&st->root, s);

    if (st->sel >= 0 && st->sel < st->count) {
        rect_t sel = st->rows[st->sel].w.r;
        surface_rounded_outline(s, &sel, RADIUS_CARD, TH_ACCENT_PRIMARY, 1);
    }

    /* Footer */
    rect_t bar = { c->x, c->y + c->h - 28, c->w, 28 };
    surface_fill_rect(s, &bar, TH_SURFACE);
    rect_t bar_line = { c->x, c->y + c->h - 28, c->w, 1 };
    surface_fill_rect(s, &bar_line, TH_BORDER);

    char meta[64];
    snprintf(meta, sizeof(meta), "%d note(s), %d chars%s", st->count, st->len,
             st->dirty ? " *" : "");
    text_draw(s, font_mono(), bar.x + 12, bar.y + 8, meta, TH_TEXT_SECONDARY);
    text_draw(s, font_ui(), bar.x + c->w - 236, bar.y + 8, st->status, TH_ACCENT_PRIMARY);
}

static bool notes_event(wm_window_t *w, const gui_event_t *e) {
    notes_state_t *st = (notes_state_t *)w->user;
    if (!st) return false;
    rect_t c;
    wm_client_screen_rect(w, &c);

    /* Widget rects live in window-surface space, the client origin of which is
     * the border plus the title bar. */
    gui_event_t sev = *e;
    sev.x = e->x - c.x + WM_BORDER_W;
    sev.y = e->y - c.y + WM_BORDER_W + WM_TITLEBAR_H;
    if (wg_event(&st->root, &sev)) {
        wm_invalidate(w);
        return true;
    }

    if (e->type == EV_KEY_DOWN) {
        if (e->keycode == GUIKEY_ESCAPE) {
            wm_close(w);
            return true;
        }
        if (e->modifiers & KMOD_CTRL) {
            if (e->keycode == KEY_S) {
                notes_save(st);
                wm_invalidate(w);
                return true;
            }
            return false;
        }
        if (e->keycode == GUIKEY_BACKSPACE) {
            if (st->cursor > 0) {
                for (int i = st->cursor - 1; i < st->len; i++)
                    st->text[i] = st->text[i + 1];
                st->cursor--;
                st->len--;
                st->dirty = true;
                sound_play_click();
                wm_invalidate(w);
            }
            return true;
        }
        if (e->keycode == GUIKEY_ENTER) {
            if (st->len < NOTES_TEXT_MAX - 2) {
                for (int i = st->len; i >= st->cursor; i--)
                    st->text[i + 1] = st->text[i];
                st->text[st->cursor++] = '\n';
                st->len++;
                st->dirty = true;
                sound_play_click();
                wm_invalidate(w);
            }
            return true;
        }
        if (e->keycode == GUIKEY_LEFT) {
            if (st->cursor > 0) {
                st->cursor--;
                wm_invalidate(w);
            }
            return true;
        }
        if (e->keycode == GUIKEY_RIGHT) {
            if (st->cursor < st->len) {
                st->cursor++;
                wm_invalidate(w);
            }
            return true;
        }
        if (e->ascii >= 32 && e->ascii <= 126) {
            if (st->len < NOTES_TEXT_MAX - 2) {
                for (int i = st->len; i >= st->cursor; i--)
                    st->text[i + 1] = st->text[i];
                st->text[st->cursor++] = (char)e->ascii;
                st->len++;
                st->dirty = true;
                sound_play_click();
                wm_invalidate(w);
            }
            return true;
        }
    }

    return false;
}

static void notes_on_close(wm_window_t *w) {
    notes_state_t *st = (notes_state_t *)w->user;
    if (!st) return;
    kfree(st);
    w->user = NULL;
}

void app_open_notes(void) {
    wm_window_t *existing = wm_find("Notes");
    if (existing) {
        wm_focus(existing);
        return;
    }
    wm_window_t *w = wm_create("Notes", 200, 110, 620, 420);
    if (!w) return;
    notes_state_t *st = kmalloc(sizeof(notes_state_t));
    if (!st) return;
    memset(st, 0, sizeof(notes_state_t));
    st->sel = -1;
    ui_strcpy(st->status, sizeof(st->status), "Ready");

    wg_init(&st->root, rect_make(0, 0, 1, 1));
    wg_button_init(&st->btn_new, rect_make(0, 0, 64, 26), "New", notes_new_click, st);
    wg_button_init(&st->btn_save, rect_make(0, 0, 64, 26), "Save", notes_save_click, st);
    wg_button_init(&st->btn_delete, rect_make(0, 0, 64, 26), "Delete", notes_delete_click, st);
    wg_add(&st->root, &st->btn_new.w);
    wg_add(&st->root, &st->btn_save.w);
    wg_add(&st->root, &st->btn_delete.w);

    for (int i = 0; i < NOTES_MAX; i++) {
        wg_row_init(&st->rows[i], rect_make(0, 0, 1, 1), "", "", i, NULL, NULL,
                    notes_row_click, st);
        wg_add(&st->root, &st->rows[i].w);
    }

    notes_reload(st);
    notes_layout(st, &w->client);

    w->user = st;
    w->paint = notes_paint;
    w->event = notes_event;
    w->on_close = notes_on_close;
}

/* ---- Disk Usage ----------------------------------------------------------- */

/* One bar per top-level directory. The ramfs nodes carry finddir but no
 * readdir, so a folder the VFS cannot iterate is left out of the bars and
 * counted in the status line instead of being reported as zero bytes. NovaFS
 * keeps "." and ".." as real directory entries, so the walk skips them
 * (following them would never terminate). */
#define DU_MAX_ROWS  12
#define DU_MAX_DEPTH  8

static const char *const du_roots[] = {
    "/nova",     /* NovaFS extent volume      */
    "/dev",      /* device files              */
    "/home",     /* notes                     */
    "/screens",  /* captures                  */
    "/bin",      /* user programs             */
    "/sbin",     /* system daemons            */
    "/etc",      /* configuration             */
    "/tmp",      /* scratch                   */
    "/var",      /* logs and spool            */
    "/usr",      /* shared data               */
};

typedef struct {
    uint64_t bytes;
    uint32_t files;
    uint32_t dirs;
} du_totals_t;

typedef struct {
    char     name[16];
    uint64_t bytes;
    uint32_t files;
    uint32_t dirs;
} du_row_t;

typedef struct {
    du_row_t rows[DU_MAX_ROWS];
    int      count;
    uint64_t total;
    uint32_t files;
    uint32_t dirs;
    int      hover;      /* 1 while the pointer is over Rescan */
    char     status[96];
} du_state_t;

static void du_walk(const char *path, du_totals_t *t, int depth) {
    if (depth > DU_MAX_DEPTH) return;
    vfs_node_t *node = vfs_resolve_path(path);
    if (!node || !node->readdir) return;

    for (uint32_t i = 0; ; i++) {
        vfs_node_t *child = node->readdir(node, i);
        if (!child) break;
        if (strcmp(child->name, ".") == 0 || strcmp(child->name, "..") == 0) continue;

        char child_path[192];
        path_join(child_path, sizeof(child_path), path, child->name);
        if (child->flags & VFS_DIRECTORY) {
            t->dirs++;
            du_walk(child_path, t, depth + 1);
        } else {
            t->files++;
            t->bytes += child->length;
        }
    }
}

static void du_format(uint64_t bytes, char *out, int cap) {
    if (bytes >= 1024ULL * 1024ULL) {
        snprintf(out, cap, "%llu.%llu MB", (unsigned long long)(bytes / (1024ULL * 1024ULL)),
                 (unsigned long long)((bytes % (1024ULL * 1024ULL)) / 104858ULL));
    } else if (bytes >= 1024ULL) {
        snprintf(out, cap, "%llu KB", (unsigned long long)(bytes / 1024ULL));
    } else {
        snprintf(out, cap, "%llu B", (unsigned long long)bytes);
    }
}

static void du_scan(du_state_t *st) {
    memset(st->rows, 0, sizeof(st->rows));
    st->count = 0;
    st->total = 0;
    st->files = 0;
    st->dirs = 0;
    int skipped = 0;

    for (size_t i = 0; i < ARRAY_SIZE(du_roots); i++) {
        vfs_node_t *node = vfs_resolve_path(du_roots[i]);
        if (!node || !(node->flags & VFS_DIRECTORY)) continue;
        if (!node->readdir) {
            skipped++;
            continue;
        }
        if (st->count >= DU_MAX_ROWS) break;

        du_totals_t t;
        memset(&t, 0, sizeof(t));
        du_walk(du_roots[i], &t, 0);

        du_row_t *row = &st->rows[st->count++];
        const char *base = strrchr(du_roots[i], '/');
        base = base ? base + 1 : du_roots[i];
        ui_strcpy(row->name, sizeof(row->name), base);
        row->bytes = t.bytes;
        row->files = t.files;
        row->dirs = t.dirs;

        st->total += t.bytes;
        st->files += t.files;
        st->dirs += t.dirs;
    }

    /* Largest consumer first, so the bars read as a ranking. */
    for (int i = 1; i < st->count; i++) {
        du_row_t key = st->rows[i];
        int j = i - 1;
        while (j >= 0 && st->rows[j].bytes < key.bytes) {
            st->rows[j + 1] = st->rows[j];
            j--;
        }
        st->rows[j + 1] = key;
    }

    if (skipped > 0) {
        snprintf(st->status, sizeof(st->status), "%d folder(s) not indexed by the VFS", skipped);
    } else {
        snprintf(st->status, sizeof(st->status), "Scanned %d location(s)", st->count);
    }
}

static rect_t du_button_rect(const rect_t *c) {
    rect_t r = { c->x + c->w - 12 - 76, c->y + 10 + 28, 76, 26 };
    return r;
}

static void du_paint(wm_window_t *w, surface_t *s, const rect_t *c) {
    du_state_t *st = (du_state_t *)w->user;
    surface_fill_rect(s, c, TH_BG_LOW);

    rect_t card = { c->x + 12, c->y + 8, c->w - 24, c->h - 16 };
    panel(s, &card, "Disk usage");

    rect_t btn = du_button_rect(c);
    ui_surface_button(s, &btn, "Rescan", font_ui(), st->hover == 1, false, TH_TEXT_PRIMARY);

    char total[64], items[64];
    du_format(st->total, total, sizeof(total));
    snprintf(items, sizeof(items), "%u files, %u folders", st->files, st->dirs);
    text_draw(s, font_bold(), card.x + 12, card.y + 30, total, TH_TEXT_PRIMARY);
    text_draw(s, font_ui(), card.x + 12, card.y + 52, items, TH_TEXT_SECONDARY);

    int bar_x = card.x + 12;
    int bar_w = card.w - 24;
    int y = card.y + 84;
    int row_h = 42;

    /* Keep the bars inside the card whatever the window size. */
    int shown = st->count;
    if (shown > (card.y + card.h - 12 - y) / row_h) {
        shown = (card.y + card.h - 12 - y) / row_h;
    }

    for (int i = 0; i < shown; i++) {
        du_row_t *row = &st->rows[i];
        char label[32], size[32];
        snprintf(label, sizeof(label), "/%s", row->name);
        du_format(row->bytes, size, sizeof(size));

        text_draw(s, font_ui(), card.x + 12, y, label, TH_TEXT_PRIMARY);
        int sw = text_width(font_mono(), size);
        text_draw(s, font_mono(), card.x + card.w - 12 - sw, y, size, TH_TEXT_SECONDARY);

        rect_t track = { bar_x, y + 18, bar_w, 14 };
        surface_rounded_fill(s, &track, 4, TH_SURFACE_ALT);
        surface_rounded_outline(s, &track, 4, TH_BORDER, 1);
        if (row->bytes > 0 && st->total > 0) {
            rect_t fill = { track.x + 1, track.y + 1, 1, track.h - 2 };
            fill.w = (int)((row->bytes * (uint64_t)(track.w - 2)) / st->total);
            if (fill.w < 3) fill.w = 3;
            surface_rounded_fill(s, &fill, 4, TH_ACCENT_PRIMARY);
        }
        y += row_h;
    }

    if (shown < st->count) {
        char more[48];
        snprintf(more, sizeof(more), "... and %d more location(s)", st->count - shown);
        text_draw(s, font_ui(), card.x + 12, y + 4, more, TH_TEXT_MUTED);
        y += 20;
    }

    text_draw(s, font_ui(), card.x + 12, y + 4, st->status, TH_TEXT_SECONDARY);
}

static bool du_event(wm_window_t *w, const gui_event_t *e) {
    du_state_t *st = (du_state_t *)w->user;
    rect_t c;
    wm_client_screen_rect(w, &c);
    rect_t btn = du_button_rect(&c);

    if (e->type == EV_MOUSE_MOVE) {
        int hover = rect_contains_point(&btn, e->x, e->y) ? 1 : 0;
        if (hover != st->hover) {
            st->hover = hover;
            wm_invalidate(w);
        }
        return false;
    }

    if (e->type == EV_MOUSE_DOWN && e->button == 0 &&
        rect_contains_point(&btn, e->x, e->y)) {
        du_scan(st);
        wm_invalidate(w);
        return true;
    }

    if (e->type == EV_KEY_DOWN && e->keycode == GUIKEY_ESCAPE) {
        wm_close(w);
        return true;
    }
    return false;
}

static void du_on_close(wm_window_t *w) {
    du_state_t *st = (du_state_t *)w->user;
    if (!st) return;
    kfree(st);
    w->user = NULL;
}

void app_open_diskusage(void) {
    wm_window_t *existing = wm_find("Disk Usage");
    if (existing) {
        wm_focus(existing);
        return;
    }
    wm_window_t *w = wm_create("Disk Usage", 210, 100, 440, 480);
    if (!w) return;
    du_state_t *st = kmalloc(sizeof(du_state_t));
    if (!st) return;
    memset(st, 0, sizeof(du_state_t));
    du_scan(st);
    w->user = st;
    w->paint = du_paint;
    w->event = du_event;
    w->on_close = du_on_close;
}

/* ---- Package Manager ----------------------------------------------------- */

/* The package database in kernel/pkg.c is a fixed repository table that the
 * app can enumerate: pkg_count()/pkg_get() hand back every entry with its
 * status, so the installed set is simply the PKG_STATUS_INSTALLED rows.
 * Installs reuse the paths the Files app already drives: pkg_install_deb_file
 * for a .deb on the VFS and pkg_install for a bare repository name.
 *
 * The window is a singleton (wm_find guard) and its state is static: the
 * title-bar X and Alt+F4 call wm_destroy() directly, which runs no on_close
 * hook, so a per-open allocation could not be released on those paths. The
 * About app keeps static state for the same reason. */
#include "../kernel/pkg.h"

#define PKG_UI_MAX  PKG_MAX_COUNT   /* repository table size */
#define PKG_ROW_H   40

typedef struct {
    wg_widget_t    root;
    wg_textfield_t field;
    wg_button_t    btn_install;
    wg_row_t       rows[PKG_UI_MAX];
    wg_button_t    btn_remove[PKG_UI_MAX];

    const char *names[PKG_UI_MAX];      /* point into the pkg table */
    const char *versions[PKG_UI_MAX];
    const char *descs[PKG_UI_MAX];
    int   count;
    int   shown;        /* rows that fit in the current window */
    int   sel;
    char  status[128];
} pkg_state_t;

static pkg_state_t pkg_st;

static void pkg_refresh(pkg_state_t *st) {
    st->count = 0;
    int total = pkg_count();
    for (int i = 0; i < total && st->count < PKG_UI_MAX; i++) {
        deb_package_t *p = pkg_get(i);
        if (!p || p->status != PKG_STATUS_INSTALLED) continue;
        int slot = st->count++;
        st->names[slot]    = p->name;
        st->versions[slot] = p->version;
        st->descs[slot]    = p->description;
        st->rows[slot].title = st->names[slot];
        st->rows[slot].desc  = st->versions[slot];
    }
    for (int i = st->count; i < PKG_UI_MAX; i++) {
        st->rows[i].title = "";
        st->rows[i].desc = "";
    }
    if (st->sel >= st->count) st->sel = st->count - 1;
}

/* "/var/cache/apt/archives/htop_3.2.2-1_amd64.deb" -> "htop": basename with
 * the version and ".deb" suffix stripped, matching how pkg_install_deb_file
 * derives the package name from the same file name. */
static void pkg_deb_name(const char *path, char *out, int cap) {
    const char *base = strrchr(path, '/');
    base = base ? base + 1 : path;
    int n = 0;
    while (base[n] && n < cap - 1 && base[n] != '_') {
        out[n] = base[n];
        n++;
    }
    out[n] = '\0';
    char *dot = strstr(out, ".deb");
    if (dot) *dot = '\0';
}

static void pkg_path_changed(wg_widget_t *w, void *user) {
    (void)w;
    (void)user;
}

static void pkg_row_click(wg_widget_t *w, void *user) {
    wg_row_t *row = (wg_row_t *)w;
    pkg_state_t *st = (pkg_state_t *)user;
    st->sel = row->tag;
    if (st->sel >= 0 && st->sel < st->count) {
        snprintf(st->status, sizeof(st->status), "%s %s - %s",
                 st->names[st->sel], st->versions[st->sel],
                 st->descs[st->sel] ? st->descs[st->sel] : "");
    }
}

static void pkg_install_click(wg_widget_t *w, void *user) {
    (void)w;
    pkg_state_t *st = (pkg_state_t *)user;
    const char *p = wg_textfield_text(&st->field);
    if (!p || !p[0]) {
        ui_strcpy(st->status, sizeof(st->status),
                  "Enter a .deb path or a package name");
        sound_play_click();
        return;
    }

    char name[WG_TEXT_MAX];
    if (p[0] == '/') {
        pkg_deb_name(p, name, sizeof(name));
        if (!name[0]) {
            ui_strcpy(st->status, sizeof(st->status), "Not a .deb path");
            sound_play_click();
            return;
        }
        deb_package_t *pkg = pkg_find(name);
        if (pkg && pkg->status == PKG_STATUS_INSTALLED) {
            snprintf(st->status, sizeof(st->status),
                     "%s %s is already installed", pkg->name, pkg->version);
            sound_play_click();
            return;
        }
        if (pkg_install_deb_file(p) == 0) {
            deb_package_t *now = pkg_find(name);
            snprintf(st->status, sizeof(st->status), "Installed %s %s",
                     now ? now->name : name, now ? now->version : "");
        } else {
            snprintf(st->status, sizeof(st->status), "Install failed: %s", p);
        }
    } else {
        ui_strcpy(name, sizeof(name), p);
        deb_package_t *pkg = pkg_find(name);
        if (!pkg) {
            snprintf(st->status, sizeof(st->status), "No package named %s", name);
            sound_play_click();
            return;
        }
        if (pkg->status == PKG_STATUS_INSTALLED) {
            snprintf(st->status, sizeof(st->status),
                     "%s %s is already installed", pkg->name, pkg->version);
            sound_play_click();
            return;
        }
        if (pkg_install(pkg->name) == 0) {
            snprintf(st->status, sizeof(st->status), "Installed %s %s",
                     pkg->name, pkg->version);
        } else {
            snprintf(st->status, sizeof(st->status),
                     "Install failed: %s", pkg->name);
        }
    }

    pkg_refresh(st);
    sound_play_chime();
}

/* One Remove button per row: the clicked widget identifies its row, since
 * wg_button_t carries no tag of its own. */
static void pkg_remove_click(wg_widget_t *w, void *user) {
    pkg_state_t *st = (pkg_state_t *)user;
    int idx = -1;
    for (int i = 0; i < PKG_UI_MAX; i++) {
        if (&st->btn_remove[i].w == w) {
            idx = i;
            break;
        }
    }
    if (idx < 0 || idx >= st->count) return;

    char name[PKG_NAME_MAX];
    ui_strcpy(name, sizeof(name), st->names[idx]);
    if (pkg_remove(name) == 0) {
        snprintf(st->status, sizeof(st->status), "Removed %s", name);
    } else {
        snprintf(st->status, sizeof(st->status), "Cannot remove %s", name);
    }
    pkg_refresh(st);
    sound_play_click();
}

static rect_t pkg_card_rect(const rect_t *c) {
    rect_t r = { c->x + 12, c->y + 46, c->w - 24, c->h - 46 - 30 };
    return r;
}

static void pkg_layout(pkg_state_t *st, const rect_t *c) {
    int ox = c->x, oy = c->y;
    st->root.r = rect_make(ox, oy, c->w, c->h);
    st->field.w.r = rect_make(ox + 60, oy + 8, c->w - 60 - 90, 26);
    st->btn_install.w.r = rect_make(ox + c->w - 12 - 76, oy + 8, 76, 26);

    rect_t card = pkg_card_rect(c);
    int row_w = card.w - 20 - 70;
    if (row_w < 40) row_w = 40;
    int fit = (card.h - 30 - 8) / PKG_ROW_H;
    if (fit < 0) fit = 0;
    if (fit > PKG_UI_MAX) fit = PKG_UI_MAX;
    st->shown = (st->count < fit) ? st->count : fit;

    int ly = card.y + 30;
    for (int i = 0; i < PKG_UI_MAX; i++) {
        bool vis = (i < st->shown);
        st->rows[i].w.visible = vis;
        st->btn_remove[i].w.visible = vis;
        st->rows[i].w.r = rect_make(card.x + 10, ly, row_w, 38);
        st->btn_remove[i].w.r = rect_make(card.x + card.w - 10 - 62, ly + 7, 62, 24);
        ly += PKG_ROW_H;
    }
}

static void pkg_paint(wm_window_t *w, surface_t *s, const rect_t *c) {
    pkg_state_t *st = (pkg_state_t *)w->user;
    surface_fill_rect(s, c, TH_BG_LOW);
    pkg_layout(st, c);

    text_draw(s, font_ui(), c->x + 12, c->y + 14, "Install", TH_TEXT_SECONDARY);

    rect_t card = pkg_card_rect(c);
    surface_rounded_fill(s, &card, RADIUS_CARD, TH_SURFACE);
    surface_rounded_outline(s, &card, RADIUS_CARD, TH_BORDER, 1);
    text_draw(s, font_bold(), card.x + 12, card.y + 10, "INSTALLED PACKAGES", TH_TEXT_MUTED);

    char count[32];
    snprintf(count, sizeof(count), "%d package(s)", st->count);
    text_draw(s, font_ui(), card.x + card.w - 12 - text_width(font_ui(), count),
              card.y + 10, count, TH_TEXT_SECONDARY);

    if (st->count == 0) {
        text_draw(s, font_ui(), card.x + 12, card.y + 40,
                  "(no packages installed)", TH_TEXT_MUTED);
        text_draw(s, font_ui(), card.x + 12, card.y + 60,
                  "Type a .deb path or a package name above,", TH_TEXT_MUTED);
        text_draw(s, font_ui(), card.x + 12, card.y + 78,
                  "then press Install.", TH_TEXT_MUTED);
    }

    wg_paint(&st->root, s);

    if (st->sel >= 0 && st->sel < st->shown) {
        rect_t sel = st->rows[st->sel].w.r;
        surface_rounded_outline(s, &sel, RADIUS_CARD, TH_ACCENT_PRIMARY, 1);
    }

    int bottom = card.y + 30 + st->shown * PKG_ROW_H;
    if (st->count > st->shown) {
        char more[56];
        snprintf(more, sizeof(more), "... and %d more (enlarge the window)",
                 st->count - st->shown);
        text_draw(s, font_ui(), card.x + 12, bottom + 4, more, TH_TEXT_MUTED);
    }

    rect_t bar = { c->x, c->y + c->h - 28, c->w, 28 };
    surface_fill_rect(s, &bar, TH_SURFACE);
    rect_t rule = { c->x, c->y + c->h - 28, c->w, 1 };
    surface_fill_rect(s, &rule, TH_BORDER);
    text_draw(s, font_ui(), bar.x + 12, bar.y + 8, st->status, TH_ACCENT_PRIMARY);
}

static bool pkg_event(wm_window_t *w, const gui_event_t *e) {
    pkg_state_t *st = (pkg_state_t *)w->user;
    if (!st) return false;
    rect_t c;
    wm_client_screen_rect(w, &c);

    /* Widget rects live in window-surface space. */
    gui_event_t sev = *e;
    sev.x = e->x - c.x + WM_BORDER_W;
    sev.y = e->y - c.y + WM_BORDER_W + WM_TITLEBAR_H;
    if (wg_event(&st->root, &sev)) {
        wm_invalidate(w);
        return true;
    }

    /* Enter in the path field installs, the same way the Install button does. */
    if (e->type == EV_KEY_DOWN && st->field.w.focused &&
        (e->ascii == '\r' || e->keycode == GUIKEY_ENTER)) {
        pkg_install_click(NULL, st);
        wm_invalidate(w);
        return true;
    }

    if (e->type == EV_MOUSE_DOWN) {
        /* A click on bare background drops the path field's keyboard focus. */
        st->field.w.focused = false;
        wm_invalidate(w);
        return true;
    }

    if (e->type == EV_KEY_DOWN && e->keycode == GUIKEY_ESCAPE) {
        if (st->field.w.focused) {
            st->field.w.focused = false;
            wm_invalidate(w);
            return true;
        }
        wm_close(w);
        return true;
    }
    return false;
}

void app_open_packagemanager(void) {
    wm_window_t *existing = wm_find("Packages");
    if (existing) {
        wm_focus(existing);
        return;
    }
    wm_window_t *w = wm_create("Packages", 240, 120, 520, 440);
    if (!w) return;

    pkg_state_t *st = &pkg_st;
    memset(st, 0, sizeof(*st));
    st->sel = -1;
    ui_strcpy(st->status, sizeof(st->status),
              "Ready - select a package, or install from a path");

    wg_init(&st->root, rect_make(0, 0, 1, 1));
    wg_textfield_init(&st->field, rect_make(0, 0, 1, 1),
                      "/var/cache/apt/archives/htop_3.2.2-1_amd64.deb",
                      pkg_path_changed, st);
    wg_button_init(&st->btn_install, rect_make(0, 0, 76, 26), "Install",
                   pkg_install_click, st);
    wg_add(&st->root, &st->field.w);
    wg_add(&st->root, &st->btn_install.w);

    for (int i = 0; i < PKG_UI_MAX; i++) {
        wg_row_init(&st->rows[i], rect_make(0, 0, 1, 1), "", "", i, NULL, NULL,
                    pkg_row_click, st);
        wg_add(&st->root, &st->rows[i].w);
        wg_button_init(&st->btn_remove[i], rect_make(0, 0, 62, 24), "Remove",
                       pkg_remove_click, st);
        wg_add(&st->root, &st->btn_remove[i].w);
    }

    pkg_refresh(st);
    w->user = st;
    w->paint = pkg_paint;
    w->event = pkg_event;
}

/* ---- Image Viewer --------------------------------------------------------- */

/* Decoding is done by libnsbmp (BMP) and libnsgif (GIF), vendored under
 * netsurf-all-3.11/ and compiled in by the Makefile's IMGLIB_SRCS rule. The
 * decoder TU (imgcompat/src/imgviewer_decode.c) owns the lib headers, so this
 * file only sees a flat, integer-only entry point. */
#define IV_TEST_PATH  "/home/pics/test.bmp" /* pre-filled sample path         */

/* Decode the image at `path` into a freshly kmalloc'd 0xAARRGGBB buffer
 * (top-down rows; free it with kfree). `info` receives a short "BMP 800x600"
 * style summary. Returns 0 on success, or 1 unreadable, 2 unsupported format,
 * 3 decode failed, 4 out of memory. - DISABLED (NetSurf not built) */
int iv_decode_file(const char *path, uint32_t **pixels_out, int *w_out,
                   int *h_out, char *info, int info_cap) {
    (void)path; (void)pixels_out; (void)w_out; (void)h_out; (void)info; (void)info_cap;
    return 2; /* unsupported format */
}

typedef struct {
    uint32_t *pixels;
    int       w, h;
} iv_image_t;

typedef struct {
    wg_widget_t    root;
    wg_textfield_t path;
    wg_button_t    btn_open;
    wg_button_t    btn_mode;
    iv_image_t     img;
    bool           bilinear;   /* false = nearest neighbour when upscaling */
    char           mode_label[16];
    char           status[96];
    wm_window_t   *win;
} iv_state_t;

static void iv_image_free(iv_image_t *img) {
    if (img->pixels) kfree(img->pixels);
    img->pixels = NULL;
    img->w = img->h = 0;
}

/* Replace the decoded image with the file at the current path. The previous
 * bitmap is released first, so a failed load never leaks it. */
static bool iv_load(iv_state_t *st) {
    iv_image_free(&st->img);

    uint32_t *pixels = NULL;
    int w = 0, h = 0;
    char info[48];
    switch (iv_decode_file(wg_textfield_text(&st->path), &pixels, &w, &h,
                           info, (int)sizeof(info))) {
        case 0:
            st->img.pixels = pixels;
            st->img.w = w;
            st->img.h = h;
            snprintf(st->status, sizeof(st->status), "Decoded %s", info);
            return true;
        case 2:
            ui_strcpy(st->status, sizeof(st->status),
                      "Unsupported format (BMP/GIF only)");
            return false;
        case 4:
            ui_strcpy(st->status, sizeof(st->status), "Out of memory");
            return false;
        case 1:
            ui_strcpy(st->status, sizeof(st->status),
                      "Cannot read file (missing, empty or over 4 MiB)");
            return false;
        default:
            snprintf(st->status, sizeof(st->status), "Decode failed (%s)", info);
            return false;
    }
}

/* --- scaling --------------------------------------------------------------- */

/* Average every source pixel of the block a destination pixel covers (area
 * filter). Blocks are capped so a heavy downscale cannot stall the compositor. */
#define IV_BLOCK_MAX 64

static uint32_t iv_sample_area(const iv_image_t *img, int x, int y,
                               int dw, int dh) {
    int iw = img->w, ih = img->h;
    int x0 = (int)((uint64_t)x * (uint64_t)iw / (uint64_t)dw);
    int x1 = (int)((uint64_t)(x + 1) * (uint64_t)iw / (uint64_t)dw);
    int y0 = (int)((uint64_t)y * (uint64_t)ih / (uint64_t)dh);
    int y1 = (int)((uint64_t)(y + 1) * (uint64_t)ih / (uint64_t)dh);
    if (x1 <= x0) x1 = x0 + 1;
    if (y1 <= y0) y1 = y0 + 1;
    if (x1 > iw) x1 = iw;
    if (y1 > ih) y1 = ih;
    if (x1 - x0 > IV_BLOCK_MAX) x1 = x0 + IV_BLOCK_MAX;
    if (y1 - y0 > IV_BLOCK_MAX) y1 = y0 + IV_BLOCK_MAX;

    uint64_t r = 0, g = 0, b = 0, a = 0;
    uint32_t n = 0;
    for (int sy = y0; sy < y1; sy++) {
        const uint32_t *row = img->pixels + (size_t)sy * iw;
        for (int sx = x0; sx < x1; sx++) {
            uint32_t p = row[sx];
            a += (p >> 24) & 0xff;
            r += (p >> 16) & 0xff;
            g += (p >> 8) & 0xff;
            b += p & 0xff;
            n++;
        }
    }
    if (!n) return 0;
    return ((a / n) << 24) | (((r / n) & 0xff) << 16) |
           (((g / n) & 0xff) << 8) | ((b / n) & 0xff);
}

/* Bilinear sample of the 2x2 neighbourhood, 24.8 fixed-point source position. */
static uint32_t iv_sample_bilinear(const iv_image_t *img, int x, int y,
                                   int dw, int dh) {
    int iw = img->w, ih = img->h;
    int fx = (int)(((int64_t)x * iw << 8) / dw);
    int fy = (int)(((int64_t)y * ih << 8) / dh);
    int sx = fx >> 8, sy = fy >> 8;
    if (sx > iw - 2) sx = iw - 2;
    if (sy > ih - 2) sy = ih - 2;
    if (sx < 0) sx = 0;
    if (sy < 0) sy = 0;
    int wx = fx & 0xff, wy = fy & 0xff;

    const uint32_t *row0 = img->pixels + (size_t)sy * iw;
    const uint32_t *row1 = row0 + iw;
    uint32_t p00 = row0[sx], p01 = row0[sx + 1];
    uint32_t p10 = row1[sx], p11 = row1[sx + 1];

    uint32_t out = 0;
    for (int shift = 0; shift < 32; shift += 8) {
        uint32_t top = ((p00 >> shift) & 0xff) * (256 - wx) +
                       ((p01 >> shift) & 0xff) * wx;
        uint32_t bot = ((p10 >> shift) & 0xff) * (256 - wx) +
                       ((p11 >> shift) & 0xff) * wx;
        uint32_t v = (top * (256 - wy) + bot * wy) >> 16;
        out |= (v & 0xff) << shift;
    }
    return out;
}

/* Blit `img` into the destination rect (surface coordinates, already fitted).
 * Source pixels with alpha < 128 are skipped so transparent areas let the
 * panel behind the image show through. */
static void iv_blit(surface_t *s, const iv_image_t *img, const rect_t *d,
                    bool bilinear) {
    if (!img->pixels || img->w <= 0 || img->h <= 0) return;
    if (d->w <= 0 || d->h <= 0) return;
    bool shrink = (d->w < img->w) || (d->h < img->h);

    for (int y = 0; y < d->h; y++) {
        int py = d->y + y;
        if (py < 0 || py >= s->h) continue;
        uint32_t *dst = (uint32_t *)((uint8_t *)s->pixels + (size_t)py * s->pitch);
        for (int x = 0; x < d->w; x++) {
            int px = d->x + x;
            if (px < 0 || px >= s->w) continue;
            uint32_t c;
            if (shrink) {
                c = iv_sample_area(img, x, y, d->w, d->h);
            } else if (bilinear) {
                c = iv_sample_bilinear(img, x, y, d->w, d->h);
            } else {
                int sx = x * img->w / d->w;
                int sy = y * img->h / d->h;
                c = img->pixels[(size_t)sy * img->w + sx];
            }
            if ((c >> 24) < 128) continue;
            dst[px] = c & 0x00ffffffu;
        }
    }
}

/* Scale-to-fit rect, centered in `avail`, integer math only (20.12 fixed
 * point) so the viewer never pulls in floating point. */
static rect_t iv_fit(const iv_image_t *img, const rect_t *avail) {
    rect_t d = *avail;
    d.w = d.h = 0;
    if (!img->pixels || img->w <= 0 || img->h <= 0) return d;
    if (avail->w <= 0 || avail->h <= 0) return d;

    int32_t sw = (int32_t)(((int64_t)avail->w << 12) / img->w);
    int32_t sh = (int32_t)(((int64_t)avail->h << 12) / img->h);
    int32_t k = sw < sh ? sw : sh;
    d.w = (int)(((int64_t)img->w * k) >> 12);
    d.h = (int)(((int64_t)img->h * k) >> 12);
    if (d.w < 1) d.w = 1;
    if (d.h < 1) d.h = 1;
    if (d.w > avail->w) d.w = avail->w;
    if (d.h > avail->h) d.h = avail->h;
    d.x = avail->x + (avail->w - d.w) / 2;
    d.y = avail->y + (avail->h - d.h) / 2;
    return d;
}

/* --- layout / painting ----------------------------------------------------- */

static rect_t iv_image_rect(const rect_t *c) {
    return rect_make(c->x + 12, c->y + 78, c->w - 24, c->h - 78 - 30);
}

static void iv_layout(iv_state_t *st, const rect_t *c) {
    int ox = c->x, oy = c->y;
    st->root.r = rect_make(ox, oy, c->w, c->h);

    int fw = c->w - 12 - 48 - 12 - 64 - 12;
    if (fw < 40) fw = 40;
    st->path.w.r      = rect_make(ox + 48, oy + 10, fw, 26);
    st->btn_open.w.r  = rect_make(ox + 48 + fw + 12, oy + 10, 64, 26);
    st->btn_mode.w.r  = rect_make(ox + 48, oy + 44, 96, 24);
}

static void iv_paint(wm_window_t *w, surface_t *s, const rect_t *c) {
    iv_state_t *st = (iv_state_t *)w->user;
    if (!st) return;
    surface_fill_rect(s, c, TH_BG_LOW);
    iv_layout(st, c);

    text_draw(s, font_ui(), c->x + 12, c->y + 16, "Path", TH_TEXT_SECONDARY);
    text_draw(s, font_ui(), c->x + 12, c->y + 50, "Scale", TH_TEXT_SECONDARY);

    char info[48];
    if (st->img.pixels) {
        snprintf(info, sizeof(info), "%dx%d px", st->img.w, st->img.h);
    } else {
        ui_strcpy(info, sizeof(info), "no image");
    }
    text_draw(s, font_ui(), c->x + 156, c->y + 50, info, TH_TEXT_MUTED);

    rect_t card = iv_image_rect(c);
    if (card.w > 0 && card.h > 0) {
        panel(s, &card, "Image");
        if (st->img.pixels) {
            rect_t avail = rect_make(card.x + 8, card.y + 24,
                                     card.w - 16, card.h - 32);
            rect_t d = iv_fit(&st->img, &avail);
            iv_blit(s, &st->img, &d, st->bilinear);
        } else {
            text_draw(s, font_ui(), card.x + 12, card.y + 28,
                      "No image loaded", TH_TEXT_MUTED);
        }
    }

    wg_paint(&st->root, s);

    rect_t bar = { c->x, c->y + c->h - 28, c->w, 28 };
    surface_fill_rect(s, &bar, TH_SURFACE);
    surface_fill_rect(s, &(rect_t){ c->x, c->y + c->h - 28, c->w, 1 }, TH_BORDER);
    text_draw(s, font_ui(), c->x + 12, c->y + c->h - 21, st->status,
              TH_ACCENT_PRIMARY);
}

/* --- events ---------------------------------------------------------------- */

static void iv_btn_open_click(wg_widget_t *w, void *user) {
    (void)w;
    iv_state_t *st = (iv_state_t *)user;
    iv_load(st);
    if (st->win) wm_invalidate(st->win);
    sound_play_click();
}

static void iv_btn_mode_click(wg_widget_t *w, void *user) {
    (void)w;
    iv_state_t *st = (iv_state_t *)user;
    st->bilinear = !st->bilinear;
    ui_strcpy(st->mode_label, sizeof(st->mode_label),
              st->bilinear ? "Bilinear" : "Nearest");
    if (st->win) wm_invalidate(st->win);
    sound_play_click();
}

static void iv_path_changed(wg_widget_t *w, void *user) {
    (void)w;
    (void)user;
}

static bool iv_event(wm_window_t *w, const gui_event_t *e) {
    iv_state_t *st = (iv_state_t *)w->user;
    if (!st) return false;
    rect_t sc;
    wm_client_screen_rect(w, &sc);

    /* Widget rects live in window-surface space. */
    gui_event_t sev = *e;
    sev.x = e->x - sc.x + WM_BORDER_W;
    sev.y = e->y - sc.y + WM_BORDER_W + WM_TITLEBAR_H;

    if (e->type == EV_KEY_DOWN) {
        if (e->keycode == GUIKEY_ESCAPE) {
            wm_close(w);
            return true;
        }
        if (e->keycode == GUIKEY_ENTER) {
            iv_load(st);
            wm_invalidate(w);
            return true;
        }
        if (wg_event(&st->root, &sev)) {
            wm_invalidate(w);
            return true;
        }
        return false;
    }

    if (wg_event(&st->root, &sev)) {
        wm_invalidate(w);
        return true;
    }

    if (e->type == EV_MOUSE_DOWN && e->button == 0) {
        /* A click outside the path field drops its keyboard focus. */
        st->path.w.focused = false;
        wm_invalidate(w);
        return true;
    }
    return false;
}

static void iv_on_close(wm_window_t *w) {
    iv_state_t *st = (iv_state_t *)w->user;
    if (!st) return;
    w->user = NULL;
    iv_image_free(&st->img);
    kfree(st);
}

void app_open_imageviewer(void) {
    wm_window_t *existing = wm_find("Images");
    if (existing) {
        wm_focus(existing);
        return;
    }
    wm_window_t *w = wm_create("Images", 220, 100, 560, 430);
    if (!w) return;
    iv_state_t *st = (iv_state_t *)kmalloc(sizeof(iv_state_t));
    if (!st) return;
    memset(st, 0, sizeof(iv_state_t));
    st->bilinear = true;
    ui_strcpy(st->mode_label, sizeof(st->mode_label), "Bilinear");
    ui_strcpy(st->status, sizeof(st->status),
              "Enter a .bmp or .gif path, then press Open");
    st->win = w;

    wg_init(&st->root, rect_make(0, 0, 1, 1));
    wg_textfield_init(&st->path, rect_make(0, 0, 1, 1), "/path/image.bmp",
                      iv_path_changed, st);
    wg_textfield_set(&st->path, IV_TEST_PATH);
    wg_button_init(&st->btn_open, rect_make(0, 0, 64, 26), "Open",
                   iv_btn_open_click, st);
    wg_button_init(&st->btn_mode, rect_make(0, 0, 96, 24), st->mode_label,
                   iv_btn_mode_click, st);
    wg_add(&st->root, &st->path.w);
    wg_add(&st->root, &st->btn_open.w);
    wg_add(&st->root, &st->btn_mode.w);

    w->user = st;
    w->paint = iv_paint;
    w->event = iv_event;
    w->on_close = iv_on_close;
}

