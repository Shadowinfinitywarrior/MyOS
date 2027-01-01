#ifndef TOOLKIT_EXT_H
#define TOOLKIT_EXT_H

#include "../include/types.h"

#define TK_MAX_NOTIFS  8
#define TK_MAX_ASSOCS  16
#define TK_MAX_A11Y    16
#define TK_MAX_UNDO    16

/* Layout Engine */
typedef struct tk_rect {
    int32_t  x, y;
    uint32_t w, h;
} tk_rect_t;

void tk_layout_vbox(const tk_rect_t *container, tk_rect_t *children, int count,
                    uint32_t spacing, uint32_t pad);
void tk_layout_hbox(const tk_rect_t *container, tk_rect_t *children, int count,
                    uint32_t spacing, uint32_t pad);

/* Undo & Text Selection */
typedef struct tk_text_undo {
    char     buf[128];
    uint16_t sel_start;
    uint16_t sel_end;
} tk_text_undo_t;

typedef struct tk_text_editor_state {
    char           text[128];
    uint16_t       sel_start;
    uint16_t       sel_end;
    int            undo_top;
    tk_text_undo_t undo_stack[TK_MAX_UNDO];
} tk_text_editor_state_t;

void tk_editor_init(tk_text_editor_state_t *ed, const char *initial);
int  tk_editor_replace_sel(tk_text_editor_state_t *ed, uint16_t start, uint16_t end, const char *ins);
int  tk_editor_undo(tk_text_editor_state_t *ed);

/* File Open / Save Dialog */
typedef struct tk_file_dialog {
    uint8_t is_save;
    char    dir[64];
    char    filter[32];
    char    selected[64];
    uint8_t accepted;
} tk_file_dialog_t;

void tk_file_dialog_init(tk_file_dialog_t *dlg, int is_save, const char *dir, const char *filter);
void tk_file_dialog_accept(tk_file_dialog_t *dlg, const char *path);

/* Notifications */
typedef struct tk_notif {
    uint8_t active;
    uint8_t urgency;
    char    title[32];
    char    body[64];
} tk_notif_t;

void tk_notif_init(void);
int  tk_notif_push(uint8_t urgency, const char *title, const char *body);
int  tk_notif_dismiss(int id);
int  tk_notif_active_count(void);

/* File Type Associations */
void        tk_assoc_init(void);
int         tk_assoc_register(const char *ext, const char *app_name);
const char *tk_assoc_lookup(const char *filename);

/* Input Methods (IME) & On-Screen Keyboard (OSK) */
typedef struct tk_ime_state {
    uint8_t osk_visible;
    char    preedit[16];
    char    committed[32];
} tk_ime_state_t;

void tk_ime_init(tk_ime_state_t *ime);
int  tk_ime_feed_key(tk_ime_state_t *ime, char ch, int commit);
void tk_osk_set_visible(tk_ime_state_t *ime, int visible);

/* Accessibility (Screen Reader, Magnifier, High Contrast, Keyboard Focus) */
typedef struct tk_a11y_node {
    uint8_t  used;
    uint32_t id;
    char     role[16];
    char     name[32];
    uint8_t  focused;
} tk_a11y_node_t;

typedef struct tk_a11y_config {
    uint8_t  screen_reader_on;
    uint8_t  high_contrast;
    uint16_t magnifier_zoom_pct; /* 100 = 1.0x, 200 = 2.0x */
    int      focus_idx;
} tk_a11y_config_t;

void tk_a11y_init(void);
int  tk_a11y_add_node(uint32_t id, const char *role, const char *name);
int  tk_a11y_focus_next(void);
const tk_a11y_node_t *tk_a11y_get_focused(void);
void tk_a11y_set_options(int screen_reader, int high_contrast, uint16_t mag_pct);
const tk_a11y_config_t *tk_a11y_get_config(void);

/* Translations (i18n) */
void        tk_i18n_set_locale(const char *locale);
const char *tk_i18n_tr(const char *key);

#endif
