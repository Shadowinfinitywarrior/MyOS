#ifndef PRINTER_H
#define PRINTER_H

#include "../include/types.h"

#define PRINTER_STATUS_NOT_ERR   (1U << 3)
#define PRINTER_STATUS_SELECTED  (1U << 4)
#define PRINTER_STATUS_PAPER_OUT (1U << 5)

#define PRINTER_MAX_JOBS 8

typedef struct print_job {
    uint32_t job_id;
    char     doc_name[32];
    uint32_t bytes;
    uint8_t  completed;
} print_job_t;

typedef struct scanner_job {
    uint16_t dpi;
    uint8_t  color_mode; /* 1=gray, 3=RGB */
    uint32_t width_px;
    uint32_t height_px;
    uint8_t  active;
} scanner_job_t;

void     printer_init(void);
int      printer_parse_ieee1284(const char *id_str, char *mfg_out, size_t mfg_cap,
                                char *mdl_out, size_t mdl_cap);
int      printer_submit_job(const char *doc_name, const void *data, size_t len, uint8_t port_status);
int      printer_job_count(void);
int      scanner_start_job(uint16_t dpi, uint8_t color_mode, uint32_t w, uint32_t h);
const scanner_job_t *scanner_get_job(void);

#endif
