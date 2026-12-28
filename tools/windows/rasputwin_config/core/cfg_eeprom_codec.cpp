/*
 * RasPutWin Config - Raspberry Pi 5 SPI Bootloader EEPROM Codec (Portable C++17)
 *
 * Copyright (c) 2026, RasPutWin Project.
 * SPDX-License-Identifier: BSD-2-Clause-Patent
 */

#include "cfg_eeprom_codec.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>

namespace rpw {

namespace {

uint16_t ReadLE16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) |
           (static_cast<uint16_t>(p[1]) << 8);
}

uint32_t ReadLE32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

uint64_t ReadBE64(const uint8_t* p) {
    return (static_cast<uint64_t>(p[0]) << 56) |
           (static_cast<uint64_t>(p[1]) << 48) |
           (static_cast<uint64_t>(p[2]) << 40) |
           (static_cast<uint64_t>(p[3]) << 32) |
           (static_cast<uint64_t>(p[4]) << 24) |
           (static_cast<uint64_t>(p[5]) << 16) |
           (static_cast<uint64_t>(p[6]) << 8)  |
           static_cast<uint64_t>(p[7]);
}

uint32_t ReadBE32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8)  |
           static_cast<uint32_t>(p[3]);
}

void WriteBE32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>((v >> 24) & 0xFFu);
    p[1] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    p[2] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    p[3] = static_cast<uint8_t>(v & 0xFFu);
}

uint32_t AlignUp8(uint32_t n) {
    return (n + 7u) & ~7u;
}

bool IsFileSectionMagic(uint32_t magic) {
    return magic == kEepromMagicFile ||
           magic == kEepromMagicFileComp ||
           magic == kEepromMagicBlob;
}

std::string Trim(const std::string& s) {
    size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) {
        ++start;
    }
    size_t end = s.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) {
        --end;
    }
    return s.substr(start, end - start);
}

bool ParseIntAutoBase(const std::string& val, uint32_t& out) {
    std::string t = Trim(val);
    if (t.empty()) {
        return false;
    }
    char* endPtr = nullptr;
    unsigned long parsed = std::strtoul(t.c_str(), &endPtr, 0);
    if (endPtr == t.c_str() || *endPtr != '\0') {
        return false;
    }
    out = static_cast<uint32_t>(parsed);
    return true;
}

bool ParseHexU32(const std::string& val, uint32_t& out) {
    std::string t = Trim(val);
    if (t.size() >= 2 && t[0] == '0' && (t[1] == 'x' || t[1] == 'X')) {
        t.erase(0, 2);
    }
    if (t.empty() || t.size() > 16) {
        return false;
    }
    for (char c : t) {
        if (!std::isxdigit(static_cast<unsigned char>(c))) {
            return false;
        }
    }
    char* endPtr = nullptr;
    unsigned long long parsed = std::strtoull(t.c_str(), &endPtr, 16);
    if (endPtr == t.c_str() || *endPtr != '\0' || parsed > 0xFFFFFFFFULL) {
        return false;
    }
    out = static_cast<uint32_t>(parsed);
    return true;
}

bool ParseHexU64(const std::string& val, uint64_t& out) {
    std::string t = Trim(val);
    if (t.size() >= 2 && t[0] == '0' && (t[1] == 'x' || t[1] == 'X')) {
        t.erase(0, 2);
    }
    if (t.empty() || t.size() > 16) {
        return false;
    }
    for (char c : t) {
        if (!std::isxdigit(static_cast<unsigned char>(c))) {
            return false;
        }
    }
    char* endPtr = nullptr;
    unsigned long long parsed = std::strtoull(t.c_str(), &endPtr, 16);
    if (endPtr == t.c_str() || *endPtr != '\0') {
        return false;
    }
    out = static_cast<uint64_t>(parsed);
    return true;
}

} // namespace

EepromImageInfo ParseEepromImage(const uint8_t* data, size_t size) {
    EepromImageInfo info;
    if (data == nullptr || size != kEepromImageSize) {
        info.error = "Invalid EEPROM image size (expected 2 MB / 2,097,152 bytes).";
        return info;
    }

    // Pi 5 bootloader sections live strictly below 0x1FE000; [0x1FE000..0x1FFFFF]
    // is the 8 KB A/B boot journal tail and may contain non-section state bytes.
    static constexpr uint32_t kSectionRegionEnd = 0x001FE000u;

    uint32_t off = 0;
    bool foundBootCode = false;
    bool foundBootConf = false;

    while (off + 8u <= kSectionRegionEnd && off + 8u <= size) {
        const uint32_t magic  = ReadBE32(data + off);
        const uint32_t length = ReadBE32(data + off + 4u);

        if (magic == 0xFFFFFFFFu || magic == 0x00000000u) {
            break;
        }
        if ((magic & 0xFFFFF000u) != 0x55AAF000u) {
            info.error = "Corrupt or unrecognized SPI EEPROM section header.";
            return info;
        }

        const uint32_t alignedLen = AlignUp8(length);
        if (length > size || off + 8u + alignedLen > size) {
            info.error = "SPI EEPROM section length exceeds 2 MB boundary.";
            return info;
        }

        EepromSectionInfo sec;
        sec.offset = off;
        sec.magic  = magic;
        sec.length = length;

        if (magic == kEepromMagicBootCode) {
            foundBootCode = true;
        } else if (IsFileSectionMagic(magic) && length >= 16u) {
            char nameBuf[17] = {};
            std::memcpy(nameBuf, data + off + 8u, 16u);
            nameBuf[16] = '\0';
            sec.name = nameBuf;

            const uint8_t* payload = data + off + 24u;
            const uint32_t payloadLen = length - 16u;

            if (sec.name == "bootconf.txt") {
                foundBootConf = true;
                info.bootConfOffset = off;
                std::string raw(reinterpret_cast<const char*>(payload), payloadLen);
                while (!raw.empty() && (raw.back() == '\0' || static_cast<unsigned char>(raw.back()) == 0xFFu)) {
                    raw.pop_back();
                }
                info.bootConf = ParseBootConfText(raw);
            } else if (sec.name == "versioninfo") {
                std::string ver(reinterpret_cast<const char*>(payload), payloadLen);
                while (!ver.empty() && (ver.back() == '\0' || ver.back() == '\n' || ver.back() == '\r')) {
                    ver.pop_back();
                }
                info.versionInfo = ver;
            } else if (sec.name == "updatetime" && payloadLen >= 4u) {
                // Big-endian or little-endian Unix timestamp? Check both heuristically (Pi 5 uses BE uint32)
                uint32_t beTs = ReadBE32(payload);
                uint32_t leTs = static_cast<uint32_t>(payload[0]) |
                                (static_cast<uint32_t>(payload[1]) << 8) |
                                (static_cast<uint32_t>(payload[2]) << 16) |
                                (static_cast<uint32_t>(payload[3]) << 24);
                if (beTs >= 1577836800u && beTs <= 2208988800u) {
                    info.updateTimestamp = beTs;
                } else if (leTs >= 1577836800u && leTs <= 2208988800u) {
                    info.updateTimestamp = leTs;
                }
            } else if (sec.name == "bootconf.sig") {
                // Empty/unsigned bootconf.sig is all 0x00 or all 0xFF or whitespace.
                // Non-empty ASCII hex/RSA signature indicates signed-boot is active.
                bool hasSigData = false;
                for (uint32_t i = 0; i < payloadLen; ++i) {
                    if (payload[i] != 0x00u && payload[i] != 0xFFu && !std::isspace(payload[i])) {
                        hasSigData = true;
                        break;
                    }
                }
                // Check for RSA signature marker ("rsa2048:") vs plain sha256
                std::string sigStr(reinterpret_cast<const char*>(payload), payloadLen);
                if (hasSigData && sigStr.find("rsa2048:") != std::string::npos) {
                    info.signedBootLocked = true;
                }
            }
        }

        info.sections.push_back(sec);
        const uint32_t nextOff = off + 8u + alignedLen;
        if (nextOff <= off) {
            break;
        }
        off = nextOff;
    }

    if (!foundBootCode || !foundBootConf) {
        info.error = "SPI EEPROM image missing bootcode or bootconf.txt section.";
        return info;
    }

    // Determine the exact available slot for bootconf.txt:
    // bootconf.txt plus any immediately following padding section (0x55AAFEEF).
    for (size_t i = 0; i < info.sections.size(); ++i) {
        if (info.sections[i].offset == info.bootConfOffset) {
            uint32_t endOff = info.sections[i].offset + 8u + AlignUp8(info.sections[i].length);
            if (i + 1 < info.sections.size() && info.sections[i + 1].magic == kEepromMagicPad) {
                endOff = info.sections[i + 1].offset + 8u + AlignUp8(info.sections[i + 1].length);
            }
            // Keep original pad end so section table stays intact; PatchEepromBootConf
            // strictly limits any 0xFF clearing to < kRasPutWinNvramStart.
            info.bootConfSlotEnd = endOff;
            break;
        }
    }

    info.valid = true;
    return info;
}

BootConfSettings ParseBootConfText(const std::string& text) {
    BootConfSettings s;
    s.rawText = text;

    std::istringstream iss(text);
    std::string line;
    while (std::getline(iss, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        std::string trimmed = Trim(line);
        if (trimmed.empty() || trimmed[0] == '#' || trimmed[0] == '[') {
            continue;
        }
        size_t eq = trimmed.find('=');
        if (eq == std::string::npos) {
            continue;
        }
        std::string key = Trim(trimmed.substr(0, eq));
        std::string val = Trim(trimmed.substr(eq + 1));

        uint32_t num = 0;
        if (key == "BOOT_ORDER" && ParseIntAutoBase(val, num)) {
            s.bootOrder = num;
            s.hasBootOrder = true;
        } else if (key == "PSU_MAX_CURRENT" && ParseIntAutoBase(val, num)) {
            s.psuMaxCurrent = static_cast<int>(num);
            s.hasPsuMaxCurrent = true;
        } else if (key == "POWER_OFF_ON_HALT" && ParseIntAutoBase(val, num)) {
            s.powerOffOnHalt = (num != 0u) ? 1 : 0;
            s.hasPowerOffOnHalt = true;
        } else if (key == "WAKE_ON_GPIO" && ParseIntAutoBase(val, num)) {
            s.wakeOnGpio = (num != 0u) ? 1 : 0;
            s.hasWakeOnGpio = true;
        } else if (key == "BOOT_UART" && ParseIntAutoBase(val, num)) {
            s.bootUart = (num != 0u) ? 1 : 0;
            s.hasBootUart = true;
        } else if (key == "ENABLE_SELF_UPDATE" && ParseIntAutoBase(val, num)) {
            s.enableSelfUpdate = (num != 0u) ? 1 : 0;
            s.hasSelfUpdate = true;
        }
    }
    return s;
}

std::string RenderBootConfText(const BootConfSettings& settings) {
    auto formatBootOrder = [](uint32_t val) -> std::string {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "0x%x", val);
        return std::string(buf);
    };

    bool wroteBootOrder    = false;
    bool wrotePsuCurrent   = false;
    bool wrotePowerOffHalt = false;
    bool wroteWakeOnGpio   = false;
    bool wroteBootUart     = false;

    std::vector<std::string> outLines;
    std::istringstream iss(settings.rawText);
    std::string line;
    bool hasAllHeader = false;

    while (std::getline(iss, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        std::string trimmed = Trim(line);
        if (trimmed == "[all]") {
            hasAllHeader = true;
            outLines.push_back(line);
            continue;
        }
        if (trimmed.empty() || trimmed[0] == '#' || trimmed[0] == '[') {
            outLines.push_back(line);
            continue;
        }
        size_t eq = trimmed.find('=');
        if (eq == std::string::npos) {
            outLines.push_back(line);
            continue;
        }
        std::string key = Trim(trimmed.substr(0, eq));
        if (key == "BOOT_ORDER") {
            if (!wroteBootOrder) {
                outLines.push_back("BOOT_ORDER=" + formatBootOrder(settings.bootOrder));
                wroteBootOrder = true;
            }
        } else if (key == "PSU_MAX_CURRENT") {
            if (!wrotePsuCurrent) {
                if (settings.psuMaxCurrent > 0) {
                    outLines.push_back("PSU_MAX_CURRENT=" + std::to_string(settings.psuMaxCurrent));
                }
                wrotePsuCurrent = true;
            }
        } else if (key == "POWER_OFF_ON_HALT") {
            if (!wrotePowerOffHalt) {
                outLines.push_back("POWER_OFF_ON_HALT=" + std::to_string(settings.powerOffOnHalt ? 1 : 0));
                wrotePowerOffHalt = true;
            }
        } else if (key == "WAKE_ON_GPIO") {
            if (!wroteWakeOnGpio) {
                outLines.push_back("WAKE_ON_GPIO=" + std::to_string(settings.wakeOnGpio ? 1 : 0));
                wroteWakeOnGpio = true;
            }
        } else if (key == "BOOT_UART") {
            if (!wroteBootUart) {
                outLines.push_back("BOOT_UART=" + std::to_string(settings.bootUart ? 1 : 0));
                wroteBootUart = true;
            }
        } else {
            outLines.push_back(line);
        }
    }

    if (!hasAllHeader && outLines.empty()) {
        outLines.push_back("[all]");
    }
    if (!wroteBootOrder) {
        outLines.push_back("BOOT_ORDER=" + formatBootOrder(settings.bootOrder));
    }
    if (!wrotePsuCurrent && settings.psuMaxCurrent > 0) {
        outLines.push_back("PSU_MAX_CURRENT=" + std::to_string(settings.psuMaxCurrent));
    }
    if (!wrotePowerOffHalt) {
        outLines.push_back("POWER_OFF_ON_HALT=" + std::to_string(settings.powerOffOnHalt ? 1 : 0));
    }
    if (!wroteWakeOnGpio && (settings.hasWakeOnGpio || settings.wakeOnGpio == 0)) {
        outLines.push_back("WAKE_ON_GPIO=" + std::to_string(settings.wakeOnGpio ? 1 : 0));
    }
    if (!wroteBootUart) {
        outLines.push_back("BOOT_UART=" + std::to_string(settings.bootUart ? 1 : 0));
    }

    std::string result;
    for (const auto& l : outLines) {
        result += l;
        result += '\n';
    }
    return result;
}

void DecodeBootOrder(uint32_t bootOrder, std::vector<BootDeviceCode>& outSteps, bool& outLoop) {
    outSteps.clear();
    outLoop = false;

    // Pi 5 BOOT_ORDER is evaluated right-to-left (least-significant nibble first).
    uint32_t v = bootOrder;
    for (int i = 0; i < 8 && v != 0u; ++i) {
        const uint8_t nib = static_cast<uint8_t>(v & 0xFu);
        v >>= 4u;
        if (nib == 0xFu) {
            outLoop = true;
            break;
        }
        if (nib == 0x0u) {
            outLoop = false;
            break;
        }
        outSteps.push_back(static_cast<BootDeviceCode>(nib));
    }
}

uint32_t EncodeBootOrder(const std::vector<BootDeviceCode>& steps, bool loop) {
    uint32_t result = 0u;
    size_t count = std::min<size_t>(steps.size(), loop ? 7u : 8u);
    for (size_t i = 0; i < count; ++i) {
        result |= (static_cast<uint32_t>(static_cast<uint8_t>(steps[i]) & 0xFu) << (i * 4u));
    }
    if (loop) {
        result |= (0xFu << (count * 4u));
    }
    return result;
}

const char* BootDeviceCodeName(BootDeviceCode code) {
    switch (code) {
        case BootDeviceCode::Stop:      return "Stop (0)";
        case BootDeviceCode::SdCard:    return "microSD Card (1)";
        case BootDeviceCode::Network:   return "Network PXE Boot (2)";
        case BootDeviceCode::RpiBoot:   return "RPIBOOT USB Device (3)";
        case BootDeviceCode::UsbMsd:    return "USB Mass Storage (4)";
        case BootDeviceCode::BcmUsbMsd: return "USB-C / BCM-USB MSD (5)";
        case BootDeviceCode::Nvme:      return "NVMe PCIe SSD (6)";
        case BootDeviceCode::Http:      return "HTTP Network Boot (7)";
        case BootDeviceCode::Restart:   return "Loop / Restart (F)";
        default:                        return "Unknown Boot Mode";
    }
}

const char* BootDeviceFriendlyName(BootDeviceCode code) {
    switch (code) {
        case BootDeviceCode::Stop:      return "Stop";
        case BootDeviceCode::SdCard:    return "SD Card";
        case BootDeviceCode::Network:   return "Network (PXE)";
        case BootDeviceCode::RpiBoot:   return "USB Boot";
        case BootDeviceCode::UsbMsd:    return "USB Drive";
        case BootDeviceCode::BcmUsbMsd: return "USB-C Drive";
        case BootDeviceCode::Nvme:      return "NVMe SSD";
        case BootDeviceCode::Http:      return "Network (HTTP)";
        case BootDeviceCode::Restart:   return "Retry";
        default:                        return "Other Drive";
    }
}

PiBoardInfo DecodePiBoardRevision(uint32_t boardRev) {
    PiBoardInfo info;
    if ((boardRev & (1u << 23)) == 0u) {
        info.modelName  = "Raspberry Pi 5";
        info.shortModel = "Pi 5";
        info.summary    = "Raspberry Pi 5";
        return info;
    }

    const uint32_t ramCode = (boardRev >> 20) & 0x7u;
    const uint32_t mfgCode = (boardRev >> 16) & 0xFu;
    const uint32_t proc    = (boardRev >> 12) & 0xFu;
    const uint32_t type    = (boardRev >> 4) & 0xFFu;
    const uint32_t pcb     = boardRev & 0xFu;

    switch (type) {
        case 0x17u:
            info.modelName  = "Raspberry Pi 5 Model B";
            info.shortModel = "Pi 5";
            break;
        case 0x18u:
            info.modelName  = "Raspberry Pi Compute Module 5";
            info.shortModel = "CM5";
            break;
        case 0x19u:
            if (ramCode >= 6u) {
                info.modelName  = "Raspberry Pi 500+";
                info.shortModel = "Pi 500+";
            } else {
                info.modelName  = "Raspberry Pi 500";
                info.shortModel = "Pi 500";
            }
            break;
        case 0x1Au:
            info.modelName  = "Raspberry Pi Compute Module 5 Lite";
            info.shortModel = "CM5 Lite";
            break;
        default:
            info.modelName  = "Raspberry Pi 5";
            info.shortModel = "Pi 5";
            break;
    }

    switch (ramCode) {
        case 0u: info.memoryText = "256 MB"; info.memoryGb = 0u; break;
        case 1u: info.memoryText = "512 MB"; info.memoryGb = 0u; break;
        case 2u: info.memoryText = "1 GB";   info.memoryGb = 1u; break;
        case 3u: info.memoryText = "2 GB";   info.memoryGb = 2u; break;
        case 4u: info.memoryText = "4 GB";   info.memoryGb = 4u; break;
        case 5u: info.memoryText = "8 GB";   info.memoryGb = 8u; break;
        case 6u: info.memoryText = "16 GB";  info.memoryGb = 16u; break;
        case 7u: info.memoryText = "32 GB";  info.memoryGb = 32u; break;
        default: info.memoryText.clear();    info.memoryGb = 0u; break;
    }

    switch (mfgCode) {
        case 0u: info.manufacturer = "Sony UK"; break;
        case 1u: info.manufacturer = "Egoman"; break;
        case 2u:
        case 4u: info.manufacturer = "Embest"; break;
        case 3u: info.manufacturer = "Sony Japan"; break;
        case 5u: info.manufacturer = "Stadium"; break;
        default: info.manufacturer.clear(); break;
    }

    info.pcbRevision = "Rev 1." + std::to_string(pcb);

    if (proc == 4u) {
        // BCM2712 stepping: Pi 5 Model B Rev 1.0 (pcb == 0) is C1; Rev 1.1+ and CM5 / Pi 500 / 500+ are D0.
        if (type == 0x17u && pcb == 0u) {
            info.socStepping = "C1";
        } else {
            info.socStepping = "D0";
        }
    }

    info.summary = info.modelName + " (";
    bool needSep = false;
    if (!info.memoryText.empty()) {
        info.summary += info.memoryText;
        needSep = true;
    }
    if (!info.pcbRevision.empty()) {
        if (needSep) info.summary += ", ";
        info.summary += info.pcbRevision;
        needSep = true;
    }
    if (!info.socStepping.empty()) {
        if (needSep) info.summary += ", ";
        info.summary += "BCM2712 " + info.socStepping;
    }
    info.summary += ")";
    return info;
}

uint32_t NormalizePiMemoryMbToGb(uint64_t totalMb) {
    if (totalMb == 0ULL) {
        return 0u;
    }
    if (totalMb >= 24576ULL) {
        return 32u;
    }
    if (totalMb >= 12288ULL && totalMb <= 17408ULL) {
        return 16u;
    }
    if (totalMb >= 6144ULL && totalMb <= 9216ULL) {
        return 8u;
    }
    if (totalMb >= 3000ULL && totalMb <= 4608ULL) {
        return 4u;
    }
    if (totalMb >= 1536ULL && totalMb <= 2560ULL) {
        return 2u;
    }
    if (totalMb >= 768ULL && totalMb < 1536ULL) {
        return 1u;
    }
    return static_cast<uint32_t>((totalMb + 512ULL) / 1024ULL);
}

SmbiosBoardIdentity ParseSmbiosTableData(const uint8_t* tableData, size_t tableLen) {
    SmbiosBoardIdentity id;
    if (tableData == nullptr || tableLen < 4u) {
        return id;
    }

    uint32_t type17TotalMb = 0u;
    uint32_t type16MaxMb   = 0u;

    size_t offset = 0u;
    while (offset + 4u <= tableLen) {
        const uint8_t type   = tableData[offset];
        const uint8_t hdrLen = tableData[offset + 1u];
        if (hdrLen < 4u || offset + hdrLen > tableLen) {
            break;
        }

        // Collect 1-indexed unformatted strings following the formatted section.
        std::vector<std::string> strings;
        size_t strPos  = offset + hdrLen;
        size_t nextOff = tableLen;
        bool foundTerminator = false;

        if (strPos + 1u < tableLen && tableData[strPos] == 0u && tableData[strPos + 1u] == 0u) {
            nextOff = strPos + 2u;
            foundTerminator = true;
        } else {
            size_t curStart = strPos;
            for (size_t i = strPos; i < tableLen; ++i) {
                if (tableData[i] == 0u) {
                    strings.emplace_back(
                        reinterpret_cast<const char*>(tableData + curStart),
                        i - curStart);
                    if (i + 1u < tableLen && tableData[i + 1u] == 0u) {
                        nextOff = i + 2u;
                        foundTerminator = true;
                        break;
                    }
                    curStart = i + 1u;
                }
            }
        }

        if (!foundTerminator) {
            break;
        }

        auto getStr = [&strings](uint8_t idx) -> std::string {
            if (idx == 0u || idx > strings.size()) {
                return std::string();
            }
            return Trim(strings[idx - 1u]);
        };

        if (type == 1u) {
            // SMBIOS Type 1: System Information (PlatformSmbiosDxe SysInfoUpdateSmbiosType1)
            id.found = true;
            if (hdrLen > 0x05u) {
                std::string prod = getStr(tableData[offset + 0x05u]);
                if (!prod.empty() && prod.find("Unknown") == std::string::npos) {
                    id.productName = prod;
                }
            }
            if (hdrLen > 0x06u) {
                uint32_t rev = 0u;
                if (ParseHexU32(getStr(tableData[offset + 0x06u]), rev) && (rev & (1u << 23)) != 0u) {
                    id.boardRevision = rev;
                }
            }
            if (id.boardRevision == 0u && hdrLen > 0x19u) {
                uint32_t skuRev = 0u;
                if (ParseHexU32(getStr(tableData[offset + 0x19u]), skuRev) && (skuRev & (1u << 23)) != 0u) {
                    id.boardRevision = skuRev;
                }
            }
            if (hdrLen > 0x07u) {
                uint64_t ser = 0ULL;
                if (ParseHexU64(getStr(tableData[offset + 0x07u]), ser) && ser != 0ULL) {
                    id.boardSerial = ser;
                }
            }
            // PlatformSmbiosDxe also encodes BoardRevision in Uuid.Data1 and BoardSerial (BE) in Uuid.Data4
            if (hdrLen >= 0x18u) {
                const uint16_t d2 = ReadLE16(tableData + offset + 0x0Cu);
                const uint16_t d3 = ReadLE16(tableData + offset + 0x0Eu);
                if (d2 == 0u && d3 == 0u) {
                    const uint32_t uuidRev = ReadLE32(tableData + offset + 0x08u);
                    if (id.boardRevision == 0u && (uuidRev & (1u << 23)) != 0u) {
                        id.boardRevision = uuidRev;
                    }
                    const uint64_t uuidSer = ReadBE64(tableData + offset + 0x10u);
                    if (id.boardSerial == 0ULL && uuidSer != 0ULL) {
                        id.boardSerial = uuidSer;
                    }
                }
            }
        } else if (type == 2u) {
            // SMBIOS Type 2: Baseboard Information
            id.found = true;
            if (hdrLen > 0x04u) {
                std::string mfg = getStr(tableData[offset + 0x04u]);
                if (!mfg.empty() && mfg.find("Unknown") == std::string::npos) {
                    id.manufacturer = mfg;
                }
            }
            if (id.productName.empty() && hdrLen > 0x05u) {
                std::string prod = getStr(tableData[offset + 0x05u]);
                if (!prod.empty() && prod.find("Unknown") == std::string::npos) {
                    id.productName = prod;
                }
            }
            if (id.boardRevision == 0u && hdrLen > 0x06u) {
                uint32_t rev = 0u;
                if (ParseHexU32(getStr(tableData[offset + 0x06u]), rev) && (rev & (1u << 23)) != 0u) {
                    id.boardRevision = rev;
                }
            }
            if (id.boardSerial == 0ULL && hdrLen > 0x07u) {
                uint64_t ser = 0ULL;
                if (ParseHexU64(getStr(tableData[offset + 0x07u]), ser) && ser != 0ULL) {
                    id.boardSerial = ser;
                }
            }
        } else if (type == 4u) {
            // SMBIOS Type 4: Processor Information ("BCM2712C1 (Arm Cortex-A76)" / "BCM2712D0 (Arm Cortex-A76)")
            if (hdrLen > 0x10u) {
                std::string pv = getStr(tableData[offset + 0x10u]);
                if (!pv.empty()) {
                    id.processorVersion = pv;
                    if (pv.find("BCM2712D0") != std::string::npos) {
                        id.socStepping = "D0";
                    } else if (pv.find("BCM2712C1") != std::string::npos) {
                        id.socStepping = "C1";
                    } else if (pv.find("BCM2712C0") != std::string::npos) {
                        id.socStepping = "C0";
                    }
                }
            }
        } else if (type == 16u) {
            // SMBIOS Type 16: Physical Memory Array (MaximumCapacity in KB at 0x07)
            if (hdrLen >= 0x0Bu) {
                const uint32_t maxCapKb = ReadLE32(tableData + offset + 0x07u);
                if (maxCapKb != 0u && maxCapKb != 0x80000000u) {
                    type16MaxMb = maxCapKb / 1024u;
                }
            }
        } else if (type == 17u) {
            // SMBIOS Type 17: Memory Device (Size at 0x0C, ExtendedSize at 0x1C)
            if (hdrLen >= 0x10u) {
                const uint16_t rawSize = ReadLE16(tableData + offset + 0x0Cu);
                if (rawSize != 0u && rawSize != 0xFFFFu) {
                    if (rawSize == 0x7FFFu && hdrLen >= 0x20u) {
                        type17TotalMb += (ReadLE32(tableData + offset + 0x1Cu) & 0x7FFFFFFFu);
                    } else if ((rawSize & 0x8000u) != 0u) {
                        type17TotalMb += static_cast<uint32_t>(rawSize & 0x7FFFu) / 1024u;
                    } else {
                        type17TotalMb += static_cast<uint32_t>(rawSize);
                    }
                }
            }
        } else if (type == 127u) {
            break;
        }

        offset = nextOff;
    }

    id.memoryMb = (type17TotalMb != 0u) ? type17TotalMb : type16MaxMb;
    return id;
}

SmbiosBoardIdentity ParseRawSmbiosBuffer(const uint8_t* rawRsmb, size_t rawLen) {
    if (rawRsmb == nullptr || rawLen <= 8u) {
        return SmbiosBoardIdentity{};
    }
    const uint32_t declaredLen = ReadLE32(rawRsmb + 4u);
    const size_t availLen = rawLen - 8u;
    const size_t tableLen = (declaredLen > 0u && declaredLen <= availLen)
                            ? static_cast<size_t>(declaredLen)
                            : availLen;
    return ParseSmbiosTableData(rawRsmb + 8u, tableLen);
}

bool PatchEepromBootConf(
    const std::vector<uint8_t>& liveImage,
    const std::string& newBootConfText,
    std::vector<uint8_t>& outPatchedImage,
    std::string& outError)
{
    if (liveImage.size() != kEepromImageSize) {
        outError = "Live EEPROM image must be exactly 2 MB.";
        return false;
    }

    EepromImageInfo info = ParseEepromImage(liveImage.data(), liveImage.size());
    if (!info.valid) {
        outError = "Failed to parse live EEPROM image: " + info.error;
        return false;
    }
    if (info.signedBootLocked) {
        outError = "Signed-boot RSA signature detected in bootconf.sig. Refusing to modify locked EEPROM.";
        return false;
    }

    // Normalize line endings to Unix LF (required by Pi 5 bootloader parser).
    std::string normalized;
    normalized.reserve(newBootConfText.size() + 1);
    for (char c : newBootConfText) {
        if (c != '\r') {
            normalized.push_back(c);
        }
    }
    if (normalized.empty() || normalized.back() != '\n') {
        normalized.push_back('\n');
    }

    // Section format: [4B magic][4B len][16B filename "bootconf.txt\0..."][payload]
    // Total section size aligned up to 8 bytes.
    const uint32_t newSectionLen    = 16u + static_cast<uint32_t>(normalized.size());
    const uint32_t newAlignedTotal  = 8u + AlignUp8(newSectionLen);
    const uint32_t slotStart        = info.bootConfOffset;
    const uint32_t slotEnd          = info.bootConfSlotEnd;

    if (slotEnd <= slotStart) {
        outError = "Invalid bootconf.txt slot bounds in EEPROM.";
        return false;
    }

    // Keep bootconf.txt comfortably inside its dedicated slot (at most 16 KB, leaving room for pad header).
    const uint32_t slotCapacity = slotEnd - slotStart;
    if (normalized.size() > 4064u || newAlignedTotal + 8u > slotCapacity) {
        outError = "New bootconf.txt is too large for the available EEPROM slot.";
        return false;
    }

    // Start from an exact byte-for-byte copy of the live 2 MB SPI image.
    // This guarantees [0x1D0000..0x1FFFFF] (RasPutWin UEFI NVRAM + fTPM 2.0 + A/B journal)
    // stays 100% identical so Pi 5 self-update never touches or erases those sectors.
    outPatchedImage = liveImage;

    // Clear ONLY within [slotStart, min(slotEnd, kRasPutWinNvramStart)) so we never
    // touch [0x1D0000..0x1FFFFF] (RasPutWin UEFI NVRAM + fTPM 2.0 + A/B journal).
    const uint32_t clearEnd = std::min(slotEnd, kRasPutWinNvramStart);
    if (clearEnd <= slotStart || newAlignedTotal + 8u > (clearEnd - slotStart)) {
        outError = "bootconf.txt slot overlaps protected RasPutWin SPI NVRAM region.";
        return false;
    }
    std::memset(outPatchedImage.data() + slotStart, 0xFF, clearEnd - slotStart);

    // Write new bootconf.txt section header + 16-byte filename + payload
    WriteBE32(outPatchedImage.data() + slotStart,      kEepromMagicFile);
    WriteBE32(outPatchedImage.data() + slotStart + 4u, newSectionLen);
    std::memset(outPatchedImage.data() + slotStart + 8u, 0x00, 16u);
    std::memcpy(outPatchedImage.data() + slotStart + 8u, "bootconf.txt", 12u);
    std::memcpy(outPatchedImage.data() + slotStart + 24u, normalized.data(), normalized.size());

    // Write adjacent 0x55AAFEEF padding section covering [slotStart + newAlignedTotal, slotEnd)
    const uint32_t padOff = slotStart + newAlignedTotal;
    if (padOff < slotEnd) {
        const uint32_t padTotal = slotEnd - padOff;
        if (padTotal < 8u || (padTotal & 7u) != 0u) {
            outError = "Internal alignment error computing EEPROM padding block.";
            return false;
        }
        WriteBE32(outPatchedImage.data() + padOff,      kEepromMagicPad);
        WriteBE32(outPatchedImage.data() + padOff + 4u, padTotal - 8u);
    }

    // Re-parse our own output to guarantee 100% structural validity and NVRAM preservation!
    EepromImageInfo verify = ParseEepromImage(outPatchedImage.data(), outPatchedImage.size());
    if (!verify.valid) {
        outError = "Post-patch EEPROM self-verification failed: " + verify.error;
        return false;
    }
    if (std::memcmp(
            liveImage.data() + kRasPutWinNvramStart,
            outPatchedImage.data() + kRasPutWinNvramStart,
            kEepromImageSize - kRasPutWinNvramStart) != 0)
    {
        outError = "Safety check failed: RasPutWin SPI NVRAM / fTPM region was modified!";
        return false;
    }

    return true;
}

std::string FormatPieepromSig(const std::string& sha256HexLower, uint64_t unixTimestamp) {
    std::ostringstream oss;
    oss << sha256HexLower << "\n"
        << "ts: " << unixTimestamp << "\n"
        << "target-soc: 2712\n";
    return oss.str();
}

} // namespace rpw
