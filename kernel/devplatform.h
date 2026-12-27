#ifndef DEVPLATFORM_H
#define DEVPLATFORM_H

#include "../include/types.h"

#define MYOS_ABI_MAJOR 1
#define MYOS_ABI_MINOR 2

#define MYPKG_MAGIC 0x4D59504BU /* "MYPK" */

typedef struct dev_cc_result {
    uint8_t  ok;
    uint32_t code_bytes;
    uint8_t  code[64];
} dev_cc_result_t;

typedef struct dev_dbg_session {
    uint8_t  attached;
    uint32_t pid;
    uint64_t rip;
    uint64_t bp_addr;
    uint32_t hits;
} dev_dbg_session_t;

typedef struct mypkg_header {
    uint32_t magic;
    uint16_t abi_major;
    uint16_t abi_minor;
    uint32_t payload_size;
    uint8_t  sha256[32];
    char     name[32];
} PACKED mypkg_header_t;

typedef struct prof_sample {
    uint64_t rip;
    uint64_t duration_ns;
    char     sym[24];
} prof_sample_t;

int         dev_cc_compile_ret(const char *src, dev_cc_result_t *out);
int         dev_dbg_attach(dev_dbg_session_t *dbg, uint32_t pid, uint64_t bp_addr);
int         dev_dbg_step(dev_dbg_session_t *dbg, uint64_t next_rip);

const char *sdk_get_header_path(const char *lib_name);
int         ddk_validate_driver_abi(uint16_t major, uint16_t minor);
int         abi_check_compat(uint16_t req_major, uint16_t req_minor);

void        prof_init(void);
int         prof_record_sample(uint64_t rip, uint64_t duration_ns, const char *sym);
int         prof_sample_count(void);

int         mypkg_verify_bundle(const uint8_t *buf, size_t len);
int         runtime_is_supported(const char *lang);
const char *doc_lookup_symbol(const char *sym);

#endif
