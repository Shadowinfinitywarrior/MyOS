#ifndef GUI_THEME_H
#define GUI_THEME_H

#include "blit.h"
#include "rect.h"
#include "surface.h"
#include "text.h"

/* =========================================================================
 * MyOS Flat Surface Design System
 *
 * Opaque surfaces, 1px borders, soft drop shadows, small corner radii.
 * Two palettes (Dark default, Light), selectable at runtime via Settings.
 * Four presets: Dark, Light, Graphite, Slate - all truly neutral, zero neon,
 * zero purple/cyan tints, zero nested bright rounded boxes.
 * ========================================================================= */

typedef struct {
    color_t bg;           /* desktop canvas                          */
    color_t surface;      /* windows, panels                         */
    color_t surface_alt;  /* raised rows, inputs, cards              */
    color_t hover;        /* subtle neutral hover state              */
    color_t border;       /* 1px outline                             */
    color_t text;         /* primary text                            */
    color_t text_muted;   /* secondary text                          */
    color_t text_dim;     /* muted/tertiary text                     */
    color_t accent;       /* interactive highlight                   */
    color_t accent_hover; /* hovered interactive highlight           */
    color_t danger;
    color_t success;
    color_t warning;
    color_t selection;    /* text/row selection background           */
    int      radius_window;   /* 10 px */
    int      radius_control;  /* 6 px  */
    int      radius_pill;     /* 10 px */
} ui_theme_t;

extern ui_theme_t ui_theme;
extern bool       ui_theme_dark;

void ui_theme_init(void);
void ui_theme_set_dark(bool dark);
bool ui_theme_is_dark(void);
void ui_theme_set_preset(int preset);
int  ui_theme_get_preset(void);
void ui_theme_set_accent(color_t accent, color_t hover);
color_t ui_theme_get_accent(void);

/* --- Token accessors (stable names used across the GUI) --- */

#define TH_BG_DEEP          (ui_theme.bg)
#define TH_BG_MID           (ui_theme.bg)
#define TH_BG_LOW           (ui_theme.surface_alt)
#define TH_SURFACE          (ui_theme.surface)
#define TH_SURFACE_ALT      (ui_theme.surface_alt)
#define TH_HOVER            (ui_theme.hover)
#define TH_ACCENT_PRIMARY   (ui_theme.accent)
#define TH_ACCENT_SECONDARY (ui_theme.accent)
#define TH_TEXT_PRIMARY     (ui_theme.text)
#define TH_TEXT_SECONDARY   (ui_theme.text_muted)
#define TH_TEXT_MUTED       (ui_theme.text_muted)
#define TH_TEXT_DIM         (ui_theme.text_dim)
#define TH_BORDER           (ui_theme.border)
#define TH_SURFACE_RAISED   (ui_theme.surface_alt)
#define TH_BTN_HOVER        (ui_theme.hover)
/* Keyboard focus: the 1px accent ring drawn two pixels outside a control. */
#define TH_FOCUS_RING       (ui_theme.accent)
#define TH_BTN_CLOSE        (ui_theme.danger)
#define TH_BTN_MIN          (ui_theme.warning)
#define TH_BTN_MAX          (ui_theme.success)
#define TH_TASKBAR          (ui_theme.surface)
#define TH_TASKBAR_EDGE     (ui_theme.border)
#define TH_TERM_BG          (ui_theme.bg)
#define TH_TERM_FG          (ui_theme.text)
#define TH_TERM_CURSOR      (ui_theme.accent)
#define TH_TERM_PROMPT      (ui_theme.accent)
#define TH_TERM_OK          (ui_theme.success)
#define TH_TERM_WARN        (ui_theme.warning)
#define TH_TERM_ERR         (ui_theme.danger)
#define TH_SHADOW           RGB(0, 0, 0)
#define TH_SELECTION        (ui_theme.selection)

/* --- Spacing scale (8px grid) --- */

#define UI_SPACE_XS         4
#define UI_SPACE_SM         8
#define UI_SPACE_MD         16
#define UI_SPACE_LG         24
#define UI_SPACE_XL         32

/* --- Corner radii (pixels) --- */

#define RADIUS_WINDOW       (ui_theme.radius_window)
#define RADIUS_PANEL        (ui_theme.radius_window)
#define RADIUS_BUTTON       (ui_theme.radius_control)
#define RADIUS_CARD         (ui_theme.radius_control)
#define RADIUS_INPUT        (ui_theme.radius_control)
#define RADIUS_DOCK         (ui_theme.radius_pill)
#define RADIUS_PILL         (ui_theme.radius_pill)

/* --- DPI & HiDPI --- */

#define DPI_DEFAULT 96
#define DPI_MEDIUM  120
#define DPI_HIGH    144

/* VGA palette for the text terminal (defined in theme.c). */
color_t vga_color_rgb(int idx, bool bright);

int  theme_get_dpi(void);
void theme_set_dpi(int dpi);
int  theme_scale(int px);

/* --- Flat surface rendering (back buffer, pitch in bytes) --- */

/* Soft drop shadow behind a rounded rectangle. A stack of 1px rings whose
 * alpha falls off with distance from the shape, biased down-right, so the
 * composite is a smooth ramp instead of two hard offset bands. */
void ui_drop_shadow(uint32_t *bb, int stride, const rect_t *r, int radius);
/* One anti-aliased rounded-rect ring (stroke inside the rect) on the back
 * buffer. The WM stacks these for the ambient window shadow. Alpha is weighted
 * across the stroke by distance from the shape's edge (nearest = brightest),
 * so stacked bands merge into a continuous ramp instead of hard steps. */
void ui_bb_ring(uint32_t *bb, int stride, const rect_t *r, int radius,
                color_t c, int thickness, int alpha);
/* Opaque panel: shadow, surface fill, 1px border. */
void ui_render_panel(uint32_t *bb, int stride, const rect_t *r);
/* Opaque text input: alt-surface fill, 1px border. */
void ui_render_field(uint32_t *bb, int stride, const rect_t *r);
/* Flat button with centered label. `active` uses the accent fill. */
void ui_render_button(uint32_t *bb, int stride, const rect_t *r,
                      const char *label, const baked_font_t *font,
                      bool hover, bool active, color_t text_color);
/* Extended flat button: adds a keyboard focus ring and a disabled (inert)
 * state. Additive — ui_render_button stays the default path. */
void ui_render_button_ex(uint32_t *bb, int stride, const rect_t *r,
                         const char *label, const baked_font_t *font,
                         bool hover, bool active, bool focus, bool disabled,
                         color_t text_color);
/* Toast: surface panel, 1px border, accent edge. */
void ui_render_notification(uint32_t *bb, int stride,
                            int x, int y, int w, int h,
                            const char *title, const char *msg,
                            color_t accent);
/* Small popup label. */
void ui_render_tooltip(uint32_t *bb, int stride,
                       int x, int y, const char *text);

/* --- Flat surface rendering (window surface) --- */

void ui_surface_card(surface_t *s, const rect_t *area, const char *title);
void ui_surface_button(surface_t *s, const rect_t *r,
                       const char *label, const baked_font_t *font,
                       bool hover, bool active, color_t text_color);
void ui_surface_button_ex(surface_t *s, const rect_t *r,
                          const char *label, const baked_font_t *font,
                          bool hover, bool active, bool focus, bool disabled,
                          color_t text_color);
void ui_surface_textfield(surface_t *s, const rect_t *r,
                          const char *text, const char *placeholder,
                          bool focused);
/* Textfield that also draws a focus ring outside its own 1px border, so the
 * caret state stays legible next to a selected row. */
void ui_surface_textfield_focus(surface_t *s, const rect_t *r,
                                const char *text, const char *placeholder);

/* --- Flat surface helpers (additive) --- */

/* 1px accent focus ring around `r`, drawn just outside it so it never covers a
 * control's own border. `radius` follows the control's corner token. */
void ui_focus_ring(uint32_t *bb, int stride, const rect_t *r, int radius,
                   color_t c);

/* Accent pill badge with a centered label. Ink is chosen for contrast against
 * the accent, so any accent colour reads. */
void ui_render_badge(uint32_t *bb, int stride, const rect_t *r,
                     const char *label, color_t accent);

/* --- Power management tokens --- */

/* Simulated battery toggle for UI preview (keeps [UI Preview] label visible). */
extern bool g_ui_battery_simulation_enabled;

/* --- Power tokens: replaced raw "no PNP0C0A" with AC Power --- */

#define POWER_SOURCE_AC      "AC Power"
#define POWER_SOURCE_UNKNOWN "Unknown"
#define POWER_DETAIL_PNP0C0A "PNP0C0A detail"

/* --- Power Manager tokens --- */

void power_manager_tick(void);
void power_manager_set_battery_simulation(bool enabled);

/* --- Flat surface rendering helpers (additive) ------------------------------------ */

/* 1px accent focus ring, drawn two pixels outside `r` so it clears a
 * control's own 1px border. */
void ui_focus_ring(uint32_t *bb, int stride, const rect_t *r, int radius,
                   color_t c);

/* Accent pill with a centered label. Flat and calm: solid fill, no heavy rim,
 * no shadow. Ink is picked for contrast against the accent. */
void ui_render_badge(uint32_t *bb, int stride, const rect_t *r,
                     const char *label, color_t accent);

/* --- Reusable Integer-Only Scrollbar (all 4 scroll methods) --- */

typedef struct {
    int  scroll_y;
    int  content_h;
    int  view_h;
    bool dragging;
    int  drag_grab_y;
    int  drag_start_scroll;
} ui_scrollbar_t;

void ui_scrollbar_clamp(ui_scrollbar_t *sb);
void ui_scrollbar_draw(surface_t *s, const rect_t *track, const ui_scrollbar_t *sb);
bool ui_scrollbar_handle_mouse(ui_scrollbar_t *sb, const rect_t *track,
                               int ev_type, int lx, int ly, int scroll_delta);
bool ui_scrollbar_handle_key(ui_scrollbar_t *sb, int keycode, int line_step);

#endif