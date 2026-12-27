/** @file
 *
 *  Copyright (c) 2023-2024, Mario Bălănică <mariobalanica02@gmail.com>
 *
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#include <Uefi.h>
#include <IndustryStandard/Bcm2712.h>
#include <IndustryStandard/Bcm2712Pinctrl.h>
#include <Library/Bcm2712GpioLib.h>
#include <Library/BoardInfoLib.h>
#include <Library/BoardRevisionHelperLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Protocol/BrcmStbSdhciDevice.h>

#include "Peripherals.h"
#include "ConfigTable.h"
#include "RpiPlatformDxe.h"

STATIC
EFI_STATUS
EFIAPI
SdControllerSetSignalingVoltage (
  IN BRCMSTB_SDHCI_DEVICE_PROTOCOL      *This,
  IN SD_MMC_SIGNALING_VOLTAGE           Voltage
  )
{
  // sd_io_1v8_reg
  GpioWrite (BCM2712_GIO_AON, 3, Voltage == SdMmcSignalingVoltage18);

  return EFI_SUCCESS;
}

STATIC BRCMSTB_SDHCI_DEVICE_PROTOCOL mSdController = {
  .HostAddress            = BCM2712_BRCMSTB_SDIO1_HOST_BASE,
  .CfgAddress             = BCM2712_BRCMSTB_SDIO1_CFG_BASE,
  .DmaType                = NonDiscoverableDeviceDmaTypeNonCoherent,
  .IsSlotRemovable        = TRUE,
  .SetSignalingVoltage    = SdControllerSetSignalingVoltage
};

STATIC
EFI_STATUS
EFIAPI
RegisterSdControllers (
  VOID
  )
{
  EFI_STATUS  Status;
  EFI_HANDLE  Handle = NULL;

  Status = gBS->InstallMultipleProtocolInterfaces (
                  &Handle,
                  &gBrcmStbSdhciDeviceProtocolGuid,
                  &mSdController,
                  NULL);
  ASSERT_EFI_ERROR (Status);

  return Status;
}

STATIC
EFI_STATUS
EFIAPI
InitGpioPinctrls (
  VOID
  )
{
  UINT32   RevisionCode = 0;
  BOOLEAN  IsD0         = FALSE;

  if (!EFI_ERROR (BoardInfoGetRevisionCode (&RevisionCode))) {
    IsD0 = BoardRevisionIsBcm2712D0 (RevisionCode);
  }

  DEBUG ((
    DEBUG_INFO,
    "RasPutWin: BCM2712 %a stepping detected (BoardRev=0x%x)\n",
    IsD0 ? "D0" : "C1",
    RevisionCode
    ));

  GpioSetSteppingD0 (IsD0);

  if (IsD0) {
    // D0: GIO_AON pin 5 ALT4 = SD_CARD_G; GIO pins 30..35 ALT1 = SD2
    GpioSetFunction (BCM2712_GIO_AON, 5, 4);
    GpioSetPull (BCM2712_GIO_AON, 5, BCM2712_GPIO_PIN_PULL_UP);

    GpioSetFunction (BCM2712_GIO, 30, 1);
    GpioSetPull (BCM2712_GIO, 30, BCM2712_GPIO_PIN_PULL_NONE);
    GpioSetFunction (BCM2712_GIO, 31, 1);
    GpioSetPull (BCM2712_GIO, 31, BCM2712_GPIO_PIN_PULL_UP);
    GpioSetFunction (BCM2712_GIO, 32, 1);
    GpioSetPull (BCM2712_GIO, 32, BCM2712_GPIO_PIN_PULL_UP);
    GpioSetFunction (BCM2712_GIO, 33, 1);
    GpioSetPull (BCM2712_GIO, 33, BCM2712_GPIO_PIN_PULL_UP);
    GpioSetFunction (BCM2712_GIO, 34, 1);
    GpioSetPull (BCM2712_GIO, 34, BCM2712_GPIO_PIN_PULL_UP);
    GpioSetFunction (BCM2712_GIO, 35, 1);
    GpioSetPull (BCM2712_GIO, 35, BCM2712_GPIO_PIN_PULL_UP);

    // D0 Bluetooth HCI UART (uarta_24_pins: GIO 24..27 ALT4 = uart0)
    GpioSetFunction (BCM2712_GIO, 24, 4);
    GpioSetPull (BCM2712_GIO, 24, BCM2712_GPIO_PIN_PULL_NONE);
    GpioSetFunction (BCM2712_GIO, 25, 4);
    GpioSetPull (BCM2712_GIO, 25, BCM2712_GPIO_PIN_PULL_UP);
    GpioSetFunction (BCM2712_GIO, 26, 4);
    GpioSetPull (BCM2712_GIO, 26, BCM2712_GPIO_PIN_PULL_NONE);
    GpioSetFunction (BCM2712_GIO, 27, 4);
    GpioSetPull (BCM2712_GIO, 27, BCM2712_GPIO_PIN_PULL_UP);
  } else {
    // C1: SD card detect & SDIO Wi-Fi mux
    GpioSetFunction (BCM2712_GIO_AON, 5, GIO_AON_PIN5_ALT_SD_CARD_G);
    GpioSetPull (BCM2712_GIO_AON, 5, BCM2712_GPIO_PIN_PULL_UP);

    GpioSetFunction (BCM2712_GIO, 30, GIO_PIN30_ALT_SD2);
    GpioSetPull (BCM2712_GIO, 30, BCM2712_GPIO_PIN_PULL_NONE);
    GpioSetFunction (BCM2712_GIO, 31, GIO_PIN31_ALT_SD2);
    GpioSetPull (BCM2712_GIO, 31, BCM2712_GPIO_PIN_PULL_UP);
    GpioSetFunction (BCM2712_GIO, 32, GIO_PIN32_ALT_SD2);
    GpioSetPull (BCM2712_GIO, 32, BCM2712_GPIO_PIN_PULL_UP);
    GpioSetFunction (BCM2712_GIO, 33, GIO_PIN33_ALT_SD2);
    GpioSetPull (BCM2712_GIO, 33, BCM2712_GPIO_PIN_PULL_UP);
    GpioSetFunction (BCM2712_GIO, 34, GIO_PIN34_ALT_SD2);
    GpioSetPull (BCM2712_GIO, 34, BCM2712_GPIO_PIN_PULL_UP);
    GpioSetFunction (BCM2712_GIO, 35, GIO_PIN35_ALT_SD2);
    GpioSetPull (BCM2712_GIO, 35, BCM2712_GPIO_PIN_PULL_UP);

    // C1 Bluetooth HCI UART (uarta_24_pins: GIO 24 ALT3, GIO 25..27 ALT4)
    GpioSetFunction (BCM2712_GIO, 24, GIO_PIN24_ALT_UART0);
    GpioSetPull (BCM2712_GIO, 24, BCM2712_GPIO_PIN_PULL_NONE);
    GpioSetFunction (BCM2712_GIO, 25, GIO_PIN25_ALT_UART0);
    GpioSetPull (BCM2712_GIO, 25, BCM2712_GPIO_PIN_PULL_UP);
    GpioSetFunction (BCM2712_GIO, 26, GIO_PIN26_ALT_UART0);
    GpioSetPull (BCM2712_GIO, 26, BCM2712_GPIO_PIN_PULL_NONE);
    GpioSetFunction (BCM2712_GIO, 27, GIO_PIN27_ALT_UART0);
    GpioSetPull (BCM2712_GIO, 27, BCM2712_GPIO_PIN_PULL_UP);
  }

  // Power button input with pull-up (GIO 20 = PWR_GPIO on both C1 and D0)
  GpioSetFunction (BCM2712_GIO, 20, 0);
  GpioSetDirection (BCM2712_GIO, 20, BCM2712_GPIO_PIN_INPUT);
  GpioSetPull (BCM2712_GIO, 20, BCM2712_GPIO_PIN_PULL_UP);

  // Hardware POR pulse on wl_on_reg (GIO 28) & bt_on_reg (GIO 29) across warm reboots
  GpioSetFunction (BCM2712_GIO, 28, 0);
  GpioSetFunction (BCM2712_GIO, 29, 0);
  MmioAnd32 (BCM2712_BRCMSTB_GIO_BASE + 0x00, ~(BIT28 | BIT29)); // totem-pole push-pull (ODEN=0)
  GpioWrite (BCM2712_GIO, 28, FALSE);
  GpioSetDirection (BCM2712_GIO, 28, BCM2712_GPIO_PIN_OUTPUT);
  GpioWrite (BCM2712_GIO, 29, FALSE);
  GpioSetDirection (BCM2712_GIO, 29, BCM2712_GPIO_PIN_OUTPUT);
  gBS->Stall (200000);
  GpioWrite (BCM2712_GIO, 28, TRUE);
  GpioWrite (BCM2712_GIO, 29, TRUE);
  gBS->Stall (150000);

  // Keep non-removable SDIO2 PIN_SEL=0x0, 50MHz strap normal for DDR50, set 200MHz CQ cap, and lock slot card-present
  MmioAndThenOr32 (BCM2712_BRCMSTB_SDIO2_CFG_BASE + 0x044, ~0x3U, 0x0U);
  MmioWrite32 (BCM2712_BRCMSTB_SDIO2_CFG_BASE + 0x1AC, 0);
  MmioWrite32 (BCM2712_BRCMSTB_SDIO2_CFG_BASE + 0x04C, (3U << 12) | 200U);
  MmioAndThenOr32 (BCM2712_BRCMSTB_SDIO2_CFG_BASE + 0x000, ~BIT30, BIT31);

  return EFI_SUCCESS;
}

BCM2712_PCIE_PLATFORM_PROTOCOL  mPciePlatform = {
  .Mem32BusBase = PCI_RESERVED_MEM32_BASE,
  .Mem32Size    = PCI_RESERVED_MEM32_SIZE,

  .Settings         = {
    [1] = { // Connector (configurable)
      .Enabled      = PCIE1_SETTINGS_ENABLED_DEFAULT,
      .MaxLinkSpeed = PCIE1_SETTINGS_MAX_LINK_SPEED_DEFAULT
    },
    [2] = { // RP1 (fixed)
      .Enabled      = TRUE,
      .MaxLinkSpeed = 2,
      .RcbMatchMps  = TRUE,
      .VdmToQosMap  = 0xbbaa9888
    }
  }
};

STATIC
EFI_STATUS
EFIAPI
RegisterPciePlatform (
  VOID
  )
{
  EFI_STATUS  Status;
  EFI_HANDLE  Handle = NULL;

  ASSERT_PROTOCOL_ALREADY_INSTALLED (NULL, &gBcm2712PciePlatformProtocolGuid);
  Status = gBS->InstallMultipleProtocolInterfaces (
                  &Handle,
                  &gBcm2712PciePlatformProtocolGuid,
                  &mPciePlatform,
                  NULL
                  );
  ASSERT_EFI_ERROR (Status);

  return Status;
}

EFI_STATUS
EFIAPI
SetupPeripherals (
  VOID
  )
{
  InitGpioPinctrls ();

  RegisterSdControllers ();
  RegisterPciePlatform ();

  return EFI_SUCCESS;
}

VOID
EFIAPI
ApplyPeripheralVariables (
  VOID
  )
{
}

VOID
EFIAPI
SetupPeripheralVariables (
  VOID
  )
{
  EFI_STATUS    Status;
  UINTN         Size;

  Size = sizeof (BCM2712_PCIE_CONTROLLER_SETTINGS);
  Status = gRT->GetVariable (L"Pcie1Settings",
                  &gRpiPlatformFormSetGuid,
                  NULL, &Size, &mPciePlatform.Settings[1]);
  if (EFI_ERROR (Status)) {
    Status = gRT->SetVariable (
                    L"Pcie1Settings",
                    &gRpiPlatformFormSetGuid,
                    EFI_VARIABLE_NON_VOLATILE | EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS,
                    Size,
                    &mPciePlatform.Settings[1]);
    ASSERT_EFI_ERROR (Status);
  }
}
