#ifndef DRIVERS_CAMERA_H
#define DRIVERS_CAMERA_H

#include "../include/types.h"

#define CAM_SRC_VIRTUAL     0
#define CAM_SRC_HOST_BRIDGE 1

#define CAM_FILTER_NORMAL    0
#define CAM_FILTER_GRAYSCALE 1
#define CAM_FILTER_SEPIA     2
#define CAM_FILTER_INVERT    3

#define CAM_DEFAULT_W 160
#define CAM_DEFAULT_H 120

void camera_init(void);
int  camera_enumerate(void);
int  camera_get_source(void);
void camera_set_source(int mode);
const char *camera_status_text(void);
/* Captures one 32bpp XRGB frame into `dst` (size w*h uint32_t pixels). */
int  camera_capture_frame(uint32_t *dst, int w, int h, int filter, bool mirror);

#endif /* DRIVERS_CAMERA_H */
