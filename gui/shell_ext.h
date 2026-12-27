#ifndef SHELL_EXT_H
#define SHELL_EXT_H

#include "../include/types.h"

#define SHELL_MAX_DESKTOPS 4
#define SHELL_MAX_TRAY     8
#define SHELL_MAX_SEARCH   32

/* Window Switcher & Virtual Desktops */
typedef struct shell_win_entry {
    uint8_t  used;
    uint32_t win_id;
    uint8_t  desktop;
    char     title[24];
} shell_win_entry_t;

void     shell_ext_init(void);
int      shell_ws_add_window(uint32_t win_id, const char *title, uint8_t desktop);
int      shell_ws_switch_desktop(uint8_t desktop);
uint8_t  shell_ws_current_desktop(void);
uint32_t shell_alt_tab_next(void);

/* System Tray & Quick Settings */
typedef struct shell_quick_settings {
    uint8_t wifi_on;
    uint8_t bt_on;
    uint8_t dnd_on;
    uint8_t night_light_on;
    uint8_t brightness_pct;
    uint8_t volume_pct;
} shell_quick_settings_t;

int  shell_tray_add(const char *id, const char *tooltip);
int  shell_tray_count(void);
void shell_quick_set(uint8_t wifi, uint8_t bt, uint8_t dnd, uint8_t night_light);
const shell_quick_settings_t *shell_quick_get(void);

/* System-wide Search */
int  shell_search_index_add(const char *kind, const char *name, const char *target);
int  shell_search_query(const char *q, char results[][32], int max_results);

/* Screenshot & Screen Recording */
typedef struct shell_capture_state {
    uint32_t screenshot_count;
    uint32_t last_shot_w;
    uint32_t last_shot_h;
    uint8_t  recording;
    uint32_t rec_frames;
} shell_capture_state_t;

int  shell_screenshot_capture(uint32_t w, uint32_t h, const uint32_t *fb, uint32_t *out_buf);
void shell_screenrec_start(void);
void shell_screenrec_push_frame(void);
void shell_screenrec_stop(void);
const shell_capture_state_t *shell_capture_get(void);

/* First-run Setup (OOBE) */
typedef enum {
    OOBE_LANG = 0,
    OOBE_WIFI,
    OOBE_USER,
    OOBE_PRIVACY,
    OOBE_DONE
} oobe_step_t;

oobe_step_t shell_oobe_get_step(void);
void        shell_oobe_advance(void);
int         shell_oobe_is_complete(void);

#endif
