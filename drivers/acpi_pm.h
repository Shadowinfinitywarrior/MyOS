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

#define ACPI_BIF_POWER_MW    0
#define ACPI_BIF_POWER_MA    1
#define ACPI_BAT_UNKNOWN     0xFFFFFFFFU

typedef struct acpi_pm_bif {
    uint32_t power_unit;           /* 0 = mW/mWh, 1 = mA/mAh */
    uint32_t design_capacity;
    uint32_t last_full_capacity;
    uint32_t battery_technology;
    uint32_t design_voltage;       /* mV */
    uint32_t design_capacity_warn;
    uint32_t design_capacity_low;
} acpi_pm_bif_t;

typedef struct acpi_pm_bst {
    uint32_t state;                /* bit0=discharging, bit1=charging, bit2=critical */
    uint32_t present_rate;
    uint32_t remaining_capacity;
    uint32_t present_voltage;      /* mV */
} acpi_pm_bst_t;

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
    uint8_t  data_valid;           /* 1 once real _BIF/_BST (or update) applied */
} acpi_battery_info_t;

void acpi_pm_init(void);
void acpi_pm_update_battery(uint32_t full_mwh, uint32_t rem_mwh,
                            uint32_t rate_mw, uint32_t mv, uint8_t state, uint8_t ac_on);
int  acpi_pm_apply_bif_bst(const acpi_pm_bif_t *bif, const acpi_pm_bst_t *bst,
                           uint8_t ac_on);
void acpi_pm_set_lid(int open);
int  acpi_pm_is_lid_open(void);
void acpi_pm_push_event(uint8_t evt);
int  acpi_pm_pop_event(uint8_t *evt_out);
const acpi_battery_info_t *acpi_pm_get_battery(void);

#endif
