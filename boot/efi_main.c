#include "efi.h"

#define EFI_OPEN_PROTOCOL_GET_PROTOCOL 0x00000002

/* Simple memcpy for UEFI build (no libc) */
static void *efi_memcpy(void *dest, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dest;
    const uint8_t *s = (const uint8_t *)src;
    while (n--) *d++ = *s++;
    return dest;
}

static const EFI_GUID gEfiLoadedImageProtocolGuid = {0x5b1b31a1,0x9562,0x11d2,{0x8e,0x3f,0x00,0xa0,0xc9,0x69,0x72,0x3b}};
static const EFI_GUID gEfiSimpleFileSystemProtocolGuid = {0x964e5b22,0x6459,0x11d2,{0x8e,0x39,0x00,0xa0,0xc9,0x69,0x72,0x3b}};
static const EFI_GUID gEfiGraphicsOutputProtocolGuid = EFI_GRAPHICS_OUTPUT_PROTOCOL_GUID;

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

/* Convert EFI memory type to our boot info type */
static uint32_t efi_mem_type_to_boot(uint32_t efi_type) {
    return efi_type;  /* UEFI types match our constants */
}

/* Find ACPI RSDP in EFI system table */
static uint64_t find_acpi_rsdp(EFI_SYSTEM_TABLE *st) {
    for (uint32_t i = 0; i < st->NrTables; i++) {
        EFI_CONFIGURATION_TABLE *entry = &st->Tables[i];
        EFI_GUID *guid = &entry->VendorGuid;
        void *table = entry->VendorTable;
        /* Check for ACPI 2.0 table */
        if (guid->Data1 == 0x71e9d06 && guid->Data2 == 0xf38a && guid->Data3 == 0x11d3) {
            return (uint64_t)(uintptr_t)table;
        }
        /* Check for ACPI 1.0 table */
        if (guid->Data1 == 0x8868e871 && guid->Data2 == 0xe4f1 && guid->Data3 == 0x11d3) {
            return (uint64_t)(uintptr_t)table;
        }
    }
    return 0;
}

EFI_STATUS efi_main_c(EFI_HANDLE ImageHandle, EFI_SYSTEM_TABLE *st) {
    EFI_BOOT_SERVICES *bs = st->BootServices;
    efi_print(st, u"MyOS UEFI Loader\r\n");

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

    EFI_FILE_PROTOCOL *file = NULL;
    s = root->Open(root, &file, (CHAR16*)u"\\kernel.bin", EFI_FILE_MODE_READ, 0);
    if (s != EFI_SUCCESS) {
        efi_print(st, u"Failed to open kernel.bin\r\n");
        return s;
    }

    void *kernel_buf = NULL;
    const UINTN MAX_KERNEL = 4 * 1024 * 1024;
    s = bs->AllocatePool(0, MAX_KERNEL, &kernel_buf);
    if (s != EFI_SUCCESS || !kernel_buf) {
        efi_print(st, u"Failed to allocate kernel buffer\r\n");
        return s;
    }

    UINTN read_size = MAX_KERNEL;
    s = file->Read(file, &read_size, kernel_buf);
    if (s != EFI_SUCCESS) {
        efi_print(st, u"Failed to read\r\n");
        bs->FreePool(kernel_buf);
        return s;
    }

    efi_print(st, u"Loaded kernel.bin\r\n");
    void *kernel_entry = (void*)0x100000;
    for (UINTN i = 0; i < read_size; i++)
        ((uint8_t *)kernel_entry)[i] = ((uint8_t *)kernel_buf)[i];
    efi_print(st, u"Kernel copied, closing files\r\n");
    file->Close(file);
    root->Close(root);
    efi_print(st, u"Files closed\r\n");

    /* Get memory map (with generous slack for later allocations) */
    UINTN memMapSize = 0;
    UINTN mapKey = 0;
    UINTN descSize = 0;
    UINT32 descVersion = 0;
    bs->GetMemoryMap(&memMapSize, NULL, &mapKey, &descSize, &descVersion);
    memMapSize += descSize * 64 + 4096;

    void *memMapBuffer = NULL;
    s = bs->AllocatePool(0, memMapSize, &memMapBuffer);
    if (s != EFI_SUCCESS) {
        efi_print(st, u"Failed to allocate memory map\r\n");
        bs->FreePool(kernel_buf);
        return s;
    }

    s = bs->GetMemoryMap(&memMapSize, memMapBuffer, &mapKey, &descSize, &descVersion);
    efi_print(st, u"GMM s=");
    efi_print_hex(st, s);
    efi_print(st, u" size=");
    efi_print_hex(st, memMapSize);
    efi_print(st, u" descSize=");
    efi_print_hex(st, descSize);
    efi_print(st, u"\r\n");
    if (s != EFI_SUCCESS || descSize == 0) {
        efi_print(st, u"Failed to get memory map\r\n");
        bs->FreePool(kernel_buf);
        bs->FreePool(memMapBuffer);
        return s;
    }

    /* Capacity with headroom: map can grow slightly before ExitBootServices */
    uint64_t mmap_capacity = memMapSize / descSize + 64;
    uint64_t mmap_count = mmap_capacity;

    /* Get framebuffer info from GOP */
    EFI_GRAPHICS_OUTPUT_PROTOCOL *gop = NULL;
    s = bs->LocateProtocol(&gEfiGraphicsOutputProtocolGuid, NULL, (void**)&gop);
    uint64_t fb_base = 0;
    uint32_t fb_width = 0, fb_height = 0, fb_pitch = 0, fb_bpp = 32;
    uint32_t red_mask = 0x00FF0000, green_mask = 0x0000FF00, blue_mask = 0x000000FF, reserved_mask = 0xFF000000;

    if (s == EFI_SUCCESS && gop && gop->Mode) {
        fb_base = gop->Mode->framebuffer_base;
        fb_width = gop->Mode->info->horizontal_resolution;
        fb_height = gop->Mode->info->vertical_resolution;
        fb_pitch = gop->Mode->info->pixels_per_scanline * 4;
        fb_bpp = 32;
        red_mask = gop->Mode->info->pixel_info.red_mask;
        green_mask = gop->Mode->info->pixel_info.green_mask;
        blue_mask = gop->Mode->info->pixel_info.blue_mask;
        reserved_mask = gop->Mode->info->pixel_info.reserved_mask;
        efi_print(st, u"GOP framebuffer found\r\n");
    } else {
        efi_print(st, u"GOP not found, using default\r\n");
    }

    efi_print(st, u"After GOP\r\n");
    /* Find ACPI RSDP */
    uint64_t acpi_rsdp = find_acpi_rsdp(st);
    efi_print(st, u"RSDP=");
    efi_print_hex(st, acpi_rsdp);
    efi_print(st, u"\r\n");

    /* Get kernel command line from EFI LoadOptions */
    uint64_t cmdline_phys = 0;
    if (loaded->LoadOptionsSize > 0 && loaded->LoadOptions) {
        /* Allocate memory for command line (must be below 4GB) */
        void *cmdline_buf = NULL;
        s = bs->AllocatePool(0, loaded->LoadOptionsSize + 1, &cmdline_buf);
        if (s == EFI_SUCCESS && cmdline_buf) {
            efi_memcpy(cmdline_buf, loaded->LoadOptions, loaded->LoadOptionsSize);
            ((char *)cmdline_buf)[loaded->LoadOptionsSize] = '\0';
            cmdline_phys = (uint64_t)(uintptr_t)cmdline_buf;
            efi_print(st, u"Kernel cmdline: \r\n");
        }
    }

    efi_print(st, u"Before boot_info alloc\r\n");
    /* Allocate boot_info structure (must be below 4GB for 32-bit kernel entry) */
    boot_info_t *boot_info = NULL;
    s = bs->AllocatePool(0, sizeof(boot_info_t), (void**)&boot_info);
    if (s != EFI_SUCCESS || !boot_info) {
        efi_print(st, u"Failed to allocate boot_info\r\n");
        bs->FreePool(kernel_buf);
        bs->FreePool(memMapBuffer);
        return s;
    }

    efi_print(st, u"Before mmap_entries alloc, count=");
    efi_print_hex(st, mmap_count);
    efi_print(st, u"\r\n");
    /* Allocate memory map entries array (capacity, not exact count) */
    boot_mmap_entry_t *mmap_entries = NULL;
    s = bs->AllocatePool(0, mmap_capacity * sizeof(boot_mmap_entry_t), (void**)&mmap_entries);
    if (s != EFI_SUCCESS || !mmap_entries) {
        efi_print(st, u"Failed to allocate mmap entries\r\n");
        bs->FreePool(kernel_buf);
        bs->FreePool(memMapBuffer);
        bs->FreePool(boot_info);
        return s;
    }

    /* Convert EFI memory map to boot_info format */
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
    efi_print(st, u"Descriptors converted, count=");
    efi_print_hex(st, mmap_count);
    efi_print(st, u"\r\n");

    /* Populate boot_info */
    boot_info->magic = BOOT_INFO_MAGIC;
    boot_info->version = BOOT_INFO_VERSION;
    boot_info->size = sizeof(boot_info_t);
    boot_info->mmap_entries = mmap_entries;
    boot_info->mmap_count = mmap_count;
    boot_info->mmap_entry_size = sizeof(boot_mmap_entry_t);
    boot_info->fb.phys_addr = fb_base;
    boot_info->fb.virt_addr = 0;  /* Will be mapped by kernel */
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
    boot_info->bootloader_type = 1;  /* UEFI */

    /* Print boot info */
    efi_print(st, u"Boot info prepared\r\n");

    /* Exit boot services: refresh the memory map right before exiting,
       since every allocation above invalidated the previous map key. */
    efi_print(st, u"Calling ExitBootServices...\r\n");
    EFI_STATUS exit_status = EFI_SUCCESS;
    for (int attempt = 0; attempt < 8; attempt++) {
        /* Re-fetch map to get a fresh key; buffer has slack for growth */
        UINTN freshSize = memMapSize;
        bs->GetMemoryMap(&freshSize, memMapBuffer, &mapKey, &descSize, &descVersion);
        exit_status = bs->ExitBootServices(ImageHandle, mapKey);
        if (exit_status == EFI_SUCCESS) break;
        efi_print(st, u"ExitBootServices retry\r\n");
    }
    if (exit_status != EFI_SUCCESS) {
        efi_print(st, u"ExitBootServices failed permanently\r\n");
        for (;;) __asm__ volatile ("hlt");
    }
    efi_print(st, u"Boot services exited\r\n");

    /* Jump to kernel with boot_info pointer in RDI.
       efi_main_c uses the MS ABI (arg would go in RCX), but the kernel
       entry stub expects the System V AMD64 ABI (RDI). Do the move
       explicitly and tail-jump. */
    void *kernel_entry_addr = (void *)0x100000;
    __asm__ volatile(
        "movq %0, %%rdi\n\t"
        "jmp *%1\n\t"
        :: "r"(boot_info), "r"(kernel_entry_addr)
        : "rdi", "memory");
    __builtin_unreachable();

    for (;;) {
        __asm__ volatile ("hlt");
    }
    return EFI_SUCCESS;
}