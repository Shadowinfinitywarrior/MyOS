#include "sysfs.h"
#include "ramfs.h"
#include "../kernel/heap.h"
#include "../kernel/acpi.h"
#include "../kernel/power_net.h"
#include "../net/net.h"
#include "../net/ip.h"
#include "../lib/printf.h"
#include "../lib/string.h"
#pragma GCC diagnostic ignored "-Wint-to-pointer-cast"
#pragma GCC diagnostic ignored "-Wpointer-to-int-cast"

/* sysfs - Linux-style /sys/class/{power_supply,net} live virtual files. */

#define SYSFS_BUF_CAP 256

typedef int (*sysfs_gen_t)(char *buf, size_t cap);

static int sysfs_dyn_read(vfs_node_t *node, uint64_t offset, uint32_t size, void *buf) {
    if (!node) return -1;
    ramfs_node_t *rn = (ramfs_node_t *)node;
    sysfs_gen_t gen = (sysfs_gen_t)(uintptr_t)node->private_data;
    if (!gen || !rn->data || !rn->capacity) return -1;
    int len = gen((char *)rn->data, (size_t)rn->capacity);
    if (len < 0) len = 0;
    rn->size = (uint64_t)len;
    rn->vfs.length = rn->size;
    return ramfs_read(node, offset, size, buf);
}

static vfs_node_t *sysfs_add_file(vfs_node_t *dir, const char *name, sysfs_gen_t gen) {
    vfs_node_t *f = ramfs_create_file(dir, name);
    if (!f) return NULL;
    ramfs_node_t *rn = (ramfs_node_t *)f;
    rn->data = (uint8_t *)kmalloc_tagged(SYSFS_BUF_CAP, HEAP_TAG_PROCFS);
    if (!rn->data) return NULL;
    rn->capacity = SYSFS_BUF_CAP;
    rn->size = 0;
    f->private_data = (void *)(uintptr_t)gen;
    f->read = sysfs_dyn_read;
    return f;
}

static int gen_ac_type(char *buf, size_t cap) {
    return ksprintf(buf, cap, "Mains\n");
}

static int gen_ac_online(char *buf, size_t cap) {
    power_state_t ps;
    power_get_state(&ps);
    int online = (!acpi_has_battery() || ps.is_charging) ? 1 : 0;
    return ksprintf(buf, cap, "%d\n", online);
}

static int gen_bat_present(char *buf, size_t cap) {
    return ksprintf(buf, cap, "%d\n", acpi_has_battery() ? 1 : 0);
}

static int gen_bat_status(char *buf, size_t cap) {
    power_state_t ps;
    power_get_state(&ps);
    if (!acpi_has_battery()) return ksprintf(buf, cap, "Unknown\n");
    return ksprintf(buf, cap, "%s\n", ps.is_charging ? "Charging" : "Discharging");
}

static int gen_bat_capacity(char *buf, size_t cap) {
    power_state_t ps;
    power_get_state(&ps);
    return ksprintf(buf, cap, "%u\n", (unsigned)ps.battery_percent);
}

static int gen_bat_voltage(char *buf, size_t cap) {
    power_state_t ps;
    power_get_state(&ps);
    return ksprintf(buf, cap, "%lu\n", (unsigned long)ps.voltage_mv * 1000UL);
}

static int gen_net_operstate(char *buf, size_t cap) {
    net_stats_t st;
    net_get_stats(&st);
    return ksprintf(buf, cap, "%s\n", (st.driver_ready && st.link_enabled) ? "up" : "down");
}

static int gen_net_driver(char *buf, size_t cap) {
    net_stats_t st;
    net_get_stats(&st);
    return ksprintf(buf, cap, "%s\n", st.driver_name[0] ? st.driver_name : "none");
}

static int gen_net_speed(char *buf, size_t cap) {
    net_stats_t st;
    net_get_stats(&st);
    return ksprintf(buf, cap, "%d\n", (st.driver_ready && st.link_enabled) ? 1000 : 0);
}

static int gen_net_ip(char *buf, size_t cap) {
    uint32_t ip = ip_get_my_ip();
    return ksprintf(buf, cap, "%u.%u.%u.%u\n",
                    (ip >> 24) & 0xFF, (ip >> 16) & 0xFF,
                    (ip >> 8) & 0xFF, ip & 0xFF);
}

static int gen_net_rx_packets(char *buf, size_t cap) {
    net_stats_t st;
    net_get_stats(&st);
    return ksprintf(buf, cap, "%llu\n", (unsigned long long)st.rx_packets);
}

static int gen_net_tx_packets(char *buf, size_t cap) {
    net_stats_t st;
    net_get_stats(&st);
    return ksprintf(buf, cap, "%llu\n", (unsigned long long)st.tx_packets);
}

static int gen_net_rx_bytes(char *buf, size_t cap) {
    net_stats_t st;
    net_get_stats(&st);
    return ksprintf(buf, cap, "%llu\n", (unsigned long long)st.rx_bytes);
}

static int gen_net_tx_bytes(char *buf, size_t cap) {
    net_stats_t st;
    net_get_stats(&st);
    return ksprintf(buf, cap, "%llu\n", (unsigned long long)st.tx_bytes);
}

vfs_node_t *sysfs_init(vfs_node_t *root) {
    if (!root) return NULL;
    vfs_node_t *sys = ramfs_create_dir(root, "sys");
    if (!sys) return NULL;
    vfs_node_t *cls = ramfs_create_dir(sys, "class");
    if (!cls) return sys;

    vfs_node_t *ps = ramfs_create_dir(cls, "power_supply");
    if (ps) {
        vfs_node_t *ac = ramfs_create_dir(ps, "AC");
        if (ac) {
            sysfs_add_file(ac, "type", gen_ac_type);
            sysfs_add_file(ac, "online", gen_ac_online);
        }
        if (acpi_has_battery()) {
            vfs_node_t *bat0 = ramfs_create_dir(ps, "BAT0");
            if (bat0) {
                sysfs_add_file(bat0, "present", gen_bat_present);
                sysfs_add_file(bat0, "status", gen_bat_status);
                sysfs_add_file(bat0, "capacity", gen_bat_capacity);
                sysfs_add_file(bat0, "voltage_now", gen_bat_voltage);
            }
        }
    }

    vfs_node_t *net = ramfs_create_dir(cls, "net");
    if (net) {
        vfs_node_t *eth0 = ramfs_create_dir(net, "eth0");
        if (eth0) {
            sysfs_add_file(eth0, "operstate", gen_net_operstate);
            sysfs_add_file(eth0, "driver", gen_net_driver);
            sysfs_add_file(eth0, "speed", gen_net_speed);
            sysfs_add_file(eth0, "ip_address", gen_net_ip);
            vfs_node_t *stats = ramfs_create_dir(eth0, "statistics");
            if (stats) {
                sysfs_add_file(stats, "rx_packets", gen_net_rx_packets);
                sysfs_add_file(stats, "tx_packets", gen_net_tx_packets);
                sysfs_add_file(stats, "rx_bytes", gen_net_rx_bytes);
                sysfs_add_file(stats, "tx_bytes", gen_net_tx_bytes);
            }
        }
    }

    kprintf("[SYSFS] mounted /sys (power_supply, net)\n");
    return sys;
}
