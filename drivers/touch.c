#include "touch.h"
#include "../lib/string.h"
#ifndef MYOS_HOST_TEST
#include "driver.h"
#endif

static touch_state_t g_touch;

void touch_init(uint8_t dev_type, uint16_t max_x, uint16_t max_y) {
    memset(&g_touch, 0, sizeof(g_touch));
    g_touch.dev_type = dev_type;
    g_touch.max_x = max_x ? max_x : 4096U;
    g_touch.max_y = max_y ? max_y : 4096U;
    g_touch.palm_width_thresh = 180U;
#ifndef MYOS_HOST_TEST
    driver_register("touch", "input", "ready", "Multi-Touch Touchpad & Touchscreen Driver");
#endif
}

int touch_update_slot(int slot_idx, uint16_t id, uint16_t x, uint16_t y,
                      uint16_t pressure, uint16_t width, int active) {
    if (slot_idx < 0 || slot_idx >= TOUCH_MAX_SLOTS) return -1;
    touch_slot_t *s = &g_touch.slots[slot_idx];
    if (!active) {
        s->active = 0;
        s->palm_rejected = 0;
        return 0;
    }
    s->active = 1;
    s->id = id;
    s->x = x > g_touch.max_x ? g_touch.max_x : x;
    s->y = y > g_touch.max_y ? g_touch.max_y : y;
    s->pressure = pressure;
    s->width = width;
    s->palm_rejected = (width >= g_touch.palm_width_thresh) ? 1U : 0U;
    return 0;
}

int touch_active_count(void) {
    int cnt = 0;
    for (int i = 0; i < TOUCH_MAX_SLOTS; i++) {
        if (g_touch.slots[i].active && !g_touch.slots[i].palm_rejected) cnt++;
    }
    return cnt;
}

uint8_t touch_detect_gesture(int32_t prev_y0, int32_t prev_y1) {
    int cnt = touch_active_count();
    if (cnt == 1) {
        g_touch.gesture = TOUCH_GESTURE_TAP;
    } else if (cnt == 2 && g_touch.slots[0].active && g_touch.slots[1].active) {
        int32_t dy0 = (int32_t)g_touch.slots[0].y - prev_y0;
        int32_t dy1 = (int32_t)g_touch.slots[1].y - prev_y1;
        if ((dy0 > 0 && dy1 > 0) || (dy0 < 0 && dy1 < 0)) {
            g_touch.scroll_dy = (dy0 + dy1) / 2;
            g_touch.gesture = TOUCH_GESTURE_TWO_SCROLL;
        } else {
            g_touch.gesture = TOUCH_GESTURE_PINCH;
        }
    } else {
        g_touch.gesture = TOUCH_GESTURE_NONE;
    }
    return g_touch.gesture;
}

const touch_state_t *touch_get_state(void) {
    return &g_touch;
}
