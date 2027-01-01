#ifndef GRAPHICS_H
#define GRAPHICS_H

#include <stdint.h>
#include "../include/system.h"
#include "../drivers/framebuffer.h"

#define GUI_FONT_WIDTH  8
#define GUI_FONT_HEIGHT 8

typedef struct gui_rect {
    int x;
    int y;
    int width;
    int height;
} gui_rect_t;

typedef struct gui_color {
    uint8_t r;
    uint8_t g;
    uint8_t b;
    uint8_t a;
} gui_color_t;

typedef struct gui_point {
    int x;
    int y;
} gui_point_t;

#define GUI_COLOR(r, g, b) (gui_color_t){(r), (g), (b), 255}
#define GUI_COLOR_RGBA(r, g, b, a) (gui_color_t){(r), (g), (b), (a)}
#define GUI_COLOR_RGB(rgb) (gui_color_t){((rgb) >> 16) & 0xFF, ((rgb) >> 8) & 0xFF, (rgb) & 0xFF, 255}

// Modern Dark-Mode color palette (Windows 11/macOS inspired)
#define COLOR_BLACK   GUI_COLOR(0x00, 0x00, 0x00)
#define COLOR_WHITE   GUI_COLOR(0xFF, 0xFF, 0xFF)
#define COLOR_RED     GUI_COLOR(0xEF, 0x53, 0x50)
#define COLOR_GREEN   GUI_COLOR(0x26, 0xA6, 0x9A)
#define COLOR_BLUE    GUI_COLOR(0x42, 0xAA, 0xFF)
#define COLOR_GRAY    GUI_COLOR(0x94, 0xA3, 0xB8)
#define COLOR_DARK_GRAY    GUI_COLOR(0x1E, 0x29, 0x3B)
#define COLOR_MID_GRAY     GUI_COLOR(0x47, 0x55, 0x69)
#define COLOR_LIGHT_GRAY   GUI_COLOR(0xE2, 0xE8, 0xF0)

// Modern Dark-Mode UI palette
#define COLOR_WINDOW_BG        GUI_COLOR(0x0A, 0x0F, 0x17)  // Deep dark blue
#define COLOR_WINDOW_ACTIVE    GUI_COLOR(0x16, 0x1B, 0x26)  // Slightly lighter
#define COLOR_WINDOW_INACTIVE  GUI_COLOR(0x0F, 0x14, 0x1D)  // Even darker
#define COLOR_TITLEBAR         GUI_COLOR(0x11, 0x16, 0x22)  // Titlebar dark
#define COLOR_TITLEBAR_INACTIVE GUI_COLOR(0x1E, 0x25, 0x32)  // Inactive titlebar
#define COLOR_BUTTON           GUI_COLOR(0x3B, 0x82, 0xF6)  // Accent blue
#define COLOR_BUTTON_HOVER     GUI_COLOR(0x25, 0x68, 0xD0)  // Hover state
#define COLOR_BUTTON_TEXT      GUI_COLOR(0xFF, 0xFF, 0xFF)
#define COLOR_BORDER           GUI_COLOR(0x33, 0x3A, 0x47)  // Subtle border
#define COLOR_SHADOW           GUI_COLOR_RGBA(0x00, 0x00, 0x00, 0x30)  // Soft shadow
#define COLOR_SURFACE          GUI_COLOR_RGBA(0x1E, 0x25, 0x32, 0x80)  // Panel surface

// Modern Windows 11/macOS inspired palette
#define COLOR_WALLPAPER_TOP    GUI_COLOR(0x0F, 0x17, 0x2A)  // Deep sapphire
#define COLOR_WALLPAPER_BOTTOM GUI_COLOR(0x1E, 0x29, 0x3B)  // Twilight
#define COLOR_WALLPAPER_GLOW   GUI_COLOR(0x00, 0xAA, 0xFF)  // Cool accent glow
#define COLOR_WINDOW_PANEL     GUI_COLOR(0x1A, 0x1D, 0x24)  // Window body
#define COLOR_ELEVATED_PANEL   GUI_COLOR(0x22, 0x26, 0x30)  // Elevated surfaces
#define COLOR_ACTIVE_BORDER    GUI_COLOR(0x3B, 0x42, 0x52)  // Active window border
#define COLOR_INACTIVE_BORDER  GUI_COLOR(0x26, 0x2A, 0x34)  // Inactive border
#define COLOR_TASKBAR          GUI_COLOR_RGBA(0x14, 0x17, 0x1F, 0xCC)  // Translucent bar

// Text colors
#define COLOR_TEXT_PRIMARY      GUI_COLOR(0xF1, 0xF5, 0xF9)  // Primary text
#define COLOR_TEXT_SECONDARY    GUI_COLOR(0x94, 0xA3, 0xB8)  // Secondary/muted text
#define COLOR_TEXT_MUTED        GUI_COLOR(0x64, 0x74, 0x8B)  // More muted
#define COLOR_TEXT_DIM          GUI_COLOR(0x78, 0x8A, 0x99)  // Dimmed text
#define COLOR_ACCENT_PRIMARY    GUI_COLOR(0x3B, 0x82, 0xF6)  // Blue accent

void gui_graphics_init(void);
void gui_clear(gui_color_t color);
void gui_put_pixel(int x, int y, gui_color_t color);
gui_color_t gui_get_pixel(int x, int y);
void gui_fill_rect(int x, int y, int w, int h, gui_color_t color);
void gui_draw_rect(int x, int y, int w, int h, gui_color_t color);
void gui_draw_line(int x1, int y1, int x2, int y2, gui_color_t color);
void gui_draw_hline(int x, int y, int w, gui_color_t color);
void gui_draw_vline(int x, int y, int h, gui_color_t color);
void gui_draw_char(int x, int y, char c, gui_color_t fg, gui_color_t bg);
void gui_draw_text(int x, int y, const char *text, gui_color_t fg, gui_color_t bg);
int gui_text_width(const char *text);
int gui_text_height(void);
void gui_blit(int dst_x, int dst_y, int src_x, int src_y, int w, int h, uint32_t *src_buffer);

// Modern UI primitives
void gui_draw_rounded_rect(int x, int y, int w, int h, int radius, gui_color_t color);
void gui_fill_rounded_rect(int x, int y, int w, int h, int radius, gui_color_t color);
void gui_draw_shadow(int x, int y, int w, int h, int blur, gui_color_t color);
void gui_draw_panel_effect(int x, int y, int w, int h, gui_color_t bg_color, int alpha);

/* Anti-aliased integer vector app icon renderer */
enum {
    GFX_ICON_MYOS = 0,
    GFX_ICON_BROWSER,
    GFX_ICON_FILES,
    GFX_ICON_TERMINAL,
    GFX_ICON_SETTINGS,
    GFX_ICON_PACKAGES,
    GFX_ICON_EDITOR,
    GFX_ICON_SYSINFO,
    GFX_ICON_DISK,
    GFX_ICON_NOTES,
    GFX_ICON_CALCULATOR,
    GFX_ICON_CALENDAR,
    GFX_ICON_MUSIC,
    GFX_ICON_IMAGES,
    GFX_ICON_HELP,
    GFX_ICON_ABOUT,
    GFX_ICON_TRASH,
    GFX_ICON_POWER,
    GFX_ICON_SCREENSHOT,
    GFX_ICON_COUNT
};

void gfx_draw_app_icon(uint32_t *fb, int stride, int fb_w, int fb_h,
                       int x, int y, int size, int icon_id);

fb_info_t *gui_get_fb_info(void);

#endif
