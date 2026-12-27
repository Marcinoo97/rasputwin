/*
 * RasPutWin Config - Live Driver Diagnostics, 40-Pin GPIO, Activity LED & Device Manager Deep-Link
 *
 * Copyright (c) 2026, RasPutWin Project.
 * SPDX-License-Identifier: BSD-2-Clause-Patent
 */

#include "cfg_common.h"

#include <setupapi.h>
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

} // namespace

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
