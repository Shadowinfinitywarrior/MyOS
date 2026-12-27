#include "toolkit_ext.h"
#include "../lib/string.h"

static tk_notif_t g_notifs[TK_MAX_NOTIFS];
typedef struct { uint8_t used; char ext[16]; char app[32]; } tk_assoc_t;
static tk_assoc_t g_assocs[TK_MAX_ASSOCS];
static tk_a11y_node_t g_a11y_nodes[TK_MAX_A11Y];
static tk_a11y_config_t g_a11y_cfg;
static char g_locale[8] = "en";

void tk_layout_vbox(const tk_rect_t *container, tk_rect_t *children, int count,
                    uint32_t spacing, uint32_t pad) {
    if (!container || !children || count <= 0) return;
    uint32_t avail_h = container->h > 2 * pad ? (container->h - 2 * pad) : 0;
    uint32_t total_sp = (count > 1) ? spacing * (uint32_t)(count - 1) : 0;
    uint32_t item_h = avail_h > total_sp ? (avail_h - total_sp) / (uint32_t)count : 0;
    uint32_t item_w = container->w > 2 * pad ? (container->w - 2 * pad) : 0;
    int32_t cur_y = container->y + (int32_t)pad;
    for (int i = 0; i < count; i++) {
        children[i].x = container->x + (int32_t)pad;
        children[i].y = cur_y;
        children[i].w = item_w;
        children[i].h = item_h;
        cur_y += (int32_t)(item_h + spacing);
    }
}

void tk_layout_hbox(const tk_rect_t *container, tk_rect_t *children, int count,
                    uint32_t spacing, uint32_t pad) {
    if (!container || !children || count <= 0) return;
    uint32_t avail_w = container->w > 2 * pad ? (container->w - 2 * pad) : 0;
    uint32_t total_sp = (count > 1) ? spacing * (uint32_t)(count - 1) : 0;
    uint32_t item_w = avail_w > total_sp ? (avail_w - total_sp) / (uint32_t)count : 0;
    uint32_t item_h = container->h > 2 * pad ? (container->h - 2 * pad) : 0;
    int32_t cur_x = container->x + (int32_t)pad;
    for (int i = 0; i < count; i++) {
        children[i].x = cur_x;
        children[i].y = container->y + (int32_t)pad;
        children[i].w = item_w;
        children[i].h = item_h;
        cur_x += (int32_t)(item_w + spacing);
    }
}

void tk_editor_init(tk_text_editor_state_t *ed, const char *initial) {
    if (!ed) return;
    memset(ed, 0, sizeof(*ed));
    if (initial) strncpy(ed->text, initial, sizeof(ed->text) - 1);
}

int tk_editor_replace_sel(tk_text_editor_state_t *ed, uint16_t start, uint16_t end, const char *ins) {
    if (!ed || !ins) return -1;
    size_t len = strlen(ed->text);
    if (start > end || end > len) return -1;
    if (ed->undo_top < TK_MAX_UNDO) {
        tk_text_undo_t *u = &ed->undo_stack[ed->undo_top++];
        strcpy(u->buf, ed->text);
        u->sel_start = ed->sel_start;
        u->sel_end = ed->sel_end;
    }
    char tmp[128];
    memset(tmp, 0, sizeof(tmp));
    memcpy(tmp, ed->text, start);
    size_t ins_len = strlen(ins);
    if (start + ins_len + (len - end) >= sizeof(tmp)) return -1;
    memcpy(tmp + start, ins, ins_len);
    memcpy(tmp + start + ins_len, ed->text + end, len - end + 1);
    strcpy(ed->text, tmp);
    ed->sel_start = ed->sel_end = (uint16_t)(start + ins_len);
    return 0;
}

int tk_editor_undo(tk_text_editor_state_t *ed) {
    if (!ed || ed->undo_top <= 0) return -1;
    tk_text_undo_t *u = &ed->undo_stack[--ed->undo_top];
    strcpy(ed->text, u->buf);
    ed->sel_start = u->sel_start;
    ed->sel_end = u->sel_end;
    return 0;
}

void tk_file_dialog_init(tk_file_dialog_t *dlg, int is_save, const char *dir, const char *filter) {
    if (!dlg) return;
    memset(dlg, 0, sizeof(*dlg));
    dlg->is_save = is_save ? 1U : 0U;
    if (dir) strncpy(dlg->dir, dir, sizeof(dlg->dir) - 1);
    if (filter) strncpy(dlg->filter, filter, sizeof(dlg->filter) - 1);
}

void tk_file_dialog_accept(tk_file_dialog_t *dlg, const char *path) {
    if (!dlg || !path) return;
    strncpy(dlg->selected, path, sizeof(dlg->selected) - 1);
    dlg->accepted = 1;
}

void tk_notif_init(void) { memset(g_notifs, 0, sizeof(g_notifs)); }

int tk_notif_push(uint8_t urgency, const char *title, const char *body) {
    if (!title) return -1;
    for (int i = 0; i < TK_MAX_NOTIFS; i++) {
        if (!g_notifs[i].active) {
            g_notifs[i].active = 1;
            g_notifs[i].urgency = urgency;
            strncpy(g_notifs[i].title, title, 31);
            if (body) strncpy(g_notifs[i].body, body, 63);
            return i;
        }
    }
    return -1;
}

int tk_notif_dismiss(int id) {
    if (id < 0 || id >= TK_MAX_NOTIFS || !g_notifs[id].active) return -1;
    g_notifs[id].active = 0;
    return 0;
}

int tk_notif_active_count(void) {
    int c = 0;
    for (int i = 0; i < TK_MAX_NOTIFS; i++) if (g_notifs[i].active) c++;
    return c;
}

void tk_assoc_init(void) { memset(g_assocs, 0, sizeof(g_assocs)); }

int tk_assoc_register(const char *ext, const char *app_name) {
    if (!ext || !app_name) return -1;
    for (int i = 0; i < TK_MAX_ASSOCS; i++) {
        if (!g_assocs[i].used) {
            g_assocs[i].used = 1;
            strncpy(g_assocs[i].ext, ext, 15);
            strncpy(g_assocs[i].app, app_name, 31);
            return 0;
        }
    }
    return -1;
}

const char *tk_assoc_lookup(const char *filename) {
    if (!filename) return NULL;
    const char *dot = strrchr(filename, '.');
    if (!dot) return NULL;
    for (int i = 0; i < TK_MAX_ASSOCS; i++) {
        if (g_assocs[i].used && strncasecmp(dot, g_assocs[i].ext, 16) == 0) {
            return g_assocs[i].app;
        }
    }
    return NULL;
}

void tk_ime_init(tk_ime_state_t *ime) {
    if (ime) memset(ime, 0, sizeof(*ime));
}

int tk_ime_feed_key(tk_ime_state_t *ime, char ch, int commit) {
    if (!ime) return -1;
    size_t plen = strlen(ime->preedit);
    if (plen + 1 < sizeof(ime->preedit)) {
        ime->preedit[plen] = ch;
        ime->preedit[plen + 1] = '\0';
    }
    if (commit) {
        size_t clen = strlen(ime->committed);
        size_t avail = sizeof(ime->committed) - clen - 1;
        size_t cp = strlen(ime->preedit);
        if (cp > avail) cp = avail;
        memcpy(ime->committed + clen, ime->preedit, cp);
        ime->committed[clen + cp] = '\0';
        ime->preedit[0] = '\0';
    }
    return 0;
}

void tk_osk_set_visible(tk_ime_state_t *ime, int visible) {
    if (ime) ime->osk_visible = visible ? 1U : 0U;
}

void tk_a11y_init(void) {
    memset(g_a11y_nodes, 0, sizeof(g_a11y_nodes));
    memset(&g_a11y_cfg, 0, sizeof(g_a11y_cfg));
    g_a11y_cfg.magnifier_zoom_pct = 100;
    g_a11y_cfg.focus_idx = -1;
}

int tk_a11y_add_node(uint32_t id, const char *role, const char *name) {
    if (!role || !name) return -1;
    for (int i = 0; i < TK_MAX_A11Y; i++) {
        if (!g_a11y_nodes[i].used) {
            g_a11y_nodes[i].used = 1;
            g_a11y_nodes[i].id = id;
            strncpy(g_a11y_nodes[i].role, role, 15);
            strncpy(g_a11y_nodes[i].name, name, 31);
            return i;
        }
    }
    return -1;
}

int tk_a11y_focus_next(void) {
    int count = 0;
    for (int i = 0; i < TK_MAX_A11Y; i++) if (g_a11y_nodes[i].used) count++;
    if (count == 0) return -1;
    if (g_a11y_cfg.focus_idx >= 0 && g_a11y_cfg.focus_idx < TK_MAX_A11Y) {
        g_a11y_nodes[g_a11y_cfg.focus_idx].focused = 0;
    }
    for (int step = 1; step <= TK_MAX_A11Y; step++) {
        int idx = (g_a11y_cfg.focus_idx + step) % TK_MAX_A11Y;
        if (g_a11y_nodes[idx].used) {
            g_a11y_cfg.focus_idx = idx;
            g_a11y_nodes[idx].focused = 1;
            return idx;
        }
    }
    return -1;
}

const tk_a11y_node_t *tk_a11y_get_focused(void) {
    if (g_a11y_cfg.focus_idx < 0 || g_a11y_cfg.focus_idx >= TK_MAX_A11Y) return NULL;
    return &g_a11y_nodes[g_a11y_cfg.focus_idx];
}

void tk_a11y_set_options(int screen_reader, int high_contrast, uint16_t mag_pct) {
    g_a11y_cfg.screen_reader_on = screen_reader ? 1U : 0U;
    g_a11y_cfg.high_contrast = high_contrast ? 1U : 0U;
    g_a11y_cfg.magnifier_zoom_pct = mag_pct >= 100U ? mag_pct : 100U;
}

const tk_a11y_config_t *tk_a11y_get_config(void) { return &g_a11y_cfg; }

void tk_i18n_set_locale(const char *locale) {
    if (locale) strncpy(g_locale, locale, sizeof(g_locale) - 1);
}

const char *tk_i18n_tr(const char *key) {
    if (!key) return "";
    if (strcmp(g_locale, "ta") == 0) {
        if (strcmp(key, "Settings") == 0) return "அமைப்புகள்";
        if (strcmp(key, "Open") == 0) return "திற";
    } else if (strcmp(g_locale, "es") == 0) {
        if (strcmp(key, "Settings") == 0) return "Configuracion";
        if (strcmp(key, "Open") == 0) return "Abrir";
    }
    return key;
}
