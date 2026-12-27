/*
 * RasPutWin Config - Fluent Win32 + GDI+ UI Theme, Toggle Control, Card Painter & AppModel
 *
 * Copyright (c) 2026, RasPutWin Project.
 * SPDX-License-Identifier: BSD-2-Clause-Patent
 */

#ifndef RASPUTWIN_UI_THEME_H
#define RASPUTWIN_UI_THEME_H

#include "../core/cfg_common.h"
#include <string>
#include <vector>

namespace rpw::ui {

struct AppTheme {
    UINT     dpi             = 96;
    bool     darkMode        = false;
    HFONT    fontSidebarHdr  = nullptr;
    HFONT    fontPageTitle   = nullptr;
    HFONT    fontCardHeader  = nullptr;
    HFONT    fontRowTitle    = nullptr;
    HFONT    fontBody        = nullptr;
    HFONT    fontCaption     = nullptr;

    HBRUSH   brWindowBg      = nullptr;
    HBRUSH   brSidebarBg     = nullptr;
    HBRUSH   brCardBg        = nullptr;
    HBRUSH   brBottomBarBg   = nullptr;

    COLORREF clrWindowBg     = RGB(243, 244, 246);
    COLORREF clrSidebar      = RGB(235, 238, 243);
    COLORREF clrCardBg       = RGB(255, 255, 255);
    COLORREF clrCardBorder   = RGB(224, 227, 233);
    COLORREF clrDivider      = RGB(239, 241, 245);
    COLORREF clrBottomBar    = RGB(248, 249, 251);
    COLORREF clrHover        = RGB(226, 231, 239);
    COLORREF clrActivePill   = RGB(255, 255, 255);
    COLORREF clrText         = RGB(26, 26, 26);
    COLORREF clrMuted        = RGB(104, 109, 118);
    COLORREF clrAccent       = RGB(0, 103, 192);
    COLORREF clrRaspberry    = RGB(197, 26, 74);
    COLORREF clrGood         = RGB(16, 124, 65);
    COLORREF clrWarn         = RGB(180, 83, 9);
};

enum class ValueTone {
    Normal,
    Muted,
    Good,
    Warning,
};

struct CardRowDesc {
    std::wstring title;
    std::wstring subtitle;
    std::wstring valueText;
    ValueTone    valueTone  = ValueTone::Normal;
    int          heightPx   = 52;
    int          rightReservePx = 0; // Reserve space on right for child controls
};

struct CardSectionDesc {
    std::wstring             header;
    int                      topY = 0; // Unscaled logical px in page client coords
    std::vector<CardRowDesc> rows;
};

struct AppContext {
    HWND     mainHwnd       = nullptr;
    AppTheme theme;

    // Backing snapshots loaded from Raspberry Pi 5
    HwDiagnosticsSnapshot hw;
    EspVolumeInfo         esp;
    EspConfigTxtSettings  cfgTxt;
    bool                  cfgLoaded       = false;
    UefiPlatformConfig    uefi;
    bool                  uefiLoaded      = false;
    std::vector<uint8_t>  eepromImage;
    EepromImageInfo       eepromInfo;
    bool                  eepromAttempted = false;
    bool                  eepromLoaded    = false;
    std::wstring          eepromError;

    // Staged user-facing settings
    std::vector<BootDeviceCode> bootSteps;
    bool     bootLoop       = true;
    uint16_t bootTimeout    = 5u;
    bool     powerOffOnHalt = false;
    bool     wakeOnGpio     = true;

    bool     disableOverscan = true;
    bool     dispNative      = true;
    bool     disp1080p       = false;
    bool     disp720p        = false;

    bool     pcieEnabled     = true;
    uint8_t  pcieGen         = 2u;
    bool     maxUsbCurrent   = true;
    bool     enableUart      = true;

    int      armFreqMhz         = 0; // 0 = Stock (2400 MHz)
    int      gpuFreqMhz         = 0;
    int      overVoltageDeltaUv = 0;

    bool     dirtyCfgTxt     = false;
    bool     dirtyUefi       = false;
    bool     dirtyEeprom     = false;
    bool     rebootRequired  = false;

    bool IsDirty() const { return dirtyCfgTxt || dirtyUefi || dirtyEeprom; }

    void LoadInitialState();
    bool EnsureEepromLoaded();
    void RefreshLiveTelemetry();
    void MarkDirty(bool cfgChanged, bool uefiChanged, bool eepromChanged);
    bool SaveAllChanges(HWND owner);

#ifdef RPW_UI_PREVIEW
    void LoadPreviewMockData();
#endif

    void UpdateActionBar();
    void SetStatus(const std::wstring& text);
    void MarkRebootRequired(const std::wstring& reason);
};

void InitTheme(AppTheme& theme, HWND hwnd);
void DestroyTheme(AppTheme& theme);
void ApplyDwmTitleBarTheme(HWND hwnd, bool darkMode);
int  Sx(const AppTheme& theme, int px);

struct PageScrollState {
    int  scrollY    = 0;
    int  maxY       = 0;
    bool updatingSb = false;
};

void GetCardBounds(const RECT& clientRc, const AppTheme& t, int& outLeft, int& outRight);
int  CalcCardsContentHeight(const AppTheme& t, const std::vector<CardSectionDesc>& cards);
void UpdatePageScrollRange(HWND hwnd, PageScrollState& sc, int contentHeightPx);
bool HandlePageScrollMsg(HWND hwnd, UINT msg, WPARAM wParam, const AppTheme& t, PageScrollState& sc);
void PaintCardsPage(
    HDC hdc,
    const RECT& clientRc,
    const AppTheme& t,
    const wchar_t* pageTitle,
    const wchar_t* pageSubtitle,
    const std::vector<CardSectionDesc>& cards,
    int scrollY = 0);

// Custom GDI+ anti-aliased pill toggle switch control
HWND CreateToggleSwitch(HWND parent, const AppTheme& t, int id, int x, int y, bool checked);
bool GetToggleState(HWND toggleHwnd);
void SetToggleState(HWND toggleHwnd, bool checked);
void SetToggleColors(HWND toggleHwnd, AppTheme* theme);

// Standard child controls
HWND CreateButton(HWND parent, const AppTheme& t, const wchar_t* text, int x, int y, int w, int h, int id, DWORD extraStyle = 0);
HWND CreateCombo(HWND parent, const AppTheme& t, int x, int y, int w, int dropH, int id);
HWND CreateListBox(HWND parent, const AppTheme& t, int x, int y, int w, int h, int id);

LRESULT HandleCardCtlColor(const AppTheme& t, UINT msg, WPARAM wParam, LPARAM lParam);

// 4 Clean raspi-config Pages
HWND CreatePageSystem(HWND parent, AppContext* app);
HWND CreatePageBoot(HWND parent, AppContext* app);
HWND CreatePageDisplay(HWND parent, AppContext* app);
HWND CreatePageInterfaces(HWND parent, AppContext* app);

static constexpr UINT WM_RPW_PAGE_ACTIVATED = WM_APP + 10;

} // namespace rpw::ui

#endif // RASPUTWIN_UI_THEME_H
