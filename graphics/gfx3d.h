#ifndef GFX3D_H
#define GFX3D_H

#include "../include/types.h"

#define GFX3D_SHAPE_CUBE    0
#define GFX3D_SHAPE_PYRAMID 1
#define GFX3D_SHAPE_GRID    2

#define GFX3D_MAX_W 320
#define GFX3D_MAX_H 240

/* Render one frame of the fixed-point Q16.16 3D scene into an ARGB32 buffer.
 * angle_x, angle_y are 0..255 (256 = full 360-degree turn). */
void gfx3d_render_scene(uint32_t *dst, int stride_px, int w, int h,
                        int shape, int angle_x, int angle_y,
                        bool wireframe, uint32_t bg_color);

#endif
