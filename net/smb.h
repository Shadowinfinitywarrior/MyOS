#ifndef SMB_H
#define SMB_H

#include "../include/types.h"

#define SMB2_MAGIC        0x424D53FEU /* "\xFESMB" little-endian */
#define SMB2_PORT         445U

#define SMB2_CMD_NEGOTIATE    0x0000U
#define SMB2_CMD_SESSION_SETUP 0x0001U
#define SMB2_CMD_LOGOFF       0x0002U
#define SMB2_CMD_TREE_CONNECT 0x0003U
#define SMB2_CMD_TREE_DISCONN 0x0004U
#define SMB2_CMD_CREATE       0x0005U
#define SMB2_CMD_CLOSE        0x0006U
#define SMB2_CMD_READ         0x0008U
#define SMB2_CMD_WRITE        0x0009U
#define SMB2_CMD_QUERY_DIR    0x000EU

typedef struct smb2_header {
    uint32_t protocol_id;
    uint16_t struct_size;
    uint16_t credit_charge;
    uint32_t status;
    uint16_t command;
    uint16_t credits;
    uint32_t flags;
    uint32_t next_command;
    uint64_t message_id;
    uint32_t reserved;
    uint32_t tree_id;
    uint64_t session_id;
    uint8_t  signature[16];
} PACKED smb2_header_t;

typedef struct smb_client {
    uint64_t session_id;
    uint32_t tree_id;
    uint64_t next_msg_id;
    uint16_t dialect;
    uint8_t  connected;
    char     share_path[64];
} smb_client_t;

void smb_init(smb_client_t *cli);
int  smb_build_header(smb_client_t *cli, uint16_t cmd, smb2_header_t *hdr);
int  smb_build_negotiate(smb_client_t *cli, uint8_t *buf, size_t cap);
int  smb_build_tree_connect(smb_client_t *cli, const char *unc_path, uint8_t *buf, size_t cap);
int  smb_parse_response_hdr(smb_client_t *cli, const uint8_t *buf, size_t len, smb2_header_t *out_hdr);

#endif
