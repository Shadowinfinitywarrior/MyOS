#include "thermal.h"
#include "../lib/string.h"
#ifndef MYOS_HOST_TEST
#include "driver.h"
#endif

static thermal_zone_t g_zones[THERMAL_MAX_ZONES];
static int g_zone_count = 0;
static fan_device_t g_fans[THERMAL_MAX_FANS];

void thermal_init(void) {
    memset(g_zones, 0, sizeof(g_zones));
    memset(g_fans, 0, sizeof(g_fans));
    g_zone_count = 0;
    thermal_add_zone("cpu_pkg", 85000, 105000);
    g_fans[0].valid = 1;
    g_fans[0].pwm_pct = 30;
    g_fans[0].rpm = 1200;
#ifndef MYOS_HOST_TEST
    driver_register("thermal", "platform", "ready", "CPU/ACPI Thermal Sensors & PWM Fan Control");
#endif
}

int thermal_add_zone(const char *name, int32_t passive_mc, int32_t critical_mc) {
    if (!name || g_zone_count >= THERMAL_MAX_ZONES) return -1;
    int idx = g_zone_count++;
    thermal_zone_t *z = &g_zones[idx];
    z->valid = 1;
    strncpy(z->name, name, sizeof(z->name) - 1);
    z->name[sizeof(z->name) - 1] = '\0';
    z->temp_mc = 45000;
    z->passive_mc = passive_mc;
    z->critical_mc = critical_mc;
    return idx;
}

int thermal_update_temp(int zone_idx, int32_t temp_mc) {
    if (zone_idx < 0 || zone_idx >= g_zone_count) return -1;
    thermal_zone_t *z = &g_zones[zone_idx];
    z->temp_mc = temp_mc;
    z->throttled = (temp_mc >= z->passive_mc) ? 1U : 0U;
    z->critical_tripped = (temp_mc >= z->critical_mc) ? 1U : 0U;
    if (zone_idx == 0) {
        if (temp_mc >= z->passive_mc) thermal_set_fan_pwm(0, 100);
        else if (temp_mc >= 65000) thermal_set_fan_pwm(0, 65);
        else thermal_set_fan_pwm(0, 30);
    }
    return 0;
}

int thermal_set_fan_pwm(int fan_idx, uint8_t pwm_pct) {
    if (fan_idx < 0 || fan_idx >= THERMAL_MAX_FANS) return -1;
    if (pwm_pct > 100U) pwm_pct = 100U;
    g_fans[fan_idx].valid = 1;
    g_fans[fan_idx].pwm_pct = pwm_pct;
    g_fans[fan_idx].rpm = (uint32_t)pwm_pct * 40U;
    return 0;
}

const thermal_zone_t *thermal_get_zone(int idx) {
    if (idx < 0 || idx >= g_zone_count) return NULL;
    return &g_zones[idx];
}

const fan_device_t *thermal_get_fan(int idx) {
    if (idx < 0 || idx >= THERMAL_MAX_FANS) return NULL;
    return &g_fans[idx];
}
