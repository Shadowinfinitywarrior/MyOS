#include "backlight.h"
#ifndef MYOS_HOST_TEST
#include "driver.h"
#endif

static backlight_state_t g_bl = { 800, 1000, 1 };

void backlight_init(uint32_t max_level) {
    g_bl.max_brightness = max_level ? max_level : 1000U;
    g_bl.current = (g_bl.max_brightness * 80U) / 100U;
    g_bl.enabled = 1;
#ifndef MYOS_HOST_TEST
    driver_register("backlight", "display", "ready", "ACPI/PWM Backlight Control");
#endif
}

int backlight_set(uint32_t level) {
    if (level > g_bl.max_brightness) level = g_bl.max_brightness;
    g_bl.current = level;
    g_bl.enabled = level > 0 ? 1U : 0U;
    return 0;
}

int backlight_set_percent(uint8_t percent) {
    if (percent > 100U) percent = 100U;
    uint32_t level = ((uint32_t)percent * g_bl.max_brightness) / 100U;
    return backlight_set(level);
}

uint32_t backlight_get(void) {
    return g_bl.current;
}

uint8_t backlight_get_percent(void) {
    if (g_bl.max_brightness == 0) return 0;
    return (uint8_t)((g_bl.current * 100U) / g_bl.max_brightness);
}
