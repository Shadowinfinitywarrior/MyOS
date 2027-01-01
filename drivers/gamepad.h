#ifndef GAMEPAD_H
#define GAMEPAD_H

#include "../include/types.h"

#define GAMEPAD_MAX_CONTROLLERS 4

#define GP_BTN_A      (1U << 0)
#define GP_BTN_B      (1U << 1)
#define GP_BTN_X      (1U << 2)
#define GP_BTN_Y      (1U << 3)
#define GP_BTN_LB     (1U << 4)
#define GP_BTN_RB     (1U << 5)
#define GP_BTN_START  (1U << 6)
#define GP_BTN_SELECT (1U << 7)
#define GP_BTN_DPAD_U (1U << 8)
#define GP_BTN_DPAD_D (1U << 9)
#define GP_BTN_DPAD_L (1U << 10)
#define GP_BTN_DPAD_R (1U << 11)

typedef struct gamepad_state {
    uint8_t  connected;
    uint16_t vendor_id;
    uint16_t product_id;
    uint32_t buttons;
    int16_t  lx;
    int16_t  ly;
    int16_t  rx;
    int16_t  ry;
    uint8_t  lt;
    uint8_t  rt;
    int16_t  deadzone;
    uint8_t  rumble_left;
    uint8_t  rumble_right;
} gamepad_state_t;

void gamepad_init(void);
int  gamepad_connect(int idx, uint16_t vid, uint16_t pid);
int  gamepad_parse_xinput(int idx, const uint8_t *report, size_t len);
int  gamepad_set_rumble(int idx, uint8_t left, uint8_t right, uint8_t out_pkt[8]);
const gamepad_state_t *gamepad_get(int idx);

#endif
