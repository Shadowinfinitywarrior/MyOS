#ifndef KERNEL_STORAGE_H
#define KERNEL_STORAGE_H

#include "../include/types.h"

#define STORAGE_MAGIC 0x4D594F535F53544FULL /* "MYOS_STO" */

/* Dedicated MyOS Config GPT partition type GUID & unique GUID.
 * storage_init() will refuse to read or write any disk unless a GPT partition
 * matches BOTH GUIDs on a whole-disk block device (never falls back to LBA 20480
 * or "first detected disk"). */
#define MYOS_CFG_TYPE_GUID_INIT \
    { 0x4D,0x59,0x4F,0x53, 0x43,0x46, 0x47,0x31, 0x9A,0xBC, 0x01,0x02,0x03,0x04,0x05,0x06 }
#define MYOS_CFG_UNIQ_GUID_INIT \
    { 0x55,0x4E,0x49,0x51, 0x4D,0x59, 0x4F,0x53, 0x80,0x01, 0x10,0x20,0x30,0x40,0x50,0x60 }

typedef struct {
    char device_name[32];
    char fs_type[16];
    uint64_t total_bytes;
    uint64_t free_bytes;
    bool is_portable;
    bool is_mounted;
    char mount_point[32];
} storage_device_info_t;

void storage_init(void);
bool storage_is_available(void);
const char *storage_get_backend_name(void);

/* Low-level sector read/write */
int storage_read_sectors(uint32_t sector_offset, uint32_t count, void *buf);
int storage_write_sectors(uint32_t sector_offset, uint32_t count, const void *buf);

/* High-level persistence */
int storage_save_users(void);
int storage_load_users(void);
int storage_save_config(int theme_id, uint8_t mouse_sens);
int storage_load_config(int *theme_id, uint8_t *mouse_sens);
int storage_save_server_config(uint8_t server_mode, uint8_t httpd_enabled,
                               uint16_t httpd_port, const char *docroot,
                               uint8_t fw_default_in);
int storage_load_server_config(uint8_t *server_mode, uint8_t *httpd_enabled,
                               uint16_t *httpd_port, char *docroot, int docroot_len,
                               uint8_t *fw_default_in);
int storage_save_shell_config(uint8_t topbar_h, uint8_t topbar_floating,
                              uint8_t clock_24h, uint8_t clock_seconds,
                              uint8_t tray_mask, uint8_t dock_size,
                              uint8_t dock_autohide, uint8_t dock_dots,
                              uint8_t show_desktop_icons);
int storage_load_shell_config(uint8_t *topbar_h, uint8_t *topbar_floating,
                              uint8_t *clock_24h, uint8_t *clock_seconds,
                              uint8_t *tray_mask, uint8_t *dock_size,
                              uint8_t *dock_autohide, uint8_t *dock_dots,
                              uint8_t *show_desktop_icons);

/* Portable media detection */
int storage_get_devices(storage_device_info_t *out, int max_devs);

#endif
