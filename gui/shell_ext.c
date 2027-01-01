#include "shell_ext.h"
#include "../lib/string.h"

static shell_win_entry_t g_wins[16];
static uint8_t g_cur_desktop = 0;
static int g_alt_tab_idx = -1;

typedef struct { uint8_t used; char id[16]; char tip[24]; } tray_item_t;
static tray_item_t g_tray[SHELL_MAX_TRAY];
static shell_quick_settings_t g_qs;

typedef struct { uint8_t used; char kind[12]; char name[32]; char target[32]; } search_item_t;
static search_item_t g_search[SHELL_MAX_SEARCH];
static shell_capture_state_t g_cap;
static oobe_step_t g_oobe_step = OOBE_LANG;

void shell_ext_init(void) {
    memset(g_wins, 0, sizeof(g_wins));
    memset(g_tray, 0, sizeof(g_tray));
    memset(&g_qs, 0, sizeof(g_qs));
    memset(g_search, 0, sizeof(g_search));
    memset(&g_cap, 0, sizeof(g_cap));
    g_cur_desktop = 0;
    g_alt_tab_idx = -1;
    g_qs.wifi_on = 1;
    g_qs.brightness_pct = 80;
    g_qs.volume_pct = 75;
    g_oobe_step = OOBE_LANG;
}

int shell_ws_add_window(uint32_t win_id, const char *title, uint8_t desktop) {
    if (desktop >= SHELL_MAX_DESKTOPS || !title) return -1;
    for (int i = 0; i < 16; i++) {
        if (!g_wins[i].used) {
            g_wins[i].used = 1;
            g_wins[i].win_id = win_id;
            g_wins[i].desktop = desktop;
            strncpy(g_wins[i].title, title, 23);
            return 0;
        }
    }
    return -1;
}

int shell_ws_switch_desktop(uint8_t desktop) {
    if (desktop >= SHELL_MAX_DESKTOPS) return -1;
    g_cur_desktop = desktop;
    return 0;
}

uint8_t shell_ws_current_desktop(void) { return g_cur_desktop; }

uint32_t shell_alt_tab_next(void) {
    for (int step = 1; step <= 16; step++) {
        int idx = (g_alt_tab_idx + step) % 16;
        if (g_wins[idx].used && g_wins[idx].desktop == g_cur_desktop) {
            g_alt_tab_idx = idx;
            return g_wins[idx].win_id;
        }
    }
    return 0;
}

int shell_tray_add(const char *id, const char *tooltip) {
    if (!id) return -1;
    for (int i = 0; i < SHELL_MAX_TRAY; i++) {
        if (!g_tray[i].used) {
            g_tray[i].used = 1;
            strncpy(g_tray[i].id, id, 15);
            if (tooltip) strncpy(g_tray[i].tip, tooltip, 23);
            return i;
        }
    }
    return -1;
}

int shell_tray_count(void) {
    int c = 0;
    for (int i = 0; i < SHELL_MAX_TRAY; i++) if (g_tray[i].used) c++;
    return c;
}

void shell_quick_set(uint8_t wifi, uint8_t bt, uint8_t dnd, uint8_t night_light) {
    g_qs.wifi_on = wifi ? 1U : 0U;
    g_qs.bt_on = bt ? 1U : 0U;
    g_qs.dnd_on = dnd ? 1U : 0U;
    g_qs.night_light_on = night_light ? 1U : 0U;
}

const shell_quick_settings_t *shell_quick_get(void) { return &g_qs; }

int shell_search_index_add(const char *kind, const char *name, const char *target) {
    if (!kind || !name || !target) return -1;
    for (int i = 0; i < SHELL_MAX_SEARCH; i++) {
        if (!g_search[i].used) {
            g_search[i].used = 1;
            strncpy(g_search[i].kind, kind, 11);
            strncpy(g_search[i].name, name, 31);
            strncpy(g_search[i].target, target, 31);
            return 0;
        }
    }
    return -1;
}

int shell_search_query(const char *q, char results[][32], int max_results) {
    if (!q || !results || max_results <= 0) return 0;
    int found = 0;
    for (int i = 0; i < SHELL_MAX_SEARCH && found < max_results; i++) {
        if (g_search[i].used && strstr(g_search[i].name, q) != NULL) {
            strncpy(results[found++], g_search[i].name, 31);
        }
    }
    return found;
}

int shell_screenshot_capture(uint32_t w, uint32_t h, const uint32_t *fb, uint32_t *out_buf) {
    if (!w || !h || !fb || !out_buf) return -1;
    memcpy(out_buf, fb, (size_t)w * h * sizeof(uint32_t));
    g_cap.screenshot_count++;
    g_cap.last_shot_w = w;
    g_cap.last_shot_h = h;
    return 0;
}

void shell_screenrec_start(void) { g_cap.recording = 1; g_cap.rec_frames = 0; }
void shell_screenrec_push_frame(void) { if (g_cap.recording) g_cap.rec_frames++; }
void shell_screenrec_stop(void) { g_cap.recording = 0; }
const shell_capture_state_t *shell_capture_get(void) { return &g_cap; }

oobe_step_t shell_oobe_get_step(void) { return g_oobe_step; }
void shell_oobe_advance(void) {
    if (g_oobe_step < OOBE_DONE) g_oobe_step = (oobe_step_t)(g_oobe_step + 1);
}
int shell_oobe_is_complete(void) { return g_oobe_step == OOBE_DONE; }
