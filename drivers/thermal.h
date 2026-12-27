#ifndef THERMAL_H
#define THERMAL_H

#include "../include/types.h"

#define THERMAL_MAX_ZONES 4
#define THERMAL_MAX_FANS  4

typedef struct thermal_zone {
    uint8_t valid;
    char    name[16];
    int32_t temp_mc;       /* milli-Celsius */
    int32_t passive_mc;    /* throttle trip */
    int32_t critical_mc;   /* shutdown trip */
    uint8_t throttled;
    uint8_t critical_tripped;
} thermal_zone_t;

typedef struct fan_device {
    uint8_t  valid;
    uint8_t  pwm_pct;
    uint32_t rpm;
} fan_device_t;

void     thermal_init(void);
int      thermal_add_zone(const char *name, int32_t passive_mc, int32_t critical_mc);
int      thermal_update_temp(int zone_idx, int32_t temp_mc);
int      thermal_set_fan_pwm(int fan_idx, uint8_t pwm_pct);
const thermal_zone_t *thermal_get_zone(int idx);
const fan_device_t   *thermal_get_fan(int idx);

#endif
