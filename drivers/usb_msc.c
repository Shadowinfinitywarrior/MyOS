#include "usb_msc.h"
#include "../lib/string.h"
#ifndef MYOS_HOST_TEST
#include "driver.h"
#include "../lib/printf.h"
#endif

#define USB_MSC_MAX_DEVS 8

static usb_msc_dev_t g_msc_devs[USB_MSC_MAX_DEVS];
static int g_msc_count = 0;

void usb_msc_init(void) {
#ifdef MYOS_HOST_TEST
    memset(g_msc_devs, 0, sizeof(g_msc_devs));
    g_msc_count = 0;
#else
    if (g_msc_count == 0) {
        memset(g_msc_devs, 0, sizeof(g_msc_devs));
        driver_register("usb_msc", "storage", "none", "USB Mass Storage device not attached");
    } else {
        driver_register("usb_msc", "storage", "ready", "USB Mass Storage (BOT & UAS) Driver");
    }
#endif
}

int usb_msc_build_cbw(usb_msc_cbw_t *cbw, uint32_t tag, uint32_t xfer_len,
                      uint8_t dir, uint8_t lun, const uint8_t *cdb, uint8_t cdb_len) {
    if (!cbw || !cdb || cdb_len == 0 || cdb_len > 16) return -1;
    memset(cbw, 0, sizeof(*cbw));
    cbw->dCBWSignature = USB_MSC_CBW_SIG;
    cbw->dCBWTag = tag;
    cbw->dCBWDataTransferLength = xfer_len;
    cbw->bmCBWFlags = dir;
    cbw->bCBWLUN = (uint8_t)(lun & 0x0FU);
    cbw->bCBWCBLength = cdb_len;
    memcpy(cbw->CBWCB, cdb, cdb_len);
    return 0;
}

int usb_msc_validate_csw(const usb_msc_csw_t *csw, uint32_t expected_tag) {
    if (!csw) return -1;
    if (csw->dCSWSignature != USB_MSC_CSW_SIG) return -1;
    if (csw->dCSWTag != expected_tag) return -1;
    return csw->bCSWStatus == 0 ? 0 : -1;
}

int usb_msc_build_uas_cmd(usb_uas_cmd_iu_t *iu, uint16_t tag, uint64_t lun,
                          const uint8_t *cdb, uint8_t cdb_len) {
    if (!iu || !cdb || cdb_len == 0 || cdb_len > 16) return -1;
    memset(iu, 0, sizeof(*iu));
    iu->iu_id = USB_UAS_IU_COMMAND;
    iu->tag = (uint16_t)((tag >> 8) | (tag << 8));
    iu->lun = lun;
    memcpy(iu->cdb, cdb, cdb_len);
    return 0;
}

int usb_msc_build_scsi_rw10(uint8_t cdb[10], int is_write, uint32_t lba, uint16_t blocks) {
    if (!cdb || blocks == 0) return -1;
    memset(cdb, 0, 10);
    cdb[0] = is_write ? SCSI_CMD_WRITE10 : SCSI_CMD_READ10;
    cdb[2] = (uint8_t)((lba >> 24) & 0xFFU);
    cdb[3] = (uint8_t)((lba >> 16) & 0xFFU);
    cdb[4] = (uint8_t)((lba >> 8) & 0xFFU);
    cdb[5] = (uint8_t)(lba & 0xFFU);
    cdb[7] = (uint8_t)((blocks >> 8) & 0xFFU);
    cdb[8] = (uint8_t)(blocks & 0xFFU);
    return 0;
}

int usb_msc_attach(uint8_t slot_id, uint8_t ep_in, uint8_t ep_out, uint8_t uas_supported) {
    if (g_msc_count >= USB_MSC_MAX_DEVS) return -1;
    int idx = g_msc_count++;
    usb_msc_dev_t *d = &g_msc_devs[idx];
    memset(d, 0, sizeof(*d));
    d->slot_id = slot_id;
    d->ep_in = ep_in;
    d->ep_out = ep_out;
    d->uas_supported = uas_supported ? 1U : 0U;
    d->present = 1;
    d->block_size = 512;
    d->next_tag = 1;
#ifndef MYOS_HOST_TEST
    driver_register("usb_msc", "storage", "ready", "USB Mass Storage (BOT & UAS) Driver");
#endif
    return idx;
}

int usb_msc_count(void) {
    return g_msc_count;
}

int usb_msc_self_test(void) {
    uint8_t cdb[10];
    if (usb_msc_build_scsi_rw10(cdb, 0, 128, 4) != 0) return -1;
    if (cdb[0] != SCSI_CMD_READ10 || cdb[5] != 128 || cdb[8] != 4) return -1;

    usb_msc_cbw_t cbw;
    if (usb_msc_build_cbw(&cbw, 0x12345678u, 2048, 0x80, 0, cdb, 10) != 0) return -1;
    if (cbw.dCBWSignature != USB_MSC_CBW_SIG || cbw.dCBWTag != 0x12345678u) return -1;

    usb_msc_csw_t csw;
    memset(&csw, 0, sizeof(csw));
    csw.dCSWSignature = USB_MSC_CSW_SIG;
    csw.dCSWTag = 0x12345678u;
    csw.bCSWStatus = 0;
    if (usb_msc_validate_csw(&csw, 0x12345678u) != 0) return -1;
    if (usb_msc_validate_csw(&csw, 0xDEADBEEFu) == 0) return -1;
    csw.bCSWStatus = 1;
    if (usb_msc_validate_csw(&csw, 0x12345678u) == 0) return -1;
    return 0;
}
