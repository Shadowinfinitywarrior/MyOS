#ifndef BLUETOOTH_H
#define BLUETOOTH_H

#include "../include/types.h"

#define BT_HCI_CMD_RESET       0x0C03U
#define BT_HCI_CMD_READ_BDADDR 0x1009U
#define BT_HCI_CMD_INQUIRY     0x0401U
#define BT_HCI_EVT_CMD_COMP    0x0EU
#define BT_HCI_EVT_INQ_RESULT  0x02U

#define BT_MAX_DEVICES         16
#define BT_MAX_L2CAP_CHANNELS  8

typedef struct bt_hci_cmd_hdr {
    uint16_t opcode;
    uint8_t  param_len;
} PACKED bt_hci_cmd_hdr_t;

typedef struct bt_device {
    uint8_t valid;
    uint8_t bdaddr[6];
    int8_t  rssi;
    char    name[32];
} bt_device_t;

typedef struct bt_l2cap_chan {
    uint8_t  open;
    uint16_t psm;
    uint16_t scid;
    uint16_t dcid;
    uint16_t mtu;
} bt_l2cap_chan_t;

void     bt_init(void);
int      bt_build_hci_cmd(uint16_t opcode, const void *params, uint8_t param_len,
                          uint8_t *out_buf, size_t cap);
int      bt_handle_hci_event(const uint8_t *evt, size_t len);
int      bt_l2cap_open(uint16_t psm, uint16_t mtu);
int      bt_l2cap_close(uint16_t scid);
int      bt_device_count(void);
const bt_device_t *bt_get_device(int idx);
void     bt_get_local_addr(uint8_t out[6]);

#endif
