#include "power_net.h"
#include "timer.h"
#include "acpi.h"
#include "../lib/string.h"
#include "../lib/printf.h"
#include "../drivers/driver.h"
#include "../drivers/pci.h"
#include "../drivers/acpi_pm.h"
#include "../net/net.h"
#include "../net/ip.h"

static power_state_t sys_power = {
    .is_charging = true,
    .is_standby = false,
    .battery_percent = 0,
    .voltage_mv = 0,
    .status_str = "AC Power Online (No Batt)"
};

/* Consult acpi_pm live _BIF/_BST readings when a battery is present; keep
 * reporting No Batt truthfully when PNP0C0A is absent (e.g. QEMU desktop/VM). */
static void power_update(void) {
    const acpi_battery_info_t *bat = acpi_pm_get_battery();
    if (bat && bat->present && bat->data_valid) {
        uint32_t pct = bat->percent > 100U ? 100U : bat->percent;
        sys_power.battery_percent = pct;
        sys_power.voltage_mv = bat->voltage_mv;
        sys_power.is_charging = (bat->ac_online != 0U) ||
                                ((bat->state & ACPI_BAT_CHARGING) != 0U);
        if (bat->state & ACPI_BAT_CRITICAL) {
            strcpy(sys_power.status_str, "Battery Critical");
        } else if (bat->state & ACPI_BAT_CHARGING) {
            strcpy(sys_power.status_str, "AC Power (Charging)");
        } else if (bat->ac_online && pct >= 100U) {
            strcpy(sys_power.status_str, "AC Power (Full)");
        } else if (bat->ac_online) {
            strcpy(sys_power.status_str, "AC Power Online");
        } else {
            strcpy(sys_power.status_str, "Discharging (On Battery)");
        }
    } else if (bat && bat->present) {
        sys_power.battery_percent = 0;
        sys_power.voltage_mv = 0;
        sys_power.is_charging = (bat->ac_online != 0U);
        strcpy(sys_power.status_str, "ACPI Battery (awaiting _BIF/_BST)");
    } else {
        sys_power.battery_percent = 0;
        sys_power.voltage_mv = 0;
        sys_power.is_charging = true;
        strcpy(sys_power.status_str, "AC Power Online (No Batt)");
    }
}

static net_state_t sys_net = {
    .eth_connected = true,
    .eth_ip = "10.0.2.15",
    .eth_speed = "1000 Mbps",

    .wifi_enabled = false,
    .wifi_connected = false,
    .wifi_ssid = "No Wi-Fi Driver",
    .wifi_signal_pct = 0,
    .wifi_dbm = -100,

    .bt_enabled = false,
    .bt_device = "No Bluetooth Driver",
    .bt_paired_count = 0
};

void power_net_init(void) {
    driver_register("battery", "power", "unavailable", "No ACPI Battery Driver Implemented");
    driver_register("wlan0", "network", "unavailable", "No Wi-Fi Driver Implemented");
    driver_register("bt0", "bluetooth", "unavailable", "No Bluetooth Driver Implemented");
    kprintf("[POWER/NET] Subsystems initialized: No Battery (ACPI _BST/_BIF missing), No Wi-Fi, No Bluetooth\n");
}

void power_get_state(power_state_t *out) {
    if (!out) return;
    power_update();
    *out = sys_power;
}

void power_set_charging(bool charging) {
    (void)charging;
    /* No battery to charge */
    sys_power.is_charging = false;
}

void power_toggle_charging(void) {
    /* No battery to charge */
}

void power_set_standby(bool standby) {
    sys_power.is_standby = standby;
}

void power_toggle_standby(void) {
    power_set_standby(!sys_power.is_standby);
}

static void net_update(void) {
    net_stats_t st;
    net_get_stats(&st);
    sys_net.eth_connected = st.driver_ready && st.link_enabled;
    uint32_t ip = ip_get_my_ip();
    if (ip != 0) {
        snprintf(sys_net.eth_ip, sizeof(sys_net.eth_ip), "%u.%u.%u.%u",
                 (ip >> 24) & 0xFF, (ip >> 16) & 0xFF,
                 (ip >> 8) & 0xFF, ip & 0xFF);
    } else {
        strcpy(sys_net.eth_ip, "0.0.0.0");
    }
    if (st.driver_ready && st.driver_name[0]) {
        snprintf(sys_net.eth_speed, sizeof(sys_net.eth_speed), "%s (1000 Mbps)", st.driver_name);
    } else {
        strcpy(sys_net.eth_speed, "No NIC Driver");
    }

    /* No Wi-Fi driver - keep disabled */
    sys_net.wifi_enabled = false;
    sys_net.wifi_connected = false;
    sys_net.wifi_signal_pct = 0;
    sys_net.wifi_dbm = -100;
}

void net_get_state(net_state_t *out) {
    if (!out) return;
    net_update();
    *out = sys_net;
}

void net_toggle_wifi(void) {
    /* No Wi-Fi driver - toggle does nothing */
    sys_net.wifi_enabled = false;
    sys_net.wifi_connected = false;
}

void net_toggle_bt(void) {
    /* No Bluetooth driver - toggle does nothing */
    sys_net.bt_enabled = false;
}

void net_toggle_eth(void) {
    net_set_link_enabled(!net_is_link_enabled());
    net_update();
}