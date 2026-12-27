/*
 * RasPutWin Config - Interfaces Page (PCIe Expansion, USB Power & Debug UART)
 *
 * Copyright (c) 2026, RasPutWin Project.
 * SPDX-License-Identifier: BSD-2-Clause-Patent
 */

#include "ui_theme.h"

namespace rpw::ui {

namespace {

static constexpr int kIdTglPcie    = 4101;
static constexpr int kIdComboGen   = 4102;
static constexpr int kIdTglUsbMax  = 4103;
static constexpr int kIdTglUart    = 4104;

struct InterfacesPageState {
    AppContext*     app       = nullptr;
    PageScrollState scroll;
    HWND            tglPcie   = nullptr;
    HWND        comboGen  = nullptr;
    HWND        tglUsbMax = nullptr;
    HWND        tglUart   = nullptr;
    bool        syncingUi = false;
};

std::vector<CardSectionDesc> BuildInterfacesCards() {
    CardSectionDesc pcie;
    pcie.header = L"PCIe Expansion";
    pcie.topY   = 78;
    pcie.rows   = {
        { L"PCIe Interface",  L"External M.2 HAT+ and PCIe connector",                             L"", ValueTone::Normal, 56, 56  },
        { L"PCIe Link Speed", L"Gen 3 maximizes NVMe throughput; Gen 2 is the official rating",    L"", ValueTone::Normal, 56, 232 },
    };

    CardSectionDesc io;
    io.header = L"USB & Serial";
    io.topY   = 230;
    io.rows   = {
        { L"Maximum USB Current",   L"Allow full 1.6 A USB port power when using a 27 W supply", L"", ValueTone::Normal, 56, 56 },
        { L"Serial Console (UART)", L"Enable 115200 baud output on the 3-pin debug header",      L"", ValueTone::Normal, 56, 56 },
    };

    return { pcie, io };
}

void LayoutInterfacesControls(HWND hwnd, InterfacesPageState* st) {
    const AppTheme& t = st->app->theme;
    auto cards = BuildInterfacesCards();
    UpdatePageScrollRange(hwnd, st->scroll, CalcCardsContentHeight(t, cards));

    RECT rc = {};
    GetClientRect(hwnd, &rc);
    int sy = st->scroll.scrollY;

    int left = 0, right = 0;
    GetCardBounds(rc, t, left, right);
    int hPad = Sx(t, 18);
    int rh   = Sx(t, 56);

    int c1Base = Sx(t, 78 + 24) - sy;
    MoveWindow(st->tglPcie,  right - hPad - Sx(t, 44),  c1Base + (rh - Sx(t, 22)) / 2, Sx(t, 44),  Sx(t, 22), TRUE);
    MoveWindow(st->comboGen, right - hPad - Sx(t, 220), c1Base + rh + (rh - Sx(t, 26)) / 2, Sx(t, 220), Sx(t, 140), TRUE);

    int c2Base = Sx(t, 230 + 24) - sy;
    MoveWindow(st->tglUsbMax, right - hPad - Sx(t, 44), c2Base + (rh - Sx(t, 22)) / 2, Sx(t, 44), Sx(t, 22), TRUE);
    MoveWindow(st->tglUart,   right - hPad - Sx(t, 44), c2Base + rh + (rh - Sx(t, 22)) / 2, Sx(t, 44), Sx(t, 22), TRUE);
}

void SyncInterfacesControls(InterfacesPageState* st) {
    st->syncingUi = true;
    SetToggleState(st->tglPcie, st->app->pcieEnabled);
    int genIdx = (st->app->pcieGen >= 1u && st->app->pcieGen <= 3u)
                 ? static_cast<int>(st->app->pcieGen - 1u) : 1;
    SendMessageW(st->comboGen, CB_SETCURSEL, static_cast<WPARAM>(genIdx), 0);

    SetToggleState(st->tglUsbMax, st->app->maxUsbCurrent);
    SetToggleState(st->tglUart,   st->app->enableUart);

    EnableWindow(st->tglPcie,   st->app->uefiLoaded ? TRUE : FALSE);
    EnableWindow(st->comboGen,  (st->app->uefiLoaded && st->app->pcieEnabled) ? TRUE : FALSE);
    EnableWindow(st->tglUsbMax, st->app->cfgLoaded  ? TRUE : FALSE);
    EnableWindow(st->tglUart,   st->app->cfgLoaded  ? TRUE : FALSE);
    st->syncingUi = false;
}

void PaintInterfacesPage(HWND hwnd, HDC hdc, InterfacesPageState* st) {
    if (st == nullptr || st->app == nullptr) return;
    RECT rc = {};
    GetClientRect(hwnd, &rc);
    auto cards = BuildInterfacesCards();
    PaintCardsPage(
        hdc, rc, st->app->theme,
        L"Interfaces",
        L"Configure external PCIe speed, USB power delivery, and serial console.",
        cards,
        st->scroll.scrollY);
}

LRESULT CALLBACK InterfacesWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* st = reinterpret_cast<InterfacesPageState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));

    switch (msg) {
        case WM_CREATE: {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
            st = new InterfacesPageState();
            st->app = reinterpret_cast<AppContext*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));

            const AppTheme& t = st->app->theme;
            st->tglPcie  = CreateToggleSwitch(hwnd, t, kIdTglPcie, 0, 0, st->app->pcieEnabled);
            st->comboGen = CreateCombo(hwnd, t, 0, 0, 220, 140, kIdComboGen);
            SendMessageW(st->comboGen, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Gen 1 (2.5 GT/s \u2014 Compatibility)"));
            SendMessageW(st->comboGen, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Gen 2 (5.0 GT/s \u2014 Default)"));
            SendMessageW(st->comboGen, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Gen 3 (8.0 GT/s \u2014 Fast NVMe)"));

            st->tglUsbMax = CreateToggleSwitch(hwnd, t, kIdTglUsbMax, 0, 0, st->app->maxUsbCurrent);
            st->tglUart   = CreateToggleSwitch(hwnd, t, kIdTglUart,   0, 0, st->app->enableUart);

            LayoutInterfacesControls(hwnd, st);
            SyncInterfacesControls(st);
            return 0;
        }

        case WM_SIZE:
            if (st != nullptr && !st->scroll.updatingSb) LayoutInterfacesControls(hwnd, st);
            return 0;

        case WM_VSCROLL:
        case WM_MOUSEWHEEL:
            if (st != nullptr && HandlePageScrollMsg(hwnd, msg, wParam, st->app->theme, st->scroll)) {
                LayoutInterfacesControls(hwnd, st);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;

        case WM_RPW_PAGE_ACTIVATED:
            if (st != nullptr) {
                SyncInterfacesControls(st);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;

        case WM_COMMAND:
            if (st != nullptr && !st->syncingUi) {
                int id   = LOWORD(wParam);
                int code = HIWORD(wParam);
                if (id == kIdTglPcie) {
                    st->app->pcieEnabled = GetToggleState(st->tglPcie);
                    EnableWindow(st->comboGen, (st->app->uefiLoaded && st->app->pcieEnabled) ? TRUE : FALSE);
                    st->app->MarkDirty(false, true, false);
                } else if (id == kIdComboGen && code == CBN_SELCHANGE) {
                    int sel = static_cast<int>(SendMessageW(st->comboGen, CB_GETCURSEL, 0, 0));
                    if (sel >= 0 && sel <= 2) {
                        st->app->pcieGen = static_cast<uint8_t>(sel + 1);
                        st->app->MarkDirty(false, true, false);
                    }
                } else if (id == kIdTglUsbMax) {
                    st->app->maxUsbCurrent = GetToggleState(st->tglUsbMax);
                    st->app->MarkDirty(true, false, false);
                } else if (id == kIdTglUart) {
                    st->app->enableUart = GetToggleState(st->tglUart);
                    st->app->MarkDirty(true, false, false);
                }
            }
            return 0;

        case WM_PAINT: {
            PAINTSTRUCT ps = {};
            HDC hdc = BeginPaint(hwnd, &ps);
            PaintInterfacesPage(hwnd, hdc, st);
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_PRINTCLIENT:
            PaintInterfacesPage(hwnd, reinterpret_cast<HDC>(wParam), st);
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
            delete st;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

HWND CreatePageInterfaces(HWND parent, AppContext* app) {
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc = {};
        wc.cbSize        = sizeof(wc);
        wc.lpfnWndProc   = InterfacesWndProc;
        wc.hInstance     = GetModuleHandleW(nullptr);
        wc.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = app->theme.brWindowBg;
        wc.lpszClassName = L"RasPutWinPageInterfaces";
        RegisterClassExW(&wc);
        registered = true;
    }
    return CreateWindowExW(
        0, L"RasPutWinPageInterfaces", L"",
        WS_CHILD | WS_CLIPCHILDREN,
        0, 0, 680, 560,
        parent, nullptr, GetModuleHandleW(nullptr), app);
}

} // namespace rpw::ui
