#include "printer.h"
#include "../lib/string.h"
#ifndef MYOS_HOST_TEST
#include "driver.h"
#endif

static print_job_t g_jobs[PRINTER_MAX_JOBS];
static int g_job_count = 0;
static uint32_t g_next_job_id = 1;
static scanner_job_t g_scan;

void printer_init(void) {
    memset(g_jobs, 0, sizeof(g_jobs));
    memset(&g_scan, 0, sizeof(g_scan));
    g_job_count = 0;
    g_next_job_id = 1;
#ifndef MYOS_HOST_TEST
    driver_register("printer", "peripheral", "ready", "USB Printer (IEEE-1284) & Scanner Driver");
#endif
}

static void extract_kv(const char *s, const char *key, char *out, size_t cap) {
    out[0] = '\0';
    const char *p = strstr(s, key);
    if (!p) return;
    p += strlen(key);
    size_t i = 0;
    while (p[i] && p[i] != ';' && i + 1 < cap) {
        out[i] = p[i];
        i++;
    }
    out[i] = '\0';
}

int printer_parse_ieee1284(const char *id_str, char *mfg_out, size_t mfg_cap,
                           char *mdl_out, size_t mdl_cap) {
    if (!id_str || !mfg_out || !mdl_out) return -1;
    extract_kv(id_str, "MFG:", mfg_out, mfg_cap);
    extract_kv(id_str, "MDL:", mdl_out, mdl_cap);
    return (mfg_out[0] || mdl_out[0]) ? 0 : -1;
}

int printer_submit_job(const char *doc_name, const void *data, size_t len, uint8_t port_status) {
    if (!doc_name || !data || len == 0) return -1;
    if (port_status & PRINTER_STATUS_PAPER_OUT) return -1;
    if (!(port_status & PRINTER_STATUS_NOT_ERR) || !(port_status & PRINTER_STATUS_SELECTED)) return -1;
    if (g_job_count >= PRINTER_MAX_JOBS) return -1;
    print_job_t *j = &g_jobs[g_job_count++];
    j->job_id = g_next_job_id++;
    strncpy(j->doc_name, doc_name, sizeof(j->doc_name) - 1);
    j->doc_name[sizeof(j->doc_name) - 1] = '\0';
    j->bytes = (uint32_t)len;
    j->completed = 1;
    return (int)j->job_id;
}

int printer_job_count(void) { return g_job_count; }

int scanner_start_job(uint16_t dpi, uint8_t color_mode, uint32_t w, uint32_t h) {
    if (dpi == 0 || (color_mode != 1 && color_mode != 3) || !w || !h) return -1;
    g_scan.dpi = dpi;
    g_scan.color_mode = color_mode;
    g_scan.width_px = w;
    g_scan.height_px = h;
    g_scan.active = 1;
    return 0;
}

const scanner_job_t *scanner_get_job(void) { return &g_scan; }
