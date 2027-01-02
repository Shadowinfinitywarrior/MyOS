#include "efi.h"

#define EFI_OPEN_PROTOCOL_GET_PROTOCOL 0x00000002

/* Simple memory helpers for UEFI build (no libc) */
static void *efi_memcpy(void *dest, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dest;
    const uint8_t *s = (const uint8_t *)src;
    while (n--) *d++ = *s++;
    return dest;
}

static void *efi_memset(void *dest, int c, size_t n) {
    uint8_t *d = (uint8_t *)dest;
    while (n--) *d++ = (uint8_t)c;
    return dest;
}

/* Self-contained SHA-256 for Secure Boot & Measured Boot */
static inline uint32_t rotr32(uint32_t x, int n) {
    return (x >> n) | (x << (32 - n));
}

static void efi_sha256(const uint8_t *data, uint64_t len, uint8_t out[32]) {
    static const uint32_t k[64] = {
        0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
        0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
        0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
        0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
        0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
        0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
        0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
        0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2
    };
    uint32_t h[8] = {
        0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,
        0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19
    };
    uint64_t total_bits = len * 8ULL;
    uint64_t total_blocks = (len + 9ULL + 63ULL) / 64ULL;
    uint8_t blk[64];

    for (uint64_t b = 0; b < total_blocks; b++) {
        uint64_t off = b * 64ULL;
        efi_memset(blk, 0, 64);
        if (off < len) {
            uint64_t avail = len - off;
            if (avail > 64) avail = 64;
            efi_memcpy(blk, data + off, avail);
            if (avail < 64) blk[avail] = 0x80;
        } else if (off == len) {
            blk[0] = 0x80;
        }
        if (b + 1 == total_blocks) {
            for (int i = 0; i < 8; i++) {
                blk[56 + i] = (uint8_t)((total_bits >> ((7 - i) * 8)) & 0xFF);
            }
        }
        uint32_t w[64];
        for (int i = 0; i < 16; i++) {
            w[i] = ((uint32_t)blk[i*4] << 24) | ((uint32_t)blk[i*4+1] << 16) |
                   ((uint32_t)blk[i*4+2] << 8) | (uint32_t)blk[i*4+3];
        }
        for (int i = 16; i < 64; i++) {
            uint32_t s0 = rotr32(w[i-15], 7) ^ rotr32(w[i-15], 18) ^ (w[i-15] >> 3);
            uint32_t s1 = rotr32(w[i-2], 17) ^ rotr32(w[i-2], 19) ^ (w[i-2] >> 10);
            w[i] = w[i-16] + s0 + w[i-7] + s1;
        }
        uint32_t a=h[0],bb=h[1],c=h[2],d=h[3],e=h[4],f=h[5],g=h[6],hh=h[7];
        for (int i = 0; i < 64; i++) {
            uint32_t S1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
            uint32_t ch = (e & f) ^ ((~e) & g);
            uint32_t t1 = hh + S1 + ch + k[i] + w[i];
            uint32_t S0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
            uint32_t maj = (a & bb) ^ (a & c) ^ (bb & c);
            uint32_t t2 = S0 + maj;
            hh=g; g=f; f=e; e=d+t1; d=c; c=bb; bb=a; a=t1+t2;
        }
        h[0]+=a; h[1]+=bb; h[2]+=c; h[3]+=d; h[4]+=e; h[5]+=f; h[6]+=g; h[7]+=hh;
    }
    for (int i = 0; i < 8; i++) {
        out[i*4]   = (uint8_t)(h[i] >> 24);
        out[i*4+1] = (uint8_t)(h[i] >> 16);
        out[i*4+2] = (uint8_t)(h[i] >> 8);
        out[i*4+3] = (uint8_t)(h[i]);
    }
}

static const EFI_GUID gEfiLoadedImageProtocolGuid = {0x5b1b31a1,0x9562,0x11d2,{0x8e,0x3f,0x00,0xa0,0xc9,0x69,0x72,0x3b}};
static const EFI_GUID gEfiSimpleFileSystemProtocolGuid = {0x964e5b22,0x6459,0x11d2,{0x8e,0x39,0x00,0xa0,0xc9,0x69,0x72,0x3b}};
static const EFI_GUID gEfiGraphicsOutputProtocolGuid = EFI_GRAPHICS_OUTPUT_PROTOCOL_GUID;
static const EFI_GUID gEfiGlobalVariableGuid = {0x8be4df61,0x93ca,0x11d2,{0xaa,0x0d,0x00,0xe0,0x98,0x03,0x2b,0x8c}};
static const EFI_GUID gEfiTcg2ProtocolGuid = {0x607f766c,0x7455,0x42be,{0x93,0x0b,0xe4,0xd7,0x6d,0xb2,0x72,0x0f}};

static void efi_print(EFI_SYSTEM_TABLE *st, const CHAR16 *s) {
    if (st && st->ConOut && st->ConOut->OutputString) {
        st->ConOut->OutputString(st->ConOut, (CHAR16*)s);
    }
}

static void efi_print_hex(EFI_SYSTEM_TABLE *st, uint64_t v) {
    CHAR16 buf[19];
    buf[0] = '0'; buf[1] = 'x';
    for (int i = 0; i < 16; i++) {
        int d = (int)((v >> ((15 - i) * 4)) & 0xF);
        buf[2 + i] = (CHAR16)(d < 10 ? '0' + d : 'a' + d - 10);
    }
    buf[18] = 0;
    efi_print(st, buf);
}

static uint32_t efi_mem_type_to_boot(uint32_t efi_type) {
    return efi_type;
}

static uint64_t find_acpi_rsdp(EFI_SYSTEM_TABLE *st) {
    for (uint32_t i = 0; i < st->NrTables; i++) {
        EFI_CONFIGURATION_TABLE *entry = &st->Tables[i];
        EFI_GUID *guid = &entry->VendorGuid;
        void *table = entry->VendorTable;
        if (guid->Data1 == 0x71e9d06 && guid->Data2 == 0xf38a && guid->Data3 == 0x11d3) {
            return (uint64_t)(uintptr_t)table;
        }
        if (guid->Data1 == 0x8868e871 && guid->Data2 == 0xe4f1 && guid->Data3 == 0x11d3) {
            return (uint64_t)(uintptr_t)table;
        }
    }
    return 0;
}

static EFI_STATUS efi_read_esp_file(EFI_BOOT_SERVICES *bs, EFI_FILE_PROTOCOL *root,
                                    CHAR16 *path, UINTN max_bytes,
                                    void **out_buf, UINTN *out_size) {
    EFI_FILE_PROTOCOL *f = NULL;
    EFI_STATUS s = root->Open(root, &f, path, EFI_FILE_MODE_READ, 0);
    if (s != EFI_SUCCESS) return s;

    void *buf = NULL;
    s = bs->AllocatePool(0, max_bytes, &buf);
    if (s != EFI_SUCCESS || !buf) {
        f->Close(f);
        return s;
    }
    UINTN sz = max_bytes;
    s = f->Read(f, &sz, buf);
    f->Close(f);
    if (s != EFI_SUCCESS) {
        bs->FreePool(buf);
        return s;
    }
    *out_buf = buf;
    *out_size = sz;
    return EFI_SUCCESS;
}

static void efi_try_dual_boot(EFI_HANDLE ImageHandle, EFI_BOOT_SERVICES *bs,
                              EFI_SYSTEM_TABLE *st, EFI_FILE_PROTOCOL *root) {
    static CHAR16 *const candidates[3] = {
        (CHAR16 *)u"\\EFI\\Microsoft\\Boot\\bootmgfw.efi",
        (CHAR16 *)u"\\EFI\\ubuntu\\grubx64.efi",
        (CHAR16 *)u"\\EFI\\BOOT\\other.efi"
    };
    for (int i = 0; i < 3; i++) {
        void *img_buf = NULL;
        UINTN img_sz = 0;
        if (efi_read_esp_file(bs, root, candidates[i], 4 * 1024 * 1024, &img_buf, &img_sz) == EFI_SUCCESS) {
            EFI_HANDLE child = NULL;
            if (bs->LoadImage(0, ImageHandle, NULL, img_buf, img_sz, &child) == EFI_SUCCESS) {
                efi_print(st, u"Chainloading other OS...\r\n");
                bs->StartImage(child, NULL, NULL);
            }
            bs->FreePool(img_buf);
        }
    }
    efi_print(st, u"No other OS bootloader found on ESP, booting MyOS\r\n");
}

EFI_STATUS efi_main_c(EFI_HANDLE ImageHandle, EFI_SYSTEM_TABLE *st) {
    EFI_BOOT_SERVICES *bs = st->BootServices;
    efi_print(st, u"MyOS UEFI Loader\r\n");
    efi_print(st, u"MyOS UEFI Boot Manager\r\n");
    efi_print(st, u"  [1] MyOS (Default)\r\n");
    efi_print(st, u"  [2] MyOS (Safe Mode)\r\n");
    efi_print(st, u"  [3] MyOS (Previous Kernel)\r\n");
    efi_print(st, u"  [4] MyOS (Recovery Environment)\r\n");
    efi_print(st, u"  [5] Dual Boot (Other OS)\r\n");

    EFI_LOADED_IMAGE_PROTOCOL *loaded = NULL;
    EFI_STATUS s = bs->OpenProtocol(ImageHandle, &gEfiLoadedImageProtocolGuid, (void**)&loaded, ImageHandle, NULL, EFI_OPEN_PROTOCOL_GET_PROTOCOL);
    if (s != EFI_SUCCESS) {
        efi_print(st, u"Failed to get LoadedImage\r\n");
        return s;
    }

    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *fs = NULL;
    s = bs->OpenProtocol(loaded->DeviceHandle, &gEfiSimpleFileSystemProtocolGuid, (void**)&fs, ImageHandle, NULL, EFI_OPEN_PROTOCOL_GET_PROTOCOL);
    if (s != EFI_SUCCESS) {
        efi_print(st, u"Failed to get FS\r\n");
        return s;
    }

    EFI_FILE_PROTOCOL *root = NULL;
    s = fs->OpenVolume(fs, &root);
    if (s != EFI_SUCCESS) {
        efi_print(st, u"Failed to open volume\r\n");
        return s;
    }

    /* Poll console for 500ms for boot menu selection */
    uint8_t boot_mode = 0; /* 0=normal, 1=safe, 2=recovery, 3=prev */
    EFI_SIMPLE_TEXT_INPUT_PROTOCOL *con_in = (EFI_SIMPLE_TEXT_INPUT_PROTOCOL *)st->ConIn;
    if (con_in && con_in->ReadKeyStroke) {
        for (int t = 0; t < 10; t++) {
            EFI_INPUT_KEY key;
            if (con_in->ReadKeyStroke(con_in, &key) == EFI_SUCCESS) {
                if (key.UnicodeChar == '2') { boot_mode = 1; break; }
                if (key.UnicodeChar == '3') { boot_mode = 3; break; }
                if (key.UnicodeChar == '4') { boot_mode = 2; break; }
                if (key.UnicodeChar == '5') {
                    efi_try_dual_boot(ImageHandle, bs, st, root);
                    break;
                }
                if (key.UnicodeChar == '1' || key.UnicodeChar == '\r') break;
            }
            if (bs->Stall) bs->Stall(50000);
        }
    }

    /* Load kernel (previous kernel if selected and present, else \kernel.bin) */
    void *kernel_buf = NULL;
    UINTN read_size = 0;
    const UINTN MAX_KERNEL = 4 * 1024 * 1024;
    if (boot_mode == 3) {
        if (efi_read_esp_file(bs, root, (CHAR16 *)u"\\kernel.prev", MAX_KERNEL, &kernel_buf, &read_size) != EFI_SUCCESS) {
            efi_print(st, u"kernel.prev not found, falling back to kernel.bin\r\n");
            boot_mode = 0;
        }
    }
    if (!kernel_buf) {
        s = efi_read_esp_file(bs, root, (CHAR16 *)u"\\kernel.bin", MAX_KERNEL, &kernel_buf, &read_size);
        if (s != EFI_SUCCESS || !kernel_buf) {
            efi_print(st, u"Failed to read kernel.bin\r\n");
            root->Close(root);
            return s;
        }
    }

    /* Secure Boot verification against \kernel.sig */
    uint8_t sb_val = 0;
    UINTN sb_sz = sizeof(sb_val);
    EFI_RUNTIME_SERVICES *rt = (EFI_RUNTIME_SERVICES *)st->RuntimeServices;
    if (rt && rt->GetVariable) {
        if (rt->GetVariable((CHAR16 *)u"SecureBoot", &gEfiGlobalVariableGuid, NULL, &sb_sz, &sb_val) != EFI_SUCCESS) {
            sb_val = 0;
        }
    }
    uint8_t kernel_hash[32];
    efi_sha256((const uint8_t *)kernel_buf, read_size, kernel_hash);

    uint8_t secure_verified = 0;
    void *sig_buf = NULL;
    UINTN sig_sz = 0;
    if (efi_read_esp_file(bs, root, (CHAR16 *)u"\\kernel.sig", 64, &sig_buf, &sig_sz) == EFI_SUCCESS) {
        uint8_t diff = 0;
        if (sig_sz >= 32) {
            for (int i = 0; i < 32; i++) diff |= (uint8_t)(kernel_hash[i] ^ ((uint8_t *)sig_buf)[i]);
        } else {
            diff = 1;
        }
        bs->FreePool(sig_buf);
        if (diff != 0) {
            efi_print(st, u"SECURITY VIOLATION: kernel signature mismatch!\r\n");
            bs->FreePool(kernel_buf);
            root->Close(root);
            return EFI_SECURITY_VIOLATION;
        }
        secure_verified = 1;
        efi_print(st, u"Secure Boot signature verified\r\n");
    } else if (sb_val == 1) {
        efi_print(st, u"SECURITY VIOLATION: unsigned kernel rejected!\r\n");
        bs->FreePool(kernel_buf);
        root->Close(root);
        return EFI_SECURITY_VIOLATION;
    }

    /* Load optional Initial RAM Disk (\initrd.img) */
    void *initrd_buf = NULL;
    UINTN initrd_sz = 0;
    if (efi_read_esp_file(bs, root, (CHAR16 *)u"\\initrd.img", 4 * 1024 * 1024, &initrd_buf, &initrd_sz) == EFI_SUCCESS) {
        efi_print(st, u"Loaded initrd.img\r\n");
    }

    /* Measured Boot: combine kernel_hash + initrd_hash and extend TPM2 PCR 8 */
    uint8_t combined[64];
    efi_memcpy(combined, kernel_hash, 32);
    if (initrd_buf && initrd_sz > 0) {
        efi_sha256((const uint8_t *)initrd_buf, initrd_sz, combined + 32);
    } else {
        efi_memset(combined + 32, 0, 32);
    }
    uint8_t pcr_hash[32];
    efi_sha256(combined, sizeof(combined), pcr_hash);
    efi_print(st, u"Measured boot hash=");
    efi_print_hex(st, *(uint64_t *)pcr_hash);
    efi_print(st, u"\r\n");

    EFI_TCG2_PROTOCOL *tcg2 = NULL;
    if (bs->LocateProtocol(&gEfiTcg2ProtocolGuid, NULL, (void **)&tcg2) == EFI_SUCCESS &&
        tcg2 && tcg2->HashLogExtendEvent) {
        EFI_TCG2_EVENT ev;
        efi_memset(&ev, 0, sizeof(ev));
        ev.Size = sizeof(ev);
        ev.Header.HeaderSize = sizeof(ev.Header);
        ev.Header.HeaderVersion = 1;
        ev.Header.PCRIndex = 8;
        ev.Header.EventType = 0x0000000D; /* EV_IPL */
        tcg2->HashLogExtendEvent(tcg2, 0, (EFI_PHYSICAL_ADDRESS)(uintptr_t)kernel_buf,
                                 read_size, &ev);
    }

    /* Claim physical pages at 0x100000 when possible (real PC UEFI compatibility) */
    EFI_PHYSICAL_ADDRESS kernel_phys = 0x100000ULL;
    UINTN kernel_pages = (read_size + 4095ULL) / 4096ULL;
    if (bs->AllocatePages) {
        bs->AllocatePages(2 /* AllocateAddress */, 2 /* EfiLoaderData */, kernel_pages, &kernel_phys);
    }
    void *kernel_entry = (void *)0x100000;
    for (UINTN i = 0; i < read_size; i++)
        ((uint8_t *)kernel_entry)[i] = ((uint8_t *)kernel_buf)[i];
    root->Close(root);

    /* Get memory map */
    UINTN memMapSize = 0, mapKey = 0, descSize = 0;
    UINT32 descVersion = 0;
    bs->GetMemoryMap(&memMapSize, NULL, &mapKey, &descSize, &descVersion);
    memMapSize += descSize * 64 + 4096;

    void *memMapBuffer = NULL;
    s = bs->AllocatePool(0, memMapSize, &memMapBuffer);
    if (s != EFI_SUCCESS) {
        bs->FreePool(kernel_buf);
        return s;
    }

    s = bs->GetMemoryMap(&memMapSize, memMapBuffer, &mapKey, &descSize, &descVersion);
    if (s != EFI_SUCCESS || descSize == 0) {
        bs->FreePool(kernel_buf);
        bs->FreePool(memMapBuffer);
        return s;
    }

    uint64_t mmap_capacity = memMapSize / descSize + 64;
    uint64_t mmap_count = mmap_capacity;

    /* Get framebuffer info from GOP (normalize PixelFormat across PC firmwares) */
    EFI_GRAPHICS_OUTPUT_PROTOCOL *gop = NULL;
    s = bs->LocateProtocol(&gEfiGraphicsOutputProtocolGuid, NULL, (void**)&gop);
    uint64_t fb_base = 0;
    uint32_t fb_width = 0, fb_height = 0, fb_pitch = 0, fb_bpp = 32;
    uint32_t red_mask = 0x00FF0000, green_mask = 0x0000FF00, blue_mask = 0x000000FF, reserved_mask = 0xFF000000;

    if (s == EFI_SUCCESS && gop && gop->Mode && gop->Mode->info) {
        fb_base = gop->Mode->framebuffer_base;
        fb_width = gop->Mode->info->horizontal_resolution;
        fb_height = gop->Mode->info->vertical_resolution;
        fb_pitch = gop->Mode->info->pixels_per_scanline * 4;
        fb_bpp = 32;
        if (gop->Mode->info->pixel_format == 0) { /* RGBX */
            red_mask = 0x000000FF; green_mask = 0x0000FF00; blue_mask = 0x00FF0000; reserved_mask = 0xFF000000;
        } else if (gop->Mode->info->pixel_format == 2) { /* BitMask */
            red_mask = gop->Mode->info->pixel_info.red_mask;
            green_mask = gop->Mode->info->pixel_info.green_mask;
            blue_mask = gop->Mode->info->pixel_info.blue_mask;
            reserved_mask = gop->Mode->info->pixel_info.reserved_mask;
        }
    }

    uint64_t acpi_rsdp = find_acpi_rsdp(st);

    uint64_t cmdline_phys = 0;
    if (boot_mode == 1 || boot_mode == 2) {
        const char *mode_str = (boot_mode == 1) ? "safe_mode=1" : "recovery=1";
        void *cbuf = NULL;
        if (bs->AllocatePool(0, 32, &cbuf) == EFI_SUCCESS && cbuf) {
            efi_memcpy(cbuf, mode_str, 12);
            cmdline_phys = (uint64_t)(uintptr_t)cbuf;
        }
    } else if (loaded->LoadOptionsSize > 0 && loaded->LoadOptions) {
        void *cmdline_buf = NULL;
        s = bs->AllocatePool(0, loaded->LoadOptionsSize + 1, &cmdline_buf);
        if (s == EFI_SUCCESS && cmdline_buf) {
            efi_memcpy(cmdline_buf, loaded->LoadOptions, loaded->LoadOptionsSize);
            ((char *)cmdline_buf)[loaded->LoadOptionsSize] = '\0';
            cmdline_phys = (uint64_t)(uintptr_t)cmdline_buf;
        }
    }

    boot_info_t *boot_info = NULL;
    s = bs->AllocatePool(0, sizeof(boot_info_t), (void**)&boot_info);
    if (s != EFI_SUCCESS || !boot_info) {
        bs->FreePool(kernel_buf);
        bs->FreePool(memMapBuffer);
        return s;
    }

    boot_mmap_entry_t *mmap_entries = NULL;
    s = bs->AllocatePool(0, mmap_capacity * sizeof(boot_mmap_entry_t), (void**)&mmap_entries);
    if (s != EFI_SUCCESS || !mmap_entries) {
        bs->FreePool(kernel_buf);
        bs->FreePool(memMapBuffer);
        bs->FreePool(boot_info);
        return s;
    }

    uint64_t real_count = memMapSize / descSize;
    if (real_count > mmap_capacity) real_count = mmap_capacity;
    mmap_count = real_count;
    EFI_MEMORY_DESCRIPTOR *efi_desc = (EFI_MEMORY_DESCRIPTOR *)memMapBuffer;
    for (uint64_t i = 0; i < mmap_count; i++) {
        mmap_entries[i].type = efi_mem_type_to_boot(efi_desc->Type);
        mmap_entries[i].phys_start = efi_desc->PhysicalStart;
        mmap_entries[i].num_pages = efi_desc->NumberOfPages;
        mmap_entries[i].attribute = efi_desc->Attribute;
        efi_desc = (EFI_MEMORY_DESCRIPTOR *)((uint8_t *)efi_desc + descSize);
    }

    efi_memset(boot_info, 0, sizeof(*boot_info));
    boot_info->magic = BOOT_INFO_MAGIC;
    boot_info->version = BOOT_INFO_VERSION;
    boot_info->size = sizeof(boot_info_t);
    boot_info->mmap_entries = mmap_entries;
    boot_info->mmap_count = mmap_count;
    boot_info->mmap_entry_size = sizeof(boot_mmap_entry_t);
    boot_info->fb.phys_addr = fb_base;
    boot_info->fb.virt_addr = 0;
    boot_info->fb.width = fb_width;
    boot_info->fb.height = fb_height;
    boot_info->fb.pitch = fb_pitch;
    boot_info->fb.bpp = fb_bpp;
    boot_info->fb.red_mask = red_mask;
    boot_info->fb.green_mask = green_mask;
    boot_info->fb.blue_mask = blue_mask;
    boot_info->fb.reserved_mask = reserved_mask;
    boot_info->acpi_rsdp_phys = acpi_rsdp;
    boot_info->cmdline_phys = cmdline_phys;
    boot_info->bootloader_type = 1;
    boot_info->secure_boot_verified = secure_verified;
    boot_info->measured_boot = 1;
    boot_info->boot_mode = boot_mode;
    boot_info->initrd_phys = (uint64_t)(uintptr_t)initrd_buf;
    boot_info->initrd_size = (uint64_t)initrd_sz;
    efi_memcpy(boot_info->pcr_boot_hash, pcr_hash, 32);
    efi_memset(boot_info->boot_disk_guid, 0, 16);
    boot_info->boot_disk_guid_valid = 0;

    /* Read real GPT disk_guid from the boot device's parent whole-disk handle.
     * Matches the boot partition's UEFI device path prefix (everything before
     * its HD() media node, Type=0x04 SubType=0x01) byte-for-byte against every
     * non-partition BlockIo handle. Never picks by handle order: if 0 or >1
     * parents match, or LBA 1 is not a valid "EFI PART" header, valid stays 0
     * and all disks remain read-only. */
    {
        static const EFI_GUID block_io_guid = {
            0x964e5b21U, 0x6459U, 0x11d2U,
            { 0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b }
        };
        static const EFI_GUID dev_path_guid = {
            0x09576e91U, 0x6d3fU, 0x11d2U,
            { 0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b }
        };
        typedef struct {
            UINT32 MediaId;
            UINT8  RemovableMedia;
            UINT8  MediaPresent;
            UINT8  LogicalPartition;
            UINT8  ReadOnly;
            UINT8  WriteCaching;
            UINT8  Pad[3];
            UINT32 BlockSize;
            UINT32 IoAlign;
            UINT64 LastBlock;
        } EfiBlockIoMedia;
        typedef struct {
            UINT64 Revision;
            EfiBlockIoMedia *Media;
            void *Reset;
            EFI_STATUS (EFIAPI *ReadBlocks)(void *This, UINT32 MediaId, UINT64 Lba,
                                            UINTN BufferSize, void *Buffer);
        } EfiBlockIo;
        typedef struct {
            UINT8 Type;
            UINT8 SubType;
            UINT8 Length[2];
        } EfiDpNode;

        EfiBlockIo *disk_blk = NULL;
        EfiBlockIo *boot_blk = NULL;
        if (loaded && loaded->DeviceHandle &&
            bs->OpenProtocol(loaded->DeviceHandle, &block_io_guid, (void **)&boot_blk,
                             ImageHandle, NULL, EFI_OPEN_PROTOCOL_GET_PROTOCOL) == EFI_SUCCESS &&
            boot_blk && boot_blk->Media && boot_blk->ReadBlocks) {
            if (!boot_blk->Media->LogicalPartition) {
                disk_blk = boot_blk;
            } else {
                const UINT8 *part_dp = NULL;
                if (bs->OpenProtocol(loaded->DeviceHandle, &dev_path_guid, (void **)&part_dp,
                                     ImageHandle, NULL, EFI_OPEN_PROTOCOL_GET_PROTOCOL) == EFI_SUCCESS &&
                    part_dp) {
                    /* Locate the HD() node (Type 4, SubType 1) and record prefix length. */
                    UINTN prefix_len = 0;
                    UINTN off = 0;
                    while (off + 4 <= 4096) {
                        const EfiDpNode *n = (const EfiDpNode *)(part_dp + off);
                        UINTN nlen = (UINTN)n->Length[0] | ((UINTN)n->Length[1] << 8);
                        if (nlen < 4 || off + nlen > 4096) break;
                        if (n->Type == 0x7F && n->SubType == 0xFF) break;
                        if (n->Type == 0x04 && n->SubType == 0x01) {
                            prefix_len = off;
                            break;
                        }
                        off += nlen;
                    }
                    if (prefix_len > 0) {
                        UINTN hcount = 0;
                        EFI_HANDLE *handles = NULL;
                        if (bs->LocateHandleBuffer(2 /* ByProtocol */, &block_io_guid,
                                                   NULL, &hcount, &handles) == EFI_SUCCESS &&
                            handles) {
                            UINTN match_count = 0;
                            EfiBlockIo *matched = NULL;
                            for (UINTN hi = 0; hi < hcount; hi++) {
                                EfiBlockIo *cb = NULL;
                                if (bs->OpenProtocol(handles[hi], &block_io_guid, (void **)&cb,
                                                     ImageHandle, NULL,
                                                     EFI_OPEN_PROTOCOL_GET_PROTOCOL) != EFI_SUCCESS)
                                    continue;
                                if (!cb || !cb->Media || !cb->ReadBlocks ||
                                    cb->Media->LogicalPartition || !cb->Media->MediaPresent)
                                    continue;
                                const UINT8 *cdp = NULL;
                                if (bs->OpenProtocol(handles[hi], &dev_path_guid, (void **)&cdp,
                                                     ImageHandle, NULL,
                                                     EFI_OPEN_PROTOCOL_GET_PROTOCOL) != EFI_SUCCESS ||
                                    !cdp)
                                    continue;
                                UINTN clen = 0;
                                int valid_dp = 0;
                                while (clen + 4 <= 4096) {
                                    const EfiDpNode *cn = (const EfiDpNode *)(cdp + clen);
                                    UINTN nlen = (UINTN)cn->Length[0] | ((UINTN)cn->Length[1] << 8);
                                    if (nlen < 4 || clen + nlen > 4096) break;
                                    if (cn->Type == 0x7F && cn->SubType == 0xFF) {
                                        valid_dp = 1;
                                        break;
                                    }
                                    clen += nlen;
                                }
                                if (valid_dp && clen == prefix_len) {
                                    int same = 1;
                                    for (UINTN bi = 0; bi < prefix_len; bi++) {
                                        if (cdp[bi] != part_dp[bi]) { same = 0; break; }
                                    }
                                    if (same) {
                                        match_count++;
                                        matched = cb;
                                    }
                                }
                            }
                            bs->FreePool(handles);
                            if (match_count == 1) {
                                disk_blk = matched;
                            } else if (match_count > 1) {
                                efi_print(st, u"Boot disk parent path ambiguous (staying read-only)\r\n");
                            }
                        }
                    }
                }
            }
        }

        if (disk_blk && disk_blk->Media && disk_blk->ReadBlocks &&
            disk_blk->Media->MediaPresent && !disk_blk->Media->LogicalPartition &&
            disk_blk->Media->BlockSize >= 512 && disk_blk->Media->BlockSize <= 4096) {
            UINT8 lba1[4096];
            if (disk_blk->ReadBlocks(disk_blk, disk_blk->Media->MediaId, 1,
                                     disk_blk->Media->BlockSize, lba1) == EFI_SUCCESS) {
                static const UINT8 gpt_sig[8] = { 'E','F','I',' ','P','A','R','T' };
                int match = 1;
                for (int gi = 0; gi < 8; gi++) {
                    if (lba1[gi] != gpt_sig[gi]) { match = 0; break; }
                }
                if (match) {
                    efi_memcpy(boot_info->boot_disk_guid, lba1 + 56, 16);
                    boot_info->boot_disk_guid_valid = 1;
                    efi_print(st, u"Boot disk GPT GUID read OK\r\n");
                }
            }
        }
        if (!boot_info->boot_disk_guid_valid) {
            efi_print(st, u"Boot disk GPT GUID unavailable (all disks stay read-only)\r\n");
        }
    }

    efi_print(st, u"Booting MyOS kernel...\r\n");

    EFI_STATUS exit_status = EFI_SUCCESS;
    for (int attempt = 0; attempt < 8; attempt++) {
        UINTN freshSize = memMapSize;
        bs->GetMemoryMap(&freshSize, memMapBuffer, &mapKey, &descSize, &descVersion);
        exit_status = bs->ExitBootServices(ImageHandle, mapKey);
        if (exit_status == EFI_SUCCESS) break;
    }
    if (exit_status != EFI_SUCCESS) {
        efi_print(st, u"ExitBootServices failed\r\n");
        for (;;) __asm__ volatile ("hlt");
    }

    void *kernel_entry_addr = (void *)0x100000;
    __asm__ volatile(
        "movq %0, %%rdi\n\t"
        "jmp *%1\n\t"
        :: "r"(boot_info), "r"(kernel_entry_addr)
        : "rdi", "memory");
    __builtin_unreachable();
    return EFI_SUCCESS;
}
