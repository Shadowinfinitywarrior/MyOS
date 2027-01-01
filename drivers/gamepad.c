#include "gamepad.h"
#include "../lib/string.h"
#ifndef MYOS_HOST_TEST
#include "driver.h"
#endif

static gamepad_state_t g_gamepads[GAMEPAD_MAX_CONTROLLERS];

static int16_t apply_deadzone(int16_t val, int16_t dz) {
    if (val > -dz && val < dz) return 0;
    return val;
}

void gamepad_init(void) {
    memset(g_gamepads, 0, sizeof(g_gamepads));
    for (int i = 0; i < GAMEPAD_MAX_CONTROLLERS; i++) {
        g_gamepads[i].deadzone = 4096;
    }
#ifndef MYOS_HOST_TEST
    int connected = 0;
    for (int i = 0; i < GAMEPAD_MAX_CONTROLLERS; i++) {
        if (g_gamepads[i].connected) connected++;
    }
    if (connected > 0) {
        driver_register("gamepad", "input", "ready", "USB/XInput Game Controller Driver");
    } else {
        driver_register("gamepad", "input", "none", "Game controller not attached");
    }
#endif
}

int gamepad_connect(int idx, uint16_t vid, uint16_t pid) {
    if (idx < 0 || idx >= GAMEPAD_MAX_CONTROLLERS) return -1;
    memset(&g_gamepads[idx], 0, sizeof(gamepad_state_t));
    g_gamepads[idx].connected = 1;
    g_gamepads[idx].vendor_id = vid;
    g_gamepads[idx].product_id = pid;
    g_gamepads[idx].deadzone = 4096;
    return 0;
}

int gamepad_parse_xinput(int idx, const uint8_t *report, size_t len) {
    if (idx < 0 || idx >= GAMEPAD_MAX_CONTROLLERS || !report || len < 14) return -1;
    gamepad_state_t *g = &g_gamepads[idx];
    if (!g->connected) return -1;
    uint16_t raw_btn = (uint16_t)report[2] | ((uint16_t)report[3] << 8);
    g->buttons = raw_btn;
    g->lt = report[4];
    g->rt = report[5];
    int16_t lx = (int16_t)((uint16_t)report[6] | ((uint16_t)report[7] << 8));
    int16_t ly = (int16_t)((uint16_t)report[8] | ((uint16_t)report[9] << 8));
    int16_t rx = (int16_t)((uint16_t)report[10] | ((uint16_t)report[11] << 8));
    int16_t ry = (int16_t)((uint16_t)report[12] | ((uint16_t)report[13] << 8));
    g->lx = apply_deadzone(lx, g->deadzone);
    g->ly = apply_deadzone(ly, g->deadzone);
    g->rx = apply_deadzone(rx, g->deadzone);
    g->ry = apply_deadzone(ry, g->deadzone);
    return 0;
}

int gamepad_set_rumble(int idx, uint8_t left, uint8_t right, uint8_t out_pkt[8]) {
    if (idx < 0 || idx >= GAMEPAD_MAX_CONTROLLERS || !g_gamepads[idx].connected) return -1;
    g_gamepads[idx].rumble_left = left;
    g_gamepads[idx].rumble_right = right;
    if (out_pkt) {
        memset(out_pkt, 0, 8);
        out_pkt[0] = 0x00;
        out_pkt[1] = 0x08;
        out_pkt[3] = left;
        out_pkt[4] = right;
    }
    return 0;
}

const gamepad_state_t *gamepad_get(int idx) {
    if (idx < 0 || idx >= GAMEPAD_MAX_CONTROLLERS) return NULL;
    return &g_gamepads[idx];
}
