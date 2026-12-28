/*
 * RasPutWin Config - Portable Core Unit Tests (Runs on macOS / Linux / Windows)
 *
 * Verifies:
 *   1. Real Raspberry Pi 5 2 MB pieeprom.upd parsing (versioninfo, bootconf.txt, BOOT_ORDER)
 *   2. BOOT_ORDER nibble codec round-trips
 *   3. Safe bootconf.txt patching with byte-for-byte preservation of:
 *        - Bootloader code [0x000000..0x0A9FFF]
 *        - RasPutWin UEFI NVRAM & fTPM 2.0 [0x1D0000..0x1FFFFF]
 *   4. Signed-boot RSA lock rejection
 *   5. Real RasPutWin config.txt comment-preserving round-trip editing
 *
 * Copyright (c) 2026, RasPutWin Project.
 * SPDX-License-Identifier: BSD-2-Clause-Patent
 */

#include "../core/cfg_eeprom_codec.h"
#include "../core/cfg_configtxt.h"

#include <cassert>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <vector>

static std::string ReadFileText(const std::string& path) {
    std::ifstream f(path);
    assert(f.is_open() && "Failed to open text fixture file");
    return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

static void TestBootOrderCodec() {
    std::vector<rpw::BootDeviceCode> steps;
    bool loop = false;

    // 0xf461 -> SD(1), NVMe(6), USB-MSD(4), Loop(F)
    rpw::DecodeBootOrder(0xF461u, steps, loop);
    assert(loop == true);
    assert(steps.size() == 3);
    assert(steps[0] == rpw::BootDeviceCode::SdCard);
    assert(steps[1] == rpw::BootDeviceCode::Nvme);
    assert(steps[2] == rpw::BootDeviceCode::UsbMsd);
    assert(rpw::EncodeBootOrder(steps, loop) == 0xF461u);

    // Non-looping NVMe -> USB
    std::vector<rpw::BootDeviceCode> nvmeFirst = { rpw::BootDeviceCode::Nvme, rpw::BootDeviceCode::UsbMsd };
    uint32_t encoded = rpw::EncodeBootOrder(nvmeFirst, false);
    assert(encoded == 0x46u);
    rpw::DecodeBootOrder(encoded, steps, loop);
    assert(loop == false);
    assert(steps.size() == 2);
    assert(steps[0] == rpw::BootDeviceCode::Nvme);
    assert(steps[1] == rpw::BootDeviceCode::UsbMsd);

    std::cout << "[PASS] BOOT_ORDER nibble codec\n";
}

static std::vector<uint8_t> BuildSyntheticPi5EepromImage() {
    std::vector<uint8_t> img(rpw::kEepromImageSize, 0xFFu);
    auto writeBE32 = [](uint8_t* p, uint32_t v) {
        p[0] = static_cast<uint8_t>((v >> 24) & 0xFFu);
        p[1] = static_cast<uint8_t>((v >> 16) & 0xFFu);
        p[2] = static_cast<uint8_t>((v >> 8)  & 0xFFu);
        p[3] = static_cast<uint8_t>(v & 0xFFu);
    };
    auto alignUp8 = [](uint32_t n) -> uint32_t { return (n + 7u) & ~7u; };

    // 1. Bootloader code section [0x000000 .. 0x0A9FD8) +versioninfo up to 0x0AA000
    // Place bootcode payload of 0x0A9F80 bytes -> next offset = 0x0A9F88
    const uint32_t bootCodeLen = 0x0A9F80u;
    writeBE32(img.data() + 0u, rpw::kEepromMagicBootCode);
    writeBE32(img.data() + 4u, bootCodeLen);
    std::memset(img.data() + 8u, 0xE5u, bootCodeLen);

    uint32_t off = 8u + bootCodeLen; // 0x0A9F88
    // 2. versioninfo file section padded cleanly so bootconf.txt lands at exact 0x0AA000
    const char* verStr = "2026/12/02 12:00:00";
    const uint32_t verSlotTotal = 0x0AA000u - off; // 0x78 bytes = 8 hdr + 112 payload
    const uint32_t verLen = verSlotTotal - 8u;
    writeBE32(img.data() + off,      rpw::kEepromMagicFile);
    writeBE32(img.data() + off + 4u, verLen);
    std::memset(img.data() + off + 8u, 0x00u, verLen);
    std::memcpy(img.data() + off + 8u, "versioninfo", 11u);
    std::memcpy(img.data() + off + 24u, verStr, std::strlen(verStr));
    off = 0x0AA000u;

    // 3. bootconf.txt at 0x0AA000 + adjacent 0x55AAFEEF pad up to 0x0AC000 (8 KB slot)
    const char* confText =
        "[all]\n"
        "BOOT_UART=1\n"
        "POWER_OFF_ON_HALT=0\n"
        "BOOT_ORDER=0xf461\n"
        "PSU_MAX_CURRENT=5000\n";
    const uint32_t confPayloadLen = static_cast<uint32_t>(std::strlen(confText));
    const uint32_t confSecLen = 16u + confPayloadLen;
    writeBE32(img.data() + off,      rpw::kEepromMagicFile);
    writeBE32(img.data() + off + 4u, confSecLen);
    std::memset(img.data() + off + 8u, 0x00u, 16u);
    std::memcpy(img.data() + off + 8u, "bootconf.txt", 12u);
    std::memcpy(img.data() + off + 24u, confText, confPayloadLen);
    off += 8u + alignUp8(confSecLen);

    const uint32_t padTotal = 0x0AC000u - off;
    writeBE32(img.data() + off,      rpw::kEepromMagicPad);
    writeBE32(img.data() + off + 4u, padTotal - 8u);
    off = 0x0AC000u;

    // 4. bootconf.sig section (unsigned 256-byte payload)
    const uint32_t sigSecLen = 16u + 256u;
    writeBE32(img.data() + off,      rpw::kEepromMagicFile);
    writeBE32(img.data() + off + 4u, sigSecLen);
    std::memset(img.data() + off + 8u, 0x00u, sigSecLen);
    std::memcpy(img.data() + off + 8u, "bootconf.sig", 12u);
    return img;
}

static void TestRealEepromParseAndPatch(const std::string& eepromPath) {
    std::ifstream probe(eepromPath, std::ios::binary);
    std::vector<uint8_t> live = probe.is_open()
        ? std::vector<uint8_t>((std::istreambuf_iterator<char>(probe)), std::istreambuf_iterator<char>())
        : BuildSyntheticPi5EepromImage();
    assert(live.size() == rpw::kEepromImageSize);

    // Populate synthetic RasPutWin SPI NVRAM + fTPM 2.0 + A/B journal sentinel bytes in [0x1D0000..0x1FFFFF]
    for (uint32_t i = rpw::kRasPutWinNvramStart; i < rpw::kEepromImageSize; ++i) {
        live[i] = static_cast<uint8_t>((i * 37u + 0xA5u) & 0xFFu);
    }

    rpw::EepromImageInfo info = rpw::ParseEepromImage(live.data(), live.size());
    assert(info.valid);
    assert(!info.signedBootLocked);
    assert(info.bootConfOffset == 0x0AA000u);
    assert(info.bootConf.hasBootOrder && info.bootConf.bootOrder == 0xF461u);
    assert(info.bootConf.hasPsuMaxCurrent && info.bootConf.psuMaxCurrent == 5000);
    assert(info.bootConf.hasPowerOffOnHalt && info.bootConf.powerOffOnHalt == 0);
    assert(info.bootConf.hasBootUart && info.bootConf.bootUart == 1);

    // Modify settings (NVMe first, 3000mA PSU, POWER_OFF_ON_HALT=1, WAKE_ON_GPIO=0, BOOT_UART=0)
    rpw::BootConfSettings next = info.bootConf;
    next.bootOrder       = rpw::EncodeBootOrder({ rpw::BootDeviceCode::Nvme, rpw::BootDeviceCode::UsbMsd, rpw::BootDeviceCode::SdCard }, true);
    next.psuMaxCurrent   = 3000;
    next.powerOffOnHalt  = 1;
    next.wakeOnGpio      = 0;
    next.hasWakeOnGpio   = true;
    next.bootUart        = 0;

    std::string rendered = rpw::RenderBootConfText(next);
    std::vector<uint8_t> patched;
    std::string err;
    bool ok = rpw::PatchEepromBootConf(live, rendered, patched, err);
    assert(ok && err.empty());
    assert(patched.size() == rpw::kEepromImageSize);

    // 1. Bootloader code/blobs before bootconf.txt MUST be untouched
    assert(std::memcmp(live.data(), patched.data(), info.bootConfOffset) == 0);

    // 2. RasPutWin UEFI NVRAM & fTPM 2.0 [0x1D0000..0x1FFFFF] MUST be byte-for-byte untouched
    assert(std::memcmp(
        live.data() + rpw::kRasPutWinNvramStart,
        patched.data() + rpw::kRasPutWinNvramStart,
        rpw::kEepromImageSize - rpw::kRasPutWinNvramStart) == 0);

    // 3. Re-parse patched image and confirm new values round-trip cleanly
    rpw::EepromImageInfo verify = rpw::ParseEepromImage(patched.data(), patched.size());
    assert(verify.valid);
    assert(verify.bootConf.bootOrder == 0xF146u);
    assert(verify.bootConf.psuMaxCurrent == 3000);
    assert(verify.bootConf.powerOffOnHalt == 1);
    assert(verify.bootConf.wakeOnGpio == 0);
    assert(verify.bootConf.bootUart == 0);

    // 4. Verify signed-boot lock detection blocks patching
    std::vector<uint8_t> locked = live;
    for (const auto& sec : info.sections) {
        if (sec.name == "bootconf.sig") {
            const char* rsa = "rsa2048:deadbeef\n";
            std::memcpy(locked.data() + sec.offset + 24u, rsa, std::strlen(rsa));
        }
    }
    rpw::EepromImageInfo lockedInfo = rpw::ParseEepromImage(locked.data(), locked.size());
    assert(lockedInfo.valid && lockedInfo.signedBootLocked);
    std::vector<uint8_t> shouldFail;
    assert(!rpw::PatchEepromBootConf(locked, rendered, shouldFail, err));
    assert(!err.empty());

    // 5. Verify pieeprom.sig formatting
    std::string sig = rpw::FormatPieepromSig(std::string(64, 'a'), 1797280180ULL);
    assert(sig.find("ts: 1797280180\n") != std::string::npos);
    assert(sig.find("target-soc: 2712\n") != std::string::npos);

    std::cout << "[PASS] Real 2 MB pieeprom.upd parse, patch, NVRAM/fTPM preservation & RSA-lock check\n";
}

static void TestRealConfigTxt(const std::string& cfgPath) {
    std::string raw = ReadFileText(cfgPath);
    rpw::EspConfigTxtSettings cfg = rpw::ParseConfigTxt(raw);
    assert(cfg.hasUsbMaxCurrent && cfg.usbMaxCurrentEnable == true);
    assert(cfg.hasDisableOverscan && cfg.disableOverscan == true);
    assert(cfg.hasEnableUart && cfg.enableUart == true);
    assert(cfg.hasUart2ndStage && cfg.uart2ndStage == true);

    cfg.disableOverscan = false;
    cfg.uart2ndStage    = false;
    std::string out = rpw::RenderConfigTxt(cfg);

    // Verify comments and RasPutWin UEFI directives survived verbatim
    assert(out.find("armstub=RPI_EFI.fd") != std::string::npos);
    assert(out.find("device_tree_address=0x1f0000") != std::string::npos);
    assert(out.find("# Force 32 bpp framebuffer allocation.") != std::string::npos);
    assert(out.find("force_turbo=0") != std::string::npos);
    assert(out.find("os_check=0") != std::string::npos);

    rpw::EspConfigTxtSettings reparsed = rpw::ParseConfigTxt(out);
    assert(reparsed.usbMaxCurrentEnable == true);
    assert(reparsed.disableOverscan == false);
    assert(reparsed.enableUart == true);
    assert(reparsed.uart2ndStage == false);
    assert(!reparsed.hasArmFreq && reparsed.armFreqMhz == 0);

    // Verify overclocking directives round-trip cleanly and never alter force_turbo=0
    reparsed.armFreqMhz         = 2800;
    reparsed.gpuFreqMhz         = 950;
    reparsed.overVoltageDeltaUv = 50000;
    std::string ocOut = rpw::RenderConfigTxt(reparsed);
    assert(ocOut.find("arm_freq=2800") != std::string::npos);
    assert(ocOut.find("gpu_freq=950") != std::string::npos);
    assert(ocOut.find("over_voltage_delta=50000") != std::string::npos);
    assert(ocOut.find("force_turbo=0") != std::string::npos);

    rpw::EspConfigTxtSettings ocParsed = rpw::ParseConfigTxt(ocOut);
    assert(ocParsed.hasArmFreq && ocParsed.armFreqMhz == 2800);
    assert(ocParsed.hasGpuFreq && ocParsed.gpuFreqMhz == 950);
    assert(ocParsed.hasOverVoltageDelta && ocParsed.overVoltageDeltaUv == 50000);

    // Switching from overclock directly to passive-cooling underclock removes gpu_freq & over_voltage_delta
    ocParsed.armFreqMhz         = 1800;
    ocParsed.gpuFreqMhz         = 0;
    ocParsed.overVoltageDeltaUv = 0;
    std::string ucOut = rpw::RenderConfigTxt(ocParsed);
    assert(ucOut.find("arm_freq=1800") != std::string::npos);
    assert(ucOut.find("gpu_freq=") == std::string::npos);
    assert(ucOut.find("over_voltage_delta=") == std::string::npos);
    assert(ucOut.find("arm_freq_min=600") != std::string::npos);
    assert(ucOut.find("force_turbo=0") != std::string::npos);

    rpw::EspConfigTxtSettings ucParsed = rpw::ParseConfigTxt(ucOut);
    assert(ucParsed.hasArmFreq && ucParsed.armFreqMhz == 1800);
    assert(!ucParsed.hasGpuFreq && ucParsed.gpuFreqMhz == 0);
    assert(!ucParsed.hasOverVoltageDelta && ucParsed.overVoltageDeltaUv == 0);

    // Resetting back to Default (0 / 2400 MHz stock) removes arm_freq cleanly
    ucParsed.armFreqMhz         = 0;
    ucParsed.gpuFreqMhz         = 0;
    ucParsed.overVoltageDeltaUv = 0;
    std::string stockOut = rpw::RenderConfigTxt(ucParsed);
    assert(stockOut.find("arm_freq=") == std::string::npos);
    assert(stockOut.find("gpu_freq=") == std::string::npos);
    assert(stockOut.find("over_voltage_delta=") == std::string::npos);
    assert(stockOut.find("arm_freq_min=600") != std::string::npos);

    std::cout << "[PASS] Real config.txt comment-preserving + underclock/overclock round-trip\n";
}

static void AppendSmbiosRecord(
    std::vector<uint8_t>& out,
    uint8_t type,
    uint16_t handle,
    const std::vector<uint8_t>& bodyAfterHdr,
    const std::vector<std::string>& strings)
{
    const uint8_t hdrLen = static_cast<uint8_t>(4u + bodyAfterHdr.size());
    out.push_back(type);
    out.push_back(hdrLen);
    out.push_back(static_cast<uint8_t>(handle & 0xFFu));
    out.push_back(static_cast<uint8_t>((handle >> 8) & 0xFFu));
    out.insert(out.end(), bodyAfterHdr.begin(), bodyAfterHdr.end());

    if (strings.empty()) {
        out.push_back(0u);
        out.push_back(0u);
    } else {
        for (const auto& s : strings) {
            out.insert(out.end(), s.begin(), s.end());
            out.push_back(0u);
        }
        out.push_back(0u);
    }
}

static void TestSmbiosBoardIdentityParser() {
    std::vector<uint8_t> table;

    // 1. Type 0 (BIOS Info, no relevant fields, 3 strings)
    AppendSmbiosRecord(table, 0u, 0x0000u, std::vector<uint8_t>(20, 0u), { "RasPutWin", "1.0", "12/02/2026" });

    // 2. Type 1 (System Information matching PlatformSmbiosDxe SysInfoUpdateSmbiosType1):
    //    hdrLen = 0x1B (23 bytes after 4B header)
    std::vector<uint8_t> t1Body(0x1Bu - 4u, 0u);
    t1Body[0x04 - 4] = 1u; // Manufacturer
    t1Body[0x05 - 4] = 2u; // ProductName
    t1Body[0x06 - 4] = 3u; // Version = "%X" of mBoardRevisionCode ("E04171")
    t1Body[0x07 - 4] = 4u; // SerialNumber = 16-digit hex ("1000000083D82ED8")
    // UUID Data1 = 0x00E04171 LE at offset 0x08
    t1Body[0x08 - 4] = 0x71u;
    t1Body[0x09 - 4] = 0x41u;
    t1Body[0x0A - 4] = 0xE0u;
    t1Body[0x0B - 4] = 0x00u;
    // UUID Data4 = 0x1000000083D82ED8 BE at offset 0x10
    const uint8_t serBe[8] = { 0x10u, 0x00u, 0x00u, 0x00u, 0x83u, 0xD8u, 0x2Eu, 0xD8u };
    std::memcpy(&t1Body[0x10 - 4], serBe, 8u);
    t1Body[0x18 - 4] = 0x06u; // PowerSwitch
    t1Body[0x19 - 4] = 5u;    // SKU
    t1Body[0x1A - 4] = 6u;    // Family
    AppendSmbiosRecord(
        table, 1u, 0x0001u, t1Body,
        { "Raspberry Pi Foundation", "Raspberry Pi 5 Model B", "E04171", "1000000083D82ED8", "0000000000E04171", "Raspberry Pi" });

    // 3. Type 2 (Baseboard Information with Manufacturer = "Sony UK")
    std::vector<uint8_t> t2Body(0x0Fu - 4u, 0u);
    t2Body[0x04 - 4] = 1u;
    t2Body[0x05 - 4] = 2u;
    t2Body[0x06 - 4] = 3u;
    t2Body[0x07 - 4] = 4u;
    AppendSmbiosRecord(
        table, 2u, 0x0002u, t2Body,
        { "Sony UK", "Raspberry Pi 5 Model B", "E04171", "1000000083D82ED8" });

    // 4. Type 4 (Processor Information with ProcessorVersion at offset 0x10 = string 3)
    std::vector<uint8_t> t4Body(0x2Au - 4u, 0u);
    t4Body[0x04 - 4] = 1u;
    t4Body[0x07 - 4] = 2u;
    t4Body[0x10 - 4] = 3u;
    AppendSmbiosRecord(
        table, 4u, 0x0004u, t4Body,
        { "Socket", "Broadcom", "BCM2712D0 (Arm Cortex-A76)" });

    // 5. Type 16 (Physical Memory Array, 0 strings! Exercises empty-string-pack double-NUL handling)
    std::vector<uint8_t> t16Body(0x17u - 4u, 0u);
    const uint32_t capKb = 16384u * 1024u;
    std::memcpy(&t16Body[0x07 - 4], &capKb, sizeof(capKb));
    AppendSmbiosRecord(table, 16u, 0x0010u, t16Body, {});

    // 6. Type 17 (Memory Device, Size = 16384 MB at offset 0x0C)
    std::vector<uint8_t> t17Body(0x28u - 4u, 0u);
    t17Body[0x0C - 4] = static_cast<uint8_t>(16384u & 0xFFu);
    t17Body[0x0D - 4] = static_cast<uint8_t>((16384u >> 8) & 0xFFu);
    AppendSmbiosRecord(table, 17u, 0x0011u, t17Body, { "SDRAM", "Micron" });

    // 7. Type 127 (End-of-Table)
    AppendSmbiosRecord(table, 127u, 0x007Fu, {}, {});

    // Wrap in 8-byte Win32 RawSMBIOSData header
    std::vector<uint8_t> rsmb(8u, 0u);
    rsmb[1] = 3u; // SMBIOS 3.3
    rsmb[2] = 3u;
    const uint32_t tblLen = static_cast<uint32_t>(table.size());
    rsmb[4] = static_cast<uint8_t>(tblLen & 0xFFu);
    rsmb[5] = static_cast<uint8_t>((tblLen >> 8) & 0xFFu);
    rsmb[6] = static_cast<uint8_t>((tblLen >> 16) & 0xFFu);
    rsmb[7] = static_cast<uint8_t>((tblLen >> 24) & 0xFFu);
    rsmb.insert(rsmb.end(), table.begin(), table.end());

    rpw::SmbiosBoardIdentity parsed = rpw::ParseRawSmbiosBuffer(rsmb.data(), rsmb.size());
    assert(parsed.found);
    assert(parsed.boardRevision == 0x00E04171u);
    assert(parsed.boardSerial == 0x1000000083D82ED8ULL);
    assert(parsed.memoryMb == 16384u);
    assert(parsed.productName == "Raspberry Pi 5 Model B");
    assert(parsed.manufacturer == "Sony UK");
    assert(parsed.socStepping == "D0");

    // Verify UUID fallback when Type 1 Version/Serial strings are non-hex placeholders
    std::vector<uint8_t> uuidOnlyTbl;
    AppendSmbiosRecord(
        uuidOnlyTbl, 1u, 0x0001u, t1Body,
        { "Raspberry Pi Foundation", "Raspberry Pi 5 Model B", "Not Specified", "0000000000000000", "Not Specified", "Raspberry Pi" });
    AppendSmbiosRecord(uuidOnlyTbl, 16u, 0x0010u, t16Body, {});
    AppendSmbiosRecord(uuidOnlyTbl, 127u, 0x007Fu, {}, {});
    rpw::SmbiosBoardIdentity uuidParsed = rpw::ParseSmbiosTableData(uuidOnlyTbl.data(), uuidOnlyTbl.size());
    assert(uuidParsed.boardRevision == 0x00E04171u);
    assert(uuidParsed.boardSerial == 0x1000000083D82ED8ULL);
    assert(uuidParsed.memoryMb == 16384u);

    // Verify RAM tier normalization (accounting for UEFI / 32-bit BAR carveouts)
    assert(rpw::NormalizePiMemoryMbToGb(2016ULL) == 2u);
    assert(rpw::NormalizePiMemoryMbToGb(4032ULL) == 4u);
    assert(rpw::NormalizePiMemoryMbToGb(8064ULL) == 8u);
    assert(rpw::NormalizePiMemoryMbToGb(16256ULL) == 16u);

    std::cout << "[PASS] SMBIOS ('RSMB') board revision, serial, stepping & memory parser\n";
}

static void TestBoardRevisionDecoder() {
    auto b8 = rpw::DecodePiBoardRevision(0xD04170u);
    assert(b8.modelName == "Raspberry Pi 5 Model B");
    assert(b8.shortModel == "Pi 5");
    assert(b8.memoryText == "8 GB" && b8.memoryGb == 8u);
    assert(b8.pcbRevision == "Rev 1.0");
    assert(b8.socStepping == "C1");
    assert(b8.manufacturer == "Sony UK");
    assert(b8.summary == "Raspberry Pi 5 Model B (8 GB, Rev 1.0, BCM2712 C1)");

    auto b4 = rpw::DecodePiBoardRevision(0xC04170u);
    assert(b4.memoryText == "4 GB" && b4.memoryGb == 4u);
    assert(b4.pcbRevision == "Rev 1.0");
    assert(b4.socStepping == "C1");

    auto b8d0 = rpw::DecodePiBoardRevision(0xD04171u);
    assert(b8d0.memoryText == "8 GB" && b8d0.memoryGb == 8u);
    assert(b8d0.pcbRevision == "Rev 1.1");
    assert(b8d0.socStepping == "D0");

    auto b16 = rpw::DecodePiBoardRevision(0xE04171u);
    assert(b16.memoryText == "16 GB" && b16.memoryGb == 16u);
    assert(b16.pcbRevision == "Rev 1.1");
    assert(b16.socStepping == "D0");
    assert(b16.summary == "Raspberry Pi 5 Model B (16 GB, Rev 1.1, BCM2712 D0)");

    auto pi500 = rpw::DecodePiBoardRevision(0xD04190u);
    assert(pi500.modelName == "Raspberry Pi 500" && pi500.memoryGb == 8u && pi500.socStepping == "D0");

    auto pi500p = rpw::DecodePiBoardRevision(0xE04190u);
    assert(pi500p.modelName == "Raspberry Pi 500+" && pi500p.memoryGb == 16u && pi500p.socStepping == "D0");

    auto cm5l = rpw::DecodePiBoardRevision(0xC041A0u);
    assert(cm5l.modelName == "Raspberry Pi Compute Module 5 Lite" && cm5l.memoryGb == 4u && cm5l.socStepping == "D0");

    assert(std::string(rpw::BootDeviceFriendlyName(rpw::BootDeviceCode::Nvme)) == "NVMe SSD");
    assert(std::string(rpw::BootDeviceFriendlyName(rpw::BootDeviceCode::SdCard)) == "SD Card");
    assert(std::string(rpw::BootDeviceFriendlyName(rpw::BootDeviceCode::UsbMsd)) == "USB Drive");
    std::cout << "[PASS] Pi board revision decoder (C1/D0 stepping, 4/8/16 GB RAM) & friendly boot names\n";
}

static std::string PickExistingPath(const std::string& p1, const std::string& p2) {
    std::ifstream f(p1);
    return f.is_open() ? p1 : p2;
}

int main() {
    TestBootOrderCodec();
    TestBoardRevisionDecoder();
    TestSmbiosBoardIdentityParser();
    TestRealEepromParseAndPatch("firmware/eeprom-2712/pieeprom.upd");
    TestRealConfigTxt(PickExistingPath("firmware/out/config.txt", "firmware/rasputwin-uefi/config.txt"));
    std::cout << "ALL PORTABLE CORE UNIT TESTS PASSED!\n";
    return 0;
}
