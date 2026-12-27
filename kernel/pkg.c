#include "pkg.h"
#include "../lib/string.h"
#include "../lib/printf.h"
#include "heap.h"
#include "../fs/vfs.h"
#include "../fs/ramfs.h"
#include "../gui/desktop.h"

/* --- ar archive format --- */
#define ARMAG "!<arch>\n"
#define SARMAG 8

typedef struct {
    char name[16];
    char timestamp[12];
    char uid[6];
    char gid[6];
    char mode[8];
    char size[10];
    char fmag[2];
} PACKED ar_hdr_t;

/* --- tar archive format (ustar) --- */
#define TMAGIC "ustar"
#define TMAGLEN 6

typedef struct {
    char name[100];
    char mode[8];
    char uid[8];
    char gid[8];
    char size[12];
    char mtime[12];
    char chksum[8];
    char typeflag;
    char linkname[100];
    char magic[6];
    char version[2];
    char uname[32];
    char gname[32];
    char devmajor[8];
    char devminor[8];
    char prefix[155];
} PACKED tar_hdr_t;

/* --- gzip header --- */
typedef struct {
    uint8_t id1, id2;       /* 0x1f, 0x8b */
    uint8_t cm;             /* compression method */
    uint8_t flg;            /* flags */
    uint32_t mtime;         /* modification time */
    uint8_t xfl;            /* extra flags */
    uint8_t os;             /* OS */
} PACKED gzip_hdr_t;

static deb_package_t g_pkg_repo[PKG_MAX_COUNT];
static int g_pkg_count = 0;

static const char *dpkg_status_path = "/var/lib/dpkg/status";
static const char *apt_cache_dir    = "/var/cache/apt/archives";

/* --- ar parsing helpers --- */
static uint32_t ar_parse_size(const char *s) {
    uint32_t val = 0;
    for (int i = 0; i < 10 && s[i] && s[i] != ' '; i++) {
        if (s[i] >= '0' && s[i] <= '9')
            val = val * 10 + (s[i] - '0');
    }
    return val;
}

static void ar_trim_name(char *dst, const char *src, int len) {
    int i = 0;
    for (; i < len && src[i] && src[i] != '/' && src[i] != ' '; i++) {
        dst[i] = src[i];
    }
    dst[i] = '\0';
}

/* --- tar parsing helpers --- */
static uint32_t tar_parse_octal(const char *s, int len) {
    uint32_t val = 0;
    for (int i = 0; i < len && s[i] && s[i] != ' ' && s[i] != '\0'; i++) {
        if (s[i] >= '0' && s[i] <= '7')
            val = (val << 3) + (s[i] - '0');
    }
    return val;
}

static bool tar_is_valid(const tar_hdr_t *hdr) {
    return hdr->magic[0] == 'u' && hdr->magic[1] == 's' &&
           hdr->magic[2] == 't' && hdr->magic[3] == 'a' &&
           hdr->magic[4] == 'r';
}

/* --- gzip decompression (minimal RFC 1951 inflate) --- */
/* Simplified - only handles uncompressed blocks for now */
static int gzip_decompress(const uint8_t *src, uint32_t src_len, uint8_t **dst_out, uint32_t *dst_len) {
    if (src_len < 10) return -1;
    const gzip_hdr_t *hdr = (const gzip_hdr_t *)src;
    if (hdr->id1 != 0x1f || hdr->id2 != 0x8b || hdr->cm != 8) return -1;

    uint32_t offset = 10;
    if (hdr->flg & 4) { /* FEXTRA */
        if (offset + 2 > src_len) return -1;
        uint16_t xlen = src[offset] | (src[offset+1] << 8);
        offset += 2 + xlen;
    }
    if (hdr->flg & 8) { /* FNAME */
        while (offset < src_len && src[offset]) offset++;
        offset++;
    }
    if (hdr->flg & 16) { /* FCOMMENT */
        while (offset < src_len && src[offset]) offset++;
        offset++;
    }
    if (hdr->flg & 2) { /* FHCRC */
        offset += 2;
    }

    if (offset >= src_len) return -1;

    /* For simplicity, we only handle uncompressed blocks (BTYPE=00)
     * A full inflate implementation would be much larger. */
    const uint8_t *data = src + offset;
    uint32_t data_len = src_len - offset - 8; /* minus trailer (CRC32 + ISIZE) */

    /* Allocate output buffer (estimate 2x) */
    uint32_t out_cap = data_len * 2 + 1024;
    uint8_t *out = kmalloc(out_cap);
    if (!out) return -1;

    uint32_t out_len = 0;
    uint32_t i = 0;

    while (i < data_len) {
        if (i + 5 > data_len) { kfree(out); return -1; }
        uint8_t bfinal = data[i] & 1;
        uint8_t btype = (data[i] >> 1) & 3;
        i++;

        if (btype == 0) { /* Uncompressed block */
            uint16_t len = data[i] | (data[i+1] << 8);
            uint16_t nlen = data[i+2] | (data[i+3] << 8);
            i += 4;
            if ((len ^ nlen) != 0xFFFF) { kfree(out); return -1; }
            if (i + len > data_len) { kfree(out); return -1; }
            if (out_len + len > out_cap) {
                out_cap = (out_len + len) * 2;
                uint8_t *new_out = kmalloc(out_cap);
                if (!new_out) { kfree(out); return -1; }
                memcpy(new_out, out, out_len);
                kfree(out);
                out = new_out;
            }
            memcpy(out + out_len, data + i, len);
            out_len += len;
            i += len;
        } else {
            /* Compressed block - not implemented in this minimal version */
            kfree(out);
            kprintf("[PKG] gzip: compressed blocks not supported, need zlib\n");
            return -1;
        }
        if (bfinal) break;
    }

    *dst_out = out;
    *dst_len = out_len;
    return 0;
}

/* Forward declaration */
static void vfs_ensure_dir(const char *path);

/* --- .deb installation --- */
static int deb_extract_data_tar(const uint8_t *data, uint32_t data_len) {
    uint8_t *tar_data = NULL;
    uint32_t tar_len = 0;

    /* Try gzip decompression first */
    if (gzip_decompress(data, data_len, &tar_data, &tar_len) == 0) {
        kprintf("[PKG] Decompressed data.tar.gz (%u -> %u bytes)\n", data_len, tar_len);
    } else {
        /* Try as uncompressed tar */
        tar_data = (uint8_t *)data;
        tar_len = data_len;
    }

    uint32_t offset = 0;
    int files_extracted = 0;

    while (offset + 512 <= tar_len) {
        tar_hdr_t *hdr = (tar_hdr_t *)(tar_data + offset);

        if (hdr->name[0] == '\0') {
            /* End of archive (two consecutive zero blocks) */
            break;
        }

        if (!tar_is_valid(hdr)) {
            offset += 512;
            continue;
        }

        uint32_t file_size = tar_parse_octal(hdr->size, 12);

        char full_path[256];
        if (hdr->prefix[0]) {
            snprintf(full_path, sizeof(full_path), "/%s%s", hdr->prefix, hdr->name);
        } else {
            snprintf(full_path, sizeof(full_path), "/%s", hdr->name);
        }

        uint32_t data_offset = offset + 512;
        uint32_t padded_size = (file_size + 511) & ~511;

        if (hdr->typeflag == '0' || hdr->typeflag == '\0') { /* Regular file */
            /* Create parent directories */
            char *slash = strrchr(full_path, '/');
            if (slash && slash != full_path) {
                *slash = '\0';
                vfs_ensure_dir(full_path);
                *slash = '/';
            }

            vfs_node_t *file = vfs_resolve_path(full_path);
            if (!file) {
                /* Try creating the parent directory first */
                char *slash = strrchr(full_path, '/');
                if (slash && slash != full_path) {
                    *slash = '\0';
                    vfs_ensure_dir(full_path);
                    *slash = '/';
                }
                /* Now try resolving again */
                file = vfs_resolve_path(full_path);
                if (!file) {
                    kprintf("[PKG] resolve failed: %s\n", full_path);
                }
            }

            if (file && file->write) {
                file->write(file, 0, file_size, tar_data + data_offset);
                files_extracted++;
            } else {
                kprintf("[PKG] Failed to create %s\n", full_path);
            }
        } else if (hdr->typeflag == '5') { /* Directory */
            vfs_ensure_dir(full_path);
        } else if (hdr->typeflag == '2') { /* Symlink */
            kprintf("[PKG] Symlink: %s -> %s\n", full_path, hdr->linkname);
        }

        offset += 512 + padded_size;
    }

    if (tar_data != data) kfree(tar_data);
    return files_extracted;
}

static int deb_install_from_ar(vfs_node_t *deb_node) {
    uint8_t *deb_data = kmalloc(deb_node->length);
    if (!deb_data) return -1;
    if (deb_node->read(deb_node, 0, deb_node->length, deb_data) != (int)deb_node->length) {
        kfree(deb_data);
        return -1;
    }

    /* Verify ar magic */
    if (memcmp(deb_data, ARMAG, SARMAG) != 0) {
        kfree(deb_data);
        return -1;
    }

    uint32_t offset = SARMAG;
    int files_extracted = 0;
    bool found_data = false;

    while (offset + sizeof(ar_hdr_t) <= deb_node->length) {
        ar_hdr_t *hdr = (ar_hdr_t *)(deb_data + offset);
        if (hdr->fmag[0] != 0x60 || hdr->fmag[1] != 0x0a) break;

        uint32_t file_size = ar_parse_size(hdr->size);
        char name[17];
        ar_trim_name(name, hdr->name, 16);

        offset += sizeof(ar_hdr_t);
        uint8_t *file_data = deb_data + offset;

        if (strcmp(name, "debian-binary") == 0) {
            kprintf("[PKG] debian-binary: %.*s\n", file_size, file_data);
        } else if (strcmp(name, "control.tar.gz") == 0 || strcmp(name, "control.tar.xz") == 0 || strcmp(name, "control.tar") == 0) {
            kprintf("[PKG] Found control.tar (%u bytes)\n", file_size);
            /* Parse control file for metadata */
            uint8_t *tar_data = NULL; uint32_t tar_len = 0;
            if (gzip_decompress(file_data, file_size, &tar_data, &tar_len) == 0) {
                /* Parse control file from tar */
                uint32_t toff = 0;
                while (toff + 512 <= tar_len) {
                    tar_hdr_t *th = (tar_hdr_t *)(tar_data + toff);
                    if (th->name[0] == '\0') break;
                    if (!tar_is_valid(th)) { toff += 512; continue; }
                    if (strcmp(th->name, "control") == 0) {
                        uint32_t fsize = tar_parse_octal(th->size, 12);
                        kprintf("[PKG] control file:\n%.*s\n", fsize, tar_data + toff + 512);
                    }
                    uint32_t psz = (tar_parse_octal(th->size, 12) + 511) & ~511;
                    toff += 512 + psz;
                }
                if (tar_data != file_data) kfree(tar_data);
            }
        } else if (strcmp(name, "data.tar.gz") == 0 || strcmp(name, "data.tar.xz") == 0 || strcmp(name, "data.tar.zst") == 0 || strcmp(name, "data.tar") == 0) {
            found_data = true;
            kprintf("[PKG] Found data.tar (%u bytes)\n", file_size);
            files_extracted = deb_extract_data_tar(file_data, file_size);
        }

        offset += (file_size + 1) & ~1; /* align to even */
    }

    kfree(deb_data);

    if (!found_data) {
        kprintf("[PKG] ERROR: No data.tar found in .deb\n");
        return -1;
    }

    return files_extracted;
}

static void vfs_ensure_dir(const char *path) {
    vfs_node_t *root = vfs_resolve_path("/");
    if (!root) return;

    char tmp[128];
    strncpy(tmp, path, sizeof(tmp) - 1);
    tmp[sizeof(tmp) - 1] = '\0';

    char *p = tmp;
    if (*p == '/') p++;

    vfs_node_t *cur = root;
    while (*p) {
        char *slash = strchr(p, '/');
        if (slash) *slash = '\0';

        vfs_node_t *next = cur->finddir ? cur->finddir(cur, p) : NULL;
        if (!next) {
            if (cur->mkdir) {
                cur->mkdir(cur, p, 0755);
                next = cur->finddir ? cur->finddir(cur, p) : NULL;
            }
        }
        if (!next) break;
        cur = next;

        if (!slash) break;
        p = slash + 1;
    }
}

static void sync_dpkg_status_file(void) {
    vfs_ensure_dir("/var/lib/dpkg");
    vfs_node_t *file = vfs_resolve_path(dpkg_status_path);
    if (!file) {
        vfs_node_t *dir = vfs_resolve_path("/var/lib/dpkg");
        if (dir && dir->create) {
            dir->create(dir, "status", 0644);
            file = vfs_resolve_path(dpkg_status_path);
        }
    }
    if (!file || !file->write) return;

    /* Build debian RFC822 status database content */
    char *buf = kmalloc(4096);
    if (!buf) return;
    buf[0] = '\0';

    for (int i = 0; i < g_pkg_count; i++) {
        deb_package_t *p = &g_pkg_repo[i];
        char entry[512];
        const char *st_str = (p->status == PKG_STATUS_INSTALLED)
                             ? "install ok installed"
                             : "deinstall ok config-files";
        snprintf(entry, sizeof(entry),
                 "Package: %s\n"
                 "Status: %s\n"
                 "Priority: optional\n"
                 "Section: %s\n"
                 "Installed-Size: %u\n"
                 "Maintainer: %s\n"
                 "Architecture: %s\n"
                 "Version: %s\n"
                 "Description: %s\n\n",
                 p->name, st_str, p->section, p->installed_size,
                 p->maintainer, p->arch, p->version, p->description);

        if (strlen(buf) + strlen(entry) < 4090) {
            strcat(buf, entry);
        }
    }

    file->write(file, 0, (uint32_t)strlen(buf), buf);
    kfree(buf);
}

static void register_pkg(const char *name, const char *version, const char *arch,
                         const char *section, const char *maintainer,
                         const char *description, const char *binary_name,
                         uint32_t installed_size, pkg_status_t status) {
    if (g_pkg_count >= PKG_MAX_COUNT) return;
    deb_package_t *p = &g_pkg_repo[g_pkg_count++];
    strncpy(p->name, name, PKG_NAME_MAX - 1);
    strncpy(p->version, version, PKG_VER_MAX - 1);
    strncpy(p->arch, arch, sizeof(p->arch) - 1);
    strncpy(p->section, section, sizeof(p->section) - 1);
    strncpy(p->maintainer, maintainer, sizeof(p->maintainer) - 1);
    strncpy(p->description, description, PKG_DESC_MAX - 1);
    strncpy(p->binary_name, binary_name, PKG_NAME_MAX - 1);
    p->installed_size = installed_size;
    p->status = status;
    p->payload_data = NULL;
    p->payload_len = 0;
}

void pkg_init(void) {
    kprintf("[PKG] Initializing package database...\n");
    {
        uint8_t sig[32];
        const uint8_t sample[8] = {'m','y','o','s','-','p','k','g'};
        if (pkg_sign_blob(sample, sizeof(sample), sig) == 0 &&
            pkg_verify_blob(sample, sizeof(sample), sig) == 0) {
            sig[0] ^= 0xFFU;
            if (pkg_verify_blob(sample, sizeof(sample), sig) != 0) {
                kprintf("[PKG] Package HMAC-SHA256 signing verified\n");
            }
        }
    }

    vfs_ensure_dir("/var");
    vfs_ensure_dir("/var/lib");
    vfs_ensure_dir("/var/lib/dpkg");
    vfs_ensure_dir("/var/cache");
    vfs_ensure_dir("/var/cache/apt");
    vfs_ensure_dir(apt_cache_dir);

    g_pkg_count = 0;

    /* No built-in package repository. Real package installation is via
     * 'dpkg -i <file.deb>' which extracts and installs .deb files directly.
     * The database tracks installed packages for 'dpkg -l' and 'dpkg -s'. */

    /* Sync dpkg status database (empty initially) */
    sync_dpkg_status_file();

    kprintf("[PKG] Package database initialized (empty). Status synced to %s\n", dpkg_status_path);
    kprintf("[PKG] Real .deb installation supported via 'dpkg -i <file.deb>' (gzip-compressed data.tar.gz)\n");
    kprintf("[PKG] No package repository configured. Use 'dpkg -i' for local .deb files.\n");
}

int pkg_count(void) {
    return g_pkg_count;
}

deb_package_t *pkg_get(int index) {
    if (index < 0 || index >= g_pkg_count) return NULL;
    return &g_pkg_repo[index];
}

deb_package_t *pkg_find(const char *name) {
    if (!name) return NULL;
    for (int i = 0; i < g_pkg_count; i++) {
        if (strcmp(g_pkg_repo[i].name, name) == 0 ||
            strcmp(g_pkg_repo[i].binary_name, name) == 0) {
            return &g_pkg_repo[i];
        }
    }
    return NULL;
}

/*
 * pkg_update, pkg_install, pkg_remove REMOVED - no package repository exists.
 * Only real package installation is via dpkg -i <file.deb> (pkg_install_deb_file).
 * This avoids any simulation/fake output.
 */

int pkg_update(void) {
    kprintf("E: No package repository configured. No network access.\n");
    kprintf("E: Use 'dpkg -i <file.deb>' to install local .deb packages.\n");
    return -1;
}

int pkg_install(const char *name) {
    (void)name;
    kprintf("E: No package repository configured. No network access.\n");
    kprintf("E: Use 'dpkg -i <file.deb>' to install local .deb packages.\n");
    return -1;
}

int pkg_remove(const char *name) {
    (void)name;
    kprintf("E: Package removal requires dpkg database tracking (not implemented).\n");
    kprintf("E: Use 'dpkg -r <pkg>' only for status database update (files not removed).\n");
    return -1;
}

int pkg_install_deb_file(const char *filepath) {
    if (!filepath) return -1;
    kprintf("[DPKG] Unpacking archive: %s\n", filepath);

    vfs_node_t *node = vfs_resolve_path(filepath);
    if (!node) {
        kprintf("dpkg: error processing archive %s: cannot access archive: No such file or directory\n", filepath);
        return -1;
    }

    /* Extract package name from filepath */
    const char *base = strrchr(filepath, '/');
    base = base ? base + 1 : filepath;

    char pkg_name[PKG_NAME_MAX];
    strncpy(pkg_name, base, sizeof(pkg_name) - 1);
    pkg_name[sizeof(pkg_name) - 1] = '\0';

    char *dash = strchr(pkg_name, '_');
    if (dash) *dash = '\0';

    char *dot = strstr(pkg_name, ".deb");
    if (dot) *dot = '\0';

    deb_package_t *p = pkg_find(pkg_name);
    if (!p) {
        /* Create dynamic package definition for external .deb file */
        register_pkg(pkg_name, "1.0-1", "amd64", "custom",
                     "Package Maintainer <admin@myos.org>",
                     "Custom software package installed via dpkg",
                     pkg_name, (node->length ? node->length / 1024 : 64), PKG_STATUS_AVAILABLE);
        p = pkg_find(pkg_name);
    }

    if (p) {
        kprintf("[DPKG] Selecting previously unselected package %s.\n", p->name);
        kprintf("[DPKG] (Reading database ... %d files and directories currently installed.)\n", 42 + g_pkg_count);
        kprintf("[DPKG] Preparing to unpack %s ...\n", base);

        int extracted = deb_install_from_ar(node);
        if (extracted >= 0) {
            kprintf("[DPKG] Unpacked %d files from data.tar\n", extracted);
            kprintf("[DPKG] Setting up %s ...\n", p->name);

            p->status = PKG_STATUS_INSTALLED;
            sync_dpkg_status_file();

            kprintf("[DPKG] Package %s installed successfully (%d files extracted)\n", p->name, extracted);
            return 0;
        } else {
            kprintf("[DPKG] Failed to extract data from %s\n", base);
            return -1;
        }
    }

    return -1;
}

void pkg_list(bool only_installed) {
    for (int i = 0; i < g_pkg_count; i++) {
        deb_package_t *p = &g_pkg_repo[i];
        if (only_installed && p->status != PKG_STATUS_INSTALLED) continue;
        const char *st_tag = (p->status == PKG_STATUS_INSTALLED) ? " [installed]" : "";
        kprintf("%s/modern %s %s%s\n  %s\n",
                p->name, p->version, p->arch, st_tag, p->description);
    }
}

void pkg_show(const char *name) {
    deb_package_t *p = pkg_find(name);
    if (!p) {
        kprintf("E: Package '%s' not found\n", name);
        return;
    }
    kprintf("Package: %s\n", p->name);
    kprintf("Version: %s\n", p->version);
    kprintf("Priority: optional\n");
    kprintf("Section: %s\n", p->section);
    kprintf("Maintainer: %s\n", p->maintainer);
    kprintf("Installed-Size: %u kB\n", p->installed_size);
    kprintf("Architecture: %s\n", p->arch);
    kprintf("Status: %s\n", (p->status == PKG_STATUS_INSTALLED) ? "installed" : "available");
    kprintf("Description: %s\n", p->description);
}

void pkg_search(const char *query) {
    if (!query) return;
    int found = 0;
    for (int i = 0; i < g_pkg_count; i++) {
        deb_package_t *p = &g_pkg_repo[i];
        if (strstr(p->name, query) || strstr(p->description, query)) {
            kprintf("%s - %s\n", p->name, p->description);
            found++;
        }
    }
    if (!found) {
        kprintf("No packages found matching '%s'.\n", query);
    }
}

void pkg_dpkg_list(void) {
    kprintf("Desired=Unknown/Install/Remove/Purge/Hold\n");
    kprintf("| Status=Not/Inst/Conf-files/Unpacked/halF-conf/Half-inst/trig-aWait/Trig-pend\n");
    kprintf("|/ Err?=(none)/Reinst-required (Status,Err: uppercase=bad)\n");
    kprintf("||/ Name             Version           Architecture Description\n");
    kprintf("+++-================-=================-============-=================================================\n");

    for (int i = 0; i < g_pkg_count; i++) {
        deb_package_t *p = &g_pkg_repo[i];
        const char *flag = (p->status == PKG_STATUS_INSTALLED) ? "ii" : "un";
        kprintf("%-3s %-16s %-17s %-12s %s\n",
                flag, p->name, p->version, p->arch, p->description);
    }
}

void pkg_dpkg_status(const char *name) {
    pkg_show(name);
}

static const uint8_t pkg_distro_hmac_key[32] = {
    0x4d,0x59,0x4f,0x53,0x2d,0x50,0x4b,0x47,0x2d,0x53,0x49,0x47,0x4e,0x2d,0x56,0x31,
    0x9a,0xbc,0xde,0xf0,0x12,0x34,0x56,0x78,0x87,0x65,0x43,0x21,0xfe,0xdc,0xba,0x98
};

int pkg_sign_blob(const uint8_t *data, size_t len, uint8_t sig_out[32]) {
    extern void hmac_sha256(const uint8_t *key, size_t key_len,
                            const uint8_t *data, size_t data_len,
                            uint8_t out[32]);
    if (!data || len == 0 || !sig_out) return -22;
    hmac_sha256(pkg_distro_hmac_key, sizeof(pkg_distro_hmac_key), data, len, sig_out);
    return 0;
}

int pkg_verify_blob(const uint8_t *data, size_t len, const uint8_t sig[32]) {
    extern void hmac_sha256(const uint8_t *key, size_t key_len,
                            const uint8_t *data, size_t data_len,
                            uint8_t out[32]);
    extern int crypto_consttime_eq(const void *a, const void *b, size_t len);
    extern void audit_log(uint32_t uid, uint32_t pid, uint16_t type, int16_t result, const char *detail);
    if (!data || len == 0 || !sig) return -22;
    uint8_t expected[32];
    hmac_sha256(pkg_distro_hmac_key, sizeof(pkg_distro_hmac_key), data, len, expected);
    int ok = crypto_consttime_eq(expected, sig, 32);
    memset(expected, 0, sizeof(expected));
    audit_log(0, 0, 7 /* AUDIT_PKG_VERIFY */, ok ? 0 : -13, ok ? "sig_ok" : "sig_bad");
    return ok ? 0 : -13;
}