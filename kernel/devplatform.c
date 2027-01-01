#include "devplatform.h"
#include "../lib/sha256.h"
#include "../lib/crypto.h"
#include "../lib/string.h"

static prof_sample_t g_prof[16];
static int g_prof_cnt = 0;

int dev_cc_compile_ret(const char *src, dev_cc_result_t *out) {
    if (!src || !out || !strstr(src, "return")) return -1;
    memset(out, 0, sizeof(*out));
    int val = 0;
    const char *p = strstr(src, "return");
    p += 6;
    while (*p == ' ') p++;
    val = atoi(p);
    /* Emit x86_64: mov eax, imm32; ret (B8 <imm32> C3) */
    out->code[0] = 0xB8U;
    out->code[1] = (uint8_t)(val & 0xFF);
    out->code[2] = (uint8_t)((val >> 8) & 0xFF);
    out->code[3] = (uint8_t)((val >> 16) & 0xFF);
    out->code[4] = (uint8_t)((val >> 24) & 0xFF);
    out->code[5] = 0xC3U;
    out->code_bytes = 6;
    out->ok = 1;
    return 0;
}

int dev_dbg_attach(dev_dbg_session_t *dbg, uint32_t pid, uint64_t bp_addr) {
    if (!dbg || pid == 0) return -1;
    memset(dbg, 0, sizeof(*dbg));
    dbg->attached = 1;
    dbg->pid = pid;
    dbg->bp_addr = bp_addr;
    return 0;
}

int dev_dbg_step(dev_dbg_session_t *dbg, uint64_t next_rip) {
    if (!dbg || !dbg->attached) return -1;
    dbg->rip = next_rip;
    if (next_rip == dbg->bp_addr) dbg->hits++;
    return 0;
}

const char *sdk_get_header_path(const char *lib_name) {
    if (!lib_name) return NULL;
    if (strcmp(lib_name, "libc") == 0) return "/usr/include/libc.h";
    if (strcmp(lib_name, "libgui") == 0) return "/usr/include/myos_gui.h";
    if (strcmp(lib_name, "ddk") == 0) return "/usr/include/ddk/driver.h";
    return NULL;
}

int ddk_validate_driver_abi(uint16_t major, uint16_t minor) {
    return abi_check_compat(major, minor);
}

int abi_check_compat(uint16_t req_major, uint16_t req_minor) {
    if (req_major != MYOS_ABI_MAJOR) return -1;
    if (req_minor > MYOS_ABI_MINOR) return -1;
    return 0;
}

void prof_init(void) {
    memset(g_prof, 0, sizeof(g_prof));
    g_prof_cnt = 0;
}

int prof_record_sample(uint64_t rip, uint64_t duration_ns, const char *sym) {
    if (g_prof_cnt >= 16 || !sym) return -1;
    g_prof[g_prof_cnt].rip = rip;
    g_prof[g_prof_cnt].duration_ns = duration_ns;
    strncpy(g_prof[g_prof_cnt].sym, sym, 23);
    g_prof_cnt++;
    return 0;
}

int prof_sample_count(void) { return g_prof_cnt; }

int mypkg_verify_bundle(const uint8_t *buf, size_t len) {
    if (!buf || len < sizeof(mypkg_header_t)) return -1;
    const mypkg_header_t *hdr = (const mypkg_header_t *)buf;
    if (hdr->magic != MYPKG_MAGIC) return -1;
    if (abi_check_compat(hdr->abi_major, hdr->abi_minor) != 0) return -1;
    if (sizeof(mypkg_header_t) + hdr->payload_size > len) return -1;
    uint8_t digest[32];
    sha256(buf + sizeof(mypkg_header_t), hdr->payload_size, digest);
    return crypto_consttime_eq(digest, hdr->sha256, 32) ? 0 : -1;
}

int runtime_is_supported(const char *lang) {
    if (!lang) return 0;
    return (strcmp(lang, "python") == 0 || strcmp(lang, "java") == 0 ||
            strcmp(lang, "go") == 0 || strcmp(lang, "mylang") == 0);
}

const char *doc_lookup_symbol(const char *sym) {
    if (!sym) return NULL;
    if (strcmp(sym, "sys_open") == 0) return "int sys_open(const char *path, int flags)";
    if (strcmp(sym, "blkdev_register") == 0) return "block_device_t *blkdev_register(...)";
    return NULL;
}
