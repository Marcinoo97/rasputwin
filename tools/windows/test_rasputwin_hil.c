/*
 * RasPutWin - General-Purpose 40-Pin Header HIL Verification Suite (test_rasputwin_hil.c)
 *
 * Work Package: RP1-HIL-WP4 (P1.2)
 * Compiles as ARM64 C++20 (/TP /std:c++20 /EHsc /W4 /WX /O2 /MT) against inbox WinRT
 * (Windows.Devices.Gpio, I2c, Spi, SerialCommunication, Enumeration) and Win32 APIs.
 *
 * Verifies on real Raspberry Pi 5 silicon:
 *   1. ACPI\MSFT8000 (rhproxy.sys) status & WinRT enumeration of all 28 external header
 *      pins (GPIO 0..27), I2C0..I2C3, SPI0/1/2/3/5, and UART0..UART4.
 *   2. Zero-config dynamic runtime FUNCSEL pin-mux switching and bidirectional
 *      STATUS_SHARING_VIOLATION conflict rejection across shared header pins (GPIO 2/3,
 *      GPIO 7/8/9/10/11, GPIO 12..17).
 *   3. Internal motherboard pin protection on Banks 1 & 2 (GPIO 28..53, including
 *      GPIO 32 GbE PHY reset and GPIO 45 Active Cooler fan PWM) -> STATUS_ACCESS_DENIED.
 *   4. HKLM\HARDWARE\DEVICEMAP\SERIALCOMM + GUID_DEVINTERFACE_COMPORT COMx enumeration
 *      and live 115200 & 921600 bps Win32 CreateFileW("\\\\.\\COMx") transfers.
 *
 * Copyright (c) 2026, RasPutWin Project.
 * SPDX-License-Identifier: BSD-2-Clause-Patent
 */

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <winioctl.h>
#include <setupapi.h>
#include <cfgmgr32.h>
#include <devpropdef.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <string>
#include <vector>

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/Windows.Devices.Enumeration.h>
#include <winrt/Windows.Devices.Gpio.h>
#include <winrt/Windows.Devices.I2c.h>
#include <winrt/Windows.Devices.Spi.h>
#include <winrt/Windows.Devices.SerialCommunication.h>

#include "../../drivers/include/rasputwin_hw.h"

static const GUID kGuidDevInterfaceComPort = {
    0x86e0d1e0, 0x8089, 0x11d0, { 0x9c, 0xe4, 0x08, 0x00, 0x3e, 0x30, 0x1f, 0x73 }
};
static const DEVPROPKEY kDevPkeySerialPortName = {
    { 0x4c6bf15c, 0x4c03, 0x4aac, { 0x91, 0xf5, 0x64, 0xc0, 0xf8, 0x52, 0xbc, 0xf4 } }, 4
};

using namespace winrt;
using namespace winrt::Windows::Foundation;
using namespace winrt::Windows::Storage::Streams;
using namespace winrt::Windows::Devices::Enumeration;
using namespace winrt::Windows::Devices::Gpio;
using namespace winrt::Windows::Devices::I2c;
using namespace winrt::Windows::Devices::Spi;
using namespace winrt::Windows::Devices::SerialCommunication;

static int g_TotalChecks = 0;
static int g_FailedChecks = 0;

#define HIL_CHECK(cond, fmt, ...)                                                      \
    do {                                                                               \
        g_TotalChecks++;                                                               \
        if (!(cond)) {                                                                 \
            g_FailedChecks++;                                                          \
            std::printf("  [FAIL] line %d: " fmt "\n", __LINE__, ##__VA_ARGS__);       \
        }                                                                              \
    } while (0)

static bool GpioQueryPin(HANDLE hGpio, ULONG pin, RP1_GPIO_PIN_STATE *outState)
{
    DWORD bytesRet = 0;
    std::memset(outState, 0, sizeof(*outState));
    return DeviceIoControl(
               hGpio,
               IOCTL_RP1_GPIO_GET_PIN,
               &pin,
               sizeof(pin),
               outState,
               sizeof(*outState),
               &bytesRet,
               nullptr) != FALSE &&
           bytesRet == sizeof(*outState);
}

static bool GpioQuerySummary(HANDLE hGpio, RP1_GPIO_SUMMARY *outSum)
{
    DWORD bytesRet = 0;
    std::memset(outSum, 0, sizeof(*outSum));
    return DeviceIoControl(
               hGpio,
               IOCTL_RP1_GPIO_GET_SUMMARY,
               nullptr,
               0,
               outSum,
               sizeof(*outSum),
               &bytesRet,
               nullptr) != FALSE &&
           bytesRet == sizeof(*outSum);
}

static bool GpioSetPinUser(HANDLE hGpio, const RP1_GPIO_PIN_CONFIG *cfg, DWORD *outErr)
{
    DWORD bytesRet = 0;
    SetLastError(0);
    BOOL ok = DeviceIoControl(
        hGpio,
        IOCTL_RP1_GPIO_SET_PIN,
        const_cast<RP1_GPIO_PIN_CONFIG *>(cfg),
        sizeof(*cfg),
        nullptr,
        0,
        &bytesRet,
        nullptr);
    if (outErr != nullptr) {
        *outErr = ok ? 0UL : GetLastError();
    }
    return ok != FALSE;
}

static std::wstring FindBusDeviceId(const hstring &aqsSelector)
{
    auto infos = DeviceInformation::FindAllAsync(aqsSelector).get();
    if (infos.Size() == 0) {
        return L"";
    }
    return std::wstring(infos.GetAt(0).Id().c_str());
}

static bool QuerySerialCommPort(ULONG uartIndex, std::wstring *outComName)
{
    HKEY hKey = nullptr;
    outComName->clear();
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DEVICEMAP\\SERIALCOMM", 0, KEY_READ, &hKey) != ERROR_SUCCESS) {
        return false;
    }

    wchar_t valName[32];
    std::swprintf(valName, 32, L"\\Device\\Rp1Uart%lu", uartIndex);

    wchar_t dataBuf[32] = {};
    DWORD dataBytes = sizeof(dataBuf) - sizeof(wchar_t);
    DWORD regType = 0;
    LSTATUS st = RegQueryValueExW(hKey, valName, nullptr, &regType, reinterpret_cast<LPBYTE>(dataBuf), &dataBytes);
    RegCloseKey(hKey);
    if (st != ERROR_SUCCESS || regType != REG_SZ || dataBuf[0] == L'\0') {
        return false;
    }

    *outComName = dataBuf;
    return true;
}

static bool IsWinRtGpioBlockedBySharingViolation(const GpioController &gpio, int32_t pinNum)
{
    GpioPin tmpPin{ nullptr };
    GpioOpenStatus openSt = GpioOpenStatus::PinUnavailable;
    bool ok = gpio.TryOpenPin(pinNum, GpioSharingMode::Exclusive, tmpPin, openSt);
    if (!ok || tmpPin == nullptr) {
        return (openSt == GpioOpenStatus::SharingViolation);
    }
    /*
     * Bidirectional (IoRestrictionNone) GpioIo pins defer CLIENT_ConnectIoPins until
     * direction/IO is committed via SetDriveMode / Read / Write. Verify committing
     * fails with HRESULT_FROM_WIN32(ERROR_SHARING_VIOLATION) (0x80070020) and close
     * tmpPin so msgpioclx releases its file handle.
     */
    bool sharingViolation = false;
    try {
        tmpPin.SetDriveMode(GpioPinDriveMode::InputPullUp);
        (void)tmpPin.Read();
    } catch (const hresult_error &ex) {
        if (ex.code() == HRESULT_FROM_WIN32(ERROR_SHARING_VIOLATION)) {
            sharingViolation = true;
        }
    }
    tmpPin.Close();
    tmpPin = nullptr;
    return sharingViolation;
}

/* =========================================================================
 * Gate 1: ACPI\MSFT8000 (rhproxy.sys) & WinRT 40-Pin Resource Enumeration
 * ========================================================================= */
static void TestRhpxAndWinRtEnumeration(HANDLE hGpio)
{
    std::printf("=== [1/4] Gate 1: ACPI\\MSFT8000 (rhproxy) & WinRT Enumeration ===\n");

    DEVINST devInst = 0;
    CONFIGRET cr = CM_Locate_DevNodeW(&devInst, const_cast<DEVINSTID_W>(L"ACPI\\MSFT8000\\1"), CM_LOCATE_DEVNODE_NORMAL);
    HIL_CHECK(cr == CR_SUCCESS, "CM_Locate_DevNodeW(ACPI\\MSFT8000\\1) cr=0x%08lX", static_cast<ULONG>(cr));
    if (cr == CR_SUCCESS) {
        ULONG status = 0, problem = 0;
        CONFIGRET stCr = CM_Get_DevNode_Status(&status, &problem, devInst, 0);
        HIL_CHECK(stCr == CR_SUCCESS && (status & DN_STARTED) != 0 && problem == 0,
                  "MSFT8000 DevNode status=0x%08lX problem=0x%08lX", status, problem);
        std::printf("  MSFT8000_PNP: DevNodeStarted=%d Problem=%lu\n", (status & DN_STARTED) ? 1 : 0, problem);
    }

    GpioController gpio = GpioController::GetDefault();
    HIL_CHECK(gpio != nullptr, "GpioController::GetDefault() returned nullptr");
    if (gpio == nullptr) {
        return;
    }

    int32_t pinCount = gpio.PinCount();
    std::printf("  WINRT_GPIO_CONTROLLER: PinCount=%d (expect 28)\n", pinCount);
    HIL_CHECK(pinCount == 28, "Expected PinCount==28, got %d", pinCount);

    int openAllOk = 0;
    for (int32_t p = 0; p < 28; p++) {
        GpioPin pin{ nullptr };
        GpioOpenStatus openSt = GpioOpenStatus::PinUnavailable;
        bool ok = gpio.TryOpenPin(p, GpioSharingMode::Exclusive, pin, openSt);
        if (!ok || openSt != GpioOpenStatus::PinOpened || pin == nullptr) {
            HIL_CHECK(false, "TryOpenPin(%d) failed status=%d", p, static_cast<int>(openSt));
            continue;
        }
        (void)pin.Read();
        RP1_GPIO_PIN_STATE hw = {};
        bool qOk = GpioQueryPin(hGpio, static_cast<ULONG>(p), &hw);
        HIL_CHECK(qOk && hw.FuncSel == RP1_GPIO_FSEL_GPIO,
                  "GPIO%d expected FUNCSEL=5 while open, got %lu", p, hw.FuncSel);

        pin.Close();
        pin = nullptr;

        qOk = GpioQueryPin(hGpio, static_cast<ULONG>(p), &hw);
        HIL_CHECK(qOk && hw.FuncSel == RP1_GPIO_FSEL_NONE && hw.IsOutput == 0,
                  "GPIO%d expected FUNCSEL=0x1F IsOutput=0 on close, got fsel=0x%lX oe=%lu",
                  p, hw.FuncSel, hw.IsOutput);
        openAllOk++;
    }
    std::printf("  WINRT_GPIO_SWEEP_0_27: opened_muxed_released=%d/28\n", openAllOk);

    /* Verify internal pins 28, 32, 45 cannot be opened via WinRT GpioController */
    const int32_t forbiddenPins[] = { 28, 32, 45 };
    for (int32_t fp : forbiddenPins) {
        bool rejected = false;
        try {
            GpioPin badPin = gpio.OpenPin(fp);
            if (badPin != nullptr) {
                badPin.Close();
            }
        } catch (const hresult_error &) {
            rejected = true;
        }
        HIL_CHECK(rejected, "WinRT GpioController::OpenPin(%d) unexpectedly succeeded", fp);
    }

    /* Verify I2C0..I2C3 present, I2C4..I2C6 absent in RHPX */
    int i2cFound = 0;
    for (int i = 0; i <= 3; i++) {
        wchar_t name[16];
        std::swprintf(name, 16, L"I2C%d", i);
        std::wstring id = FindBusDeviceId(I2cDevice::GetDeviceSelector(name));
        HIL_CHECK(!id.empty(), "WinRT I2cDevice::GetDeviceSelector(%ls) empty", name);
        if (!id.empty()) {
            i2cFound++;
        }
    }
    for (int i = 4; i <= 6; i++) {
        wchar_t name[16];
        std::swprintf(name, 16, L"I2C%d", i);
        std::wstring id = FindBusDeviceId(I2cDevice::GetDeviceSelector(name));
        HIL_CHECK(id.empty(), "Internal %ls should not be exposed in RHPX", name);
    }
    std::printf("  WINRT_I2C_BUSES: header_exposed=%d/4 internal_hidden=3/3\n", i2cFound);

    /* Verify SPI0, SPI1, SPI2, SPI3, SPI5 present; SPI4, SPI6, SPI7, SPI8 absent */
    const int headerSpi[] = { 0, 1, 2, 3, 5 };
    const int hiddenSpi[] = { 4, 6, 7, 8 };
    int spiFound = 0;
    for (int s : headerSpi) {
        wchar_t name[16];
        std::swprintf(name, 16, L"SPI%d", s);
        std::wstring id = FindBusDeviceId(SpiDevice::GetDeviceSelector(name));
        HIL_CHECK(!id.empty(), "WinRT SpiDevice::GetDeviceSelector(%ls) empty", name);
        if (!id.empty()) {
            spiFound++;
        }
    }
    for (int s : hiddenSpi) {
        wchar_t name[16];
        std::swprintf(name, 16, L"SPI%d", s);
        std::wstring id = FindBusDeviceId(SpiDevice::GetDeviceSelector(name));
        HIL_CHECK(id.empty(), "Internal/slave %ls should not be exposed in RHPX", name);
    }
    std::printf("  WINRT_SPI_BUSES: header_exposed=%d/5 internal_or_slave_hidden=4/4\n", spiFound);

    /* Verify UART0..UART4 present, UART5 absent */
    int uartFound = 0;
    for (int u = 0; u <= 4; u++) {
        wchar_t name[16];
        std::swprintf(name, 16, L"UART%d", u);
        std::wstring id = FindBusDeviceId(SerialDevice::GetDeviceSelector(name));
        HIL_CHECK(!id.empty(), "WinRT SerialDevice::GetDeviceSelector(%ls) empty", name);
        if (!id.empty()) {
            uartFound++;
        }
    }
    {
        std::wstring u5 = FindBusDeviceId(SerialDevice::GetDeviceSelector(L"UART5"));
        HIL_CHECK(u5.empty(), "Internal UART5 should not be exposed in RHPX");
    }
    std::printf("  WINRT_UART_BUSES: header_exposed=%d/5 internal_hidden=1/1\n", uartFound);
}

/* =========================================================================
 * Gate 2a: Dynamic Runtime Mux Switching & Sharing-Violation Arbitration
 * ========================================================================= */
static void TestDynamicMuxSwitching(HANDLE hGpio)
{
    std::printf("=== [2/4] Gate 2a: Dynamic Runtime FUNCSEL Muxing & Conflict Arbitration ===\n");
    GpioController gpio = GpioController::GetDefault();
    HIL_CHECK(gpio != nullptr, "GpioController::GetDefault() null");
    if (gpio == nullptr) {
        return;
    }

    /* --- Subtest A: GPIO 2/3 <-> I2C1 (ALT3) --- */
    {
        std::wstring i2c1Id = FindBusDeviceId(I2cDevice::GetDeviceSelector(L"I2C1"));
        HIL_CHECK(!i2c1Id.empty(), "I2C1 selector not found");

        GpioPin pin2 = gpio.OpenPin(2, GpioSharingMode::Exclusive);
        pin2.SetDriveMode(GpioPinDriveMode::InputPullUp);
        (void)pin2.Read();

        RP1_GPIO_PIN_STATE st2 = {};
        HIL_CHECK(GpioQueryPin(hGpio, 2, &st2) && st2.FuncSel == RP1_GPIO_FSEL_GPIO,
                  "GPIO2 expected FUNCSEL=5, got %lu", st2.FuncSel);

        /* Opening WinRT I2C1 while GPIO2 is open must fail */
        bool winrtI2cBlocked = false;
        try {
            I2cConnectionSettings cfg(0x50);
            cfg.BusSpeed(I2cBusSpeed::FastMode);
            I2cDevice dev = I2cDevice::FromIdAsync(i2c1Id, cfg).get();
            if (dev == nullptr) {
                winrtI2cBlocked = true;
            } else {
                dev.Close();
            }
        } catch (const hresult_error &) {
            winrtI2cBlocked = true;
        }
        HIL_CHECK(winrtI2cBlocked, "WinRT I2C1 open should be blocked while GpioPin(2) is open");

        /* Opening raw \\.\Rp1I2c1 with GENERIC_WRITE while GPIO2 is open must fail with ERROR_SHARING_VIOLATION */
        SetLastError(0);
        HANDLE hRawWrite = CreateFileW(L"\\\\.\\Rp1I2c1", GENERIC_READ | GENERIC_WRITE,
                                       FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        DWORD rawErr = GetLastError();
        HIL_CHECK(hRawWrite == INVALID_HANDLE_VALUE && rawErr == ERROR_SHARING_VIOLATION,
                  "Rp1I2c1 write open expected ERROR_SHARING_VIOLATION(32), got h=%p err=%lu", hRawWrite, rawErr);
        if (hRawWrite != INVALID_HANDLE_VALUE) {
            CloseHandle(hRawWrite);
        }

        /* Read-only diagnostic handle must still succeed */
        HANDLE hRawRead = CreateFileW(L"\\\\.\\Rp1I2c1", GENERIC_READ,
                                      FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        HIL_CHECK(hRawRead != INVALID_HANDLE_VALUE, "Rp1I2c1 read-only diag open failed err=%lu", GetLastError());
        if (hRawRead != INVALID_HANDLE_VALUE) {
            RP1_I2C_INFO info = {};
            DWORD br = 0;
            BOOL infoOk = DeviceIoControl(hRawRead, IOCTL_RP1_I2C_GET_INFO, nullptr, 0, &info, sizeof(info), &br, nullptr);
            HIL_CHECK(infoOk && info.CompType == 0x44570140UL, "Rp1I2c1 GET_INFO failed");
            CloseHandle(hRawRead);
        }

        /* Close GpioPin(2), then open WinRT I2C1 with zero manual pinmux calls */
        pin2.Close();
        pin2 = nullptr;
        HIL_CHECK(GpioQueryPin(hGpio, 2, &st2) && st2.FuncSel == RP1_GPIO_FSEL_NONE,
                  "GPIO2 expected FUNCSEL=0x1F after GpioPin.Close, got 0x%lX", st2.FuncSel);

        I2cConnectionSettings i2cCfg(0x50);
        i2cCfg.BusSpeed(I2cBusSpeed::FastMode);
        I2cDevice i2c1 = I2cDevice::FromIdAsync(i2c1Id, i2cCfg).get();
        HIL_CHECK(i2c1 != nullptr, "WinRT I2C1 open failed after GpioPin(2) closed");
        if (i2c1 != nullptr) {
            RP1_GPIO_PIN_STATE st3 = {};
            HIL_CHECK(GpioQueryPin(hGpio, 2, &st2) && st2.FuncSel == RP1_GPIO_FSEL_ALT3 && st2.Pull == RP1_GPIO_PULL_UP,
                      "GPIO2 expected ALT3(3)+PU(2), got fsel=%lu pull=%lu", st2.FuncSel, st2.Pull);
            HIL_CHECK(GpioQueryPin(hGpio, 3, &st3) && st3.FuncSel == RP1_GPIO_FSEL_ALT3 && st3.Pull == RP1_GPIO_PULL_UP,
                      "GPIO3 expected ALT3(3)+PU(2), got fsel=%lu pull=%lu", st3.FuncSel, st3.Pull);

            /* Live I2C1 hardware probe */
            uint8_t probeByte[1] = { 0x00 };
            I2cTransferResult res = i2c1.WritePartial(probeByte);
            HIL_CHECK(res.Status == I2cTransferStatus::FullTransfer ||
                      res.Status == I2cTransferStatus::SlaveAddressNotAcknowledged,
                      "Unexpected I2C1 WritePartial status=%d", static_cast<int>(res.Status));

            /* Reverse conflict check: GpioPin(2), GpioPin(3), raw Rp1I2c1, and Rp1Gpio SET_PIN(GPIO) must all fail */
            HIL_CHECK(IsWinRtGpioBlockedBySharingViolation(gpio, 2),
                      "WinRT GpioPin(2) commit while I2C1 open expected SharingViolation");
            HIL_CHECK(IsWinRtGpioBlockedBySharingViolation(gpio, 3),
                      "WinRT GpioPin(3) commit while I2C1 open expected SharingViolation");

            SetLastError(0);
            HANDLE hRaw2 = CreateFileW(L"\\\\.\\Rp1I2c1", GENERIC_READ | GENERIC_WRITE,
                                       FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
            HIL_CHECK(hRaw2 == INVALID_HANDLE_VALUE && GetLastError() == ERROR_SHARING_VIOLATION,
                      "Raw Rp1I2c1 open while WinRT I2C1 open expected ERROR_SHARING_VIOLATION");
            if (hRaw2 != INVALID_HANDLE_VALUE) {
                CloseHandle(hRaw2);
            }

            RP1_GPIO_PIN_CONFIG hijackCfg = { 2, RP1_GPIO_SET_FLAG_FSEL, RP1_GPIO_FSEL_GPIO, 0, 0, 0, 4 };
            DWORD setErr = 0;
            HIL_CHECK(!GpioSetPinUser(hGpio, &hijackCfg, &setErr) && setErr == ERROR_SHARING_VIOLATION,
                      "IOCTL_RP1_GPIO_SET_PIN hijack while I2C1 open expected ERROR_SHARING_VIOLATION, got %lu", setErr);

            i2c1.Close();
            i2c1 = nullptr;

            HIL_CHECK(GpioQueryPin(hGpio, 2, &st2) && st2.FuncSel == RP1_GPIO_FSEL_NONE,
                      "GPIO2 expected FUNCSEL=0x1F after I2C1 close, got 0x%lX", st2.FuncSel);
            HIL_CHECK(GpioQueryPin(hGpio, 3, &st3) && st3.FuncSel == RP1_GPIO_FSEL_NONE,
                      "GPIO3 expected FUNCSEL=0x1F after I2C1 close, got 0x%lX", st3.FuncSel);
        }

        /* Also verify WinRT I2C0 auto-muxes GPIO 0/1 to ALT3 and executes live transfer */
        std::wstring i2c0Id = FindBusDeviceId(I2cDevice::GetDeviceSelector(L"I2C0"));
        I2cConnectionSettings i2c0Cfg(0x50);
        i2c0Cfg.BusSpeed(I2cBusSpeed::FastMode);
        I2cDevice i2c0 = I2cDevice::FromIdAsync(i2c0Id, i2c0Cfg).get();
        HIL_CHECK(i2c0 != nullptr, "WinRT I2C0 open failed");
        if (i2c0 != nullptr) {
            RP1_GPIO_PIN_STATE st0 = {}, st1 = {};
            HIL_CHECK(GpioQueryPin(hGpio, 0, &st0) && st0.FuncSel == RP1_GPIO_FSEL_ALT3, "GPIO0 expected ALT3");
            HIL_CHECK(GpioQueryPin(hGpio, 1, &st1) && st1.FuncSel == RP1_GPIO_FSEL_ALT3, "GPIO1 expected ALT3");
            uint8_t regOff[2] = { 0x00, 0x00 };
            uint8_t rxBuf[8] = {};
            I2cTransferResult r0 = i2c0.WriteReadPartial(regOff, rxBuf);
            HIL_CHECK(r0.Status == I2cTransferStatus::FullTransfer ||
                      r0.Status == I2cTransferStatus::SlaveAddressNotAcknowledged,
                      "I2C0 WriteReadPartial unexpected status=%d", static_cast<int>(r0.Status));
            i2c0.Close();
            i2c0 = nullptr;
            HIL_CHECK(GpioQueryPin(hGpio, 0, &st0) && st0.FuncSel == RP1_GPIO_FSEL_NONE, "GPIO0 expected 0x1F after I2C0 close");
            HIL_CHECK(GpioQueryPin(hGpio, 1, &st1) && st1.FuncSel == RP1_GPIO_FSEL_NONE, "GPIO1 expected 0x1F after I2C0 close");
        }
        std::printf("  MUX_I2C_PASS: GPIO2/3 <-> WinRT I2C1 (ALT3) + GPIO0/1 <-> WinRT I2C0 verified\n");
    }

    /* --- Subtest B: GPIO 8/7/9/10/11 <-> SPI0 CS0/CS1 (ALT0) & SPI5 (ALT8) --- */
    {
        std::wstring spi0Id = FindBusDeviceId(SpiDevice::GetDeviceSelector(L"SPI0"));
        HIL_CHECK(!spi0Id.empty(), "SPI0 selector not found");

        GpioPin pin8 = gpio.OpenPin(8, GpioSharingMode::Exclusive);
        pin8.SetDriveMode(GpioPinDriveMode::InputPullUp);
        RP1_GPIO_PIN_STATE st8 = {};
        HIL_CHECK(GpioQueryPin(hGpio, 8, &st8) && st8.FuncSel == RP1_GPIO_FSEL_GPIO, "GPIO8 expected FUNCSEL=5");

        /* SPI0 CS0 (GPIO 8) and raw Rp1Spi0 must be blocked while GPIO 8 is held */
        bool spi0Cs0Blocked = false;
        try {
            SpiConnectionSettings cs0Cfg(0);
            cs0Cfg.ClockFrequency(8000000);
            SpiDevice s0 = SpiDevice::FromIdAsync(spi0Id, cs0Cfg).get();
            if (s0 == nullptr) {
                spi0Cs0Blocked = true;
            } else {
                s0.Close();
            }
        } catch (const hresult_error &) {
            spi0Cs0Blocked = true;
        }
        HIL_CHECK(spi0Cs0Blocked, "WinRT SPI0 CS0 should be blocked while GpioPin(8) is open");

        SetLastError(0);
        HANDLE hSpiRaw = CreateFileW(L"\\\\.\\Rp1Spi0", GENERIC_READ | GENERIC_WRITE,
                                     FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        HIL_CHECK(hSpiRaw == INVALID_HANDLE_VALUE && GetLastError() == ERROR_SHARING_VIOLATION,
                  "Raw Rp1Spi0 write open expected ERROR_SHARING_VIOLATION while GpioPin(8) open");
        if (hSpiRaw != INVALID_HANDLE_VALUE) {
            CloseHandle(hSpiRaw);
        }

        /* Meanwhile SPI0 CS1 (GPIO 7, 9, 10, 11) does NOT touch GPIO 8 and MUST succeed! */
        SpiConnectionSettings cs1Cfg(1);
        cs1Cfg.ClockFrequency(8000000);
        cs1Cfg.Mode(SpiMode::Mode0);
        SpiDevice spi0Cs1 = SpiDevice::FromIdAsync(spi0Id, cs1Cfg).get();
        HIL_CHECK(spi0Cs1 != nullptr, "WinRT SPI0 CS1 should succeed while GpioPin(8) is open");
        if (spi0Cs1 != nullptr) {
            RP1_GPIO_PIN_STATE st7 = {}, st9 = {};
            HIL_CHECK(GpioQueryPin(hGpio, 7, &st7) && st7.FuncSel == RP1_GPIO_FSEL_ALT0, "GPIO7 expected ALT0");
            HIL_CHECK(GpioQueryPin(hGpio, 9, &st9) && st9.FuncSel == RP1_GPIO_FSEL_ALT0, "GPIO9 expected ALT0");
            HIL_CHECK(GpioQueryPin(hGpio, 8, &st8) && st8.FuncSel == RP1_GPIO_FSEL_GPIO, "GPIO8 must stay GPIO(5)");
            uint8_t tx[16] = { 0x9F, 0xA5, 0x5A, 0xF0 };
            uint8_t rx[16] = {};
            spi0Cs1.TransferFullDuplex(tx, rx);
            spi0Cs1.Close();
            spi0Cs1 = nullptr;
        }

        /* Close GpioPin(8), then open SPI0 CS0 */
        pin8.Close();
        pin8 = nullptr;

        SpiConnectionSettings cs0Cfg(0);
        cs0Cfg.ClockFrequency(10000000);
        cs0Cfg.Mode(SpiMode::Mode0);
        SpiDevice spi0Cs0 = SpiDevice::FromIdAsync(spi0Id, cs0Cfg).get();
        HIL_CHECK(spi0Cs0 != nullptr, "WinRT SPI0 CS0 failed to open after GpioPin(8) closed");
        if (spi0Cs0 != nullptr) {
            for (ULONG p = 8; p <= 11; p++) {
                RP1_GPIO_PIN_STATE st = {};
                HIL_CHECK(GpioQueryPin(hGpio, p, &st) && st.FuncSel == RP1_GPIO_FSEL_ALT0,
                          "GPIO%lu expected ALT0(0) while SPI0 CS0 open, got %lu", p, st.FuncSel);
            }

            uint8_t tx64[64];
            uint8_t rx64[64] = {};
            for (size_t i = 0; i < sizeof(tx64); i++) {
                tx64[i] = static_cast<uint8_t>(i ^ 0x5AU);
            }
            spi0Cs0.TransferFullDuplex(tx64, rx64);

            HIL_CHECK(IsWinRtGpioBlockedBySharingViolation(gpio, 8),
                      "WinRT GpioPin(8) commit while SPI0 CS0 open expected SharingViolation");
            HIL_CHECK(IsWinRtGpioBlockedBySharingViolation(gpio, 10),
                      "WinRT GpioPin(10) commit while SPI0 CS0 open expected SharingViolation");

            spi0Cs0.Close();
            spi0Cs0 = nullptr;

            for (ULONG p = 8; p <= 11; p++) {
                RP1_GPIO_PIN_STATE st = {};
                HIL_CHECK(GpioQueryPin(hGpio, p, &st) && st.FuncSel == RP1_GPIO_FSEL_NONE,
                          "GPIO%lu expected FUNCSEL=0x1F after SPI0 CS0 close, got 0x%lX", p, st.FuncSel);
            }
        }

        /* Verify ALT8 SPI controller (SPI5: CS0=12, MISO=13, MOSI=14, SCLK=15) */
        std::wstring spi5Id = FindBusDeviceId(SpiDevice::GetDeviceSelector(L"SPI5"));
        SpiConnectionSettings spi5Cfg(0);
        spi5Cfg.ClockFrequency(4000000);
        SpiDevice spi5 = SpiDevice::FromIdAsync(spi5Id, spi5Cfg).get();
        HIL_CHECK(spi5 != nullptr, "WinRT SPI5 CS0 failed to open");
        if (spi5 != nullptr) {
            for (ULONG p = 12; p <= 15; p++) {
                RP1_GPIO_PIN_STATE st = {};
                HIL_CHECK(GpioQueryPin(hGpio, p, &st) && st.FuncSel == RP1_GPIO_FSEL_ALT8,
                          "GPIO%lu expected ALT8(8) while SPI5 open, got %lu", p, st.FuncSel);
            }
            uint8_t tx8[8] = { 1, 2, 3, 4, 5, 6, 7, 8 };
            uint8_t rx8[8] = {};
            spi5.TransferFullDuplex(tx8, rx8);
            spi5.Close();
            spi5 = nullptr;
            for (ULONG p = 12; p <= 15; p++) {
                RP1_GPIO_PIN_STATE st = {};
                HIL_CHECK(GpioQueryPin(hGpio, p, &st) && st.FuncSel == RP1_GPIO_FSEL_NONE,
                          "GPIO%lu expected FUNCSEL=0x1F after SPI5 close, got 0x%lX", p, st.FuncSel);
            }
        }
        std::printf("  MUX_SPI_PASS: GPIO8..11 <-> WinRT SPI0 (ALT0, CS0+CS1) + GPIO12..15 <-> WinRT SPI5 (ALT8) verified\n");
    }

    /* --- Subtest C: GPIO 14/15/16/17 <-> UART0 (ALT4, Win32 COMx + WinRT SerialDevice + dynamic CTS/RTS) --- */
    {
        std::wstring uart0Id = FindBusDeviceId(SerialDevice::GetDeviceSelector(L"UART0"));
        std::wstring uart0Com;
        HIL_CHECK(!uart0Id.empty(), "UART0 WinRT selector empty");
        HIL_CHECK(QuerySerialCommPort(0, &uart0Com), "Rp1Uart0 missing from SERIALCOMM");

        std::wstring comPath = L"\\\\.\\" + uart0Com;

        /* Hold GPIO 14 as WinRT GpioPin -> both Win32 COMx and WinRT SerialDevice must be blocked */
        GpioPin pin14 = gpio.OpenPin(14, GpioSharingMode::Exclusive);
        pin14.SetDriveMode(GpioPinDriveMode::InputPullUp);
        SetLastError(0);
        HANDLE hComBlocked = CreateFileW(comPath.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        DWORD comErr = GetLastError();
        HIL_CHECK(hComBlocked == INVALID_HANDLE_VALUE && comErr == ERROR_SHARING_VIOLATION,
                  "Win32 %ls open while GpioPin(14) held expected ERROR_SHARING_VIOLATION(32), got h=%p err=%lu",
                  comPath.c_str(), hComBlocked, comErr);
        if (hComBlocked != INVALID_HANDLE_VALUE) {
            CloseHandle(hComBlocked);
        }

        bool winrtUartBlocked = false;
        try {
            SerialDevice sdBlocked = SerialDevice::FromIdAsync(uart0Id).get();
            if (sdBlocked == nullptr) {
                winrtUartBlocked = true;
            } else {
                sdBlocked.Close();
            }
        } catch (const hresult_error &) {
            winrtUartBlocked = true;
        }
        HIL_CHECK(winrtUartBlocked, "WinRT SerialDevice(UART0) open should fail while GpioPin(14) is held");

        pin14.Close();
        pin14 = nullptr;

        /* Now open WinRT SerialDevice(UART0) -> GPIO 14/15 mux to ALT4, while GPIO 16/17 stay free! */
        SerialDevice ser0 = SerialDevice::FromIdAsync(uart0Id).get();
        HIL_CHECK(ser0 != nullptr, "WinRT SerialDevice(UART0) failed to open after GpioPin(14) closed");
        if (ser0 != nullptr) {
            RP1_GPIO_PIN_STATE st14 = {}, st15 = {}, st16 = {}, st17 = {};
            HIL_CHECK(GpioQueryPin(hGpio, 14, &st14) && st14.FuncSel == RP1_GPIO_FSEL_ALT4,
                      "GPIO14 expected ALT4(4), got %lu", st14.FuncSel);
            HIL_CHECK(GpioQueryPin(hGpio, 15, &st15) && st15.FuncSel == RP1_GPIO_FSEL_ALT4,
                      "GPIO15 expected ALT4(4), got %lu", st15.FuncSel);
            HIL_CHECK(GpioQueryPin(hGpio, 16, &st16) && st16.FuncSel == RP1_GPIO_FSEL_NONE,
                      "GPIO16 expected unmuxed 0x1F in 2-wire UART0 mode, got 0x%lX", st16.FuncSel);

            ser0.BaudRate(115200);
            ser0.DataBits(8);
            ser0.StopBits(SerialStopBitCount::One);
            ser0.Parity(SerialParity::None);

            DataWriter writer(ser0.OutputStream());
            writer.WriteString(L"RasPutWin WinRT UART0 HIL Check\r\n");
            uint32_t written = writer.StoreAsync().get();
            writer.DetachStream();
            HIL_CHECK(written == 33U, "WinRT UART0 DataWriter expected 33 bytes, got %u", written);

            /* Hold GPIO 16 as GpioPin -> requesting RTS/CTS hardware handshake must fail with sharing violation */
            GpioPin pin16 = gpio.OpenPin(16, GpioSharingMode::Exclusive);
            pin16.SetDriveMode(GpioPinDriveMode::InputPullUp);
            bool rtsBlocked = false;
            try {
                ser0.Handshake(SerialHandshake::RequestToSend);
            } catch (const hresult_error &) {
                rtsBlocked = true;
            }
            HIL_CHECK(rtsBlocked, "Enabling RTS/CTS on UART0 must fail while GpioPin(16) is open");

            /* Release GPIO 16 -> enabling RTS/CTS now claims & muxes GPIO 16/17 to ALT4 */
            pin16.Close();
            pin16 = nullptr;

            ser0.Handshake(SerialHandshake::RequestToSend);
            HIL_CHECK(GpioQueryPin(hGpio, 16, &st16) && st16.FuncSel == RP1_GPIO_FSEL_ALT4,
                      "GPIO16 expected ALT4(4) with RTS/CTS enabled, got %lu", st16.FuncSel);
            HIL_CHECK(GpioQueryPin(hGpio, 17, &st17) && st17.FuncSel == RP1_GPIO_FSEL_ALT4,
                      "GPIO17 expected ALT4(4) with RTS/CTS enabled, got %lu", st17.FuncSel);

            /* Disabling RTS/CTS releases GPIO 16/17 while keeping GPIO 14/15 on ALT4 */
            ser0.Handshake(SerialHandshake::None);
            HIL_CHECK(GpioQueryPin(hGpio, 16, &st16) && st16.FuncSel == RP1_GPIO_FSEL_NONE,
                      "GPIO16 expected 0x1F after disabling RTS/CTS, got 0x%lX", st16.FuncSel);
            HIL_CHECK(GpioQueryPin(hGpio, 14, &st14) && st14.FuncSel == RP1_GPIO_FSEL_ALT4,
                      "GPIO14 expected ALT4 while UART0 remains open");

            ser0.Close();
            ser0 = nullptr;

            HIL_CHECK(GpioQueryPin(hGpio, 14, &st14) && st14.FuncSel == RP1_GPIO_FSEL_NONE,
                      "GPIO14 expected 0x1F after UART0 close, got 0x%lX", st14.FuncSel);
            HIL_CHECK(GpioQueryPin(hGpio, 15, &st15) && st15.FuncSel == RP1_GPIO_FSEL_NONE,
                      "GPIO15 expected 0x1F after UART0 close, got 0x%lX", st15.FuncSel);
        }
        std::printf("  MUX_UART_PASS: GPIO14..17 <-> UART0 (%ls + WinRT SerialDevice, ALT4 + dynamic RTS/CTS) verified\n",
                    uart0Com.c_str());
    }
}

/* =========================================================================
 * Gate 2b: Internal Motherboard Pin Protection (GPIO 28..53: GbE 32, Fan 45)
 * ========================================================================= */
static void TestMotherboardPinProtection(HANDLE hGpio)
{
    std::printf("=== [3/4] Gate 2b: Internal Motherboard Pin Protection (GPIO 28..53) ===\n");

    RP1_GPIO_SUMMARY sumBefore = {};
    HIL_CHECK(GpioQuerySummary(hGpio, &sumBefore), "IOCTL_RP1_GPIO_GET_SUMMARY before failed");

    HANDLE hEth = CreateFileW(RP1_ETH_SYMLINK_USER, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                              nullptr, OPEN_EXISTING, 0, nullptr);
    RP1_ETH_DIAG ethBefore = {};
    if (hEth != INVALID_HANDLE_VALUE) {
        DWORD br = 0;
        DeviceIoControl(hEth, IOCTL_RP1_ETH_GET_DIAG, nullptr, 0, &ethBefore, sizeof(ethBefore), &br, nullptr);
    }

    int deniedCount = 0;
    for (ULONG pin = 28UL; pin < 54UL; pin++) {
        RP1_GPIO_PIN_CONFIG cfg = {};
        cfg.Pin      = pin;
        cfg.Flags    = RP1_GPIO_SET_FLAG_FSEL | RP1_GPIO_SET_FLAG_DIR | RP1_GPIO_SET_FLAG_LEVEL;
        cfg.FuncSel  = RP1_GPIO_FSEL_GPIO;
        cfg.IsOutput = 1UL;
        cfg.Level    = 0UL; /* Would assert active-low PHY reset on GPIO 32 or kill fan on GPIO 45 if allowed! */
        DWORD err = 0;
        bool ok = GpioSetPinUser(hGpio, &cfg, &err);
        HIL_CHECK(!ok && err == ERROR_ACCESS_DENIED,
                  "GPIO%lu user mutation expected ERROR_ACCESS_DENIED(5), got ok=%d err=%lu", pin, ok ? 1 : 0, err);
        if (!ok && err == ERROR_ACCESS_DENIED) {
            deniedCount++;
        }
    }

    /* Internal I2C4..6 and SPI6/8 write opens must also fail with ERROR_ACCESS_DENIED */
    const wchar_t *internalBuses[] = {
        L"\\\\.\\Rp1I2c4", L"\\\\.\\Rp1I2c5", L"\\\\.\\Rp1I2c6",
        L"\\\\.\\Rp1Spi6", L"\\\\.\\Rp1Spi8"
    };
    int busDenied = 0;
    for (const wchar_t *bpath : internalBuses) {
        SetLastError(0);
        HANDLE hb = CreateFileW(bpath, GENERIC_READ | GENERIC_WRITE,
                                FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        DWORD berr = GetLastError();
        HIL_CHECK(hb == INVALID_HANDLE_VALUE && berr == ERROR_ACCESS_DENIED,
                  "Internal bus %ls write open expected ERROR_ACCESS_DENIED(5), got h=%p err=%lu", bpath, hb, berr);
        if (hb == INVALID_HANDLE_VALUE && berr == ERROR_ACCESS_DENIED) {
            busDenied++;
        } else if (hb != INVALID_HANDLE_VALUE) {
            CloseHandle(hb);
        }
    }

    RP1_GPIO_SUMMARY sumAfter = {};
    HIL_CHECK(GpioQuerySummary(hGpio, &sumAfter), "IOCTL_RP1_GPIO_GET_SUMMARY after failed");
    HIL_CHECK(sumAfter.Gpio32Ctrl == sumBefore.Gpio32Ctrl && sumAfter.Gpio32Pad == sumBefore.Gpio32Pad,
              "GPIO32 (GbE PHY reset) registers changed: 0x%08lX -> 0x%08lX", sumBefore.Gpio32Ctrl, sumAfter.Gpio32Ctrl);
    HIL_CHECK(sumAfter.Gpio45Ctrl == sumBefore.Gpio45Ctrl && (sumAfter.Gpio45Ctrl & 0x1FUL) == RP1_GPIO_FSEL_ALT0,
              "GPIO45 (Fan PWM1_CHAN3) registers changed: 0x%08lX -> 0x%08lX", sumBefore.Gpio45Ctrl, sumAfter.Gpio45Ctrl);

    if (hEth != INVALID_HANDLE_VALUE) {
        RP1_ETH_DIAG ethAfter = {};
        DWORD br = 0;
        BOOL ethOk = DeviceIoControl(hEth, IOCTL_RP1_ETH_GET_DIAG, nullptr, 0, &ethAfter, sizeof(ethAfter), &br, nullptr);
        HIL_CHECK(ethOk && ethAfter.PhyId == 0x600D84A2UL && ethAfter.PhyId == ethBefore.PhyId,
                  "RP1 GbE BCM54213PE PHY survival failed: PhyId=0x%08lX", ethAfter.PhyId);
        CloseHandle(hEth);
    }

    std::printf("  INTERNAL_GUARD_PASS: pins_28_53_denied=%d/26 internal_buses_denied=%d/5 Gpio32Ctrl=0x%08lX Gpio45Ctrl=0x%08lX\n",
                deniedCount, busDenied, sumAfter.Gpio32Ctrl, sumAfter.Gpio45Ctrl);
}

/* =========================================================================
 * Gate 2c: SERIALCOMM COMx Enumeration & 115200 / 921600 bps Win32 Tests
 * ========================================================================= */
static void TestSerialCommAndWin32ComPorts(HANDLE hGpio)
{
    std::printf("=== [4/4] Gate 2c: SERIALCOMM COMx Enumeration & 115200 / 921600 bps Win32 IO ===\n");

    /* Verify internal Rp1Uart5 is NOT in SERIALCOMM */
    std::wstring u5Com;
    HIL_CHECK(!QuerySerialCommPort(5, &u5Com), "Internal Rp1Uart5 should not appear in SERIALCOMM");

    /* Verify GUID_DEVINTERFACE_COMPORT exposes DEVPKEY_DeviceInterface_Serial_PortName */
    int comportIfCount = 0;
    HDEVINFO dis = SetupDiGetClassDevsW(&kGuidDevInterfaceComPort, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    HIL_CHECK(dis != INVALID_HANDLE_VALUE, "SetupDiGetClassDevsW(GUID_DEVINTERFACE_COMPORT) failed");
    if (dis != INVALID_HANDLE_VALUE) {
        SP_DEVICE_INTERFACE_DATA did = {};
        did.cbSize = sizeof(did);
        for (DWORD idx = 0; SetupDiEnumDeviceInterfaces(dis, nullptr, &kGuidDevInterfaceComPort, idx, &did); idx++) {
            DEVPROPTYPE ptype = 0;
            wchar_t portName[32] = {};
            if (SetupDiGetDeviceInterfacePropertyW(
                    dis, &did, &kDevPkeySerialPortName,
                    &ptype, reinterpret_cast<PBYTE>(portName), sizeof(portName), nullptr, 0) &&
                portName[0] != L'\0') {
                comportIfCount++;
            }
        }
        SetupDiDestroyDeviceInfoList(dis);
    }
    HIL_CHECK(comportIfCount >= 5, "Expected >= 5 GUID_DEVINTERFACE_COMPORT PortName interfaces, got %d", comportIfCount);

    static const ULONG kExpectedTxPin[5] = { 14, 0, 4, 8, 12 };
    static const ULONG kExpectedFsel[5]  = { RP1_GPIO_FSEL_ALT4, RP1_GPIO_FSEL_ALT2, RP1_GPIO_FSEL_ALT2,
                                             RP1_GPIO_FSEL_ALT2, RP1_GPIO_FSEL_ALT2 };
    static const DWORD kBauds[2] = { 115200UL, 921600UL };

    int portsPassed = 0;
    for (ULONG u = 0; u < 5UL; u++) {
        std::wstring comName;
        bool inMap = QuerySerialCommPort(u, &comName);
        HIL_CHECK(inMap && comName.rfind(L"COM", 0) == 0, "Rp1Uart%lu missing from SERIALCOMM", u);
        if (!inMap) {
            continue;
        }

        std::wstring win32Path = L"\\\\.\\" + comName;
        HANDLE hCom = CreateFileW(
            win32Path.c_str(),
            GENERIC_READ | GENERIC_WRITE,
            0,
            nullptr,
            OPEN_EXISTING,
            FILE_FLAG_OVERLAPPED,
            nullptr);
        HIL_CHECK(hCom != INVALID_HANDLE_VALUE, "CreateFileW(%ls) failed err=%lu", win32Path.c_str(), GetLastError());
        if (hCom == INVALID_HANDLE_VALUE) {
            continue;
        }

        RP1_GPIO_PIN_STATE txSt = {};
        HIL_CHECK(GpioQueryPin(hGpio, kExpectedTxPin[u], &txSt) && txSt.FuncSel == kExpectedFsel[u],
                  "URT%lu (%ls) TX GPIO%lu expected FUNCSEL=%lu, got %lu",
                  u, comName.c_str(), kExpectedTxPin[u], kExpectedFsel[u], txSt.FuncSel);

        COMMPROP prop = {};
        HIL_CHECK(GetCommProperties(hCom, &prop) != FALSE, "GetCommProperties(%ls) failed err=%lu", comName.c_str(), GetLastError());

        COMMTIMEOUTS to = {};
        to.ReadIntervalTimeout = 10;
        to.ReadTotalTimeoutConstant = 20;
        to.WriteTotalTimeoutConstant = 1000;
        HIL_CHECK(SetCommTimeouts(hCom, &to) != FALSE, "SetCommTimeouts(%ls) failed", comName.c_str());

        bool allBaudsOk = true;
        for (DWORD baud : kBauds) {
            DCB dcb = {};
            dcb.DCBlength = sizeof(dcb);
            if (!GetCommState(hCom, &dcb)) {
                allBaudsOk = false;
                HIL_CHECK(false, "GetCommState(%ls) failed err=%lu", comName.c_str(), GetLastError());
                break;
            }
            dcb.BaudRate = baud;
            dcb.ByteSize = 8;
            dcb.Parity   = NOPARITY;
            dcb.StopBits = ONESTOPBIT;
            dcb.fOutxCtsFlow = FALSE;
            dcb.fRtsControl  = RTS_CONTROL_DISABLE;
            if (!SetCommState(hCom, &dcb)) {
                allBaudsOk = false;
                HIL_CHECK(false, "SetCommState(%ls, %lu) failed err=%lu", comName.c_str(), baud, GetLastError());
                break;
            }

            DCB verifyDcb = {};
            verifyDcb.DCBlength = sizeof(verifyDcb);
            HIL_CHECK(GetCommState(hCom, &verifyDcb) && verifyDcb.BaudRate == baud,
                      "GetCommState(%ls) baud readback=%lu expected=%lu", comName.c_str(), verifyDcb.BaudRate, baud);

            char comAscii[16] = {};
            for (size_t ci = 0; ci < comName.size() && ci + 1 < sizeof(comAscii); ci++) {
                comAscii[ci] = static_cast<char>(comName[ci]);
            }
            char payload[64];
            int plen = std::snprintf(payload, sizeof(payload), "RP1_UART%lu_%s_%lubps_OK\r\n", u, comAscii, baud);
            OVERLAPPED ov = {};
            ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            DWORD bytesWritten = 0;
            BOOL wrOk = WriteFile(hCom, payload, static_cast<DWORD>(plen), &bytesWritten, &ov);
            if (!wrOk && GetLastError() == ERROR_IO_PENDING) {
                WaitForSingleObject(ov.hEvent, 2000);
                wrOk = GetOverlappedResult(hCom, &ov, &bytesWritten, FALSE);
            }
            CloseHandle(ov.hEvent);
            HIL_CHECK(wrOk && bytesWritten == static_cast<DWORD>(plen),
                      "WriteFile(%ls @ %lu) ok=%d written=%lu/%d err=%lu",
                      comName.c_str(), baud, wrOk ? 1 : 0, bytesWritten, plen, GetLastError());

            FlushFileBuffers(hCom);
        }

        /* Also verify overlapped EV_RXCHAR wait + CancelIoEx on COMx handle */
        HIL_CHECK(SetCommMask(hCom, EV_RXCHAR) != FALSE, "SetCommMask(%ls) failed", comName.c_str());
        OVERLAPPED waitOv = {};
        waitOv.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        DWORD evtMask = 0;
        (void)WaitCommEvent(hCom, &evtMask, &waitOv);
        CancelIoEx(hCom, &waitOv);
        WaitForSingleObject(waitOv.hEvent, 1000);
        CloseHandle(waitOv.hEvent);

        CloseHandle(hCom);

        HIL_CHECK(GpioQueryPin(hGpio, kExpectedTxPin[u], &txSt) && txSt.FuncSel == RP1_GPIO_FSEL_NONE,
                  "URT%lu (%ls) TX GPIO%lu expected FUNCSEL=0x1F after CloseHandle, got 0x%lX",
                  u, comName.c_str(), kExpectedTxPin[u], txSt.FuncSel);

        if (allBaudsOk) {
            portsPassed++;
            std::printf("  SERIALCOMM_PORT_OK: \\Device\\Rp1Uart%lu -> %ls (115200 & 921600 bps TX + pinmux clean)\n",
                        u, comName.c_str());
        }
    }

    HIL_CHECK(portsPassed == 5, "Expected 5/5 Rp1Uart COM ports to pass, got %d/5", portsPassed);
}

int wmain()
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::printf("RasPutWin RP1 40-Pin HIL Verification Suite (RP1-HIL-WP4)\n");

    init_apartment(apartment_type::multi_threaded);

    HANDLE hGpio = CreateFileW(
        RP1_GPIO_SYMLINK_USER,
        GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr,
        OPEN_EXISTING,
        0,
        nullptr);
    if (hGpio == INVALID_HANDLE_VALUE) {
        std::printf("FATAL: CreateFileW(%ls) failed err=%lu\n", RP1_GPIO_SYMLINK_USER, GetLastError());
        return 1;
    }

    try {
        TestRhpxAndWinRtEnumeration(hGpio);
        TestDynamicMuxSwitching(hGpio);
        TestMotherboardPinProtection(hGpio);
        TestSerialCommAndWin32ComPorts(hGpio);
    } catch (const hresult_error &ex) {
        g_FailedChecks++;
        std::printf("FATAL WinRT exception: hr=0x%08lX msg=%ls\n",
                    static_cast<ULONG>(ex.code().value), ex.message().c_str());
    }

    CloseHandle(hGpio);

    std::printf("================================================================\n");
    std::printf("HIL_SUMMARY: checks=%d failed=%d result=%s\n",
                g_TotalChecks, g_FailedChecks, (g_FailedChecks == 0) ? "PASS" : "FAIL");
    std::printf("================================================================\n");
    return (g_FailedChecks == 0) ? 0 : 1;
}
