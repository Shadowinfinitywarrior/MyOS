#ifndef GUI_MEDIA_PLAYER_H
#define GUI_MEDIA_PLAYER_H

#include "wm.h"

/* Real Music Player (with secondary Synth piano tab) & Video Player.
 * Integer math only — no floating point in kernel space. */

void app_open_music(void);
void app_open_music_path(const char *path);
void app_open_video(void);
void app_open_video_path(const char *path);

/* Called periodically from the desktop loop to advance playback clocks,
 * push audio frames / PC-speaker tone approximations, and render video frames. */
void media_player_tick(void);

#endif
