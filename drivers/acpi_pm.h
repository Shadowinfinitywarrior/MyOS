#ifndef ACPI_PM_H
#define ACPI_PM_H

#include "../include/types.h"

#define ACPI_BAT_DISCHARGING 1
#define ACPI_BAT_CHARGING    2
#define ACPI_BAT_CRITICAL    4

#define ACPI_EVT_POWER_BTN   1
#define ACPI_EVT_SLEEP_BTN   2
#define ACPI_EVT_LID_CLOSE   3
#define ACPI_EVT_LID_OPEN    4
#define ACPI_EVT_AC_CHANGE   5

typedef struct acpi_battery_info {
    uint8_t  present;
    uint8_t  ac_online;
    uint8_t  state;
    uint32_t design_capacity_mwh;
    uint32_t full_charge_mwh;
    uint32_t remaining_mwh;
    uint32_t present_rate_mw;
    uint32_t voltage_mv;
    uint8_t  percent;
} acpi_battery_info_t;

void acpi_pm_init(void);
void acpi_pm_update_battery(uint32_t full_mwh, uint32_t rem_mwh,
                            uint32_t rate_mw, uint32_t mv, uint8_t state, uint8_t ac_on);
void acpi_pm_set_lid(int open);
int  acpi_pm_is_lid_open(void);
void acpi_pm_push_event(uint8_t evt);
int  acpi_pm_pop_event(uint8_t *evt_out);
const acpi_battery_info_t *acpi_pm_get_battery(void);

#endif
