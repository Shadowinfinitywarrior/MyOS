#ifndef GUI_MYOS_ICONS_BAKED_H
#define GUI_MYOS_ICONS_BAKED_H

#include "../include/types.h"

#define MYOS_ICON_SZ 40

typedef enum {
    MYOS_ICON_ABOUT,
    MYOS_ICON_ARCHIVE,
    MYOS_ICON_BROWSER,
    MYOS_ICON_CALCULATOR,
    MYOS_ICON_CALENDAR,
    MYOS_ICON_DISK,
    MYOS_ICON_EDITOR,
    MYOS_ICON_FILES,
    MYOS_ICON_HELP,
    MYOS_ICON_IMAGES,
    MYOS_ICON_MUSIC,
    MYOS_ICON_NETWORK,
    MYOS_ICON_NOTES,
    MYOS_ICON_PACKAGES,
    MYOS_ICON_POWER,
    MYOS_ICON_SCREENSHOT,
    MYOS_ICON_SERVER,
    MYOS_ICON_SETTINGS,
    MYOS_ICON_SYSTEM,
    MYOS_ICON_TERMINAL,
    MYOS_ICON_VIDEO,
    MYOS_ICON_2048,
    MYOS_ICON_BREAKOUT,
    MYOS_ICON_FLAPPY,
    MYOS_ICON_MEMORY,
    MYOS_ICON_MINESWEEPER,
    MYOS_ICON_PONG,
    MYOS_ICON_SNAKE,
    MYOS_ICON_SOLITAIRE,
    MYOS_ICON_SUDOKU,
    MYOS_ICON_TETRIS,
    MYOS_ICON_TICTACTOE,
    MYOS_ICON_TRASH,
    MYOS_ICON_CAMERA,
    MYOS_ICON_COUNT
} myos_icon_id_t;

extern const uint32_t myos_icons_data[MYOS_ICON_COUNT][MYOS_ICON_SZ * MYOS_ICON_SZ];

void myos_icon_draw_scaled(uint32_t *dst, int stride_px,
                           int dst_w, int dst_h,
                           int ox, int oy, int draw_sz, int icon_id);
int  myos_icon_for_name(const char *name);

#endif /* GUI_MYOS_ICONS_BAKED_H */
