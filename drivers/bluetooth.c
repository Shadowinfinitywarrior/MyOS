#include "bluetooth.h"
#include "../lib/string.h"
#ifndef MYOS_HOST_TEST
#include "driver.h"
#include "pci.h"
#endif

static uint8_t g_local_bdaddr[6] = {0x02, 0x11, 0x22, 0x33, 0x44, 0x55};
static bt_device_t g_bt_devs[BT_MAX_DEVICES];
static int g_bt_dev_count = 0;
static bt_l2cap_chan_t g_l2cap[BT_MAX_L2CAP_CHANNELS];
static uint16_t g_next_cid = 0x0040U;

void bt_init(void) {
    memset(g_bt_devs, 0, sizeof(g_bt_devs));
    memset(g_l2cap, 0, sizeof(g_l2cap));
    g_bt_dev_count = 0;
    g_next_cid = 0x0040U;
#ifndef MYOS_HOST_TEST
    pci_device_t dev;
    if (pci_find_by_class(0x0D, 0x11, &dev)) {
        driver_register("bluetooth", "net", "standby",
                        "Bluetooth controller detected (HCI transport pending)");
    } else {
        driver_register("bluetooth", "net", "none", "Bluetooth controller not attached");
    }
#endif
}

int bt_build_hci_cmd(uint16_t opcode, const void *params, uint8_t param_len,
                     uint8_t *out_buf, size_t cap) {
    if (!out_buf || cap < sizeof(bt_hci_cmd_hdr_t) + param_len) return -1;
    bt_hci_cmd_hdr_t *hdr = (bt_hci_cmd_hdr_t *)out_buf;
    hdr->opcode = opcode;
    hdr->param_len = param_len;
    if (param_len > 0 && params) {
        memcpy(out_buf + sizeof(bt_hci_cmd_hdr_t), params, param_len);
    }
    return (int)(sizeof(bt_hci_cmd_hdr_t) + param_len);
}

int bt_handle_hci_event(const uint8_t *evt, size_t len) {
    if (!evt || len < 2) return -1;
    uint8_t evt_code = evt[0];
    uint8_t plen = evt[1];
    if (len < (size_t)(2 + plen)) return -1;

    if (evt_code == BT_HCI_EVT_CMD_COMP && plen >= 10) {
        uint16_t opcode = (uint16_t)evt[3] | ((uint16_t)evt[4] << 8);
        if (opcode == BT_HCI_CMD_READ_BDADDR && evt[5] == 0 && plen >= 12) {
            memcpy(g_local_bdaddr, evt + 6, 6);
            return 0;
        }
    } else if (evt_code == BT_HCI_EVT_INQ_RESULT && plen >= 8) {
        if (g_bt_dev_count < BT_MAX_DEVICES) {
            bt_device_t *d = &g_bt_devs[g_bt_dev_count++];
            memset(d, 0, sizeof(*d));
            d->valid = 1;
            memcpy(d->bdaddr, evt + 3, 6);
            d->rssi = (plen >= 15) ? (int8_t)evt[16] : -60;
            strcpy(d->name, "BT-Device");
            return 0;
        }
    }
    return 0;
}

int bt_l2cap_open(uint16_t psm, uint16_t mtu) {
    for (int i = 0; i < BT_MAX_L2CAP_CHANNELS; i++) {
        if (!g_l2cap[i].open) {
            g_l2cap[i].open = 1;
            g_l2cap[i].psm = psm;
            g_l2cap[i].scid = g_next_cid++;
            g_l2cap[i].dcid = g_l2cap[i].scid;
            g_l2cap[i].mtu = mtu ? mtu : 672U;
            return g_l2cap[i].scid;
        }
    }
    return -1;
}

int bt_l2cap_close(uint16_t scid) {
    for (int i = 0; i < BT_MAX_L2CAP_CHANNELS; i++) {
        if (g_l2cap[i].open && g_l2cap[i].scid == scid) {
            memset(&g_l2cap[i], 0, sizeof(bt_l2cap_chan_t));
            return 0;
        }
    }
    return -1;
}

int bt_device_count(void) { return g_bt_dev_count; }
const bt_device_t *bt_get_device(int idx) {
    if (idx < 0 || idx >= g_bt_dev_count) return NULL;
    return &g_bt_devs[idx];
}
void bt_get_local_addr(uint8_t out[6]) {
    if (out) memcpy(out, g_local_bdaddr, 6);
}
