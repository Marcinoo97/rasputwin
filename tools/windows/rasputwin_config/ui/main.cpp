/*
 * RasPutWin Configuration - Native ARM64 Windows 11 Raspberry Pi 5 Utility
 *
 * Clean, raspi-config-inspired hardware settings interface:
 *   - Interactive Fluent Win32 GUI (System, Boot, Display, Interfaces)
 *   - Headless CLI diagnostic dump (`rasputwin_config.exe --dump`)
 *   - Optional offscreen UI screenshot capture (`--preview-dir <path>` in RPW_UI_PREVIEW builds)
 *
 * Copyright (c) 2026, RasPutWin Project.
 * SPDX-License-Identifier: BSD-2-Clause-Patent
 */

#include "ui_theme.h"
#include "../resource.h"

#include <algorithm>
#include <commctrl.h>
#include <objidl.h>
#include <shellapi.h>
#include <cstdio>

using std::min;
using std::max;
#include <gdiplus.h>

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "gdiplus.lib")

namespace rpw {

int RunCliDumpMode() {
    if (AttachConsole(ATTACH_PARENT_PROCESS)) {
        FILE* fOut = nullptr;
        freopen_s(&fOut, "CONOUT$", "w", stdout);
        freopen_s(&fOut, "CONOUT$", "w", stderr);
    }

    wprintf(L"================================================================\n");
    wprintf(L" RasPutWin Configuration v%ls -- Live Hardware & Firmware Summary\n", IDM_APP_VERSION_WSTR);
    wprintf(L"================================================================\n\n");

    HwDiagnosticsSnapshot hw;
    QueryAllHwDiagnostics(hw);

    wprintf(L"[1] System & Live Telemetry:\n");
    wprintf(L"    Model          : %ls\n", hw.modelDisplay.empty() ? L"Raspberry Pi 5" : hw.modelDisplay.c_str());
    wprintf(L"    Board Revision : %ls\n", hw.boardRevDisplay.empty() ? L"Unavailable" : hw.boardRevDisplay.c_str());
    wprintf(L"    Memory         : %ls\n", hw.memoryDisplay.empty() ? L"Unavailable" : hw.memoryDisplay.c_str());
    if (hw.boardSerial != 0ULL) {
        wprintf(L"    Serial Number  : %016llx\n", static_cast<unsigned long long>(hw.boardSerial));
    } else {
        wprintf(L"    Serial Number  : Unavailable\n");
    }
    if (hw.hasMbox) {
        wprintf(L"    Live Telemetry : ARM=%lu/%lu MHz  Core=%lu MHz  Temp=%.1f C  Throttled=0x%08lX  VPU_FW=%ls\n",
                hw.mbox.ArmClockHz / 1000000UL, hw.mbox.ArmMaxClockHz / 1000000UL,
                hw.mbox.CoreClockHz / 1000000UL,
                static_cast<double>(hw.mbox.SocTempMilliC) / 1000.0,
                hw.mbox.ThrottledFlags,
                FormatEpochDate(hw.mbox.FirmwareRevision).c_str());
    } else {
        wprintf(L"    Live Telemetry : [WARN] bcm2712mbox.sys unavailable\n");
    }
    wprintf(L"    Drivers: Mbox=%d Rp1Core=%d Rp1Clk=%d Rp1Gpio=%d BcmGio0=%d BcmGioA=%d Rp1Eth=%d Wifi=%d Bth=%d\n\n",
            hw.hasMbox, hw.hasRp1Core, hw.hasRp1Clk, hw.hasRp1Gpio,
            hw.hasBcmGio0, hw.hasBcmGioA, hw.hasRp1Eth, hw.hasWifi, hw.hasBth);

    wprintf(L"[2] SPI Bootloader EEPROM (bootconf.txt):\n");
    std::vector<uint8_t> spiImg;
    std::wstring spiErr;
    if (ReadLiveSpiEeprom(spiImg, nullptr, spiErr)) {
        EepromImageInfo info = ParseEepromImage(spiImg.data(), spiImg.size());
        if (info.valid) {
            wprintf(L"    Date       : %ls\n", FormatEpochDate(info.updateTimestamp).c_str());
            wprintf(L"    BOOT_ORDER : 0x%x  PSU_MAX_CURRENT=%d  POWER_OFF_ON_HALT=%d  BOOT_UART=%d\n",
                    info.bootConf.bootOrder, info.bootConf.psuMaxCurrent,
                    info.bootConf.powerOffOnHalt, info.bootConf.bootUart);
        } else {
            wprintf(L"    [FAIL] Parse error: %ls\n", Utf8ToWide(info.error).c_str());
        }
    } else {
        wprintf(L"    [FAIL] Read error: %ls\n", spiErr.c_str());
    }

    wprintf(L"\n[3] Active ESP (config.txt):\n");
    EspVolumeInfo esp = FindActiveEspVolume();
    if (esp.found) {
        wprintf(L"    Volume     : Disk %lu Part %lu (RPI_EFI=%d, config.txt=%d)\n",
                esp.diskNumber, esp.partitionNumber, esp.hasRpiEfi ? 1 : 0, esp.hasConfigTxt ? 1 : 0);
        EspConfigTxtSettings cfg;
        std::wstring cfgErr;
        if (LoadEspConfigTxt(esp, cfg, cfgErr)) {
            wprintf(L"    Directives : usb_max_current=%d disable_overscan=%d enable_uart=%d arm_freq=%d gpu_freq=%d over_voltage_delta=%d\n",
                    cfg.usbMaxCurrentEnable ? 1 : 0, cfg.disableOverscan ? 1 : 0, cfg.enableUart ? 1 : 0,
                    cfg.armFreqMhz, cfg.gpuFreqMhz, cfg.overVoltageDeltaUv);
        }
    } else {
        wprintf(L"    [WARN] Active ESP not found: %ls\n", esp.error.c_str());
    }

    wprintf(L"\n[4] UEFI Settings:\n");
    UefiPlatformConfig uefi;
    std::wstring uefiErr;
    if (LoadUefiPlatformConfig(uefi, uefiErr)) {
        wprintf(L"    Bootloader : %ls  UEFI SecureBoot=%ls\n",
                uefi.hasEepromInfo ? FormatEpochDate(uefi.eepromInfo.EepromEpoch).c_str() : L"Unknown",
                uefi.hasSecureBoot ? (uefi.secureBootEnabled ? L"Enabled" : L"Disabled") : L"Unknown");
        wprintf(L"    PCIe1      : Enabled=%u Gen%u  Display=0x%02X  Timeout=%us\n",
                uefi.pcie1.Enabled, uefi.pcie1.MaxLinkSpeed, uefi.scaledVModes, uefi.bootTimeout);
    } else {
        wprintf(L"    [FAIL] UEFI error: %ls\n", uefiErr.c_str());
    }

    wprintf(L"\n================================================================\n");
    return 0;
}

} // namespace rpw

namespace {

static constexpr int kNavCount    = 4;
static constexpr int kSidebarW    = 200;
static constexpr int kBottomBarH  = 50;
static constexpr int kIdStatusLbl = 950;
static constexpr int kIdBtnSave   = 951;
static constexpr int kIdBtnReboot = 952;

static const wchar_t* kNavLabels[kNavCount] = {
    L"System",
    L"Boot",
    L"Display",
    L"Interfaces",
};

struct MainWindowState {
    rpw::ui::AppContext app;
    HWND  pages[kNavCount] = {};
    int   activePage       = 0;
    int   hoverNav         = -1;
    HWND  lblStatus        = nullptr;
    HWND  btnSave          = nullptr;
    HWND  btnReboot        = nullptr;
    HICON hSidebarIcon     = nullptr;
    int   sidebarIconPx    = 0;
};

MainWindowState* g_MainState = nullptr;

RECT GetNavItemRect(const rpw::ui::AppTheme& t, int index) {
    int top = rpw::ui::Sx(t, 82 + index * 44);
    RECT r = {
        rpw::ui::Sx(t, 12),
        top,
        rpw::ui::Sx(t, kSidebarW - 12),
        top + rpw::ui::Sx(t, 38)
    };
    return r;
}

int HitTestNav(const MainWindowState* ms, POINT pt) {
    for (int i = 0; i < kNavCount; ++i) {
        RECT r = GetNavItemRect(ms->app.theme, i);
        if (PtInRect(&r, pt)) {
            return i;
        }
    }
    return -1;
}

void PaintMainChrome(MainWindowState* ms, HWND hwnd, HDC hdc) {
    RECT rc = {};
    GetClientRect(hwnd, &rc);
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0 || ms == nullptr) {
        return;
    }

    const auto& t = ms->app.theme;
    int sideW = rpw::ui::Sx(t, kSidebarW);
    int barH  = rpw::ui::Sx(t, kBottomBarH);

    HDC memDc = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, w, h);
    HGDIOBJ oldBmp = SelectObject(memDc, bmp);

    RECT sideRc = { 0, 0, sideW, h };
    FillRect(memDc, &sideRc, t.brSidebarBg);

    RECT contentRc = { sideW, 0, w, max(0, h - barH) };
    FillRect(memDc, &contentRc, t.brWindowBg);

    RECT barRc = { sideW, max(0, h - barH), w, h };
    FillRect(memDc, &barRc, t.brBottomBarBg);

    {
        Gdiplus::Graphics g(memDc);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);

        auto gpClr = [](COLORREF c, BYTE a = 255) {
            return Gdiplus::Color(a, GetRValue(c), GetGValue(c), GetBValue(c));
        };

        auto addRound = [](Gdiplus::GraphicsPath& path, float x, float y, float rw, float rh, float rad) {
            float d = rad * 2.0f;
            path.Reset();
            path.AddArc(x, y, d, d, 180.0f, 90.0f);
            path.AddArc(x + rw - d, y, d, d, 270.0f, 90.0f);
            path.AddArc(x + rw - d, y + rh - d, d, d, 0.0f, 90.0f);
            path.AddArc(x, y + rh - d, d, d, 90.0f, 90.0f);
            path.CloseFigure();
        };

        // Sidebar app icon (fallback to rounded Raspberry badge if icon unavailable)
        if (ms->hSidebarIcon == nullptr) {
            float bx = static_cast<float>(rpw::ui::Sx(t, 18));
            float by = static_cast<float>(rpw::ui::Sx(t, 20));
            float bs = static_cast<float>(rpw::ui::Sx(t, 30));
            Gdiplus::GraphicsPath badgePath;
            addRound(badgePath, bx, by, bs, bs, static_cast<float>(rpw::ui::Sx(t, 7)));
            Gdiplus::SolidBrush badgeBr(gpClr(t.clrRaspberry));
            g.FillPath(&badgeBr, &badgePath);
        }

        // Vertical divider between sidebar and content + top border on bottom bar
        Gdiplus::Pen linePen(gpClr(t.clrCardBorder), 1.0f);
        g.DrawLine(&linePen, static_cast<float>(sideW - 1), 0.0f, static_cast<float>(sideW - 1), static_cast<float>(h));
        g.DrawLine(&linePen, static_cast<float>(sideW), static_cast<float>(h - barH), static_cast<float>(w), static_cast<float>(h - barH));

        // Navigation pills
        for (int i = 0; i < kNavCount; ++i) {
            RECT nr = GetNavItemRect(t, i);
            bool active = (i == ms->activePage);
            bool hovered = (i == ms->hoverNav);

            if (active || hovered) {
                Gdiplus::GraphicsPath pill;
                addRound(pill,
                         static_cast<float>(nr.left),
                         static_cast<float>(nr.top),
                         static_cast<float>(nr.right - nr.left),
                         static_cast<float>(nr.bottom - nr.top),
                         static_cast<float>(rpw::ui::Sx(t, 6)));
                Gdiplus::SolidBrush pillBr(gpClr(active ? t.clrActivePill : t.clrHover));
                g.FillPath(&pillBr, &pill);

                if (active) {
                    Gdiplus::Pen pillBd(gpClr(t.clrCardBorder), 1.0f);
                    g.DrawPath(&pillBd, &pill);

                    // Left active accent indicator bar
                    float ax = static_cast<float>(nr.left + rpw::ui::Sx(t, 4));
                    float ay = static_cast<float>(nr.top + rpw::ui::Sx(t, 9));
                    float aw = static_cast<float>(rpw::ui::Sx(t, 3));
                    float ah = static_cast<float>(nr.bottom - nr.top - rpw::ui::Sx(t, 18));
                    Gdiplus::GraphicsPath ind;
                    addRound(ind, ax, ay, aw, ah, aw * 0.5f);
                    Gdiplus::SolidBrush indBr(gpClr(t.clrAccent));
                    g.FillPath(&indBr, &ind);
                }
            }
        }
    }

    SetBkMode(memDc, TRANSPARENT);
    HGDIOBJ oldFont = SelectObject(memDc, t.fontRowTitle);

    // Sidebar app icon or fallback badge text ("Pi")
    if (ms->hSidebarIcon != nullptr) {
        int ix = rpw::ui::Sx(t, 16);
        int iy = rpw::ui::Sx(t, 18);
        int is = ms->sidebarIconPx > 0 ? ms->sidebarIconPx : rpw::ui::Sx(t, 34);
        DrawIconEx(memDc, ix, iy, ms->hSidebarIcon, is, is, 0, nullptr, DI_NORMAL);
    } else {
        SetTextColor(memDc, RGB(255, 255, 255));
        RECT rBadge = { rpw::ui::Sx(t, 18), rpw::ui::Sx(t, 20), rpw::ui::Sx(t, 48), rpw::ui::Sx(t, 50) };
        DrawTextW(memDc, L"Pi", -1, &rBadge, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    }

    // App brand title + subtitle
    SelectObject(memDc, t.fontSidebarHdr);
    SetTextColor(memDc, t.clrText);
    RECT rAppTitle = { rpw::ui::Sx(t, 58), rpw::ui::Sx(t, 16), sideW - rpw::ui::Sx(t, 10), rpw::ui::Sx(t, 38) };
    DrawTextW(memDc, L"RasPutWin", -1, &rAppTitle, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    SelectObject(memDc, t.fontCaption);
    SetTextColor(memDc, t.clrMuted);
    RECT rAppSub = { rpw::ui::Sx(t, 58), rpw::ui::Sx(t, 36), sideW - rpw::ui::Sx(t, 10), rpw::ui::Sx(t, 54) };
    const wchar_t* subText = ms->app.hw.sidebarSubtitle.empty()
                             ? L"Raspberry Pi 5"
                             : ms->app.hw.sidebarSubtitle.c_str();
    DrawTextW(memDc, subText, -1, &rAppSub, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);

    // Nav labels
    for (int i = 0; i < kNavCount; ++i) {
        RECT nr = GetNavItemRect(t, i);
        bool active = (i == ms->activePage);
        SelectObject(memDc, active ? t.fontRowTitle : t.fontBody);
        SetTextColor(memDc, active ? t.clrText : t.clrMuted);
        RECT rText = { nr.left + rpw::ui::Sx(t, 16), nr.top, nr.right - rpw::ui::Sx(t, 10), nr.bottom };
        DrawTextW(memDc, kNavLabels[i], -1, &rText, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    }

    // Sidebar version caption
    SelectObject(memDc, t.fontCaption);
    SetTextColor(memDc, t.clrMuted);
    RECT rVer = { rpw::ui::Sx(t, 18), h - rpw::ui::Sx(t, 30), sideW - rpw::ui::Sx(t, 12), h - rpw::ui::Sx(t, 12) };
    DrawTextW(memDc, L"Version " IDM_APP_VERSION_WSTR, -1, &rVer, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    SelectObject(memDc, oldFont);
    BitBlt(hdc, 0, 0, w, h, memDc, 0, 0, SRCCOPY);
    SelectObject(memDc, oldBmp);
    DeleteObject(bmp);
    DeleteDC(memDc);
}

void SwitchPage(MainWindowState* ms, int pageIdx) {
    if (pageIdx < 0 || pageIdx >= kNavCount) {
        return;
    }
    ms->activePage = pageIdx;
    for (int i = 0; i < kNavCount; ++i) {
        if (ms->pages[i] != nullptr) {
            ShowWindow(ms->pages[i], (i == pageIdx) ? SW_SHOW : SW_HIDE);
        }
    }
    if (ms->pages[pageIdx] != nullptr) {
        SendMessageW(ms->pages[pageIdx], rpw::ui::WM_RPW_PAGE_ACTIVATED, 0, 0);
    }
    InvalidateRect(ms->app.mainHwnd, nullptr, FALSE);
}

void LayoutMainWindow(MainWindowState* ms, HWND hwnd) {
    RECT rc = {};
    GetClientRect(hwnd, &rc);
    const auto& t = ms->app.theme;

    int sideW    = rpw::ui::Sx(t, kSidebarW);
    int barH     = rpw::ui::Sx(t, kBottomBarH);
    int contentW = max(0, static_cast<int>(rc.right - sideW));
    int contentH = max(0, static_cast<int>(rc.bottom - barH));

    for (int i = 0; i < kNavCount; ++i) {
        if (ms->pages[i] != nullptr) {
            MoveWindow(ms->pages[i], sideW, 0, contentW, contentH, TRUE);
        }
    }

    int pad      = rpw::ui::Sx(t, 28);
    int btnSaveW = rpw::ui::Sx(t, 124);
    int btnRbtW  = rpw::ui::Sx(t, 118);
    int btnH     = rpw::ui::Sx(t, 30);
    int btnY     = contentH + (barH - btnH) / 2;

    int saveX = static_cast<int>(rc.right) - pad - btnSaveW;
    int rbtX  = saveX - rpw::ui::Sx(t, 10) - btnRbtW;

    if (ms->btnSave != nullptr) {
        MoveWindow(ms->btnSave, saveX, btnY, btnSaveW, btnH, TRUE);
    }
    if (ms->btnReboot != nullptr) {
        MoveWindow(ms->btnReboot, rbtX, btnY, btnRbtW, btnH, TRUE);
    }

    int statusRight = ms->app.rebootRequired ? (rbtX - rpw::ui::Sx(t, 12)) : (saveX - rpw::ui::Sx(t, 12));
    int statusX     = sideW + pad;
    if (ms->lblStatus != nullptr) {
        MoveWindow(ms->lblStatus,
                   statusX,
                   contentH + (barH - rpw::ui::Sx(t, 20)) / 2,
                   max(60, statusRight - statusX),
                   rpw::ui::Sx(t, 20), TRUE);
    }
}

void TriggerSystemReboot(HWND hwnd) {
    if (MessageBoxW(hwnd,
                    L"Restart your Raspberry Pi 5 now to apply the saved settings?",
                    L"Restart Raspberry Pi 5",
                    MB_YESNO | MB_ICONQUESTION) != IDYES)
    {
        return;
    }

    HANDLE hToken = nullptr;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &hToken)) {
        TOKEN_PRIVILEGES tp = {};
        if (LookupPrivilegeValueW(nullptr, SE_SHUTDOWN_NAME, &tp.Privileges[0].Luid)) {
            tp.PrivilegeCount = 1;
            tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
            AdjustTokenPrivileges(hToken, FALSE, &tp, sizeof(tp), nullptr, nullptr);
        }
        CloseHandle(hToken);
    }

    if (!InitiateSystemShutdownExW(
            nullptr,
            const_cast<LPWSTR>(L"RasPutWin Configuration applying Raspberry Pi 5 settings."),
            0, FALSE, TRUE,
            SHTDN_REASON_MAJOR_HARDWARE | SHTDN_REASON_MINOR_RECONFIG))
    {
        MessageBoxW(hwnd,
                    (L"Restart failed: " + rpw::FormatWin32Error(GetLastError())).c_str(),
                    L"Restart Failed", MB_OK | MB_ICONERROR);
    }
}

LRESULT CALLBACK MainWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* ms = reinterpret_cast<MainWindowState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));

    switch (msg) {
        case WM_CREATE: {
            ms = new MainWindowState();
            g_MainState = ms;
            ms->app.mainHwnd = hwnd;
            rpw::ui::InitTheme(ms->app.theme, hwnd);
            rpw::ui::ApplyDwmTitleBarTheme(hwnd, ms->app.theme.darkMode);
            ms->sidebarIconPx = rpw::ui::Sx(ms->app.theme, 34);
            ms->hSidebarIcon = static_cast<HICON>(LoadImageW(
                GetModuleHandleW(nullptr),
                MAKEINTRESOURCEW(IDI_APP_ICON),
                IMAGE_ICON,
                ms->sidebarIconPx,
                ms->sidebarIconPx,
                LR_DEFAULTCOLOR));
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(ms));

#ifdef RPW_UI_PREVIEW
            ms->app.LoadPreviewMockData();
#else
            ms->app.LoadInitialState();
#endif

            const auto& t = ms->app.theme;
            ms->pages[0] = rpw::ui::CreatePageSystem(hwnd, &ms->app);
            ms->pages[1] = rpw::ui::CreatePageBoot(hwnd, &ms->app);
            ms->pages[2] = rpw::ui::CreatePageDisplay(hwnd, &ms->app);
            ms->pages[3] = rpw::ui::CreatePageInterfaces(hwnd, &ms->app);

            ms->lblStatus = CreateWindowExW(
                0, L"STATIC", L"Ready.",
                WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX,
                0, 0, 200, 20, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdStatusLbl)),
                GetModuleHandleW(nullptr), nullptr);
            SendMessageW(ms->lblStatus, WM_SETFONT, reinterpret_cast<WPARAM>(t.fontBody), TRUE);

            ms->btnSave   = rpw::ui::CreateButton(hwnd, t, L"Save Changes", 0, 0, 124, 30, kIdBtnSave, BS_DEFPUSHBUTTON);
            ms->btnReboot = rpw::ui::CreateButton(hwnd, t, L"Restart Now",  0, 0, 118, 30, kIdBtnReboot);

            EnableWindow(ms->btnSave, FALSE);
            ShowWindow(ms->btnReboot, SW_HIDE);

            LayoutMainWindow(ms, hwnd);
            SwitchPage(ms, 0);
            return 0;
        }

        case WM_GETMINMAXINFO: {
            auto* mmi = reinterpret_cast<MINMAXINFO*>(lParam);
            UINT dpi = (hwnd != nullptr) ? GetDpiForWindow(hwnd) : 96u;
            if (dpi == 0u) dpi = 96u;
            mmi->ptMinTrackSize.x = MulDiv(740, static_cast<int>(dpi), 96);
            mmi->ptMinTrackSize.y = MulDiv(500, static_cast<int>(dpi), 96);
            return 0;
        }

        case WM_MOUSEWHEEL:
            if (ms != nullptr && ms->activePage >= 0 && ms->activePage < kNavCount &&
                ms->pages[ms->activePage] != nullptr)
            {
                SendMessageW(ms->pages[ms->activePage], WM_MOUSEWHEEL, wParam, lParam);
                return 0;
            }
            break;

        case WM_SIZE:
            if (ms != nullptr) {
                LayoutMainWindow(ms, hwnd);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;

        case WM_PAINT: {
            PAINTSTRUCT ps = {};
            HDC hdc = BeginPaint(hwnd, &ps);
            PaintMainChrome(ms, hwnd, hdc);
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_PRINTCLIENT:
            PaintMainChrome(ms, hwnd, reinterpret_cast<HDC>(wParam));
            return 0;

        case WM_ERASEBKGND:
            return 1;

        case WM_MOUSEMOVE:
            if (ms != nullptr) {
                POINT pt = { static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)) };
                int hit = HitTestNav(ms, pt);
                if (hit != ms->hoverNav) {
                    ms->hoverNav = hit;
                    TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 };
                    TrackMouseEvent(&tme);
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
            }
            return 0;

        case WM_MOUSELEAVE:
            if (ms != nullptr && ms->hoverNav != -1) {
                ms->hoverNav = -1;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;

        case WM_LBUTTONUP:
            if (ms != nullptr) {
                POINT pt = { static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)) };
                int hit = HitTestNav(ms, pt);
                if (hit >= 0) {
                    SwitchPage(ms, hit);
                }
            }
            return 0;

        case WM_KEYDOWN:
            if (ms != nullptr && (GetKeyState(VK_CONTROL) & 0x8000) != 0) {
                if (wParam >= '1' && wParam <= '4') {
                    SwitchPage(ms, static_cast<int>(wParam - '1'));
                    return 0;
                }
            }
            break;

        case WM_COMMAND:
            if (ms != nullptr) {
                int id = LOWORD(wParam);
                if (id == kIdBtnSave) {
                    ms->app.SaveAllChanges(hwnd);
                } else if (id == kIdBtnReboot) {
                    TriggerSystemReboot(hwnd);
                }
            }
            return 0;

        case WM_CTLCOLORSTATIC:
            if (ms != nullptr) {
                HDC hdc = reinterpret_cast<HDC>(wParam);
                SetTextColor(hdc, ms->app.theme.clrMuted);
                SetBkColor(hdc, ms->app.theme.clrBottomBar);
                return reinterpret_cast<LRESULT>(ms->app.theme.brBottomBarBg);
            }
            break;

        case WM_CLOSE:
            if (ms != nullptr && ms->app.IsDirty()) {
                int ans = MessageBoxW(
                    hwnd,
                    L"Save your changes before closing?",
                    L"Unsaved Changes",
                    MB_YESNOCANCEL | MB_ICONQUESTION);
                if (ans == IDCANCEL) {
                    return 0;
                }
                if (ans == IDYES && !ms->app.SaveAllChanges(hwnd)) {
                    return 0;
                }
            }
            DestroyWindow(hwnd);
            return 0;

        case WM_DESTROY:
            if (ms != nullptr) {
                if (ms->hSidebarIcon != nullptr) {
                    DestroyIcon(ms->hSidebarIcon);
                    ms->hSidebarIcon = nullptr;
                }
                rpw::ui::DestroyTheme(ms->app.theme);
                delete ms;
                g_MainState = nullptr;
                SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            }
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

#ifdef RPW_UI_PREVIEW
int GetEncoderClsid(const WCHAR* format, CLSID* pClsid) {
    UINT num = 0, size = 0;
    Gdiplus::GetImageEncodersSize(&num, &size);
    if (size == 0) return -1;
    std::vector<BYTE> buf(size);
    auto* pInfo = reinterpret_cast<Gdiplus::ImageCodecInfo*>(buf.data());
    Gdiplus::GetImageEncoders(num, size, pInfo);
    for (UINT j = 0; j < num; ++j) {
        if (wcscmp(pInfo[j].MimeType, format) == 0) {
            *pClsid = pInfo[j].Clsid;
            return static_cast<int>(j);
        }
    }
    return -1;
}

void CapturePreviewPngs(HWND hwnd, MainWindowState* ms, const wchar_t* outDir) {
    static const wchar_t* names[kNavCount] = { L"01_system.png", L"02_boot.png", L"03_display.png", L"04_interfaces.png" };
    CLSID pngClsid = {};
    if (GetEncoderClsid(L"image/png", &pngClsid) < 0) return;

    CreateDirectoryW(outDir, nullptr);
    for (int i = 0; i < kNavCount; ++i) {
        SwitchPage(ms, i);
        UpdateWindow(hwnd);
        if (ms->pages[i]) UpdateWindow(ms->pages[i]);

        RECT wr = {};
        GetWindowRect(hwnd, &wr);
        int ww = wr.right - wr.left;
        int wh = wr.bottom - wr.top;
        HDC scrDc = GetDC(nullptr);
        HDC memDc = CreateCompatibleDC(scrDc);
        HBITMAP bmp = CreateCompatibleBitmap(scrDc, ww, wh);
        HGDIOBJ old = SelectObject(memDc, bmp);
        PrintWindow(hwnd, memDc, 2 /* PW_RENDERFULLCONTENT */);
        SelectObject(memDc, old);

        Gdiplus::Bitmap gdipBmp(bmp, nullptr);
        std::wstring path = std::wstring(outDir) + L"\\" + names[i];
        gdipBmp.Save(path.c_str(), &pngClsid, nullptr);

        DeleteObject(bmp);
        DeleteDC(memDc);
        ReleaseDC(nullptr, scrDc);
    }
}
#endif

} // namespace

namespace rpw::ui {

void AppContext::UpdateActionBar() {
    if (g_MainState == nullptr) return;
    if (g_MainState->btnSave != nullptr) {
        EnableWindow(g_MainState->btnSave, IsDirty() ? TRUE : FALSE);
    }
    if (g_MainState->btnReboot != nullptr) {
        ShowWindow(g_MainState->btnReboot, rebootRequired ? SW_SHOW : SW_HIDE);
    }
    LayoutMainWindow(g_MainState, mainHwnd);
}

void AppContext::SetStatus(const std::wstring& text) {
    if (g_MainState != nullptr && g_MainState->lblStatus != nullptr) {
        SetWindowTextW(g_MainState->lblStatus, text.c_str());
    }
}

void AppContext::MarkRebootRequired(const std::wstring& reason) {
    rebootRequired = true;
    SetStatus(reason);
    UpdateActionBar();
}

} // namespace rpw::ui

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR cmdLine, int nCmdShow) {
    if (cmdLine != nullptr && wcsstr(cmdLine, L"--dump") != nullptr) {
        return rpw::RunCliDumpMode();
    }

    INITCOMMONCONTROLSEX icc = {};
    icc.dwSize = sizeof(icc);
    icc.dwICC  = ICC_STANDARD_CLASSES | ICC_WIN95_CLASSES;
    InitCommonControlsEx(&icc);

    WNDCLASSEXW wc = {};
    wc.cbSize        = sizeof(wc);
    wc.lpfnWndProc   = MainWndProc;
    wc.hInstance     = hInstance;
    wc.hIcon         = static_cast<HICON>(LoadImageW(
        hInstance, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON,
        GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR));
    wc.hIconSm       = static_cast<HICON>(LoadImageW(
        hInstance, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR));
    wc.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"RasPutWinConfigMainWnd";
    if (!RegisterClassExW(&wc)) {
        return 1;
    }

    UINT dpi = GetDpiForSystem();
    if (dpi == 0u) dpi = 96u;
    int desiredW = MulDiv(880, static_cast<int>(dpi), 96);
    int desiredH = MulDiv(756, static_cast<int>(dpi), 96);

    RECT workRc = { 0, 0, 1280, 720 };
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &workRc, 0);
    int workW  = max(640, static_cast<int>(workRc.right - workRc.left));
    int workH  = max(480, static_cast<int>(workRc.bottom - workRc.top));
    int margin = MulDiv(24, static_cast<int>(dpi), 96);

    int w = min(desiredW, max(MulDiv(740, static_cast<int>(dpi), 96), workW - margin));
    int h = min(desiredH, max(MulDiv(500, static_cast<int>(dpi), 96), workH - margin));
    int x = workRc.left + max(0, (workW - w) / 2);
    int y = workRc.top  + max(0, (workH - h) / 2);

    HWND hwnd = CreateWindowExW(
        0,
        L"RasPutWinConfigMainWnd",
        L"RasPutWin Configuration",
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        x, y, w, h,
        nullptr, nullptr, hInstance, nullptr);
    if (hwnd == nullptr) {
        return 1;
    }

#ifdef RPW_UI_PREVIEW
    if (cmdLine != nullptr) {
        const wchar_t* arg = wcsstr(cmdLine, L"--preview-dir=");
        if (arg != nullptr && g_MainState != nullptr) {
            ShowWindow(hwnd, SW_SHOWNOACTIVATE);
            UpdateWindow(hwnd);
            CapturePreviewPngs(hwnd, g_MainState, arg + 14);
            DestroyWindow(hwnd);
            return 0;
        }
    }
#endif

    ShowWindow(hwnd, nCmdShow);
    UpdateWindow(hwnd);

    MSG msg = {};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    return static_cast<int>(msg.wParam);
}
