/** @file
 *
 *  Copyright (c) 2023-2024, Mario Bălănică <mariobalanica02@gmail.com>
 *
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#include <Guid/Acpi.h>
#include <Guid/RpiPlatformFormSetGuid.h>
#include <IndustryStandard/Acpi.h>
#include <IndustryStandard/Pci.h>
#include <IndustryStandard/PeImage.h>
#include <IndustryStandard/SerialPortConsoleRedirectionTable.h>
#include <Library/AcpiLib.h>
#include <Library/ArmSmcLib.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/BoardInfoLib.h>
#include <Library/BoardRevisionHelperLib.h>
#include <Library/DebugLib.h>
#include <Library/DxeServicesTableLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PeCoffGetEntryPointLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Protocol/AcpiSystemDescriptionTable.h>
#include <Protocol/PciIo.h>
#include <Protocol/Rp1Bus.h>
#include <RpiPlatformVarStoreData.h>
#include <Rpi5McfgTable.h>
#include <ConfigVars.h>

#include "ConfigTable.h"
#include "RpiPlatformDxe.h"
#include "Peripherals.h"

//
// AcpiTables.inf
//
STATIC CONST EFI_GUID mAcpiTableFile = {
  0x7E374E25, 0x8E01, 0x4FEE, { 0x87, 0xf2, 0x39, 0x0C, 0x23, 0xC6, 0x06, 0xCD }
};

STATIC ACPI_SD_COMPAT_MODE_VARSTORE_DATA    AcpiSdCompatMode;
STATIC ACPI_SD_LIMIT_UHS_VARSTORE_DATA      AcpiSdLimitUhs;

STATIC ACPI_PCIE_ECAM_COMPAT_MODE_VARSTORE_DATA          AcpiPcieEcamCompatMode;
STATIC ACPI_PCIE_32_BIT_BAR_SPACE_SIZE_MB_VARSTORE_DATA  AcpiPcie32BitBarSpaceSizeMB;

STATIC BOOLEAN                      mIsAcpiEnabled;
STATIC EFI_ACPI_SDT_PROTOCOL        *mAcpiSdtProtocol;
STATIC EFI_ACPI_DESCRIPTION_HEADER  *mDsdtTable;

STATIC UINT64  mAcpiPciMem32Base;
STATIC UINT64  mAcpiPciMem32Size;

STATIC EFI_EXIT_BOOT_SERVICES  mOriginalExitBootServices;

typedef enum {
  AcpiOsUnknown = 0,
  AcpiOsWindows,
} ACPI_OS_BOOT_TYPE;

#define SDT_PATTERN_LEN  (AML_NAME_SEG_SIZE + 1)

//
// Simple NameOp integer patcher.
// Does not allocate memory and can be safely used at ExitBootServices.
//
STATIC
EFI_STATUS
EFIAPI
AcpiUpdateSdtNameInteger (
  IN  EFI_ACPI_DESCRIPTION_HEADER  *AcpiTable,
  IN  CHAR8                        Name[AML_NAME_SEG_SIZE],
  IN  UINTN                        Value
  )
{
  UINTN   Index;
  CHAR8   Pattern[SDT_PATTERN_LEN];
  UINT8   *SdtPtr;
  UINT32  DataSize;
  UINT32  ValueOffset;

  if (AcpiTable->Length <= SDT_PATTERN_LEN) {
    return EFI_INVALID_PARAMETER;
  }

  SdtPtr = (UINT8 *)AcpiTable;
  //
  // Do a single NameOp variable replacement. These are of the
  // form "08 XXXX SIZE VAL", where SIZE is: 0A=byte, 0B=word, 0C=dword,
  // XXXX is the name and VAL is the value.
  //
  Pattern[0] = AML_NAME_OP;
  CopyMem (Pattern + 1, Name, AML_NAME_SEG_SIZE);

  ValueOffset = SDT_PATTERN_LEN + 1;

  for (Index = 0; Index < (AcpiTable->Length - SDT_PATTERN_LEN); Index++) {
    if (CompareMem (SdtPtr + Index, Pattern, SDT_PATTERN_LEN) == 0) {
      switch (SdtPtr[Index + SDT_PATTERN_LEN]) {
        case AML_QWORD_PREFIX:
          DataSize = sizeof (UINT64);
          break;
        case AML_DWORD_PREFIX:
          DataSize = sizeof (UINT32);
          break;
        case AML_WORD_PREFIX:
          DataSize = sizeof (UINT16);
          break;
        case AML_ONE_OP:
        case AML_ZERO_OP:
          ValueOffset--;
        // Fallthrough
        case AML_BYTE_PREFIX:
          DataSize = sizeof (UINT8);
          break;
        default:
          return EFI_UNSUPPORTED;
      }

      CopyMem (SdtPtr + Index + ValueOffset, &Value, DataSize);
      return EFI_SUCCESS;
    }
  }

  return EFI_NOT_FOUND;
}

STATIC
VOID
EFIAPI
DsdtFixupStatus (
  IN EFI_ACPI_SDT_PROTOCOL    *AcpiSdtProtocol,
  IN EFI_ACPI_HANDLE          TableHandle
  )
{
  EFI_STATUS  Status;
  UINTN       Index;

  struct {
    CHAR8    *ObjectPath;
    BOOLEAN  Enabled;
  } DevStatus[] = {
    { "\\_SB.PCI0._STA", FALSE },                             // Not exposed
    { "\\_SB.PCI1._STA", mPciePlatform.Settings[1].Enabled }, // Configurable
    { "\\_SB.PCI2._STA", FALSE },                             // Reserved by RP1
  };

  for (Index = 0; Index < ARRAY_SIZE (DevStatus); Index++) {
    if (DevStatus[Index].Enabled == FALSE) {
      Status = AcpiAmlObjectUpdateInteger (AcpiSdtProtocol, TableHandle,
                  DevStatus[Index].ObjectPath, 0x0);
      if (EFI_ERROR (Status)) {
        DEBUG ((DEBUG_ERROR, "%a: Failed to patch %a. Status=%r\n",
                __func__, DevStatus[Index].ObjectPath, Status));
      }
    }
  }
}

STATIC
VOID
EFIAPI
DsdtFixupSd (
  IN EFI_ACPI_SDT_PROTOCOL    *AcpiSdtProtocol,
  IN EFI_ACPI_HANDLE          TableHandle
  )
{
  EFI_STATUS Status;

  Status = AcpiAmlObjectUpdateInteger (AcpiSdtProtocol, TableHandle,
                "\\_SB.SDCM", AcpiSdCompatMode.Value);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "%a: Failed to patch AcpiSdCompatMode.\n", __func__));
  }

  Status = AcpiAmlObjectUpdateInteger (AcpiSdtProtocol, TableHandle,
                "\\_SB.SDLU", AcpiSdLimitUhs.Value);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "%a: Failed to patch AcpiSdLimitUhs.\n", __func__));
  }
}

STATIC
VOID
EFIAPI
DsdtFixupRp1 (
  IN EFI_ACPI_SDT_PROTOCOL    *AcpiSdtProtocol,
  IN EFI_ACPI_HANDLE          TableHandle
  )
{
  EFI_STATUS        Status;
  RP1_BUS_PROTOCOL  *Rp1Bus;
  UINTN             HandleCount;
  EFI_HANDLE        *Handles;

  HandleCount = 0;
  Handles = NULL;
  Rp1Bus = NULL;

  Status = gBS->LocateHandleBuffer (
                  ByProtocol,
                  &gRp1BusProtocolGuid,
                  NULL,
                  &HandleCount,
                  &Handles
                  );
  if (EFI_ERROR (Status)) {
    DEBUG ((
      DEBUG_WARN,
      "%a: Failed to locate RP1 instance! Status=%r\n",
      __func__,
      Status
      ));
    return;
  }

  if (HandleCount > 1) {
    DEBUG ((DEBUG_WARN, "%a: Only one RP1 instance is supported!\n", __func__));
  }

  Status = gBS->HandleProtocol (
                  Handles[0],
                  &gRp1BusProtocolGuid,
                  (VOID **)&Rp1Bus
                  );
  FreePool (Handles);

  if (EFI_ERROR (Status)) {
    DEBUG ((
      DEBUG_WARN,
      "%a: Failed to get RP1 bus protocol! Status=%r\n",
      __func__,
      Status
      ));
    return;
  }

  Status = AcpiAmlObjectUpdateInteger (
             AcpiSdtProtocol,
             TableHandle,
             "\\_SB.RP1B.PBAR",
             Rp1Bus->GetPeripheralBase (Rp1Bus)
             );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "%a: Failed to patch PBAR. Status=%r\n", __func__, Status));
  }
}

STATIC
VOID
EFIAPI
DsdtFixupPcie (
  IN EFI_ACPI_SDT_PROTOCOL    *AcpiSdtProtocol,
  IN EFI_ACPI_HANDLE          TableHandle
  )
{
  EFI_STATUS Status;

  Status = AcpiAmlObjectUpdateInteger (AcpiSdtProtocol, TableHandle,
                "\\_SB.BB32", mAcpiPciMem32Base);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "%a: Failed to patch BB32.\n", __func__));
  }

  Status = AcpiAmlObjectUpdateInteger (AcpiSdtProtocol, TableHandle,
                "\\_SB.MS32", mAcpiPciMem32Size);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "%a: Failed to patch MS32.\n", __func__));
  }
}

STATIC
VOID
EFIAPI
AcpiRemoveTableFromRootTables (
  IN EFI_ACPI_DESCRIPTION_HEADER  *TargetTable
  )
{
  UINTN                                        Idx;
  EFI_ACPI_6_3_ROOT_SYSTEM_DESCRIPTION_POINTER *Rsdp;
  EFI_ACPI_DESCRIPTION_HEADER                  *Xsdt;
  EFI_ACPI_DESCRIPTION_HEADER                  *Rsdt;
  UINT64                                       *XsdtEntries;
  UINT32                                       *RsdtEntries;
  UINTN                                        EntryCount;
  UINTN                                        EIdx;

  Rsdp = NULL;
  for (Idx = 0; Idx < gST->NumberOfTableEntries; Idx++) {
    if (CompareGuid (&gEfiAcpi20TableGuid, &(gST->ConfigurationTable[Idx].VendorGuid))) {
      Rsdp = (EFI_ACPI_6_3_ROOT_SYSTEM_DESCRIPTION_POINTER *)gST->ConfigurationTable[Idx].VendorTable;
      break;
    }
  }
  if (Rsdp == NULL) {
    return;
  }

  if (Rsdp->XsdtAddress != 0) {
    Xsdt = (EFI_ACPI_DESCRIPTION_HEADER *)(UINTN)Rsdp->XsdtAddress;
    if (Xsdt->Length > sizeof (EFI_ACPI_DESCRIPTION_HEADER)) {
      XsdtEntries = (UINT64 *)(Xsdt + 1);
      EntryCount  = (Xsdt->Length - sizeof (EFI_ACPI_DESCRIPTION_HEADER)) / sizeof (UINT64);
      for (EIdx = 0; EIdx < EntryCount; EIdx++) {
        if (XsdtEntries[EIdx] == (UINT64)(UINTN)TargetTable) {
          if (EIdx + 1 < EntryCount) {
            CopyMem (&XsdtEntries[EIdx], &XsdtEntries[EIdx + 1], (EntryCount - EIdx - 1) * sizeof (UINT64));
          }
          Xsdt->Length -= sizeof (UINT64);
          AcpiUpdateChecksum ((UINT8 *)Xsdt, Xsdt->Length);
          break;
        }
      }
    }
  }

  if (Rsdp->RsdtAddress != 0) {
    Rsdt = (EFI_ACPI_DESCRIPTION_HEADER *)(UINTN)Rsdp->RsdtAddress;
    if (Rsdt->Length > sizeof (EFI_ACPI_DESCRIPTION_HEADER)) {
      RsdtEntries = (UINT32 *)(Rsdt + 1);
      EntryCount  = (Rsdt->Length - sizeof (EFI_ACPI_DESCRIPTION_HEADER)) / sizeof (UINT32);
      for (EIdx = 0; EIdx < EntryCount; EIdx++) {
        if (RsdtEntries[EIdx] == (UINT32)(UINTN)TargetTable) {
          if (EIdx + 1 < EntryCount) {
            CopyMem (&RsdtEntries[EIdx], &RsdtEntries[EIdx + 1], (EntryCount - EIdx - 1) * sizeof (UINT32));
          }
          Rsdt->Length -= sizeof (UINT32);
          AcpiUpdateChecksum ((UINT8 *)Rsdt, Rsdt->Length);
          break;
        }
      }
    }
  }
}

STATIC
EFI_STATUS
EFIAPI
AcpiFixupPcieEcam (
  IN ACPI_OS_BOOT_TYPE  OsType
  )
{
  EFI_STATUS                    Status;
  UINTN                         Index;
  RPI5_MCFG_TABLE               *McfgTable;
  EFI_ACPI_DESCRIPTION_HEADER   *FadtTable;
  UINTN                         TableKey;
  UINT32                        PcieEcamMode;
  UINT8                         PcieBusMax;

  Index = 0;
  Status = AcpiLocateTableBySignature (
             mAcpiSdtProtocol,
             EFI_ACPI_6_4_PCI_EXPRESS_MEMORY_MAPPED_CONFIGURATION_SPACE_BASE_ADDRESS_DESCRIPTION_TABLE_SIGNATURE,
             &Index,
             (EFI_ACPI_DESCRIPTION_HEADER **)&McfgTable,
             &TableKey);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "%a: Couldn't locate ACPI MCFG table! Status=%r\n",
            __func__, Status));
    return Status;
  }

  PcieEcamMode = AcpiPcieEcamCompatMode.Value;

  if (PcieEcamMode == ACPI_PCIE_ECAM_COMPAT_MODE_NXPMX6_DEN0115 ||
      PcieEcamMode == ACPI_PCIE_ECAM_COMPAT_MODE_NXPMX6_GRAVITON) {
    if (OsType == AcpiOsWindows) {
      PcieEcamMode = ACPI_PCIE_ECAM_COMPAT_MODE_NXPMX6;
    } else {
      PcieEcamMode &= ~ACPI_PCIE_ECAM_COMPAT_MODE_NXPMX6;
    }
  }

  switch (PcieEcamMode) {
    case ACPI_PCIE_ECAM_COMPAT_MODE_NXPMX6:
      PcieBusMax = 0;

      Index = 0;
      Status = AcpiLocateTableBySignature (
                mAcpiSdtProtocol,
                EFI_ACPI_6_3_FIXED_ACPI_DESCRIPTION_TABLE_SIGNATURE,
                &Index,
                &FadtTable,
                &TableKey);
      if (EFI_ERROR (Status)) {
        DEBUG ((DEBUG_ERROR, "%a: Couldn't locate ACPI FADT table! Status=%r\n",
                __func__, Status));
        return Status;
      }

      CopyMem (FadtTable->OemId, "NXPMX6", sizeof (FadtTable->OemId));
      AcpiUpdateChecksum ((UINT8 *)FadtTable, FadtTable->Length);
      break;

    case ACPI_PCIE_ECAM_COMPAT_MODE_GRAVITON:
      PcieBusMax = 0;

      CopyMem (McfgTable->Header.Header.OemId, "AMAZON", sizeof (McfgTable->Header.Header.OemId));
      McfgTable->Header.Header.OemTableId = SIGNATURE_64 ('G','R','A','V','I','T','O','N');
      McfgTable->Header.Header.OemRevision = 0;

      //
      // The ECAM window of the single function exposed on bus 0 is obtained
      // from the "AMZN0001" device in DSDT.
      // This causes a conflict with the region described in MCFG, but since
      // the latter is superfluous, we can simply point it to a bogus region
      // way above the register space.
      //
      for (Index = 0; Index < ARRAY_SIZE (McfgTable->Entries); Index++) {
        McfgTable->Entries[Index].BaseAddress = BASE_1TB + (Index * SIZE_1MB);
      }
      break;

    default: // ACPI_PCIE_ECAM_COMPAT_MODE_DEN0115
      PcieBusMax = PCI_MAX_BUS;

      // Cleanly unlink MCFG from XSDT/RSDT rather than leaving a 0-signature entry
      // that breaks /sys/firmware/acpi/tables in Linux.
      AcpiRemoveTableFromRootTables ((EFI_ACPI_DESCRIPTION_HEADER *)McfgTable);
      break;
  }

  AcpiUpdateChecksum ((UINT8 *)McfgTable, McfgTable->Header.Header.Length);

  AcpiUpdateSdtNameInteger (mDsdtTable, "PBMA", PcieBusMax);

  return EFI_SUCCESS;
}

STATIC
VOID
EFIAPI
AcpiOsBootHandler (
  IN ACPI_OS_BOOT_TYPE  OsType
  )
{
  if ((mAcpiSdtProtocol == NULL) || (mDsdtTable == NULL)) {
    ASSERT (FALSE);
    return;
  }

  if (OsType == AcpiOsWindows) {
    AcpiUpdateSdtNameInteger (mDsdtTable, "OSWN", 1);
  }

  AcpiFixupPcieEcam (OsType);

  AcpiUpdateChecksum ((UINT8 *)mDsdtTable, mDsdtTable->Length);
}

STATIC
UINTN
EFIAPI
FindPeImageBase (
  EFI_PHYSICAL_ADDRESS  Base
  )
{
  EFI_IMAGE_DOS_HEADER                 *DosHdr;
  EFI_IMAGE_OPTIONAL_HEADER_PTR_UNION  Hdr;

  Base &= ~(EFI_PAGE_SIZE - 1);

  while (Base != 0) {
    DosHdr = (EFI_IMAGE_DOS_HEADER *)Base;
    if (DosHdr->e_magic == EFI_IMAGE_DOS_SIGNATURE) {
      Hdr.Pe32 = (EFI_IMAGE_NT_HEADERS32 *)(Base + DosHdr->e_lfanew);
      if (Hdr.Pe32->Signature == EFI_IMAGE_NT_SIGNATURE) {
        break;
      }
    }

    Base -= EFI_PAGE_SIZE;
  }

  return Base;
}

STATIC CHAR8 mWinLoadNameStr[] = "winload";
#define PDB_NAME_MAX_LENGTH   256

STATIC
BOOLEAN
EFIAPI
IsPeImageWinLoader (
  IN VOID *PeImage
 )
{
  CHAR8  *PdbStr;
  UINTN  WinLoadNameStrLen;
  UINTN  Index;

  PdbStr = (CHAR8 *)PeCoffLoaderGetPdbPointer (PeImage);
  if (PdbStr == NULL) {
    return FALSE;
  }

  WinLoadNameStrLen = sizeof (mWinLoadNameStr) - sizeof (CHAR8);

  for (Index = 0; Index < PDB_NAME_MAX_LENGTH && PdbStr[Index] != '\0'; Index++) {
    if (AsciiStrnCmp (PdbStr + Index, mWinLoadNameStr, WinLoadNameStrLen) == 0) {
      return TRUE;
    }
  }

  return FALSE;
}

STATIC
VOID
EFIAPI
FtpmLockNvBeforeOs (
  VOID
  )
{
  ARM_SMC_ARGS  SmcArgs;

  ZeroMem (&SmcArgs, sizeof (SmcArgs));
  SmcArgs.Arg0 = 0x82000004U; // RPI5_SMC32_FTPM_LOCK_NV
  ArmCallSmc (&SmcArgs);
}

STATIC
VOID
EFIAPI
FtpmFlushPersistentNv (
  VOID
  )
{
  ARM_SMC_ARGS  SmcArgs;

  ZeroMem (&SmcArgs, sizeof (SmcArgs));
  SmcArgs.Arg0 = 0x82000003U; // RPI5_SMC32_FTPM_SAVE_NV -> commits dirty NV to SPI A/B
  ArmCallSmc (&SmcArgs);
}

STATIC
EFI_STATUS
EFIAPI
AcpiExitBootServicesHook (
  IN EFI_HANDLE  ImageHandle,
  IN UINTN       MapKey
  )
{
  UINTN               ReturnAddress;
  UINTN               OsLoaderAddress;
  ACPI_OS_BOOT_TYPE   OsType;

  ReturnAddress = (UINTN)RETURN_ADDRESS (0);

  gBS->ExitBootServices = mOriginalExitBootServices;

  FtpmLockNvBeforeOs ();

  if (mIsAcpiEnabled) {
    OsType = AcpiOsUnknown;

    OsLoaderAddress = FindPeImageBase (ReturnAddress);
    if (OsLoaderAddress > 0) {
      if (IsPeImageWinLoader ((VOID *)OsLoaderAddress)) {
        OsType = AcpiOsWindows;
      }
    }

    AcpiOsBootHandler (OsType);
  }

  return gBS->ExitBootServices (ImageHandle, MapKey);
}

STATIC
EFI_STATUS
EFIAPI
GetPciMem32TotalRange (
  OUT UINT64  *Base,
  OUT UINT64  *Size
  )
{
  EFI_STATUS           Status;
  UINTN                Index;
  EFI_HANDLE           *Handles;
  UINTN                HandleCount;
  EFI_PCI_IO_PROTOCOL  *PciIo;
  PCI_TYPE01           PciConfigHeader;
  UINT32               MemoryBase;
  UINT32               MinimumMemoryBase;
  UINT32               MemoryLimit;
  UINT32               MaximumMemoryLimit;

  Status = gBS->LocateHandleBuffer (
                  ByProtocol,
                  &gEfiPciIoProtocolGuid,
                  NULL,
                  &HandleCount,
                  &Handles
                  );
  if (EFI_ERROR (Status)) {
    return Status;
  }

  MinimumMemoryBase  = MAX_UINT32;
  MaximumMemoryLimit = 0;

  for (Index = 0; Index < HandleCount; Index++) {
    Status = gBS->HandleProtocol (
                    Handles[Index],
                    &gEfiPciIoProtocolGuid,
                    (VOID **)&PciIo
                    );
    ASSERT_EFI_ERROR (Status);
    if (EFI_ERROR (Status)) {
      continue;
    }

    Status = PciIo->Pci.Read (
                          PciIo,
                          EfiPciIoWidthUint32,
                          0,
                          sizeof (PciConfigHeader) / sizeof (UINT32),
                          &PciConfigHeader
                          );
    if (EFI_ERROR (Status) ||
        (!IS_PCI_P2P (&PciConfigHeader) &&
         !IS_PCI_P2P_SUB (&PciConfigHeader)))
    {
      continue;
    }

    MemoryBase = 0;
    PciIo->Pci.Read (
                 PciIo,
                 EfiPciIoWidthUint16,
                 OFFSET_OF (PCI_TYPE01, Bridge.MemoryBase),
                 1,
                 &MemoryBase
                 );
    MemoryBase <<= 16;

    if (MinimumMemoryBase > MemoryBase) {
      MinimumMemoryBase = MemoryBase;
    }

    MemoryLimit = 0;
    PciIo->Pci.Read (
                 PciIo,
                 EfiPciIoWidthUint16,
                 OFFSET_OF (PCI_TYPE01, Bridge.MemoryLimit),
                 1,
                 &MemoryLimit
                 );
    MemoryLimit <<= 16;

    if (MaximumMemoryLimit < MemoryLimit) {
      MaximumMemoryLimit = MemoryLimit;
    }
  }

  FreePool (Handles);

  if (MaximumMemoryLimit == 0) {
    return EFI_NOT_FOUND;
  }

  *Base = MinimumMemoryBase;
  *Size = (MaximumMemoryLimit + SIZE_1MB) - MinimumMemoryBase;

  return EFI_SUCCESS;
}

//
// See Bcm2712PciHostBridgeLib.c for more details.
//
STATIC
VOID
EFIAPI
AdjustPciReservedMemory (
  VOID
  )
{
  EFI_STATUS  Status;
  UINT64      MemoryToReclaimBase;
  UINT64      MemoryToReclaimSize;
  UINT64      PciMem32Base;
  UINT64      PciMem32Size;
  UINT64      PciMem32PreferredSize;

  //
  // Initially, we wish to reclaim all system RAM and disable
  // PCI 32-bit memory if possible.
  //
  MemoryToReclaimBase = PCI_RESERVED_MEM32_BASE;
  MemoryToReclaimSize = PCI_RESERVED_MEM32_SIZE;

  mAcpiPciMem32Base = MemoryToReclaimBase;
  mAcpiPciMem32Size = 0;

  //
  // Compute the reserved memory size for ACPI boot.
  // FDT uses DMA translation and does not need any reserved RAM.
  //
  if (mIsAcpiEnabled) {
    Status = GetPciMem32TotalRange (&PciMem32Base, &PciMem32Size);
    if (EFI_ERROR (Status)) {
      DEBUG ((
        DEBUG_ERROR,
        "%a: Failed to get Mem32 region. Status=%r\n",
        __func__,
        Status
        ));

      PciMem32Base = mAcpiPciMem32Base;
      PciMem32Size = mAcpiPciMem32Size;
    }

    DEBUG ((
      DEBUG_INFO,
      "%a: Mem32 Base: 0x%lx, Size: 0x%lx\n",
      __func__,
      PciMem32Base,
      PciMem32Size
      ));

    if ((PciMem32Base < MemoryToReclaimBase) || (PciMem32Size > MemoryToReclaimSize)) {
      ASSERT (FALSE);
      DEBUG ((DEBUG_ERROR, "%a: Mem32 region out of reserved bounds!", __func__));
      goto ReclaimMemoryExit;
    }

    PciMem32PreferredSize = AcpiPcie32BitBarSpaceSizeMB.Value * 1024 * 1024;
    if (PciMem32PreferredSize <= MemoryToReclaimSize) {
      if (PciMem32Size < PciMem32PreferredSize) {
        DEBUG ((
          DEBUG_INFO,
          "%a: Mem32 Preferred Size: 0x%lx\n",
          __func__,
          PciMem32PreferredSize
          ));

        PciMem32Size = PciMem32PreferredSize;
      }
    } else {
      DEBUG ((
        DEBUG_ERROR,
        "%a: Mem32 Preferred Size too large: 0x%lx\n",
        __func__,
        PciMem32PreferredSize
        ));
    }

    mAcpiPciMem32Base = PciMem32Base;
    mAcpiPciMem32Size = PciMem32Size;

    if (PciMem32Size > 0) {
      MemoryToReclaimBase = PciMem32Base + PciMem32Size;
      MemoryToReclaimSize = SIZE_4GB - MemoryToReclaimBase;
    }
  }

ReclaimMemoryExit:
  if ((mSystemMemorySize > PCI_RESERVED_MEM32_BASE) && (MemoryToReclaimSize > 0)) {
    DEBUG ((
      DEBUG_INFO,
      "%a: Reclaiming system RAM - Base: 0x%lx, Size: 0x%lx\n",
      __func__,
      MemoryToReclaimBase,
      MemoryToReclaimSize
      ));

    Status = gDS->AddMemorySpace (
                    EfiGcdMemoryTypeSystemMemory,
                    MemoryToReclaimBase,
                    MemoryToReclaimSize,
                    EFI_MEMORY_WC | EFI_MEMORY_WT | EFI_MEMORY_WB
                    );
    ASSERT_EFI_ERROR (Status);
    if (EFI_ERROR (Status)) {
      return;
    }

    Status = gDS->SetMemorySpaceAttributes (
                    MemoryToReclaimBase,
                    MemoryToReclaimSize,
                    EFI_MEMORY_WB
                    );
    ASSERT_EFI_ERROR (Status);
  }
}

STATIC
EFI_STATUS
EFIAPI
InstallAcpiTables (
  VOID
  )
{
  EFI_STATUS       Status;
  UINTN            TableKey;
  UINTN            TableIndex;
  EFI_ACPI_HANDLE  TableHandle;

  Status = gBS->LocateProtocol (
                  &gEfiAcpiSdtProtocolGuid,
                  NULL,
                  (VOID **)&mAcpiSdtProtocol
                  );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "%a: Couldn't locate gEfiAcpiSdtProtocolGuid!\n", __func__));
    return Status;
  }

  Status = LocateAndInstallAcpiFromFvConditional (&mAcpiTableFile, NULL);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "%a: Failed to install ACPI tables!\n"));
    return Status;
  }

  TableIndex = 0;
  Status = AcpiLocateTableBySignature (
             mAcpiSdtProtocol,
             EFI_ACPI_6_3_DIFFERENTIATED_SYSTEM_DESCRIPTION_TABLE_SIGNATURE,
             &TableIndex,
             &mDsdtTable,
             &TableKey
             );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "%a: Couldn't locate ACPI DSDT table!\n", __func__));
    return Status;
  }

  Status = mAcpiSdtProtocol->OpenSdt (TableKey, &TableHandle);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "%a: Couldn't open ACPI DSDT table!\n", __func__));
    mAcpiSdtProtocol->Close (TableHandle);
    return Status;
  }

  DsdtFixupStatus (mAcpiSdtProtocol, TableHandle);
  DsdtFixupSd (mAcpiSdtProtocol, TableHandle);
  DsdtFixupRp1 (mAcpiSdtProtocol, TableHandle);
  DsdtFixupPcie (mAcpiSdtProtocol, TableHandle);

  {
    UINT32                                         RevisionCode = 0;
    UINT64                                         PackedMac48  = 0;
    EFI_ACPI_SERIAL_PORT_CONSOLE_REDIRECTION_TABLE *SpcrTable   = NULL;
    UINTN                                          SpcrIndex    = 0;
    UINTN                                          SpcrKey      = 0;

    {
      #pragma pack(1)
      typedef struct {
        UINT32 Magic;
        UINT8  EthMac[6];
        UINT8  WifiMac[6];
        UINT8  BtMac[6];
        UINT16 Reserved;
      } RASPUTWIN_BOARD_MACS_VAR;
      #pragma pack()

      RASPUTWIN_BOARD_MACS_VAR BoardMacs;
      ZeroMem (&BoardMacs, sizeof (BoardMacs));
      BoardMacs.Magic = 0x4D575052U; // "RPWM"

      if (!EFI_ERROR (BoardInfoGetMacAddress ("ethernet0", &PackedMac48))) {
        CopyMem (BoardMacs.EthMac, &PackedMac48, 6);
        AcpiAmlObjectUpdateInteger (
          mAcpiSdtProtocol,
          TableHandle,
          "\\_SB.RP1B.ETH0.MACA",
          (UINTN)PackedMac48
          );
      }

      if (!EFI_ERROR (BoardInfoGetMacAddress ("wifi0", &PackedMac48))) {
        CopyMem (BoardMacs.WifiMac, &PackedMac48, 6);
        AcpiAmlObjectUpdateInteger (
          mAcpiSdtProtocol,
          TableHandle,
          "\\_SB.SDC1.WMAC",
          (UINTN)PackedMac48
          );
        AcpiAmlObjectUpdateInteger (
          mAcpiSdtProtocol,
          TableHandle,
          "\\_SB.SDC1.WLAN.WMAC",
          (UINTN)PackedMac48
          );
      }

      if (!EFI_ERROR (BoardInfoGetMacAddress ("bluetooth", &PackedMac48))) {
        CopyMem (BoardMacs.BtMac, &PackedMac48, 6);
        AcpiAmlObjectUpdateInteger (
          mAcpiSdtProtocol,
          TableHandle,
          "\\_SB.SOCB.UABT.BTH0.BMAC",
          (UINTN)PackedMac48
          );
      }

      (VOID)gRT->SetVariable (
                   L"RasPutWinBoardMacs",
                   &gRpiPlatformFormSetGuid,
                   EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS,
                   sizeof (BoardMacs),
                   &BoardMacs
                   );
    }

    if (!EFI_ERROR (BoardInfoGetRevisionCode (&RevisionCode)) &&
        BoardRevisionIsBcm2712D0 (RevisionCode))
    {
      AcpiAmlObjectUpdateInteger (
        mAcpiSdtProtocol,
        TableHandle,
        "\\_SB.ISDO",
        1
        );

      Status = AcpiAmlObjectUpdateInteger (
                 mAcpiSdtProtocol,
                 TableHandle,
                 "\\_SB.SOCB.URT0.UINT",
                 152
                 );
      if (EFI_ERROR (Status)) {
        DEBUG ((DEBUG_ERROR, "%a: Failed to patch D0 UART interrupt in DSDT. Status=%r\n", __func__, Status));
      }

      Status = AcpiLocateTableBySignature (
                 mAcpiSdtProtocol,
                 EFI_ACPI_6_3_SERIAL_PORT_CONSOLE_REDIRECTION_TABLE_SIGNATURE,
                 &SpcrIndex,
                 (EFI_ACPI_DESCRIPTION_HEADER **)&SpcrTable,
                 &SpcrKey
                 );
      if (!EFI_ERROR (Status) && (SpcrTable != NULL)) {
        SpcrTable->GlobalSystemInterrupt = 152;
        AcpiUpdateChecksum ((UINT8 *)SpcrTable, SpcrTable->Header.Length);
      }
    }
  }

  mAcpiSdtProtocol->Close (TableHandle);

  return EFI_SUCCESS;
}

STATIC
VOID
EFIAPI
OnReadyToBoot (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  gBS->CloseEvent (Event);

  AdjustPciReservedMemory ();
  FtpmFlushPersistentNv ();

  if (mIsAcpiEnabled) {
    InstallAcpiTables ();
  } else {
    // FDT installation is done by FdtDxe.
  }
}

VOID
EFIAPI
ApplyConfigTableVariables (
  VOID
  )
{
  EFI_STATUS  Status;
  EFI_EVENT   Event;

  mIsAcpiEnabled = PcdGet32 (PcdSystemTableMode) == SYSTEM_TABLE_MODE_ACPI ||
                   PcdGet32 (PcdSystemTableMode) == SYSTEM_TABLE_MODE_BOTH;

  Status = gBS->CreateEventEx (
                  EVT_NOTIFY_SIGNAL,
                  TPL_CALLBACK,
                  OnReadyToBoot,
                  NULL,
                  &gEfiEventReadyToBootGuid,
                  &Event
                  );
  ASSERT_EFI_ERROR (Status);

  mOriginalExitBootServices = gBS->ExitBootServices;
  gBS->ExitBootServices     = AcpiExitBootServicesHook;
}

VOID
EFIAPI
SetupConfigTableVariables (
  VOID
  )
{
  EFI_STATUS                     Status;
  UINTN                          Size;
  UINT32                         Var32;
  ARM_SMC_ARGS                   SmcArgs;
  RASPUTWIN_EEPROM_INFO_VAR      EepromInfo;
  SPI_NVRAM_RESET_VARSTORE_DATA  NvramReset;

  ZeroMem (&SmcArgs, sizeof (SmcArgs));
  SmcArgs.Arg0 = 0x82000010U; // RPI5_SMC32_NVRAM_GET_INFO
  ArmCallSmc (&SmcArgs);

  EepromInfo.Magic       = 0x45575052U; // "RPWE"
  EepromInfo.Ready       = (UINT32)SmcArgs.Arg0;
  EepromInfo.EepromEpoch = (UINT32)SmcArgs.Arg1;
  EepromInfo.SpiErr      = (UINT32)SmcArgs.Arg2;

  (VOID)gRT->SetVariable (
               L"RasPutWinEepromInfo",
               &gRpiPlatformFormSetGuid,
               EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS,
               sizeof (EepromInfo),
               &EepromInfo
               );

  NvramReset.Action = SPI_NVRAM_RESET_NONE;
  Size = sizeof (NvramReset);
  Status = gRT->GetVariable (
                  L"SpiNvramReset",
                  &gRpiPlatformFormSetGuid,
                  NULL,
                  &Size,
                  &NvramReset
                  );
  if (!EFI_ERROR (Status) &&
      ((NvramReset.Action == SPI_NVRAM_RESET_UEFI_ONLY) ||
       (NvramReset.Action == SPI_NVRAM_RESET_ALL_FTPM)) &&
      (EepromInfo.Ready == 1U))
  {
    DEBUG ((DEBUG_WARN, "RasPutWin: Executing requested SPI NVRAM reset (mode=%u)...\n",
            NvramReset.Action));
    ZeroMem (&SmcArgs, sizeof (SmcArgs));
    SmcArgs.Arg0 = 0x82000016U; // RPI5_SMC32_NVRAM_FACTORY_RESET
    SmcArgs.Arg1 = NvramReset.Action;
    ArmCallSmc (&SmcArgs);
    if (SmcArgs.Arg0 == 0) {
      gRT->ResetSystem (EfiResetCold, EFI_SUCCESS, 0, NULL);
    }
  } else if (EFI_ERROR (Status) || (NvramReset.Action != SPI_NVRAM_RESET_NONE)) {
    NvramReset.Action = SPI_NVRAM_RESET_NONE;
    (VOID)gRT->SetVariable (
                 L"SpiNvramReset",
                 &gRpiPlatformFormSetGuid,
                 EFI_VARIABLE_NON_VOLATILE | EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS,
                 sizeof (NvramReset),
                 &NvramReset
                 );
  }

  AcpiSdCompatMode.Value = ACPI_SD_COMPAT_MODE_DEFAULT;
  AcpiSdLimitUhs.Value = ACPI_SD_LIMIT_UHS_DEFAULT;
  AcpiPcieEcamCompatMode.Value = ACPI_PCIE_ECAM_COMPAT_MODE_DEFAULT;
  AcpiPcie32BitBarSpaceSizeMB.Value = ACPI_PCIE_32_BIT_BAR_SPACE_SIZE_MB_DEFAULT;

  Size = sizeof (ACPI_SD_COMPAT_MODE_VARSTORE_DATA);
  Status = gRT->GetVariable (L"AcpiSdCompatMode",
                  &gRpiPlatformFormSetGuid,
                  NULL, &Size, &AcpiSdCompatMode);
  if (EFI_ERROR (Status)) {
    Status = gRT->SetVariable (
                    L"AcpiSdCompatMode",
                    &gRpiPlatformFormSetGuid,
                    EFI_VARIABLE_NON_VOLATILE | EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS,
                    Size,
                    &AcpiSdCompatMode);
    ASSERT_EFI_ERROR (Status);
  }

  Size = sizeof (ACPI_SD_LIMIT_UHS_VARSTORE_DATA);
  Status = gRT->GetVariable (L"AcpiSdLimitUhs",
                  &gRpiPlatformFormSetGuid,
                  NULL, &Size, &AcpiSdLimitUhs);
  if (EFI_ERROR (Status)) {
    Status = gRT->SetVariable (
                    L"AcpiSdLimitUhs",
                    &gRpiPlatformFormSetGuid,
                    EFI_VARIABLE_NON_VOLATILE | EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS,
                    Size,
                    &AcpiSdLimitUhs);
    ASSERT_EFI_ERROR (Status);
  }

  Size = sizeof (ACPI_PCIE_ECAM_COMPAT_MODE_VARSTORE_DATA);
  Status = gRT->GetVariable (L"AcpiPcieEcamCompatMode",
                  &gRpiPlatformFormSetGuid,
                  NULL, &Size, &AcpiPcieEcamCompatMode);
  if (EFI_ERROR (Status)) {
    Status = gRT->SetVariable (
                    L"AcpiPcieEcamCompatMode",
                    &gRpiPlatformFormSetGuid,
                    EFI_VARIABLE_NON_VOLATILE | EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS,
                    Size,
                    &AcpiPcieEcamCompatMode);
    ASSERT_EFI_ERROR (Status);
  }

  Size = sizeof (ACPI_PCIE_32_BIT_BAR_SPACE_SIZE_MB_VARSTORE_DATA);
  Status = gRT->GetVariable (L"AcpiPcie32BitBarSpaceSizeMB",
                  &gRpiPlatformFormSetGuid,
                  NULL, &Size, &AcpiPcie32BitBarSpaceSizeMB);
  if (EFI_ERROR (Status)) {
    Status = gRT->SetVariable (
                    L"AcpiPcie32BitBarSpaceSizeMB",
                    &gRpiPlatformFormSetGuid,
                    EFI_VARIABLE_NON_VOLATILE | EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS,
                    Size,
                    &AcpiPcie32BitBarSpaceSizeMB);
    ASSERT_EFI_ERROR (Status);
  }

  Size = sizeof (UINT32);
  Status = gRT->GetVariable (L"SystemTableMode",
                  &gRpiPlatformFormSetGuid,
                  NULL, &Size, &Var32);
  if (EFI_ERROR (Status)) {
    Status = PcdSet32S (PcdSystemTableMode, PcdGet32 (PcdSystemTableMode));
    ASSERT_EFI_ERROR (Status);
  }
}
