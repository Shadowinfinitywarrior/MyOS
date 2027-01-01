#ifndef GUI_APPS_H
#define GUI_APPS_H

#include "wm.h"

/* Simple in-kernel applications. Each opens a window with a paint callback
 * and, where relevant, a click handler. */

void app_open_files(void);      /* browses the ramfs/devfs tree */
void app_open_about(void);      /* build and system information   */
void app_open_help(void);       /* keyboard and mouse reference   */
void app_open_sysinfo(void);    /* live process/memory readout    */
void app_open_calculator(void); /* interactive arithmetic calculator */
void app_open_editor(void);     /* text editor and notepad        */
void app_open_settings(void);   /* control center & system settings */
void app_open_calendar(void);   /* interactive RTC calendar & date */
void app_open_network(void);    /* WiFi, Bluetooth & Ethernet manager */
void app_open_power(void);      /* Battery, charging & standby manager */
void app_open_screenshot(void); /* framebuffer capture to /screens/<n>.ppm */
void app_open_notes(void);      /* notes persisted under /home/notes/ */
void app_open_diskusage(void);  /* per-directory VFS storage usage bars */
void app_open_packagemanager(void); /* installed packages + .deb install */
void app_open_imageviewer(void); /* BMP/GIF viewer with scaled blit */
void app_open_imageviewer_path(const char *path);
void app_open_archive(void);     /* browse, extract & create archives */
void app_open_archive_path(const char *path); /* open Archive Manager on path */

/* Drag-and-drop target (gui/desktop.c drop hook): copy the file at the VFS
 * path `src` into the directory the Files window has open. If no Files window
 * exists one is opened on /nova first, so a desktop drop always lands. */
void app_files_drop_path(const char *src);

/* Drop-highlight feedback while a drag hovers over the Files window. */
void app_files_set_drop_highlight(bool on);

#endif
