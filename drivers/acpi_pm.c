#include "acpi_pm.h"
#include "../lib/string.h"
#ifndef MYOS_HOST_TEST
#include "driver.h"
#endif

#define ACPI_EVT_QUEUE_CAP 16

static acpi_battery_info_t g_bat;
static int g_lid_open = 1;
static uint8_t g_evt_q[ACPI_EVT_QUEUE_CAP];
static int g_evt_head = 0;
static int g_evt_tail = 0;

void acpi_pm_init(void) {
    memset(&g_bat, 0, sizeof(g_bat));
    g_bat.present = 1;
    g_bat.ac_online = 1;
    g_bat.design_capacity_mwh = 50000;
    g_bat.full_charge_mwh = 48000;
    g_bat.remaining_mwh = 48000;
    g_bat.voltage_mv = 11400;
    g_bat.percent = 100;
    g_lid_open = 1;
    g_evt_head = 0;
    g_evt_tail = 0;
#ifndef MYOS_HOST_TEST
    driver_register("acpi_pm", "power", "ready", "ACPI Battery, Lid & Power Button Driver");
#endif
}

void acpi_pm_update_battery(uint32_t full_mwh, uint32_t rem_mwh,
                            uint32_t rate_mw, uint32_t mv, uint8_t state, uint8_t ac_on) {
    g_bat.present = 1;
    g_bat.full_charge_mwh = full_mwh;
    g_bat.remaining_mwh = rem_mwh > full_mwh ? full_mwh : rem_mwh;
    g_bat.present_rate_mw = rate_mw;
    g_bat.voltage_mv = mv;
    g_bat.state = state;
    g_bat.ac_online = ac_on ? 1U : 0U;
    g_bat.percent = full_mwh ? (uint8_t)((g_bat.remaining_mwh * 100U) / full_mwh) : 0;
}

void acpi_pm_push_event(uint8_t evt) {
    int next = (g_evt_tail + 1) % ACPI_EVT_QUEUE_CAP;
    if (next == g_evt_head) return;
    g_evt_q[g_evt_tail] = evt;
    g_evt_tail = next;
}

int acpi_pm_pop_event(uint8_t *evt_out) {
    if (g_evt_head == g_evt_tail) return -1;
    if (evt_out) *evt_out = g_evt_q[g_evt_head];
    g_evt_head = (g_evt_head + 1) % ACPI_EVT_QUEUE_CAP;
    return 0;
}

void acpi_pm_set_lid(int open) {
    int new_open = open ? 1 : 0;
    if (new_open != g_lid_open) {
        g_lid_open = new_open;
        acpi_pm_push_event(new_open ? ACPI_EVT_LID_OPEN : ACPI_EVT_LID_CLOSE);
    }
}

int acpi_pm_is_lid_open(void) { return g_lid_open; }
const acpi_battery_info_t *acpi_pm_get_battery(void) { return &g_bat; }
