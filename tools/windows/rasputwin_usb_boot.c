/*
 * RasPutWin Smart USB Boot Shim (\EFI\Boot\bootaa64.efi -> RasPutWinUsbBoot.efi)
 *
 * Implements standard Microsoft x86_64 ISO / cdboot.efi behavior on Raspberry Pi 5:
 *   1. Connects all UEFI block/PCIe/NVMe/USB/HID controllers so NVMe SSDs, USB SSDs,
 *      SD cards, and USB keyboards are guaranteed enumerated even under minimal BDS.
 *   2. Scans all non-installer SimpleFileSystem volumes for an existing Windows
 *      installation (\EFI\Microsoft\Boot\bootmgfw.efi).
 *   3. If NO existing Windows installation is found:
 *      -> Immediately launches Windows Setup (\EFI\Boot\winpe_bootaa64.efi).
 *   4. If an existing Windows installation IS found:
 *      -> Clears the GOP boot splash screen into high-contrast text mode, displays
 *         "Press any key to boot from USB..." with a live 10-second countdown:
 *           - Key pressed within 10s -> boots Windows Setup from USB.
 *           - Timeout expires        -> boots installed Windows from target disk.
 *
 * Copyright (c) 2026, RasPutWin Project.
 * SPDX-License-Identifier: BSD-2-Clause-Patent
 */

#define NULL ((VOID *)0)
#define EFI_SUCCESS 0ULL
#define EFI_BOOT_SERVICES_DATA 2
#define ALL_HANDLES 0
#define BY_PROTOCOL 2
#define EFI_FILE_MODE_READ 1ULL
#define EFI_TEXT_ATTR_WHITE_ON_BLACK 0x0FULL
#define EFI_TEXT_ATTR_CYAN_ON_BLACK  0x0BULL
#define EFI_TEXT_ATTR_YELLOW_ON_BLACK 0x0EULL
#define RASPUTWIN_USB_BOOT_VERSION   "1.0.0"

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
typedef UINTN              EFI_TPL;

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

typedef struct {
    UINT16 ScanCode;
    CHAR16 UnicodeChar;
} EFI_INPUT_KEY;

typedef struct _EFI_SIMPLE_TEXT_INPUT_PROTOCOL EFI_SIMPLE_TEXT_INPUT_PROTOCOL;
struct _EFI_SIMPLE_TEXT_INPUT_PROTOCOL {
    EFI_STATUS (*Reset)(EFI_SIMPLE_TEXT_INPUT_PROTOCOL *This, BOOLEAN ExtendedVerification);
    EFI_STATUS (*ReadKeyStroke)(EFI_SIMPLE_TEXT_INPUT_PROTOCOL *This, EFI_INPUT_KEY *Key);
    VOID       *WaitForKey;
};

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
    UINT8 Type;
    UINT8 SubType;
    UINT8 Length[2];
} EFI_DEVICE_PATH_PROTOCOL;

typedef struct _EFI_FILE_PROTOCOL EFI_FILE_PROTOCOL;
struct _EFI_FILE_PROTOCOL {
    UINT64     Revision;
    EFI_STATUS (*Open)(EFI_FILE_PROTOCOL *This, EFI_FILE_PROTOCOL **NewHandle, CHAR16 *FileName, UINT64 OpenMode, UINT64 Attributes);
    EFI_STATUS (*Close)(EFI_FILE_PROTOCOL *This);
    VOID       *Delete;
    VOID       *Read;
    VOID       *Write;
    VOID       *GetPosition;
    VOID       *SetPosition;
    VOID       *GetInfo;
    VOID       *SetInfo;
    VOID       *Flush;
    VOID       *OpenEx;
    VOID       *ReadEx;
    VOID       *WriteEx;
    VOID       *FlushEx;
};

typedef struct _EFI_SIMPLE_FILE_SYSTEM_PROTOCOL EFI_SIMPLE_FILE_SYSTEM_PROTOCOL;
struct _EFI_SIMPLE_FILE_SYSTEM_PROTOCOL {
    UINT64     Revision;
    EFI_STATUS (*OpenVolume)(EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *This, EFI_FILE_PROTOCOL **Root);
};

typedef struct {
    EFI_TABLE_HEADER Hdr;
    VOID *RaiseTPL;
    VOID *RestoreTPL;
    VOID *AllocatePages;
    VOID *FreePages;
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
    EFI_STATUS (*LoadImage)(BOOLEAN BootPolicy, EFI_HANDLE ParentImageHandle, EFI_DEVICE_PATH_PROTOCOL *DevicePath, VOID *SourceBuffer, UINTN SourceSize, EFI_HANDLE *ImageHandle);
    EFI_STATUS (*StartImage)(EFI_HANDLE ImageHandle, UINTN *ExitDataSize, CHAR16 **ExitData);
    VOID *Exit;
    VOID *UnloadImage;
    VOID *ExitBootServices;
    VOID *GetNextMonotonicCount;
    EFI_STATUS (*Stall)(UINTN Microseconds);
    EFI_STATUS (*SetWatchdogTimer)(UINTN Timeout, UINT64 WatchdogCode, UINTN DataSize, CHAR16 *WatchdogData);
    EFI_STATUS (*ConnectController)(EFI_HANDLE ControllerHandle, EFI_HANDLE *DriverImageHandle, EFI_DEVICE_PATH_PROTOCOL *RemainingDevicePath, BOOLEAN Recursive);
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
    EFI_SIMPLE_TEXT_INPUT_PROTOCOL  *ConIn;
    EFI_HANDLE                      ConsoleOutHandle;
    EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *ConOut;
    EFI_HANDLE                      StandardErrorHandle;
    EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *StdErr;
    VOID                            *RuntimeServices;
    EFI_BOOT_SERVICES               *BootServices;
} EFI_SYSTEM_TABLE;

typedef struct {
    UINT32                   Revision;
    EFI_HANDLE               ParentHandle;
    EFI_SYSTEM_TABLE         *SystemTable;
    EFI_HANDLE               DeviceHandle;
    EFI_DEVICE_PATH_PROTOCOL *FilePath;
    VOID                     *Reserved;
    UINT32                   LoadOptionsSize;
    VOID                     *LoadOptions;
    VOID                     *ImageBase;
    UINT64                   ImageSize;
    UINT32                   ImageCodeType;
    UINT32                   ImageDataType;
    VOID                     *Unload;
} EFI_LOADED_IMAGE_PROTOCOL;

static EFI_GUID gLoadedImageGuid = { 0x5B1B31A1, 0x9562, 0x11D2, { 0x8E, 0x3F, 0x00, 0xA0, 0xC9, 0x69, 0x72, 0x3B } };
static EFI_GUID gDevicePathGuid  = { 0x09576E91, 0x6D3F, 0x11D2, { 0x8E, 0x39, 0x00, 0xA0, 0xC9, 0x69, 0x72, 0x3B } };
static EFI_GUID gSimpleFsGuid    = { 0x964E5B22, 0x6459, 0x11D2, { 0x8E, 0x39, 0x00, 0xA0, 0xC9, 0x69, 0x72, 0x3B } };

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

static UINTN StrLen16(const CHAR16 *s) {
    UINTN len = 0;
    while (s[len] != 0) {
        len++;
    }
    return len;
}

static VOID ConnectAllControllers(EFI_BOOT_SERVICES *BS) {
    if (BS == NULL || BS->LocateHandleBuffer == NULL || BS->ConnectController == NULL) {
        return;
    }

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

static BOOLEAN FileExistsOnRoot(EFI_FILE_PROTOCOL *Root, CHAR16 *Path) {
    EFI_FILE_PROTOCOL *File = NULL;
    if (Root->Open(Root, &File, Path, EFI_FILE_MODE_READ, 0) == EFI_SUCCESS && File != NULL) {
        File->Close(File);
        return 1;
    }
    return 0;
}

static EFI_DEVICE_PATH_PROTOCOL *BuildFileDevicePath(EFI_BOOT_SERVICES *BS, EFI_HANDLE DeviceHandle, const CHAR16 *FilePath) {
    EFI_DEVICE_PATH_PROTOCOL *BaseDp = NULL;
    if (BS->HandleProtocol(DeviceHandle, &gDevicePathGuid, (VOID **)&BaseDp) != EFI_SUCCESS || BaseDp == NULL) {
        return NULL;
    }

    UINTN PrefixLen = 0;
    EFI_DEVICE_PATH_PROTOCOL *Node = BaseDp;
    while (!(Node->Type == 0x7F && Node->SubType == 0xFF)) {
        UINTN NodeLen = (UINTN)Node->Length[0] | ((UINTN)Node->Length[1] << 8);
        if (NodeLen < 4) {
            return NULL;
        }
        PrefixLen += NodeLen;
        Node = (EFI_DEVICE_PATH_PROTOCOL *)((UINT8 *)Node + NodeLen);
    }

    UINTN PathBytes = (StrLen16(FilePath) + 1) * 2;
    UINT16 FileNodeLen = (UINT16)(4 + PathBytes);
    UINTN TotalLen = PrefixLen + FileNodeLen + 4;

    UINT8 *Buf = NULL;
    if (BS->AllocatePool(EFI_BOOT_SERVICES_DATA, TotalLen, (VOID **)&Buf) != EFI_SUCCESS || Buf == NULL) {
        return NULL;
    }

    memcpy(Buf, BaseDp, PrefixLen);

    UINT8 *FileNode = Buf + PrefixLen;
    FileNode[0] = 0x04; // MEDIA_DEVICE_PATH
    FileNode[1] = 0x04; // MEDIA_FILEPATH_DP
    FileNode[2] = (UINT8)(FileNodeLen & 0xFF);
    FileNode[3] = (UINT8)((FileNodeLen >> 8) & 0xFF);
    memcpy(FileNode + 4, FilePath, PathBytes);

    UINT8 *EndNode = FileNode + FileNodeLen;
    EndNode[0] = 0x7F; // END_DEVICE_PATH_TYPE
    EndNode[1] = 0xFF; // END_ENTIRE_DEVICE_PATH_SUBTYPE
    EndNode[2] = 4;
    EndNode[3] = 0;

    return (EFI_DEVICE_PATH_PROTOCOL *)Buf;
}

static EFI_STATUS BootFileOnHandle(EFI_HANDLE ImageHandle, EFI_BOOT_SERVICES *BS, EFI_HANDLE DeviceHandle, const CHAR16 *FilePath) {
    EFI_DEVICE_PATH_PROTOCOL *DevPath = BuildFileDevicePath(BS, DeviceHandle, FilePath);
    if (DevPath == NULL) {
        return 1;
    }

    EFI_HANDLE ChildHandle = NULL;
    EFI_STATUS Status = BS->LoadImage(0, ImageHandle, DevPath, NULL, 0, &ChildHandle);
    BS->FreePool(DevPath);
    if (Status != EFI_SUCCESS || ChildHandle == NULL) {
        return Status ? Status : 1;
    }

    UINTN ExitDataSize = 0;
    CHAR16 *ExitData = NULL;
    Status = BS->StartImage(ChildHandle, &ExitDataSize, &ExitData);
    if (ExitData != NULL) {
        BS->FreePool(ExitData);
    }
    return Status;
}

static VOID ConPrint(EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *ConOut, CHAR16 *Str) {
    if (ConOut != NULL && ConOut->OutputString != NULL) {
        ConOut->OutputString(ConOut, Str);
    }
}

EFI_STATUS EfiMain(EFI_HANDLE ImageHandle, EFI_SYSTEM_TABLE *SystemTable) {
    EFI_BOOT_SERVICES *BS = SystemTable->BootServices;
    EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *ConOut = SystemTable->ConOut;
    EFI_SIMPLE_TEXT_INPUT_PROTOCOL *ConIn;

    BS->SetWatchdogTimer(0, 0, 0, NULL);

    EFI_LOADED_IMAGE_PROTOCOL *LoadedImage = NULL;
    if (BS->HandleProtocol(ImageHandle, &gLoadedImageGuid, (VOID **)&LoadedImage) != EFI_SUCCESS || LoadedImage == NULL) {
        return EFI_SUCCESS;
    }

    EFI_HANDLE SelfHandle = LoadedImage->DeviceHandle;

    /*
     * Ensure PCIe NVMe, USB SSD, SD/MMC, and USB HID keyboard controllers are
     * connected even when UEFI BootDiscoveryPolicy is set to Minimal.
     */
    ConnectAllControllers(BS);
    ConOut = SystemTable->ConOut;
    ConIn  = SystemTable->ConIn;

    EFI_HANDLE TargetHandle = NULL;
    UINTN HandleCount = 0;
    EFI_HANDLE *Handles = NULL;
    if (BS->LocateHandleBuffer(BY_PROTOCOL, &gSimpleFsGuid, NULL, &HandleCount, &Handles) == EFI_SUCCESS && Handles != NULL) {
        for (UINTN i = 0; i < HandleCount; ++i) {
            if (Handles[i] == SelfHandle) {
                continue;
            }
            EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *Fs = NULL;
            EFI_FILE_PROTOCOL *Root = NULL;
            if (BS->HandleProtocol(Handles[i], &gSimpleFsGuid, (VOID **)&Fs) == EFI_SUCCESS && Fs != NULL) {
                if (Fs->OpenVolume(Fs, &Root) == EFI_SUCCESS && Root != NULL) {
                    BOOLEAN HasWindows  = FileExistsOnRoot(Root, L"\\EFI\\Microsoft\\Boot\\bootmgfw.efi");
                    BOOLEAN IsInstaller = FileExistsOnRoot(Root, L"\\sources\\boot.wim") ||
                                          FileExistsOnRoot(Root, L"\\EFI\\Boot\\winpe_bootaa64.efi");
                    Root->Close(Root);
                    if (HasWindows && !IsInstaller) {
                        TargetHandle = Handles[i];
                        break;
                    }
                }
            }
        }
        BS->FreePool(Handles);
    }

    if (TargetHandle == NULL) {
        return BootFileOnHandle(ImageHandle, BS, SelfHandle, L"\\EFI\\Boot\\winpe_bootaa64.efi");
    }

    /* Drain any residual keystrokes buffered during firmware splash */
    if (ConIn != NULL) {
        if (ConIn->Reset != NULL) {
            ConIn->Reset(ConIn, 0);
        }
        if (ConIn->ReadKeyStroke != NULL) {
            EFI_INPUT_KEY StaleKey;
            while (ConIn->ReadKeyStroke(ConIn, &StaleKey) == EFI_SUCCESS) {
                /* discard */
            }
        }
    }

    /* Switch out of GOP boot splash into crisp white-on-black text console */
    if (ConOut != NULL) {
        if (ConOut->SetAttribute != NULL) {
            ConOut->SetAttribute(ConOut, EFI_TEXT_ATTR_WHITE_ON_BLACK);
        }
        if (ConOut->ClearScreen != NULL) {
            ConOut->ClearScreen(ConOut);
        }
        if (ConOut->EnableCursor != NULL) {
            ConOut->EnableCursor(ConOut, 1);
        }
        if (ConOut->SetAttribute != NULL) {
            ConOut->SetAttribute(ConOut, EFI_TEXT_ATTR_CYAN_ON_BLACK);
        }
    }

    ConPrint(ConOut, L"\r\n");
    ConPrint(ConOut, L"  ====================================================================\r\n");
    ConPrint(ConOut, L"    RasPutWin UEFI Boot - Existing Windows 11 Installation Detected\r\n");
    ConPrint(ConOut, L"  ====================================================================\r\n\r\n");

    if (ConOut != NULL && ConOut->SetAttribute != NULL) {
        ConOut->SetAttribute(ConOut, EFI_TEXT_ATTR_WHITE_ON_BLACK);
    }
    ConPrint(ConOut, L"  If you do nothing, Raspberry Pi 5 will continue booting your\r\n");
    ConPrint(ConOut, L"  installed Windows 11 system drive automatically.\r\n\r\n");

    if (ConOut != NULL && ConOut->SetAttribute != NULL) {
        ConOut->SetAttribute(ConOut, EFI_TEXT_ATTR_YELLOW_ON_BLACK);
    }

    BOOLEAN KeyPressed = 0;
    for (UINTN sec = 10; sec > 0 && !KeyPressed; --sec) {
        CHAR16 LineBuf[64];
        CHAR16 *p = LineBuf;
        const CHAR16 *prefix = L"\r  Press any key to boot from USB... ";
        while (*prefix != 0) {
            *p++ = *prefix++;
        }
        if (sec >= 10) {
            *p++ = (CHAR16)(L'0' + (sec / 10));
            *p++ = (CHAR16)(L'0' + (sec % 10));
        } else {
            *p++ = (CHAR16)(L'0' + sec);
        }
        *p++ = L's';
        *p++ = L' ';
        *p++ = L' ';
        *p   = 0;
        ConPrint(ConOut, LineBuf);

        /* Poll keyboard 20 times per second (50 ms * 20 = 1.0 s per step) */
        for (UINTN tick = 0; tick < 20; ++tick) {
            EFI_INPUT_KEY Key;
            if (ConIn != NULL && ConIn->ReadKeyStroke != NULL && ConIn->ReadKeyStroke(ConIn, &Key) == EFI_SUCCESS) {
                KeyPressed = 1;
                break;
            }
            BS->Stall(50000);
        }
    }

    if (ConOut != NULL && ConOut->SetAttribute != NULL) {
        ConOut->SetAttribute(ConOut, EFI_TEXT_ATTR_WHITE_ON_BLACK);
    }
    ConPrint(ConOut, L"\r\n\r\n");

    if (KeyPressed) {
        ConPrint(ConOut, L"  Booting Windows 11 Setup from USB...\r\n");
        return BootFileOnHandle(ImageHandle, BS, SelfHandle, L"\\EFI\\Boot\\winpe_bootaa64.efi");
    }

    ConPrint(ConOut, L"  Booting installed Windows 11...\r\n");
    EFI_STATUS Status = BootFileOnHandle(ImageHandle, BS, TargetHandle, L"\\EFI\\Microsoft\\Boot\\bootmgfw.efi");
    if (Status != EFI_SUCCESS) {
        Status = BootFileOnHandle(ImageHandle, BS, TargetHandle, L"\\EFI\\Boot\\bootaa64.efi");
    }
    return Status;
}
