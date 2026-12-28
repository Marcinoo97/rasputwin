/*
 * RasPutWin Config - Fluent Win32 + GDI+ Theme, Pill Toggle Control, Card Painter & AppModel
 *
 * Copyright (c) 2026, RasPutWin Project.
 * SPDX-License-Identifier: BSD-2-Clause-Patent
 */

#include "ui_theme.h"

#include <algorithm>
#include <commctrl.h>
#include <dwmapi.h>
#include <objidl.h>

using std::min;
using std::max;
#include <gdiplus.h>

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "gdiplus.lib")

namespace rpw::ui {

namespace {

ULONG_PTR g_GdipToken = 0;
int       g_GdipRefs  = 0;

void EnsureGdiPlus() {
    if (g_GdipRefs == 0) {
        Gdiplus::GdiplusStartupInput input;
        Gdiplus::GdiplusStartup(&g_GdipToken, &input, nullptr);
    }
    ++g_GdipRefs;
}

void ReleaseGdiPlus() {
    if (g_GdipRefs > 0) {
        --g_GdipRefs;
        if (g_GdipRefs == 0 && g_GdipToken != 0) {
            Gdiplus::GdiplusShutdown(g_GdipToken);
            g_GdipToken = 0;
        }
    }
}

bool IsSystemDarkMode() {
    DWORD val = 1;
    DWORD cb = sizeof(val);
    if (RegGetValueW(
            HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
            L"AppsUseLightTheme",
            RRF_RT_REG_DWORD,
            nullptr,
            &val,
            &cb) == ERROR_SUCCESS)
    {
        return (val == 0);
    }
    return false;
}

HFONT MakeFont(UINT dpi, int ptTenths, int weight, const wchar_t* face) {
    int height = -MulDiv(ptTenths, static_cast<int>(dpi), 720);
    return CreateFontW(
        height, 0, 0, 0, weight, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, face);
}

Gdiplus::Color ToGpColor(COLORREF c, BYTE alpha = 255) {
    return Gdiplus::Color(alpha, GetRValue(c), GetGValue(c), GetBValue(c));
}

void AddRoundRectPath(Gdiplus::GraphicsPath& path, float x, float y, float w, float h, float r) {
    float d = r * 2.0f;
    if (d > w) d = w;
    if (d > h) d = h;
    path.Reset();
    path.AddArc(x, y, d, d, 180.0f, 90.0f);
    path.AddArc(x + w - d, y, d, d, 270.0f, 90.0f);
    path.AddArc(x + w - d, y + h - d, d, d, 0.0f, 90.0f);
    path.AddArc(x, y + h - d, d, d, 90.0f, 90.0f);
    path.CloseFigure();
}

// ---------------------------------------------------------------------------
// Custom Anti-Aliased Pill Toggle Switch Control
// ---------------------------------------------------------------------------
struct ToggleState {
    AppTheme* theme   = nullptr;
    bool      checked = false;
    bool      hovered = false;
    bool      focused = false;
};

void PaintToggle(HWND hwnd, HDC hdc, ToggleState* ts) {
    RECT rc = {};
    GetClientRect(hwnd, &rc);
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0 || ts == nullptr || ts->theme == nullptr) {
        return;
    }

    const AppTheme& t = *ts->theme;
    HDC memDc = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, w, h);
    HGDIOBJ oldBmp = SelectObject(memDc, bmp);

    FillRect(memDc, &rc, t.brCardBg);

    {
        Gdiplus::Graphics g(memDc);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);

        float pad = 1.5f;
        float tw  = static_cast<float>(w) - 2.0f * pad;
        float th  = static_cast<float>(h) - 2.0f * pad;
        float tr  = th * 0.5f;

        Gdiplus::GraphicsPath trackPath;
        AddRoundRectPath(trackPath, pad, pad, tw, th, tr);

        bool enabled = IsWindowEnabled(hwnd) != FALSE;
        if (ts->checked) {
            COLORREF fillClr = t.clrAccent;
            if (!enabled) {
                fillClr = t.clrMuted;
            } else if (ts->hovered) {
                fillClr = t.darkMode ? RGB(120, 215, 255) : RGB(0, 120, 215);
            }
            Gdiplus::SolidBrush trackBr(ToGpColor(fillClr));
            g.FillPath(&trackBr, &trackPath);

            float kSize = th - 6.0f;
            float kx = pad + tw - 3.0f - kSize;
            float ky = pad + 3.0f;
            Gdiplus::SolidBrush knobBr(ToGpColor(t.darkMode ? RGB(24, 24, 24) : RGB(255, 255, 255)));
            g.FillEllipse(&knobBr, kx, ky, kSize, kSize);
        } else {
            COLORREF bgClr = ts->hovered ? (t.darkMode ? RGB(58, 58, 58) : RGB(236, 238, 242))
                                         : t.clrCardBg;
            COLORREF bdClr = enabled ? (t.darkMode ? RGB(148, 148, 148) : RGB(130, 136, 146))
                                     : t.clrCardBorder;
            Gdiplus::SolidBrush trackBr(ToGpColor(bgClr));
            g.FillPath(&trackBr, &trackPath);
            Gdiplus::Pen trackPen(ToGpColor(bdClr), 1.35f);
            g.DrawPath(&trackPen, &trackPath);

            float kSize = th - 8.0f;
            float kx = pad + 4.0f;
            float ky = pad + 4.0f;
            COLORREF knobClr = enabled ? (t.darkMode ? RGB(212, 212, 212) : RGB(94, 99, 108))
                                       : t.clrCardBorder;
            Gdiplus::SolidBrush knobBr(ToGpColor(knobClr));
            g.FillEllipse(&knobBr, kx, ky, kSize, kSize);
        }

        if (ts->focused) {
            Gdiplus::Pen focusPen(ToGpColor(t.clrAccent, 160), 1.0f);
            Gdiplus::GraphicsPath fp;
            AddRoundRectPath(fp, 0.5f, 0.5f, static_cast<float>(w) - 1.0f, static_cast<float>(h) - 1.0f, tr + 1.0f);
            g.DrawPath(&focusPen, &fp);
        }
    }

    BitBlt(hdc, 0, 0, w, h, memDc, 0, 0, SRCCOPY);
    SelectObject(memDc, oldBmp);
    DeleteObject(bmp);
    DeleteDC(memDc);
}

LRESULT CALLBACK ToggleWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* ts = reinterpret_cast<ToggleState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));

    switch (msg) {
        case WM_CREATE: {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
            ts = new ToggleState();
            ts->theme = reinterpret_cast<AppTheme*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(ts));
            return 0;
        }

        case WM_PAINT: {
            PAINTSTRUCT ps = {};
            HDC hdc = BeginPaint(hwnd, &ps);
            PaintToggle(hwnd, hdc, ts);
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_PRINTCLIENT:
            PaintToggle(hwnd, reinterpret_cast<HDC>(wParam), ts);
            return 0;

        case WM_ERASEBKGND:
            return 1;

        case WM_MOUSEMOVE:
            if (ts != nullptr && !ts->hovered) {
                ts->hovered = true;
                TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 };
                TrackMouseEvent(&tme);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;

        case WM_MOUSELEAVE:
            if (ts != nullptr && ts->hovered) {
                ts->hovered = false;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;

        case WM_SETFOCUS:
            if (ts != nullptr) { ts->focused = true; InvalidateRect(hwnd, nullptr, FALSE); }
            return 0;

        case WM_KILLFOCUS:
            if (ts != nullptr) { ts->focused = false; InvalidateRect(hwnd, nullptr, FALSE); }
            return 0;

        case WM_ENABLE:
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;

        case WM_LBUTTONUP:
            if (ts != nullptr && IsWindowEnabled(hwnd)) {
                ts->checked = !ts->checked;
                InvalidateRect(hwnd, nullptr, FALSE);
                SendMessageW(GetParent(hwnd), WM_COMMAND,
                             MAKEWPARAM(GetDlgCtrlID(hwnd), BN_CLICKED),
                             reinterpret_cast<LPARAM>(hwnd));
            }
            return 0;

        case WM_KEYDOWN:
            if (ts != nullptr && wParam == VK_SPACE && IsWindowEnabled(hwnd)) {
                ts->checked = !ts->checked;
                InvalidateRect(hwnd, nullptr, FALSE);
                SendMessageW(GetParent(hwnd), WM_COMMAND,
                             MAKEWPARAM(GetDlgCtrlID(hwnd), BN_CLICKED),
                             reinterpret_cast<LPARAM>(hwnd));
                return 0;
            }
            break;

        case WM_GETDLGCODE:
            return DLGC_WANTCHARS;

        case WM_DESTROY:
            delete ts;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

int Sx(const AppTheme& theme, int px) {
    return MulDiv(px, static_cast<int>(theme.dpi), 96);
}

void ApplyDwmTitleBarTheme(HWND hwnd, bool darkMode) {
    BOOL dark = darkMode ? TRUE : FALSE;
    DwmSetWindowAttribute(hwnd, 20, &dark, sizeof(dark));
    DWORD corner = 2; // DWMWCP_ROUND
    DwmSetWindowAttribute(hwnd, 33, &corner, sizeof(corner));
}

void InitTheme(AppTheme& t, HWND hwnd) {
    DestroyTheme(t);
    EnsureGdiPlus();

    t.dpi = (hwnd != nullptr) ? GetDpiForWindow(hwnd) : 96u;
    if (t.dpi == 0u) {
        t.dpi = 96u;
    }
    t.darkMode = IsSystemDarkMode();

    t.fontSidebarHdr = MakeFont(t.dpi, 135, FW_SEMIBOLD, L"Segoe UI Variable Display");
    t.fontPageTitle  = MakeFont(t.dpi, 160, FW_SEMIBOLD, L"Segoe UI Variable Display");
    t.fontCardHeader = MakeFont(t.dpi, 100, FW_SEMIBOLD, L"Segoe UI Variable Text");
    t.fontRowTitle   = MakeFont(t.dpi, 98,  FW_SEMIBOLD, L"Segoe UI Variable Text");
    t.fontBody       = MakeFont(t.dpi, 95,  FW_NORMAL,   L"Segoe UI Variable Text");
    t.fontCaption    = MakeFont(t.dpi, 85,  FW_NORMAL,   L"Segoe UI Variable Text");

    if (t.darkMode) {
        t.clrWindowBg   = RGB(32, 32, 32);
        t.clrSidebar    = RGB(25, 25, 25);
        t.clrCardBg     = RGB(43, 43, 43);
        t.clrCardBorder = RGB(62, 62, 62);
        t.clrDivider    = RGB(54, 54, 54);
        t.clrBottomBar  = RGB(29, 29, 29);
        t.clrHover      = RGB(52, 52, 52);
        t.clrActivePill = RGB(45, 45, 45);
        t.clrText       = RGB(244, 244, 244);
        t.clrMuted      = RGB(168, 168, 168);
        t.clrAccent     = RGB(96, 205, 255);
        t.clrRaspberry  = RGB(225, 48, 96);
        t.clrGood       = RGB(108, 203, 95);
        t.clrWarn       = RGB(252, 225, 0);
    } else {
        t.clrWindowBg   = RGB(243, 244, 246);
        t.clrSidebar    = RGB(235, 238, 243);
        t.clrCardBg     = RGB(255, 255, 255);
        t.clrCardBorder = RGB(224, 227, 233);
        t.clrDivider    = RGB(239, 241, 245);
        t.clrBottomBar  = RGB(248, 249, 251);
        t.clrHover      = RGB(226, 231, 239);
        t.clrActivePill = RGB(255, 255, 255);
        t.clrText       = RGB(26, 26, 26);
        t.clrMuted      = RGB(104, 109, 118);
        t.clrAccent     = RGB(0, 103, 192);
        t.clrRaspberry  = RGB(197, 26, 74);
        t.clrGood       = RGB(16, 124, 65);
        t.clrWarn       = RGB(180, 83, 9);
    }

    t.brWindowBg    = CreateSolidBrush(t.clrWindowBg);
    t.brSidebarBg   = CreateSolidBrush(t.clrSidebar);
    t.brCardBg      = CreateSolidBrush(t.clrCardBg);
    t.brBottomBarBg = CreateSolidBrush(t.clrBottomBar);
}

void DestroyTheme(AppTheme& t) {
    auto freeObj = [](auto& h) {
        if (h != nullptr) {
            DeleteObject(h);
            h = nullptr;
        }
    };
    freeObj(t.fontSidebarHdr);
    freeObj(t.fontPageTitle);
    freeObj(t.fontCardHeader);
    freeObj(t.fontRowTitle);
    freeObj(t.fontBody);
    freeObj(t.fontCaption);
    freeObj(t.brWindowBg);
    freeObj(t.brSidebarBg);
    freeObj(t.brCardBg);
    freeObj(t.brBottomBarBg);
    ReleaseGdiPlus();
}

void GetCardBounds(const RECT& clientRc, const AppTheme& t, int& outLeft, int& outRight) {
    int pad = Sx(t, 28);
    int w = clientRc.right - clientRc.left;
    int maxW = Sx(t, 760);
    int cardW = std::min(std::max(w - 2 * pad, Sx(t, 360)), maxW);
    outLeft  = pad;
    outRight = outLeft + cardW;
}

int CalcCardsContentHeight(const AppTheme& t, const std::vector<CardSectionDesc>& cards) {
    int maxBottom = Sx(t, 96);
    for (const auto& sec : cards) {
        int h = Sx(t, sec.topY + 24);
        for (const auto& r : sec.rows) {
            h += Sx(t, r.heightPx);
        }
        if (h > maxBottom) {
            maxBottom = h;
        }
    }
    return maxBottom + Sx(t, 24);
}

void UpdatePageScrollRange(HWND hwnd, PageScrollState& sc, int contentHeightPx) {
    if (sc.updatingSb || hwnd == nullptr) {
        return;
    }
    sc.updatingSb = true;

    RECT rc = {};
    GetClientRect(hwnd, &rc);
    int clientH = std::max(0, static_cast<int>(rc.bottom - rc.top));
    int newMax  = std::max(0, contentHeightPx - clientH);

    if (newMax > 0) {
        ShowScrollBar(hwnd, SB_VERT, TRUE);
        GetClientRect(hwnd, &rc);
        clientH = std::max(0, static_cast<int>(rc.bottom - rc.top));
        newMax  = std::max(0, contentHeightPx - clientH);
    } else {
        ShowScrollBar(hwnd, SB_VERT, FALSE);
    }

    sc.maxY    = newMax;
    sc.scrollY = std::clamp(sc.scrollY, 0, sc.maxY);

    if (sc.maxY > 0) {
        SCROLLINFO si = {};
        si.cbSize = sizeof(si);
        si.fMask  = SIF_RANGE | SIF_PAGE | SIF_POS;
        si.nMin   = 0;
        si.nMax   = std::max(0, contentHeightPx - 1);
        si.nPage  = static_cast<UINT>(std::max(1, clientH));
        si.nPos   = sc.scrollY;
        SetScrollInfo(hwnd, SB_VERT, &si, TRUE);
    }

    sc.updatingSb = false;
}

bool HandlePageScrollMsg(HWND hwnd, UINT msg, WPARAM wParam, const AppTheme& t, PageScrollState& sc) {
    if (sc.maxY <= 0) {
        return false;
    }
    int nextY = sc.scrollY;
    int lineStep = Sx(t, 36);
    RECT rc = {};
    GetClientRect(hwnd, &rc);
    int pageStep = std::max(lineStep, static_cast<int>(rc.bottom - rc.top) - lineStep);

    if (msg == WM_MOUSEWHEEL) {
        short delta = GET_WHEEL_DELTA_WPARAM(wParam);
        nextY -= MulDiv(static_cast<int>(delta), Sx(t, 52), WHEEL_DELTA);
    } else if (msg == WM_VSCROLL) {
        switch (LOWORD(wParam)) {
            case SB_LINEUP:        nextY -= lineStep; break;
            case SB_LINEDOWN:      nextY += lineStep; break;
            case SB_PAGEUP:        nextY -= pageStep; break;
            case SB_PAGEDOWN:      nextY += pageStep; break;
            case SB_TOP:           nextY = 0; break;
            case SB_BOTTOM:        nextY = sc.maxY; break;
            case SB_THUMBTRACK:
            case SB_THUMBPOSITION: {
                SCROLLINFO si = {};
                si.cbSize = sizeof(si);
                si.fMask  = SIF_TRACKPOS;
                if (GetScrollInfo(hwnd, SB_VERT, &si)) {
                    nextY = si.nTrackPos;
                } else {
                    nextY = HIWORD(wParam);
                }
                break;
            }
            default:
                return false;
        }
    } else {
        return false;
    }

    nextY = std::clamp(nextY, 0, sc.maxY);
    if (nextY == sc.scrollY) {
        return false;
    }
    sc.scrollY = nextY;
    SetScrollPos(hwnd, SB_VERT, sc.scrollY, TRUE);
    return true;
}

void PaintCardsPage(
    HDC hdc,
    const RECT& clientRc,
    const AppTheme& t,
    const wchar_t* pageTitle,
    const wchar_t* pageSubtitle,
    const std::vector<CardSectionDesc>& cards,
    int scrollY)
{
    int w = clientRc.right - clientRc.left;
    int h = clientRc.bottom - clientRc.top;
    if (w <= 0 || h <= 0) {
        return;
    }

    HDC memDc = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, w, h);
    HGDIOBJ oldBmp = SelectObject(memDc, bmp);

    FillRect(memDc, &clientRc, t.brWindowBg);

    int cardLeft = 0;
    int cardRight = 0;
    GetCardBounds(clientRc, t, cardLeft, cardRight);
    int cardW = cardRight - cardLeft;

    // 1. Draw rounded card surfaces & hairline dividers using GDI+
    {
        Gdiplus::Graphics g(memDc);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);

        Gdiplus::SolidBrush cardFill(ToGpColor(t.clrCardBg));
        Gdiplus::Pen borderPen(ToGpColor(t.clrCardBorder), 1.0f);
        Gdiplus::Pen divPen(ToGpColor(t.clrDivider), 1.0f);
        float radius = static_cast<float>(Sx(t, 8));

        for (const auto& sec : cards) {
            int boxTop = Sx(t, sec.topY + 24) - scrollY;
            int totalH = 0;
            for (const auto& r : sec.rows) {
                totalH += Sx(t, r.heightPx);
            }
            if (totalH <= 0) continue;

            Gdiplus::GraphicsPath path;
            AddRoundRectPath(
                path,
                static_cast<float>(cardLeft),
                static_cast<float>(boxTop),
                static_cast<float>(cardW),
                static_cast<float>(totalH),
                radius);
            g.FillPath(&cardFill, &path);
            g.DrawPath(&borderPen, &path);

            int rowY = boxTop;
            int inset = Sx(t, 16);
            for (size_t i = 0; i + 1 < sec.rows.size(); ++i) {
                rowY += Sx(t, sec.rows[i].heightPx);
                g.DrawLine(
                    &divPen,
                    static_cast<float>(cardLeft + inset),
                    static_cast<float>(rowY),
                    static_cast<float>(cardRight - inset),
                    static_cast<float>(rowY));
            }
        }
    }

    // 2. Draw ClearType text with DT_NOPREFIX
    SetBkMode(memDc, TRANSPARENT);
    HGDIOBJ oldFont = SelectObject(memDc, t.fontPageTitle);

    SetTextColor(memDc, t.clrText);
    RECT rTitle = { cardLeft, Sx(t, 18) - scrollY, cardRight, Sx(t, 48) - scrollY };
    DrawTextW(memDc, pageTitle, -1, &rTitle, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    SelectObject(memDc, t.fontBody);
    SetTextColor(memDc, t.clrMuted);
    RECT rSub = { cardLeft, Sx(t, 48) - scrollY, cardRight, Sx(t, 68) - scrollY };
    DrawTextW(memDc, pageSubtitle, -1, &rSub, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    int hPad = Sx(t, 18);
    for (const auto& sec : cards) {
        SelectObject(memDc, t.fontCardHeader);
        SetTextColor(memDc, t.clrText);
        RECT rHdr = { cardLeft + Sx(t, 2), Sx(t, sec.topY) - scrollY, cardRight, Sx(t, sec.topY + 22) - scrollY };
        DrawTextW(memDc, sec.header.c_str(), -1, &rHdr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

        int rowY = Sx(t, sec.topY + 24) - scrollY;
        for (const auto& r : sec.rows) {
            int rh = Sx(t, r.heightPx);
            int reserve = Sx(t, r.rightReservePx);
            int textRight = cardRight - hPad - reserve;

            if (r.subtitle.empty()) {
                SelectObject(memDc, t.fontRowTitle);
                SetTextColor(memDc, t.clrText);
                RECT rRowT = { cardLeft + hPad, rowY, textRight, rowY + rh };
                DrawTextW(memDc, r.title.c_str(), -1, &rRowT, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            } else {
                int midPad = Sx(t, 6);
                SelectObject(memDc, t.fontRowTitle);
                SetTextColor(memDc, t.clrText);
                RECT rRowT = { cardLeft + hPad, rowY + midPad, textRight, rowY + rh / 2 + Sx(t, 2) };
                DrawTextW(memDc, r.title.c_str(), -1, &rRowT, DT_LEFT | DT_BOTTOM | DT_SINGLELINE | DT_NOPREFIX);

                SelectObject(memDc, t.fontCaption);
                SetTextColor(memDc, t.clrMuted);
                RECT rRowS = { cardLeft + hPad, rowY + rh / 2 + Sx(t, 2), textRight, rowY + rh - midPad };
                DrawTextW(memDc, r.subtitle.c_str(), -1, &rRowS, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
            }

            if (!r.valueText.empty()) {
                SelectObject(memDc, t.fontBody);
                COLORREF valClr = t.clrText;
                switch (r.valueTone) {
                    case ValueTone::Muted:   valClr = t.clrMuted; break;
                    case ValueTone::Good:    valClr = t.clrGood;  break;
                    case ValueTone::Warning: valClr = t.clrWarn;  break;
                    default:                 valClr = t.clrText;  break;
                }
                SetTextColor(memDc, valClr);
                RECT rVal = { cardLeft + hPad, rowY, cardRight - hPad - reserve, rowY + rh };
                DrawTextW(memDc, r.valueText.c_str(), -1, &rVal, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            }

            rowY += rh;
        }
    }

    SelectObject(memDc, oldFont);
    BitBlt(hdc, 0, 0, w, h, memDc, 0, 0, SRCCOPY);
    SelectObject(memDc, oldBmp);
    DeleteObject(bmp);
    DeleteDC(memDc);
}

HWND CreateToggleSwitch(HWND parent, const AppTheme& t, int id, int x, int y, bool checked) {
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc = {};
        wc.cbSize        = sizeof(wc);
        wc.lpfnWndProc   = ToggleWndProc;
        wc.hInstance     = GetModuleHandleW(nullptr);
        wc.hCursor       = LoadCursorW(nullptr, IDC_HAND);
        wc.lpszClassName = L"RasPutWinToggleSwitch";
        RegisterClassExW(&wc);
        registered = true;
    }

    HWND hw = CreateWindowExW(
        0, L"RasPutWinToggleSwitch", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP,
        Sx(t, x), Sx(t, y), Sx(t, 44), Sx(t, 22),
        parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
        GetModuleHandleW(nullptr), const_cast<AppTheme*>(&t));
    SetToggleState(hw, checked);
    return hw;
}

bool GetToggleState(HWND toggleHwnd) {
    if (toggleHwnd == nullptr) return false;
    auto* ts = reinterpret_cast<ToggleState*>(GetWindowLongPtrW(toggleHwnd, GWLP_USERDATA));
    return (ts != nullptr) ? ts->checked : false;
}

void SetToggleState(HWND toggleHwnd, bool checked) {
    if (toggleHwnd == nullptr) return;
    auto* ts = reinterpret_cast<ToggleState*>(GetWindowLongPtrW(toggleHwnd, GWLP_USERDATA));
    if (ts != nullptr && ts->checked != checked) {
        ts->checked = checked;
        InvalidateRect(toggleHwnd, nullptr, FALSE);
    }
}

void SetToggleColors(HWND toggleHwnd, AppTheme* theme) {
    if (toggleHwnd == nullptr) return;
    auto* ts = reinterpret_cast<ToggleState*>(GetWindowLongPtrW(toggleHwnd, GWLP_USERDATA));
    if (ts != nullptr) {
        ts->theme = theme;
        InvalidateRect(toggleHwnd, nullptr, FALSE);
    }
}

HWND CreateButton(HWND parent, const AppTheme& t, const wchar_t* text, int x, int y, int w, int h, int id, DWORD extraStyle) {
    HWND hw = CreateWindowExW(
        0, L"BUTTON", text,
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON | extraStyle,
        Sx(t, x), Sx(t, y), Sx(t, w), Sx(t, h),
        parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
    SendMessageW(hw, WM_SETFONT, reinterpret_cast<WPARAM>(t.fontBody), TRUE);
    return hw;
}

HWND CreateCombo(HWND parent, const AppTheme& t, int x, int y, int w, int dropH, int id) {
    HWND hw = CreateWindowExW(
        0, L"COMBOBOX", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST,
        Sx(t, x), Sx(t, y), Sx(t, w), Sx(t, dropH),
        parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
    SendMessageW(hw, WM_SETFONT, reinterpret_cast<WPARAM>(t.fontBody), TRUE);
    return hw;
}

HWND CreateListBox(HWND parent, const AppTheme& t, int x, int y, int w, int h, int id) {
    HWND hw = CreateWindowExW(
        WS_EX_CLIENTEDGE, L"LISTBOX", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT,
        Sx(t, x), Sx(t, y), Sx(t, w), Sx(t, h),
        parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
    SendMessageW(hw, WM_SETFONT, reinterpret_cast<WPARAM>(t.fontBody), TRUE);
    return hw;
}

LRESULT HandleCardCtlColor(const AppTheme& t, UINT msg, WPARAM wParam, LPARAM lParam) {
    UNREFERENCED_PARAMETER(lParam);
    HDC hdc = reinterpret_cast<HDC>(wParam);
    if (msg == WM_CTLCOLORLISTBOX || msg == WM_CTLCOLOREDIT) {
        SetTextColor(hdc, t.clrText);
        SetBkColor(hdc, t.clrCardBg);
        return reinterpret_cast<LRESULT>(t.brCardBg);
    }
    if (msg == WM_CTLCOLORBTN || msg == WM_CTLCOLORSTATIC) {
        SetTextColor(hdc, t.clrText);
        SetBkColor(hdc, t.clrCardBg);
        return reinterpret_cast<LRESULT>(t.brCardBg);
    }
    return 0;
}

// ---------------------------------------------------------------------------
// AppContext Unified State & Persistence
// ---------------------------------------------------------------------------
void AppContext::LoadInitialState() {
    QueryAllHwDiagnostics(hw);

    esp = FindActiveEspVolume();
    std::wstring err;
    if (esp.found && LoadEspConfigTxt(esp, cfgTxt, err)) {
        cfgLoaded          = true;
        disableOverscan    = cfgTxt.disableOverscan;
        maxUsbCurrent      = cfgTxt.usbMaxCurrentEnable;
        enableUart         = cfgTxt.enableUart;
        armFreqMhz         = cfgTxt.armFreqMhz;
        gpuFreqMhz         = cfgTxt.gpuFreqMhz;
        overVoltageDeltaUv = cfgTxt.overVoltageDeltaUv;
    } else {
        cfgLoaded = false;
    }

    err.clear();
    if (LoadUefiPlatformConfig(uefi, err)) {
        uefiLoaded  = true;
        bootTimeout = uefi.bootTimeout;
        dispNative  = (uefi.scaledVModes & kDispModeNative) != 0u;
        disp1080p   = (uefi.scaledVModes & kDispMode1080p) != 0u;
        disp720p    = (uefi.scaledVModes & kDispMode720p) != 0u;
        pcieEnabled = (uefi.pcie1.Enabled != 0u);
        pcieGen     = (uefi.pcie1.MaxLinkSpeed >= 1u && uefi.pcie1.MaxLinkSpeed <= 3u)
                      ? uefi.pcie1.MaxLinkSpeed : 2u;
    } else {
        uefiLoaded = false;
    }

    bootSteps = { BootDeviceCode::Nvme, BootDeviceCode::UsbMsd, BootDeviceCode::SdCard };
    bootLoop  = true;

    dirtyCfgTxt = false;
    dirtyUefi   = false;
    dirtyEeprom = false;
}

bool AppContext::EnsureEepromLoaded() {
    if (eepromAttempted) {
        return eepromLoaded;
    }
    eepromAttempted = true;
    eepromError.clear();

    std::vector<uint8_t> img;
    if (!ReadLiveSpiEeprom(img, nullptr, eepromError)) {
        eepromLoaded = false;
        return false;
    }

    EepromImageInfo parsed = ParseEepromImage(img.data(), img.size());
    if (!parsed.valid) {
        eepromError  = Utf8ToWide(parsed.error);
        eepromLoaded = false;
        return false;
    }

    eepromImage    = std::move(img);
    eepromInfo     = parsed;
    eepromLoaded   = true;
    DecodeBootOrder(parsed.bootConf.bootOrder, bootSteps, bootLoop);
    powerOffOnHalt = (parsed.bootConf.powerOffOnHalt != 0);
    wakeOnGpio     = (parsed.bootConf.wakeOnGpio != 0);
    dirtyEeprom    = false;
    return true;
}

void AppContext::RefreshLiveTelemetry() {
    QueryAllHwDiagnostics(hw);
}

void AppContext::MarkDirty(bool cfgChanged, bool uefiChanged, bool eepromChanged) {
    if (cfgChanged)    dirtyCfgTxt = true;
    if (uefiChanged)   dirtyUefi   = true;
    if (eepromChanged) dirtyEeprom = true;
    UpdateActionBar();
    if (IsDirty()) {
        SetStatus(L"You have unsaved changes.");
    }
}

bool AppContext::SaveAllChanges(HWND owner) {
    if (!IsDirty()) {
        return true;
    }

#ifdef RPW_UI_PREVIEW
    UNREFERENCED_PARAMETER(owner);
    dirtyCfgTxt = false;
    dirtyUefi   = false;
    dirtyEeprom = false;
    MarkRebootRequired(L"Settings saved. Restart to apply changes.");
    return true;
#else
    std::wstring err;

    // Confirm SPI EEPROM staging upfront before modifying any layer
    std::vector<uint8_t> patchedEeprom;
    if (dirtyEeprom) {
        if (!eepromLoaded || !esp.found || eepromInfo.signedBootLocked) {
            MessageBoxW(owner,
                        L"Cannot save bootloader boot-order settings because the SPI EEPROM or boot partition is unavailable.",
                        L"Save Boot Settings", MB_OK | MB_ICONERROR);
            return false;
        }
        BootConfSettings nextBoot = eepromInfo.bootConf;
        nextBoot.bootOrder         = EncodeBootOrder(bootSteps, bootLoop);
        nextBoot.hasBootOrder      = true;
        nextBoot.powerOffOnHalt    = powerOffOnHalt ? 1 : 0;
        nextBoot.hasPowerOffOnHalt = true;
        nextBoot.wakeOnGpio        = wakeOnGpio ? 1 : 0;
        nextBoot.hasWakeOnGpio     = true;

        std::string rendered = RenderBootConfText(nextBoot);
        std::string patchErr;
        if (!PatchEepromBootConf(eepromImage, rendered, patchedEeprom, patchErr)) {
            MessageBoxW(owner, Utf8ToWide(patchErr).c_str(), L"Save Boot Settings Failed", MB_OK | MB_ICONERROR);
            return false;
        }

        if (MessageBoxW(
                owner,
                L"Stage the updated Raspberry Pi 5 boot order for next restart?\n\n"
                L"A backup of your current bootloader is saved automatically, and Windows UEFI/TPM data is preserved.",
                L"Update Boot Settings",
                MB_YESNO | MB_ICONQUESTION) != IDYES)
        {
            return false;
        }
    }

    if (dirtyCfgTxt) {
        if (!cfgLoaded) {
            MessageBoxW(owner, L"Could not locate config.txt on the EFI partition.", L"Save Failed", MB_OK | MB_ICONERROR);
            return false;
        }
        EspConfigTxtSettings nextCfg = cfgTxt;
        nextCfg.disableOverscan     = disableOverscan;
        nextCfg.usbMaxCurrentEnable = maxUsbCurrent;
        nextCfg.enableUart          = enableUart;
        nextCfg.uart2ndStage        = enableUart;
        nextCfg.armFreqMhz          = armFreqMhz;
        nextCfg.gpuFreqMhz          = gpuFreqMhz;
        nextCfg.overVoltageDeltaUv  = overVoltageDeltaUv;
        if (!SaveEspConfigTxt(esp, nextCfg, err)) {
            MessageBoxW(owner, err.c_str(), L"Save config.txt Failed", MB_OK | MB_ICONERROR);
            return false;
        }
        cfgTxt      = nextCfg;
        dirtyCfgTxt = false;
    }

    if (dirtyUefi) {
        if (!uefiLoaded) {
            MessageBoxW(owner, L"UEFI settings storage is unavailable.", L"Save Failed", MB_OK | MB_ICONERROR);
            return false;
        }
        uint8_t vmodes = uefi.scaledVModes & static_cast<uint8_t>(~(kDispModeNative | kDispMode1080p | kDispMode720p));
        if (dispNative) vmodes |= kDispModeNative;
        if (disp1080p)  vmodes |= kDispMode1080p;
        if (disp720p)   vmodes |= kDispMode720p;

        Pcie1SettingsVar nextPcie = uefi.pcie1;
        nextPcie.Enabled      = pcieEnabled ? 1u : 0u;
        nextPcie.MaxLinkSpeed = pcieGen;

        bool ok = SaveUefiBootTimeout(bootTimeout, err) &&
                  SaveUefiDisplayScaledVModes(vmodes, err) &&
                  SaveUefiPcie1Settings(nextPcie, err);
        if (!ok) {
            MessageBoxW(owner, err.c_str(), L"Save UEFI Settings Failed", MB_OK | MB_ICONERROR);
            return false;
        }
        uefi.bootTimeout  = bootTimeout;
        uefi.scaledVModes = vmodes;
        uefi.pcie1        = nextPcie;
        dirtyUefi         = false;
    }

    if (dirtyEeprom) {
        if (!StageEepromUpdateOnEsp(esp, eepromImage, patchedEeprom, err)) {
            MessageBoxW(owner, err.c_str(), L"Save Boot Settings Failed", MB_OK | MB_ICONERROR);
            return false;
        }
        eepromImage = std::move(patchedEeprom);
        eepromInfo  = ParseEepromImage(eepromImage.data(), eepromImage.size());
        dirtyEeprom = false;
    }

    MarkRebootRequired(L"Changes saved — restart required to take effect.");
    return true;
#endif
}

#ifdef RPW_UI_PREVIEW
void AppContext::LoadPreviewMockData() {
    hw = HwDiagnosticsSnapshot{};
    hw.hasMbox             = true;
    hw.mbox.BoardRevision  = 0xD04170UL;
    hw.mbox.BoardSerial    = 0xC887B7D083D82ED8ULL;
    hw.mbox.SocTempMilliC  = 51800UL;
    hw.mbox.ArmClockHz     = 2400000000UL;
    hw.mbox.ThrottledFlags = 0UL;
    hw.hasBcmGioA          = true;
    hw.actLedOn            = true;
    ResolveBoardIdentity(hw);

    uefiLoaded              = true;
    uefi.hasEepromInfo      = true;
    uefi.eepromInfo.EepromEpoch = 1796195647u; // 2026-12-02
    uefi.hasSecureBoot      = true;
    uefi.secureBootEnabled  = false;
    uefi.bootTimeout        = 5u;
    uefi.scaledVModes       = kDispModeNative;
    uefi.pcie1.Enabled      = 1u;
    uefi.pcie1.MaxLinkSpeed = 2u;

    cfgLoaded = true;
    esp.found = true;

    eepromAttempted = true;
    eepromLoaded    = true;
    bootSteps       = { BootDeviceCode::Nvme, BootDeviceCode::UsbMsd, BootDeviceCode::SdCard };
    bootLoop        = true;
    bootTimeout     = 5u;
    powerOffOnHalt  = false;
    wakeOnGpio      = true;

    disableOverscan = true;
    dispNative      = true;
    disp1080p       = false;
    disp720p        = false;

    pcieEnabled     = true;
    pcieGen         = 2u;
    maxUsbCurrent   = true;
    enableUart      = true;

    dirtyCfgTxt     = false;
    dirtyUefi       = false;
    dirtyEeprom     = false;
}
#endif

} // namespace rpw::ui
