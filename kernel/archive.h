#ifndef MYOS_ARCHIVE_H
#define MYOS_ARCHIVE_H

#include "../include/types.h"

#define ARCHIVE_NAME_MAX 128

enum {
    ARCHIVE_FMT_UNKNOWN = 0,
    ARCHIVE_FMT_GZ      = 1,
    ARCHIVE_FMT_TAR     = 2,
    ARCHIVE_FMT_TAR_GZ  = 3,
    ARCHIVE_FMT_ZIP     = 4,
    ARCHIVE_FMT_RLE     = 5
};

typedef struct {
    char     name[ARCHIVE_NAME_MAX];
    uint32_t orig_size;
    uint32_t comp_size;
    uint8_t  is_dir;
    uint8_t  method; /* 0=store, 8=deflate, 1=rle */
} archive_entry_t;

int archive_detect_format(const char *path);
int archive_list(const char *path, archive_entry_t *out, int max_entries);
int archive_extract(const char *archive_path, const char *dest_dir, char *msg_buf, size_t msg_cap);
int archive_create(const char *archive_path, const char *src_path, int format, char *msg_buf, size_t msg_cap);
int archive_gzip_file(const char *src_path, const char *dst_path, char *msg_buf, size_t msg_cap);
int archive_gunzip_file(const char *src_path, const char *dst_path, char *msg_buf, size_t msg_cap);
int archive_rle_compress_file(const char *src_path, const char *dst_path, char *msg_buf, size_t msg_cap);
int archive_rle_decompress_file(const char *src_path, const char *dst_path, char *msg_buf, size_t msg_cap);
int archive_selftest(void);

#endif
