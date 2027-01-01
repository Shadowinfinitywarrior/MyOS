#include "acpi_pm.h"
#include "../lib/string.h"
#ifndef MYOS_HOST_TEST
#include "driver.h"
#include "../kernel/acpi.h"
#endif

#define ACPI_EVT_QUEUE_CAP 16

static acpi_battery_info_t g_bat;
static int g_lid_open = 1;
static uint8_t g_evt_q[ACPI_EVT_QUEUE_CAP];
static int g_evt_head = 0;
static int g_evt_tail = 0;

int acpi_pm_poll_aml_battery(void) {
#ifndef MYOS_HOST_TEST
    if (!acpi_is_present() || !acpi_has_battery()) return -1;

    uint8_t ac_on = g_bat.ac_online;
    if (acpi_has_ac_adapter()) {
        uint64_t psr = 0;
        if (acpi_aml_eval_int("_PSR", &psr) == 0)
            ac_on = (psr != 0ULL) ? 1U : 0U;
    }

    uint32_t bif_vals[9];
    int bif_count = 0;
    if (acpi_aml_eval_pkg_ints("_BIF", bif_vals, 9, &bif_count) != 0 ||
        bif_count < 5) {
        return -1;
    }

    uint32_t bst_vals[4];
    int bst_count = 0;
    if (acpi_aml_eval_pkg_ints("_BST", bst_vals, 4, &bst_count) != 0 ||
        bst_count < 4) {
        return -1;
    }

    acpi_pm_bif_t bif;
    memset(&bif, 0, sizeof(bif));
    bif.power_unit           = bif_vals[0];
    bif.design_capacity      = bif_vals[1];
    bif.last_full_capacity   = bif_vals[2];
    bif.battery_technology   = bif_vals[3];
    bif.design_voltage       = bif_vals[4];
    bif.design_capacity_warn = (bif_count > 5) ? bif_vals[5] : 0U;
    bif.design_capacity_low  = (bif_count > 6) ? bif_vals[6] : 0U;

    acpi_pm_bst_t bst;
    bst.state              = bst_vals[0];
    bst.present_rate       = bst_vals[1];
    bst.remaining_capacity = bst_vals[2];
    bst.present_voltage    = bst_vals[3];

    return acpi_pm_apply_bif_bst(&bif, &bst, ac_on);
#else
    return -1;
#endif
}

void acpi_pm_init(void) {
    memset(&g_bat, 0, sizeof(g_bat));
    g_bat.ac_online = 1;
    g_bat.data_valid = 0;
    g_lid_open = 1;
    g_evt_head = 0;
    g_evt_tail = 0;
#ifndef MYOS_HOST_TEST
    bool has_batt = acpi_is_present() && acpi_has_battery();
    g_bat.present = has_batt ? 1U : 0U;
    if (acpi_is_present() && acpi_has_ac_adapter()) {
        uint64_t psr = 1;
        if (acpi_aml_eval_int("_PSR", &psr) == 0)
            g_bat.ac_online = (psr != 0ULL) ? 1U : 0U;
        else
            g_bat.ac_online = 1U;
    }
    if (has_batt) {
        if (acpi_pm_poll_aml_battery() == 0) {
            driver_register("acpi_pm", "power", "ready",
                            "ACPI battery active (_BIF/_BST)");
        } else {
            driver_register("acpi_pm", "power", "ready",
                            "ACPI battery detected (awaiting _BIF/_BST)");
        }
    } else {
        driver_register("acpi_pm", "power", "unavailable",
                        "No Batt (PNP0C0A absent)");
    }
#endif
}

static uint8_t acpi_pm_calc_pct(uint32_t rem, uint32_t full) {
    if (full == 0U) return 0U;
    if (rem >= full) return 100U;
    uint64_t pct = ((uint64_t)rem * 100ULL) / (uint64_t)full;
    if (pct > 100ULL) pct = 100ULL;
    return (uint8_t)pct;
}

static uint32_t acpi_pm_to_mw(uint32_t raw, uint32_t power_unit, uint32_t mv) {
    if (raw == ACPI_BAT_UNKNOWN) return 0U;
    if (power_unit == ACPI_BIF_POWER_MA) {
        if (mv == 0U || mv == ACPI_BAT_UNKNOWN) return 0U;
        return (uint32_t)(((uint64_t)raw * (uint64_t)mv) / 1000ULL);
    }
    return raw;
}

void acpi_pm_update_battery(uint32_t full_mwh, uint32_t rem_mwh,
                            uint32_t rate_mw, uint32_t mv, uint8_t state, uint8_t ac_on) {
    uint8_t new_ac = ac_on ? 1U : 0U;
    if (g_bat.data_valid && new_ac != g_bat.ac_online)
        acpi_pm_push_event(ACPI_EVT_AC_CHANGE);
    g_bat.present = 1U;
    g_bat.full_charge_mwh = full_mwh;
    g_bat.remaining_mwh = (full_mwh > 0U && rem_mwh > full_mwh) ? full_mwh : rem_mwh;
    g_bat.present_rate_mw = rate_mw;
    g_bat.voltage_mv = mv;
    g_bat.state = state;
    g_bat.ac_online = new_ac;
    g_bat.percent = acpi_pm_calc_pct(g_bat.remaining_mwh, full_mwh);
    g_bat.data_valid = (full_mwh > 0U) ? 1U : 0U;
}

int acpi_pm_apply_bif_bst(const acpi_pm_bif_t *bif, const acpi_pm_bst_t *bst,
                          uint8_t ac_on) {
    if (!bif || !bst) return -1;

    uint32_t mv = (bst->present_voltage != 0U && bst->present_voltage != ACPI_BAT_UNKNOWN)
                      ? bst->present_voltage
                      : ((bif->design_voltage != ACPI_BAT_UNKNOWN) ? bif->design_voltage : 0U);
    uint32_t design_mwh = acpi_pm_to_mw(bif->design_capacity, bif->power_unit, mv);
    uint32_t full_mwh = acpi_pm_to_mw(bif->last_full_capacity, bif->power_unit, mv);
    uint32_t rem_mwh = acpi_pm_to_mw(bst->remaining_capacity, bif->power_unit, mv);
    uint32_t rate_mw = acpi_pm_to_mw(bst->present_rate, bif->power_unit, mv);

    uint8_t state = (uint8_t)(bst->state & (ACPI_BAT_DISCHARGING |
                                            ACPI_BAT_CHARGING |
                                            ACPI_BAT_CRITICAL));
    uint8_t new_ac = (ac_on || (state & ACPI_BAT_CHARGING)) ? 1U : 0U;
    if (g_bat.data_valid && new_ac != g_bat.ac_online)
        acpi_pm_push_event(ACPI_EVT_AC_CHANGE);

    g_bat.present = 1U;
    g_bat.design_capacity_mwh = design_mwh;
    g_bat.full_charge_mwh = full_mwh;
    if (full_mwh > 0U && rem_mwh > full_mwh) rem_mwh = full_mwh;
    g_bat.remaining_mwh = rem_mwh;
    g_bat.present_rate_mw = rate_mw;
    g_bat.voltage_mv = mv;
    g_bat.state = state;
    g_bat.ac_online = new_ac;

    /* Compute percentage directly from raw _BST/_BIF when power_unit is mA
     * and voltage is unavailable, while guarding against divide-by-zero. */
    if (bif->last_full_capacity != 0U &&
        bif->last_full_capacity != ACPI_BAT_UNKNOWN &&
        bst->remaining_capacity != ACPI_BAT_UNKNOWN) {
        g_bat.percent = acpi_pm_calc_pct(bst->remaining_capacity,
                                         bif->last_full_capacity);
        g_bat.data_valid = 1U;
    } else {
        g_bat.percent = 0U;
        g_bat.data_valid = 0U;
        return -1;
    }
    return 0;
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
