/*
 * RasPutWin Config - Live Driver Diagnostics, 40-Pin GPIO, Activity LED & Device Manager Deep-Link
 *
 * Copyright (c) 2026, RasPutWin Project.
 * SPDX-License-Identifier: BSD-2-Clause-Patent
 */

#include "cfg_common.h"

#include <setupapi.h>
#include <cstdio>
#include <cwctype>

#pragma comment(lib, "setupapi.lib")

namespace rpw {

namespace {

static constexpr ULONG kBcmGioAonPinActLed = 9UL;  // Pi 5 Green Activity LED (active-low)
static constexpr ULONG kRp1HeaderPinCount  = 28UL; // 40-pin header exposes RP1 GPIO 0..27 ONLY

template <typename T>
bool QuerySimpleIoctl(const wchar_t* symlink, DWORD ioctlCode, T& outStruct) {
    RtlZeroMemory(&outStruct, sizeof(outStruct));
    HANDLE h = CreateFileW(
        symlink,
        GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr,
        OPEN_EXISTING,
        0,
        nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return false;
    }
    DWORD bytes = 0;
    BOOL ok = DeviceIoControl(h, ioctlCode, nullptr, 0, &outStruct, sizeof(outStruct), &bytes, nullptr);
    CloseHandle(h);
    return ok && (bytes >= sizeof(outStruct));
}

bool CheckServiceInstalled(const wchar_t* serviceName) {
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (scm == nullptr) {
        return false;
    }
    SC_HANDLE svc = OpenServiceW(scm, serviceName, SERVICE_QUERY_STATUS);
    bool exists = (svc != nullptr);
    if (svc != nullptr) {
        CloseServiceHandle(svc);
    }
    CloseServiceHandle(scm);
    return exists;
}

bool ContainsCaseInsensitive(const std::wstring& haystack, const wchar_t* needle) {
    if (needle == nullptr || *needle == L'\0') {
        return false;
    }
    std::wstring h = haystack;
    std::wstring n(needle);
    for (wchar_t& c : h) c = static_cast<wchar_t>(towupper(c));
    for (wchar_t& c : n) c = static_cast<wchar_t>(towupper(c));
    return h.find(n) != std::wstring::npos;
}

typedef int (WINAPI* PFN_DEVICE_PROPERTIES_W)(
    HWND    hwndParent,
    LPCWSTR MachineName,
    LPCWSTR DeviceID,
    BOOL    ShowDeviceTree);

static constexpr DWORD kFirmwareTableSignatureRsmb = 0x52534D42UL; // 'RSMB'

SmbiosBoardIdentity QueryLiveSmbiosIdentityCached() {
    static bool                s_Queried = false;
    static SmbiosBoardIdentity s_Cached  = {};
    if (s_Queried) {
        return s_Cached;
    }
    s_Queried = true;

    UINT needed = GetSystemFirmwareTable(kFirmwareTableSignatureRsmb, 0, nullptr, 0);
    if (needed <= 8u || needed > 1048576u) {
        return s_Cached;
    }
    std::vector<uint8_t> raw(needed, 0u);
    UINT got = GetSystemFirmwareTable(kFirmwareTableSignatureRsmb, 0, raw.data(), needed);
    if (got > 8u && got <= needed) {
        s_Cached = ParseRawSmbiosBuffer(raw.data(), got);
    }
    return s_Cached;
}

uint64_t QueryWindowsPhysicalMemoryMbCached() {
    static bool     s_Queried = false;
    static uint64_t s_MemMb   = 0ULL;
    if (s_Queried) {
        return s_MemMb;
    }
    s_Queried = true;

    ULONGLONG installedKb = 0ULL;
    if (GetPhysicallyInstalledSystemMemory(&installedKb) && installedKb > 0ULL) {
        s_MemMb = installedKb / 1024ULL;
        return s_MemMb;
    }

    MEMORYSTATUSEX ms = {};
    ms.dwLength = sizeof(ms);
    if (GlobalMemoryStatusEx(&ms) && ms.ullTotalPhys > 0ULL) {
        s_MemMb = ms.ullTotalPhys / (1024ULL * 1024ULL);
    }
    return s_MemMb;
}

} // namespace

void ResolveBoardIdentity(HwDiagnosticsSnapshot& snap, uint64_t fallbackOsMemoryMb) {
    // 1. Unified OTP Board Revision (prefer valid new-style Mbox code, then UEFI SMBIOS)
    if (snap.hasMbox && (snap.mbox.BoardRevision & (1UL << 23)) != 0UL) {
        snap.boardRevision = static_cast<uint32_t>(snap.mbox.BoardRevision);
    } else if ((snap.smbios.boardRevision & (1u << 23)) != 0u) {
        snap.boardRevision = snap.smbios.boardRevision;
    } else {
        snap.boardRevision = 0u;
    }

    // 2. Unified 64-bit Serial Number (prefer non-zero Mbox serial, then UEFI SMBIOS)
    if (snap.hasMbox && snap.mbox.BoardSerial != 0ULL) {
        snap.boardSerial = snap.mbox.BoardSerial;
    } else {
        snap.boardSerial = snap.smbios.boardSerial;
    }

    PiBoardInfo bi = DecodePiBoardRevision(snap.boardRevision);

    // 3. Model & short sidebar label
    if (snap.boardRevision != 0u) {
        snap.modelDisplay      = Utf8ToWide(bi.modelName);
        snap.shortModelDisplay = Utf8ToWide(bi.shortModel);
    } else if (!snap.smbios.productName.empty()) {
        snap.modelDisplay = Utf8ToWide(snap.smbios.productName);
        if (snap.smbios.productName.find("500+") != std::string::npos) {
            snap.shortModelDisplay = L"Pi 500+";
        } else if (snap.smbios.productName.find("500") != std::string::npos) {
            snap.shortModelDisplay = L"Pi 500";
        } else if (snap.smbios.productName.find("Compute Module 5 Lite") != std::string::npos) {
            snap.shortModelDisplay = L"CM5 Lite";
        } else if (snap.smbios.productName.find("Compute Module 5") != std::string::npos) {
            snap.shortModelDisplay = L"CM5";
        } else {
            snap.shortModelDisplay = L"Pi 5";
        }
    } else {
        snap.modelDisplay      = L"Raspberry Pi 5";
        snap.shortModelDisplay = L"Pi 5";
    }

    // 4. BCM2712 silicon stepping (C1 vs D0) & Board Revision display string
    if (!bi.socStepping.empty()) {
        snap.socSteppingDisplay = Utf8ToWide(bi.socStepping);
    } else if (!snap.smbios.socStepping.empty()) {
        snap.socSteppingDisplay = Utf8ToWide(snap.smbios.socStepping);
    } else if (snap.hasBcmGio0) {
        snap.socSteppingDisplay = snap.bcmGio0.IsSteppingD0 ? L"D0" : L"C1";
    } else if (snap.hasBcmGioA) {
        snap.socSteppingDisplay = snap.bcmGioA.IsSteppingD0 ? L"D0" : L"C1";
    } else {
        snap.socSteppingDisplay.clear();
    }

    if (snap.boardRevision != 0u) {
        wchar_t revHex[24];
        swprintf_s(revHex, L"0x%06x", snap.boardRevision);
        std::wstring revText = Utf8ToWide(bi.pcbRevision);
        if (!snap.socSteppingDisplay.empty()) {
            if (!revText.empty()) {
                revText += L" \u2022 ";
            }
            revText += L"BCM2712 " + snap.socSteppingDisplay;
        }
        revText += L" (";
        revText += revHex;
        revText += L")";
        snap.boardRevDisplay = revText;
    } else if (!snap.socSteppingDisplay.empty()) {
        snap.boardRevDisplay = L"BCM2712 " + snap.socSteppingDisplay;
    } else {
        snap.boardRevDisplay.clear();
    }

    // 5. Installed LPDDR4X RAM size (OTP revision -> SMBIOS Type 17/16 -> Windows physical memory)
    if (snap.boardRevision != 0u && !bi.memoryText.empty()) {
        snap.memoryGb      = bi.memoryGb;
        snap.memoryDisplay = Utf8ToWide(bi.memoryText) + L" LPDDR4X";
    } else if (snap.smbios.memoryMb != 0u) {
        snap.memoryGb = NormalizePiMemoryMbToGb(snap.smbios.memoryMb);
        if (snap.memoryGb > 0u) {
            snap.memoryDisplay = std::to_wstring(snap.memoryGb) + L" GB LPDDR4X";
        } else {
            snap.memoryDisplay = std::to_wstring(snap.smbios.memoryMb) + L" MB LPDDR4X";
        }
    } else if (fallbackOsMemoryMb != 0ULL) {
        snap.memoryGb = NormalizePiMemoryMbToGb(fallbackOsMemoryMb);
        if (snap.memoryGb > 0u) {
            snap.memoryDisplay = std::to_wstring(snap.memoryGb) + L" GB LPDDR4X";
        } else {
            snap.memoryDisplay.clear();
        }
    } else {
        snap.memoryGb = 0u;
        snap.memoryDisplay.clear();
    }

    // Upgrade Pi 500 -> Pi 500+ if SMBIOS/OS detected 16 GB when OTP revision was absent
    if (snap.boardRevision == 0u && snap.shortModelDisplay == L"Pi 500" && snap.memoryGb >= 16u) {
        snap.modelDisplay      = L"Raspberry Pi 500+";
        snap.shortModelDisplay = L"Pi 500+";
    }

    // 6. Compact sidebar subtitle ("Pi 5 • 8 GB (D0)")
    if (snap.memoryGb > 0u && !snap.socSteppingDisplay.empty()) {
        snap.sidebarSubtitle = snap.shortModelDisplay + L" \u2022 " +
                               std::to_wstring(snap.memoryGb) + L" GB (" +
                               snap.socSteppingDisplay + L")";
    } else if (snap.memoryGb > 0u) {
        snap.sidebarSubtitle = snap.shortModelDisplay + L" \u2022 " +
                               std::to_wstring(snap.memoryGb) + L" GB";
    } else if (!snap.socSteppingDisplay.empty()) {
        snap.sidebarSubtitle = snap.shortModelDisplay + L" (" + snap.socSteppingDisplay + L")";
    } else {
        snap.sidebarSubtitle = L"Raspberry Pi 5";
    }
}

void QueryAllHwDiagnostics(HwDiagnosticsSnapshot& outSnap) {
    outSnap = HwDiagnosticsSnapshot{};

    std::wstring ignoredErr;
    outSnap.hasMbox    = QueryMboxSummary(outSnap.mbox, ignoredErr);
    outSnap.hasRp1Core = QuerySimpleIoctl(RP1_CORE_SYMLINK_USER, IOCTL_RP1_CORE_GET_INFO, outSnap.rp1Core);
    outSnap.hasRp1Clk  = QuerySimpleIoctl(RP1_CLK_SYMLINK_USER, IOCTL_RP1_CLK_GET_SUMMARY, outSnap.rp1Clk);
    outSnap.hasRp1Gpio = QuerySimpleIoctl(RP1_GPIO_SYMLINK_USER, IOCTL_RP1_GPIO_GET_SUMMARY, outSnap.rp1Gpio);
    outSnap.hasBcmGio0 = QuerySimpleIoctl(BCM2712_GPIO_SYMLINK_USER, IOCTL_BCM2712_GPIO_GET_SUMMARY, outSnap.bcmGio0);
    outSnap.hasBcmGioA = QuerySimpleIoctl(BCM2712_GPIO_AON_SYMLINK_USER, IOCTL_BCM2712_GPIO_GET_SUMMARY, outSnap.bcmGioA);
    outSnap.hasRp1Eth  = QuerySimpleIoctl(RP1_ETH_SYMLINK_USER, IOCTL_RP1_ETH_GET_DIAG, outSnap.rp1Eth);
    outSnap.hasBth     = QuerySimpleIoctl(BCM2712_BTH_SYMLINK_USER, IOCTL_BCM2712_BTH_GET_DIAG, outSnap.bth);
    outSnap.hasWifiSdio= QuerySimpleIoctl(BRCMFMAC_FN1_SYMLINK_USER, IOCTL_BRCMFMAC_SDIO_GET_DIAG, outSnap.wifiSdio);
    outSnap.hasWifi    = QuerySimpleIoctl(BRCMFMAC_WIFI_SYMLINK_USER, IOCTL_BRCMFMAC_WIFI_GET_DIAG, outSnap.wifi);

    if (outSnap.hasBcmGioA) {
        // Activity LED is GIO_AON Pin 9 (active-low: bit 9 == 0 means LED ON)
        outSnap.actLedOn = ((outSnap.bcmGioA.Bank0Data & (1UL << kBcmGioAonPinActLed)) == 0UL);
    }

    outSnap.smbios = QueryLiveSmbiosIdentityCached();
    ResolveBoardIdentity(outSnap, QueryWindowsPhysicalMemoryMbCached());

    outSnap.fixedDiskFilterInstalled = CheckServiceInstalled(L"rasputwin_fixeddisk");
}

bool ReadRp1GpioPin(uint32_t pin, RP1_GPIO_PIN_STATE& outState, std::wstring& outErr) {
    RtlZeroMemory(&outState, sizeof(outState));
    if (pin >= RP1_GPIO_TOTAL_PINS) {
        outErr = L"GPIO pin index out of range.";
        return false;
    }

    HANDLE h = CreateFileW(
        RP1_GPIO_SYMLINK_USER,
        GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr,
        OPEN_EXISTING,
        0,
        nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        outErr = L"Cannot open \\\\.\\Rp1Gpio: " + FormatWin32Error(GetLastError());
        return false;
    }

    ULONG pinIn = pin;
    DWORD bytes = 0;
    BOOL ok = DeviceIoControl(
        h,
        IOCTL_RP1_GPIO_GET_PIN,
        &pinIn,
        sizeof(pinIn),
        &outState,
        sizeof(outState),
        &bytes,
        nullptr);
    DWORD err = GetLastError();
    CloseHandle(h);

    if (!ok || bytes < sizeof(outState)) {
        outErr = L"IOCTL_RP1_GPIO_GET_PIN failed: " + FormatWin32Error(err);
        return false;
    }
    return true;
}

bool WriteRp1HeaderGpioPin(const RP1_GPIO_PIN_CONFIG& cfg, std::wstring& outErr) {
    // Hard v0 safety guard: NEVER allow GUI writes to internal Bank 1/2 RP1 pins
    // (e.g. GPIO 32 Ethernet PHY reset, GPIO 45 Active Cooler fan PWM).
    if (cfg.Pin >= kRp1HeaderPinCount) {
        outErr = L"Safety block: Only 40-pin header GPIOs (0..27) can be modified.";
        return false;
    }

    HANDLE h = CreateFileW(
        RP1_GPIO_SYMLINK_USER,
        GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr,
        OPEN_EXISTING,
        0,
        nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        outErr = L"Cannot open \\\\.\\Rp1Gpio for write: " + FormatWin32Error(GetLastError());
        return false;
    }

    RP1_GPIO_PIN_CONFIG req = cfg;
    DWORD bytes = 0;
    BOOL ok = DeviceIoControl(h, IOCTL_RP1_GPIO_SET_PIN, &req, sizeof(req), nullptr, 0, &bytes, nullptr);
    DWORD err = GetLastError();
    CloseHandle(h);

    if (!ok) {
        outErr = L"IOCTL_RP1_GPIO_SET_PIN failed: " + FormatWin32Error(err);
        return false;
    }
    return true;
}

bool SetActivityLed(bool on, std::wstring& outErr) {
    HANDLE h = CreateFileW(
        BCM2712_GPIO_AON_SYMLINK_USER,
        GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr,
        OPEN_EXISTING,
        0,
        nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        outErr = L"Cannot open \\\\.\\Bcm2712GpioAon: " + FormatWin32Error(GetLastError());
        return false;
    }

    BCM2712_GPIO_PIN_REQ req = {};
    req.Pin      = kBcmGioAonPinActLed;
    req.IsOutput = 1UL;
    req.Level    = on ? 0UL : 1UL; // Active-low on Raspberry Pi 5

    DWORD bytes = 0;
    BOOL ok = DeviceIoControl(h, IOCTL_BCM2712_GPIO_SET_PIN, &req, sizeof(req), nullptr, 0, &bytes, nullptr);
    DWORD err = GetLastError();
    CloseHandle(h);

    if (!ok) {
        outErr = L"IOCTL_BCM2712_GPIO_SET_PIN (Activity LED) failed: " + FormatWin32Error(err);
        return false;
    }
    return true;
}

bool FindDeviceInstanceId(const wchar_t* hardwareIdSubstring, std::wstring& outInstanceId) {
    outInstanceId.clear();
    HDEVINFO devInfo = SetupDiGetClassDevsW(nullptr, nullptr, nullptr, DIGCF_ALLCLASSES | DIGCF_PRESENT);
    if (devInfo == INVALID_HANDLE_VALUE) {
        return false;
    }

    SP_DEVINFO_DATA devData = {};
    devData.cbSize = sizeof(devData);

    bool found = false;
    for (DWORD idx = 0; SetupDiEnumDeviceInfo(devInfo, idx, &devData); ++idx) {
        wchar_t instId[512] = {};
        if (!SetupDiGetDeviceInstanceIdW(devInfo, &devData, instId, 512, nullptr)) {
            continue;
        }
        if (ContainsCaseInsensitive(instId, hardwareIdSubstring)) {
            outInstanceId = instId;
            found = true;
            break;
        }

        // Also inspect SPDRP_HARDWAREID multi-sz in case instance ID uses another prefix
        wchar_t hwIds[1024] = {};
        DWORD regType = 0;
        if (SetupDiGetDeviceRegistryPropertyW(
                devInfo,
                &devData,
                SPDRP_HARDWAREID,
                &regType,
                reinterpret_cast<PBYTE>(hwIds),
                sizeof(hwIds) - sizeof(wchar_t),
                nullptr))
        {
            const wchar_t* p = hwIds;
            while (*p != L'\0') {
                if (ContainsCaseInsensitive(p, hardwareIdSubstring)) {
                    outInstanceId = instId;
                    found = true;
                    break;
                }
                p += wcslen(p) + 1;
            }
            if (found) {
                break;
            }
        }
    }

    SetupDiDestroyDeviceInfoList(devInfo);
    return found;
}

bool OpenDeviceManagerProperties(HWND parentHwnd, const wchar_t* hardwareIdSubstring, std::wstring& outErr) {
    std::wstring instanceId;
    if (!FindDeviceInstanceId(hardwareIdSubstring, instanceId)) {
        outErr = std::wstring(L"Device not found in Device Manager (") + hardwareIdSubstring + L").";
        return false;
    }

    HMODULE hDevMgr = LoadLibraryW(L"devmgr.dll");
    if (hDevMgr == nullptr) {
        outErr = L"Failed to load devmgr.dll: " + FormatWin32Error(GetLastError());
        return false;
    }

    auto pfnDevicePropertiesW = reinterpret_cast<PFN_DEVICE_PROPERTIES_W>(
        GetProcAddress(hDevMgr, "DevicePropertiesW"));
    if (pfnDevicePropertiesW == nullptr) {
        FreeLibrary(hDevMgr);
        outErr = L"devmgr.dll does not export DevicePropertiesW.";
        return false;
    }

    // Opens the exact native Windows Properties sheet (General / Advanced / Driver / Details / Events)
    pfnDevicePropertiesW(parentHwnd, nullptr, instanceId.c_str(), FALSE);
    FreeLibrary(hDevMgr);
    return true;
}

} // namespace rpw
