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

static std::vector<uint8_t> ReadFileBytes(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    assert(f.is_open() && "Failed to open test fixture file");
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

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

static void TestRealEepromParseAndPatch(const std::string& eepromPath) {
    std::vector<uint8_t> live = ReadFileBytes(eepromPath);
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

    // Resetting back to Stock (0) removes overclocking directives cleanly
    ocParsed.armFreqMhz         = 0;
    ocParsed.gpuFreqMhz         = 0;
    ocParsed.overVoltageDeltaUv = 0;
    std::string stockOut = rpw::RenderConfigTxt(ocParsed);
    assert(stockOut.find("arm_freq=") == std::string::npos);
    assert(stockOut.find("gpu_freq=") == std::string::npos);
    assert(stockOut.find("over_voltage_delta=") == std::string::npos);
    assert(stockOut.find("arm_freq_min=600") != std::string::npos);

    std::cout << "[PASS] Real config.txt comment-preserving + overclocking round-trip\n";
}

static void TestBoardRevisionDecoder() {
    auto b8 = rpw::DecodePiBoardRevision(0xD04170u);
    assert(b8.modelName == "Raspberry Pi 5 Model B");
    assert(b8.memoryText == "8 GB");
    assert(b8.pcbRevision == "Rev 1.0");
    assert(b8.summary == "Raspberry Pi 5 Model B  (8 GB, Rev 1.0)");

    auto b4 = rpw::DecodePiBoardRevision(0xC04170u);
    assert(b4.memoryText == "4 GB");
    assert(b4.pcbRevision == "Rev 1.0");

    auto b16 = rpw::DecodePiBoardRevision(0xE04171u);
    assert(b16.memoryText == "16 GB");
    assert(b16.pcbRevision == "Rev 1.1");

    assert(std::string(rpw::BootDeviceFriendlyName(rpw::BootDeviceCode::Nvme)) == "NVMe SSD");
    assert(std::string(rpw::BootDeviceFriendlyName(rpw::BootDeviceCode::SdCard)) == "SD Card");
    assert(std::string(rpw::BootDeviceFriendlyName(rpw::BootDeviceCode::UsbMsd)) == "USB Drive");
    std::cout << "[PASS] Pi board revision decoder & friendly boot names\n";
}

static std::string PickExistingPath(const std::string& p1, const std::string& p2) {
    std::ifstream f(p1);
    return f.is_open() ? p1 : p2;
}

int main() {
    TestBootOrderCodec();
    TestBoardRevisionDecoder();
    TestRealEepromParseAndPatch("firmware/eeprom-2712/pieeprom.upd");
    TestRealConfigTxt(PickExistingPath("firmware/out/config.txt", "firmware/rasputwin-uefi/config.txt"));
    std::cout << "ALL PORTABLE CORE UNIT TESTS PASSED!\n";
    return 0;
}
