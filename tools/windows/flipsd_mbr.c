/*
 * FlipSdMbr.efi - Safe UEFI Shell utility to restore Raspberry Pi OS SD boot
 * partition MBR type (0x83 -> 0x0C) from UEFI without modifying NVMe or USB.
 *
 * Copyright (c) 2026, RasPutWin Project.
 * SPDX-License-Identifier: BSD-2-Clause-Patent
 */

#define NULL ((VOID *)0)
#define EFI_SUCCESS 0ULL
#define EFI_NOT_FOUND 0x800000000000000EULL
#define EFI_ALLOCATE_ANY_PAGES 0U
#define EFI_BOOT_SERVICES_DATA 2U
#define BY_PROTOCOL 2U
#define ALL_HANDLES 0U

typedef unsigned char      UINT8;
typedef unsigned short     UINT16;
typedef unsigned int       UINT32;
typedef unsigned long long UINT64;
typedef unsigned long long UINTN;
typedef unsigned short     CHAR16;
typedef unsigned char      BOOLEAN;
typedef void               VOID;
typedef UINTN              EFI_STATUS;
typedef VOID               *EFI_HANDLE;
typedef UINT64             EFI_PHYSICAL_ADDRESS;

typedef struct {
    UINT32 Data1;
    UINT16 Data2;
    UINT16 Data3;
    UINT8  Data4[8];
} EFI_GUID;

typedef struct {
    UINT64 Signature;
    UINT32 Revision;
    UINT32 HeaderSize;
    UINT32 CRC32;
    UINT32 Reserved;
} EFI_TABLE_HEADER;

typedef struct _EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL;
struct _EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL {
    EFI_STATUS (*Reset)(EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *This, BOOLEAN ExtendedVerification);
    EFI_STATUS (*OutputString)(EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *This, CHAR16 *String);
    VOID       *TestString;
    VOID       *QueryMode;
    VOID       *SetMode;
    EFI_STATUS (*SetAttribute)(EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *This, UINTN Attribute);
    EFI_STATUS (*ClearScreen)(EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *This);
    EFI_STATUS (*SetCursorPosition)(EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *This, UINTN Column, UINTN Row);
    EFI_STATUS (*EnableCursor)(EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *This, BOOLEAN Visible);
    VOID       *Mode;
};

typedef struct {
    UINT32  MediaId;
    BOOLEAN RemovableMedia;
    BOOLEAN MediaPresent;
    BOOLEAN LogicalPartition;
    BOOLEAN ReadOnly;
    BOOLEAN WriteCaching;
    UINT32  BlockSize;
    UINT32  IoAlign;
    UINT64  LastBlock;
} EFI_BLOCK_IO_MEDIA;

typedef struct _EFI_BLOCK_IO_PROTOCOL EFI_BLOCK_IO_PROTOCOL;
struct _EFI_BLOCK_IO_PROTOCOL {
    UINT64             Revision;
    EFI_BLOCK_IO_MEDIA *Media;
    EFI_STATUS (*Reset)(EFI_BLOCK_IO_PROTOCOL *This, BOOLEAN ExtendedVerification);
    EFI_STATUS (*ReadBlocks)(EFI_BLOCK_IO_PROTOCOL *This, UINT32 MediaId, UINT64 Lba, UINTN BufferSize, VOID *Buffer);
    EFI_STATUS (*WriteBlocks)(EFI_BLOCK_IO_PROTOCOL *This, UINT32 MediaId, UINT64 Lba, UINTN BufferSize, VOID *Buffer);
    EFI_STATUS (*FlushBlocks)(EFI_BLOCK_IO_PROTOCOL *This);
};

typedef struct {
    EFI_TABLE_HEADER Hdr;
    VOID *RaiseTPL;
    VOID *RestoreTPL;
    EFI_STATUS (*AllocatePages)(UINT32 Type, UINT32 MemoryType, UINTN Pages, EFI_PHYSICAL_ADDRESS *Memory);
    EFI_STATUS (*FreePages)(EFI_PHYSICAL_ADDRESS Memory, UINTN Pages);
    VOID *GetMemoryMap;
    EFI_STATUS (*AllocatePool)(UINT32 PoolType, UINTN Size, VOID **Buffer);
    EFI_STATUS (*FreePool)(VOID *Buffer);
    VOID *CreateEvent;
    VOID *SetTimer;
    VOID *WaitForEvent;
    VOID *SignalEvent;
    VOID *CloseEvent;
    VOID *CheckEvent;
    VOID *InstallProtocolInterface;
    VOID *ReinstallProtocolInterface;
    VOID *UninstallProtocolInterface;
    EFI_STATUS (*HandleProtocol)(EFI_HANDLE Handle, EFI_GUID *Protocol, VOID **Interface);
    VOID *Reserved;
    VOID *RegisterProtocolNotify;
    VOID *LocateHandle;
    VOID *LocateDevicePath;
    VOID *InstallConfigurationTable;
    VOID *LoadImage;
    VOID *StartImage;
    VOID *Exit;
    VOID *UnloadImage;
    VOID *ExitBootServices;
    VOID *GetNextMonotonicCount;
    EFI_STATUS (*Stall)(UINTN Microseconds);
    EFI_STATUS (*SetWatchdogTimer)(UINTN Timeout, UINT64 WatchdogCode, UINTN DataSize, CHAR16 *WatchdogData);
    EFI_STATUS (*ConnectController)(EFI_HANDLE ControllerHandle, EFI_HANDLE *DriverImageHandle, VOID *RemainingDevicePath, BOOLEAN Recursive);
    VOID *DisconnectController;
    VOID *OpenProtocol;
    VOID *CloseProtocol;
    VOID *OpenProtocolInformation;
    VOID *ProtocolsPerHandle;
    EFI_STATUS (*LocateHandleBuffer)(UINT32 SearchType, EFI_GUID *Protocol, VOID *SearchKey, UINTN *NoHandles, EFI_HANDLE **Buffer);
    VOID *LocateProtocol;
} EFI_BOOT_SERVICES;

typedef struct {
    EFI_TABLE_HEADER                Hdr;
    CHAR16                          *FirmwareVendor;
    UINT32                          FirmwareRevision;
    EFI_HANDLE                      ConsoleInHandle;
    VOID                            *ConIn;
    EFI_HANDLE                      ConsoleOutHandle;
    EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *ConOut;
    EFI_HANDLE                      StandardErrorHandle;
    EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *StdErr;
    VOID                            *RuntimeServices;
    EFI_BOOT_SERVICES               *BootServices;
} EFI_SYSTEM_TABLE;

static EFI_GUID gBlockIoGuid = { 0x964E5B21, 0x6459, 0x11D2, { 0x8E, 0x39, 0x00, 0xA0, 0xC9, 0x69, 0x72, 0x3B } };

#pragma function(memcpy, memset)
void *memcpy(void *dst, const void *src, unsigned long long n) {
    UINT8 *d = (UINT8 *)dst;
    const UINT8 *s = (const UINT8 *)src;
    while (n--) {
        *d++ = *s++;
    }
    return dst;
}

void *memset(void *dst, int val, unsigned long long n) {
    UINT8 *d = (UINT8 *)dst;
    UINT8 v = (UINT8)val;
    while (n--) {
        *d++ = v;
    }
    return dst;
}

static VOID PrintStr(EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *ConOut, CHAR16 *s) {
    if (ConOut != NULL && ConOut->OutputString != NULL) {
        ConOut->OutputString(ConOut, s);
    }
}

static VOID PrintHexByte(EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *ConOut, UINT8 val) {
    CHAR16 buf[5];
    static const CHAR16 hex[] = L"0123456789ABCDEF";
    buf[0] = L'0';
    buf[1] = L'x';
    buf[2] = hex[(val >> 4) & 0xF];
    buf[3] = hex[val & 0xF];
    buf[4] = 0;
    PrintStr(ConOut, buf);
}

static VOID PrintDecU64(EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *ConOut, UINT64 val) {
    CHAR16 rev[24];
    CHAR16 out[24];
    UINTN n = 0;
    if (val == 0) {
        PrintStr(ConOut, L"0");
        return;
    }
    while (val > 0 && n < 22) {
        rev[n++] = (CHAR16)(L'0' + (val % 10ULL));
        val /= 10ULL;
    }
    for (UINTN i = 0; i < n; ++i) {
        out[i] = rev[n - 1 - i];
    }
    out[n] = 0;
    PrintStr(ConOut, out);
}

static VOID ConnectAllControllers(EFI_BOOT_SERVICES *BS) {
    UINTN PrevCount = 0;
    for (UINTN pass = 0; pass < 4; ++pass) {
        UINTN Count = 0;
        EFI_HANDLE *Handles = NULL;
        if (BS->LocateHandleBuffer(ALL_HANDLES, NULL, NULL, &Count, &Handles) != EFI_SUCCESS || Handles == NULL) {
            break;
        }
        for (UINTN i = 0; i < Count; ++i) {
            BS->ConnectController(Handles[i], NULL, NULL, 1);
        }
        BS->FreePool(Handles);
        if (Count == PrevCount) {
            break;
        }
        PrevCount = Count;
    }
}

static BOOLEAN IsEfiPartHeader(const UINT8 *lba1) {
    static const UINT8 sig[8] = { 'E', 'F', 'I', ' ', 'P', 'A', 'R', 'T' };
    for (UINTN i = 0; i < 8; ++i) {
        if (lba1[i] != sig[i]) {
            return 0;
        }
    }
    return 1;
}

EFI_STATUS EfiMain(EFI_HANDLE ImageHandle, EFI_SYSTEM_TABLE *SystemTable) {
    (VOID)ImageHandle;
    if (SystemTable == NULL || SystemTable->BootServices == NULL) {
        return EFI_NOT_FOUND;
    }

    EFI_BOOT_SERVICES *BS = SystemTable->BootServices;
    EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *ConOut = SystemTable->ConOut;

    PrintStr(ConOut, L"[FlipSdMbr] Connecting controllers...\r\n");
    ConnectAllControllers(BS);

    EFI_PHYSICAL_ADDRESS bufAddr = 0;
    EFI_PHYSICAL_ADDRESS verifyAddr = 0;
    if (BS->AllocatePages(EFI_ALLOCATE_ANY_PAGES, EFI_BOOT_SERVICES_DATA, 1, &bufAddr) != EFI_SUCCESS ||
        BS->AllocatePages(EFI_ALLOCATE_ANY_PAGES, EFI_BOOT_SERVICES_DATA, 1, &verifyAddr) != EFI_SUCCESS) {
        PrintStr(ConOut, L"[FlipSdMbr] ERROR: AllocatePages failed\r\n");
        return EFI_NOT_FOUND;
    }

    UINT8 *buf = (UINT8 *)(UINTN)bufAddr;
    UINT8 *verifyBuf = (UINT8 *)(UINTN)verifyAddr;

    UINTN Count = 0;
    EFI_HANDLE *Handles = NULL;
    if (BS->LocateHandleBuffer(BY_PROTOCOL, &gBlockIoGuid, NULL, &Count, &Handles) != EFI_SUCCESS || Handles == NULL) {
        PrintStr(ConOut, L"[FlipSdMbr] ERROR: No BlockIo handles found\r\n");
        BS->FreePages(bufAddr, 1);
        BS->FreePages(verifyAddr, 1);
        return EFI_NOT_FOUND;
    }

    EFI_STATUS finalStatus = EFI_NOT_FOUND;
    const UINT64 minBytes = (25ULL << 30);
    const UINT64 maxBytes = (35ULL << 30);

    for (UINTN i = 0; i < Count; ++i) {
        EFI_BLOCK_IO_PROTOCOL *Bio = NULL;
        if (BS->HandleProtocol(Handles[i], &gBlockIoGuid, (VOID **)&Bio) != EFI_SUCCESS || Bio == NULL || Bio->Media == NULL) {
            continue;
        }
        EFI_BLOCK_IO_MEDIA *M = Bio->Media;
        if (!M->MediaPresent || M->LogicalPartition || M->ReadOnly || M->BlockSize != 512) {
            continue;
        }

        UINT64 totalBytes = (M->LastBlock + 1ULL) * 512ULL;
        UINT64 totalMiB = totalBytes >> 20;
        PrintStr(ConOut, L"[FlipSdMbr] Disk handle MiB=");
        PrintDecU64(ConOut, totalMiB);
        PrintStr(ConOut, L"\r\n");

        if (totalBytes <= minBytes || totalBytes >= maxBytes) {
            continue;
        }

        memset(buf, 0, 4096);
        EFI_STATUS st = Bio->ReadBlocks(Bio, M->MediaId, 0, 1024, buf);
        if (st != EFI_SUCCESS) {
            PrintStr(ConOut, L"[FlipSdMbr] ReadBlocks LBA 0..1 failed\r\n");
            continue;
        }

        if (buf[510] != 0x55 || buf[511] != 0xAA) {
            PrintStr(ConOut, L"[FlipSdMbr] Skip: invalid MBR signature\r\n");
            continue;
        }
        if (IsEfiPartHeader(buf + 512) || buf[0x1C2] == 0xEE) {
            PrintStr(ConOut, L"[FlipSdMbr] Skip: GPT disk detected\r\n");
            continue;
        }

        UINT8 p1Type = buf[0x1C2];
        UINT8 p2Type = buf[0x1CE + 4];
        PrintStr(ConOut, L"[FlipSdMbr] Candidate MBR p1=");
        PrintHexByte(ConOut, p1Type);
        PrintStr(ConOut, L" p2=");
        PrintHexByte(ConOut, p2Type);
        PrintStr(ConOut, L"\r\n");

        if (p2Type != 0x83 || (p1Type != 0x83 && p1Type != 0x0C)) {
            PrintStr(ConOut, L"[FlipSdMbr] Skip: unexpected partition types\r\n");
            continue;
        }

        if (p1Type == 0x0C) {
            PrintStr(ConOut, L"[FlipSdMbr] SUCCESS: p1 already 0x0C\r\n");
            finalStatus = EFI_SUCCESS;
            break;
        }

        buf[0x1C2] = 0x0C;
        st = Bio->WriteBlocks(Bio, M->MediaId, 0, 512, buf);
        if (st != EFI_SUCCESS) {
            PrintStr(ConOut, L"[FlipSdMbr] ERROR: WriteBlocks failed\r\n");
            continue;
        }
        if (Bio->FlushBlocks != NULL) {
            Bio->FlushBlocks(Bio);
        }

        memset(verifyBuf, 0, 4096);
        st = Bio->ReadBlocks(Bio, M->MediaId, 0, 512, verifyBuf);
        if (st != EFI_SUCCESS) {
            PrintStr(ConOut, L"[FlipSdMbr] ERROR: Readback failed\r\n");
            continue;
        }

        PrintStr(ConOut, L"[FlipSdMbr] Readback p1=");
        PrintHexByte(ConOut, verifyBuf[0x1C2]);
        PrintStr(ConOut, L"\r\n");

        if (verifyBuf[0x1C2] == 0x0C) {
            PrintStr(ConOut, L"[FlipSdMbr] SUCCESS: flipped SD p1 to 0x0C\r\n");
            finalStatus = EFI_SUCCESS;
            break;
        }
    }

    BS->FreePool(Handles);
    BS->FreePages(bufAddr, 1);
    BS->FreePages(verifyAddr, 1);

    if (finalStatus != EFI_SUCCESS) {
        PrintStr(ConOut, L"[FlipSdMbr] FAILED: target SD MBR not updated\r\n");
    }
    return finalStatus;
}
