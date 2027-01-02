#include "storage.h"
#include "blkdev.h"
#include "gpt.h"
#include "../include/boot_info.h"
#include "../drivers/usb.h"
#include "../gui/login.h"
#include "../fs/vfs.h"
#include "../kernel/heap.h"
#include "../include/system.h"
#include "../lib/string.h"
#include "../lib/printf.h"

static const uint8_t g_myos_cfg_type_guid[16] = MYOS_CFG_TYPE_GUID_INIT;
static const uint8_t g_myos_cfg_uniq_guid[16] = MYOS_CFG_UNIQ_GUID_INIT;

static bool            storage_initialized = false;
static bool            g_cfg_ready = false;
static block_device_t *g_cfg_dev = NULL;
static uint64_t        g_cfg_lba_start = 0;
static uint64_t        g_cfg_lba_count = 0;

static bool probe_gpt_myos_cfg(block_device_t *dev, uint64_t *out_start, uint64_t *out_count) {
    if (!dev || !dev->read || dev->whole != NULL || dev->total_sectors < 34) return false;
    uint8_t sec[512];
    if (blkdev_read(dev, GPT_HEADER_LBA, 1, sec) != 0) return false;

    gpt_header_t hdr;
    memcpy(&hdr, sec, sizeof(hdr));
    if (hdr.signature != GPT_SIGNATURE) return false;
    if (hdr.partition_entry_size < sizeof(gpt_entry_t) || hdr.partition_entry_size > 512) return false;
    if (hdr.num_partitions == 0 || hdr.num_partitions > GPT_MAX_PARTITIONS) return false;

    /* Require unambiguous UEFI boot-disk GPT disk_guid match */
    boot_info_t *bi = boot_info_get();
    if (!bi || bi->magic != BOOT_INFO_MAGIC || !bi->boot_disk_guid_valid) return false;
    if (memcmp(hdr.disk_guid, bi->boot_disk_guid, 16) != 0) return false;

    uint32_t per_sec = 512u / hdr.partition_entry_size;
    if (per_sec == 0) return false;
    uint32_t entry_secs = (hdr.num_partitions + per_sec - 1u) / per_sec;
    if (hdr.partition_entry_lba + entry_secs >= dev->total_sectors) return false;

    for (uint32_t s = 0; s < entry_secs; s++) {
        if (blkdev_read(dev, hdr.partition_entry_lba + s, 1, sec) != 0) return false;
        for (uint32_t i = 0; i < per_sec; i++) {
            uint32_t idx = s * per_sec + i;
            if (idx >= hdr.num_partitions) break;
            const gpt_entry_t *e = (const gpt_entry_t *)(sec + (size_t)i * hdr.partition_entry_size);
            if (memcmp(e->type_guid, g_myos_cfg_type_guid, 16) == 0 &&
                memcmp(e->unique_guid, g_myos_cfg_uniq_guid, 16) == 0) {
                if (e->last_lba >= e->first_lba && e->last_lba < dev->total_sectors) {
                    *out_start = e->first_lba;
                    *out_count = e->last_lba - e->first_lba + 1ULL;
                    return true;
                }
            }
        }
    }
    return false;
}

void storage_init(void) {
    if (storage_initialized) return;
    storage_initialized = true;
    g_cfg_ready = false;
    g_cfg_dev = NULL;
    g_cfg_lba_start = 0;
    g_cfg_lba_count = 0;

    int n = blkdev_count();
    for (int i = 0; i < n; i++) {
        block_device_t *dev = blkdev_at(i);
        if (!dev || dev->whole != NULL) continue;
        uint64_t start = 0, count = 0;
        if (probe_gpt_myos_cfg(dev, &start, &count)) {
            block_device_t *part = blkdev_register_partition(dev, "myos_cfg", start, count, false);
            if (part) {
                g_cfg_dev = part;
                g_cfg_lba_start = 0; /* relative to partition device */
                g_cfg_lba_count = count;
                g_cfg_ready = true;
                blkdev_set_partition_writable(part, true);
                kprintf("[STORAGE] Dedicated MyOS GPT config partition %s on %s (lba=%llu count=%llu)\n",
                        part->name, dev->name, (unsigned long long)start, (unsigned long long)count);
                return;
            }
        }
    }
    kprintf("[STORAGE] No dedicated MyOS GPT config partition found; keeping settings in RAM (no disk R/W)\n");
}

bool storage_is_available(void) {
    if (!storage_initialized) storage_init();
    return g_cfg_ready && g_cfg_dev != NULL;
}

const char *storage_get_backend_name(void) {
    if (g_cfg_ready && g_cfg_dev) return g_cfg_dev->name;
    return "RAM Only (No MyOS GPT Config Partition)";
}

int storage_read_sectors(uint32_t sector_offset, uint32_t count, void *buf) {
    if (!storage_initialized) storage_init();
    if (!g_cfg_ready || !g_cfg_dev || !buf || count == 0) return -1;
    if ((uint64_t)sector_offset + (uint64_t)count > g_cfg_lba_count) return -1;
    return blkdev_read(g_cfg_dev, g_cfg_lba_start + sector_offset, count, buf);
}

int storage_write_sectors(uint32_t sector_offset, uint32_t count, const void *buf) {
    if (!storage_initialized) storage_init();
    if (!g_cfg_ready || !g_cfg_dev || !buf || count == 0) return -1;
    if ((uint64_t)sector_offset + (uint64_t)count > g_cfg_lba_count) return -1;
    return blkdev_write(g_cfg_dev, g_cfg_lba_start + sector_offset, count, buf);
}

/* User Database Persistence Layout */
typedef struct {
    uint64_t magic;
    uint32_t version;
    uint32_t user_count;
    char current_user[AUTH_NAME_MAX];
    auth_user_t users[AUTH_MAX_USERS];
    uint32_t checksum;
} PACKED storage_user_header_t;

int storage_save_users(void) {
    if (!storage_is_available()) return 0;

    storage_user_header_t hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.magic = STORAGE_MAGIC;
    hdr.version = 1;

    auth_user_t local_users[AUTH_MAX_USERS];
    int cnt = auth_export_records(local_users, AUTH_MAX_USERS);
    hdr.user_count = (uint32_t)cnt;
    for (int i = 0; i < cnt && i < AUTH_MAX_USERS; i++) {
        hdr.users[i] = local_users[i];
    }

    const char *cur = auth_get_current_user();
    if (cur) strncpy(hdr.current_user, cur, AUTH_NAME_MAX - 1);

    /* Buffer must be multiple of 512 bytes: 4 sectors = 2048 bytes */
    uint8_t sec_buf[2048];
    memset(sec_buf, 0, sizeof(sec_buf));
    memcpy(sec_buf, &hdr, sizeof(hdr));

    int res = storage_write_sectors(0, 4, sec_buf);
    if (res == 0) {
        kprintf("[STORAGE] Committed %d user accounts to persistent storage\n", cnt);
    }
    return res;
}

int storage_load_users(void) {
    if (!storage_is_available()) return 0;

    uint8_t sec_buf[2048];
    if (storage_read_sectors(0, 4, sec_buf) != 0) return -1;

    storage_user_header_t *hdr = (storage_user_header_t *)sec_buf;
    if (hdr->magic != STORAGE_MAGIC || hdr->version != 1) {
        return 0; /* Unformatted or fresh storage */
    }

    if (hdr->user_count > 0 && hdr->user_count <= AUTH_MAX_USERS) {
        kprintf("[STORAGE] Restoring %u users from persistent disk...\n", hdr->user_count);
        for (uint32_t i = 0; i < hdr->user_count; i++) {
            if (hdr->users[i].username[0] != '\0') {
                auth_add_user(hdr->users[i].username, hdr->users[i].password);
            }
        }
        if (hdr->current_user[0] != '\0') {
            auth_set_current_user(hdr->current_user);
        }
        return (int)hdr->user_count;
    }
    return 0;
}

/* System Configuration Record — sector 7 (sectors 0..3 hold user records,
 * 4 holds ext cfg, 5 holds server cfg, 6 holds shell cfg). */
#define STORAGE_CFG_SECTOR 7
typedef struct {
    uint64_t magic;
    int theme_id;
    uint8_t mouse_sens;
    uint8_t reserved[3];
} PACKED storage_config_t;

int storage_save_config(int theme_id, uint8_t mouse_sens) {
    if (!storage_is_available()) return 0;

    storage_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.magic = STORAGE_MAGIC;
    cfg.theme_id = theme_id;
    cfg.mouse_sens = mouse_sens;

    uint8_t buf[512];
    memset(buf, 0, sizeof(buf));
    memcpy(buf, &cfg, sizeof(cfg));
    return storage_write_sectors(STORAGE_CFG_SECTOR, 1, buf);
}

int storage_load_config(int *theme_id, uint8_t *mouse_sens) {
    if (!storage_is_available()) return -1;

    uint8_t buf[512];
    if (storage_read_sectors(STORAGE_CFG_SECTOR, 1, buf) != 0) return -1;

    storage_config_t *cfg = (storage_config_t *)buf;
    if (cfg->magic != STORAGE_MAGIC) return -1;

    if (theme_id) *theme_id = cfg->theme_id;
    if (mouse_sens) *mouse_sens = cfg->mouse_sens;
    return 0;
}

/* Extended System Settings Record — stored at sector offset 4 so it never
 * overlaps user records (sectors 0..3) or the legacy config (sector 2). */
#define STORAGE_EXT_CFG_SECTOR 4
#define STORAGE_EXT_CFG_MAGIC  0x4D594F5343464732ULL /* "MYOSCFG2" */
#define STORAGE_EXT_CFG_VER    1

typedef struct {
    uint64_t magic;
    uint32_t version;
    int32_t  dark_mode;
    uint32_t accent_rgb;
    uint32_t accent_hover_rgb;
    int32_t  wallpaper_style;
    int32_t  dpi;
    uint8_t  mouse_sens;
    uint8_t  mouse_accel;
    uint8_t  volume;
    uint8_t  night_light;
    uint8_t  brightness;
    uint8_t  rounded_ui;
    uint8_t  reserved[2];
} PACKED storage_ext_config_t;

int storage_save_ext_config(int dark_mode, uint32_t accent_rgb, uint32_t accent_hover_rgb,
                            int wallpaper_style, int dpi, uint8_t mouse_sens,
                            uint8_t mouse_accel, uint8_t volume, uint8_t night_light,
                            uint8_t brightness, uint8_t rounded_ui) {
    if (!storage_is_available()) return 0;

    storage_ext_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.magic = STORAGE_EXT_CFG_MAGIC;
    cfg.version = STORAGE_EXT_CFG_VER;
    cfg.dark_mode = dark_mode ? 1 : 0;
    cfg.accent_rgb = accent_rgb;
    cfg.accent_hover_rgb = accent_hover_rgb;
    cfg.wallpaper_style = (wallpaper_style >= 0 && wallpaper_style <= 4) ? wallpaper_style : 0;
    cfg.dpi = (dpi >= 72 && dpi <= 288) ? dpi : 96;
    cfg.mouse_sens = (mouse_sens >= 1 && mouse_sens <= 10) ? mouse_sens : 5;
    cfg.mouse_accel = mouse_accel ? 1 : 0;
    cfg.volume = (volume <= 100) ? volume : 80;
    cfg.night_light = night_light ? 1 : 0;
    cfg.brightness = (brightness >= 30 && brightness <= 100) ? brightness : 100;
    cfg.rounded_ui = rounded_ui ? 1 : 0;

    uint8_t buf[512];
    memset(buf, 0, sizeof(buf));
    memcpy(buf, &cfg, sizeof(cfg));
    return storage_write_sectors(STORAGE_EXT_CFG_SECTOR, 1, buf);
}

int storage_load_ext_config(int *dark_mode, uint32_t *accent_rgb, uint32_t *accent_hover_rgb,
                            int *wallpaper_style, int *dpi, uint8_t *mouse_sens,
                            uint8_t *mouse_accel, uint8_t *volume, uint8_t *night_light,
                            uint8_t *brightness, uint8_t *rounded_ui) {
    if (!storage_is_available()) return -1;

    uint8_t buf[512];
    if (storage_read_sectors(STORAGE_EXT_CFG_SECTOR, 1, buf) != 0) return -1;

    storage_ext_config_t *cfg = (storage_ext_config_t *)buf;
    if (cfg->magic != STORAGE_EXT_CFG_MAGIC || cfg->version != STORAGE_EXT_CFG_VER)
        return -1;

    if (dark_mode) *dark_mode = cfg->dark_mode ? 1 : 0;
    if (accent_rgb) *accent_rgb = cfg->accent_rgb;
    if (accent_hover_rgb) *accent_hover_rgb = cfg->accent_hover_rgb;
    if (wallpaper_style) {
        int ws = cfg->wallpaper_style;
        *wallpaper_style = (ws >= 0 && ws <= 4) ? ws : 0;
    }
    if (dpi) {
        int d = cfg->dpi;
        *dpi = (d >= 72 && d <= 288) ? d : 96;
    }
    if (mouse_sens) {
        uint8_t ms = cfg->mouse_sens;
        *mouse_sens = (ms >= 1 && ms <= 10) ? ms : 5;
    }
    if (mouse_accel) *mouse_accel = cfg->mouse_accel ? 1 : 0;
    if (volume) *volume = (cfg->volume <= 100) ? cfg->volume : 80;
    if (night_light) *night_light = cfg->night_light ? 1 : 0;
    if (brightness) {
        uint8_t br = cfg->brightness;
        *brightness = (br >= 30 && br <= 100) ? br : 100;
    }
    if (rounded_ui) *rounded_ui = cfg->rounded_ui ? 1 : 0;
    return 0;
}

/* Server Mode & HTTP Daemon Configuration — stored at sector offset 5 so it
 * never overlaps user records (0..3), legacy config (2), or ext config (4). */
#define STORAGE_SERVER_CFG_SECTOR 5
#define STORAGE_SERVER_CFG_MAGIC  0x4D594F5353525631ULL /* "MYOSSRV1" */
#define STORAGE_SERVER_CFG_VER    1

typedef struct {
    uint64_t magic;
    uint32_t version;
    uint8_t  server_mode;
    uint8_t  httpd_enabled;
    uint16_t httpd_port;
    uint8_t  fw_default_in;
    uint8_t  reserved[3];
    char     docroot[64];
} PACKED storage_server_config_t;

int storage_save_server_config(uint8_t server_mode, uint8_t httpd_enabled,
                               uint16_t httpd_port, const char *docroot,
                               uint8_t fw_default_in) {
    if (!storage_is_available()) return 0;

    storage_server_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.magic = STORAGE_SERVER_CFG_MAGIC;
    cfg.version = STORAGE_SERVER_CFG_VER;
    cfg.server_mode = server_mode ? 1 : 0;
    cfg.httpd_enabled = httpd_enabled ? 1 : 0;
    cfg.httpd_port = (httpd_port > 0) ? httpd_port : 8080;
    cfg.fw_default_in = fw_default_in ? 1 : 0;
    if (docroot && docroot[0] != '\0') {
        strncpy(cfg.docroot, docroot, sizeof(cfg.docroot) - 1);
        cfg.docroot[sizeof(cfg.docroot) - 1] = '\0';
    } else {
        strncpy(cfg.docroot, "/var/www", sizeof(cfg.docroot) - 1);
    }

    uint8_t buf[512];
    memset(buf, 0, sizeof(buf));
    memcpy(buf, &cfg, sizeof(cfg));
    return storage_write_sectors(STORAGE_SERVER_CFG_SECTOR, 1, buf);
}

int storage_load_server_config(uint8_t *server_mode, uint8_t *httpd_enabled,
                               uint16_t *httpd_port, char *docroot, int docroot_len,
                               uint8_t *fw_default_in) {
    if (!storage_is_available()) return -1;

    uint8_t buf[512];
    if (storage_read_sectors(STORAGE_SERVER_CFG_SECTOR, 1, buf) != 0) return -1;

    storage_server_config_t *cfg = (storage_server_config_t *)buf;
    if (cfg->magic != STORAGE_SERVER_CFG_MAGIC || cfg->version != STORAGE_SERVER_CFG_VER) {
        return -1;
    }

    if (server_mode) *server_mode = cfg->server_mode ? 1 : 0;
    if (httpd_enabled) *httpd_enabled = cfg->httpd_enabled ? 1 : 0;
    if (httpd_port) *httpd_port = (cfg->httpd_port > 0) ? cfg->httpd_port : 8080;
    if (fw_default_in) *fw_default_in = cfg->fw_default_in ? 1 : 0;
    if (docroot && docroot_len > 0) {
        if (cfg->docroot[0] == '/') {
            int max_copy = docroot_len - 1;
            if (max_copy > (int)sizeof(cfg->docroot) - 1) {
                max_copy = (int)sizeof(cfg->docroot) - 1;
            }
            memcpy(docroot, cfg->docroot, (size_t)max_copy);
            docroot[max_copy] = '\0';
        } else {
            strncpy(docroot, "/var/www", (size_t)(docroot_len - 1));
            docroot[docroot_len - 1] = '\0';
        }
    }
    return 0;
}

/* Taskbar & Dock Shell Configuration — stored at sector offset 6 so it never
 * overlaps users (0..3), legacy config (2), ext config (4), or server (5). */
#define STORAGE_SHELL_CFG_SECTOR 6
#define STORAGE_SHELL_CFG_MAGIC  0x4D594F5353484C31ULL /* "MYOSSHL1" */
#define STORAGE_SHELL_CFG_VER    1

typedef struct {
    uint64_t magic;
    uint32_t version;
    uint8_t  topbar_h;
    uint8_t  topbar_floating;
    uint8_t  clock_24h;
    uint8_t  clock_seconds;
    uint8_t  tray_mask;
    uint8_t  dock_size;
    uint8_t  dock_autohide;
    uint8_t  dock_dots;
    uint8_t  show_desktop_icons;
    uint8_t  reserved[3];
} PACKED storage_shell_config_t;

int storage_save_shell_config(uint8_t topbar_h, uint8_t topbar_floating,
                              uint8_t clock_24h, uint8_t clock_seconds,
                              uint8_t tray_mask, uint8_t dock_size,
                              uint8_t dock_autohide, uint8_t dock_dots,
                              uint8_t show_desktop_icons) {
    if (!storage_is_available()) return 0;

    storage_shell_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.magic = STORAGE_SHELL_CFG_MAGIC;
    cfg.version = STORAGE_SHELL_CFG_VER;
    cfg.topbar_h = (topbar_h == 36 || topbar_h == 46 || topbar_h == 54) ? topbar_h : 46;
    cfg.topbar_floating = topbar_floating ? 1 : 0;
    cfg.clock_24h = clock_24h ? 1 : 0;
    cfg.clock_seconds = clock_seconds ? 1 : 0;
    cfg.tray_mask = tray_mask;
    cfg.dock_size = (dock_size == 32 || dock_size == 40 || dock_size == 48) ? dock_size : 36;
    cfg.dock_autohide = dock_autohide ? 1 : 0;
    cfg.dock_dots = dock_dots ? 1 : 0;
    cfg.show_desktop_icons = show_desktop_icons ? 1 : 0;

    uint8_t buf[512];
    memset(buf, 0, sizeof(buf));
    memcpy(buf, &cfg, sizeof(cfg));
    return storage_write_sectors(STORAGE_SHELL_CFG_SECTOR, 1, buf);
}

int storage_load_shell_config(uint8_t *topbar_h, uint8_t *topbar_floating,
                              uint8_t *clock_24h, uint8_t *clock_seconds,
                              uint8_t *tray_mask, uint8_t *dock_size,
                              uint8_t *dock_autohide, uint8_t *dock_dots,
                              uint8_t *show_desktop_icons) {
    if (!storage_is_available()) return -1;

    uint8_t buf[512];
    if (storage_read_sectors(STORAGE_SHELL_CFG_SECTOR, 1, buf) != 0) return -1;

    storage_shell_config_t *cfg = (storage_shell_config_t *)buf;
    if (cfg->magic != STORAGE_SHELL_CFG_MAGIC || cfg->version != STORAGE_SHELL_CFG_VER) {
        return -1;
    }

    if (topbar_h) *topbar_h = (cfg->topbar_h == 36 || cfg->topbar_h == 46 || cfg->topbar_h == 54) ? cfg->topbar_h : 46;
    if (topbar_floating) *topbar_floating = cfg->topbar_floating ? 1 : 0;
    if (clock_24h) *clock_24h = cfg->clock_24h ? 1 : 0;
    if (clock_seconds) *clock_seconds = cfg->clock_seconds ? 1 : 0;
    if (tray_mask) *tray_mask = cfg->tray_mask;
    if (dock_size) *dock_size = (cfg->dock_size == 32 || cfg->dock_size == 40 || cfg->dock_size == 48) ? cfg->dock_size : 36;
    if (dock_autohide) *dock_autohide = cfg->dock_autohide ? 1 : 0;
    if (dock_dots) *dock_dots = cfg->dock_dots ? 1 : 0;
    if (show_desktop_icons) *show_desktop_icons = cfg->show_desktop_icons ? 1 : 0;
    return 0;
}

/* Portable Media Detection & Listing */
/* Query block devices and their mounted filesystems directly */

int storage_get_devices(storage_device_info_t *out, int max_devs) {
    if (!out || max_devs < 1) return 0;
    int count = 0;

    /* Get the root VFS node - from init phases: root = ramfs_init(), then DEVFS, NOVA, etc. */
    vfs_node_t *root = vfs_resolve_path("/");
    if (!root) {
        /* Fallback: check block devices only */
        block_device_t *blk = blkdev_first_disk();
        if (blk && count < max_devs) {
            strncpy(out[count].device_name, (g_cfg_dev && g_cfg_dev->name[0]) ? g_cfg_dev->name : "none", 31);
            strncpy(out[count].fs_type, "block", 15);
            out[count].total_bytes = (uint64_t)blk->total_sectors * BLKDEV_SECTOR_SIZE;
            out[count].free_bytes = out[count].total_bytes;
            out[count].is_portable = blk->removable;
            out[count].is_mounted = true;
            strncpy(out[count].mount_point, "/", 31);
            count++;
        }
        return count;
    }

    /* Root filesystem (ramfs) */
    if (count < max_devs) {
        strncpy(out[count].device_name, "ram", 31);
        strncpy(out[count].fs_type, "ramfs", 15);
        out[count].total_bytes = root->length > 0 ? root->length : 16ULL * 1024 * 1024;  /* 16MB default for ramfs */
        out[count].free_bytes = out[count].total_bytes;
        out[count].is_portable = false;
        out[count].is_mounted = true;
        strncpy(out[count].mount_point, "/", 31);
        count++;
    }

    /* Check for /nova mount (NovaFS) */
    vfs_node_t *nova = vfs_resolve_path("/nova");
    if (nova && nova != root && count < max_devs) {
        /* NovaFS is an extent-based filesystem. vfs_node_t::length on /nova
         * is only the root directory size (1024 bytes), not the volume size,
         * and novafs.c keeps its superblock static without exporting a stats
         * getter. novafs.c formats NOVAFS_TOTAL_BLOCKS (1024) x
         * NOVAFS_DEFAULT_BSIZE (1024) = 1 MB, so use that volume size when
         * nova->length is smaller than 1 MB to avoid reporting "0 MB free". */
        const uint64_t novafs_volume_bytes = 1024ULL * 1024ULL;
        strncpy(out[count].device_name, "nova", 31);
        strncpy(out[count].fs_type, "nova", 15);
        out[count].total_bytes = nova->length >= novafs_volume_bytes
                                 ? nova->length
                                 : novafs_volume_bytes;
        out[count].free_bytes = out[count].total_bytes;
        out[count].is_portable = false;
        out[count].is_mounted = true;
        strncpy(out[count].mount_point, "/nova", 31);
        count++;
    }

    /* Check for /home mount (FAT16 on VirtIO block device).
     * init_phases.c sets home_dir->mount = froot only for a virtio-blk disk
     * (name[0] == 'v'). vfs_resolve_path("/home") follows ->mount and returns
     * the mounted root (fat_dir_finddir), so checking home->finddir != root->finddir
     * ensures a plain ramfs /home directory is not mistaken for a mount. */
    vfs_node_t *home = vfs_resolve_path("/home");
    if (home && home != root && home->finddir != root->finddir && count < max_devs) {
        block_device_t *home_bdev = NULL;
        for (int i = 0; i < BLKDEV_MAX_DEVICES; i++) {
            block_device_t *b = blkdev_at(i);
            if (b && b->present && !b->whole && b->name[0] == 'v') {
                home_bdev = b;
                break;
            }
        }
        if (home_bdev || g_cfg_ready) {
            uint64_t sec_sz = (home_bdev && home_bdev->sector_size)
                              ? (uint64_t)home_bdev->sector_size
                              : (uint64_t)BLKDEV_SECTOR_SIZE;
            strncpy(out[count].device_name, home_bdev ? home_bdev->name : "vda", 31);
            out[count].device_name[31] = '\0';
            strncpy(out[count].fs_type, "FAT16", 15);
            out[count].fs_type[15] = '\0';
            if (home_bdev) {
                out[count].total_bytes = home_bdev->total_sectors * sec_sz;
            } else {
                out[count].total_bytes = 82ULL * 1024 * 1024;  /* fallback */
            }
            out[count].free_bytes = out[count].total_bytes;
            out[count].is_portable = home_bdev ? home_bdev->removable : false;
            out[count].is_mounted = true;
            strncpy(out[count].mount_point, "/home", 31);
            out[count].mount_point[31] = '\0';
            count++;
        }
    }

    /* Check for block devices not yet mounted */
    for (int i = 0; i < BLKDEV_MAX_DEVICES && count < max_devs; i++) {
        block_device_t *bdev = blkdev_at(i);
        if (!bdev || bdev->whole || !bdev->present || bdev->total_sectors == 0) continue;

        /* Already reported via mount above */
        bool already_reported = false;
        for (int j = 0; j < count; j++) {
            if (strcmp(out[j].device_name, bdev->name) == 0) {
                already_reported = true;
                break;
            }
        }
        if (already_reported) continue;

        /* Report untracked block device */
        uint64_t sec_sz = bdev->sector_size ? (uint64_t)bdev->sector_size : (uint64_t)BLKDEV_SECTOR_SIZE;
        strncpy(out[count].device_name, bdev->name, 31);
        out[count].device_name[31] = '\0';
        strncpy(out[count].fs_type, "block", 15);
        out[count].fs_type[15] = '\0';
        out[count].total_bytes = bdev->total_sectors * sec_sz;
        out[count].free_bytes = out[count].total_bytes;
        out[count].is_portable = bdev->removable;
        out[count].is_mounted = false;
        strncpy(out[count].mount_point, "-", 31);
        out[count].mount_point[31] = '\0';
        count++;
    }

    return count;
}
