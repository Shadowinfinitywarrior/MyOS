#ifndef TOUCH_H
#define TOUCH_H

#include "../include/types.h"

#define TOUCH_MAX_SLOTS 10

#define TOUCH_DEV_TOUCHPAD    1
#define TOUCH_DEV_TOUCHSCREEN 2

#define TOUCH_GESTURE_NONE         0
#define TOUCH_GESTURE_TAP          1
#define TOUCH_GESTURE_TWO_SCROLL   2
#define TOUCH_GESTURE_PINCH        3

typedef struct touch_slot {
    uint8_t  active;
    uint8_t  palm_rejected;
    uint16_t id;
    uint16_t x;
    uint16_t y;
    uint16_t pressure;
    uint16_t width;
} touch_slot_t;

typedef struct touch_state {
    uint8_t      dev_type;
    uint16_t     max_x;
    uint16_t     max_y;
    uint16_t     palm_width_thresh;
    int32_t      scroll_dx;
    int32_t      scroll_dy;
    uint8_t      gesture;
    touch_slot_t slots[TOUCH_MAX_SLOTS];
} touch_state_t;

void touch_init(uint8_t dev_type, uint16_t max_x, uint16_t max_y);
int  touch_update_slot(int slot_idx, uint16_t id, uint16_t x, uint16_t y,
                       uint16_t pressure, uint16_t width, int active);
int  touch_active_count(void);
uint8_t touch_detect_gesture(int32_t prev_y0, int32_t prev_y1);
const touch_state_t *touch_get_state(void);

#endif
