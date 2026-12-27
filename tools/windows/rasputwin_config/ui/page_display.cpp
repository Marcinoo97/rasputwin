/*
 * RasPutWin Config - Display Page (HDMI Overscan & Boot Video Modes)
 *
 * Copyright (c) 2026, RasPutWin Project.
 * SPDX-License-Identifier: BSD-2-Clause-Patent
 */

#include "ui_theme.h"

namespace rpw::ui {

namespace {

static constexpr int kIdTglOverscan = 3101;
static constexpr int kIdTglNative   = 3102;
static constexpr int kIdTgl1080p    = 3103;
static constexpr int kIdTgl720p     = 3104;

struct DisplayPageState {
    AppContext*     app         = nullptr;
    PageScrollState scroll;
    HWND            tglOverscan = nullptr;
    HWND        tglNative   = nullptr;
    HWND        tgl1080p    = nullptr;
    HWND        tgl720p     = nullptr;
    bool        syncingUi   = false;
};

std::vector<CardSectionDesc> BuildDisplayCards() {
    CardSectionDesc hdmi;
    hdmi.header = L"HDMI Output";
    hdmi.topY   = 78;
    hdmi.rows   = {
        { L"Disable Overscan",          L"Fill the entire display without black borders",               L"", ValueTone::Normal, 56, 56 },
        { L"Native Monitor Resolution", L"Use your display's preferred EDID resolution at startup",     L"", ValueTone::Normal, 56, 56 },
        { L"1080p Scaled Mode",         L"Expose a 1920 \u00D7 1080 virtual mode for compatibility",    L"", ValueTone::Normal, 56, 56 },
        { L"720p Scaled Mode",          L"Expose a 1280 \u00D7 720 virtual mode for compatibility",     L"", ValueTone::Normal, 56, 56 },
    };
    return { hdmi };
}

void LayoutDisplayControls(HWND hwnd, DisplayPageState* st) {
    const AppTheme& t = st->app->theme;
    auto cards = BuildDisplayCards();
    UpdatePageScrollRange(hwnd, st->scroll, CalcCardsContentHeight(t, cards));

    RECT rc = {};
    GetClientRect(hwnd, &rc);

    int left = 0, right = 0;
    GetCardBounds(rc, t, left, right);
    int hPad = Sx(t, 18);
    int x    = right - hPad - Sx(t, 44);
    int base = Sx(t, 78 + 24) - st->scroll.scrollY;
    int rh   = Sx(t, 56);
    int offY = (rh - Sx(t, 22)) / 2;

    MoveWindow(st->tglOverscan, x, base + 0 * rh + offY, Sx(t, 44), Sx(t, 22), TRUE);
    MoveWindow(st->tglNative,   x, base + 1 * rh + offY, Sx(t, 44), Sx(t, 22), TRUE);
    MoveWindow(st->tgl1080p,    x, base + 2 * rh + offY, Sx(t, 44), Sx(t, 22), TRUE);
    MoveWindow(st->tgl720p,     x, base + 3 * rh + offY, Sx(t, 44), Sx(t, 22), TRUE);
}

void SyncDisplayControls(DisplayPageState* st) {
    st->syncingUi = true;
    SetToggleState(st->tglOverscan, st->app->disableOverscan);
    SetToggleState(st->tglNative,   st->app->dispNative);
    SetToggleState(st->tgl1080p,    st->app->disp1080p);
    SetToggleState(st->tgl720p,     st->app->disp720p);

    EnableWindow(st->tglOverscan, st->app->cfgLoaded  ? TRUE : FALSE);
    EnableWindow(st->tglNative,   st->app->uefiLoaded ? TRUE : FALSE);
    EnableWindow(st->tgl1080p,    st->app->uefiLoaded ? TRUE : FALSE);
    EnableWindow(st->tgl720p,     st->app->uefiLoaded ? TRUE : FALSE);
    st->syncingUi = false;
}

void PaintDisplayPage(HWND hwnd, HDC hdc, DisplayPageState* st) {
    if (st == nullptr || st->app == nullptr) return;
    RECT rc = {};
    GetClientRect(hwnd, &rc);
    auto cards = BuildDisplayCards();
    PaintCardsPage(
        hdc, rc, st->app->theme,
        L"Display",
        L"Adjust HDMI overscan and boot screen scaling.",
        cards,
        st->scroll.scrollY);
}

LRESULT CALLBACK DisplayWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* st = reinterpret_cast<DisplayPageState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));

    switch (msg) {
        case WM_CREATE: {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
            st = new DisplayPageState();
            st->app = reinterpret_cast<AppContext*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));

            const AppTheme& t = st->app->theme;
            st->tglOverscan = CreateToggleSwitch(hwnd, t, kIdTglOverscan, 0, 0, st->app->disableOverscan);
            st->tglNative   = CreateToggleSwitch(hwnd, t, kIdTglNative,   0, 0, st->app->dispNative);
            st->tgl1080p    = CreateToggleSwitch(hwnd, t, kIdTgl1080p,    0, 0, st->app->disp1080p);
            st->tgl720p     = CreateToggleSwitch(hwnd, t, kIdTgl720p,     0, 0, st->app->disp720p);

            LayoutDisplayControls(hwnd, st);
            SyncDisplayControls(st);
            return 0;
        }

        case WM_SIZE:
            if (st != nullptr && !st->scroll.updatingSb) LayoutDisplayControls(hwnd, st);
            return 0;

        case WM_VSCROLL:
        case WM_MOUSEWHEEL:
            if (st != nullptr && HandlePageScrollMsg(hwnd, msg, wParam, st->app->theme, st->scroll)) {
                LayoutDisplayControls(hwnd, st);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;

        case WM_RPW_PAGE_ACTIVATED:
            if (st != nullptr) {
                SyncDisplayControls(st);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;

        case WM_COMMAND:
            if (st != nullptr && !st->syncingUi) {
                int id = LOWORD(wParam);
                if (id == kIdTglOverscan) {
                    st->app->disableOverscan = GetToggleState(st->tglOverscan);
                    st->app->MarkDirty(true, false, false);
                } else if (id == kIdTglNative) {
                    st->app->dispNative = GetToggleState(st->tglNative);
                    st->app->MarkDirty(false, true, false);
                } else if (id == kIdTgl1080p) {
                    st->app->disp1080p = GetToggleState(st->tgl1080p);
                    st->app->MarkDirty(false, true, false);
                } else if (id == kIdTgl720p) {
                    st->app->disp720p = GetToggleState(st->tgl720p);
                    st->app->MarkDirty(false, true, false);
                }
            }
            return 0;

        case WM_PAINT: {
            PAINTSTRUCT ps = {};
            HDC hdc = BeginPaint(hwnd, &ps);
            PaintDisplayPage(hwnd, hdc, st);
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_PRINTCLIENT:
            PaintDisplayPage(hwnd, reinterpret_cast<HDC>(wParam), st);
            return 0;

        case WM_ERASEBKGND:
            return 1;

        case WM_DESTROY:
            delete st;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

HWND CreatePageDisplay(HWND parent, AppContext* app) {
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc = {};
        wc.cbSize        = sizeof(wc);
        wc.lpfnWndProc   = DisplayWndProc;
        wc.hInstance     = GetModuleHandleW(nullptr);
        wc.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = app->theme.brWindowBg;
        wc.lpszClassName = L"RasPutWinPageDisplay";
        RegisterClassExW(&wc);
        registered = true;
    }
    return CreateWindowExW(
        0, L"RasPutWinPageDisplay", L"",
        WS_CHILD | WS_CLIPCHILDREN,
        0, 0, 680, 560,
        parent, nullptr, GetModuleHandleW(nullptr), app);
}

} // namespace rpw::ui
