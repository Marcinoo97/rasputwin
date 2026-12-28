/*
 * RasPutWin Config - Shared Win32 Core Types, UEFI GUIDs & Interfaces
 *
 * Copyright (c) 2026, RasPutWin Project.
 * SPDX-License-Identifier: BSD-2-Clause-Patent
 */

#ifndef RASPUTWIN_CFG_COMMON_H
#define RASPUTWIN_CFG_COMMON_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <winioctl.h>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "../../../../drivers/include/rasputwin_hw.h"
#include "cfg_eeprom_codec.h"
#include "cfg_configtxt.h"

namespace rpw {

// UEFI Namespace GUID strings (for Get/SetFirmwareEnvironmentVariableExW)
static constexpr const wchar_t* kGuidEfiGlobal      = L"{8BE4DF61-93CA-11D2-AA0D-00E098032B8C}";
static constexpr const wchar_t* kGuidRpiPlatform    = L"{677A7AC5-7D92-4288-8BF0-97048102D11C}";
static constexpr const wchar_t* kGuidConfigDxe      = L"{CD7CC258-31DB-22E6-9F22-63B0B8EED6B5}";

static constexpr DWORD kEfiVarAttrNvBsRt = 0x00000007UL; // NON_VOLATILE | BOOTSERVICE_ACCESS | RUNTIME_ACCESS

// Exact binary layouts matching RPi5 UEFI HII varstores
#pragma pack(push, 1)
struct Pcie1SettingsVar {
    uint8_t  Enabled;         // BOOLEAN (0 or 1)
    uint8_t  MaxLinkSpeed;    // 1 = Gen 1, 2 = Gen 2, 3 = Gen 3
    uint8_t  AspmSupportL0s;
    uint8_t  AspmSupportL1;
    uint8_t  RcbMatchMps;
    uint32_t VdmToQosMap;
};
#pragma pack(pop)
static_assert(sizeof(Pcie1SettingsVar) == 9, "Pcie1SettingsVar must be 9 bytes");

#pragma pack(push, 4)
struct RasPutWinEepromInfoVar {
    uint32_t Magic;           // 0x45575052 ("RPWE")
    uint32_t Ready;           // 1 = SPI NVRAM healthy
    uint32_t EepromEpoch;     // Unix timestamp of running SPI EEPROM
    uint32_t SpiErr;          // 0 = none, 1 = old EEPROM, 2 = SPI GPIO, 3 = SPI I/O
};
#pragma pack(pop)
static_assert(sizeof(RasPutWinEepromInfoVar) == 16, "RasPutWinEepromInfoVar must be 16 bytes");

// SystemTableMode values (ConfigVars.h)
static constexpr uint32_t kSysTableModeAcpi = 0u;
static constexpr uint32_t kSysTableModeBoth = 1u;
static constexpr uint32_t kSysTableModeDt   = 2u;

// AcpiSdCompatMode values (RpiPlatformVarStoreData.h)
static constexpr uint8_t kAcpiSdCompatBrcmBaytrail = 0u;
static constexpr uint8_t kAcpiSdCompatFullBaytrail = 1u;

// AcpiPcieEcamCompatMode values (RpiPlatformVarStoreData.h)
static constexpr uint32_t kPcieEcamDen0115         = 0x00000001u;
static constexpr uint32_t kPcieEcamNxpmx6          = 0x00000002u;
static constexpr uint32_t kPcieEcamGraviton        = 0x00000004u;
static constexpr uint32_t kPcieEcamNxpmx6Den0115   = 0x00000003u;
static constexpr uint32_t kPcieEcamNxpmx6Graviton  = 0x00000006u;

// SpiNvramReset actions (RpiPlatformVarStoreData.h)
static constexpr uint8_t kSpiNvramResetNone     = 0u;
static constexpr uint8_t kSpiNvramResetUefiOnly = 1u;
static constexpr uint8_t kSpiNvramResetAllFtpm  = 2u;

// DisplayEnableScaledVModes bitmask (DisplayDxe.c)
static constexpr uint8_t kDispMode800x600  = 0x01u;
static constexpr uint8_t kDispMode640x480  = 0x02u;
static constexpr uint8_t kDispMode1024x768 = 0x04u;
static constexpr uint8_t kDispMode720p     = 0x08u;
static constexpr uint8_t kDispMode1080p    = 0x10u;
static constexpr uint8_t kDispModeNative   = 0x20u;

struct UefiBootEntry {
    uint16_t     id = 0;         // e.g. 0x0001 for Boot0001
    uint32_t     attributes = 0;
    std::wstring description;
};

struct UefiPlatformConfig {
    bool                   privilegeOk = false;
    bool                   hasEepromInfo = false;
    RasPutWinEepromInfoVar eepromInfo = {};
    bool                   secureBootEnabled = false;
    bool                   hasSecureBoot = false;

    bool                   hasPcie1 = false;
    Pcie1SettingsVar       pcie1 = { 1, 2, 0, 0, 0, 0 };

    bool                   hasSystemTableMode = false;
    uint32_t               systemTableMode = kSysTableModeAcpi;

    bool                   hasSdCompatMode = false;
    uint8_t                sdCompatMode = kAcpiSdCompatBrcmBaytrail;

    bool                   hasSdLimitUhs = false;
    uint8_t                sdLimitUhs = 1u;

    bool                   hasPcieEcamMode = false;
    uint32_t               pcieEcamMode = kPcieEcamNxpmx6Den0115;

    bool                   hasPcie32BitBarMb = false;
    uint32_t               pcie32BitBarMb = 0u;

    bool                   hasSpiNvramReset = false;
    uint8_t                spiNvramReset = kSpiNvramResetNone;

    bool                   hasScaledVModes = false;
    uint8_t                scaledVModes = kDispModeNative;

    bool                   hasDisplaySShot = false;
    uint32_t               displaySShot = 1u;

    bool                   hasBootTimeout = false;
    uint16_t               bootTimeout = 5u;

    std::vector<uint16_t>      bootOrder;
    std::vector<UefiBootEntry> bootEntries;
};

struct EspVolumeInfo {
    bool         found = false;
    std::wstring volumeRoot;       // e.g. L"\\\\?\\Volume{...}\\"
    DWORD        diskNumber = 0;
    DWORD        partitionNumber = 0;
    bool         hasRpiEfi = false;
    bool         hasConfigTxt = false;
    bool         hasStagedEeprom = false;
    std::wstring error;
};

struct HwDiagnosticsSnapshot {
    bool                 hasMbox = false;
    BCM2712_MBOX_SUMMARY mbox = {};

    bool                 hasRp1Core = false;
    RP1_CORE_INFO        rp1Core = {};

    bool                 hasRp1Clk = false;
    RP1_CLK_SUMMARY      rp1Clk = {};

    bool                 hasRp1Gpio = false;
    RP1_GPIO_SUMMARY     rp1Gpio = {};

    bool                 hasBcmGio0 = false;
    BCM2712_GPIO_SUMMARY bcmGio0 = {};

    bool                 hasBcmGioA = false;
    BCM2712_GPIO_SUMMARY bcmGioA = {};
    bool                 actLedOn = false; // GIOA Pin 9 is active-low (level 0 = ON)

    bool                 hasRp1Eth = false;
    RP1_ETH_DIAG         rp1Eth = {};

    bool                 hasBth = false;
    BCM2712_BTH_DIAG     bth = {};

    bool                 hasWifiSdio = false;
    BRCMFMAC_SDIO_DIAG   wifiSdio = {};

    bool                 hasWifi = false;
    BRCMFMAC_WIFI_DIAG   wifi = {};

    bool                 fixedDiskFilterInstalled = false;

    // Unified board identity resolved from Mailbox, UEFI SMBIOS ('RSMB'), OS RAM, and GPIO stepping
    SmbiosBoardIdentity  smbios = {};
    uint32_t             boardRevision = 0;
    uint64_t             boardSerial = 0;
    uint32_t             memoryGb = 0;
    std::wstring         modelDisplay = L"Raspberry Pi 5";
    std::wstring         shortModelDisplay = L"Pi 5";
    std::wstring         boardRevDisplay;
    std::wstring         socSteppingDisplay;
    std::wstring         memoryDisplay;
    std::wstring         sidebarSubtitle = L"Raspberry Pi 5";
};

// --- Helper conversions ---
std::wstring Utf8ToWide(const std::string& s);
std::string  WideToUtf8(const std::wstring& w);
std::wstring FormatWin32Error(DWORD err);
std::wstring FormatEpochUtc(uint32_t epoch);
std::wstring FormatEpochDate(uint32_t epoch);

// --- cfg_mbox.cpp (Mailbox telemetry + Read-only SPI EEPROM + SHA-256 + staging) ---
bool QueryMboxSummary(BCM2712_MBOX_SUMMARY& outSummary, std::wstring& outErr);
bool ReadLiveSpiEeprom(
    std::vector<uint8_t>& outImage2MB,
    std::function<void(uint32_t bytesRead, uint32_t totalBytes)> progressCb,
    std::wstring& outErr);
bool ComputeSha256Hex(const uint8_t* data, size_t size, std::string& outHexLower, std::wstring& outErr);
bool StageEepromUpdateOnEsp(
    const EspVolumeInfo& esp,
    const std::vector<uint8_t>& liveImage2MB,
    const std::vector<uint8_t>& patchedImage2MB,
    std::wstring& outErr);

// --- cfg_uefi.cpp (UEFI Runtime Variables) ---
bool EnableSystemEnvironmentPrivilege(std::wstring& outErr);
bool LoadUefiPlatformConfig(UefiPlatformConfig& outCfg, std::wstring& outErr);
bool SaveUefiPcie1Settings(const Pcie1SettingsVar& val, std::wstring& outErr);
bool SaveUefiSystemTableMode(uint32_t mode, std::wstring& outErr);
bool SaveUefiSdCompatMode(uint8_t mode, std::wstring& outErr);
bool SaveUefiSdLimitUhs(uint8_t limitUhs, std::wstring& outErr);
bool SaveUefiPcieEcamMode(uint32_t mode, std::wstring& outErr);
bool SaveUefiPcie32BitBarMb(uint32_t sizeMb, std::wstring& outErr);
bool SaveUefiSpiNvramReset(uint8_t action, std::wstring& outErr);
bool SaveUefiDisplayScaledVModes(uint8_t mask, std::wstring& outErr);
bool SaveUefiDisplaySShot(uint32_t enable, std::wstring& outErr);
bool SaveUefiBootOrder(const std::vector<uint16_t>& order, std::wstring& outErr);
bool SaveUefiBootTimeout(uint16_t timeoutSec, std::wstring& outErr);

// --- cfg_esp.cpp (ESP Volume & config.txt) ---
EspVolumeInfo FindActiveEspVolume();
bool LoadEspConfigTxt(const EspVolumeInfo& esp, EspConfigTxtSettings& outCfg, std::wstring& outErr);
bool SaveEspConfigTxt(const EspVolumeInfo& esp, const EspConfigTxtSettings& cfg, std::wstring& outErr);

// --- cfg_hw.cpp (Hardware Drivers, SMBIOS Identity, 40-Pin GPIO, Activity LED, Device Manager Deep-Link) ---
void ResolveBoardIdentity(HwDiagnosticsSnapshot& snap, uint64_t fallbackOsMemoryMb = 0ULL);
void QueryAllHwDiagnostics(HwDiagnosticsSnapshot& outSnap);
bool ReadRp1GpioPin(uint32_t pin, RP1_GPIO_PIN_STATE& outState, std::wstring& outErr);
bool WriteRp1HeaderGpioPin(const RP1_GPIO_PIN_CONFIG& cfg, std::wstring& outErr); // Strictly guards pins 0..27!
bool SetActivityLed(bool on, std::wstring& outErr);                                // GIOA Pin 9 active-low
bool FindDeviceInstanceId(const wchar_t* hardwareIdSubstring, std::wstring& outInstanceId);
bool OpenDeviceManagerProperties(HWND parentHwnd, const wchar_t* hardwareIdSubstring, std::wstring& outErr);

// --- CLI diagnostic mode ---
int RunCliDumpMode();

} // namespace rpw

#endif // RASPUTWIN_CFG_COMMON_H
