#include "smb.h"
#include "../lib/string.h"

void smb_init(smb_client_t *cli) {
    if (!cli) return;
    memset(cli, 0, sizeof(*cli));
    cli->dialect = 0x0311U; /* SMB 3.1.1 */
}

int smb_build_header(smb_client_t *cli, uint16_t cmd, smb2_header_t *hdr) {
    if (!cli || !hdr) return -1;
    memset(hdr, 0, sizeof(*hdr));
    hdr->protocol_id = SMB2_MAGIC;
    hdr->struct_size = 64;
    hdr->credit_charge = 1;
    hdr->command = cmd;
    hdr->credits = 1;
    hdr->message_id = cli->next_msg_id++;
    hdr->tree_id = cli->tree_id;
    hdr->session_id = cli->session_id;
    return 0;
}

int smb_build_negotiate(smb_client_t *cli, uint8_t *buf, size_t cap) {
    if (!cli || !buf || cap < sizeof(smb2_header_t) + 40) return -1;
    smb2_header_t *hdr = (smb2_header_t *)buf;
    smb_build_header(cli, SMB2_CMD_NEGOTIATE, hdr);

    uint8_t *body = buf + sizeof(smb2_header_t);
    memset(body, 0, 40);
    body[0] = 36; /* StructureSize */
    body[2] = 2;  /* DialectCount = 2 */
    /* Dialects: SMB 2.1 (0x0210), SMB 3.1.1 (0x0311) */
    body[36] = 0x10; body[37] = 0x02;
    body[38] = 0x11; body[39] = 0x03;
    return (int)(sizeof(smb2_header_t) + 40);
}

int smb_build_tree_connect(smb_client_t *cli, const char *unc_path, uint8_t *buf, size_t cap) {
    if (!cli || !unc_path || !buf) return -1;
    size_t ulen = strlen(unc_path);
    size_t utf16_len = ulen * 2U;
    size_t total = sizeof(smb2_header_t) + 8 + utf16_len;
    if (cap < total) return -1;

    strncpy(cli->share_path, unc_path, sizeof(cli->share_path) - 1);
    smb2_header_t *hdr = (smb2_header_t *)buf;
    smb_build_header(cli, SMB2_CMD_TREE_CONNECT, hdr);

    uint8_t *body = buf + sizeof(smb2_header_t);
    memset(body, 0, 8);
    body[0] = 9; /* StructureSize */
    uint16_t path_off = (uint16_t)(sizeof(smb2_header_t) + 8);
    body[4] = (uint8_t)(path_off & 0xFFU);
    body[5] = (uint8_t)(path_off >> 8);
    body[6] = (uint8_t)(utf16_len & 0xFFU);
    body[7] = (uint8_t)(utf16_len >> 8);

    uint8_t *dst = body + 8;
    for (size_t i = 0; i < ulen; i++) {
        dst[i * 2] = (uint8_t)unc_path[i];
        dst[i * 2 + 1] = 0;
    }
    return (int)total;
}

int smb_parse_response_hdr(smb_client_t *cli, const uint8_t *buf, size_t len, smb2_header_t *out_hdr) {
    if (!cli || !buf || len < sizeof(smb2_header_t)) return -1;
    const smb2_header_t *hdr = (const smb2_header_t *)buf;
    if (hdr->protocol_id != SMB2_MAGIC || hdr->struct_size != 64) return -1;
    if (out_hdr) memcpy(out_hdr, hdr, sizeof(*out_hdr));
    if (hdr->status == 0) {
        if (hdr->command == SMB2_CMD_SESSION_SETUP) cli->session_id = hdr->session_id;
        if (hdr->command == SMB2_CMD_TREE_CONNECT) {
            cli->tree_id = hdr->tree_id;
            cli->connected = 1;
        }
    }
    return (hdr->status == 0) ? 0 : -1;
}
