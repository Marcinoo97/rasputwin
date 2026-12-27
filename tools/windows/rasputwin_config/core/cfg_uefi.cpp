/*
 * RasPutWin Config - UEFI Runtime Variable Store Access (Win32 Firmware Env API)
 *
 * Reads and writes persistent SPI EEPROM UEFI NVRAM variables exposed by
 * RasPutWin's SpiFlashFvbRuntimeDxe, RpiPlatformDxe, ConfigDxe, and standard
 * EFI_GLOBAL_VARIABLE boot configuration.
 *
 * Copyright (c) 2026, RasPutWin Project.
 * SPDX-License-Identifier: BSD-2-Clause-Patent
 */

#include "cfg_common.h"

#include <cstdio>
#include <cstring>

#pragma comment(lib, "advapi32.lib")

namespace rpw {

namespace {

bool ReadEfiVar(const wchar_t* name, const wchar_t* guid, void* buf, DWORD bufSize, DWORD* outBytes) {
    DWORD attrs = 0;
    DWORD got = GetFirmwareEnvironmentVariableExW(name, guid, buf, bufSize, &attrs);
    if (got == 0) {
        return false;
    }
    if (outBytes != nullptr) {
        *outBytes = got;
    }
    return true;
}

bool WriteEfiVar(const wchar_t* name, const wchar_t* guid, const void* buf, DWORD bufSize, std::wstring& outErr) {
    BOOL ok = SetFirmwareEnvironmentVariableExW(
        name,
        guid,
        const_cast<void*>(buf),
        bufSize,
        kEfiVarAttrNvBsRt);
    if (!ok) {
        DWORD err = GetLastError();
        outErr = std::wstring(L"SetFirmwareEnvironmentVariableExW(") + name + L") failed: " + FormatWin32Error(err);
        return false;
    }
    return true;
}

bool ParseEfiLoadOption(uint16_t id, const uint8_t* data, DWORD len, UefiBootEntry& outEntry) {
    // EFI_LOAD_OPTION:
    //   UINT32 Attributes
    //   UINT16 FilePathListLength
    //   CHAR16 Description[] (NUL-terminated UTF-16LE)
    if (len < 8u) {
        return false;
    }
    outEntry.id = id;
    std::memcpy(&outEntry.attributes, data, sizeof(uint32_t));

    const wchar_t* descStart = reinterpret_cast<const wchar_t*>(data + 6u);
    size_t maxChars = (len - 6u) / sizeof(wchar_t);
    size_t descLen = 0;
    while (descLen < maxChars && descStart[descLen] != L'\0') {
        ++descLen;
    }
    outEntry.description.assign(descStart, descLen);
    if (outEntry.description.empty()) {
        wchar_t fallback[32];
        swprintf_s(fallback, L"Boot%04X", id);
        outEntry.description = fallback;
    }
    return true;
}

} // namespace

bool EnableSystemEnvironmentPrivilege(std::wstring& outErr) {
    HANDLE hToken = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &hToken)) {
        outErr = L"OpenProcessToken failed: " + FormatWin32Error(GetLastError());
        return false;
    }

    TOKEN_PRIVILEGES tp = {};
    if (!LookupPrivilegeValueW(nullptr, SE_SYSTEM_ENVIRONMENT_NAME, &tp.Privileges[0].Luid)) {
        DWORD err = GetLastError();
        CloseHandle(hToken);
        outErr = L"LookupPrivilegeValueW(SeSystemEnvironmentPrivilege) failed: " + FormatWin32Error(err);
        return false;
    }

    tp.PrivilegeCount = 1;
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    AdjustTokenPrivileges(hToken, FALSE, &tp, sizeof(tp), nullptr, nullptr);
    DWORD err = GetLastError();
    CloseHandle(hToken);

    if (err != ERROR_SUCCESS) {
        outErr = L"AdjustTokenPrivileges(SeSystemEnvironmentPrivilege) failed (run as Administrator): " +
                 FormatWin32Error(err);
        return false;
    }
    return true;
}

bool LoadUefiPlatformConfig(UefiPlatformConfig& outCfg, std::wstring& outErr) {
    outCfg = UefiPlatformConfig{};
    if (!EnableSystemEnvironmentPrivilege(outErr)) {
        return false;
    }
    outCfg.privilegeOk = true;

    DWORD got = 0;

    // 1. RasPutWinEepromInfo (read-only runtime telemetry var)
    if (ReadEfiVar(L"RasPutWinEepromInfo", kGuidRpiPlatform, &outCfg.eepromInfo, sizeof(outCfg.eepromInfo), &got) &&
        got == sizeof(outCfg.eepromInfo) &&
        outCfg.eepromInfo.Magic == 0x45575052u)
    {
        outCfg.hasEepromInfo = true;
    }

    // 2. SecureBoot (EFI_GLOBAL_VARIABLE)
    uint8_t sb = 0;
    if (ReadEfiVar(L"SecureBoot", kGuidEfiGlobal, &sb, sizeof(sb), &got) && got >= 1u) {
        outCfg.hasSecureBoot = true;
        outCfg.secureBootEnabled = (sb != 0u);
    }

    // 3. Pcie1Settings
    if (ReadEfiVar(L"Pcie1Settings", kGuidRpiPlatform, &outCfg.pcie1, sizeof(outCfg.pcie1), &got) &&
        got == sizeof(outCfg.pcie1))
    {
        outCfg.hasPcie1 = true;
    }

    // 4. RpiPlatformDxe ACPI / SD / PCIe / NVRAM vars
    if (ReadEfiVar(L"SystemTableMode", kGuidRpiPlatform, &outCfg.systemTableMode, sizeof(outCfg.systemTableMode), &got) &&
        got == sizeof(outCfg.systemTableMode))
    {
        outCfg.hasSystemTableMode = true;
    }
    if (ReadEfiVar(L"AcpiSdCompatMode", kGuidRpiPlatform, &outCfg.sdCompatMode, sizeof(outCfg.sdCompatMode), &got) &&
        got == sizeof(outCfg.sdCompatMode))
    {
        outCfg.hasSdCompatMode = true;
    }
    if (ReadEfiVar(L"AcpiSdLimitUhs", kGuidRpiPlatform, &outCfg.sdLimitUhs, sizeof(outCfg.sdLimitUhs), &got) &&
        got == sizeof(outCfg.sdLimitUhs))
    {
        outCfg.hasSdLimitUhs = true;
    }
    if (ReadEfiVar(L"AcpiPcieEcamCompatMode", kGuidRpiPlatform, &outCfg.pcieEcamMode, sizeof(outCfg.pcieEcamMode), &got) &&
        got == sizeof(outCfg.pcieEcamMode))
    {
        outCfg.hasPcieEcamMode = true;
    }
    if (ReadEfiVar(L"AcpiPcie32BitBarSpaceSizeMB", kGuidRpiPlatform, &outCfg.pcie32BitBarMb, sizeof(outCfg.pcie32BitBarMb), &got) &&
        got == sizeof(outCfg.pcie32BitBarMb))
    {
        outCfg.hasPcie32BitBarMb = true;
    }
    if (ReadEfiVar(L"SpiNvramReset", kGuidRpiPlatform, &outCfg.spiNvramReset, sizeof(outCfg.spiNvramReset), &got) &&
        got == sizeof(outCfg.spiNvramReset))
    {
        outCfg.hasSpiNvramReset = true;
    }

    // 5. DisplayDxe / ConfigDxe vars
    if (ReadEfiVar(L"DisplayEnableScaledVModes", kGuidConfigDxe, &outCfg.scaledVModes, sizeof(outCfg.scaledVModes), &got) &&
        got == sizeof(outCfg.scaledVModes))
    {
        outCfg.hasScaledVModes = true;
    }
    if (ReadEfiVar(L"DisplayEnableSShot", kGuidConfigDxe, &outCfg.displaySShot, sizeof(outCfg.displaySShot), &got) &&
        got == sizeof(outCfg.displaySShot))
    {
        outCfg.hasDisplaySShot = true;
    }

    // 6. Standard UEFI Boot Timeout & BootOrder
    if (ReadEfiVar(L"Timeout", kGuidEfiGlobal, &outCfg.bootTimeout, sizeof(outCfg.bootTimeout), &got) &&
        got == sizeof(outCfg.bootTimeout))
    {
        outCfg.hasBootTimeout = true;
    }

    uint16_t rawOrder[64] = {};
    if (ReadEfiVar(L"BootOrder", kGuidEfiGlobal, rawOrder, sizeof(rawOrder), &got) && got >= sizeof(uint16_t)) {
        size_t count = got / sizeof(uint16_t);
        outCfg.bootOrder.assign(rawOrder, rawOrder + count);

        std::vector<uint8_t> optBuf(4096);
        for (uint16_t id : outCfg.bootOrder) {
            wchar_t varName[16];
            swprintf_s(varName, L"Boot%04X", id);
            DWORD optLen = 0;
            UefiBootEntry entry;
            if (ReadEfiVar(varName, kGuidEfiGlobal, optBuf.data(), static_cast<DWORD>(optBuf.size()), &optLen) &&
                ParseEfiLoadOption(id, optBuf.data(), optLen, entry))
            {
                outCfg.bootEntries.push_back(entry);
            } else {
                entry.id = id;
                entry.description = varName;
                outCfg.bootEntries.push_back(entry);
            }
        }
    }

    return true;
}

bool SaveUefiPcie1Settings(const Pcie1SettingsVar& val, std::wstring& outErr) {
    return WriteEfiVar(L"Pcie1Settings", kGuidRpiPlatform, &val, sizeof(val), outErr);
}

bool SaveUefiSystemTableMode(uint32_t mode, std::wstring& outErr) {
    return WriteEfiVar(L"SystemTableMode", kGuidRpiPlatform, &mode, sizeof(mode), outErr);
}

bool SaveUefiSdCompatMode(uint8_t mode, std::wstring& outErr) {
    return WriteEfiVar(L"AcpiSdCompatMode", kGuidRpiPlatform, &mode, sizeof(mode), outErr);
}

bool SaveUefiSdLimitUhs(uint8_t limitUhs, std::wstring& outErr) {
    uint8_t b = limitUhs ? 1u : 0u;
    return WriteEfiVar(L"AcpiSdLimitUhs", kGuidRpiPlatform, &b, sizeof(b), outErr);
}

bool SaveUefiPcieEcamMode(uint32_t mode, std::wstring& outErr) {
    return WriteEfiVar(L"AcpiPcieEcamCompatMode", kGuidRpiPlatform, &mode, sizeof(mode), outErr);
}

bool SaveUefiPcie32BitBarMb(uint32_t sizeMb, std::wstring& outErr) {
    return WriteEfiVar(L"AcpiPcie32BitBarSpaceSizeMB", kGuidRpiPlatform, &sizeMb, sizeof(sizeMb), outErr);
}

bool SaveUefiSpiNvramReset(uint8_t action, std::wstring& outErr) {
    return WriteEfiVar(L"SpiNvramReset", kGuidRpiPlatform, &action, sizeof(action), outErr);
}

bool SaveUefiDisplayScaledVModes(uint8_t mask, std::wstring& outErr) {
    if (mask == 0u) {
        mask = kDispModeNative; // DisplayDxe requires at least one mode
    }
    return WriteEfiVar(L"DisplayEnableScaledVModes", kGuidConfigDxe, &mask, sizeof(mask), outErr);
}

bool SaveUefiDisplaySShot(uint32_t enable, std::wstring& outErr) {
    uint32_t v = enable ? 1u : 0u;
    return WriteEfiVar(L"DisplayEnableSShot", kGuidConfigDxe, &v, sizeof(v), outErr);
}

bool SaveUefiBootOrder(const std::vector<uint16_t>& order, std::wstring& outErr) {
    if (order.empty()) {
        outErr = L"BootOrder cannot be empty.";
        return false;
    }
    return WriteEfiVar(
        L"BootOrder",
        kGuidEfiGlobal,
        order.data(),
        static_cast<DWORD>(order.size() * sizeof(uint16_t)),
        outErr);
}

bool SaveUefiBootTimeout(uint16_t timeoutSec, std::wstring& outErr) {
    return WriteEfiVar(L"Timeout", kGuidEfiGlobal, &timeoutSec, sizeof(timeoutSec), outErr);
}

} // namespace rpw
