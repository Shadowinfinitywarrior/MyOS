#ifndef GUI_DESKTOP_H
#define GUI_DESKTOP_H

#include "wm.h"

/* Modern UI constants for dark-mode desktop */
#define DESKTOP_TITLEBAR_H   36      /* Height of titlebar (34-38px range) */
#define DESKTOP_DOCK_H       44      /* Height of dock (44px) */
#define DESKTOP_ICON_W       88      /* Desktop icon width */
#define DESKTOP_ICON_H       86      /* Desktop icon height */
#define DESKTOP_ICON_SPACING 12      /* Spacing between icons */
#define DESKTOP_PADDING      12      /* General UI padding */
#define DESKTOP_LINE_HEIGHT    14    /* Base line height for 13px font */
#define DESKTOP_TITLEBAR_H_MIN 34   /* Minimum titlebar height */
#define DESKTOP_TITLEBAR_H_MAX 38   /* Maximum titlebar height */

/* Neutral dark-mode desktop tokens (matches gui/theme.c default palette) */
#define DESKTOP_WALLPAPER_TOP    0xFF1A1A1A  /* Calm charcoal top */
#define DESKTOP_WALLPAPER_BOTTOM 0xFF242424  /* Neutral charcoal bottom */
#define DESKTOP_WALLPAPER_GLOW   0x383838    /* Subtle monochrome lift (RGB) */
#define DESKTOP_WINDOW_BG        0xFF1E1E1E  /* Window body background */
#define DESKTOP_PANEL_BG         0xFF242424  /* Elevated panels/titlebars/cards */
#define DESKTOP_DOCK_BG          0xE0242424  /* Matte neutral dock surface */
#define DESKTOP_BORDER           0xFF3D3D3D  /* Hairline 1px border */
#define DESKTOP_ACTIVE_BORDER    0xFF4A4A4A  /* Active window border */
#define DESKTOP_INACTIVE_BORDER  0xFF323232  /* Inactive window border */
#define DESKTOP_TEXT_PRIMARY     0xFFECECEC  /* Primary text */
#define DESKTOP_TEXT_SECONDARY   0xFFA0A0A0  /* Secondary text */
#define DESKTOP_TEXT_MUTED       0xFF707070  /* Tertiary/dim text */
#define DESKTOP_ACCENT           0xFF3584E4  /* Restrained accent blue */
#define DESKTOP_TASKBAR_TOP      0x1AFFFFFF  /* Subtle 1px hairline highlight */

/* The desktop shell: wallpaper, taskbar, start menu, desktop icons and the
 * app registry. It owns the screen background and the taskbar, and dispatches
 * launches to the registered applications.
 */

typedef void (*app_launch_fn)(void);

typedef struct app_entry {
    const char   *name;
    const char   *desc;
    app_launch_fn launch;
    const uint8_t *icon;   /* 16x16 1bpp, row-stride 2 bytes */
    const char   *path;    /* VFS file the icon stands for (drag-and-drop source) */
} app_entry_t;

#define DESKTOP_MAX_ICONS 16

void desktop_init(int w, int h);
void desktop_set_screen(int w, int h);
void desktop_set_menu_bar(void *win, void *bar);
/* Drop the menu bar when its host window is destroyed (called by the WM). */
void desktop_clear_menu_bar_for(wm_window_t *w);
#define WM_MENUBAR_H 34      /* Modern titlebar height */
void desktop_shutdown(void);

/* One iteration: pump input, let the shell react, composite, flush. */
void desktop_tick(void);
void desktop_run(void);      /* never returns */

/* Repaint everything (used after a window opens/closes/moves). */
void desktop_invalidate(void);
void desktop_invalidate_rect(const rect_t *r);

/* Repaint the wallpaper into an arbitrary back buffer. */
void desktop_paint_wallpaper(uint32_t *bb, int stride);

/* Bumped every time the wallpaper is (re)generated: theme/mode changes. */
extern uint32_t desktop_wallpaper_epoch;

/* Taskbar geometry, so the WM can keep windows above the bar. */
int  desktop_workarea_bottom(void);

/* Launch an app by name, or list the registry. */
bool desktop_launch(const char *name);
int  desktop_app_count(void);
const app_entry_t *desktop_app_at(int i);

/* The clock, exposed for the taskbar and for apps that want a timestamp. */
void desktop_format_clock(char *buf, int len, bool with_seconds);
void desktop_set_theme(const char *name);
void desktop_show_notification(const char *title, const char *msg, color_t accent);

/* Taskbar & Dock customization (persisted in kernel/storage.c sector 6). */
typedef struct {
    uint8_t topbar_h;           /* 36, 46, or 54 */
    uint8_t topbar_floating;    /* 1 = floating pill, 0 = full-width edge */
    uint8_t clock_24h;          /* 1 = 24h, 0 = 12h AM/PM */
    uint8_t clock_seconds;      /* 1 = show seconds */
    uint8_t tray_mask;          /* bit0=Net bit1=Audio bit2=Batt bit3=Bell bit4=User */
    uint8_t dock_size;          /* icon px: 32, 40, or 48 */
    uint8_t dock_autohide;      /* 1 = reserve minimal bottom margin */
    uint8_t dock_dots;          /* 1 = show running dots */
    uint8_t show_desktop_icons; /* 1 = show desktop shortcut icons */
} desktop_shell_cfg_t;

void desktop_get_shell_cfg(desktop_shell_cfg_t *out);
void desktop_set_shell_cfg(const desktop_shell_cfg_t *cfg);

#endif
