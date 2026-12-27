/*
 * RasPutWin - Shared Hardware Interfaces, GUIDs & IOCTLs for Raspberry Pi 5 (Windows 11 ARM64)
 *
 * Copyright (c) 2026, RasPutWin Project.
 * SPDX-License-Identifier: BSD-2-Clause-Patent
 */

#ifndef _RASPUTWIN_HW_H_
#define _RASPUTWIN_HW_H_

#ifdef _KERNEL_MODE
#ifndef _NTIFS_
#include <ntddk.h>
#endif
#ifndef RASPUTWIN_PURE_WDM
#include <wdf.h>
#endif
#else
#include <windows.h>
#include <winioctl.h>
#endif

#include <initguid.h>

/* =========================================================================
 * 0. RasPutWin UEFI Platform Runtime Variables (RpiPlatformDxe)
 * ========================================================================= */

/* {677A7AC5-7D92-4288-8BF0-97048102D11C} */
DEFINE_GUID(GUID_RPI_PLATFORM_FORMSET,
    0x677a7ac5, 0x7d92, 0x4288, 0x8b, 0xf0, 0x97, 0x04, 0x81, 0x02, 0xd1, 0x1c);

#define RASPUTWIN_BOARD_MACS_VAR_NAME L"RasPutWinBoardMacs"
#define RASPUTWIN_BOARD_MACS_MAGIC    0x4D575052UL /* "RPWM" */

#pragma pack(push, 1)
typedef struct _RASPUTWIN_BOARD_MACS_VAR {
    ULONG  Magic;       /* RASPUTWIN_BOARD_MACS_MAGIC */
    UCHAR  EthMac[6];
    UCHAR  WifiMac[6];
    UCHAR  BtMac[6];
    USHORT Reserved;
} RASPUTWIN_BOARD_MACS_VAR, *PRASPUTWIN_BOARD_MACS_VAR;
#pragma pack(pop)

/* =========================================================================
 * 1. BCM2712 VideoCore VII Property Mailbox (ACPI\BRCM2835 -> bcm2712mbox.sys)
 * ========================================================================= */

/* {7B4C92E1-65D4-4E8A-9B31-0F2712B83501} */
DEFINE_GUID(GUID_DEVINTERFACE_BCM2712_MBOX,
    0x7b4c92e1, 0x65d4, 0x4e8a, 0x9b, 0x31, 0x0f, 0x27, 0x12, 0xb8, 0x35, 0x01);

/* {7B4C92E2-65D4-4E8A-9B31-0F2712B83502} */
DEFINE_GUID(GUID_BCM2712_MBOX_BUS_INTERFACE,
    0x7b4c92e2, 0x65d4, 0x4e8a, 0x9b, 0x31, 0x0f, 0x27, 0x12, 0xb8, 0x35, 0x02);

#define BCM2712_MBOX_SYMLINK_KERNEL   L"\\DosDevices\\Bcm2712Mbox"
#define BCM2712_MBOX_SYMLINK_USER     L"\\\\.\\Bcm2712Mbox"

#define FILE_DEVICE_RASPUTWIN_MBOX    0x00008271UL

/*
 * IOCTL_BCM2712_MBOX_PROPERTY:
 *   Input/Output (METHOD_BUFFERED): Caller supplies a standard 16-byte-aligned
 *   VideoCore property buffer starting with [total_bytes, 0x00000000, tags..., 0].
 *   Driver copies buffer into contiguous VPU DMA memory (<1 GB, bus offset 0xC0000000),
 *   executes Channel 8 synchronously under lock, verifies 0x80000000 response code,
 *   and copies updated buffer back to caller.
 */
#define IOCTL_BCM2712_MBOX_PROPERTY \
    CTL_CODE(FILE_DEVICE_RASPUTWIN_MBOX, 0x800, METHOD_BUFFERED, FILE_ANY_ACCESS)

/*
 * IOCTL_BCM2712_MBOX_GET_INFO:
 *   Output (METHOD_BUFFERED): Returns BCM2712_MBOX_SUMMARY snapshot queried from VPU.
 */
#define IOCTL_BCM2712_MBOX_GET_INFO \
    CTL_CODE(FILE_DEVICE_RASPUTWIN_MBOX, 0x801, METHOD_BUFFERED, FILE_READ_ACCESS)

#pragma pack(push, 4)
typedef struct _BCM2712_MBOX_SUMMARY {
    ULONG FirmwareRevision;
    ULONG BoardModel;
    ULONG BoardRevision;
    ULONGLONG BoardSerial;
    ULONG ArmClockHz;
    ULONG ArmMaxClockHz;
    ULONG CoreClockHz;
    ULONG SocTempMilliC;
    ULONG ThrottledFlags;
} BCM2712_MBOX_SUMMARY, *PBCM2712_MBOX_SUMMARY;
#pragma pack(pop)

/* Common VPU Property Tags */
#define RPI_FIRMWARE_STATUS_REQUEST               0x00000000UL
#define RPI_FIRMWARE_STATUS_SUCCESS               0x80000000UL
#define RPI_FIRMWARE_TAG_GET_FW_REV               0x00000001UL
#define RPI_FIRMWARE_TAG_GET_BOARD_MODEL          0x00010001UL
#define RPI_FIRMWARE_TAG_GET_BOARD_REV            0x00010002UL
#define RPI_FIRMWARE_TAG_GET_BOARD_MAC            0x00010003UL
#define RPI_FIRMWARE_TAG_GET_BOARD_SERIAL         0x00010004UL
#define RPI_FIRMWARE_TAG_GET_POWER_STATE          0x00020001UL
#define RPI_FIRMWARE_TAG_SET_POWER_STATE          0x00028001UL
#define RPI_FIRMWARE_TAG_GET_CLOCK_STATE          0x00030001UL
#define RPI_FIRMWARE_TAG_GET_CLOCK_RATE           0x00030002UL
#define RPI_FIRMWARE_TAG_GET_MAX_CLOCK_RATE       0x00030004UL
#define RPI_FIRMWARE_TAG_GET_TEMPERATURE          0x00030006UL
#define RPI_FIRMWARE_TAG_GET_MIN_CLOCK_RATE       0x00030007UL
#define RPI_FIRMWARE_TAG_GET_EDID_BLOCK           0x00030020UL
#define RPI_FIRMWARE_TAG_GET_EDID_BLOCK_DISPLAY   0x00030023UL
#define RPI_FIRMWARE_TAG_GET_DOMAIN_STATE         0x00030030UL
#define RPI_FIRMWARE_TAG_GET_THROTTLED            0x00030046UL
#define RPI_FIRMWARE_TAG_GET_CLOCK_MEASURED       0x00030047UL
#define RPI_FIRMWARE_TAG_NOTIFY_DISPLAY_DONE      0x00030066UL
#define RPI_FIRMWARE_TAG_SET_CLOCK_STATE          0x00038001UL
#define RPI_FIRMWARE_TAG_SET_CLOCK_RATE           0x00038002UL
#define RPI_FIRMWARE_TAG_SET_DOMAIN_STATE         0x00038030UL

/* VPU Property Clock IDs (rpi_firmware_clk_id) */
#define RPI_CLK_ID_EMMC                           1UL
#define RPI_CLK_ID_UART                           2UL
#define RPI_CLK_ID_ARM                            3UL
#define RPI_CLK_ID_CORE                           4UL
#define RPI_CLK_ID_V3D                            5UL
#define RPI_CLK_ID_H264                           6UL
#define RPI_CLK_ID_ISP                            7UL
#define RPI_CLK_ID_SDRAM                          8UL
#define RPI_CLK_ID_PIXEL                          9UL
#define RPI_CLK_ID_PWM                            10UL
#define RPI_CLK_ID_HEVC                           11UL
#define RPI_CLK_ID_EMMC2                          12UL
#define RPI_CLK_ID_M2MC                           13UL
#define RPI_CLK_ID_PIXEL_BVB                      14UL
#define RPI_CLK_ID_VEC                            15UL
#define RPI_CLK_ID_DISP                           16UL

/* VPU Firmware Power Domain IDs (1-based: dt_bindings/power/raspberrypi-power.h + 1) */
#define RPI_FW_DOMAIN_I2C0                        1UL
#define RPI_FW_DOMAIN_I2C1                        2UL
#define RPI_FW_DOMAIN_I2C2                        3UL
#define RPI_FW_DOMAIN_VIDEO_SCALER                4UL
#define RPI_FW_DOMAIN_VPU1                        5UL
#define RPI_FW_DOMAIN_HDMI                        6UL
#define RPI_FW_DOMAIN_USB                         7UL
#define RPI_FW_DOMAIN_VEC                         8UL
#define RPI_FW_DOMAIN_JPEG                        9UL
#define RPI_FW_DOMAIN_H264                        10UL
#define RPI_FW_DOMAIN_V3D                         11UL
#define RPI_FW_DOMAIN_ISP                         12UL
#define RPI_FW_DOMAIN_TRANSPOSER                  20UL

#ifdef _KERNEL_MODE
typedef
_IRQL_requires_max_(PASSIVE_LEVEL)
NTSTATUS
(*PFN_BCM2712_MBOX_PROPERTY)(
    _In_ PVOID Context,
    _Inout_updates_bytes_(BufferSize) PVOID PropertyBuffer,
    _In_ ULONG BufferSize
    );

typedef struct _BCM2712_MBOX_INTERFACE {
    INTERFACE                 InterfaceHeader;
    PFN_BCM2712_MBOX_PROPERTY SubmitProperty;
} BCM2712_MBOX_INTERFACE, *PBCM2712_MBOX_INTERFACE;
#endif

/* =========================================================================
 * 2. RP1 Southbridge Core: Resets, IRQ Mux & OTP (ACPI\RP1B0000 -> rp1core.sys)
 * ========================================================================= */

/* {8C5D10A1-73E2-4B19-A4C2-1F0000192701} */
DEFINE_GUID(GUID_DEVINTERFACE_RP1_CORE,
    0x8c5d10a1, 0x73e2, 0x4b19, 0xa4, 0xc2, 0x1f, 0x00, 0x00, 0x19, 0x27, 0x01);

/* {8C5D10A2-73E2-4B19-A4C2-1F0000192702} */
DEFINE_GUID(GUID_RP1_CORE_BUS_INTERFACE,
    0x8c5d10a2, 0x73e2, 0x4b19, 0xa4, 0xc2, 0x1f, 0x00, 0x00, 0x19, 0x27, 0x02);

#define RP1_CORE_SYMLINK_KERNEL       L"\\DosDevices\\Rp1Core"
#define RP1_CORE_SYMLINK_USER         L"\\\\.\\Rp1Core"

#define RP1_C0_CHIP_ID                0x20001927UL

#define FILE_DEVICE_RASPUTWIN_RP1CORE 0x00008272UL

#define IOCTL_RP1_CORE_GET_INFO \
    CTL_CODE(FILE_DEVICE_RASPUTWIN_RP1CORE, 0x800, METHOD_BUFFERED, FILE_READ_ACCESS)

#define IOCTL_RP1_CORE_IRQ_CONTROL \
    CTL_CODE(FILE_DEVICE_RASPUTWIN_RP1CORE, 0x801, METHOD_BUFFERED, FILE_WRITE_ACCESS)

#pragma pack(push, 4)
typedef struct _RP1_CORE_INFO {
    ULONG     ChipId;
    ULONG     Platform;
    ULONGLONG Bar1SysInfoPhys;
    ULONGLONG PendingIrqMask;
    ULONGLONG EnabledIrqMask;
    ULONG     ResetState;
    ULONG     ResetDone;
} RP1_CORE_INFO, *PRP1_CORE_INFO;

typedef struct _RP1_IRQ_CONTROL_REQ {
    ULONG   Vector;         /* 0 .. 60 */
    BOOLEAN Enable;
    BOOLEAN LevelTriggered; /* TRUE -> set IACK_EN */
    UCHAR   Reserved[2];
} RP1_IRQ_CONTROL_REQ, *PRP1_IRQ_CONTROL_REQ;
#pragma pack(pop)

#ifdef _KERNEL_MODE
typedef
_IRQL_requires_max_(HIGH_LEVEL)
NTSTATUS
(*PFN_RP1_ENABLE_INTERRUPT)(
    _In_ PVOID Context,
    _In_ ULONG Vector,
    _In_ BOOLEAN Enable,
    _In_ BOOLEAN LevelTriggered
    );

typedef
_IRQL_requires_max_(HIGH_LEVEL)
VOID
(*PFN_RP1_ACK_LEVEL_INTERRUPT)(
    _In_ PVOID Context,
    _In_ ULONG Vector
    );

typedef
_IRQL_requires_max_(HIGH_LEVEL)
ULONGLONG
(*PFN_RP1_READ_PENDING_INTERRUPTS)(
    _In_ PVOID Context
    );

typedef
_IRQL_requires_max_(DISPATCH_LEVEL)
NTSTATUS
(*PFN_RP1_RESET_CONTROL)(
    _In_ PVOID Context,
    _In_ ULONG ResetBitMask,
    _In_ BOOLEAN AssertReset
    );

typedef struct _RP1_CORE_INTERFACE {
    INTERFACE                        InterfaceHeader;
    PFN_RP1_ENABLE_INTERRUPT         EnableInterrupt;
    PFN_RP1_ACK_LEVEL_INTERRUPT      AckLevelInterrupt;
    PFN_RP1_READ_PENDING_INTERRUPTS  ReadPendingInterrupts;
    PFN_RP1_RESET_CONTROL            ResetControl;
} RP1_CORE_INTERFACE, *PRP1_CORE_INTERFACE;
#endif

/* =========================================================================
 * 3. RP1 Clock & PLL Controller (ACPI\RP1B0001 -> rp1clk.sys)
 * ========================================================================= */

/* {9D6E20B1-84F3-4C2A-B5D3-2F0001800001} */
DEFINE_GUID(GUID_DEVINTERFACE_RP1_CLK,
    0x9d6e20b1, 0x84f3, 0x4c2a, 0xb5, 0xd3, 0x2f, 0x00, 0x01, 0x80, 0x00, 0x01);

/* {9D6E20B2-84F3-4C2A-B5D3-2F0001800002} */
DEFINE_GUID(GUID_RP1_CLK_BUS_INTERFACE,
    0x9d6e20b2, 0x84f3, 0x4c2a, 0xb5, 0xd3, 0x2f, 0x00, 0x01, 0x80, 0x00, 0x02);

#define RP1_CLK_SYMLINK_KERNEL        L"\\DosDevices\\Rp1Clk"
#define RP1_CLK_SYMLINK_USER          L"\\\\.\\Rp1Clk"

#define FILE_DEVICE_RASPUTWIN_RP1CLK  0x00008273UL

#define IOCTL_RP1_CLK_GET_SUMMARY \
    CTL_CODE(FILE_DEVICE_RASPUTWIN_RP1CLK, 0x800, METHOD_BUFFERED, FILE_READ_ACCESS)

/* Clock IDs matching dt-bindings/clock/rp1.h */
#define RP1_CLK_ID_SYS          12UL
#define RP1_CLK_ID_SLOW_SYS     13UL
#define RP1_CLK_ID_DMA          14UL
#define RP1_CLK_ID_UART         15UL
#define RP1_CLK_ID_ETH          16UL
#define RP1_CLK_ID_PWM0         17UL
#define RP1_CLK_ID_PWM1         18UL
#define RP1_CLK_ID_AUDIO_IN     19UL
#define RP1_CLK_ID_AUDIO_OUT    20UL
#define RP1_CLK_ID_I2S          21UL
#define RP1_CLK_ID_ETH_TSU      29UL
#define RP1_CLK_ID_ADC          30UL

#pragma pack(push, 4)
typedef struct _RP1_CLK_SUMMARY {
    ULONG XoscHz;
    ULONG PllSysCoreHz;
    ULONG PllSysHz;
    ULONG PllSysPriPhHz;
    ULONG PllSysSecHz;
    ULONG PllAudioCoreHz;
    ULONG ClkSysHz;
    ULONG ClkSlowSysHz;
    ULONG ClkEthHz;
    ULONG ClkEthTsuHz;
    ULONG ClkUartHz;
    ULONG ClkDmaHz;
    ULONG Fc0MeasuredClkSysKhz;
    ULONG Fc0MeasuredClkEthKhz;
} RP1_CLK_SUMMARY, *PRP1_CLK_SUMMARY;
#pragma pack(pop)

#ifdef _KERNEL_MODE
typedef
_IRQL_requires_max_(DISPATCH_LEVEL)
NTSTATUS
(*PFN_RP1_CLK_ENABLE)(
    _In_ PVOID Context,
    _In_ ULONG ClockId,
    _In_ BOOLEAN Enable
    );

typedef
_IRQL_requires_max_(DISPATCH_LEVEL)
ULONG
(*PFN_RP1_CLK_GET_RATE)(
    _In_ PVOID Context,
    _In_ ULONG ClockId
    );

typedef struct _RP1_CLK_INTERFACE {
    INTERFACE            InterfaceHeader;
    PFN_RP1_CLK_ENABLE   EnableClock;
    PFN_RP1_CLK_GET_RATE GetClockRate;
} RP1_CLK_INTERFACE, *PRP1_CLK_INTERFACE;
#endif

/* =========================================================================
 * 4. RP1 54-Pin GPIO, RIO & Padmux Controller (ACPI\RP1B0003 -> rp1gpio.sys)
 * ========================================================================= */

/* {AE7F30C1-95A4-4D3B-C6E4-3F000D000001} */
DEFINE_GUID(GUID_DEVINTERFACE_RP1_GPIO,
    0xae7f30c1, 0x95a4, 0x4d3b, 0xc6, 0xe4, 0x3f, 0x00, 0x0d, 0x00, 0x00, 0x01);

/* {AE7F30C2-95A4-4D3B-C6E4-3F000D000002} */
DEFINE_GUID(GUID_RP1_GPIO_BUS_INTERFACE,
    0xae7f30c2, 0x95a4, 0x4d3b, 0xc6, 0xe4, 0x3f, 0x00, 0x0d, 0x00, 0x00, 0x02);

/* {AE7F30C3-95A4-4D3B-C6E4-3F000D000003} */
DEFINE_GUID(GUID_RP1_GPIO_PINMUX_INTERFACE,
    0xae7f30c3, 0x95a4, 0x4d3b, 0xc6, 0xe4, 0x3f, 0x00, 0x0d, 0x00, 0x00, 0x03);

#define RP1_GPIO_SYMLINK_KERNEL       L"\\DosDevices\\Rp1Gpio"
#define RP1_GPIO_SYMLINK_USER         L"\\\\.\\Rp1Gpio"
#define RP1_GPIO_CTL_DEVICE_NAME      L"\\Device\\Rp1GpioCtl"

#define RP1_GPIO_TOTAL_PINS           54UL
#define RP1_HEADER_GPIOS              28UL
#define RP1_HEADER_GPIO_MASK          ((1ULL << RP1_HEADER_GPIOS) - 1ULL)
#define RP1_PIN_OWNER_NONE            0UL
#define RP1_PIN_BUS_I2C               1UL
#define RP1_PIN_BUS_SPI               2UL
#define RP1_PIN_BUS_UART              3UL
#define RP1_PIN_BUS_I2C_RAW           4UL
#define RP1_PIN_BUS_SPI_RAW           5UL
#define RP1_PIN_OWNER_MAKE(B, Id)     (((ULONG)(B) << 16) | ((ULONG)(Id) & 0xFFFFUL))
#define RP1_GPIO_FSEL_ALT0            0UL
#define RP1_GPIO_FSEL_ALT1            1UL
#define RP1_GPIO_FSEL_ALT2            2UL
#define RP1_GPIO_FSEL_ALT3            3UL
#define RP1_GPIO_FSEL_ALT4            4UL
#define RP1_GPIO_FSEL_GPIO            5UL
#define RP1_GPIO_FSEL_ALT6            6UL
#define RP1_GPIO_FSEL_ALT7            7UL
#define RP1_GPIO_FSEL_ALT8            8UL
#define RP1_GPIO_FSEL_NONE            0x1FUL

#define RP1_GPIO_PULL_NONE            0UL
#define RP1_GPIO_PULL_DOWN            1UL
#define RP1_GPIO_PULL_UP              2UL

#define FILE_DEVICE_RASPUTWIN_RP1GPIO 0x00008274UL

#define IOCTL_RP1_GPIO_GET_SUMMARY \
    CTL_CODE(FILE_DEVICE_RASPUTWIN_RP1GPIO, 0x800, METHOD_BUFFERED, FILE_READ_ACCESS)

#define IOCTL_RP1_GPIO_GET_PIN \
    CTL_CODE(FILE_DEVICE_RASPUTWIN_RP1GPIO, 0x801, METHOD_BUFFERED, FILE_READ_ACCESS)

#define IOCTL_RP1_GPIO_SET_PIN \
    CTL_CODE(FILE_DEVICE_RASPUTWIN_RP1GPIO, 0x802, METHOD_BUFFERED, FILE_WRITE_ACCESS)

#pragma pack(push, 4)
typedef struct _RP1_GPIO_SUMMARY {
    ULONG     TotalPins;
    ULONGLONG RioInMask;       /* Live 54-bit input state across Banks 0..2 */
    ULONGLONG RioOutMask;      /* Live 54-bit output latch across Banks 0..2 */
    ULONGLONG RioOeMask;       /* Live 54-bit output-enable across Banks 0..2 */
    ULONG     Gpio32Ctrl;      /* Ethernet PHY reset pin (Bank 1 offset 4) */
    ULONG     Gpio32Pad;
    ULONG     Gpio45Ctrl;      /* PWM1_CHAN3 Fan pin (Bank 2 offset 11) */
    ULONG     Gpio45Pad;
} RP1_GPIO_SUMMARY, *PRP1_GPIO_SUMMARY;

typedef struct _RP1_GPIO_PIN_STATE {
    ULONG Pin;                 /* 0 .. 53 */
    ULONG FuncSel;             /* 0..8 or 0x1F */
    ULONG IsOutput;            /* 1 = output, 0 = input */
    ULONG Level;               /* 1 = high, 0 = low */
    ULONG Pull;                /* 0 = none, 1 = down, 2 = up */
    ULONG DriveMa;             /* 2, 4, 8, or 12 */
    ULONG RawCtrl;
    ULONG RawPad;
} RP1_GPIO_PIN_STATE, *PRP1_GPIO_PIN_STATE;

#define RP1_GPIO_SET_FLAG_FSEL        0x00000001UL
#define RP1_GPIO_SET_FLAG_DIR         0x00000002UL
#define RP1_GPIO_SET_FLAG_LEVEL       0x00000004UL
#define RP1_GPIO_SET_FLAG_PULL        0x00000008UL
#define RP1_GPIO_SET_FLAG_DRIVE       0x00000010UL

typedef struct _RP1_GPIO_PIN_CONFIG {
    ULONG Pin;                 /* 0 .. 53 */
    ULONG Flags;               /* RP1_GPIO_SET_FLAG_* */
    ULONG FuncSel;
    ULONG IsOutput;
    ULONG Level;
    ULONG Pull;
    ULONG DriveMa;
} RP1_GPIO_PIN_CONFIG, *PRP1_GPIO_PIN_CONFIG;
#pragma pack(pop)

#ifdef _KERNEL_MODE
typedef
_IRQL_requires_max_(DISPATCH_LEVEL)
NTSTATUS
(*PFN_RP1_GPIO_CONFIGURE_PIN)(
    _In_ PVOID Context,
    _In_ const RP1_GPIO_PIN_CONFIG *Config
    );

typedef
_IRQL_requires_max_(HIGH_LEVEL)
NTSTATUS
(*PFN_RP1_GPIO_SET_LEVEL)(
    _In_ PVOID Context,
    _In_ ULONG Pin,
    _In_ BOOLEAN High
    );

typedef
_IRQL_requires_max_(HIGH_LEVEL)
NTSTATUS
(*PFN_RP1_GPIO_GET_LEVEL)(
    _In_ PVOID Context,
    _In_ ULONG Pin,
    _Out_ PBOOLEAN High
    );

typedef struct _RP1_GPIO_INTERFACE {
    INTERFACE                   InterfaceHeader;
    PFN_RP1_GPIO_CONFIGURE_PIN  ConfigurePin;
    PFN_RP1_GPIO_SET_LEVEL      SetLevel;
    PFN_RP1_GPIO_GET_LEVEL      GetLevel;
} RP1_GPIO_INTERFACE, *PRP1_GPIO_INTERFACE;

typedef struct _RP1_PINMUX_PIN_DESC {
    ULONG Pin;
    ULONG FuncSel;
    ULONG Pull;
} RP1_PINMUX_PIN_DESC, *PRP1_PINMUX_PIN_DESC;

typedef
_IRQL_requires_max_(DISPATCH_LEVEL)
NTSTATUS
(*PFN_RP1_PINMUX_CLAIM)(
    _In_ PVOID Context,
    _In_ ULONG OwnerTag,
    _In_reads_(PinCount) const RP1_PINMUX_PIN_DESC *Pins,
    _In_ ULONG PinCount
    );

typedef
_IRQL_requires_max_(DISPATCH_LEVEL)
VOID
(*PFN_RP1_PINMUX_RELEASE)(
    _In_ PVOID Context,
    _In_ ULONG OwnerTag,
    _In_reads_(PinCount) const ULONG *PinNumbers,
    _In_ ULONG PinCount
    );

typedef struct _RP1_GPIO_PINMUX_INTERFACE {
    INTERFACE              InterfaceHeader;
    PFN_RP1_PINMUX_CLAIM   ClaimPins;
    PFN_RP1_PINMUX_RELEASE ReleasePins;
} RP1_GPIO_PINMUX_INTERFACE, *PRP1_GPIO_PINMUX_INTERFACE;
#endif

/* =========================================================================
 * 5. RP1 Cadence GEM Gigabit Ethernet (ACPI\RP1B0002 -> rp1eth.sys)
 * ========================================================================= */

#define RP1_ETH_SYMLINK_KERNEL        L"\\DosDevices\\Rp1Eth"
#define RP1_ETH_SYMLINK_USER          L"\\\\.\\Rp1Eth"
#define RP1_ETH_CTL_DEVICE_NAME       L"\\Device\\Rp1EthCtl"

#define FILE_DEVICE_RASPUTWIN_RP1ETH  0x00008275UL

#define IOCTL_RP1_ETH_GET_DIAG \
    CTL_CODE(FILE_DEVICE_RASPUTWIN_RP1ETH, 0x800, METHOD_BUFFERED, FILE_READ_ACCESS)

#define IOCTL_RP1_ETH_GET_DIAG_EX \
    CTL_CODE(FILE_DEVICE_RASPUTWIN_RP1ETH, 0x801, METHOD_BUFFERED, FILE_READ_ACCESS)

#pragma pack(push, 4)
typedef struct _RP1_ETH_DIAG {
    ULONG     ModuleId;        /* MACB_MID (e.g. 0x00070109 for Cadence GEM) */
    ULONG     DesignCfg1;
    ULONG     DesignCfg6;
    ULONG     PhyId;           /* MII_PHYSID1 << 16 | MII_PHYSID2 (BCM54213PE) */
    ULONG     PhyAddr;
    ULONG     Bmsr;            /* MII Basic Mode Status Register */
    ULONG     LinkUp;
    ULONG     SpeedMbps;       /* 10, 100, 1000 */
    ULONG     FullDuplex;
    UCHAR     MacAddress[6];
    USHORT    Reserved;
    ULONGLONG TxPackets;
    ULONGLONG RxPackets;
    ULONGLONG TxBytes;
    ULONGLONG RxBytes;
    ULONGLONG IrqCount;
} RP1_ETH_DIAG, *PRP1_ETH_DIAG;

typedef struct _RP1_ETH_DIAG_EX {
    RP1_ETH_DIAG Base;
    ULONG        GemNcr;
    ULONG        GemNcfgr;
    ULONG        GemRsr;
    ULONG        GemTsr;
    ULONG        GemImr;
    ULONG        RxTail;
    ULONG        TxHead;
    ULONG        TxTail;
    ULONG        RxSlotAddrLo;
    ULONG        HwResetCount;
    ULONG        LastIsrFlags;
    ULONG        RxRingFullHits;
} RP1_ETH_DIAG_EX, *PRP1_ETH_DIAG_EX;
#pragma pack(pop)

/* =========================================================================
 * 6. BCM2712 SoC GPIO & Pinmux (ACPI\BRCM2710 GIO0 + BRCM271A GIOA -> bcm2712gpio.sys)
 * ========================================================================= */

/* {BF8140D1-A6B5-4E4C-D7F5-4F2710850001} */
DEFINE_GUID(GUID_DEVINTERFACE_BCM2712_GPIO,
    0xbf8140d1, 0xa6b5, 0x4e4c, 0xd7, 0xf5, 0x4f, 0x27, 0x10, 0x85, 0x00, 0x01);

#define BCM2712_GPIO_SYMLINK_KERNEL      L"\\DosDevices\\Bcm2712Gpio"
#define BCM2712_GPIO_SYMLINK_USER        L"\\\\.\\Bcm2712Gpio"
#define BCM2712_GPIO_AON_SYMLINK_KERNEL  L"\\DosDevices\\Bcm2712GpioAon"
#define BCM2712_GPIO_AON_SYMLINK_USER    L"\\\\.\\Bcm2712GpioAon"

#define BCM2712_GIO0_PIN_PWR_BUTTON      20UL
#define BCM2712_GIO0_PIN_BT_RTS          24UL
#define BCM2712_GIO0_PIN_BT_CTS          25UL
#define BCM2712_GIO0_PIN_BT_TXD          26UL
#define BCM2712_GIO0_PIN_BT_RXD          27UL
#define BCM2712_GIO0_PIN_WL_ON           28UL
#define BCM2712_GIO0_PIN_BT_ON           29UL

#define FILE_DEVICE_RASPUTWIN_BCMGPIO    0x00008276UL

#define IOCTL_BCM2712_GPIO_GET_SUMMARY \
    CTL_CODE(FILE_DEVICE_RASPUTWIN_BCMGPIO, 0x800, METHOD_BUFFERED, FILE_READ_ACCESS)

#define IOCTL_BCM2712_GPIO_SET_PIN \
    CTL_CODE(FILE_DEVICE_RASPUTWIN_BCMGPIO, 0x801, METHOD_BUFFERED, FILE_WRITE_ACCESS)

#define IOCTL_BCM2712_GPIO_GET_PIN \
    CTL_CODE(FILE_DEVICE_RASPUTWIN_BCMGPIO, 0x802, METHOD_BUFFERED, FILE_READ_ACCESS)

#pragma pack(push, 4)
typedef struct _BCM2712_GPIO_SUMMARY {
    ULONG     IsAon;           /* 0 = GIO0, 1 = GIOA */
    ULONG     IsSteppingD0;    /* 0 = C0/C1, 1 = D0 */
    ULONGLONG GioPhysBase;
    ULONGLONG PinctrlPhysBase;
    ULONG     Bank0Data;
    ULONG     Bank0IoDir;      /* 0 = output, 1 = input */
    ULONG     Bank0Oden;
    ULONG     Bank1Data;
    ULONG     Bank1IoDir;
    ULONG     UartMuxReg;      /* Pinctrl mux reg covering GPIO 24..29 */
    ULONG     WlOnLevel;
    ULONG     BtOnLevel;
} BCM2712_GPIO_SUMMARY, *PBCM2712_GPIO_SUMMARY;

typedef struct _BCM2712_GPIO_PIN_REQ {
    ULONG Pin;                 /* 0 .. 53 */
    ULONG IsOutput;            /* 1 = output, 0 = input */
    ULONG Level;               /* 1 = high, 0 = low */
} BCM2712_GPIO_PIN_REQ, *PBCM2712_GPIO_PIN_REQ;
#pragma pack(pop)

/* =========================================================================
 * 7. BCM2712 High-Speed Bluetooth 5.0 HCI UART (ACPI\BRCM7271 -> bcm2712bth.sys)
 * ========================================================================= */

#define BCM2712_BTH_SYMLINK_KERNEL       L"\\DosDevices\\Bcm2712Bth"
#define BCM2712_BTH_SYMLINK_USER         L"\\\\.\\Bcm2712Bth"
#define BCM2712_BTH_CTL_DEVICE_NAME      L"\\Device\\Bcm2712BthCtl"

#define FILE_DEVICE_RASPUTWIN_BCMBTH     0x00008277UL

#define IOCTL_BCM2712_BTH_GET_DIAG \
    CTL_CODE(FILE_DEVICE_RASPUTWIN_BCMBTH, 0x800, METHOD_BUFFERED, FILE_READ_ACCESS)

#pragma pack(push, 4)
typedef struct _BCM2712_BTH_DIAG {
    ULONG     FirmwareLoaded;
    ULONG     OperationalBaud;
    ULONG     HcdCommandsSent;
    ULONG     BthxVersion;
    UCHAR     BdAddr[6];       /* MSB-first display order D8:3A:DD:... */
    UCHAR     HciVersion;
    UCHAR     LmpVersion;
    USHORT    HciRevision;
    USHORT    LmpSubversion;
    ULONGLONG TxHciPackets;
    ULONGLONG RxHciEvents;
    ULONGLONG RxHciAclPackets;
    ULONGLONG TxBytes;
    ULONGLONG RxBytes;
    ULONGLONG UartIrqCount;
    ULONGLONG RxFrameErrors;
} BCM2712_BTH_DIAG, *PBCM2712_BTH_DIAG;
#pragma pack(pop)

/* =========================================================================
 * 8. CYW43455 SDIO Backplane & Firmware Loader (SD\VID_02D0&PID_4345&FN_1,3)
 * ========================================================================= */

/* {D19250E1-B7C6-4F5D-8E12-5A43455D1001} */
DEFINE_GUID(GUID_DEVINTERFACE_BRCMFMAC_FN1,
    0xd19250e1, 0xb7c6, 0x4f5d, 0x8e, 0x12, 0x5a, 0x43, 0x45, 0x5d, 0x10, 0x01);

/* {D19250E2-B7C6-4F5D-8E12-5A43455D1002} */
DEFINE_GUID(GUID_BRCMFMAC_FN1_BUS_INTERFACE,
    0xd19250e2, 0xb7c6, 0x4f5d, 0x8e, 0x12, 0x5a, 0x43, 0x45, 0x5d, 0x10, 0x02);

#define BRCMFMAC_FN1_SYMLINK_KERNEL      L"\\DosDevices\\BrcmFmacFn1"
#define BRCMFMAC_FN1_SYMLINK_USER        L"\\\\.\\BrcmFmacFn1"
#define BRCMFMAC_FN1_CTL_DEVICE_NAME     L"\\Device\\BrcmFmacFn1Ctl"

#define FILE_DEVICE_RASPUTWIN_BRCMSDIO   0x00008278UL

#define IOCTL_BRCMFMAC_SDIO_GET_DIAG \
    CTL_CODE(FILE_DEVICE_RASPUTWIN_BRCMSDIO, 0x800, METHOD_BUFFERED, FILE_READ_ACCESS)

#define IOCTL_BRCMFMAC_SDIO_QUERY_BUS_IF \
    CTL_CODE(FILE_DEVICE_RASPUTWIN_BRCMSDIO, 0x801, METHOD_BUFFERED, FILE_ANY_ACCESS)

#pragma pack(push, 4)
typedef struct _BRCMFMAC_SDIO_DIAG {
    ULONG     ChipId;            /* Expected 0x4345 (17221) */
    ULONG     ChipRev;           /* Expected 6 or 9 */
    ULONG     ChipCommonBase;    /* 0x18000000 */
    ULONG     SdioCoreBase;      /* e.g. 0x18002000 */
    ULONG     SdioCoreRev;
    ULONG     ArmCr4Base;        /* e.g. 0x18003000 */
    ULONG     ArmCr4WrapBase;
    ULONG     D11CoreBase;       /* e.g. 0x18001000 */
    ULONG     PmuCoreBase;
    ULONG     TcmRamBase;        /* 0x00198000 on BCM43455 */
    ULONG     TcmRamSize;        /* e.g. 0x000C8000 (800 KB) */
    ULONG     FirmwareBytes;
    ULONG     NvramBytes;
    ULONG     FirmwareLoaded;    /* 1 = CR4 booted */
    ULONG     CccrIoEnable;      /* CCCR 0x02 */
    ULONG     CccrIoReady;       /* CCCR 0x03 (bit 2 = F2 Ready!) */
    ULONG     ChipClkCsr;        /* F1 0x1000E */
    ULONG     SdioIntStatus;     /* SDIO core intstatus */
    UCHAR     WifiMac[6];        /* Factory OTP Wi-Fi MAC */
    USHORT    Reserved;
} BRCMFMAC_SDIO_DIAG, *PBRCMFMAC_SDIO_DIAG;
#pragma pack(pop)

#ifdef _KERNEL_MODE
typedef
_IRQL_requires_max_(DISPATCH_LEVEL)
VOID
(*PFN_BRCMFMAC_FN2_IRQ_CB)(
    _In_ PVOID Context
    );

typedef
_IRQL_requires_max_(PASSIVE_LEVEL)
NTSTATUS
(*PFN_BRCMFMAC_RW_BYTE)(
    _In_ PVOID Context,
    _In_ UCHAR FunctionNum,      /* 0 or 1 */
    _In_ ULONG Address,
    _In_ BOOLEAN Write,
    _Inout_ PUCHAR Data
    );

typedef
_IRQL_requires_max_(PASSIVE_LEVEL)
NTSTATUS
(*PFN_BRCMFMAC_RW_BACKPLANE32)(
    _In_ PVOID Context,
    _In_ ULONG BackplaneAddr,
    _In_ BOOLEAN Write,
    _Inout_ PULONG Value
    );

typedef
_IRQL_requires_max_(PASSIVE_LEVEL)
NTSTATUS
(*PFN_BRCMFMAC_SET_WINDOW)(
    _In_ PVOID Context,
    _In_ ULONG BackplaneAddr
    );

typedef
_IRQL_requires_max_(PASSIVE_LEVEL)
VOID
(*PFN_BRCMFMAC_SET_IRQ_CB)(
    _In_ PVOID Context,
    _In_opt_ PFN_BRCMFMAC_FN2_IRQ_CB Callback,
    _In_opt_ PVOID CallbackContext
    );

typedef
_IRQL_requires_max_(DISPATCH_LEVEL)
VOID
(*PFN_BRCMFMAC_ACK_IRQ)(
    _In_ PVOID Context
    );

typedef struct _BRCMFMAC_FN1_BUS_INTERFACE {
    PVOID                         Context;
    PFN_BRCMFMAC_RW_BYTE          RwByte;
    PFN_BRCMFMAC_RW_BACKPLANE32   RwBackplane32;
    PFN_BRCMFMAC_SET_WINDOW       SetBackplaneWindow;
    PFN_BRCMFMAC_SET_IRQ_CB       SetIrqCallback;
    PFN_BRCMFMAC_ACK_IRQ          AckIrq;
    ULONG                         ChipId;
    ULONG                         ChipRev;
    ULONG                         ChipCommonBase;
    ULONG                         SdioCoreBase;
    ULONG                         SdioCoreRev;
    UCHAR                         WifiMac[6];
    USHORT                        Reserved;
} BRCMFMAC_FN1_BUS_INTERFACE, *PBRCMFMAC_FN1_BUS_INTERFACE;
#endif

/* =========================================================================
 * 9. CYW43455 802.11ac Dual-Band WifiCx Driver (SD\VID_02D0&PID_4345&FN_2 -> brcmfmac.sys)
 * ========================================================================= */

#define BRCMFMAC_WIFI_SYMLINK_KERNEL      L"\\DosDevices\\BrcmFmacWifi"
#define BRCMFMAC_WIFI_SYMLINK_USER        L"\\\\.\\BrcmFmacWifi"
#define BRCMFMAC_WIFI_CTL_DEVICE_NAME     L"\\Device\\BrcmFmacWifiCtl"

#define FILE_DEVICE_RASPUTWIN_BRCMWIFI    0x00008279UL

#define IOCTL_BRCMFMAC_WIFI_GET_DIAG \
    CTL_CODE(FILE_DEVICE_RASPUTWIN_BRCMWIFI, 0x800, METHOD_BUFFERED, FILE_READ_ACCESS)

#pragma pack(push, 4)
typedef struct _BRCMFMAC_WIFI_DIAG {
    ULONG     RadioUp;               /* 1 = BRCMF_C_UP succeeded */
    ULONG     ClmLoaded;             /* 1 = cyfmac43455-sdio.clm_blob uploaded */
    ULONG     ClmBytes;
    ULONG     SdpcmVersion;          /* Expected 4 */
    ULONG     TxSeq;
    ULONG     TxMax;
    ULONG     RxSeq;
    ULONG     BcdcCtrlSent;
    ULONG     RxEvents;
    ULONG     ScanCount;
    ULONG     LastScanBssCount;
    ULONG     Connected;
    ULONG     ConnectedChannel;
    LONG      ConnectedRssi;
    ULONG     LastWdiMessageId;
    ULONG     WdiCommandsHandled;
    ULONGLONG TxDataPackets;
    ULONGLONG RxDataPackets;
    ULONGLONG TxDataBytes;
    ULONGLONG RxDataBytes;
    UCHAR     MacAddress[6];
    UCHAR     ConnectedBssid[6];
    CHAR      FirmwareVer[96];
} BRCMFMAC_WIFI_DIAG, *PBRCMFMAC_WIFI_DIAG;
#pragma pack(pop)

/* =========================================================================
 * 10. BCM2712 iproc-rng200 Hardware RNG (ACPI\BRCM2718 -> bcm2712rng.sys)
 * ========================================================================= */

/* {E2A360F1-C8D7-4A6E-9F23-6B2718000001} */
DEFINE_GUID(GUID_DEVINTERFACE_BCM2712_RNG,
    0xe2a360f1, 0xc8d7, 0x4a6e, 0x9f, 0x23, 0x6b, 0x27, 0x18, 0x00, 0x00, 0x01);

#define BCM2712_RNG_SYMLINK_KERNEL        L"\\DosDevices\\Bcm2712Rng"
#define BCM2712_RNG_SYMLINK_USER          L"\\\\.\\Bcm2712Rng"

#define FILE_DEVICE_RASPUTWIN_BCMRNG      0x0000827AUL

#define IOCTL_BCM2712_RNG_GET_DIAG \
    CTL_CODE(FILE_DEVICE_RASPUTWIN_BCMRNG, 0x800, METHOD_BUFFERED, FILE_READ_ACCESS)

#define IOCTL_BCM2712_RNG_READ \
    CTL_CODE(FILE_DEVICE_RASPUTWIN_BCMRNG, 0x801, METHOD_BUFFERED, FILE_READ_ACCESS)

#pragma pack(push, 4)
typedef struct _BCM2712_RNG_DIAG {
    ULONG     Ctrl;
    ULONG     FifoCount;
    ULONG     TotalWarmUpCount;
    ULONG     IntStatus;
    ULONGLONG BytesGenerated;
    ULONG     WarmupResets;
    ULONG     SampleWord;
} BCM2712_RNG_DIAG, *PBCM2712_RNG_DIAG;
#pragma pack(pop)

/* =========================================================================
 * 11. BCM2712 Power Management & Hardware Watchdog (ACPI\BRCM2719 -> bcm2712pm.sys)
 * ========================================================================= */

/* {E3B471F2-D9E8-4B7F-A034-7C2719000001} */
DEFINE_GUID(GUID_DEVINTERFACE_BCM2712_PM,
    0xe3b471f2, 0xd9e8, 0x4b7f, 0xa0, 0x34, 0x7c, 0x27, 0x19, 0x00, 0x00, 0x01);

#define BCM2712_PM_SYMLINK_KERNEL         L"\\DosDevices\\Bcm2712Pm"
#define BCM2712_PM_SYMLINK_USER           L"\\\\.\\Bcm2712Pm"

#define FILE_DEVICE_RASPUTWIN_BCMPM       0x0000827BUL

#define IOCTL_BCM2712_PM_GET_INFO \
    CTL_CODE(FILE_DEVICE_RASPUTWIN_BCMPM, 0x800, METHOD_BUFFERED, FILE_READ_ACCESS)

#define IOCTL_BCM2712_PM_WDOG_START \
    CTL_CODE(FILE_DEVICE_RASPUTWIN_BCMPM, 0x801, METHOD_BUFFERED, FILE_WRITE_ACCESS)

#define IOCTL_BCM2712_PM_WDOG_PET \
    CTL_CODE(FILE_DEVICE_RASPUTWIN_BCMPM, 0x802, METHOD_BUFFERED, FILE_WRITE_ACCESS)

#define IOCTL_BCM2712_PM_WDOG_STOP \
    CTL_CODE(FILE_DEVICE_RASPUTWIN_BCMPM, 0x803, METHOD_BUFFERED, FILE_WRITE_ACCESS)

#pragma pack(push, 4)
typedef struct _BCM2712_PM_INFO {
    ULONG Rstc;
    ULONG Rsts;
    ULONG WdogRaw;
    ULONG BootPartition;
    ULONG WasWatchdogReset;
    ULONG WatchdogRunning;
    ULONG TimeoutMsRemaining;
    ULONG ConfiguredTimeoutMs;
} BCM2712_PM_INFO, *PBCM2712_PM_INFO;
#pragma pack(pop)

/* =========================================================================
 * 12. RP1 5-Channel 12-Bit SAR ADC + Die Temp (ACPI\RP1B000A -> rp1adc.sys)
 * ========================================================================= */

/* {E4C582F3-EAF9-4C80-B145-8D000A000001} */
DEFINE_GUID(GUID_DEVINTERFACE_RP1_ADC,
    0xe4c582f3, 0xeaf9, 0x4c80, 0xb1, 0x45, 0x8d, 0x00, 0x0a, 0x00, 0x00, 0x01);

#define RP1_ADC_SYMLINK_KERNEL            L"\\DosDevices\\Rp1Adc"
#define RP1_ADC_SYMLINK_USER              L"\\\\.\\Rp1Adc"

#define FILE_DEVICE_RASPUTWIN_RP1ADC      0x0000827CUL

#define IOCTL_RP1_ADC_GET_SUMMARY \
    CTL_CODE(FILE_DEVICE_RASPUTWIN_RP1ADC, 0x800, METHOD_BUFFERED, FILE_READ_ACCESS)

#define IOCTL_RP1_ADC_READ_CHANNEL \
    CTL_CODE(FILE_DEVICE_RASPUTWIN_RP1ADC, 0x801, METHOD_BUFFERED, FILE_READ_ACCESS)

#pragma pack(push, 4)
typedef struct _RP1_ADC_SUMMARY {
    ULONG  CsReg;
    ULONG  DivReg;
    ULONG  ClockEnabled;
    USHORT RawChannel[5];
    USHORT ChannelMv[5];
    LONG   TempMilliC;
    ULONG  ConversionErrors;
} RP1_ADC_SUMMARY, *PRP1_ADC_SUMMARY;

typedef struct _RP1_ADC_CHANNEL_READING {
    ULONG Channel;
    ULONG Raw12Bit;
    ULONG Millivolts;
    LONG  TempMilliC;
} RP1_ADC_CHANNEL_READING, *PRP1_ADC_CHANNEL_READING;
#pragma pack(pop)

/* =========================================================================
 * 13. RP1 DesignWare I2C Companion Userland Control Interface (\\.\Rp1I2cN)
 * ========================================================================= */

#define FILE_DEVICE_RASPUTWIN_RP1I2C      0x0000827DUL

#define IOCTL_RP1_I2C_TRANSFER \
    CTL_CODE(FILE_DEVICE_RASPUTWIN_RP1I2C, 0x800, METHOD_BUFFERED, FILE_READ_ACCESS | FILE_WRITE_ACCESS)

#define IOCTL_RP1_I2C_GET_INFO \
    CTL_CODE(FILE_DEVICE_RASPUTWIN_RP1I2C, 0x801, METHOD_BUFFERED, FILE_READ_ACCESS)

#define RP1_I2C_IOCTL_MAX_BYTES           512UL
#define RP1_I2C_FLAG_10BIT                0x0001U

#pragma pack(push, 4)
typedef struct _RP1_I2C_INFO {
    ULONG ControllerIndex;
    ULONG TxFifoDepth;
    ULONG RxFifoDepth;
    ULONG CompType;
    ULONG CompParam1;
} RP1_I2C_INFO, *PRP1_I2C_INFO;

typedef struct _RP1_I2C_XFER_REQ {
    USHORT SlaveAddress;
    USHORT Flags;
    ULONG  SpeedHz;
    ULONG  WriteLen;
    ULONG  ReadLen;
    UCHAR  Data[RP1_I2C_IOCTL_MAX_BYTES];
} RP1_I2C_XFER_REQ, *PRP1_I2C_XFER_REQ;
#pragma pack(pop)

/* =========================================================================
 * 14. RP1 DesignWare SPI Companion Userland Control Interface (\\.\Rp1SpiN)
 * ========================================================================= */

#define FILE_DEVICE_RASPUTWIN_RP1SPI      0x0000827EUL

#define IOCTL_RP1_SPI_TRANSFER \
    CTL_CODE(FILE_DEVICE_RASPUTWIN_RP1SPI, 0x800, METHOD_BUFFERED, FILE_READ_ACCESS | FILE_WRITE_ACCESS)

#define IOCTL_RP1_SPI_GET_INFO \
    CTL_CODE(FILE_DEVICE_RASPUTWIN_RP1SPI, 0x801, METHOD_BUFFERED, FILE_READ_ACCESS)

#define RP1_SPI_IOCTL_MAX_BYTES           65536UL

#pragma pack(push, 4)
typedef struct _RP1_SPI_INFO {
    ULONG ControllerIndex;
    ULONG IsSlaveOnly;
    ULONG DfsOffset;
    ULONG FifoDepth;
    ULONG Version;
} RP1_SPI_INFO, *PRP1_SPI_INFO;

typedef struct _RP1_SPI_XFER_HDR {
    ULONG SpeedHz;
    ULONG Mode;        /* 0..3: bit0=CPHA, bit1=CPOL */
    ULONG ChipSelect;  /* 0..3 */
    ULONG Length;      /* TX/RX byte length, followed immediately by Length TX bytes */
} RP1_SPI_XFER_HDR, *PRP1_SPI_XFER_HDR;
#pragma pack(pop)

/* =========================================================================
 * 15. RP1 4-Channel PWM & Active Thermal Fan Controller (ACPI\RP1B0007 -> rp1pwm.sys)
 * ========================================================================= */

#define RP1_PWM_FAN_SYMLINK_KERNEL        L"\\DosDevices\\Rp1PwmFan"
#define RP1_PWM_FAN_SYMLINK_USER          L"\\\\.\\Rp1PwmFan"
#define FILE_DEVICE_RASPUTWIN_RP1PWM      0x0000827FUL

#define IOCTL_RP1_PWM_GET_THERMAL_DIAG \
    CTL_CODE(FILE_DEVICE_RASPUTWIN_RP1PWM, 0x800, METHOD_BUFFERED, FILE_READ_ACCESS)

#define RP1_PWM_THERMAL_DIAG_VERSION      1UL
#define RP1_PWM_SENSOR_AVS_MMIO           1UL

#pragma pack(push, 4)
typedef struct _RP1_PWM_THERMAL_DIAG {
    ULONG     Version;              /* RP1_PWM_THERMAL_DIAG_VERSION (1) */
    ULONG     SensorSource;         /* RP1_PWM_SENSOR_AVS_MMIO (1 = 0x107d542200) */
    ULONG     AvsRaw;               /* Live BCM2712_AVS_RO_TEMP_STATUS word */
    ULONG     LiveTempMilliC;       /* Instantaneous AVS die temperature (mC) */
    ULONG     LastTempMilliC;       /* Last 2s timer-sampled die temperature (mC) */
    ULONG     CurrentDutyPercent;   /* Active PWM1 Channel 3 duty cycle (0..100%) */
    ULONG     CurrentState;         /* Thermal hysteresis state (0..4) */
    ULONG     FanRange;             /* RP1 PWM1 Channel 3 range counter */
    ULONG     LastTachRaw;          /* Last 2s timer-sampled fan tach register */
    ULONG     MboxSubmitCalls;      /* Runtime bcm2712mbox SubmitProperty count (0) */
    ULONGLONG PollCount;            /* Completed closed-loop thermal poll count */
} RP1_PWM_THERMAL_DIAG, *PRP1_PWM_THERMAL_DIAG;
#pragma pack(pop)

/* =========================================================================
 * 16. VideoCore VII Dual-HDMI Audio Kernel Seam (vc7km.sys <-> vc7aud.sys)
 * ========================================================================= */

#define VC7_HDMI_AUDIO_CALLBACK_NAME      L"\\Callback\\RasPutWinVc7HdmiAudio"
#define VC7_HDMI_AUDIO_INTERFACE_MAGIC    0x41483756UL /* 'V7HA' */
#define VC7_HDMI_AUDIO_INTERFACE_VERSION  1UL
#define VC7_HDMI_MAX_PORTS                2UL
#define VC7_HDMI_MAX_SADS                 8UL
#define VC7_HDMI_MONITOR_NAME_CHARS       16UL

/* Sample rate support bitmask (matches CEA-861 LPCM capabilities) */
#define VC7_AUD_RATE_32000                (1UL << 0)
#define VC7_AUD_RATE_44100                (1UL << 1)
#define VC7_AUD_RATE_48000                (1UL << 2)
#define VC7_AUD_RATE_88200                (1UL << 3)
#define VC7_AUD_RATE_96000                (1UL << 4)
#define VC7_AUD_RATE_176400               (1UL << 5)
#define VC7_AUD_RATE_192000               (1UL << 6)

/* LPCM bit-depth support bitmask */
#define VC7_AUD_BITS_16                   (1UL << 0)
#define VC7_AUD_BITS_20                   (1UL << 1)
#define VC7_AUD_BITS_24                   (1UL << 2)

#pragma pack(push, 4)
typedef struct _VC7_HDMI_SAD {
    UCHAR FormatCode;     /* CEA-861 Audio Format Code (1 = LPCM) */
    UCHAR MaxChannels;    /* 1..8 */
    UCHAR RatesMask;      /* CEA-861 byte 1 bits [6:0] */
    UCHAR Byte3;          /* For LPCM: bit0=16b, bit1=20b, bit2=24b */
} VC7_HDMI_SAD;

typedef struct _VC7_HDMI_ELD_INFO {
    ULONG        PortId;              /* 0 = HDMI0, 1 = HDMI1 */
    BOOLEAN      Connected;           /* Physical/test HPD active & non-virtual */
    BOOLEAN      PoweredOn;           /* Active TMDS scanout (not DPMS D3) */
    BOOLEAN      IsHdmiSink;          /* HDMI VSDB present */
    BOOLEAN      HasAudio;            /* BasicAudio || LPCM SAD present */
    BOOLEAN      BasicAudio;          /* CEA-861 ext[3] bit 6 */
    UCHAR        SpeakerAllocMask;    /* CEA-861 tag 4 byte 1 (0x01 = FL/FR) */
    UCHAR        MaxLpcmChannels;     /* 2..8 when HasAudio == TRUE */
    UCHAR        SadCount;
    ULONG        SupportedRatesMask;  /* VC7_AUD_RATE_* */
    ULONG        SupportedBitsMask;   /* VC7_AUD_BITS_* */
    ULONG        PixelClockHz;        /* Current active TMDS character clock */
    ULONG        DmaDreq;             /* C1: 10/17; D0: 12/13 */
    ULONGLONG    MaiDataPhysAddr;     /* 0x107C72001C (port 0) / 0x107C72003C (port 1) */
    USHORT       ManufacturerId;      /* EDID bytes 0x08..0x09 */
    USHORT       ProductId;           /* EDID bytes 0x0A..0x0B */
    WCHAR        MonitorName[VC7_HDMI_MONITOR_NAME_CHARS]; /* Null-terminated UTF-16 */
    VC7_HDMI_SAD Sads[VC7_HDMI_MAX_SADS];
} VC7_HDMI_ELD_INFO, *PVC7_HDMI_ELD_INFO;

typedef struct _VC7_HDMI_AUDIO_STREAM_CFG {
    ULONG SampleRateHz;        /* 32000, 44100, 48000, 88200, 96000, 176400, 192000 */
    ULONG Channels;            /* 2..8 (even: 2, 4, 6, 8) */
    ULONG ValidBitsPerSample;  /* 16, 20, or 24 */
    UCHAR CeaChannelAlloc;     /* CEA-861 Table 20 CA byte: 0x00=2ch, 0x0B=5.1, 0x13=7.1 */
    UCHAR Reserved[3];
} VC7_HDMI_AUDIO_STREAM_CFG, *PVC7_HDMI_AUDIO_STREAM_CFG;
#pragma pack(pop)

typedef enum _VC7_HDMI_AUDIO_EVENT {
    Vc7AudioEventQueryProvider     = 1, /* Broadcast by vc7aud on startup: Arg2 = const VC7_HDMI_AUDIO_INTERFACE** out-slot */
    Vc7AudioEventProviderArrival   = 2, /* Broadcast by vc7km on StartDevice: Arg2 = const VC7_HDMI_AUDIO_INTERFACE* */
    Vc7AudioEventProviderDeparture = 3, /* Broadcast by vc7km at start of StopDevice: Arg2 = ProviderContext */
    Vc7AudioEventEldOrHpdChanged   = 4, /* Broadcast by vc7km on HPD/EDID change: Arg2 = (PVOID)(ULONG_PTR)PortId */
    Vc7AudioEventModeOrDpmsChanged = 5  /* Broadcast by vc7km on modeset/DPMS: Arg2 = (PVOID)(ULONG_PTR)PortId */
} VC7_HDMI_AUDIO_EVENT;

#ifdef _KERNEL_MODE
typedef BOOLEAN
(*PFN_VC7_AUDIO_ACQUIRE_RUNDOWN)(
    _In_ PVOID ProviderContext
);

typedef VOID
(*PFN_VC7_AUDIO_RELEASE_RUNDOWN)(
    _In_ PVOID ProviderContext
);

_IRQL_requires_max_(PASSIVE_LEVEL)
typedef NTSTATUS
(*PFN_VC7_AUDIO_QUERY_PORT_ELD)(
    _In_ PVOID ProviderContext,
    _In_ ULONG PortId,
    _Out_ PVC7_HDMI_ELD_INFO OutEld
);

_IRQL_requires_max_(PASSIVE_LEVEL)
typedef NTSTATUS
(*PFN_VC7_AUDIO_SETUP_STREAM)(
    _In_ PVOID ProviderContext,
    _In_ ULONG PortId,
    _In_ const VC7_HDMI_AUDIO_STREAM_CFG *Cfg
);

_IRQL_requires_max_(PASSIVE_LEVEL)
typedef NTSTATUS
(*PFN_VC7_AUDIO_CONTROL_STREAM)(
    _In_ PVOID ProviderContext,
    _In_ ULONG PortId,
    _In_ BOOLEAN Start,
    _In_ BOOLEAN ResetFifo
);

_IRQL_requires_max_(DISPATCH_LEVEL)
typedef ULONG
(*PFN_VC7_AUDIO_READ_MAI_STATUS)(
    _In_ PVOID ProviderContext,
    _In_ ULONG PortId
);

typedef struct _VC7_HDMI_AUDIO_INTERFACE {
    ULONG                         Magic;
    ULONG                         Version;
    ULONG                         Size;
    PVOID                         ProviderContext;
    PFN_VC7_AUDIO_ACQUIRE_RUNDOWN AcquireRundown;
    PFN_VC7_AUDIO_RELEASE_RUNDOWN ReleaseRundown;
    PFN_VC7_AUDIO_QUERY_PORT_ELD  QueryPortEld;
    PFN_VC7_AUDIO_SETUP_STREAM    SetupStream;
    PFN_VC7_AUDIO_CONTROL_STREAM  ControlStream;
    PFN_VC7_AUDIO_READ_MAI_STATUS ReadMaiStatus;
} VC7_HDMI_AUDIO_INTERFACE, *PVC7_HDMI_AUDIO_INTERFACE;
#endif /* _KERNEL_MODE */

#endif /* _RASPUTWIN_HW_H_ */
