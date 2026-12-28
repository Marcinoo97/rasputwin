/*
 * RasPutWin Config - Raspberry Pi 5 SPI Bootloader EEPROM Codec (Portable C++17)
 *
 * Parses the BCM2712 2 MB SPI EEPROM section table, decodes/encodes bootconf.txt
 * and BOOT_ORDER, and patches bootconf.txt inside a live 2 MB image while keeping
 * RasPutWin's UEFI NVRAM [0x1D0000..0x1EFFFF] and fTPM 2.0 [0x1F0000..0x1F9FFF]
 * sectors byte-for-byte intact.
 *
 * Copyright (c) 2026, RasPutWin Project.
 * SPDX-License-Identifier: BSD-2-Clause-Patent
 */

#ifndef RASPUTWIN_CFG_EEPROM_CODEC_H
#define RASPUTWIN_CFG_EEPROM_CODEC_H

#include <cstdint>
#include <string>
#include <vector>

namespace rpw {

static constexpr uint32_t kEepromImageSize      = 2u * 1024u * 1024u; // 2 MB (0x200000)
static constexpr uint32_t kEepromSectorSize     = 4096u;
static constexpr uint32_t kRasPutWinNvramStart  = 0x001D0000u;        // UEFI NVRAM + fTPM 2.0
static constexpr uint32_t kRasPutWinNvramEnd    = 0x001FA000u;        // Guard before AB journals

static constexpr uint32_t kEepromMagicBootCode  = 0x55AAF00Fu;
static constexpr uint32_t kEepromMagicFile      = 0x55AAF11Fu;
static constexpr uint32_t kEepromMagicFileComp  = 0x55AAF22Fu;
static constexpr uint32_t kEepromMagicBlob      = 0x55AAF44Fu;
static constexpr uint32_t kEepromMagicPad       = 0x55AAFEEFu;

// Pi 5 BOOT_ORDER nibble codes (evaluated right-to-left, least-significant nibble first)
enum class BootDeviceCode : uint8_t {
    Stop       = 0x0,
    SdCard     = 0x1,
    Network    = 0x2,
    RpiBoot    = 0x3,
    UsbMsd     = 0x4,
    BcmUsbMsd  = 0x5,
    Nvme       = 0x6,
    Http       = 0x7,
    Restart    = 0xF
};

struct EepromSectionInfo {
    uint32_t    offset  = 0;
    uint32_t    magic   = 0;
    uint32_t    length  = 0;   // Payload length after 8-byte header (includes 16-byte filename for file sections)
    std::string name;
};

struct BootConfSettings {
    std::string              rawText;
    uint32_t                 bootOrder       = 0xF461u;
    bool                     hasBootOrder    = false;
    int                      psuMaxCurrent   = 0;       // 0 = Auto/unset, 3000, 5000
    bool                     hasPsuMaxCurrent= false;
    int                      powerOffOnHalt  = 0;       // 0 or 1
    bool                     hasPowerOffOnHalt = false;
    int                      wakeOnGpio      = 1;       // 1 = default
    bool                     hasWakeOnGpio   = false;
    int                      bootUart        = 0;       // 0 or 1
    bool                     hasBootUart     = false;
    int                      enableSelfUpdate= 1;       // 1 = default on Pi 5
    bool                     hasSelfUpdate   = false;
};

struct EepromImageInfo {
    bool                           valid             = false;
    std::string                    error;
    std::string                    versionInfo;
    uint32_t                       updateTimestamp   = 0;
    bool                           signedBootLocked  = false;
    uint32_t                       bootConfOffset    = 0;
    uint32_t                       bootConfSlotEnd   = 0;
    BootConfSettings               bootConf;
    std::vector<EepromSectionInfo> sections;
};

// Parse a 2 MB Pi 5 SPI EEPROM image.
EepromImageInfo ParseEepromImage(const uint8_t* data, size_t size);

// Parse bootconf.txt key/value pairs (under [all] / top-level).
BootConfSettings ParseBootConfText(const std::string& text);

// Render updated bootconf.txt preserving existing unknown keys/comments.
std::string RenderBootConfText(const BootConfSettings& settings);

// Decode Pi 5 BOOT_ORDER (right-to-left nibbles) into ordered list of boot devices + loop flag.
void DecodeBootOrder(uint32_t bootOrder, std::vector<BootDeviceCode>& outSteps, bool& outLoop);

// Encode ordered boot device list + loop flag back into Pi 5 BOOT_ORDER hex value.
uint32_t EncodeBootOrder(const std::vector<BootDeviceCode>& steps, bool loop);

// Human-readable name for a BootDeviceCode.
const char* BootDeviceCodeName(BootDeviceCode code);

// Clean user-facing label without hardware nibble IDs.
const char* BootDeviceFriendlyName(BootDeviceCode code);

struct PiBoardInfo {
    std::string modelName;
    std::string shortModel;     // e.g. "Pi 5", "CM5", "Pi 500", "Pi 500+"
    std::string memoryText;     // e.g. "4 GB", "8 GB", "16 GB"
    uint32_t    memoryGb = 0;   // e.g. 2, 4, 8, 16
    std::string pcbRevision;    // e.g. "Rev 1.0", "Rev 1.1"
    std::string socStepping;    // e.g. "C1", "D0"
    std::string manufacturer;   // e.g. "Sony UK"
    std::string summary;        // e.g. "Raspberry Pi 5 Model B (8 GB, Rev 1.0, BCM2712 C1)"
};

struct SmbiosBoardIdentity {
    bool        found            = false;
    uint32_t    boardRevision    = 0;
    uint64_t    boardSerial      = 0;
    uint32_t    memoryMb         = 0;
    std::string productName;
    std::string manufacturer;
    std::string processorVersion;
    std::string socStepping;     // "C0", "C1", or "D0" if reported in Type 4
};

// Decode Raspberry Pi OTP board revision code (e.g. 0xD04170 -> Pi 5 Model B, 8 GB, Rev 1.0, C1).
PiBoardInfo DecodePiBoardRevision(uint32_t boardRev);

// Parse raw SMBIOS table bytes (after the 8-byte Win32 RawSMBIOSData header) emitted by PlatformSmbiosDxe.
SmbiosBoardIdentity ParseSmbiosTableData(const uint8_t* tableData, size_t tableLen);

// Parse complete Win32 GetSystemFirmwareTable('RSMB', 0, ...) buffer (8-byte header + table bytes).
SmbiosBoardIdentity ParseRawSmbiosBuffer(const uint8_t* rawRsmb, size_t rawLen);

// Normalize total physical memory in MB (from SMBIOS or OS) to a Raspberry Pi tier in GB (2, 4, 8, 16, ...).
uint32_t NormalizePiMemoryMbToGb(uint64_t totalMb);

// Patch bootconf.txt into a copy of a live 2 MB SPI EEPROM image.
// Preserves all other sections and byte-for-byte preserves [0x1D0000..0x1FFFFF].
// Returns true on success; on failure populates outError.
bool PatchEepromBootConf(
    const std::vector<uint8_t>& liveImage,
    const std::string& newBootConfText,
    std::vector<uint8_t>& outPatchedImage,
    std::string& outError);

// Build pieeprom.sig content given lowercase 64-char SHA-256 hex digest and UTC timestamp.
std::string FormatPieepromSig(const std::string& sha256HexLower, uint64_t unixTimestamp);

} // namespace rpw

#endif // RASPUTWIN_CFG_EEPROM_CODEC_H
