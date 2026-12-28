/*
 * RasPutWin Config - System Page (Model, Serial, Live Status & Board Controls)
 *
 * Copyright (c) 2026, RasPutWin Project.
 * SPDX-License-Identifier: BSD-2-Clause-Patent
 */

#include "ui_theme.h"

#include <cstdio>
#include <cstring>

namespace rpw::ui {

namespace {

static constexpr int kIdBtnCopySerial  = 1101;
static constexpr int kIdTglActLed      = 1102;
static constexpr int kIdComboClock     = 1103;
static constexpr int kIdBtnResetUefi   = 1104;
static constexpr UINT_PTR kLiveTimerId = 1;

static constexpr int kDefaultArmFreqMhz = 2400;

struct ClockPreset {
    const wchar_t* label;
    int            armFreqMhz;         // 0 = Default (2400 MHz stock; removes arm_freq from config.txt)
    int            gpuFreqMhz;
    int            overVoltageDeltaUv;
};

static const ClockPreset kClockPresets[] = {
    { L"Underclock \u2014 Eco Passive (1500 MHz)",         1500,    0,     0 },
    { L"Underclock \u2014 Cool Passive (1800 MHz)",        1800,    0,     0 },
    { L"Underclock \u2014 Balanced Passive (2000 MHz)",    2000,    0,     0 },
    { L"Default \u2014 2400 MHz (Stock)",                     0,    0,     0 },
    { L"Overclock \u2014 Mild (2600 MHz, GPU 900)",        2600,  900, 25000 },
    { L"Overclock \u2014 Performance (2800 MHz, GPU 950)", 2800,  950, 50000 },
    { L"Overclock \u2014 Extreme (3000 MHz, GPU 1000)",    3000, 1000, 50000 },
};

static constexpr int kDefaultClockPresetIdx = 3;

int MatchClockPreset(int armMhz, int gpuMhz, int ovUv) {
    if ((armMhz <= 0 || armMhz == kDefaultArmFreqMhz) && gpuMhz <= 0 && ovUv == 0) {
        return kDefaultClockPresetIdx;
    }
    for (int i = 0; i < static_cast<int>(std::size(kClockPresets)); ++i) {
        if (i == kDefaultClockPresetIdx) {
            continue;
        }
        if (kClockPresets[i].armFreqMhz == armMhz &&
            kClockPresets[i].gpuFreqMhz == gpuMhz &&
            kClockPresets[i].overVoltageDeltaUv == ovUv)
        {
            return i;
        }
    }
    return static_cast<int>(std::size(kClockPresets)); // Custom
}

struct SystemPageState {
    AppContext*     app          = nullptr;
    PageScrollState scroll;
    HWND            btnCopy      = nullptr;
    HWND            tglActLed    = nullptr;
    HWND            comboClock   = nullptr;
    HWND            btnReset     = nullptr;
    int             lastClockSel = kDefaultClockPresetIdx;
    bool            hasCustomClk = false;
    bool            syncingUi    = false;
};

std::wstring FormatSerialLowerHex(ULONGLONG serial) {
    if (serial == 0ULL) {
        return L"Unavailable";
    }
    wchar_t buf[32];
    swprintf_s(buf, L"%016llx", serial);
    return buf;
}

std::wstring FormatPowerHealth(ULONG flags, ValueTone& outTone) {
    if (flags == 0UL) {
        outTone = ValueTone::Good;
        return L"Good";
    }
    outTone = ValueTone::Warning;
    if ((flags & 0x00001UL) != 0UL) return L"Undervoltage detected";
    if ((flags & 0x00008UL) != 0UL) return L"Thermal limit active";
    if ((flags & 0x00004UL) != 0UL) return L"Throttled";
    if ((flags & 0x10000UL) != 0UL) return L"Undervoltage occurred earlier";
    if ((flags & 0x40000UL) != 0UL) return L"Throttling occurred earlier";
    return L"Warning";
}

std::vector<CardSectionDesc> BuildSystemCards(const AppContext& app) {
    const auto& hw = app.hw;

    // Card 1: Raspberry Pi Identity
    CardSectionDesc identity;
    identity.header = L"Raspberry Pi";
    identity.topY   = 78;

    const std::wstring modelStr    = hw.modelDisplay.empty() ? L"Raspberry Pi 5" : hw.modelDisplay;
    const std::wstring boardRevStr = hw.boardRevDisplay.empty() ? L"Unavailable" : hw.boardRevDisplay;
    const ValueTone    boardRevTone= hw.boardRevDisplay.empty() ? ValueTone::Muted : ValueTone::Normal;
    const std::wstring memoryStr   = hw.memoryDisplay.empty() ? L"Unavailable" : hw.memoryDisplay;
    const ValueTone    memoryTone  = hw.memoryDisplay.empty() ? ValueTone::Muted : ValueTone::Normal;
    const std::wstring serialStr   = FormatSerialLowerHex(hw.boardSerial);
    const ValueTone    serialTone  = (hw.boardSerial != 0ULL) ? ValueTone::Normal : ValueTone::Muted;

    std::wstring bootloaderStr = L"Unknown";
    if (app.uefiLoaded && app.uefi.hasEepromInfo && app.uefi.eepromInfo.EepromEpoch != 0u) {
        bootloaderStr = FormatEpochDate(app.uefi.eepromInfo.EepromEpoch);
    } else if (hw.hasMbox && hw.mbox.FirmwareRevision != 0UL) {
        bootloaderStr = FormatEpochDate(hw.mbox.FirmwareRevision);
    }

    std::wstring secBootStr = L"Unknown";
    ValueTone secTone = ValueTone::Muted;
    if (app.uefiLoaded && app.uefi.hasSecureBoot) {
        secBootStr = app.uefi.secureBootEnabled ? L"Enabled" : L"Disabled";
        secTone    = app.uefi.secureBootEnabled ? ValueTone::Good : ValueTone::Muted;
    }

    identity.rows = {
        { L"Model",            L"", modelStr,      ValueTone::Normal, 36, 0  },
        { L"Board Revision",   L"", boardRevStr,   boardRevTone,      36, 0  },
        { L"Memory",           L"", memoryStr,     memoryTone,        36, 0  },
        { L"Serial Number",    L"", serialStr,     serialTone,        36, 76 },
        { L"Bootloader",       L"", bootloaderStr, ValueTone::Normal, 36, 0  },
        { L"UEFI Secure Boot", L"", secBootStr,    secTone,           36, 0  },
    };

    // Card 2: Live Status
    CardSectionDesc live;
    live.header = L"Live Status";
    live.topY   = 330;

    std::wstring tempStr  = L"Unavailable";
    std::wstring clockStr = L"Unavailable";
    std::wstring pwrStr   = L"Unavailable";
    ValueTone    pwrTone  = ValueTone::Muted;
    if (hw.hasMbox) {
        wchar_t tBuf[32], cBuf[64];
        swprintf_s(tBuf, L"%.1f \u00B0C", static_cast<double>(hw.mbox.SocTempMilliC) / 1000.0);
        ULONG curMhz = hw.mbox.ArmClockHz / 1000000UL;
        ULONG maxMhz = hw.mbox.ArmMaxClockHz / 1000000UL;
        if (maxMhz > 0UL && maxMhz < 2400UL) {
            swprintf_s(cBuf, L"%lu MHz (capped at %lu MHz)", curMhz, maxMhz);
        } else if (maxMhz > 2400UL) {
            swprintf_s(cBuf, L"%lu MHz (max %lu MHz)", curMhz, maxMhz);
        } else {
            swprintf_s(cBuf, L"%lu MHz", curMhz);
        }
        tempStr  = tBuf;
        clockStr = cBuf;
        pwrStr   = FormatPowerHealth(hw.mbox.ThrottledFlags, pwrTone);
    }

    live.rows = {
        { L"Temperature",  L"", tempStr,  ValueTone::Normal, 36, 0 },
        { L"CPU Clock",    L"", clockStr, ValueTone::Normal, 36, 0 },
        { L"Power Supply", L"", pwrStr,   pwrTone,           36, 0 },
    };

    // Card 3: Board & Firmware
    CardSectionDesc board;
    board.header = L"Board";
    board.topY   = 474;
    board.rows   = {
        { L"Activity LED",           L"Onboard green status LED (applies immediately)",                      L"", ValueTone::Normal, 52, 56  },
        { L"CPU Clock Speed",        L"Passive underclock or boost via config.txt (2400 MHz default)",       L"", ValueTone::Normal, 52, 300 },
        { L"UEFI Firmware Defaults", L"Reset UEFI settings & boot entries (preserves fTPM 2.0 / BitLocker)", L"", ValueTone::Normal, 52, 146 },
    };

    return { identity, live, board };
}

void LayoutSystemControls(HWND hwnd, SystemPageState* st) {
    const AppTheme& t = st->app->theme;
    auto cards = BuildSystemCards(*st->app);
    UpdatePageScrollRange(hwnd, st->scroll, CalcCardsContentHeight(t, cards));

    RECT rc = {};
    GetClientRect(hwnd, &rc);
    int sy = st->scroll.scrollY;

    int left = 0, right = 0;
    GetCardBounds(rc, t, left, right);
    int hPad = Sx(t, 18);

    // Card 1 Row 3: Serial Copy button
    int serialRowTop = Sx(t, 78 + 24 + 3 * 36) - sy;
    if (st->btnCopy != nullptr) {
        MoveWindow(st->btnCopy,
                   right - hPad - Sx(t, 66),
                   serialRowTop + Sx(t, 6),
                   Sx(t, 66), Sx(t, 24), TRUE);
    }

    // Card 3 Row 0: Activity LED toggle
    int ledRowTop = Sx(t, 474 + 24) - sy;
    if (st->tglActLed != nullptr) {
        MoveWindow(st->tglActLed,
                   right - hPad - Sx(t, 44),
                   ledRowTop + (Sx(t, 52) - Sx(t, 22)) / 2,
                   Sx(t, 44), Sx(t, 22), TRUE);
    }

    // Card 3 Row 1: CPU Clock Speed combo
    int ocRowTop = ledRowTop + Sx(t, 52);
    if (st->comboClock != nullptr) {
        MoveWindow(st->comboClock,
                   right - hPad - Sx(t, 290),
                   ocRowTop + (Sx(t, 52) - Sx(t, 26)) / 2,
                   Sx(t, 290), Sx(t, 240), TRUE);
    }

    // Card 3 Row 2: Reset Defaults button
    int rstRowTop = ocRowTop + Sx(t, 52);
    if (st->btnReset != nullptr) {
        MoveWindow(st->btnReset,
                   right - hPad - Sx(t, 134),
                   rstRowTop + (Sx(t, 52) - Sx(t, 28)) / 2,
                   Sx(t, 134), Sx(t, 28), TRUE);
    }
}

void SyncSystemControls(SystemPageState* st) {
    st->syncingUi = true;
    const auto& hw = st->app->hw;
    EnableWindow(st->btnCopy, (hw.boardSerial != 0ULL) ? TRUE : FALSE);
    EnableWindow(st->tglActLed, hw.hasBcmGioA ? TRUE : FALSE);
    SetToggleState(st->tglActLed, hw.actLedOn);

    int clkSel = MatchClockPreset(st->app->armFreqMhz, st->app->gpuFreqMhz, st->app->overVoltageDeltaUv);
    int customIdx = static_cast<int>(std::size(kClockPresets));
    if (clkSel == customIdx && !st->hasCustomClk) {
        int effMhz = st->app->armFreqMhz > 0 ? st->app->armFreqMhz : kDefaultArmFreqMhz;
        wchar_t customLbl[80];
        if (effMhz < kDefaultArmFreqMhz) {
            swprintf_s(customLbl, L"Underclock \u2014 Custom (%d MHz, Default 2400)", effMhz);
        } else if (effMhz > kDefaultArmFreqMhz) {
            swprintf_s(customLbl, L"Overclock \u2014 Custom (%d MHz, Default 2400)", effMhz);
        } else {
            swprintf_s(customLbl, L"Custom (%d MHz, Default 2400)", effMhz);
        }
        SendMessageW(st->comboClock, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(customLbl));
        st->hasCustomClk = true;
    }
    SendMessageW(st->comboClock, CB_SETCURSEL, static_cast<WPARAM>(clkSel), 0);
    st->lastClockSel = clkSel;
    EnableWindow(st->comboClock, st->app->cfgLoaded ? TRUE : FALSE);

    EnableWindow(st->btnReset, st->app->uefiLoaded ? TRUE : FALSE);
    st->syncingUi = false;
}

void CopySerialToClipboard(HWND hwnd, AppContext* app) {
    if (app->hw.boardSerial == 0ULL) {
        return;
    }
    std::wstring serial = FormatSerialLowerHex(app->hw.boardSerial);
    if (OpenClipboard(hwnd)) {
        EmptyClipboard();
        size_t bytes = (serial.size() + 1) * sizeof(wchar_t);
        HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, bytes);
        if (hMem != nullptr) {
            void* dst = GlobalLock(hMem);
            if (dst != nullptr) {
                std::memcpy(dst, serial.c_str(), bytes);
                GlobalUnlock(hMem);
                SetClipboardData(CF_UNICODETEXT, hMem);
            } else {
                GlobalFree(hMem);
            }
        }
        CloseClipboard();
        app->SetStatus(L"Serial number copied to clipboard.");
    }
}

void PaintSystemPage(HWND hwnd, HDC hdc, SystemPageState* st) {
    if (st == nullptr || st->app == nullptr) return;
    RECT rc = {};
    GetClientRect(hwnd, &rc);
    auto cards = BuildSystemCards(*st->app);
    PaintCardsPage(
        hdc, rc, st->app->theme,
        L"System",
        L"Raspberry Pi 5 identity, live health, and board options.",
        cards,
        st->scroll.scrollY);
}

LRESULT CALLBACK SystemWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* st = reinterpret_cast<SystemPageState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));

    switch (msg) {
        case WM_CREATE: {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
            st = new SystemPageState();
            st->app = reinterpret_cast<AppContext*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));

            const AppTheme& t = st->app->theme;
            st->btnCopy    = CreateButton(hwnd, t, L"Copy", 0, 0, 66, 24, kIdBtnCopySerial);
            st->tglActLed  = CreateToggleSwitch(hwnd, t, kIdTglActLed, 0, 0, st->app->hw.actLedOn);
            st->comboClock = CreateCombo(hwnd, t, 0, 0, 290, 240, kIdComboClock);
            for (const auto& p : kClockPresets) {
                SendMessageW(st->comboClock, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(p.label));
            }
            st->btnReset   = CreateButton(hwnd, t, L"Reset Defaults...", 0, 0, 134, 28, kIdBtnResetUefi);

            LayoutSystemControls(hwnd, st);
            SyncSystemControls(st);
            SetTimer(hwnd, kLiveTimerId, 2000, nullptr);
            return 0;
        }

        case WM_SIZE:
            if (st != nullptr && !st->scroll.updatingSb) LayoutSystemControls(hwnd, st);
            return 0;

        case WM_VSCROLL:
        case WM_MOUSEWHEEL:
            if (st != nullptr && HandlePageScrollMsg(hwnd, msg, wParam, st->app->theme, st->scroll)) {
                LayoutSystemControls(hwnd, st);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;

        case WM_RPW_PAGE_ACTIVATED:
            if (st != nullptr) {
#ifndef RPW_UI_PREVIEW
                st->app->RefreshLiveTelemetry();
#endif
                SyncSystemControls(st);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;

        case WM_TIMER:
            if (st != nullptr && wParam == kLiveTimerId && IsWindowVisible(hwnd)) {
#ifndef RPW_UI_PREVIEW
                st->app->RefreshLiveTelemetry();
                SyncSystemControls(st);
#endif
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;

        case WM_COMMAND:
            if (st != nullptr && !st->syncingUi) {
                int id = LOWORD(wParam);
                if (id == kIdBtnCopySerial) {
                    CopySerialToClipboard(hwnd, st->app);
                } else if (id == kIdTglActLed) {
                    bool turnOn = GetToggleState(st->tglActLed);
#ifdef RPW_UI_PREVIEW
                    st->app->hw.actLedOn = turnOn;
                    st->app->SetStatus(turnOn ? L"Activity LED turned ON." : L"Activity LED turned OFF.");
#else
                    std::wstring err;
                    if (SetActivityLed(turnOn, err)) {
                        st->app->hw.actLedOn = turnOn;
                        st->app->SetStatus(turnOn ? L"Activity LED turned ON." : L"Activity LED turned OFF.");
                    } else {
                        SetToggleState(st->tglActLed, !turnOn);
                        MessageBoxW(hwnd, err.c_str(), L"Activity LED", MB_OK | MB_ICONERROR);
                    }
#endif
                } else if (id == kIdComboClock && HIWORD(wParam) == CBN_SELCHANGE) {
                    int sel = static_cast<int>(SendMessageW(st->comboClock, CB_GETCURSEL, 0, 0));
                    if (sel >= 0 && sel < static_cast<int>(std::size(kClockPresets)) && sel != st->lastClockSel) {
                        bool proceed = true;
                        const auto& preset = kClockPresets[sel];
                        if (preset.armFreqMhz > kDefaultArmFreqMhz) {
                            wchar_t warnMsg[1024];
                            swprintf_s(
                                warnMsg,
                                L"WARNING: Enable Raspberry Pi 5 Overclocking (%ls, +%d mV)?\n\n"
                                L"Running your BCM2712 silicon beyond its rated %d MHz default specification can cause:\n"
                                L"  \u2022 Random crashes, Windows BSODs, or failure to boot\n"
                                L"  \u2022 NVMe / filesystem data corruption if a crash occurs mid-write\n"
                                L"  \u2022 Excessive heat, thermal throttling, shortened lifespan, or localized nuclear meltdown\n\n"
                                L"Requirements & Recovery:\n"
                                L"  \u2022 Official Raspberry Pi 5 Active Cooler (or better) and 5V/5A (27 W) USB-C PD PSU required.\n"
                                L"  \u2022 force_turbo=0 is preserved so NO irreversible OTP fuses are burned.\n"
                                L"  \u2022 If the Pi fails to boot, mount the EFI partition on another PC and remove arm_freq / over_voltage_delta from config.txt (or restore config.txt.bak).\n\n"
                                L"Proceed at your own risk?",
                                preset.label,
                                preset.overVoltageDeltaUv / 1000,
                                kDefaultArmFreqMhz);
                            proceed = (MessageBoxW(
                                hwnd, warnMsg, L"Overclocking Risk Warning",
                                MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES);
                        }
                        if (proceed) {
                            st->app->armFreqMhz         = preset.armFreqMhz;
                            st->app->gpuFreqMhz         = preset.gpuFreqMhz;
                            st->app->overVoltageDeltaUv = preset.overVoltageDeltaUv;
                            st->lastClockSel            = sel;
                            st->app->MarkDirty(true, false, false);
                        } else {
                            st->syncingUi = true;
                            SendMessageW(st->comboClock, CB_SETCURSEL, static_cast<WPARAM>(st->lastClockSel), 0);
                            st->syncingUi = false;
                        }
                    }
                } else if (id == kIdBtnResetUefi) {
                    if (MessageBoxW(
                            hwnd,
                            L"Reset UEFI firmware variables to factory defaults on next restart?\n\n"
                            L"What WILL be reset:\n"
                            L"  \u2022 UEFI settings (PCIe speed, display modes, boot timeout)\n"
                            L"  \u2022 Custom UEFI boot entries & UEFI Secure Boot keys\n\n"
                            L"What WILL BE PRESERVED:\n"
                            L"  \u2022 fTPM 2.0 keys, EK/SRK, NV indices, and BitLocker recovery data\n"
                            L"  \u2022 Raspberry Pi 5 SPI bootloader EEPROM settings",
                            L"Reset UEFI Firmware Defaults",
                            MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES)
                    {
#ifdef RPW_UI_PREVIEW
                        st->app->MarkRebootRequired(L"Default firmware reset scheduled for next restart.");
#else
                        std::wstring err;
                        if (SaveUefiSpiNvramReset(kSpiNvramResetUefiOnly, err)) {
                            st->app->MarkRebootRequired(L"Firmware defaults reset scheduled for next restart.");
                        } else {
                            MessageBoxW(hwnd, err.c_str(), L"Reset Failed", MB_OK | MB_ICONERROR);
                        }
#endif
                    }
                }
            }
            return 0;

        case WM_PAINT: {
            PAINTSTRUCT ps = {};
            HDC hdc = BeginPaint(hwnd, &ps);
            PaintSystemPage(hwnd, hdc, st);
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_PRINTCLIENT:
            PaintSystemPage(hwnd, reinterpret_cast<HDC>(wParam), st);
            return 0;

        case WM_ERASEBKGND:
            return 1;

        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN:
            if (st != nullptr) {
                return HandleCardCtlColor(st->app->theme, msg, wParam, lParam);
            }
            break;

        case WM_DESTROY:
            KillTimer(hwnd, kLiveTimerId);
            delete st;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

HWND CreatePageSystem(HWND parent, AppContext* app) {
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc = {};
        wc.cbSize        = sizeof(wc);
        wc.lpfnWndProc   = SystemWndProc;
        wc.hInstance     = GetModuleHandleW(nullptr);
        wc.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = app->theme.brWindowBg;
        wc.lpszClassName = L"RasPutWinPageSystem";
        RegisterClassExW(&wc);
        registered = true;
    }
    return CreateWindowExW(
        0, L"RasPutWinPageSystem", L"",
        WS_CHILD | WS_CLIPCHILDREN,
        0, 0, 680, 560,
        parent, nullptr, GetModuleHandleW(nullptr), app);
}

} // namespace rpw::ui
