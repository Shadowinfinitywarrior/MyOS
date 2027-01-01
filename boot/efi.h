#ifndef EFI_H
#define EFI_H
#include "../include/types.h"
#define EFIAPI __attribute__((ms_abi))
typedef uint64_t EFI_STATUS;
typedef void *EFI_HANDLE;
typedef uint64_t EFI_PHYSICAL_ADDRESS;
typedef uint64_t UINTN;
typedef uint64_t UINT64;
typedef uint32_t UINT32;
typedef uint16_t CHAR16;
typedef uint8_t BOOLEAN;
typedef uint8_t UINT8;
typedef void VOID;
typedef void *EFI_EVENT;
typedef void (*EFI_EVENT_NOTIFY)(EFI_EVENT, void *);
#define EFI_SUCCESS 0
#define EFI_LOAD_OPTION_NONE 0
typedef struct { uint32_t Type; uint32_t Pad; EFI_PHYSICAL_ADDRESS PhysicalStart; EFI_PHYSICAL_ADDRESS VirtualStart; uint64_t NumberOfPages; uint64_t Attribute; } EFI_MEMORY_DESCRIPTOR;
typedef struct {
    EFI_STATUS (EFIAPI *Reset)(void *This, BOOLEAN ExtendedVerification);
    EFI_STATUS (EFIAPI *OutputString)(void *This, CHAR16 *String);
    EFI_STATUS (EFIAPI *TestString)(void *This, CHAR16 *String);
} EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL;

typedef struct EFI_GUID {
    uint32_t Data1;
    uint16_t Data2;
    uint16_t Data3;
    uint8_t Data4[8];
} EFI_GUID;

typedef struct {
    EFI_GUID VendorGuid;
    void *VendorTable;
} EFI_CONFIGURATION_TABLE;

typedef struct EFI_LOADED_IMAGE_PROTOCOL EFI_LOADED_IMAGE_PROTOCOL;
typedef struct EFI_FILE_PROTOCOL EFI_FILE_PROTOCOL;
typedef struct EFI_SIMPLE_FILE_SYSTEM_PROTOCOL EFI_SIMPLE_FILE_SYSTEM_PROTOCOL;

typedef struct {
    uint64_t Signature;
    uint32_t Revision;
    uint32_t HeaderSize;
    uint32_t Crc32;
    uint32_t Reserved;
} EFI_TABLE_HEADER;

struct EFI_BOOT_SERVICES {
    EFI_TABLE_HEADER Hdr;
    EFI_STATUS (EFIAPI *RaiseTPL)(UINTN);
    EFI_STATUS (EFIAPI *RestoreTPL)(UINTN);
    EFI_STATUS (EFIAPI *AllocatePages)(UINT32, UINT32, UINTN, EFI_PHYSICAL_ADDRESS *);
    EFI_STATUS (EFIAPI *FreePages)(EFI_PHYSICAL_ADDRESS, UINTN);
    EFI_STATUS (EFIAPI *GetMemoryMap)(UINTN *, EFI_MEMORY_DESCRIPTOR *, UINTN *, UINTN *, UINT32 *);
    EFI_STATUS (EFIAPI *AllocatePool)(UINT32, UINTN, void **);
    EFI_STATUS (EFIAPI *FreePool)(void *);
    EFI_STATUS (EFIAPI *CreateEvent)(void);
    EFI_STATUS (EFIAPI *SetTimer)(void);
    EFI_STATUS (EFIAPI *WaitForEvent)(void);
    EFI_STATUS (EFIAPI *SignalEvent)(void);
    EFI_STATUS (EFIAPI *CloseEvent)(void);
    EFI_STATUS (EFIAPI *CheckEvent)(void);
    EFI_STATUS (EFIAPI *InstallProtocolInterface)(void);
    EFI_STATUS (EFIAPI *ReinstallProtocolInterface)(void);
    EFI_STATUS (EFIAPI *UninstallProtocolInterface)(void);
    EFI_STATUS (EFIAPI *HandleProtocol)(EFI_HANDLE, const EFI_GUID *, void **);
    VOID *Reserved;
    EFI_STATUS (EFIAPI *RegisterProtocolNotify)(const EFI_GUID *, void *, void **);
    EFI_STATUS (EFIAPI *LocateHandle)(UINT32, const EFI_GUID *, void *, UINTN *, EFI_HANDLE *);
    EFI_STATUS (EFIAPI *LocateDevicePath)(const EFI_GUID *, void **, void **);
    EFI_STATUS (EFIAPI *InstallConfigurationTable)(const EFI_GUID *, void *);
    EFI_STATUS (EFIAPI *LoadImage)(BOOLEAN, EFI_HANDLE, void *, void *, UINTN, EFI_HANDLE *);
    EFI_STATUS (EFIAPI *StartImage)(EFI_HANDLE, UINTN *, CHAR16 **);
    EFI_STATUS (EFIAPI *Exit)(EFI_HANDLE, EFI_STATUS, UINTN, CHAR16 *);
    EFI_STATUS (EFIAPI *UnloadImage)(EFI_HANDLE);
    EFI_STATUS (EFIAPI *ExitBootServices)(EFI_HANDLE, UINTN);
    EFI_STATUS (EFIAPI *GetNextHighMonotonicCount)(UINTN *);
    EFI_STATUS (EFIAPI *Stall)(UINTN);
    EFI_STATUS (EFIAPI *SetWatchdogTimer)(UINTN, UINT64, UINTN, CHAR16 *);
    EFI_STATUS (EFIAPI *ConnectController)(EFI_HANDLE, void *, void *, BOOLEAN);
    EFI_STATUS (EFIAPI *DisconnectController)(EFI_HANDLE, void *, void *);
    EFI_STATUS (EFIAPI *OpenProtocol)(EFI_HANDLE, const EFI_GUID *, void **, EFI_HANDLE, EFI_HANDLE, UINT32);
    EFI_STATUS (EFIAPI *CloseProtocol)(EFI_HANDLE, const EFI_GUID *, EFI_HANDLE, EFI_HANDLE);
    EFI_STATUS (EFIAPI *OpenProtocolInformation)(EFI_HANDLE, const EFI_GUID *, void **, UINTN *);
    EFI_STATUS (EFIAPI *ProtocolsPerHandle)(EFI_HANDLE, void **, UINTN *);
    EFI_STATUS (EFIAPI *LocateHandleBuffer)(UINT32, const EFI_GUID *, void *, UINTN *, EFI_HANDLE **);
    EFI_STATUS (EFIAPI *LocateProtocol)(const EFI_GUID *, void *, void **);
    EFI_STATUS (EFIAPI *InstallMultipleProtocolInterfaces)(void);
    EFI_STATUS (EFIAPI *UninstallMultipleProtocolInterfaces)(void);
    EFI_STATUS (EFIAPI *CalculateCrc32)(void *, UINTN, UINT32 *);
    EFI_STATUS (EFIAPI *CopyMem)(void *, const void *, UINTN);
    EFI_STATUS (EFIAPI *SetMem)(void *, UINTN, UINT8);
    EFI_STATUS (EFIAPI *CreateEventEx)(UINT32, UINTN, EFI_EVENT_NOTIFY, void *, const EFI_GUID *, EFI_EVENT *);
};
typedef struct EFI_BOOT_SERVICES EFI_BOOT_SERVICES;

typedef struct {
    EFI_TABLE_HEADER Hdr;
    CHAR16 *FirmwareVendor;
    UINT32 FirmwareRevision;
    EFI_HANDLE ConsoleInHandle;
    void *ConIn;
    EFI_HANDLE ConsoleOutHandle;
    EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *ConOut;
    EFI_HANDLE StandardErrorHandle;
    void *StdErr;
    void *RuntimeServices;
    EFI_BOOT_SERVICES *BootServices;
    UINT32 NrTables;
    UINT32 Reserved2;
    EFI_CONFIGURATION_TABLE *Tables;
} EFI_SYSTEM_TABLE;
#include "../include/boot_info.h"

/* EFI Graphics Output Protocol */
typedef struct {
    uint32_t version;
    uint32_t horizontal_resolution;
    uint32_t vertical_resolution;
    uint32_t pixel_format;
    struct {
        uint32_t red_mask;
        uint32_t green_mask;
        uint32_t blue_mask;
        uint32_t reserved_mask;
    } pixel_info;
    uint32_t pixels_per_scanline;
} EFI_GRAPHICS_OUTPUT_MODE_INFORMATION;

typedef struct {
    uint32_t max_mode;
    uint32_t mode;
    EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *info;
    uint64_t size_of_info;
    uint64_t framebuffer_base;
    uint64_t framebuffer_size;
} EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE;

typedef struct {
    EFI_STATUS (EFIAPI *QueryMode)(void *This, uint32_t ModeNumber, uint64_t *SizeOfInfo, EFI_GRAPHICS_OUTPUT_MODE_INFORMATION **Info);
    EFI_STATUS (EFIAPI *SetMode)(void *This, uint32_t ModeNumber);
    EFI_STATUS (EFIAPI *Blt)(void *This, void *BltBuffer, uint32_t BltOperation, uint64_t SourceX, uint64_t SourceY, uint64_t DestinationX, uint64_t DestinationY, uint64_t Width, uint64_t Height, uint64_t Delta);
    EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE *Mode;
} EFI_GRAPHICS_OUTPUT_PROTOCOL;

#define EFI_GRAPHICS_OUTPUT_PROTOCOL_GUID \
    {0x9042a9de, 0x23dc, 0x4a38, {0x96, 0xfb, 0x7a, 0xde, 0xd0, 0x80, 0x51, 0x6a}}

#define EFI_ACPI_TABLE_GUID \
    {0x8868e871, 0xe4f1, 0x11d3, {0xbc, 0x22, 0x00, 0x80, 0xc7, 0x3c, 0x88, 0x81}}

#define EFI_ACPI_20_TABLE_GUID \
    {0x71e9d06, 0xf38a, 0x11d3, {0xbc, 0x22, 0x00, 0x80, 0xc7, 0x3c, 0x88, 0x81}}

struct EFI_LOADED_IMAGE_PROTOCOL {
    UINT32 Revision;
    UINT32 Pad0;
    EFI_HANDLE ParentHandle;
    void *SystemTable;
    EFI_HANDLE DeviceHandle;
    void *FilePath;
    void *Reserved;
    void *LoadOptions;
    UINT32 LoadOptionsSize;
    UINT32 Pad1;
    EFI_PHYSICAL_ADDRESS ImageBase;
    UINT64 ImageSize;
    UINT32 ImageCodeType;
    UINT32 ImageDataType;
    EFI_STATUS (EFIAPI *Unload)(EFI_HANDLE ImageHandle);
};

struct EFI_SIMPLE_FILE_SYSTEM_PROTOCOL {
    UINT64 Revision;
    EFI_STATUS (EFIAPI *OpenVolume)(EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *This, EFI_FILE_PROTOCOL **Root);
};

struct EFI_FILE_PROTOCOL {
    UINT64 Revision;
    EFI_STATUS (EFIAPI *Open)(EFI_FILE_PROTOCOL *This, EFI_FILE_PROTOCOL **NewHandle, CHAR16 *FileName, UINT64 OpenMode, UINT64 Attributes);
    EFI_STATUS (EFIAPI *Close)(EFI_FILE_PROTOCOL *This);
    EFI_STATUS (EFIAPI *Delete)(EFI_FILE_PROTOCOL *This);
    EFI_STATUS (EFIAPI *Read)(EFI_FILE_PROTOCOL *This, UINTN *BufferSize, void *Buffer);
    EFI_STATUS (EFIAPI *Write)(EFI_FILE_PROTOCOL *This, UINTN *BufferSize, void *Buffer);
    EFI_STATUS (EFIAPI *GetPosition)(EFI_FILE_PROTOCOL *This, UINT64 *Position);
    EFI_STATUS (EFIAPI *SetPosition)(EFI_FILE_PROTOCOL *This, UINT64 Position);
    EFI_STATUS (EFIAPI *GetInfo)(EFI_FILE_PROTOCOL *This, void *, UINTN *, void *);
    EFI_STATUS (EFIAPI *SetInfo)(EFI_FILE_PROTOCOL *This, void *, UINTN, void *);
    EFI_STATUS (EFIAPI *Flush)(EFI_FILE_PROTOCOL *This);
    EFI_STATUS (EFIAPI *OpenEx)(EFI_FILE_PROTOCOL *This, EFI_FILE_PROTOCOL **NewHandle, CHAR16 *FileName, UINT64 OpenMode, UINT64 Attributes, void *Token);
    EFI_STATUS (EFIAPI *ReadEx)(EFI_FILE_PROTOCOL *This, UINTN *BufferSize, void *Buffer, void *Token);
    EFI_STATUS (EFIAPI *WriteEx)(EFI_FILE_PROTOCOL *This, UINTN *BufferSize, void *Buffer, void *Token);
    EFI_STATUS (EFIAPI *FlushEx)(EFI_FILE_PROTOCOL *This, void *Token);
};

typedef struct {
    uint16_t ScanCode;
    CHAR16   UnicodeChar;
} EFI_INPUT_KEY;

typedef struct {
    EFI_STATUS (EFIAPI *Reset)(void *This, BOOLEAN ExtendedVerification);
    EFI_STATUS (EFIAPI *ReadKeyStroke)(void *This, EFI_INPUT_KEY *Key);
    EFI_EVENT  WaitForKey;
} EFI_SIMPLE_TEXT_INPUT_PROTOCOL;

typedef struct {
    EFI_TABLE_HEADER Hdr;
    void *GetTime;
    void *SetTime;
    void *GetWakeupTime;
    void *SetWakeupTime;
    void *SetVirtualAddressMap;
    void *ConvertPointer;
    EFI_STATUS (EFIAPI *GetVariable)(CHAR16 *VariableName, const EFI_GUID *VendorGuid,
                                     UINT32 *Attributes, UINTN *DataSize, void *Data);
} EFI_RUNTIME_SERVICES;

typedef struct {
    UINT32 Size;
    struct {
        UINT32 HeaderSize;
        uint16_t HeaderVersion;
        UINT32 PCRIndex;
        UINT32 EventType;
    } __attribute__((packed)) Header;
    UINT8 Event[1];
} __attribute__((packed)) EFI_TCG2_EVENT;

typedef struct {
    void *GetCapability;
    void *GetEventLog;
    EFI_STATUS (EFIAPI *HashLogExtendEvent)(void *This, UINT64 Flags,
                                            EFI_PHYSICAL_ADDRESS DataToHash,
                                            UINT64 DataToHashLen,
                                            EFI_TCG2_EVENT *EfiTcgEvent);
} EFI_TCG2_PROTOCOL;

#define EFI_SECURITY_VIOLATION 0x800000000000001AULL

#define EFI_FILE_MODE_READ 0x0000000000000001ULL
#define EFI_FILE_MODE_WRITE 0x0000000000000002ULL
#define EFI_FILE_MODE_CREATE 0x8000000000000000ULL
#endif
