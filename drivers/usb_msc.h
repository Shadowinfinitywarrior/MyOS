#ifndef USB_MSC_H
#define USB_MSC_H

#include "../include/types.h"

#define USB_MSC_CBW_SIG 0x43425355U /* "USBC" */
#define USB_MSC_CSW_SIG 0x53425355U /* "USBS" */

#define USB_MSC_DIR_OUT 0x00U
#define USB_MSC_DIR_IN  0x80U

#define USB_UAS_IU_COMMAND 0x01U
#define USB_UAS_IU_SENSE   0x03U
#define USB_UAS_IU_TASK    0x05U

#define SCSI_CMD_TEST_UNIT_READY 0x00U
#define SCSI_CMD_INQUIRY         0x12U
#define SCSI_CMD_READ_CAP10      0x25U
#define SCSI_CMD_READ10          0x28U
#define SCSI_CMD_WRITE10         0x2AU

typedef struct usb_msc_cbw {
    uint32_t dCBWSignature;
    uint32_t dCBWTag;
    uint32_t dCBWDataTransferLength;
    uint8_t  bmCBWFlags;
    uint8_t  bCBWLUN;
    uint8_t  bCBWCBLength;
    uint8_t  CBWCB[16];
} PACKED usb_msc_cbw_t;

typedef struct usb_msc_csw {
    uint32_t dCSWSignature;
    uint32_t dCSWTag;
    uint32_t dCSWDataResidue;
    uint8_t  bCSWStatus;
} PACKED usb_msc_csw_t;

typedef struct usb_uas_cmd_iu {
    uint8_t  iu_id;
    uint8_t  rsvd0;
    uint16_t tag;
    uint8_t  prio_attr;
    uint8_t  rsvd1;
    uint8_t  len_add_cdb;
    uint8_t  rsvd2;
    uint64_t lun;
    uint8_t  cdb[16];
} PACKED usb_uas_cmd_iu_t;

typedef struct usb_msc_dev {
    uint8_t  slot_id;
    uint8_t  ep_in;
    uint8_t  ep_out;
    uint8_t  uas_supported;
    uint8_t  present;
    uint32_t block_size;
    uint64_t block_count;
    uint32_t next_tag;
    char     vendor[9];
    char     product[17];
} usb_msc_dev_t;

void usb_msc_init(void);
int  usb_msc_build_cbw(usb_msc_cbw_t *cbw, uint32_t tag, uint32_t xfer_len,
                       uint8_t dir, uint8_t lun, const uint8_t *cdb, uint8_t cdb_len);
int  usb_msc_validate_csw(const usb_msc_csw_t *csw, uint32_t expected_tag);
int  usb_msc_build_uas_cmd(usb_uas_cmd_iu_t *iu, uint16_t tag, uint64_t lun,
                           const uint8_t *cdb, uint8_t cdb_len);
int  usb_msc_build_scsi_rw10(uint8_t cdb[10], int is_write, uint32_t lba, uint16_t blocks);
int  usb_msc_attach(uint8_t slot_id, uint8_t ep_in, uint8_t ep_out, uint8_t uas_supported);
int  usb_msc_count(void);

#endif
