#ifndef BACKLIGHT_H
#define BACKLIGHT_H

#include "../include/types.h"

typedef struct backlight_state {
    uint32_t current;
    uint32_t max_brightness;
    uint8_t  enabled;
} backlight_state_t;

void     backlight_init(uint32_t max_level);
int      backlight_set(uint32_t level);
int      backlight_set_percent(uint8_t percent);
uint32_t backlight_get(void);
uint8_t  backlight_get_percent(void);

#endif
