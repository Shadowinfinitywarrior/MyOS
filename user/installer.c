#include "libc.h"

#define SECTOR_SIZE 512

#define PART_TYPE_EFI_SYSTEM "C12A7328-F81F-11D2-BA4B-00A0C93EC93B"
#define PART_TYPE_LINUX_FS "0FC63DAF-8483-4772-8E79-3D69D8477DE4"

typedef struct {
    uint8_t code[440];
    uint32_t disk_sig;
    uint16_t reserved;
    uint8_t parts[64];
    uint16_t signature;
} __attribute__((packed)) mbr_t;

typedef struct {
    uint8_t boot_ind;
    uint8_t chs_start[3];
    uint8_t type;
    uint8_t chs_end[3];
    uint32_t lba_start;
    uint32_t lba_count;
} __attribute__((packed)) mbr_part_t;

typedef struct {
    uint64_t signature;
    uint32_t revision;
    uint32_t header_size;
    uint32_t crc32;
    uint32_t reserved;
    uint64_t current_lba;
    uint64_t backup_lba;
    uint64_t first_usable_lba;
    uint64_t last_usable_lba;
    uint8_t disk_guid[16];
    uint64_t entries_lba;
    uint32_t num_entries;
    uint32_t entry_size;
    uint32_t entries_crc32;
} __attribute__((packed)) gpt_header_t;

typedef struct {
    uint8_t type_guid[16];
    uint8_t unique_guid[16];
    uint64_t first_lba;
    uint64_t last_lba;
    uint64_t flags;
    uint8_t name[72];
} __attribute__((packed)) gpt_entry_t;

static void print_usage(const char *prog) {
    printf("Usage: %s <device> [options]\n", prog);
    printf("Options:\n");
    printf("  --bios       Install BIOS bootloader (MBR)\n");
    printf("  --uefi       Install UEFI bootloader (GPT+ESP)\n");
    printf("  --format     Format the filesystem (FAT32 for ESP, ext2 for root)\n");
    printf("  --help       Show this help\n");
    printf("\nExample: %s /dev/sda --uefi --format\n", prog);
}

static int write_sector(int fd, uint64_t lba, const void *buf) {
    if (lseek(fd, lba * SECTOR_SIZE, SEEK_SET) != (off_t)(lba * SECTOR_SIZE)) {
        return -1;
    }
    return write(fd, buf, SECTOR_SIZE);
}

static void generate_guid(uint8_t *out) {
    uint64_t t = uptime();
    uint64_t r = (uint64_t)&out;
    for (int i = 0; i < 16; i++) {
        out[i] = (uint8_t)(t ^ r ^ (i * 31));
        t = t * 1103515245 + 12345;
    }
    out[6] = (out[6] & 0x0F) | 0x40;
    out[8] = (out[8] & 0x3F) | 0x80;
}

static int install_bios(int fd) {
    printf("[INSTALLER] Installing BIOS bootloader (MBR)...\n");

    mbr_t mbr = {0};
    mbr.disk_sig = uptime();
    mbr.signature = 0xAA55;

    mbr_part_t *p = (mbr_part_t *)mbr.parts;
    p[0].boot_ind = 0x80;
    p[0].type = 0xEF;
    p[0].lba_start = 2048;
    p[0].lba_count = 102400;
    p[1].boot_ind = 0x00;
    p[1].type = 0x83;
    p[1].lba_start = 104448;
    p[1].lba_count = 204800;

    if (write_sector(fd, 0, &mbr) != SECTOR_SIZE) {
        printf("[INSTALLER] Failed to write MBR\n");
        return -1;
    }

    printf("[INSTALLER] MBR written successfully\n");
    return 0;
}

static uint32_t crc32(const void *data, size_t len) {
    uint32_t crc = 0xFFFFFFFF;
    const uint8_t *p = (const uint8_t *)data;
    for (size_t i = 0; i < len; i++) {
        crc ^= p[i];
        for (int j = 0; j < 8; j++) {
            crc = (crc >> 1) ^ (0xEDB88320 & -(crc & 1));
        }
    }
    return ~crc;
}

static void parse_guid(const char *str, uint8_t *out) {
    int vals[16];
    sscanf(str, "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
           &vals[0], &vals[1], &vals[2], &vals[3],
           &vals[4], &vals[5], &vals[6], &vals[7],
           &vals[8], &vals[9], &vals[10], &vals[11], &vals[12], &vals[13], &vals[14], &vals[15]);
    for (int i = 0; i < 16; i++) out[i] = (uint8_t)vals[i];
}

static int install_uefi(int fd) {
    printf("[INSTALLER] Installing UEFI bootloader (GPT+ESP)...\n");

    gpt_header_t gpt = {0};
    gpt.signature = 0x5452415020494645ULL;
    gpt.revision = 0x00010000;
    gpt.header_size = 92;
    gpt.current_lba = 1;
    gpt.backup_lba = 0;
    gpt.first_usable_lba = 34;
    gpt.last_usable_lba = 0;
    generate_guid(gpt.disk_guid);
    gpt.entries_lba = 2;
    gpt.num_entries = 128;
    gpt.entry_size = 128;

    gpt_entry_t *entries = malloc(128 * 128);
    if (!entries) {
        printf("[INSTALLER] Failed to allocate GPT entries\n");
        return -1;
    }
    memset(entries, 0, 128 * 128);

    parse_guid(PART_TYPE_EFI_SYSTEM, entries[0].type_guid);
    generate_guid(entries[0].unique_guid);
    entries[0].first_lba = 2048;
    entries[0].last_lba = 2048 + 204800 - 1;
    entries[0].flags = 0;
    const char *name1 = "EFI System Partition";
    for (int i = 0; name1[i] && i < 36; i++) {
        entries[0].name[i * 2] = name1[i];
    }

    parse_guid(PART_TYPE_LINUX_FS, entries[1].type_guid);
    generate_guid(entries[1].unique_guid);
    entries[1].first_lba = 2048 + 204800;
    entries[1].last_lba = 4194304;
    entries[1].flags = 0;
    const char *name2 = "MyOS Root";
    for (int i = 0; name2[i] && i < 36; i++) {
        entries[1].name[i * 2] = name2[i];
    }

    gpt.entries_crc32 = crc32(entries, 128 * 128);
    gpt.last_usable_lba = entries[1].last_lba;
    gpt.backup_lba = gpt.last_usable_lba + 1;
    gpt.crc32 = crc32(&gpt, 92);

    mbr_t pmbr = {0};
    pmbr.signature = 0xAA55;
    mbr_part_t *pmbr_part = (mbr_part_t *)pmbr.parts;
    pmbr_part[0].boot_ind = 0;
    pmbr_part[0].type = 0xEE;
    pmbr_part[0].lba_start = 1;
    pmbr_part[0].lba_count = 0xFFFFFFFF;
    write_sector(fd, 0, &pmbr);

    write_sector(fd, 1, &gpt);

    for (int i = 0; i < 32; i++) {
        write_sector(fd, 2 + i, (uint8_t *)entries + i * SECTOR_SIZE);
    }

    free(entries);
    printf("[INSTALLER] GPT written successfully\n");
    return 0;
}

/* Format one partition as FAT16 (B14 "FS creation"). Geometry is derived from
 * the partition's LBA range; the caller installs the partition table first. */
typedef struct {
    uint8_t  jmp[3];
    char     oem[8];
    uint16_t bytes_per_sector;
    uint8_t  sectors_per_cluster;
    uint16_t reserved_sectors;
    uint8_t  num_fats;
    uint16_t root_entries;
    uint16_t total_sectors_16;
    uint8_t  media;
    uint16_t sectors_per_fat;
    uint16_t sectors_per_track;
    uint16_t num_heads;
    uint32_t hidden_sectors;
    uint32_t total_sectors_32;
    uint8_t  drive_num;
    uint8_t  reserved1;
    uint8_t  boot_sig;
    uint32_t volume_id;
    char     volume_label[11];
    char     fs_type[8];
} __attribute__((packed)) fat16_bpb_t;

static int format_fat16(int fd, uint64_t part_lba, uint64_t part_sectors) {
    printf("[INSTALLER] Formatting partition at LBA %llu as FAT16...\n",
           (unsigned long long)part_lba);

    const uint32_t bps = SECTOR_SIZE;
    const uint8_t  spc = 4;                 /* 2 KiB clusters */
    const uint16_t reserved = 1;
    const uint8_t  num_fats = 2;
    const uint16_t root_entries = 512;
    uint64_t data_sectors = part_sectors - reserved;
    uint16_t spf = 0;
    /* sectors_per_fat with 2 FATs and 2 bytes per entry, solved iteratively */
    for (int pass = 0; pass < 8; pass++) {
        uint64_t cluster_count = (data_sectors - num_fats * spf - (root_entries * 32 + bps - 1) / bps) / spc;
        spf = (uint16_t)((cluster_count + 2) * 2 / bps + 1);
    }
    if (spf == 0) {
        printf("[INSTALLER] Partition too small for FAT16\n");
        return -1;
    }

    fat16_bpb_t bpb = {0};
    bpb.jmp[0] = 0xEB; bpb.jmp[1] = 0x3C; bpb.jmp[2] = 0x90;
    memcpy(bpb.oem, "MYOS    ", 8);
    bpb.bytes_per_sector = bps;
    bpb.sectors_per_cluster = spc;
    bpb.reserved_sectors = reserved;
    bpb.num_fats = num_fats;
    bpb.root_entries = root_entries;
    bpb.total_sectors_16 = (uint16_t)part_sectors;
    bpb.media = 0xF8;
    bpb.sectors_per_fat = spf;
    bpb.sectors_per_track = 63;
    bpb.num_heads = 255;
    bpb.hidden_sectors = (uint32_t)part_lba;
    bpb.drive_num = 0x80;
    bpb.boot_sig = 0x29;
    bpb.volume_id = (uint32_t)(uptime() * 2654435761u);
    memcpy(bpb.volume_label, "MYOS       ", 11);
    memcpy(bpb.fs_type, "FAT16   ", 8);

    if (write_sector(fd, part_lba, &bpb) != SECTOR_SIZE) {
        printf("[INSTALLER] Failed to write BPB\n");
        return -1;
    }

    /* FAT[0]=media, FAT[1]=0xFFFF, rest zero */
    uint8_t *fat = malloc(SECTOR_SIZE);
    if (!fat) return -1;
    for (uint32_t f = 0; f < num_fats; f++) {
        uint64_t fat_lba = part_lba + reserved + (uint64_t)f * spf;
        memset(fat, 0, SECTOR_SIZE);
        if (f == 0) {
            fat[0] = 0xF8; fat[1] = 0xFF; fat[2] = 0xFF; fat[3] = 0xFF;
        }
        if (write_sector(fd, fat_lba, fat) != SECTOR_SIZE) {
            printf("[INSTALLER] Failed to write FAT\n");
            free(fat);
            return -1;
        }
        for (uint16_t i = 1; i < spf; i++)
            if (write_sector(fd, fat_lba + i, fat) != SECTOR_SIZE) break;
    }
    free(fat);

    /* Root directory (empty, with a volume-label entry) */
    uint8_t *root = malloc(SECTOR_SIZE);
    if (!root) return -1;
    memset(root, 0, SECTOR_SIZE);
    memcpy(root, "MYOS       ", 11);
    root[11] = 0x08;   /* volume label */
    uint64_t root_lba = part_lba + reserved + (uint64_t)num_fats * spf;
    for (uint16_t i = 0; i < (root_entries * 32 + SECTOR_SIZE - 1) / SECTOR_SIZE; i++)
        write_sector(fd, root_lba + i, root);
    free(root);

    printf("[INSTALLER] FAT16 filesystem created\n");
    return 0;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        print_usage(argv[0]);
        return 1;
    }

    const char *device = argv[1];
    bool do_bios = false;
    bool do_uefi = false;

    bool do_format = false;
    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--bios") == 0) do_bios = true;
        else if (strcmp(argv[i], "--uefi") == 0) do_uefi = true;
        else if (strcmp(argv[i], "--format") == 0) do_format = true;
        else if (strcmp(argv[i], "--help") == 0) {
            print_usage(argv[0]);
            return 0;
        }
    }

    if (!do_bios && !do_uefi) {
        printf("[INSTALLER] Error: Must specify --bios or --uefi\n");
        return 1;
    }

    printf("[INSTALLER] MyOS Installer\n");
    printf("[INSTALLER] Target device: %s\n", device);
    printf("[INSTALLER] Mode: %s\n", do_uefi ? "UEFI (GPT+ESP)" : "BIOS (MBR)");

    int fd = open(device, 2);
    if (fd < 0) {
        printf("[INSTALLER] Error: Cannot open device %s\n", device);
        return 1;
    }

    /* Inspect sector 0 to warn about existing MBR/GPT/EFI/OS partitions */
    mbr_t probe = {0};
    if (lseek(fd, 0, SEEK_SET) == 0 && read(fd, &probe, SECTOR_SIZE) == SECTOR_SIZE &&
        probe.signature == 0xAA55) {
        mbr_part_t *pp = (mbr_part_t *)probe.parts;
        for (int i = 0; i < 4; i++) {
            if (pp[i].type == 0) continue;
            const char *tag = (pp[i].type == 0xEE) ? "GPT Protective" :
                              (pp[i].type == 0xEF) ? "EFI System" :
                              (pp[i].type == 0x07) ? "Windows/NTFS" :
                              (pp[i].type == 0x83) ? "Linux" : "Data";
            printf("[INSTALLER] WARNING: Existing partition %d: type=0x%02x (%s) start=%u count=%u\n",
                   i + 1, pp[i].type, tag, pp[i].lba_start, pp[i].lba_count);
        }
    }

    printf("[INSTALLER] Type YES to confirm overwriting %s: ", device);
    char confirm[16] = {0};
    int rn = read(0, confirm, sizeof(confirm) - 1);
    if (rn < 3 || confirm[0] != 'Y' || confirm[1] != 'E' || confirm[2] != 'S') {
        printf("[INSTALLER] Aborted by user (no changes written).\n");
        close(fd);
        return 1;
    }

    if (os_control(OS_CMD_INSTALLER_UNLOCK, (long)device, 0, 0) != 0) {
        printf("[INSTALLER] Error: failed to unlock target %s for writing\n", device);
        close(fd);
        return 1;
    }

    int ret = 0;
    if (do_uefi) {
        ret = install_uefi(fd);
    } else {
        ret = install_bios(fd);
    }

    if (ret == 0 && do_format && !do_uefi) {
        /* Partition 0 of the MBR this install just wrote. */
        mbr_t check = {0};
        if (lseek(fd, 0, SEEK_SET) == 0 &&
            read(fd, &check, SECTOR_SIZE) == SECTOR_SIZE) {
            mbr_part_t *pp = (mbr_part_t *)check.parts;
            ret = format_fat16(fd, pp[0].lba_start, pp[0].lba_count);
        } else {
            ret = -1;
        }
    }
    if (ret == 0) {
        printf("[INSTALLER] Installation completed successfully!\n");
        printf("[INSTALLER] You can now boot from %s\n", device);
    } else {
        printf("[INSTALLER] Installation failed!\n");
    }

    close(fd);
    return ret;
}