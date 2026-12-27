/*
 * RasPutWin Config - Boot Page (Drive Startup Order, Delay & Power Behavior)
 *
 * Copyright (c) 2026, RasPutWin Project.
 * SPDX-License-Identifier: BSD-2-Clause-Patent
 */

#include "ui_theme.h"

#include <algorithm>
#include <cstdio>

namespace rpw::ui {

namespace {

static constexpr int kIdComboPreset   = 2101;
static constexpr int kIdListOrder     = 2102;
static constexpr int kIdBtnUp         = 2103;
static constexpr int kIdBtnDown       = 2104;
static constexpr int kIdTglLoop       = 2105;
static constexpr int kIdComboDelay    = 2106;
static constexpr int kIdTglPwrOffHalt = 2107;
static constexpr int kIdTglWakeGpio   = 2108;

struct BootPreset {
    const wchar_t* label;
    BootDeviceCode steps[3];
    size_t         count;
};

static const BootPreset kPresets[] = {
    { L"NVMe SSD \u2192 USB Drive \u2192 SD Card",      { BootDeviceCode::Nvme, BootDeviceCode::UsbMsd, BootDeviceCode::SdCard }, 3 },
    { L"SD Card \u2192 NVMe SSD \u2192 USB Drive",      { BootDeviceCode::SdCard, BootDeviceCode::Nvme, BootDeviceCode::UsbMsd }, 3 },
    { L"USB Drive \u2192 NVMe SSD \u2192 SD Card",      { BootDeviceCode::UsbMsd, BootDeviceCode::Nvme, BootDeviceCode::SdCard }, 3 },
    { L"Network (PXE) \u2192 NVMe SSD \u2192 SD Card", { BootDeviceCode::Network, BootDeviceCode::Nvme, BootDeviceCode::SdCard }, 3 },
};

static const uint16_t kDelaySeconds[4] = { 0u, 2u, 5u, 10u };

struct BootPageState {
    AppContext*     app          = nullptr;
    PageScrollState scroll;
    HWND            comboPreset  = nullptr;
    HWND        listOrder    = nullptr;
    HWND        btnUp        = nullptr;
    HWND        btnDown      = nullptr;
    HWND        tglLoop      = nullptr;
    HWND        comboDelay   = nullptr;
    HWND        tglPwrOff    = nullptr;
    HWND        tglWakeGpio  = nullptr;
    bool        syncingUi    = false;
};

int MatchPresetIndex(const std::vector<BootDeviceCode>& steps) {
    for (int p = 0; p < static_cast<int>(std::size(kPresets)); ++p) {
        if (steps.size() == kPresets[p].count &&
            std::equal(steps.begin(), steps.end(), kPresets[p].steps))
        {
            return p;
        }
    }
    return static_cast<int>(std::size(kPresets)); // "Custom Order"
}

void PopulateBootList(BootPageState* st, int selIdx = -1) {
    SendMessageW(st->listOrder, LB_RESETCONTENT, 0, 0);
    for (size_t i = 0; i < st->app->bootSteps.size(); ++i) {
        wchar_t line[64];
        swprintf_s(line, L"%zu.  %s", i + 1, Utf8ToWide(BootDeviceFriendlyName(st->app->bootSteps[i])).c_str());
        SendMessageW(st->listOrder, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(line));
    }
    if (selIdx >= 0 && selIdx < static_cast<int>(st->app->bootSteps.size())) {
        SendMessageW(st->listOrder, LB_SETCURSEL, static_cast<WPARAM>(selIdx), 0);
    }
}

std::vector<CardSectionDesc> BuildBootCards(const AppContext& app) {
    CardSectionDesc order;
    order.header = L"Boot Order";
    order.topY   = 78;

    std::wstring sub = L"Choose which drive the Raspberry Pi tries first at power-on";
    if (app.eepromAttempted && !app.eepromLoaded) {
        sub = L"Bootloader order unavailable (" + app.eepromError + L")";
    } else if (app.eepromLoaded && app.eepromInfo.signedBootLocked) {
        sub = L"Bootloader configuration is locked by signed boot";
    }

    order.rows = {
        { L"Startup Priority",        sub,                                                 L"", ValueTone::Normal, 54,  260 },
        { L"Custom Device Order",     L"Reorder drives with Move Up / Move Down",          L"", ValueTone::Normal, 102, 290 },
        { L"Retry Boot Continuously", L"Keep checking drives if none respond immediately", L"", ValueTone::Normal, 52,  56  },
    };

    CardSectionDesc startup;
    startup.header = L"Startup & Shutdown";
    startup.topY   = 324;
    startup.rows   = {
        { L"Boot Menu Delay",       L"Wait time before starting Windows automatically", L"", ValueTone::Normal, 54, 180 },
        { L"Power Off on Shutdown", L"Use lowest-power state when Windows shuts down",  L"", ValueTone::Normal, 54, 56  },
        { L"Wake on GPIO",          L"Allow waking from shutdown using power button",   L"", ValueTone::Normal, 54, 56  },
    };

    return { order, startup };
}

void LayoutBootControls(HWND hwnd, BootPageState* st) {
    const AppTheme& t = st->app->theme;
    auto cards = BuildBootCards(*st->app);
    UpdatePageScrollRange(hwnd, st->scroll, CalcCardsContentHeight(t, cards));

    RECT rc = {};
    GetClientRect(hwnd, &rc);
    int sy = st->scroll.scrollY;

    int left = 0, right = 0;
    GetCardBounds(rc, t, left, right);
    int hPad = Sx(t, 18);

    // Card 1
    int row0 = Sx(t, 78 + 24) - sy;
    MoveWindow(st->comboPreset, right - hPad - Sx(t, 244), row0 + (Sx(t, 54) - Sx(t, 26)) / 2, Sx(t, 244), Sx(t, 160), TRUE);

    int row1 = row0 + Sx(t, 54);
    int btnW = Sx(t, 86);
    int listW = Sx(t, 180);
    int btnX = right - hPad - btnW;
    int listX = btnX - Sx(t, 10) - listW;
    MoveWindow(st->listOrder, listX, row1 + Sx(t, 10), listW, Sx(t, 82), TRUE);
    MoveWindow(st->btnUp,     btnX,  row1 + Sx(t, 18), btnW, Sx(t, 26), TRUE);
    MoveWindow(st->btnDown,   btnX,  row1 + Sx(t, 54), btnW, Sx(t, 26), TRUE);

    int row2 = row1 + Sx(t, 102);
    MoveWindow(st->tglLoop, right - hPad - Sx(t, 44), row2 + (Sx(t, 52) - Sx(t, 22)) / 2, Sx(t, 44), Sx(t, 22), TRUE);

    // Card 2
    int c2Row0 = Sx(t, 324 + 24) - sy;
    MoveWindow(st->comboDelay, right - hPad - Sx(t, 168), c2Row0 + (Sx(t, 54) - Sx(t, 26)) / 2, Sx(t, 168), Sx(t, 140), TRUE);

    int c2Row1 = c2Row0 + Sx(t, 54);
    MoveWindow(st->tglPwrOff, right - hPad - Sx(t, 44), c2Row1 + (Sx(t, 54) - Sx(t, 22)) / 2, Sx(t, 44), Sx(t, 22), TRUE);

    int c2Row2 = c2Row1 + Sx(t, 54);
    MoveWindow(st->tglWakeGpio, right - hPad - Sx(t, 44), c2Row2 + (Sx(t, 54) - Sx(t, 22)) / 2, Sx(t, 44), Sx(t, 22), TRUE);
}

void SyncBootControls(BootPageState* st) {
    st->syncingUi = true;
    bool canEditEeprom = st->app->eepromLoaded && !st->app->eepromInfo.signedBootLocked;

    PopulateBootList(st, 0);
    int presetIdx = MatchPresetIndex(st->app->bootSteps);
    SendMessageW(st->comboPreset, CB_SETCURSEL, static_cast<WPARAM>(presetIdx), 0);
    SetToggleState(st->tglLoop, st->app->bootLoop);
    SetToggleState(st->tglPwrOff, st->app->powerOffOnHalt);
    SetToggleState(st->tglWakeGpio, st->app->wakeOnGpio);

    EnableWindow(st->comboPreset, canEditEeprom ? TRUE : FALSE);
    EnableWindow(st->listOrder,   canEditEeprom ? TRUE : FALSE);
    EnableWindow(st->btnUp,       canEditEeprom ? TRUE : FALSE);
    EnableWindow(st->btnDown,     canEditEeprom ? TRUE : FALSE);
    EnableWindow(st->tglLoop,     canEditEeprom ? TRUE : FALSE);
    EnableWindow(st->tglPwrOff,   canEditEeprom ? TRUE : FALSE);
    EnableWindow(st->tglWakeGpio, canEditEeprom ? TRUE : FALSE);

    int delayIdx = 2; // Default 5s
    for (int i = 0; i < 4; ++i) {
        if (st->app->bootTimeout == kDelaySeconds[i]) {
            delayIdx = i;
            break;
        }
    }
    SendMessageW(st->comboDelay, CB_SETCURSEL, static_cast<WPARAM>(delayIdx), 0);
    EnableWindow(st->comboDelay, st->app->uefiLoaded ? TRUE : FALSE);
    st->syncingUi = false;
}

void PaintBootPage(HWND hwnd, HDC hdc, BootPageState* st) {
    if (st == nullptr || st->app == nullptr) return;
    RECT rc = {};
    GetClientRect(hwnd, &rc);
    auto cards = BuildBootCards(*st->app);
    PaintCardsPage(
        hdc, rc, st->app->theme,
        L"Boot",
        L"Configure startup drive order, boot delay, and shutdown behavior.",
        cards,
        st->scroll.scrollY);
}

LRESULT CALLBACK BootWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* st = reinterpret_cast<BootPageState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));

    switch (msg) {
        case WM_CREATE: {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
            st = new BootPageState();
            st->app = reinterpret_cast<AppContext*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));

            const AppTheme& t = st->app->theme;
            st->comboPreset = CreateCombo(hwnd, t, 0, 0, 244, 160, kIdComboPreset);
            for (const auto& p : kPresets) {
                SendMessageW(st->comboPreset, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(p.label));
            }
            SendMessageW(st->comboPreset, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Custom Order"));

            st->listOrder = CreateListBox(hwnd, t, 0, 0, 180, 82, kIdListOrder);
            st->btnUp     = CreateButton(hwnd, t, L"Move Up",   0, 0, 86, 26, kIdBtnUp);
            st->btnDown   = CreateButton(hwnd, t, L"Move Down", 0, 0, 86, 26, kIdBtnDown);
            st->tglLoop   = CreateToggleSwitch(hwnd, t, kIdTglLoop, 0, 0, st->app->bootLoop);

            st->comboDelay = CreateCombo(hwnd, t, 0, 0, 168, 140, kIdComboDelay);
            SendMessageW(st->comboDelay, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"0 seconds (Instant)"));
            SendMessageW(st->comboDelay, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"2 seconds"));
            SendMessageW(st->comboDelay, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"5 seconds (Default)"));
            SendMessageW(st->comboDelay, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"10 seconds"));

            st->tglPwrOff   = CreateToggleSwitch(hwnd, t, kIdTglPwrOffHalt, 0, 0, st->app->powerOffOnHalt);
            st->tglWakeGpio = CreateToggleSwitch(hwnd, t, kIdTglWakeGpio, 0, 0, st->app->wakeOnGpio);

            LayoutBootControls(hwnd, st);
            SyncBootControls(st);
            return 0;
        }

        case WM_SIZE:
            if (st != nullptr && !st->scroll.updatingSb) LayoutBootControls(hwnd, st);
            return 0;

        case WM_VSCROLL:
        case WM_MOUSEWHEEL:
            if (st != nullptr && HandlePageScrollMsg(hwnd, msg, wParam, st->app->theme, st->scroll)) {
                LayoutBootControls(hwnd, st);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;

        case WM_RPW_PAGE_ACTIVATED:
            if (st != nullptr) {
                if (!st->app->eepromAttempted) {
                    st->app->SetStatus(L"Reading boot order from Raspberry Pi 5...");
                    st->app->EnsureEepromLoaded();
                    st->app->SetStatus(st->app->IsDirty() ? L"You have unsaved changes." : L"Ready.");
                }
                SyncBootControls(st);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;

        case WM_COMMAND:
            if (st != nullptr && !st->syncingUi) {
                int id   = LOWORD(wParam);
                int code = HIWORD(wParam);

                if (id == kIdComboPreset && code == CBN_SELCHANGE) {
                    int sel = static_cast<int>(SendMessageW(st->comboPreset, CB_GETCURSEL, 0, 0));
                    if (sel >= 0 && sel < static_cast<int>(std::size(kPresets))) {
                        st->app->bootSteps.assign(kPresets[sel].steps, kPresets[sel].steps + kPresets[sel].count);
                        PopulateBootList(st, 0);
                        st->app->MarkDirty(false, false, true);
                    }
                } else if (id == kIdBtnUp) {
                    int sel = static_cast<int>(SendMessageW(st->listOrder, LB_GETCURSEL, 0, 0));
                    if (sel > 0 && sel < static_cast<int>(st->app->bootSteps.size())) {
                        std::swap(st->app->bootSteps[static_cast<size_t>(sel)], st->app->bootSteps[static_cast<size_t>(sel - 1)]);
                        PopulateBootList(st, sel - 1);
                        SendMessageW(st->comboPreset, CB_SETCURSEL, static_cast<WPARAM>(MatchPresetIndex(st->app->bootSteps)), 0);
                        st->app->MarkDirty(false, false, true);
                    }
                } else if (id == kIdBtnDown) {
                    int sel = static_cast<int>(SendMessageW(st->listOrder, LB_GETCURSEL, 0, 0));
                    if (sel >= 0 && sel + 1 < static_cast<int>(st->app->bootSteps.size())) {
                        std::swap(st->app->bootSteps[static_cast<size_t>(sel)], st->app->bootSteps[static_cast<size_t>(sel + 1)]);
                        PopulateBootList(st, sel + 1);
                        SendMessageW(st->comboPreset, CB_SETCURSEL, static_cast<WPARAM>(MatchPresetIndex(st->app->bootSteps)), 0);
                        st->app->MarkDirty(false, false, true);
                    }
                } else if (id == kIdTglLoop) {
                    st->app->bootLoop = GetToggleState(st->tglLoop);
                    st->app->MarkDirty(false, false, true);
                } else if (id == kIdComboDelay && code == CBN_SELCHANGE) {
                    int sel = static_cast<int>(SendMessageW(st->comboDelay, CB_GETCURSEL, 0, 0));
                    if (sel >= 0 && sel < 4) {
                        st->app->bootTimeout = kDelaySeconds[sel];
                        st->app->MarkDirty(false, true, false);
                    }
                } else if (id == kIdTglPwrOffHalt) {
                    st->app->powerOffOnHalt = GetToggleState(st->tglPwrOff);
                    st->app->MarkDirty(false, false, true);
                } else if (id == kIdTglWakeGpio) {
                    st->app->wakeOnGpio = GetToggleState(st->tglWakeGpio);
                    st->app->MarkDirty(false, false, true);
                }
            }
            return 0;

        case WM_PAINT: {
            PAINTSTRUCT ps = {};
            HDC hdc = BeginPaint(hwnd, &ps);
            PaintBootPage(hwnd, hdc, st);
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_PRINTCLIENT:
            PaintBootPage(hwnd, reinterpret_cast<HDC>(wParam), st);
            return 0;

        case WM_ERASEBKGND:
            return 1;

        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN:
        case WM_CTLCOLORLISTBOX:
            if (st != nullptr) {
                return HandleCardCtlColor(st->app->theme, msg, wParam, lParam);
            }
            break;

        case WM_DESTROY:
            delete st;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

HWND CreatePageBoot(HWND parent, AppContext* app) {
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc = {};
        wc.cbSize        = sizeof(wc);
        wc.lpfnWndProc   = BootWndProc;
        wc.hInstance     = GetModuleHandleW(nullptr);
        wc.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = app->theme.brWindowBg;
        wc.lpszClassName = L"RasPutWinPageBoot";
        RegisterClassExW(&wc);
        registered = true;
    }
    return CreateWindowExW(
        0, L"RasPutWinPageBoot", L"",
        WS_CHILD | WS_CLIPCHILDREN,
        0, 0, 680, 560,
        parent, nullptr, GetModuleHandleW(nullptr), app);
}

} // namespace rpw::ui
