/*
 * SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * Copyright (c) 2026, RasPutWin Project. All rights reserved.
 *
 * RasPutWin VideoCore VII Dual-HDMI Audio (vc7km + vc7aud) Conformance & Torture Suite
 * (HDMI-AUD-WP3: test_vc7_audio.exe, ARM64 /O2 /MT /W4 /WX)
 *
 * Subcommands:
 *   telemetry                 : Query vc7km ELD/ACR/MAI + vc7aud DMA40/WaveRT telemetry & endpoints
 *   --shared-loopback [sec]   : WASAPI Shared (float32 + 16b + 24b) + Loopback 997 Hz DFT SNR (>= 70 dB)
 *   --exclusive-matrix        : WASAPI Exclusive event-driven (44.1/48/96/192 kHz x 16b/24b x 2/6/8ch)
 *   --dual-stream [sec]       : Concurrent HDMI0 (DMA1 Ch0) + HDMI1 (DMA1 Ch1) independent-rate soak
 *   --modeset-dpms-hpd-torture: Live Modeset ACR CTS + 20x DPMS D0->D3->D0 + 20x HPD Jack transitions
 *   --full                    : Runs all WP3 conformance & torture sub-gates sequentially
 */

#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#define WIN32_NO_STATUS

#pragma warning(push, 0)
#include <windows.h>
#undef WIN32_NO_STATUS
#include <ntstatus.h>
typedef LONG NTSTATUS;
#include <objbase.h>
#include <propidl.h>
#include <mmreg.h>
#include <mmsystem.h>
#include <ks.h>
#include <ksmedia.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <devicetopology.h>
#include <avrt.h>
#include <d3dkmthk.h>
#pragma warning(pop)

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include "vc7_escape.h"
#include "vc7aud.h"

#ifndef NT_SUCCESS
#define NT_SUCCESS(Status) (((NTSTATUS)(Status)) >= 0)
#endif

#ifndef DISPLAY_ADAPTER_HW_ID
#define DISPLAY_ADAPTER_HW_ID 0xFFFFFFFFUL
#endif

#ifndef AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM
#define AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM 0x80000000
#endif

#ifndef AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY
#define AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY 0x08000000
#endif

#define VC7_PI 3.1415926535897932384626433832795

/* =========================================================================
 * Explicit COM & KS GUIDs (Zero uuid.lib / propsys.dll Fragility)
 * ========================================================================= */

static const CLSID kClsid_MMDeviceEnumerator = {
    0xbcde0395, 0xe52f, 0x467c, { 0x8e, 0x3d, 0xc4, 0x57, 0x92, 0x91, 0x69, 0x2e }
};
static const IID kIid_IMMDeviceEnumerator = {
    0xa95664d2, 0x9614, 0x4f35, { 0xa7, 0x46, 0xde, 0x8d, 0xb6, 0x36, 0x17, 0xe6 }
};
static const IID kIid_IAudioClient = {
    0x1cb9ad4c, 0xdbfa, 0x4c32, { 0xb1, 0x78, 0xc2, 0xf5, 0x68, 0xa7, 0x03, 0xb2 }
};
static const IID kIid_IAudioRenderClient = {
    0xf294acfc, 0x3146, 0x4483, { 0xa7, 0xbf, 0xad, 0xdc, 0xa7, 0xc2, 0x60, 0xe2 }
};
static const IID kIid_IAudioCaptureClient = {
    0xc8adbd64, 0xe71e, 0x48a0, { 0xa4, 0xde, 0x18, 0x5c, 0x39, 0x5c, 0xd3, 0x17 }
};
static const IID kIid_ISimpleAudioVolume = {
    0x87ce5498, 0x68d6, 0x44e5, { 0x92, 0x15, 0x6d, 0xa4, 0x7e, 0xf8, 0x83, 0xd8 }
};
static const IID kIid_IDeviceTopology = {
    0x2a07407e, 0x6497, 0x4a18, { 0x97, 0x87, 0x32, 0xf7, 0x9b, 0xd0, 0xd9, 0x8f }
};
static const IID kIid_IPart = {
    0xae2de0e4, 0x5bca, 0x4f2d, { 0xaa, 0x46, 0x5d, 0x13, 0xf8, 0xfd, 0xb3, 0xa9 }
};
static const IID kIid_IKsJackDescription = {
    0x4509f757, 0x2d46, 0x4637, { 0x8e, 0x62, 0xce, 0x7d, 0xb9, 0x44, 0xf5, 0x7b }
};
static const IID kIid_IKsJackSinkInformation = {
    0xd9bd72ed, 0x290f, 0x4581, { 0x9f, 0xf3, 0x61, 0x02, 0x7a, 0x8f, 0xe5, 0x32 }
};
static const PROPERTYKEY kPkey_Device_FriendlyName = {
    { 0xa45c254e, 0xdf1c, 0x4efd, { 0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0 } },
    14
};
static const GUID kSubFormat_PCM = {
    0x00000001, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 }
};
static const GUID kSubFormat_IEEE_FLOAT = {
    0x00000003, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 }
};
static const GUID kPropSet_Vc7AudDiag = {
    0x8b47d271, 0x5e6c, 0x4c4b, { 0x9c, 0x1e, 0x77, 0x27, 0x12, 0xad, 0x01, 0x00 }
};

/* =========================================================================
 * Timing, Privilege & Registry Helpers
 * ========================================================================= */

static double
QpcDeltaSec(LARGE_INTEGER t0, LARGE_INTEGER t1, LARGE_INTEGER freq)
{
    if (freq.QuadPart <= 0 || t1.QuadPart <= t0.QuadPart) {
        return 0.0;
    }
    return (double)(t1.QuadPart - t0.QuadPart) / (double)freq.QuadPart;
}

static BOOL
EnableLoadDriverPrivilege(void)
{
    HANDLE hTok = NULL;
    TOKEN_PRIVILEGES tp;
    LUID luid;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &hTok)) {
        return FALSE;
    }
    if (!LookupPrivilegeValueW(NULL, L"SeLoadDriverPrivilege", &luid)) {
        CloseHandle(hTok);
        return FALSE;
    }
    tp.PrivilegeCount           = 1;
    tp.Privileges[0].Luid       = luid;
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    (VOID)AdjustTokenPrivileges(hTok, FALSE, &tp, sizeof(tp), NULL, NULL);
    CloseHandle(hTok);
    return (GetLastError() == ERROR_SUCCESS);
}

static void
BuildSonyTv256Edid(_Out_writes_bytes_all_(256) UCHAR *Edid)
{
    /*
     * Clean-room 256-byte VESA E-EDID 1.3 + CEA-861-G Extension for "SONY TV":
     *   - Preferred DTD: 1920x1080 @ 60.00 Hz (148.50 MHz)
     *   - Secondary DTD: 1280x720  @ 60.00 Hz (74.25 MHz)
     *   - Monitor Name : "SONY TV"
     *   - CEA-861 Ext  : BasicAudio=1, 2 SADs (2ch & 8ch LPCM 32..192 kHz 16/20/24-bit),
     *                    HDMI VSDB (00-0C-03), SpeakerAlloc=0x4F (7.1 FL/FR/LFE/FC/BL/BR/RLC/RRC)
     */
    static const UCHAR s_Block0[128] = {
        0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00,
        0x4D, 0xD9, 0xA2, 0x01, 0x01, 0x00, 0x00, 0x00,
        0x01, 0x24, 0x01, 0x03,
        0x80, 0x59, 0x32, 0x78, 0x0A,
        0xEE, 0x91, 0xA3, 0x54, 0x4C, 0x99, 0x26, 0x0F, 0x50, 0x54,
        0x21, 0x08, 0x00,
        0xD1, 0xC0, 0x81, 0xC0, 0x01, 0x01, 0x01, 0x01,
        0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01,
        /* DTD 1: 1920x1080 @ 60.00 Hz (148.50 MHz) */
        0x02, 0x3A, 0x80, 0x18, 0x71, 0x38, 0x2D, 0x40, 0x58, 0x2C, 0x45, 0x00,
        0x08, 0x24, 0x21, 0x00, 0x00, 0x1E,
        /* DTD 2: 1280x720 @ 60.00 Hz (74.25 MHz) */
        0x01, 0x1D, 0x00, 0x72, 0x51, 0xD0, 0x1E, 0x20, 0x6E, 0x28, 0x55, 0x00,
        0x08, 0x24, 0x21, 0x00, 0x00, 0x1E,
        /* Monitor Range Limits */
        0x00, 0x00, 0x00, 0xFD, 0x00, 0x18, 0x78, 0x0F, 0xA0, 0x3C, 0x00, 0x0A,
        0x20, 0x20, 0x20, 0x20, 0x20, 0x20,
        /* Monitor Name: "SONY TV" */
        0x00, 0x00, 0x00, 0xFC, 0x00, 'S',  'O',  'N',  'Y',  ' ',  'T',  'V',
        0x0A, 0x20, 0x20, 0x20, 0x20, 0x20,
        /* Extension flag = 1, checksum computed below */
        0x01, 0x00
    };
    UCHAR *ext = Edid + 128;
    ULONG p = 4;
    UCHAR sum0 = 0, sum1 = 0;

    ZeroMemory(Edid, 256);
    memcpy(Edid, s_Block0, 128);
    for (ULONG i = 0; i < 127; i++) {
        sum0 = (UCHAR)(sum0 + Edid[i]);
    }
    Edid[127] = (UCHAR)(0x100U - sum0);

    ext[0] = 0x02; /* CEA-861 tag */
    ext[1] = 0x03; /* Revision 3 */
    ext[3] = 0x71; /* Underscan + BasicAudio (0x40) + YCbCr444/422 + 1 native DTD */

    /* Audio Data Block (tag=1, len=6): 2ch LPCM + 8ch LPCM (32..192 kHz, 16/20/24-bit) */
    ext[p++] = (UCHAR)((1U << 5) | 6U);
    ext[p++] = 0x09; /* Format 1 (LPCM), maxCh=2 */
    ext[p++] = 0x7F; /* 32/44.1/48/88.2/96/176.4/192 kHz */
    ext[p++] = 0x07; /* 16/20/24-bit */
    ext[p++] = 0x0F; /* Format 1 (LPCM), maxCh=8 */
    ext[p++] = 0x7F; /* 32/44.1/48/88.2/96/176.4/192 kHz */
    ext[p++] = 0x07; /* 16/20/24-bit */

    /* Video Data Block (tag=2, len=2): VIC 16 (1080p60 native), VIC 4 (720p60) */
    ext[p++] = (UCHAR)((2U << 5) | 2U);
    ext[p++] = 0x90;
    ext[p++] = 0x04;

    /* HDMI LLC Vendor-Specific Data Block (tag=3, len=5): OUI 00-0C-03 */
    ext[p++] = (UCHAR)((3U << 5) | 5U);
    ext[p++] = 0x03;
    ext[p++] = 0x0C;
    ext[p++] = 0x00;
    ext[p++] = 0x10;
    ext[p++] = 0x00;

    /* Speaker Allocation Data Block (tag=4, len=3): 0x4F = 7.1 */
    ext[p++] = (UCHAR)((4U << 5) | 3U);
    ext[p++] = 0x4F;
    ext[p++] = 0x00;
    ext[p++] = 0x00;

    ext[2] = (UCHAR)p;
    for (ULONG i = 0; i < 127; i++) {
        sum1 = (UCHAR)(sum1 + ext[i]);
    }
    ext[127] = (UCHAR)(0x100U - sum1);
}

static BOOL
SetVc7ParamDword(const WCHAR *Name, DWORD Value)
{
    HKEY hKey = NULL;
    LONG rc = RegCreateKeyExW(
        HKEY_LOCAL_MACHINE,
        L"SYSTEM\\CurrentControlSet\\Services\\vc7km\\Parameters",
        0, NULL, 0, KEY_SET_VALUE, NULL, &hKey, NULL);
    if (rc != ERROR_SUCCESS) {
        return FALSE;
    }
    rc = RegSetValueExW(hKey, Name, 0, REG_DWORD, (const BYTE *)&Value, sizeof(Value));
    RegCloseKey(hKey);
    return (rc == ERROR_SUCCESS);
}

static BOOL
SetVc7ParamBinary(const WCHAR *Name, const BYTE *Data, DWORD Bytes)
{
    HKEY hKey = NULL;
    LONG rc = RegCreateKeyExW(
        HKEY_LOCAL_MACHINE,
        L"SYSTEM\\CurrentControlSet\\Services\\vc7km\\Parameters",
        0, NULL, 0, KEY_SET_VALUE, NULL, &hKey, NULL);
    if (rc != ERROR_SUCCESS) {
        return FALSE;
    }
    rc = RegSetValueExW(hKey, Name, 0, REG_BINARY, Data, Bytes);
    RegCloseKey(hKey);
    return (rc == ERROR_SUCCESS);
}

static void
DeleteVc7ParamValue(const WCHAR *Name)
{
    HKEY hKey = NULL;
    if (RegOpenKeyExW(
            HKEY_LOCAL_MACHINE,
            L"SYSTEM\\CurrentControlSet\\Services\\vc7km\\Parameters",
            0, KEY_SET_VALUE, &hKey) == ERROR_SUCCESS) {
        (VOID)RegDeleteValueW(hKey, Name);
        RegCloseKey(hKey);
    }
}

static DWORD
QueryServiceEnumCount(const WCHAR *ServiceName)
{
    WCHAR subKey[256];
    HKEY hKey = NULL;
    DWORD count = 0;
    DWORD cb = sizeof(count);
    DWORD type = 0;

    (VOID)_snwprintf_s(
        subKey, _countof(subKey), _TRUNCATE,
        L"SYSTEM\\CurrentControlSet\\Services\\%ls\\Enum", ServiceName);
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, subKey, 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        if (RegQueryValueExW(hKey, L"Count", NULL, &type, (LPBYTE)&count, &cb) != ERROR_SUCCESS ||
            type != REG_DWORD) {
            count = 0;
        }
        RegCloseKey(hKey);
    }
    return count;
}

/* =========================================================================
 * D3DKMT Escape Helpers (vc7km.sys)
 * ========================================================================= */

static BOOL
OpenVc7Adapter(_Out_ D3DKMT_HANDLE *OutAdapter)
{
    D3DKMT_ENUMADAPTERS2 ea;
    D3DKMT_ADAPTERINFO infos[16];
    NTSTATUS st;

    *OutAdapter = 0;
    ZeroMemory(&ea, sizeof(ea));
    ZeroMemory(infos, sizeof(infos));
    ea.NumAdapters = 16;
    ea.pAdapters   = infos;

    st = D3DKMTEnumAdapters2(&ea);
    if (!NT_SUCCESS(st) || ea.NumAdapters == 0) {
        return FALSE;
    }

    for (ULONG i = 0; i < ea.NumAdapters; i++) {
        D3DKMT_ESCAPE esc;
        VC7_ESCAPE_PACKET pkt;
        ZeroMemory(&esc, sizeof(esc));
        ZeroMemory(&pkt, sizeof(pkt));
        pkt.Magic   = VC7_ESCAPE_MAGIC;
        pkt.Version = VC7_ESCAPE_VERSION;
        pkt.Op      = Vc7EscapeQueryTelemetry;
        esc.hAdapter              = infos[i].hAdapter;
        esc.Type                  = D3DKMT_ESCAPE_DRIVERPRIVATE;
        esc.pPrivateDriverData    = &pkt;
        esc.PrivateDriverDataSize = sizeof(pkt);
        if (NT_SUCCESS(D3DKMTEscape(&esc))) {
            *OutAdapter = infos[i].hAdapter;
            for (ULONG j = 0; j < ea.NumAdapters; j++) {
                if (j != i && infos[j].hAdapter != 0) {
                    D3DKMT_CLOSEADAPTER ca;
                    ca.hAdapter = infos[j].hAdapter;
                    (VOID)D3DKMTCloseAdapter(&ca);
                }
            }
            return TRUE;
        }
    }

    for (ULONG j = 0; j < ea.NumAdapters; j++) {
        if (infos[j].hAdapter != 0) {
            D3DKMT_CLOSEADAPTER ca;
            ca.hAdapter = infos[j].hAdapter;
            (VOID)D3DKMTCloseAdapter(&ca);
        }
    }
    return FALSE;
}

static void
CloseVc7Adapter(D3DKMT_HANDLE hAdapter)
{
    if (hAdapter != 0) {
        D3DKMT_CLOSEADAPTER ca;
        ca.hAdapter = hAdapter;
        (VOID)D3DKMTCloseAdapter(&ca);
    }
}

static BOOL
QueryVc7KmAudioTelemetry(D3DKMT_HANDLE hAdapter, _Out_ PVC7_HDMI_AUDIO_ESCAPE_PACKET OutPkt)
{
    D3DKMT_ESCAPE esc;
    ZeroMemory(&esc, sizeof(esc));
    ZeroMemory(OutPkt, sizeof(*OutPkt));
    OutPkt->Base.Magic   = VC7_ESCAPE_MAGIC;
    OutPkt->Base.Version = VC7_ESCAPE_VERSION;
    OutPkt->Base.Op      = Vc7EscapeTestHdmiAudio;
    OutPkt->Base.Param0  = Vc7AudioEscQueryTelemetry;

    esc.hAdapter              = hAdapter;
    esc.Type                  = D3DKMT_ESCAPE_DRIVERPRIVATE;
    esc.pPrivateDriverData    = OutPkt;
    esc.PrivateDriverDataSize = sizeof(*OutPkt);
    return NT_SUCCESS(D3DKMTEscape(&esc));
}

static BOOL
QueryVc7KmWddm2Telemetry(D3DKMT_HANDLE hAdapter, _Out_ PVC7_WDDM2_ESCAPE_PACKET OutW2)
{
    D3DKMT_ESCAPE esc;
    ZeroMemory(&esc, sizeof(esc));
    ZeroMemory(OutW2, sizeof(*OutW2));
    OutW2->Base.Magic   = VC7_ESCAPE_MAGIC;
    OutW2->Base.Version = VC7_ESCAPE_VERSION;
    OutW2->Base.Op      = Vc7EscapeQueryWddm2Telemetry;

    esc.hAdapter              = hAdapter;
    esc.Type                  = D3DKMT_ESCAPE_DRIVERPRIVATE;
    esc.pPrivateDriverData    = OutW2;
    esc.PrivateDriverDataSize = sizeof(*OutW2);
    return NT_SUCCESS(D3DKMTEscape(&esc));
}

static BOOL
TriggerVc7HpdRefresh(D3DKMT_HANDLE hAdapter)
{
    D3DKMT_ESCAPE esc;
    VC7_ESCAPE_PACKET pkt;
    ZeroMemory(&esc, sizeof(esc));
    ZeroMemory(&pkt, sizeof(pkt));
    pkt.Magic   = VC7_ESCAPE_MAGIC;
    pkt.Version = VC7_ESCAPE_VERSION;
    pkt.Op      = Vc7EscapeRestoreVidPn;
    pkt.Param0  = 1UL;

    esc.hAdapter              = hAdapter;
    esc.Type                  = D3DKMT_ESCAPE_DRIVERPRIVATE;
    esc.pPrivateDriverData    = &pkt;
    esc.PrivateDriverDataSize = sizeof(pkt);
    return NT_SUCCESS(D3DKMTEscape(&esc));
}

static BOOL
RestoreVc7VidPn(D3DKMT_HANDLE hAdapter)
{
    D3DKMT_ESCAPE esc;
    VC7_ESCAPE_PACKET pkt;
    ZeroMemory(&esc, sizeof(esc));
    ZeroMemory(&pkt, sizeof(pkt));
    pkt.Magic   = VC7_ESCAPE_MAGIC;
    pkt.Version = VC7_ESCAPE_VERSION;
    pkt.Op      = Vc7EscapeRestoreVidPn;
    pkt.Param0  = 0UL;

    esc.hAdapter              = hAdapter;
    esc.Type                  = D3DKMT_ESCAPE_DRIVERPRIVATE;
    esc.pPrivateDriverData    = &pkt;
    esc.PrivateDriverDataSize = sizeof(pkt);
    return NT_SUCCESS(D3DKMTEscape(&esc));
}

static BOOL
SendVc7ModesetEscape(D3DKMT_HANDLE hAdapter, ULONG TargetId, ULONG W, ULONG H, ULONG Hz)
{
    D3DKMT_ESCAPE esc;
    VC7_ESCAPE_PACKET pkt;
    ZeroMemory(&esc, sizeof(esc));
    ZeroMemory(&pkt, sizeof(pkt));
    pkt.Magic    = VC7_ESCAPE_MAGIC;
    pkt.Version  = VC7_ESCAPE_VERSION;
    pkt.Op       = Vc7EscapeTestModeset;
    pkt.TargetId = TargetId;
    pkt.Param0   = W;
    pkt.Param1   = H;
    pkt.Param2   = Hz;

    esc.hAdapter              = hAdapter;
    esc.Type                  = D3DKMT_ESCAPE_DRIVERPRIVATE;
    esc.pPrivateDriverData    = &pkt;
    esc.PrivateDriverDataSize = sizeof(pkt);
    return NT_SUCCESS(D3DKMTEscape(&esc));
}

static BOOL
SendVc7DpmsEscape(D3DKMT_HANDLE hAdapter, ULONG TargetId, BOOL DpmsOff)
{
    D3DKMT_ESCAPE esc;
    VC7_ESCAPE_PACKET pkt;
    ZeroMemory(&esc, sizeof(esc));
    ZeroMemory(&pkt, sizeof(pkt));
    pkt.Magic    = VC7_ESCAPE_MAGIC;
    pkt.Version  = VC7_ESCAPE_VERSION;
    pkt.Op       = Vc7EscapeTestDpms;
    pkt.TargetId = TargetId;
    pkt.Param0   = DpmsOff ? 1UL : 0UL;

    esc.hAdapter              = hAdapter;
    esc.Type                  = D3DKMT_ESCAPE_DRIVERPRIVATE;
    esc.pPrivateDriverData    = &pkt;
    esc.PrivateDriverDataSize = sizeof(pkt);
    return NT_SUCCESS(D3DKMTEscape(&esc));
}

static void
NudgeDwmDesktopFlip(void)
{
    /* Trigger a DWM desktop composition flip so Seg1 primary replaces Escape ScanoutPhys */
    (VOID)InvalidateRect(NULL, NULL, TRUE);
    (VOID)RedrawWindow(NULL, NULL, NULL, RDW_INVALIDATE | RDW_ALLCHILDREN);
    mouse_event(MOUSEEVENTF_MOVE, 1, 0, 0, 0);
    Sleep(35);
    mouse_event(MOUSEEVENTF_MOVE, (DWORD)-1, 0, 0, 0);
    Sleep(80);
}

/* =========================================================================
 * KS Filter & vc7aud.sys Telemetry Helpers (Zero setupapi/cfgmgr32 Imports)
 * ========================================================================= */

static HANDLE
OpenVc7AudKsFilterHandle(void)
{
    static const WCHAR *s_DirectPaths[] = {
        L"\\\\?\\ACPI#BRCM271D#1#{6994ad04-93ef-11d0-a3cc-00a0c9223196}\\TopoHdmi0",
        L"\\\\?\\ACPI#BRCM271D#1#{6994ad04-93ef-11d0-a3cc-00a0c9223196}\\WaveHdmi0",
        L"\\\\?\\ACPI#VEN_BRCM&DEV_271D#1#{6994ad04-93ef-11d0-a3cc-00a0c9223196}\\TopoHdmi0"
    };
    HKEY hClassKey = NULL;

    for (size_t i = 0; i < _countof(s_DirectPaths); i++) {
        HANDLE h = CreateFileW(
            s_DirectPaths[i],
            GENERIC_READ | GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE,
            NULL,
            OPEN_EXISTING,
            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OVERLAPPED,
            NULL);
        if (h != INVALID_HANDLE_VALUE) {
            return h;
        }
    }

    if (RegOpenKeyExW(
            HKEY_LOCAL_MACHINE,
            L"SYSTEM\\CurrentControlSet\\Control\\DeviceClasses\\{6994ad04-93ef-11d0-a3cc-00a0c9223196}",
            0, KEY_READ, &hClassKey) == ERROR_SUCCESS) {
        WCHAR subName[512];
        for (DWORD idx = 0; ; idx++) {
            DWORD cch = _countof(subName);
            if (RegEnumKeyExW(hClassKey, idx, subName, &cch, NULL, NULL, NULL, NULL) != ERROR_SUCCESS) {
                break;
            }
            if (wcsstr(subName, L"BRCM271D") != NULL || wcsstr(subName, L"brcm271d") != NULL) {
                if (subName[0] == L'#' && subName[1] == L'#') {
                    WCHAR symPath[600];
                    subName[0] = L'\\';
                    subName[1] = L'\\';
                    (VOID)_snwprintf_s(symPath, _countof(symPath), _TRUNCATE, L"%ls\\TopoHdmi0", subName);
                    HANDLE h = CreateFileW(
                        symPath,
                        GENERIC_READ | GENERIC_WRITE,
                        FILE_SHARE_READ | FILE_SHARE_WRITE,
                        NULL,
                        OPEN_EXISTING,
                        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OVERLAPPED,
                        NULL);
                    if (h != INVALID_HANDLE_VALUE) {
                        RegCloseKey(hClassKey);
                        return h;
                    }
                }
            }
        }
        RegCloseKey(hClassKey);
    }

    return INVALID_HANDLE_VALUE;
}

static BOOL
KsPropertySync(
    HANDLE hFilter,
    const GUID *PropSet,
    ULONG PropId,
    ULONG Flags,
    PVOID ValueBuf,
    ULONG ValueSize,
    _Out_opt_ DWORD *OutBytes
)
{
    KSPROPERTY prop;
    OVERLAPPED ov;
    DWORD bytes = 0;
    BOOL ok;

    if (OutBytes != NULL) {
        *OutBytes = 0;
    }
    if (hFilter == INVALID_HANDLE_VALUE) {
        return FALSE;
    }

    ZeroMemory(&prop, sizeof(prop));
    prop.Set   = *PropSet;
    prop.Id    = PropId;
    prop.Flags = Flags;

    ZeroMemory(&ov, sizeof(ov));
    ov.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (ov.hEvent == NULL) {
        return FALSE;
    }

    ok = DeviceIoControl(
        hFilter,
        IOCTL_KS_PROPERTY,
        &prop,
        sizeof(prop),
        ValueBuf,
        ValueSize,
        &bytes,
        &ov);
    if (!ok && GetLastError() == ERROR_IO_PENDING) {
        ok = GetOverlappedResult(hFilter, &ov, &bytes, TRUE);
    }

    CloseHandle(ov.hEvent);
    if (OutBytes != NULL) {
        *OutBytes = bytes;
    }
    return ok;
}

static BOOL
QueryVc7AudTelemetryHandle(HANDLE hFilter, _Out_ PVC7AUD_TELEMETRY_V1 OutTel)
{
    DWORD bytes = 0;
    ZeroMemory(OutTel, sizeof(*OutTel));
    if (!KsPropertySync(
            hFilter,
            &kPropSet_Vc7AudDiag,
            KSPROPERTY_VC7AUD_DIAG_TELEMETRY,
            KSPROPERTY_TYPE_GET,
            OutTel,
            sizeof(*OutTel),
            &bytes)) {
        return FALSE;
    }
    return (bytes >= sizeof(*OutTel) && OutTel->Magic == VC7AUD_TELEMETRY_MAGIC);
}

static BOOL
QueryVc7AudTelemetry(_Out_ PVC7AUD_TELEMETRY_V1 OutTel)
{
    HANDLE h = OpenVc7AudKsFilterHandle();
    BOOL ok;
    if (h == INVALID_HANDLE_VALUE) {
        ZeroMemory(OutTel, sizeof(*OutTel));
        return FALSE;
    }
    ok = QueryVc7AudTelemetryHandle(h, OutTel);
    CloseHandle(h);
    return ok;
}

static BOOL
ResetVc7AudStats(void)
{
    HANDLE h = OpenVc7AudKsFilterHandle();
    ULONG dummy = 0;
    BOOL ok;
    if (h == INVALID_HANDLE_VALUE) {
        return FALSE;
    }
    ok = KsPropertySync(
        h,
        &kPropSet_Vc7AudDiag,
        KSPROPERTY_VC7AUD_DIAG_RESET_STATS,
        KSPROPERTY_TYPE_SET,
        &dummy,
        sizeof(dummy),
        NULL);
    CloseHandle(h);
    return ok;
}

/* =========================================================================
 * MMDeviceAPI + DeviceTopology Endpoint Lookup & Jack Inspection
 * ========================================================================= */

typedef struct _VC7_ENDPOINT_INFO {
    WCHAR Id[256];
    WCHAR FriendlyName[256];
    WCHAR SinkDescription[64];
    WCHAR FilterSubname[64];
    DWORD State;
    ULONG PortId;
    BOOL  HasJackDesc;
    BOOL  JackIsConnected;
    DWORD JackChannelMapping;
    BOOL  HasSinkInfo;
    USHORT SinkMfgId;
    USHORT SinkProdId;
} VC7_ENDPOINT_INFO;

static void
InspectDeviceTopologyAndJack(IMMDevice *Dev, _Inout_ VC7_ENDPOINT_INFO *Info)
{
    IDeviceTopology *devTopo = NULL;
    IConnector *connFrom = NULL;
    IConnector *connTo = NULL;
    IPart *partTo = NULL;
    IDeviceTopology *adapterTopo = NULL;
    LPWSTR filterId = NULL;

    Info->PortId = 0xFFFFFFFFUL;

    if (FAILED(IMMDevice_Activate(Dev, &kIid_IDeviceTopology, CLSCTX_ALL, NULL, (void **)&devTopo)) ||
        devTopo == NULL) {
        return;
    }

    if (SUCCEEDED(IDeviceTopology_GetConnector(devTopo, 0, &connFrom)) && connFrom != NULL) {
        if (SUCCEEDED(IConnector_GetConnectedTo(connFrom, &connTo)) && connTo != NULL) {
            if (SUCCEEDED(IConnector_QueryInterface(connTo, &kIid_IPart, (void **)&partTo)) &&
                partTo != NULL) {
                IKsJackDescription *jackDesc = NULL;
                IKsJackSinkInformation *sinkInfo = NULL;

                if (SUCCEEDED(IPart_GetTopologyObject(partTo, &adapterTopo)) && adapterTopo != NULL) {
                    if (SUCCEEDED(IDeviceTopology_GetDeviceId(adapterTopo, &filterId)) && filterId != NULL) {
                        if (wcsstr(filterId, L"TopoHdmi0") != NULL || wcsstr(filterId, L"WaveHdmi0") != NULL ||
                            wcsstr(filterId, L"topohdmi0") != NULL) {
                            Info->PortId = 0UL;
                            wcscpy_s(Info->FilterSubname, _countof(Info->FilterSubname), L"TopoHdmi0");
                        } else if (wcsstr(filterId, L"TopoHdmi1") != NULL || wcsstr(filterId, L"WaveHdmi1") != NULL ||
                                   wcsstr(filterId, L"topohdmi1") != NULL) {
                            Info->PortId = 1UL;
                            wcscpy_s(Info->FilterSubname, _countof(Info->FilterSubname), L"TopoHdmi1");
                        }
                        CoTaskMemFree(filterId);
                        filterId = NULL;
                    }
                }

                if (SUCCEEDED(IPart_Activate(partTo, CLSCTX_INPROC_SERVER, &kIid_IKsJackDescription, (void **)&jackDesc)) &&
                    jackDesc != NULL) {
                    UINT jCount = 0;
                    if (SUCCEEDED(IKsJackDescription_GetJackCount(jackDesc, &jCount)) && jCount >= 1) {
                        KSJACK_DESCRIPTION jd;
                        ZeroMemory(&jd, sizeof(jd));
                        if (SUCCEEDED(IKsJackDescription_GetJackDescription(jackDesc, 0, &jd))) {
                            Info->HasJackDesc        = TRUE;
                            Info->JackIsConnected    = jd.IsConnected ? TRUE : FALSE;
                            Info->JackChannelMapping = jd.ChannelMapping;
                        }
                    }
                    IKsJackDescription_Release(jackDesc);
                }

                if (SUCCEEDED(IPart_Activate(partTo, CLSCTX_INPROC_SERVER, &kIid_IKsJackSinkInformation, (void **)&sinkInfo)) &&
                    sinkInfo != NULL) {
                    KSJACK_SINK_INFORMATION si;
                    ZeroMemory(&si, sizeof(si));
                    if (SUCCEEDED(IKsJackSinkInformation_GetJackSinkInformation(sinkInfo, &si))) {
                        Info->HasSinkInfo = TRUE;
                        Info->SinkMfgId   = si.ManufacturerId;
                        Info->SinkProdId  = si.ProductId;
                        wcsncpy_s(Info->SinkDescription, _countof(Info->SinkDescription), si.SinkDescription, _TRUNCATE);
                        if (Info->PortId == 0xFFFFFFFFUL && si.PortId.LowPart >= 1UL) {
                            Info->PortId = (ULONG)(si.PortId.LowPart - 1UL);
                        }
                    }
                    IKsJackSinkInformation_Release(sinkInfo);
                }
            }
        }
    }

    if (adapterTopo != NULL) IDeviceTopology_Release(adapterTopo);
    if (partTo != NULL)      IPart_Release(partTo);
    if (connTo != NULL)      IConnector_Release(connTo);
    if (connFrom != NULL)    IConnector_Release(connFrom);
    if (devTopo != NULL)     IDeviceTopology_Release(devTopo);
}

static ULONG
EnumVc7AudioEndpoints(
    DWORD StateMask,
    _Out_writes_(MaxOut) VC7_ENDPOINT_INFO *OutList,
    ULONG MaxOut
)
{
    IMMDeviceEnumerator *enumerator = NULL;
    IMMDeviceCollection *coll = NULL;
    UINT total = 0;
    ULONG written = 0;

    if (MaxOut > 0) {
        ZeroMemory(OutList, sizeof(VC7_ENDPOINT_INFO) * MaxOut);
    }

    if (FAILED(CoCreateInstance(
            &kClsid_MMDeviceEnumerator, NULL, CLSCTX_ALL,
            &kIid_IMMDeviceEnumerator, (void **)&enumerator)) || enumerator == NULL) {
        return 0;
    }

    /* Two passes: emit ACTIVE (0x1) & UNPLUGGED (0x8) endpoints first so stale
     * NOTPRESENT (0x4) sink cache entries never crowd out live endpoints! */
    if (SUCCEEDED(IMMDeviceEnumerator_EnumAudioEndpoints(enumerator, eRender, StateMask, &coll)) &&
        coll != NULL) {
        (VOID)IMMDeviceCollection_GetCount(coll, &total);
        for (int pass = 0; pass < 2; pass++) {
            for (UINT i = 0; i < total && written < MaxOut; i++) {
                IMMDevice *dev = NULL;
                if (SUCCEEDED(IMMDeviceCollection_Item(coll, i, &dev)) && dev != NULL) {
                    DWORD devState = 0;
                    (VOID)IMMDevice_GetState(dev, &devState);
                    BOOL isLivePass = (devState != DEVICE_STATE_NOTPRESENT);
                    if ((pass == 0 && !isLivePass) || (pass == 1 && isLivePass)) {
                        IMMDevice_Release(dev);
                        continue;
                    }

                    VC7_ENDPOINT_INFO info;
                    LPWSTR idStr = NULL;
                    IPropertyStore *props = NULL;

                    ZeroMemory(&info, sizeof(info));
                    info.PortId = 0xFFFFFFFFUL;
                    info.State  = devState;
                    if (SUCCEEDED(IMMDevice_GetId(dev, &idStr)) && idStr != NULL) {
                        wcsncpy_s(info.Id, _countof(info.Id), idStr, _TRUNCATE);
                        CoTaskMemFree(idStr);
                    }
                    if (SUCCEEDED(IMMDevice_OpenPropertyStore(dev, STGM_READ, &props)) && props != NULL) {
                        PROPVARIANT pv;
                        PropVariantInit(&pv);
                        if (SUCCEEDED(IPropertyStore_GetValue(props, &kPkey_Device_FriendlyName, &pv)) &&
                            pv.vt == VT_LPWSTR && pv.pwszVal != NULL) {
                            wcsncpy_s(info.FriendlyName, _countof(info.FriendlyName), pv.pwszVal, _TRUNCATE);
                        }
                        (VOID)PropVariantClear(&pv);
                        IPropertyStore_Release(props);
                    }

                    if (isLivePass) {
                        InspectDeviceTopologyAndJack(dev, &info);
                    }

                    if (info.PortId <= 1UL ||
                        wcsstr(info.FriendlyName, L"VideoCore VII") != NULL ||
                        wcsstr(info.FriendlyName, L"RasPutWinHD") != NULL ||
                        wcsstr(info.FriendlyName, L"SONY TV") != NULL) {
                        OutList[written++] = info;
                    }

                    IMMDevice_Release(dev);
                }
            }
        }
        IMMDeviceCollection_Release(coll);
    }

    IMMDeviceEnumerator_Release(enumerator);
    return written;
}

static BOOL
OpenEndpointByPort(
    ULONG PortId,
    DWORD StateMask,
    _Outptr_ IMMDevice **OutDev,
    _Out_opt_ VC7_ENDPOINT_INFO *OutInfo
)
{
    VC7_ENDPOINT_INFO list[8];
    ULONG count = EnumVc7AudioEndpoints(StateMask, list, _countof(list));
    IMMDeviceEnumerator *enumerator = NULL;

    *OutDev = NULL;
    if (OutInfo != NULL) {
        ZeroMemory(OutInfo, sizeof(*OutInfo));
    }

    for (ULONG i = 0; i < count; i++) {
        if (list[i].PortId == PortId) {
            if (SUCCEEDED(CoCreateInstance(
                    &kClsid_MMDeviceEnumerator, NULL, CLSCTX_ALL,
                    &kIid_IMMDeviceEnumerator, (void **)&enumerator)) && enumerator != NULL) {
                HRESULT hr = IMMDeviceEnumerator_GetDevice(enumerator, list[i].Id, OutDev);
                IMMDeviceEnumerator_Release(enumerator);
                if (SUCCEEDED(hr) && *OutDev != NULL) {
                    if (OutInfo != NULL) {
                        *OutInfo = list[i];
                    }
                    return TRUE;
                }
            }
        }
    }
    return FALSE;
}

static void
QueryPort0EndpointStates(
    _Out_ ULONG *OutActiveCount,
    _Out_ DWORD *OutDisconnectedMask
)
{
    VC7_ENDPOINT_INFO *eps = (VC7_ENDPOINT_INFO *)calloc(128, sizeof(VC7_ENDPOINT_INFO));
    ULONG n = (eps != NULL) ? EnumVc7AudioEndpoints(DEVICE_STATEMASK_ALL, eps, 128UL) : 0UL;
    ULONG act = 0UL;
    DWORD disc = 0U;

    for (ULONG i = 0; i < n; i++) {
        BOOL isPort0 = (eps[i].PortId == 0UL) ||
                       (wcsstr(eps[i].FriendlyName, L"RasPutWinHD") != NULL);
        if (isPort0) {
            if (eps[i].State == DEVICE_STATE_ACTIVE) {
                act++;
            } else {
                disc |= eps[i].State;
            }
        }
    }
    if (eps != NULL) {
        free(eps);
    }
    *OutActiveCount      = act;
    *OutDisconnectedMask = disc;
}

static BOOL
EnsureSonyTvTarget1Active(D3DKMT_HANDLE hAdapter, _Out_opt_ VC7_ENDPOINT_INFO *OutEp1)
{
    UCHAR sonyEdid[256];
    VC7_HDMI_AUDIO_ESCAPE_PACKET kmPkt;

    BuildSonyTv256Edid(sonyEdid);
    DeleteVc7ParamValue(L"TestSimulateNoHpd");
    if (!SetVc7ParamBinary(L"TestEdidTarget1", sonyEdid, sizeof(sonyEdid))) {
        fprintf(stderr, "Failed to write TestEdidTarget1 to registry\n");
        return FALSE;
    }
    if (!TriggerVc7HpdRefresh(hAdapter)) {
        fprintf(stderr, "TriggerVc7HpdRefresh failed for TestEdidTarget1\n");
        return FALSE;
    }

    if (QueryVc7KmAudioTelemetry(hAdapter, &kmPkt) && !kmPkt.Eld[1].PoweredOn) {
        (VOID)SendVc7ModesetEscape(hAdapter, 1UL, 1920UL, 1080UL, 60UL);
    }

    for (ULONG waitMs = 0; waitMs < 6000UL; waitMs += 100UL) {
        IMMDevice *dev1 = NULL;
        VC7_ENDPOINT_INFO ep1;
        if (OpenEndpointByPort(1UL, DEVICE_STATE_ACTIVE, &dev1, &ep1)) {
            IMMDevice_Release(dev1);
            if ((wcsstr(ep1.FriendlyName, L"SONY TV") != NULL ||
                 wcsstr(ep1.SinkDescription, L"SONY TV") != NULL) &&
                ep1.SinkProdId == 0x01A2U) {
                if (OutEp1 != NULL) {
                    *OutEp1 = ep1;
                }
                return TRUE;
            }
        }
        Sleep(100);
    }

    fprintf(stderr, "Timed out waiting for active SONY TV endpoint on Port 1\n");
    return FALSE;
}

static void
CleanupTestOverridesAndRestoreHdmi0(D3DKMT_HANDLE hAdapter)
{
    VC7_HDMI_AUDIO_ESCAPE_PACKET kmPkt;

    DeleteVc7ParamValue(L"TestSimulateNoHpd");
    DeleteVc7ParamValue(L"TestEdidTarget1");
    DeleteVc7ParamValue(L"TestForceHpdMask");
    (VOID)SendVc7DpmsEscape(hAdapter, DISPLAY_ADAPTER_HW_ID, FALSE);
    (VOID)TriggerVc7HpdRefresh(hAdapter);
    (VOID)RestoreVc7VidPn(hAdapter);

    if (QueryVc7KmAudioTelemetry(hAdapter, &kmPkt)) {
        if (kmPkt.Eld[0].Connected &&
            (!kmPkt.Eld[0].PoweredOn || kmPkt.Eld[0].PixelClockHz != 74250000UL)) {
            (VOID)SendVc7ModesetEscape(hAdapter, 0UL, 1280UL, 720UL, 60UL);
        }
    }
    NudgeDwmDesktopFlip();
    for (ULONG w = 0; w < 30UL; w++) {
        IMMDevice *d0 = NULL;
        if (OpenEndpointByPort(0UL, DEVICE_STATE_ACTIVE, &d0, NULL)) {
            IMMDevice_Release(d0);
            break;
        }
        Sleep(100);
    }
}

/* =========================================================================
 * Subcommand 1: telemetry
 * ========================================================================= */

static int
CmdTelemetry(D3DKMT_HANDLE hAdapter)
{
    VC7_HDMI_AUDIO_ESCAPE_PACKET km;
    VC7_WDDM2_ESCAPE_PACKET w2;
    VC7AUD_TELEMETRY_V1 aud;
    VC7_ENDPOINT_INFO eps[8];
    ULONG epCount;
    DWORD vc7kmInstances  = QueryServiceEnumCount(L"vc7km");
    DWORD vc7audInstances = QueryServiceEnumCount(L"vc7aud");

    if (!QueryVc7KmAudioTelemetry(hAdapter, &km)) {
        fprintf(stderr, "QueryVc7KmAudioTelemetry failed\n");
        return 1;
    }
    (VOID)QueryVc7KmWddm2Telemetry(hAdapter, &w2);

    if (!QueryVc7AudTelemetry(&aud)) {
        fprintf(stderr, "QueryVc7AudTelemetry (KSPROPSETID_Vc7AudDiag) failed\n");
        return 1;
    }

    printf("VC7_ENUM_INSTANCES: vc7km=%lu vc7aud=%lu (DMA0+DMA1) providerConnected=%lu qpcFreqHz=%llu\n",
           (unsigned long)vc7kmInstances, (unsigned long)vc7audInstances,
           aud.ProviderConnected, (unsigned long long)aud.QpcFreqHz);
    printf("VC7KM_AUDIO_HW: verified=%lu steppingD0=%lu hsmClkHz=%lu porMap0=0x%08lX porMap1=0x%08lX mmuFaults=%llu maxIsrUs=%lu maxDpcUs=%lu\n",
           km.AudioHwVerified, km.Base.IsSteppingD0, km.HsmClockHz,
           km.TxMaiChannelMapPor[0], km.TxMaiChannelMapPor[1],
           (unsigned long long)w2.MmuFaultCount, w2.Base.MaxIsrTimeUs, w2.Base.MaxDpcTimeUs);

    for (ULONG p = 0; p < VC7_HDMI_MAX_PORTS; p++) {
        const VC7_HDMI_ELD_INFO *e       = &km.Eld[p];
        const VC7AUD_PORT_TELEMETRY *pt  = &aud.Ports[p];
        ULONG acrN                       = km.CrpCfg[p] & 0xFFFFFUL;

        printf("PORT%lu_KM_ELD: conn=%u pwr=%u hdmi=%u hasAudio=%u basic=%u name=\"%ls\" mfg=0x%04X prod=0x%04X "
               "maxCh=%u spk=0x%02X sads=%u rates=0x%02lX bits=0x%02lX pclkHz=%lu dreq=%lu maiPhys=0x%llX\n",
               p, (unsigned)e->Connected, (unsigned)e->PoweredOn, (unsigned)e->IsHdmiSink,
               (unsigned)e->HasAudio, (unsigned)e->BasicAudio, e->MonitorName,
               (unsigned)e->ManufacturerId, (unsigned)e->ProductId,
               (unsigned)e->MaxLpcmChannels, (unsigned)e->SpeakerAllocMask, (unsigned)e->SadCount,
               e->SupportedRatesMask, e->SupportedBitsMask, e->PixelClockHz,
               e->DmaDreq, (unsigned long long)e->MaiDataPhysAddr);
        printf("PORT%lu_KM_REGS: maiCtl=0x%08lX maiFmt=0x%08lX maiSmp=0x%08lX txAudPkt=0x%08lX "
               "ramPktCfg=0x%08lX ramPktSt=0x%08lX acrN=%lu cts0=%lu\n",
               p, km.MaiCtl[p], km.MaiFmt[p], km.MaiSmp[p], km.TxAudioPktConfig[p],
               km.RamPacketConfig[p], km.RamPacketStatus[p], acrN, km.Cts0[p]);
        printf("PORT%lu_AUD_DMA: state=%lu rate=%lu ch=%lu bits=%lu/%lu notify=%lu scbs=%lu "
               "clientRing=%lu shadowRing=%lu shadowPhys=0x%llX scbPhys=0x%llX "
               "dmaCs=0x%08lX dmaSrc=0x%08lX(hi=0x%02lX) dmaLen=%lu mai=0x%08lX "
               "irqs=%llu periods=%llu frames=%llu underrun=%lu dmaErr=%lu(dbg=0x%lX) "
               "maxIsrUs=%lu maxDpcUs=%lu jack=%lu cfgId=0x%08lX\n",
               p, pt->StreamState, pt->ActiveRateHz, pt->ActiveChannels,
               pt->ActiveValidBits, pt->ActiveContainerBits,
               pt->NotificationCount, pt->ScbCount,
               pt->ClientRingBytes, pt->ShadowRingBytes,
               (unsigned long long)pt->ShadowPhysBase, (unsigned long long)pt->ScbPhysBase,
               pt->LiveDmaCs, pt->LiveDmaSrc, pt->LiveDmaSrci & 0xFFUL, pt->LiveDmaLen,
               pt->LiveMaiStatus,
               (unsigned long long)pt->IrqCount, (unsigned long long)pt->PeriodCount,
               (unsigned long long)pt->FormattedFrames,
               pt->UnderrunCount, pt->DmaErrorCount, pt->LastDmaDebug,
               pt->MaxIsrUs, pt->MaxDpcUs, pt->JackConnected, pt->JackConfigId);
    }

    epCount = EnumVc7AudioEndpoints(DEVICE_STATEMASK_ALL, eps, _countof(eps));
    printf("VC7_ENDPOINTS_TOTAL: %lu\n", epCount);
    for (ULONG i = 0; i < epCount; i++) {
        printf("  EP[%lu]: port=%lu state=0x%lX jackConn=%d chMap=0x%lX sink=\"%ls\" friendly=\"%ls\"\n",
               i, eps[i].PortId, (unsigned long)eps[i].State,
               eps[i].JackIsConnected ? 1 : 0, (unsigned long)eps[i].JackChannelMapping,
               eps[i].SinkDescription, eps[i].FriendlyName);
    }

    if (km.AudioHwVerified == 1UL &&
        km.TxMaiChannelMapPor[0] == 0x76543210UL &&
        aud.ProviderConnected == 1UL &&
        vc7kmInstances >= 1U &&
        vc7audInstances == 2U) {
        printf("VC7_AUDIO_TELEMETRY: PASS\n");
        return 0;
    }

    printf("VC7_AUDIO_TELEMETRY: FAIL\n");
    return 1;
}

/* =========================================================================
 * Subcommand 2: --shared-loopback <sec> (997 Hz Sine + Exact Parseval SNR)
 * ========================================================================= */

typedef struct _SHARED_RENDER_CTX {
    IMMDevice      *Device;
    volatile LONG   StopFlag;
    volatile LONG   RenderStarted;
    volatile LONG   ErrorHr;
    ULONGLONG       FramesWritten;
} SHARED_RENDER_CTX;

static void
FillSineFloat32Stereo(
    _Out_writes_(Frames * 2) float *Buf,
    UINT32 Frames,
    ULONG *InOutPhaseIdx,
    ULONG FreqNum,
    ULONG RateHz
)
{
    ULONG ph = *InOutPhaseIdx;
    for (UINT32 f = 0; f < Frames; f++) {
        float s = (float)(0.5 * sin((2.0 * VC7_PI * (double)ph) / (double)RateHz));
        Buf[f * 2U + 0U] = s;
        Buf[f * 2U + 1U] = s;
        ph += FreqNum;
        if (ph >= RateHz) {
            ph -= RateHz;
        }
    }
    *InOutPhaseIdx = ph;
}

static DWORD WINAPI
SharedSineRenderThread(LPVOID Param)
{
    SHARED_RENDER_CTX *ctx = (SHARED_RENDER_CTX *)Param;
    IAudioClient *client = NULL;
    IAudioRenderClient *render = NULL;
    ISimpleAudioVolume *vol = NULL;
    WAVEFORMATEX *mixFmt = NULL;
    HANDLE hEvt = NULL;
    HANDLE hMmcss = NULL;
    DWORD taskIdx = 0;
    UINT32 bufFrames = 0;
    ULONG phaseIdx = 0;
    HRESULT hr;

    hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    if (FAILED(hr)) {
        InterlockedExchange(&ctx->ErrorHr, (LONG)hr);
        return 1;
    }

    hMmcss = AvSetMmThreadCharacteristicsW(L"Pro Audio", &taskIdx);
    hEvt   = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (hEvt == NULL) {
        InterlockedExchange(&ctx->ErrorHr, (LONG)E_OUTOFMEMORY);
        goto cleanup;
    }

    hr = IMMDevice_Activate(ctx->Device, &kIid_IAudioClient, CLSCTX_ALL, NULL, (void **)&client);
    if (FAILED(hr) || client == NULL) {
        InterlockedExchange(&ctx->ErrorHr, (LONG)hr);
        goto cleanup;
    }

    hr = IAudioClient_GetMixFormat(client, &mixFmt);
    if (FAILED(hr) || mixFmt == NULL) {
        InterlockedExchange(&ctx->ErrorHr, (LONG)hr);
        goto cleanup;
    }

    if (mixFmt->nChannels != 2 || mixFmt->nSamplesPerSec != 48000 || mixFmt->wBitsPerSample != 32) {
        fprintf(stderr, "Unexpected Shared MixFormat: ch=%u rate=%lu bits=%u\n",
                mixFmt->nChannels, mixFmt->nSamplesPerSec, mixFmt->wBitsPerSample);
        InterlockedExchange(&ctx->ErrorHr, (LONG)AUDCLNT_E_UNSUPPORTED_FORMAT);
        goto cleanup;
    }

    /* 50 ms Shared buffer with event callback for rock-solid scheduling under heavy 3D load */
    hr = IAudioClient_Initialize(
        client,
        AUDCLNT_SHAREMODE_SHARED,
        AUDCLNT_STREAMFLAGS_EVENTCALLBACK,
        500000,
        0,
        mixFmt,
        NULL);
    if (FAILED(hr)) {
        InterlockedExchange(&ctx->ErrorHr, (LONG)hr);
        goto cleanup;
    }

    hr = IAudioClient_SetEventHandle(client, hEvt);
    if (FAILED(hr)) {
        InterlockedExchange(&ctx->ErrorHr, (LONG)hr);
        goto cleanup;
    }

    if (SUCCEEDED(IAudioClient_GetService(client, &kIid_ISimpleAudioVolume, (void **)&vol)) && vol != NULL) {
        (VOID)ISimpleAudioVolume_SetMute(vol, FALSE, NULL);
        (VOID)ISimpleAudioVolume_SetMasterVolume(vol, 1.0f, NULL);
        ISimpleAudioVolume_Release(vol);
        vol = NULL;
    }

    hr = IAudioClient_GetBufferSize(client, &bufFrames);
    if (FAILED(hr) || bufFrames == 0) {
        InterlockedExchange(&ctx->ErrorHr, (LONG)hr);
        goto cleanup;
    }

    hr = IAudioClient_GetService(client, &kIid_IAudioRenderClient, (void **)&render);
    if (FAILED(hr) || render == NULL) {
        InterlockedExchange(&ctx->ErrorHr, (LONG)hr);
        goto cleanup;
    }

    {
        BYTE *pData = NULL;
        hr = IAudioRenderClient_GetBuffer(render, bufFrames, &pData);
        if (FAILED(hr) || pData == NULL) {
            InterlockedExchange(&ctx->ErrorHr, (LONG)hr);
            goto cleanup;
        }
        FillSineFloat32Stereo((float *)pData, bufFrames, &phaseIdx, 997UL, 48000UL);
        (VOID)IAudioRenderClient_ReleaseBuffer(render, bufFrames, 0);
        ctx->FramesWritten += bufFrames;
    }

    hr = IAudioClient_Start(client);
    if (FAILED(hr)) {
        InterlockedExchange(&ctx->ErrorHr, (LONG)hr);
        goto cleanup;
    }
    InterlockedExchange(&ctx->RenderStarted, 1L);

    while (InterlockedCompareExchange(&ctx->StopFlag, 0, 0) == 0) {
        DWORD wr = WaitForSingleObject(hEvt, 200);
        if (wr == WAIT_OBJECT_0 || wr == WAIT_TIMEOUT) {
            UINT32 padding = 0;
            hr = IAudioClient_GetCurrentPadding(client, &padding);
            if (FAILED(hr)) {
                InterlockedExchange(&ctx->ErrorHr, (LONG)hr);
                break;
            }
            if (bufFrames > padding) {
                UINT32 avail = bufFrames - padding;
                BYTE *pData = NULL;
                hr = IAudioRenderClient_GetBuffer(render, avail, &pData);
                if (SUCCEEDED(hr) && pData != NULL) {
                    FillSineFloat32Stereo((float *)pData, avail, &phaseIdx, 997UL, 48000UL);
                    (VOID)IAudioRenderClient_ReleaseBuffer(render, avail, 0);
                    ctx->FramesWritten += avail;
                }
            }
        }
    }

    (VOID)IAudioClient_Stop(client);

cleanup:
    if (render != NULL) IAudioRenderClient_Release(render);
    if (client != NULL) IAudioClient_Release(client);
    if (mixFmt != NULL) CoTaskMemFree(mixFmt);
    if (hEvt != NULL)   CloseHandle(hEvt);
    if (hMmcss != NULL) AvRevertMmThreadCharacteristics(hMmcss);
    CoUninitialize();
    return 0;
}

static BOOL
VerifySharedPcmAutoConvertSmoke(IMMDevice *Dev, USHORT ValidBits, USHORT ContainerBits)
{
    IAudioClient *client = NULL;
    IAudioRenderClient *render = NULL;
    WAVEFORMATEXTENSIBLE wfex;
    UINT32 bufFrames = 0;
    BYTE *pData = NULL;
    HRESULT hr;
    BOOL ok = FALSE;

    ZeroMemory(&wfex, sizeof(wfex));
    wfex.Format.wFormatTag           = WAVE_FORMAT_EXTENSIBLE;
    wfex.Format.nChannels            = 2;
    wfex.Format.nSamplesPerSec       = 48000;
    wfex.Format.wBitsPerSample       = ContainerBits;
    wfex.Format.nBlockAlign          = (WORD)(2U * (ContainerBits / 8U));
    wfex.Format.nAvgBytesPerSec      = 48000UL * wfex.Format.nBlockAlign;
    wfex.Format.cbSize               = sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX);
    wfex.Samples.wValidBitsPerSample = ValidBits;
    wfex.dwChannelMask               = KSAUDIO_SPEAKER_STEREO;
    wfex.SubFormat                   = kSubFormat_PCM;

    hr = IMMDevice_Activate(Dev, &kIid_IAudioClient, CLSCTX_ALL, NULL, (void **)&client);
    if (FAILED(hr) || client == NULL) {
        return FALSE;
    }

    hr = IAudioClient_Initialize(
        client,
        AUDCLNT_SHAREMODE_SHARED,
        AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
        300000,
        0,
        &wfex.Format,
        NULL);
    if (FAILED(hr)) {
        fprintf(stderr, "Shared PCM %u-in-%u Initialize failed: 0x%08lX\n",
                ValidBits, ContainerBits, (unsigned long)hr);
        goto cleanup;
    }

    if (FAILED(IAudioClient_GetBufferSize(client, &bufFrames)) || bufFrames == 0) {
        goto cleanup;
    }
    if (FAILED(IAudioClient_GetService(client, &kIid_IAudioRenderClient, (void **)&render)) || render == NULL) {
        goto cleanup;
    }

    if (SUCCEEDED(IAudioRenderClient_GetBuffer(render, bufFrames, &pData)) && pData != NULL) {
        for (UINT32 f = 0; f < bufFrames; f++) {
            double s = 0.5 * sin((2.0 * VC7_PI * 997.0 * (double)f) / 48000.0);
            if (ContainerBits == 16) {
                SHORT v16 = (SHORT)(s * 32767.0);
                ((SHORT *)pData)[f * 2U + 0U] = v16;
                ((SHORT *)pData)[f * 2U + 1U] = v16;
            } else {
                LONG v32 = ((LONG)(s * 8388607.0)) << 8;
                ((LONG *)pData)[f * 2U + 0U] = v32;
                ((LONG *)pData)[f * 2U + 1U] = v32;
            }
        }
        (VOID)IAudioRenderClient_ReleaseBuffer(render, bufFrames, 0);
    }

    if (SUCCEEDED(IAudioClient_Start(client))) {
        Sleep(180);
        (VOID)IAudioClient_Stop(client);
        ok = TRUE;
    }

cleanup:
    if (render != NULL) IAudioRenderClient_Release(render);
    if (client != NULL) IAudioClient_Release(client);
    return ok;
}

static int
CmdSharedLoopback(D3DKMT_HANDLE hAdapter, ULONG DurationSec)
{
    IMMDevice *dev0 = NULL;
    VC7_ENDPOINT_INFO ep0;
    IAudioClient *capClient = NULL;
    IAudioCaptureClient *capSvc = NULL;
    WAVEFORMATEX *capFmt = NULL;
    SHARED_RENDER_CTX rctx;
    HANDLE hRenderThread = NULL;
    HANDLE hMmcss = NULL;
    DWORD taskIdx = 0;
    double *cosTab = NULL;
    double *sinTab = NULL;
    LARGE_INTEGER freq, tCapStart, tNow, tDma0, tDma1;
    VC7AUD_TELEMETRY_V1 audStart, audEnd;
    VC7_HDMI_AUDIO_ESCAPE_PACKET kmMid;
    BOOL haveMidTelemetry = FALSE;
    HRESULT hr;
    int rc = 1;

    /* Streaming 997 Hz Parseval DFT + 10ms RMS dropout analyzer state */
    const ULONG settleFramesTarget = 9600UL;  /* Skip initial 200 ms settle */
    const ULONG blockLen           = 48000UL; /* Exact 1.000s = 997.000 integer cycles */
    ULONG settleSkipped            = 0UL;
    ULONG blockPos                 = 0UL;
    ULONG blocksCompleted          = 0UL;
    double blkSumY = 0.0, blkSumY2 = 0.0, blkSumC = 0.0, blkSumS = 0.0;
    double totalSignalPwr = 0.0, totalNoisePwr = 0.0;
    double worstBlockSnrDb = 999.0;
    double prevBlockPhase = 0.0;
    double maxPhaseStepRad = 0.0;
    ULONG phaseJumpCount = 0UL;

    ULONG win10Pos = 0UL;
    double win10SumSq = 0.0;
    double min10msRms = 999.0;
    ULONG dropout10msCount = 0UL;
    ULONG curZeroRun = 0UL;
    ULONG maxZeroRun = 0UL;
    ULONGLONG analyzedFrames = 0ULL;

    if (DurationSec == 0UL) {
        DurationSec = 5UL;
    }

    QueryPerformanceFrequency(&freq);
    ZeroMemory(&rctx, sizeof(rctx));
    ZeroMemory(&audStart, sizeof(audStart));
    ZeroMemory(&audEnd, sizeof(audEnd));
    ZeroMemory(&kmMid, sizeof(kmMid));

    if (!OpenEndpointByPort(0UL, DEVICE_STATE_ACTIVE, &dev0, &ep0)) {
        fprintf(stderr, "HDMI0 active audio endpoint not found!\n");
        return 1;
    }

    printf("SHARED_EP0: friendly=\"%ls\" sink=\"%ls\" jackConn=%d chMap=0x%lX\n",
           ep0.FriendlyName, ep0.SinkDescription,
           ep0.JackIsConnected ? 1 : 0, (unsigned long)ep0.JackChannelMapping);

    if (wcsstr(ep0.FriendlyName, L"RasPutWinHD") == NULL ||
        wcsstr(ep0.SinkDescription, L"RasPutWinHD") == NULL ||
        !ep0.JackIsConnected) {
        fprintf(stderr, "Endpoint friendly/sink validation failed on HDMI0\n");
        goto cleanup;
    }

    /* Validate Shared-mode 16-bit & 24-bit PCM formats before timed float32 loopback run */
    if (!VerifySharedPcmAutoConvertSmoke(dev0, 16U, 16U) ||
        !VerifySharedPcmAutoConvertSmoke(dev0, 24U, 32U)) {
        fprintf(stderr, "Shared-mode 16-bit / 24-bit PCM smoke failed\n");
        goto cleanup;
    }

    cosTab = (double *)malloc(sizeof(double) * blockLen);
    sinTab = (double *)malloc(sizeof(double) * blockLen);
    if (cosTab == NULL || sinTab == NULL) {
        goto cleanup;
    }
    for (ULONG k = 0; k < blockLen; k++) {
        ULONG ph = (ULONG)(((ULONGLONG)k * 997ULL) % (ULONGLONG)blockLen);
        double ang = (2.0 * VC7_PI * (double)ph) / (double)blockLen;
        cosTab[k] = cos(ang);
        sinTab[k] = sin(ang);
    }

    (VOID)ResetVc7AudStats();

    hr = IMMDevice_Activate(dev0, &kIid_IAudioClient, CLSCTX_ALL, NULL, (void **)&capClient);
    if (FAILED(hr) || capClient == NULL) {
        fprintf(stderr, "Loopback Activate(IAudioClient) failed: 0x%08lX\n", (unsigned long)hr);
        goto cleanup;
    }

    hr = IAudioClient_GetMixFormat(capClient, &capFmt);
    if (FAILED(hr) || capFmt == NULL) {
        fprintf(stderr, "Loopback GetMixFormat failed: 0x%08lX\n", (unsigned long)hr);
        goto cleanup;
    }

    hr = IAudioClient_Initialize(
        capClient,
        AUDCLNT_SHAREMODE_SHARED,
        AUDCLNT_STREAMFLAGS_LOOPBACK,
        2000000, /* 200 ms loopback ring */
        0,
        capFmt,
        NULL);
    if (FAILED(hr)) {
        fprintf(stderr, "Loopback Initialize failed: 0x%08lX\n", (unsigned long)hr);
        goto cleanup;
    }

    hr = IAudioClient_GetService(capClient, &kIid_IAudioCaptureClient, (void **)&capSvc);
    if (FAILED(hr) || capSvc == NULL) {
        fprintf(stderr, "Loopback GetService(IAudioCaptureClient) failed: 0x%08lX\n", (unsigned long)hr);
        goto cleanup;
    }

    rctx.Device = dev0;
    hRenderThread = CreateThread(NULL, 0, SharedSineRenderThread, &rctx, 0, NULL);
    if (hRenderThread == NULL) {
        goto cleanup;
    }

    for (ULONG w = 0; w < 100UL && rctx.RenderStarted == 0 && rctx.ErrorHr == 0; w++) {
        Sleep(10);
    }
    if (rctx.ErrorHr != 0 || rctx.RenderStarted == 0) {
        fprintf(stderr, "Shared render thread failed to start: 0x%08lX\n", (unsigned long)rctx.ErrorHr);
        goto cleanup;
    }

    hr = IAudioClient_Start(capClient);
    if (FAILED(hr)) {
        fprintf(stderr, "Loopback Start failed: 0x%08lX\n", (unsigned long)hr);
        goto cleanup;
    }

    hMmcss = AvSetMmThreadCharacteristicsW(L"Pro Audio", &taskIdx);
    QueryPerformanceCounter(&tCapStart);
    tDma0 = tCapStart;
    tDma1 = tCapStart;

    for (;;) {
        UINT32 pktLen = 0;
        QueryPerformanceCounter(&tNow);
        double elapsed = QpcDeltaSec(tCapStart, tNow, freq);

        if (!haveMidTelemetry && elapsed >= 0.30) {
            (VOID)ResetVc7AudStats();
            (VOID)QueryVc7AudTelemetry(&audStart);
            QueryPerformanceCounter(&tDma0);
            (VOID)QueryVc7KmAudioTelemetry(hAdapter, &kmMid);
            haveMidTelemetry = TRUE;
        }

        if (elapsed >= ((double)DurationSec + 0.35)) {
            (VOID)QueryVc7AudTelemetry(&audEnd);
            QueryPerformanceCounter(&tDma1);
            break;
        }

        hr = IAudioCaptureClient_GetNextPacketSize(capSvc, &pktLen);
        if (FAILED(hr)) {
            fprintf(stderr, "Loopback GetNextPacketSize failed: 0x%08lX\n", (unsigned long)hr);
            break;
        }

        if (pktLen == 0) {
            Sleep(4);
            continue;
        }

        while (pktLen > 0) {
            BYTE *pData = NULL;
            UINT32 numFrames = 0;
            DWORD flags = 0;

            hr = IAudioCaptureClient_GetBuffer(capSvc, &pData, &numFrames, &flags, NULL, NULL);
            if (FAILED(hr)) {
                pktLen = 0;
                break;
            }

            const float *samples = (const float *)pData;
            BOOL silentFlag = ((flags & AUDCLNT_BUFFERFLAGS_SILENT) != 0);

            for (UINT32 f = 0; f < numFrames; f++) {
                double yL = (silentFlag || samples == NULL) ? 0.0 : (double)samples[f * 2U + 0U];
                double yR = (silentFlag || samples == NULL) ? 0.0 : (double)samples[f * 2U + 1U];
                double y  = 0.5 * (yL + yR);

                if (settleSkipped < settleFramesTarget) {
                    settleSkipped++;
                    continue;
                }

                analyzedFrames++;

                if (fabs(yL) < 1.0e-5 && fabs(yR) < 1.0e-5) {
                    curZeroRun++;
                    if (curZeroRun > maxZeroRun) {
                        maxZeroRun = curZeroRun;
                    }
                } else {
                    curZeroRun = 0UL;
                }

                win10SumSq += y * y;
                if (++win10Pos == 480UL) {
                    double rms10 = sqrt(win10SumSq / 480.0);
                    if (rms10 < min10msRms) {
                        min10msRms = rms10;
                    }
                    if (rms10 < 0.20) {
                        dropout10msCount++;
                    }
                    win10Pos   = 0UL;
                    win10SumSq = 0.0;
                }

                blkSumY  += y;
                blkSumY2 += y * y;
                blkSumC  += y * cosTab[blockPos];
                blkSumS  += y * sinTab[blockPos];

                if (++blockPos == blockLen) {
                    double nD     = (double)blockLen;
                    double meanY  = blkSumY / nD;
                    double ampC   = (2.0 / nD) * blkSumC;
                    double ampS   = (2.0 / nD) * blkSumS;
                    double sigPwr = 0.5 * (ampC * ampC + ampS * ampS);
                    double totAc  = (blkSumY2 / nD) - (meanY * meanY);
                    double noiPwr = totAc - sigPwr;
                    if (noiPwr < 1.0e-16) {
                        noiPwr = 1.0e-16;
                    }
                    double blkSnr = (sigPwr > 1.0e-12) ? (10.0 * log10(sigPwr / noiPwr)) : 0.0;
                    double phRad  = atan2(ampS, ampC);

                    if (blkSnr < worstBlockSnrDb) {
                        worstBlockSnrDb = blkSnr;
                    }
                    if (blocksCompleted > 0UL) {
                        double dPh = fabs(phRad - prevBlockPhase);
                        if (dPh > VC7_PI) {
                            dPh = (2.0 * VC7_PI) - dPh;
                        }
                        if (dPh > maxPhaseStepRad) {
                            maxPhaseStepRad = dPh;
                        }
                        if (dPh > 0.02) {
                            phaseJumpCount++;
                        }
                    }
                    prevBlockPhase   = phRad;
                    totalSignalPwr  += sigPwr;
                    totalNoisePwr   += noiPwr;
                    blocksCompleted++;

                    blockPos = 0UL;
                    blkSumY = blkSumY2 = blkSumC = blkSumS = 0.0;
                }
            }

            (VOID)IAudioCaptureClient_ReleaseBuffer(capSvc, numFrames);
            if (FAILED(IAudioCaptureClient_GetNextPacketSize(capSvc, &pktLen))) {
                break;
            }
        }
    }

    if (hMmcss != NULL) {
        AvRevertMmThreadCharacteristics(hMmcss);
        hMmcss = NULL;
    }

    (VOID)IAudioClient_Stop(capClient);
    InterlockedExchange(&rctx.StopFlag, 1L);
    WaitForSingleObject(hRenderThread, 5000);
    CloseHandle(hRenderThread);
    hRenderThread = NULL;

    {
        double overallSnrDb = (blocksCompleted > 0UL && totalSignalPwr > 1.0e-12)
                                  ? (10.0 * log10(totalSignalPwr / totalNoisePwr))
                                  : 0.0;
        double dtDma = QpcDeltaSec(tDma0, tDma1, freq);
        const VC7AUD_PORT_TELEMETRY *p0 = &audStart.Ports[0];
        const VC7AUD_PORT_TELEMETRY *p1 = &audEnd.Ports[0];
        ULONGLONG irqDelta = (p1->IrqCount >= p0->IrqCount) ? (p1->IrqCount - p0->IrqCount) : 0ULL;
        ULONG bytesPerScb  = (p1->ScbCount > 0UL) ? (p1->ShadowRingBytes / p1->ScbCount) : 0UL;
        double approxBps   = 0.0;
        if (dtDma > 0.1 && bytesPerScb > 0UL && p1->ShadowRingBytes > 0UL) {
            ULONG ringB = p1->ShadowRingBytes;
            ULONG scbCnt = p1->ScbCount;
            ULONG off0 = (ULONG)(((((ULONGLONG)(p0->LiveDmaSrci & 0xFFUL) << 32) | (ULONGLONG)p0->LiveDmaSrc) -
                                  p0->ShadowPhysBase) % (ULONGLONG)ringB);
            ULONG off1 = (ULONG)(((((ULONGLONG)(p1->LiveDmaSrci & 0xFFUL) << 32) | (ULONGLONG)p1->LiveDmaSrc) -
                                  p1->ShadowPhysBase) % (ULONGLONG)ringB);
            ULONG idx0 = off0 / bytesPerScb;
            ULONG idx1 = off1 / bytesPerScb;
            ULONG rem0 = off0 % bytesPerScb;
            ULONG rem1 = off1 % bytesPerScb;
            ULONGLONG adjIrq = irqDelta;
            ULONG modDiff = (ULONG)(((ULONGLONG)idx1 + (ULONGLONG)scbCnt -
                                     (((ULONGLONG)idx0 + irqDelta) % (ULONGLONG)scbCnt)) % (ULONGLONG)scbCnt);
            if (modDiff != 0UL) {
                if (scbCnt == 2UL) {
                    if (rem1 <= rem0) {
                        adjIrq = irqDelta + 1ULL;
                    } else if (irqDelta > 0ULL) {
                        adjIrq = irqDelta - 1ULL;
                    }
                } else if (modDiff == 1UL) {
                    adjIrq = irqDelta + 1ULL;
                } else if (modDiff == (scbCnt - 1UL) && irqDelta > 0ULL) {
                    adjIrq = irqDelta - 1ULL;
                }
            }
            LONGLONG exactBytes = (LONGLONG)(adjIrq * (ULONGLONG)bytesPerScb) + (LONGLONG)rem1 - (LONGLONG)rem0;
            if (exactBytes > 0) {
                approxBps = (double)exactBytes / dtDma;
            }
        }
        ULONG maiErr       = p1->LiveMaiStatus & 0x06UL; /* ERRORE | ERRORF */
        ULONG audPktActive = (kmMid.RamPacketStatus[0] >> 4) & 1UL;
        ULONG aviPktActive = (kmMid.RamPacketStatus[0] >> 2) & 1UL;

        printf("SHARED_LOOPBACK_SUMMARY: sec=%lu blocks=%lu frames=%llu overallSnrDb=%.2f worst1sSnrDb=%.2f "
               "min10msRms=%.4f dropouts10ms=%lu maxZeroRun=%lu phaseJumps=%lu(maxStep=%.5f) "
               "irqDelta=%llu dmaBps=%.1f underrun=%lu dmaErr=%lu mai=0x%08lX "
               "maxIsrUs=%lu maxDpcUs=%lu pkt(avi=%lu,aud=%lu) N=%lu CTS=%lu\n",
               DurationSec, blocksCompleted, analyzedFrames,
               overallSnrDb, worstBlockSnrDb,
               min10msRms, dropout10msCount, maxZeroRun, phaseJumpCount, maxPhaseStepRad,
               irqDelta, approxBps,
               p1->UnderrunCount, p1->DmaErrorCount, p1->LiveMaiStatus,
               p1->MaxIsrUs, p1->MaxDpcUs,
               aviPktActive, audPktActive,
               kmMid.CrpCfg[0] & 0xFFFFFUL, kmMid.Cts0[0]);

        if (rctx.ErrorHr == 0 &&
            blocksCompleted >= (DurationSec >= 2UL ? (DurationSec - 1UL) : 1UL) &&
            overallSnrDb >= 70.0 &&
            worstBlockSnrDb >= 70.0 &&
            dropout10msCount == 0UL &&
            phaseJumpCount == 0UL &&
            maxZeroRun < 24UL &&
            irqDelta >= (ULONGLONG)(DurationSec * 40UL) &&
            p1->UnderrunCount == 0UL &&
            p1->DmaErrorCount == 0UL &&
            maiErr == 0UL &&
            audPktActive == 1UL &&
            aviPktActive == 1UL) {
            printf("TEST_SHARED_LOOPBACK: PASS\n");
            rc = 0;
        } else {
            printf("TEST_SHARED_LOOPBACK: FAIL\n");
        }
    }

cleanup:
    if (hMmcss != NULL) AvRevertMmThreadCharacteristics(hMmcss);
    if (hRenderThread != NULL) {
        InterlockedExchange(&rctx.StopFlag, 1L);
        WaitForSingleObject(hRenderThread, 5000);
        CloseHandle(hRenderThread);
    }
    if (capSvc != NULL)    IAudioCaptureClient_Release(capSvc);
    if (capClient != NULL) IAudioClient_Release(capClient);
    if (capFmt != NULL)    CoTaskMemFree(capFmt);
    if (dev0 != NULL)      IMMDevice_Release(dev0);
    if (cosTab != NULL)    free(cosTab);
    if (sinTab != NULL)    free(sinTab);
    return rc;
}

/* =========================================================================
 * Exclusive-Mode Event-Driven Stream Worker & Hardware DMA4_SRC Rate Verifier
 * ========================================================================= */

typedef struct _EXCL_WORKER_CTX {
    ULONG         PortId;
    ULONG         RateHz;
    ULONG         Channels;
    USHORT        ValidBits;
    USHORT        ContainerBits;
    DWORD         ChannelMask;
    volatile LONG StopFlag;
    volatile LONG RunningFlag;
    volatile LONG InitHr;
    UINT32        AlignedBufferFrames;
    ULONGLONG     FramesWritten;
} EXCL_WORKER_CTX;

static DWORD
ChannelMaskForCount(ULONG Channels)
{
    switch (Channels) {
    case 2:  return KSAUDIO_SPEAKER_STEREO;
    case 4:  return KSAUDIO_SPEAKER_QUAD;
    case 6:  return KSAUDIO_SPEAKER_5POINT1;
    case 8:  return KSAUDIO_SPEAKER_7POINT1_SURROUND;
    default: return KSAUDIO_SPEAKER_STEREO;
    }
}

static void
FillExclusivePcmSine(
    BYTE *Dst,
    UINT32 Frames,
    ULONG Channels,
    USHORT ContainerBits,
    ULONG *InOutPhase,
    ULONG RateHz
)
{
    ULONG ph = *InOutPhase;
    const ULONG step = 997UL;

    if (ContainerBits == 16U) {
        SHORT *p16 = (SHORT *)Dst;
        for (UINT32 f = 0; f < Frames; f++) {
            SHORT s = (SHORT)(16384.0 * sin((2.0 * VC7_PI * (double)ph) / (double)RateHz));
            for (ULONG c = 0; c < Channels; c++) {
                p16[f * Channels + c] = (c & 1UL) ? (SHORT)(-s) : s;
            }
            ph += step;
            while (ph >= RateHz) {
                ph -= RateHz;
            }
        }
    } else {
        LONG *p32 = (LONG *)Dst;
        for (UINT32 f = 0; f < Frames; f++) {
            LONG s24 = ((LONG)(4194304.0 * sin((2.0 * VC7_PI * (double)ph) / (double)RateHz))) << 8;
            for (ULONG c = 0; c < Channels; c++) {
                p32[f * Channels + c] = (c & 1UL) ? (-s24) : s24;
            }
            ph += step;
            while (ph >= RateHz) {
                ph -= RateHz;
            }
        }
    }

    *InOutPhase = ph;
}

static DWORD WINAPI
ExclusiveStreamThread(LPVOID Param)
{
    EXCL_WORKER_CTX *ctx = (EXCL_WORKER_CTX *)Param;
    IMMDevice *dev = NULL;
    IAudioClient *client = NULL;
    IAudioRenderClient *render = NULL;
    HANDLE hEvt = NULL;
    HANDLE hMmcss = NULL;
    DWORD taskIdx = 0;
    WAVEFORMATEXTENSIBLE wfex;
    REFERENCE_TIME hnsDefault = 0, hnsMin = 0;
    UINT32 bufFrames = 0;
    ULONG phase = 0;
    HRESULT hr;

    hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    if (FAILED(hr)) {
        InterlockedExchange(&ctx->InitHr, (LONG)hr);
        return 1;
    }

    hMmcss = AvSetMmThreadCharacteristicsW(L"Pro Audio", &taskIdx);
    hEvt   = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (hEvt == NULL) {
        InterlockedExchange(&ctx->InitHr, (LONG)E_OUTOFMEMORY);
        goto cleanup;
    }

    if (!OpenEndpointByPort(ctx->PortId, DEVICE_STATE_ACTIVE, &dev, NULL)) {
        InterlockedExchange(&ctx->InitHr, (LONG)AUDCLNT_E_DEVICE_INVALIDATED);
        goto cleanup;
    }

    ZeroMemory(&wfex, sizeof(wfex));
    wfex.Format.wFormatTag           = WAVE_FORMAT_EXTENSIBLE;
    wfex.Format.nChannels            = (WORD)ctx->Channels;
    wfex.Format.nSamplesPerSec       = ctx->RateHz;
    wfex.Format.wBitsPerSample       = ctx->ContainerBits;
    wfex.Format.nBlockAlign          = (WORD)(ctx->Channels * (ctx->ContainerBits / 8U));
    wfex.Format.nAvgBytesPerSec      = ctx->RateHz * wfex.Format.nBlockAlign;
    wfex.Format.cbSize               = sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX);
    wfex.Samples.wValidBitsPerSample = ctx->ValidBits;
    wfex.dwChannelMask               = ctx->ChannelMask;
    wfex.SubFormat                   = kSubFormat_PCM;

    hr = IMMDevice_Activate(dev, &kIid_IAudioClient, CLSCTX_ALL, NULL, (void **)&client);
    if (FAILED(hr) || client == NULL) {
        InterlockedExchange(&ctx->InitHr, (LONG)hr);
        goto cleanup;
    }

    hr = IAudioClient_GetDevicePeriod(client, &hnsDefault, &hnsMin);
    if (FAILED(hr) || hnsDefault < 100000) {
        hnsDefault = 100000; /* 10 ms */
    }

    hr = IAudioClient_Initialize(
        client,
        AUDCLNT_SHAREMODE_EXCLUSIVE,
        AUDCLNT_STREAMFLAGS_EVENTCALLBACK,
        hnsDefault,
        hnsDefault,
        &wfex.Format,
        NULL);

    if (hr == AUDCLNT_E_BUFFER_SIZE_NOT_ALIGNED) {
        UINT32 alignedFrames = 0;
        hr = IAudioClient_GetBufferSize(client, &alignedFrames);
        IAudioClient_Release(client);
        client = NULL;
        if (SUCCEEDED(hr) && alignedFrames > 0) {
            REFERENCE_TIME hnsAligned = (REFERENCE_TIME)(
                (10000000.0 * (double)alignedFrames / (double)ctx->RateHz) + 0.5);
            hr = IMMDevice_Activate(dev, &kIid_IAudioClient, CLSCTX_ALL, NULL, (void **)&client);
            if (SUCCEEDED(hr) && client != NULL) {
                hr = IAudioClient_Initialize(
                    client,
                    AUDCLNT_SHAREMODE_EXCLUSIVE,
                    AUDCLNT_STREAMFLAGS_EVENTCALLBACK,
                    hnsAligned,
                    hnsAligned,
                    &wfex.Format,
                    NULL);
            }
        }
    }

    if (FAILED(hr)) {
        InterlockedExchange(&ctx->InitHr, (LONG)hr);
        goto cleanup;
    }

    hr = IAudioClient_SetEventHandle(client, hEvt);
    if (FAILED(hr)) {
        InterlockedExchange(&ctx->InitHr, (LONG)hr);
        goto cleanup;
    }

    hr = IAudioClient_GetBufferSize(client, &bufFrames);
    if (FAILED(hr) || bufFrames == 0) {
        InterlockedExchange(&ctx->InitHr, (LONG)hr);
        goto cleanup;
    }
    ctx->AlignedBufferFrames = bufFrames;

    hr = IAudioClient_GetService(client, &kIid_IAudioRenderClient, (void **)&render);
    if (FAILED(hr) || render == NULL) {
        InterlockedExchange(&ctx->InitHr, (LONG)hr);
        goto cleanup;
    }

    {
        BYTE *pData = NULL;
        hr = IAudioRenderClient_GetBuffer(render, bufFrames, &pData);
        if (FAILED(hr) || pData == NULL) {
            InterlockedExchange(&ctx->InitHr, (LONG)hr);
            goto cleanup;
        }
        FillExclusivePcmSine(pData, bufFrames, ctx->Channels, ctx->ContainerBits, &phase, ctx->RateHz);
        (VOID)IAudioRenderClient_ReleaseBuffer(render, bufFrames, 0);
        ctx->FramesWritten += bufFrames;
    }

    hr = IAudioClient_Start(client);
    if (FAILED(hr)) {
        InterlockedExchange(&ctx->InitHr, (LONG)hr);
        goto cleanup;
    }

    InterlockedExchange(&ctx->InitHr, (LONG)S_OK);
    InterlockedExchange(&ctx->RunningFlag, 1L);

    while (InterlockedCompareExchange(&ctx->StopFlag, 0, 0) == 0) {
        DWORD wr = WaitForSingleObject(hEvt, 250);
        if (wr == WAIT_OBJECT_0) {
            BYTE *pData = NULL;
            hr = IAudioRenderClient_GetBuffer(render, bufFrames, &pData);
            if (SUCCEEDED(hr) && pData != NULL) {
                FillExclusivePcmSine(pData, bufFrames, ctx->Channels, ctx->ContainerBits, &phase, ctx->RateHz);
                (VOID)IAudioRenderClient_ReleaseBuffer(render, bufFrames, 0);
                ctx->FramesWritten += bufFrames;
            } else if (FAILED(hr) && hr != AUDCLNT_E_BUFFER_TOO_LARGE) {
                InterlockedExchange(&ctx->InitHr, (LONG)hr);
                break;
            }
        }
    }

    (VOID)IAudioClient_Stop(client);

cleanup:
    InterlockedExchange(&ctx->RunningFlag, 0L);
    if (render != NULL) IAudioRenderClient_Release(render);
    if (client != NULL) IAudioClient_Release(client);
    if (dev != NULL)    IMMDevice_Release(dev);
    if (hEvt != NULL)   CloseHandle(hEvt);
    if (hMmcss != NULL) AvRevertMmThreadCharacteristics(hMmcss);
    CoUninitialize();
    return 0;
}

static ULONG
ExpectedAcrNForRate(ULONG RateHz)
{
    switch (RateHz) {
    case 32000UL:  return 4096UL;
    case 44100UL:  return 6272UL;
    case 48000UL:  return 6144UL;
    case 88200UL:  return 12544UL;
    case 96000UL:  return 12288UL;
    case 176400UL: return 25088UL;
    case 192000UL: return 24576UL;
    default:       return 0UL;
    }
}

static ULONG
ExpectedMaiFmtCodeForRate(ULONG RateHz)
{
    switch (RateHz) {
    case 32000UL:  return 8UL;
    case 44100UL:  return 9UL;
    case 48000UL:  return 10UL;
    case 88200UL:  return 11UL;
    case 96000UL:  return 12UL;
    case 176400UL: return 13UL;
    case 192000UL: return 14UL;
    default:       return 0UL;
    }
}

static ULONGLONG
ComputeExactDmaSrcBytes(
    const VC7AUD_PORT_TELEMETRY *Start,
    const VC7AUD_PORT_TELEMETRY *End
)
{
    ULONG ringBytes   = End->ShadowRingBytes;
    ULONG scbCount    = End->ScbCount;
    ULONG bytesPerScb = (scbCount > 0UL) ? (ringBytes / scbCount) : 0UL;
    if (ringBytes == 0UL || bytesPerScb == 0UL) {
        return 0ULL;
    }

    ULONGLONG phys0 = ((ULONGLONG)(Start->LiveDmaSrci & 0xFFUL) << 32) | (ULONGLONG)Start->LiveDmaSrc;
    ULONGLONG phys1 = ((ULONGLONG)(End->LiveDmaSrci & 0xFFUL) << 32) | (ULONGLONG)End->LiveDmaSrc;
    ULONG off0 = (phys0 >= Start->ShadowPhysBase)
                     ? (ULONG)((phys0 - Start->ShadowPhysBase) % (ULONGLONG)ringBytes)
                     : 0UL;
    ULONG off1 = (phys1 >= End->ShadowPhysBase)
                     ? (ULONG)((phys1 - End->ShadowPhysBase) % (ULONGLONG)ringBytes)
                     : 0UL;

    ULONG idx0 = off0 / bytesPerScb;
    ULONG idx1 = off1 / bytesPerScb;
    ULONG rem0 = off0 % bytesPerScb;
    ULONG rem1 = off1 % bytesPerScb;

    ULONGLONG irqDelta = (End->IrqCount >= Start->IrqCount) ? (End->IrqCount - Start->IrqCount) : 0ULL;
    ULONGLONG adjIrq   = irqDelta;
    ULONG modDiff = (ULONG)(((ULONGLONG)idx1 + (ULONGLONG)scbCount -
                             (((ULONGLONG)idx0 + irqDelta) % (ULONGLONG)scbCount)) % (ULONGLONG)scbCount);
    if (modDiff != 0UL) {
        if (scbCount == 2UL) {
            if (rem1 <= rem0) {
                adjIrq = irqDelta + 1ULL;
            } else if (irqDelta > 0ULL) {
                adjIrq = irqDelta - 1ULL;
            }
        } else if (modDiff == 1UL) {
            adjIrq = irqDelta + 1ULL;
        } else if (modDiff == (scbCount - 1UL) && irqDelta > 0ULL) {
            adjIrq = irqDelta - 1ULL;
        }
    }

    LONGLONG exact = (LONGLONG)(adjIrq * (ULONGLONG)bytesPerScb) + (LONGLONG)rem1 - (LONGLONG)rem0;
    return (exact > 0) ? (ULONGLONG)exact : 0ULL;
}

static BOOL
RunSingleExclusiveCase(
    D3DKMT_HANDLE hAdapter,
    HANDLE hKsFilter,
    ULONG PortId,
    ULONG RateHz,
    ULONG Channels,
    USHORT ValidBits,
    USHORT ContainerBits
)
{
    EXCL_WORKER_CTX w;
    HANDLE hThread = NULL;
    LARGE_INTEGER freq, t0, tNow;
    VC7AUD_TELEMETRY_V1 tStart, tPrev, tCur;
    VC7_HDMI_AUDIO_ESCAPE_PACKET km;
    ULONGLONG unwrappedSrcBytes = 0ULL;
    ULONG ringBytes = 0UL;
    double elapsedSec = 0.0;
    double expectedBps = (double)RateHz * (double)Channels * 4.0;
    double measuredBps = 0.0;
    double pctErr = 100.0;
    ULONG expN = ExpectedAcrNForRate(RateHz);
    ULONG expMaiFmt = (2UL << 16) | (ExpectedMaiFmtCodeForRate(RateHz) << 8);
    BOOL ok = FALSE;

    QueryPerformanceFrequency(&freq);
    ZeroMemory(&w, sizeof(w));
    w.PortId        = PortId;
    w.RateHz        = RateHz;
    w.Channels      = Channels;
    w.ValidBits     = ValidBits;
    w.ContainerBits = ContainerBits;
    w.ChannelMask   = ChannelMaskForCount(Channels);

    (VOID)ResetVc7AudStats();

    hThread = CreateThread(NULL, 0, ExclusiveStreamThread, &w, 0, NULL);
    if (hThread == NULL) {
        return FALSE;
    }

    for (ULONG wait = 0; wait < 200UL && w.RunningFlag == 0 && w.InitHr == 0; wait++) {
        Sleep(10);
    }
    if (w.RunningFlag == 0 || FAILED((HRESULT)w.InitHr)) {
        fprintf(stderr, "  [EXCL FAIL] port=%lu %luHz %luch %ub: initHr=0x%08lX\n",
                PortId, RateHz, Channels, ValidBits, (unsigned long)w.InitHr);
        goto cleanup;
    }

    /* Let DMA4 + MAI settle for 80 ms, then unwrap live DMA4_SRC + IrqCount over 1.25 s */
    Sleep(80);
    (VOID)ResetVc7AudStats();

    if (!QueryVc7AudTelemetryHandle(hKsFilter, &tStart) ||
        !QueryVc7KmAudioTelemetry(hAdapter, &km)) {
        goto cleanup;
    }
    QueryPerformanceCounter(&t0);

    ringBytes = tStart.Ports[PortId].ShadowRingBytes;
    if (ringBytes == 0UL) {
        goto cleanup;
    }
    tPrev = tStart;

    for (;;) {
        Sleep(4);
        if (!QueryVc7AudTelemetryHandle(hKsFilter, &tCur)) {
            goto cleanup;
        }
        QueryPerformanceCounter(&tNow);

        unwrappedSrcBytes += ComputeExactDmaSrcBytes(&tPrev.Ports[PortId], &tCur.Ports[PortId]);
        tPrev = tCur;

        elapsedSec = QpcDeltaSec(t0, tNow, freq);
        if (elapsedSec >= 1.25) {
            break;
        }
    }

    measuredBps = (elapsedSec > 0.1) ? ((double)unwrappedSrcBytes / elapsedSec) : 0.0;
    pctErr      = (expectedBps > 0.0) ? (100.0 * fabs(measuredBps - expectedBps) / expectedBps) : 100.0;

    {
        ULONG gotN       = km.CrpCfg[PortId] & 0xFFFFFUL;
        ULONG pclkHz     = km.Eld[PortId].PixelClockHz;
        ULONG expCts     = (pclkHz > 0UL)
                               ? (ULONG)((((ULONGLONG)pclkHz * (ULONGLONG)expN) + (64ULL * (ULONGLONG)RateHz)) /
                                         (128ULL * (ULONGLONG)RateHz))
                               : 0UL;
        ULONG gotCts     = km.Cts0[PortId];
        ULONG gotMaiFmt  = km.MaiFmt[PortId];
        ULONG gotLayout1 = (km.TxAudioPktConfig[PortId] >> 15) & 1UL;
        ULONG expLayout1 = (Channels > 2UL) ? 1UL : 0UL;
        ULONG gotCeaMask = km.TxAudioPktConfig[PortId] & 0xFFUL;
        ULONG expCeaMask = (1UL << Channels) - 1UL;
        ULONG audPktOn   = (km.RamPacketStatus[PortId] >> 4) & 1UL;
        const VC7AUD_PORT_TELEMETRY *pt = &tCur.Ports[PortId];

        ok = (pctErr <= 0.50) &&
             (gotN == expN) &&
             (gotCts == expCts && expCts > 0UL) &&
             (gotMaiFmt == expMaiFmt) &&
             (gotLayout1 == expLayout1) &&
             (gotCeaMask == expCeaMask) &&
             (audPktOn == 1UL) &&
             (pt->UnderrunCount == 0UL) &&
             (pt->DmaErrorCount == 0UL) &&
             ((pt->LiveMaiStatus & 0x06UL) == 0UL);

        printf("  [EXCL %s] port=%lu %6luHz %luch %2u/%2ub buf=%4u: dmaSrc=%.1f/%.1f B/s (err=%.3f%%) "
               "N=%lu/%lu CTS=%lu/%lu maiFmt=0x%lX layout=%lu ceaMask=0x%02lX pkt=%lu underrun=%lu dmaErr=%lu\n",
               ok ? "PASS" : "FAIL",
               PortId, RateHz, Channels, ValidBits, ContainerBits, w.AlignedBufferFrames,
               measuredBps, expectedBps, pctErr,
               gotN, expN, gotCts, expCts, gotMaiFmt,
               gotLayout1, gotCeaMask, audPktOn,
               pt->UnderrunCount, pt->DmaErrorCount);
    }

cleanup:
    InterlockedExchange(&w.StopFlag, 1L);
    if (hThread != NULL) {
        WaitForSingleObject(hThread, 5000);
        CloseHandle(hThread);
    }
    return ok;
}

static BOOL
VerifyUnsupportedFormatRejected(ULONG PortId, ULONG RateHz, ULONG Channels)
{
    IMMDevice *dev = NULL;
    IAudioClient *client = NULL;
    WAVEFORMATEXTENSIBLE wfex;
    HRESULT hr;
    BOOL rejected = FALSE;

    if (!OpenEndpointByPort(PortId, DEVICE_STATE_ACTIVE, &dev, NULL)) {
        return FALSE;
    }

    ZeroMemory(&wfex, sizeof(wfex));
    wfex.Format.wFormatTag           = WAVE_FORMAT_EXTENSIBLE;
    wfex.Format.nChannels            = (WORD)Channels;
    wfex.Format.nSamplesPerSec       = RateHz;
    wfex.Format.wBitsPerSample       = 32;
    wfex.Format.nBlockAlign          = (WORD)(Channels * 4UL);
    wfex.Format.nAvgBytesPerSec      = RateHz * wfex.Format.nBlockAlign;
    wfex.Format.cbSize               = sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX);
    wfex.Samples.wValidBitsPerSample = 24;
    wfex.dwChannelMask               = ChannelMaskForCount(Channels);
    wfex.SubFormat                   = kSubFormat_PCM;

    if (SUCCEEDED(IMMDevice_Activate(dev, &kIid_IAudioClient, CLSCTX_ALL, NULL, (void **)&client)) && client != NULL) {
        hr = IAudioClient_IsFormatSupported(client, AUDCLNT_SHAREMODE_EXCLUSIVE, &wfex.Format, NULL);
        rejected = (hr == AUDCLNT_E_UNSUPPORTED_FORMAT);
        IAudioClient_Release(client);
    }

    IMMDevice_Release(dev);
    return rejected;
}

static int
CmdExclusiveMatrix(D3DKMT_HANDLE hAdapter)
{
    static const ULONG kPort0Rates[] = { 44100UL, 48000UL };
    static const ULONG kPort1Rates[] = { 44100UL, 48000UL, 96000UL, 192000UL };
    static const struct { USHORT Valid; USHORT Container; } kBitDepths[] = {
        { 16U, 16U },
        { 24U, 32U }
    };
    static const ULONG kMultiChs[] = { 6UL, 8UL };

    HANDLE hKs = OpenVc7AudKsFilterHandle();
    VC7_ENDPOINT_INFO ep1;
    ULONG passed = 0UL;
    ULONG total  = 0UL;
    BOOL guardOk = FALSE;

    if (hKs == INVALID_HANDLE_VALUE) {
        fprintf(stderr, "Failed to open vc7aud KS filter handle\n");
        return 1;
    }

    if (!EnsureSonyTvTarget1Active(hAdapter, &ep1)) {
        CloseHandle(hKs);
        CleanupTestOverridesAndRestoreHdmi0(hAdapter);
        return 1;
    }
    printf("EXCL_TARGET1_READY: friendly=\"%ls\" sink=\"%ls\" chMap=0x%lX\n",
           ep1.FriendlyName, ep1.SinkDescription, (unsigned long)ep1.JackChannelMapping);

    /* 1. Port 0 ("RasPutWinHD" BasicAudio): 44.1 & 48 kHz x (16-bit, 24-bit) stereo */
    for (size_t r = 0; r < _countof(kPort0Rates); r++) {
        for (size_t b = 0; b < _countof(kBitDepths); b++) {
            total++;
            if (RunSingleExclusiveCase(
                    hAdapter, hKs, 0UL, kPort0Rates[r], 2UL,
                    kBitDepths[b].Valid, kBitDepths[b].Container)) {
                passed++;
            }
        }
    }

    /* Verify Port 0 ELD guard strictly rejects 192 kHz & 6ch on BasicAudio sink */
    guardOk = VerifyUnsupportedFormatRejected(0UL, 192000UL, 2UL) &&
              VerifyUnsupportedFormatRejected(0UL, 48000UL, 6UL);
    printf("  [EXCL %s] port=0 BasicAudio ELD guard rejects 192kHz & 6ch\n",
           guardOk ? "PASS" : "FAIL");

    /* 2. Port 1 ("SONY TV" 8ch SAD): (44.1, 48, 96, 192 kHz) x (16-bit, 24-bit) stereo */
    for (size_t r = 0; r < _countof(kPort1Rates); r++) {
        for (size_t b = 0; b < _countof(kBitDepths); b++) {
            total++;
            if (RunSingleExclusiveCase(
                    hAdapter, hKs, 1UL, kPort1Rates[r], 2UL,
                    kBitDepths[b].Valid, kBitDepths[b].Container)) {
                passed++;
            }
        }
    }

    /* 3. Port 1 Multichannel Layout 1 (6ch 5.1 CA=0x0B & 8ch 7.1 CA=0x13 across 48/96/192 kHz & 16b/24b) */
    for (size_t c = 0; c < _countof(kMultiChs); c++) {
        ULONG ch = kMultiChs[c];
        static const struct { ULONG Rate; USHORT Valid; USHORT Container; } kMcCases[] = {
            {  48000UL, 16U, 16U },
            {  48000UL, 24U, 32U },
            {  96000UL, 24U, 32U },
            { 192000UL, 24U, 32U }
        };
        for (size_t m = 0; m < _countof(kMcCases); m++) {
            total++;
            if (RunSingleExclusiveCase(
                    hAdapter, hKs, 1UL, kMcCases[m].Rate, ch,
                    kMcCases[m].Valid, kMcCases[m].Container)) {
                passed++;
            }
        }
    }

    CloseHandle(hKs);
    CleanupTestOverridesAndRestoreHdmi0(hAdapter);

    printf("EXCLUSIVE_MATRIX_SUMMARY: passed=%lu/%lu eldGuard=%d\n",
           passed, total, guardOk ? 1 : 0);
    if (passed == total && total > 0UL && guardOk) {
        printf("TEST_EXCLUSIVE_MATRIX: PASS\n");
        return 0;
    }
    printf("TEST_EXCLUSIVE_MATRIX: FAIL\n");
    return 1;
}

/* =========================================================================
 * Subcommand 4: --dual-stream <sec> (Concurrent DMA1 Ch0 + Ch1 Independent Rates)
 * ========================================================================= */

static BOOL
RunDualStreamPhase(
    D3DKMT_HANDLE hAdapter,
    HANDLE hKs,
    ULONG Rate0Hz,
    ULONG Rate1Hz,
    double DurationSec
)
{
    EXCL_WORKER_CTX w0, w1;
    HANDLE hT0 = NULL, hT1 = NULL;
    LARGE_INTEGER freq, t0, tNow;
    VC7AUD_TELEMETRY_V1 tStart, tCur;
    VC7_HDMI_AUDIO_ESCAPE_PACKET km;
    ULONGLONG bytes0 = 0ULL, bytes1 = 0ULL;
    ULONG prevOff0 = 0UL, prevOff1 = 0UL;
    ULONG ring0 = 0UL, ring1 = 0UL;
    double elapsed = 0.0;
    BOOL ok = FALSE;

    QueryPerformanceFrequency(&freq);
    ZeroMemory(&w0, sizeof(w0));
    ZeroMemory(&w1, sizeof(w1));

    w0.PortId = 0UL; w0.RateHz = Rate0Hz; w0.Channels = 2UL;
    w0.ValidBits = 24U; w0.ContainerBits = 32U; w0.ChannelMask = KSAUDIO_SPEAKER_STEREO;

    w1.PortId = 1UL; w1.RateHz = Rate1Hz; w1.Channels = 2UL;
    w1.ValidBits = 24U; w1.ContainerBits = 32U; w1.ChannelMask = KSAUDIO_SPEAKER_STEREO;

    (VOID)ResetVc7AudStats();

    hT0 = CreateThread(NULL, 0, ExclusiveStreamThread, &w0, 0, NULL);
    hT1 = CreateThread(NULL, 0, ExclusiveStreamThread, &w1, 0, NULL);
    if (hT0 == NULL || hT1 == NULL) {
        goto cleanup;
    }

    for (ULONG wait = 0; wait < 250UL && (w0.RunningFlag == 0 || w1.RunningFlag == 0); wait++) {
        if (FAILED((HRESULT)w0.InitHr) || FAILED((HRESULT)w1.InitHr)) {
            break;
        }
        Sleep(10);
    }
    if (w0.RunningFlag == 0 || w1.RunningFlag == 0) {
        fprintf(stderr, "Dual-stream failed to start (hr0=0x%08lX hr1=0x%08lX)\n",
                (unsigned long)w0.InitHr, (unsigned long)w1.InitHr);
        goto cleanup;
    }

    Sleep(100);
    (VOID)ResetVc7AudStats();
    if (!QueryVc7AudTelemetryHandle(hKs, &tStart) ||
        !QueryVc7KmAudioTelemetry(hAdapter, &km)) {
        goto cleanup;
    }
    QueryPerformanceCounter(&t0);

    ring0 = tStart.Ports[0].ShadowRingBytes;
    ring1 = tStart.Ports[1].ShadowRingBytes;
    if (ring0 == 0UL || ring1 == 0UL) {
        goto cleanup;
    }

    (VOID)prevOff0;
    (VOID)prevOff1;
    {
        VC7AUD_TELEMETRY_V1 tStepPrev = tStart;
        for (;;) {
            Sleep(4);
            if (!QueryVc7AudTelemetryHandle(hKs, &tCur)) {
                goto cleanup;
            }
            QueryPerformanceCounter(&tNow);

            bytes0 += ComputeExactDmaSrcBytes(&tStepPrev.Ports[0], &tCur.Ports[0]);
            bytes1 += ComputeExactDmaSrcBytes(&tStepPrev.Ports[1], &tCur.Ports[1]);
            tStepPrev = tCur;

            elapsed = QpcDeltaSec(t0, tNow, freq);
            if (elapsed >= DurationSec) {
                break;
            }
        }
    }

    {
        double exp0 = (double)Rate0Hz * 8.0;
        double exp1 = (double)Rate1Hz * 8.0;
        double bps0 = bytes0 / elapsed;
        double bps1 = bytes1 / elapsed;
        double err0 = 100.0 * fabs(bps0 - exp0) / exp0;
        double err1 = 100.0 * fabs(bps1 - exp1) / exp1;

        ok = (err0 <= 0.50) && (err1 <= 0.50) &&
             (tCur.Ports[0].UnderrunCount == 0UL) && (tCur.Ports[1].UnderrunCount == 0UL) &&
             (tCur.Ports[0].DmaErrorCount == 0UL) && (tCur.Ports[1].DmaErrorCount == 0UL) &&
             ((tCur.Ports[0].LiveMaiStatus & 0x06UL) == 0UL) &&
             ((tCur.Ports[1].LiveMaiStatus & 0x06UL) == 0UL) &&
             (((km.RamPacketStatus[0] >> 4) & 1UL) == 1UL) &&
             (((km.RamPacketStatus[1] >> 4) & 1UL) == 1UL);

        printf("  [DUAL %s] %.1fs ch0(%luHz: %.1f B/s err=%.3f%% irq=%llu udr=%lu err=%lu) + "
               "ch1(%luHz: %.1f B/s err=%.3f%% irq=%llu udr=%lu err=%lu) maxIsr=%lu/%luus maxDpc=%lu/%luus\n",
               ok ? "PASS" : "FAIL", elapsed,
               Rate0Hz, bps0, err0,
               (unsigned long long)(tCur.Ports[0].IrqCount - tStart.Ports[0].IrqCount),
               tCur.Ports[0].UnderrunCount, tCur.Ports[0].DmaErrorCount,
               Rate1Hz, bps1, err1,
               (unsigned long long)(tCur.Ports[1].IrqCount - tStart.Ports[1].IrqCount),
               tCur.Ports[1].UnderrunCount, tCur.Ports[1].DmaErrorCount,
               tCur.Ports[0].MaxIsrUs, tCur.Ports[1].MaxIsrUs,
               tCur.Ports[0].MaxDpcUs, tCur.Ports[1].MaxDpcUs);
    }

cleanup:
    InterlockedExchange(&w0.StopFlag, 1L);
    InterlockedExchange(&w1.StopFlag, 1L);
    if (hT0 != NULL) { WaitForSingleObject(hT0, 5000); CloseHandle(hT0); }
    if (hT1 != NULL) { WaitForSingleObject(hT1, 5000); CloseHandle(hT1); }
    return ok;
}

static int
CmdDualStream(D3DKMT_HANDLE hAdapter, ULONG DurationSec)
{
    HANDLE hKs = OpenVc7AudKsFilterHandle();
    BOOL ok96 = FALSE, ok44 = FALSE;

    if (DurationSec < 15UL) {
        DurationSec = 15UL;
    }
    if (hKs == INVALID_HANDLE_VALUE) {
        return 1;
    }

    if (!EnsureSonyTvTarget1Active(hAdapter, NULL)) {
        CloseHandle(hKs);
        CleanupTestOverridesAndRestoreHdmi0(hAdapter);
        return 1;
    }

    /* Full 15s+ concurrent soak: HDMI0 48 kHz + HDMI1 96 kHz, plus 3s 48 kHz + 44.1 kHz */
    ok96 = RunDualStreamPhase(hAdapter, hKs, 48000UL, 96000UL, (double)DurationSec);
    ok44 = RunDualStreamPhase(hAdapter, hKs, 48000UL, 44100UL, 3.0);

    CloseHandle(hKs);
    CleanupTestOverridesAndRestoreHdmi0(hAdapter);

    if (ok96 && ok44) {
        printf("TEST_DUAL_STREAM: PASS\n");
        return 0;
    }
    printf("TEST_DUAL_STREAM: FAIL\n");
    return 1;
}

/* =========================================================================
 * Subcommand 5: --modeset-dpms-hpd-torture (Resilient Streaming Worker)
 * ========================================================================= */

typedef struct _RESILIENT_STREAM_CTX {
    volatile LONG StopFlag;
    volatile LONG ActiveSessions;
    volatile LONG InvalidationsHandled;
    volatile LONG FatalErrorHr;
    ULONGLONG     FramesWritten;
} RESILIENT_STREAM_CTX;

static DWORD WINAPI
ResilientSharedStreamThread(LPVOID Param)
{
    RESILIENT_STREAM_CTX *ctx = (RESILIENT_STREAM_CTX *)Param;
    HANDLE hMmcss = NULL;
    DWORD taskIdx = 0;
    ULONG phase = 0;

    if (FAILED(CoInitializeEx(NULL, COINIT_MULTITHREADED))) {
        InterlockedExchange(&ctx->FatalErrorHr, (LONG)E_FAIL);
        return 1;
    }
    hMmcss = AvSetMmThreadCharacteristicsW(L"Pro Audio", &taskIdx);

    while (InterlockedCompareExchange(&ctx->StopFlag, 0, 0) == 0) {
        IMMDevice *dev = NULL;
        IAudioClient *client = NULL;
        IAudioRenderClient *render = NULL;
        WAVEFORMATEX *mixFmt = NULL;
        UINT32 bufFrames = 0;
        HRESULT hr;

        if (!OpenEndpointByPort(0UL, DEVICE_STATE_ACTIVE, &dev, NULL)) {
            Sleep(25);
            continue;
        }

        hr = IMMDevice_Activate(dev, &kIid_IAudioClient, CLSCTX_ALL, NULL, (void **)&client);
        if (SUCCEEDED(hr) && client != NULL) {
            hr = IAudioClient_GetMixFormat(client, &mixFmt);
        }
        if (SUCCEEDED(hr) && mixFmt != NULL) {
            hr = IAudioClient_Initialize(client, AUDCLNT_SHAREMODE_SHARED, 0, 600000, 0, mixFmt, NULL);
        }
        if (SUCCEEDED(hr)) {
            hr = IAudioClient_GetBufferSize(client, &bufFrames);
        }
        if (SUCCEEDED(hr) && bufFrames > 0) {
            hr = IAudioClient_GetService(client, &kIid_IAudioRenderClient, (void **)&render);
        }
        if (SUCCEEDED(hr) && render != NULL) {
            BYTE *pData = NULL;
            if (SUCCEEDED(IAudioRenderClient_GetBuffer(render, bufFrames, &pData)) && pData != NULL) {
                FillSineFloat32Stereo((float *)pData, bufFrames, &phase, 997UL, 48000UL);
                (VOID)IAudioRenderClient_ReleaseBuffer(render, bufFrames, 0);
                ctx->FramesWritten += bufFrames;
            }
            hr = IAudioClient_Start(client);
        }

        if (SUCCEEDED(hr)) {
            InterlockedIncrement(&ctx->ActiveSessions);
            while (InterlockedCompareExchange(&ctx->StopFlag, 0, 0) == 0) {
                UINT32 pad = 0;
                hr = IAudioClient_GetCurrentPadding(client, &pad);
                if (FAILED(hr)) {
                    InterlockedIncrement(&ctx->InvalidationsHandled);
                    break;
                }
                if (bufFrames > pad) {
                    UINT32 avail = bufFrames - pad;
                    BYTE *pData = NULL;
                    hr = IAudioRenderClient_GetBuffer(render, avail, &pData);
                    if (FAILED(hr)) {
                        InterlockedIncrement(&ctx->InvalidationsHandled);
                        break;
                    }
                    FillSineFloat32Stereo((float *)pData, avail, &phase, 997UL, 48000UL);
                    hr = IAudioRenderClient_ReleaseBuffer(render, avail, 0);
                    if (FAILED(hr)) {
                        InterlockedIncrement(&ctx->InvalidationsHandled);
                        break;
                    }
                    ctx->FramesWritten += avail;
                }
                Sleep(8);
            }
            (VOID)IAudioClient_Stop(client);
        } else {
            Sleep(25);
        }

        if (render != NULL) IAudioRenderClient_Release(render);
        if (client != NULL) IAudioClient_Release(client);
        if (mixFmt != NULL) CoTaskMemFree(mixFmt);
        if (dev != NULL)    IMMDevice_Release(dev);
    }

    if (hMmcss != NULL) AvRevertMmThreadCharacteristics(hMmcss);
    CoUninitialize();
    return 0;
}

static BOOL
WaitForPort0ActiveAudioFlow(D3DKMT_HANDLE hAdapter, DWORD TimeoutMs, _Out_ PVC7_HDMI_AUDIO_ESCAPE_PACKET OutKm)
{
    VC7AUD_TELEMETRY_V1 a0, a1;
    DWORD waited = 0;

    while (waited < TimeoutMs) {
        if (QueryVc7AudTelemetry(&a0) && a0.Ports[0].StreamState == 3UL) {
            Sleep(60);
            if (QueryVc7AudTelemetry(&a1) &&
                a1.Ports[0].IrqCount > a0.Ports[0].IrqCount &&
                QueryVc7KmAudioTelemetry(hAdapter, OutKm) &&
                OutKm->Cts0[0] > 0UL) {
                return TRUE;
            }
        }
        Sleep(40);
        waited += 40;
    }
    return QueryVc7KmAudioTelemetry(hAdapter, OutKm);
}

static int
CmdModesetDpmsHpdTorture(D3DKMT_HANDLE hAdapter)
{
    static const struct {
        ULONG W;
        ULONG H;
        ULONG Hz;
        ULONG ExpectedPclkHz;
        ULONG ExpectedCts48k;
    } kModeSeq[] = {
        { 1280UL,  720UL, 60UL,  74250000UL,  74250UL },
        { 1920UL, 1080UL, 60UL, 148500000UL, 148500UL },
        { 1024UL,  768UL, 60UL,  65000000UL,  65000UL },
        { 1280UL,  720UL, 60UL,  74250000UL,  74250UL }
    };

    VC7_ENDPOINT_INFO ep0;
    IMMDevice *tmpDev = NULL;
    RESILIENT_STREAM_CTX sctx;
    HANDLE hThread = NULL;
    VC7_HDMI_AUDIO_ESCAPE_PACKET km;
    VC7AUD_TELEMETRY_V1 audAfter;
    BOOL modesetOk = TRUE;
    ULONG dpmsPassed = 0UL;
    ULONG hpdPassed  = 0UL;
    int postLoopbackRc = 1;

    CleanupTestOverridesAndRestoreHdmi0(hAdapter);

    if (!OpenEndpointByPort(0UL, DEVICE_STATE_ACTIVE, &tmpDev, &ep0)) {
        fprintf(stderr, "HDMI0 endpoint not active prior to torture\n");
        return 1;
    }
    IMMDevice_Release(tmpDev);
    tmpDev = NULL;

    (VOID)ResetVc7AudStats();
    ZeroMemory(&sctx, sizeof(sctx));
    hThread = CreateThread(NULL, 0, ResilientSharedStreamThread, &sctx, 0, NULL);
    if (hThread == NULL) {
        return 1;
    }

    if (!WaitForPort0ActiveAudioFlow(hAdapter, 3000, &km)) {
        fprintf(stderr, "Stream did not enter KSSTATE_RUN before modeset torture\n");
        modesetOk = FALSE;
    }

    /* Phase A: Live Modeset Mid-Stream Torture (720p60 -> 1080p60 -> 1024x768@60 -> 720p60) */
    for (size_t m = 0; m < _countof(kModeSeq); m++) {
        if (!SendVc7ModesetEscape(hAdapter, 0UL, kModeSeq[m].W, kModeSeq[m].H, kModeSeq[m].Hz)) {
            fprintf(stderr, "Modeset escape %lux%lu@%lu failed\n",
                    kModeSeq[m].W, kModeSeq[m].H, kModeSeq[m].Hz);
            modesetOk = FALSE;
            break;
        }
        BOOL flowOk = WaitForPort0ActiveAudioFlow(hAdapter, 3000, &km);
        ULONG gotN   = km.CrpCfg[0] & 0xFFFFFUL;
        ULONG gotCts = km.Cts0[0];
        ULONG gotPkt = (km.RamPacketStatus[0] >> 4) & 1UL;
        BOOL stepOk  = flowOk &&
                       (km.Eld[0].PixelClockHz == kModeSeq[m].ExpectedPclkHz) &&
                       (gotN == 6144UL) &&
                       (gotCts == kModeSeq[m].ExpectedCts48k) &&
                       (gotPkt == 1UL);
        printf("  [MODESET %s] %4lux%-4lu@%luHz: pclk=%lu N=%lu CTS=%lu(exp %lu) audPkt=%lu\n",
               stepOk ? "PASS" : "FAIL",
               kModeSeq[m].W, kModeSeq[m].H, kModeSeq[m].Hz,
               km.Eld[0].PixelClockHz, gotN, gotCts, kModeSeq[m].ExpectedCts48k, gotPkt);
        if (!stepOk) {
            modesetOk = FALSE;
        }
    }

    /* Phase B: 20x DPMS D0 -> D3 -> D0 Torture while streaming */
    for (ULONG c = 1; c <= 20UL; c++) {
        VC7_HDMI_AUDIO_ESCAPE_PACKET kmD3, kmD0;
        BOOL cOk = TRUE;

        if (!SendVc7DpmsEscape(hAdapter, 0UL, TRUE)) {
            cOk = FALSE;
        }
        Sleep(60);
        if (!QueryVc7KmAudioTelemetry(hAdapter, &kmD3) || kmD3.Eld[0].PoweredOn != FALSE) {
            cOk = FALSE;
        }

        if (!SendVc7DpmsEscape(hAdapter, 0UL, FALSE)) {
            cOk = FALSE;
        }
        if (!WaitForPort0ActiveAudioFlow(hAdapter, 3000, &kmD0) ||
            kmD0.Eld[0].PoweredOn != TRUE ||
            kmD0.Cts0[0] != 74250UL) {
            cOk = FALSE;
        }

        if (cOk) {
            dpmsPassed++;
        }
        if (c == 1UL || c == 10UL || c == 20UL || !cOk) {
            printf("  [DPMS %2lu/20 %s] D3(pwr=%u) -> D0(pwr=%u CTS=%lu)\n",
                   c, cOk ? "PASS" : "FAIL",
                   (unsigned)kmD3.Eld[0].PoweredOn, (unsigned)kmD0.Eld[0].PoweredOn, kmD0.Cts0[0]);
        }
    }

    /* Phase C: 20x Simulated HPD Disconnect / Reconnect Torture (ACTIVE -> UNPLUGGED/NOTPRESENT -> ACTIVE) */
    for (ULONG c = 1; c <= 20UL; c++) {
        DWORD stUnplug = 0U;
        DWORD stReplug = 0U;
        VC7AUD_TELEMETRY_V1 audU, audR;
        BOOL unpluggedOk = FALSE;
        BOOL repluggedOk = FALSE;

        (VOID)SetVc7ParamDword(L"TestSimulateNoHpd", 1U);
        (VOID)TriggerVc7HpdRefresh(hAdapter);

        for (ULONG w = 0; w < 60UL; w++) {
            ULONG actCnt = 1UL;
            QueryPort0EndpointStates(&actCnt, &stUnplug);
            if (QueryVc7AudTelemetry(&audU) &&
                audU.Ports[0].JackConnected == 0UL &&
                actCnt == 0UL &&
                (stUnplug & (DEVICE_STATE_UNPLUGGED | DEVICE_STATE_NOTPRESENT)) != 0U) {
                unpluggedOk = TRUE;
                break;
            }
            Sleep(50);
        }

        DeleteVc7ParamValue(L"TestSimulateNoHpd");
        (VOID)TriggerVc7HpdRefresh(hAdapter);

        for (ULONG w = 0; w < 80UL; w++) {
            IMMDevice *d0 = NULL;
            VC7_ENDPOINT_INFO epR;
            if (QueryVc7AudTelemetry(&audR) &&
                audR.Ports[0].JackConnected == 1UL &&
                OpenEndpointByPort(0UL, DEVICE_STATE_ACTIVE, &d0, &epR)) {
                IMMDevice_Release(d0);
                if (wcsstr(epR.FriendlyName, L"RasPutWinHD") != NULL) {
                    stReplug    = epR.State;
                    repluggedOk = TRUE;
                    break;
                }
            }
            Sleep(50);
        }

        /* Ensure streaming worker re-locks onto the restored ACTIVE endpoint */
        if (repluggedOk) {
            VC7_HDMI_AUDIO_ESCAPE_PACKET kmR;
            repluggedOk = WaitForPort0ActiveAudioFlow(hAdapter, 3000, &kmR);
        }

        if (unpluggedOk && repluggedOk) {
            hpdPassed++;
        }
        if (c == 1UL || c == 10UL || c == 20UL || !(unpluggedOk && repluggedOk)) {
            printf("  [HPD  %2lu/20 %s] unplugState=0x%lX -> replugState=0x%lX (reopens=%ld)\n",
                   c, (unpluggedOk && repluggedOk) ? "PASS" : "FAIL",
                   (unsigned long)stUnplug, (unsigned long)stReplug,
                   (long)sctx.ActiveSessions);
        }
    }

    InterlockedExchange(&sctx.StopFlag, 1L);
    WaitForSingleObject(hThread, 5000);
    CloseHandle(hThread);
    hThread = NULL;

    CleanupTestOverridesAndRestoreHdmi0(hAdapter);
    (VOID)QueryVc7AudTelemetry(&audAfter);

    /* Post-torture 2s Loopback SNR verification to confirm zero lingering audio corruption */
    postLoopbackRc = CmdSharedLoopback(hAdapter, 2UL);

    printf("MODESET_DPMS_HPD_SUMMARY: modeset=%d dpms=%lu/20 hpd=%lu/20 sessions=%ld invalidations=%ld "
           "dmaErr=%lu postSnrRc=%d\n",
           modesetOk ? 1 : 0, dpmsPassed, hpdPassed,
           (long)sctx.ActiveSessions, (long)sctx.InvalidationsHandled,
           audAfter.Ports[0].DmaErrorCount, postLoopbackRc);

    if (modesetOk &&
        dpmsPassed == 20UL &&
        hpdPassed == 20UL &&
        audAfter.Ports[0].DmaErrorCount == 0UL &&
        postLoopbackRc == 0) {
        printf("TEST_MODESET_DPMS_HPD_TORTURE: PASS\n");
        return 0;
    }

    printf("TEST_MODESET_DPMS_HPD_TORTURE: FAIL\n");
    return 1;
}

/* =========================================================================
 * Full Suite Orchestrator & CLI Entrypoint
 * ========================================================================= */

static int
CmdFullGate(D3DKMT_HANDLE hAdapter)
{
    int rcTel, rcLoop, rcExcl, rcDual, rcTorture;
    VC7_WDDM2_ESCAPE_PACKET w2;

    printf("=== [1/5] VC7 Audio & Display Telemetry Gate ===\n");
    rcTel = CmdTelemetry(hAdapter);

    printf("\n=== [2/5] WASAPI Shared + Loopback 997 Hz SNR Gate (5s) ===\n");
    rcLoop = CmdSharedLoopback(hAdapter, 5UL);

    printf("\n=== [3/5] WASAPI Exclusive Format & Multichannel Matrix Gate ===\n");
    rcExcl = CmdExclusiveMatrix(hAdapter);

    printf("\n=== [4/5] Simultaneous Dual-HDMI Streaming Gate (15s) ===\n");
    rcDual = CmdDualStream(hAdapter, 15UL);

    printf("\n=== [5/5] Live Modeset + 20x DPMS + 20x HPD Torture Gate ===\n");
    rcTorture = CmdModesetDpmsHpdTorture(hAdapter);

    (VOID)QueryVc7KmWddm2Telemetry(hAdapter, &w2);
    printf("\n=== VC7 AUDIO FULL GATE SUMMARY ===\n");
    printf("  telemetry=%s sharedLoopback=%s exclusiveMatrix=%s dualStream=%s torture=%s mmuFaults=%llu\n",
           (rcTel == 0) ? "PASS" : "FAIL",
           (rcLoop == 0) ? "PASS" : "FAIL",
           (rcExcl == 0) ? "PASS" : "FAIL",
           (rcDual == 0) ? "PASS" : "FAIL",
           (rcTorture == 0) ? "PASS" : "FAIL",
           (unsigned long long)w2.MmuFaultCount);

    if (rcTel == 0 && rcLoop == 0 && rcExcl == 0 && rcDual == 0 && rcTorture == 0 &&
        w2.MmuFaultCount == 0ULL) {
        printf("VC7_AUDIO_FULL_GATE: PASS\n");
        return 0;
    }

    printf("VC7_AUDIO_FULL_GATE: FAIL\n");
    return 1;
}

int
main(int argc, char **argv)
{
    D3DKMT_HANDLE hAdapter = 0;
    HRESULT hrCom;
    int rc = 1;

    if (argc < 2) {
        printf("Usage: test_vc7_audio.exe <telemetry|--shared-loopback [sec]|--exclusive-matrix|--dual-stream [sec]|--modeset-dpms-hpd-torture|--full>\n");
        return 1;
    }

    (VOID)EnableLoadDriverPrivilege();

    hrCom = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    if (FAILED(hrCom)) {
        fprintf(stderr, "CoInitializeEx failed: 0x%08lX\n", (unsigned long)hrCom);
        return 1;
    }

    if (!OpenVc7Adapter(&hAdapter)) {
        fprintf(stderr, "Failed to open VideoCore VII WDDM adapter\n");
        CoUninitialize();
        return 1;
    }

    if (_stricmp(argv[1], "telemetry") == 0 || _stricmp(argv[1], "--telemetry") == 0) {
        rc = CmdTelemetry(hAdapter);
    } else if (_stricmp(argv[1], "--shared-loopback") == 0) {
        ULONG sec = (argc >= 3) ? (ULONG)strtoul(argv[2], NULL, 10) : 5UL;
        rc = CmdSharedLoopback(hAdapter, sec);
    } else if (_stricmp(argv[1], "--exclusive-matrix") == 0) {
        rc = CmdExclusiveMatrix(hAdapter);
    } else if (_stricmp(argv[1], "--dual-stream") == 0) {
        ULONG sec = (argc >= 3) ? (ULONG)strtoul(argv[2], NULL, 10) : 15UL;
        rc = CmdDualStream(hAdapter, sec);
    } else if (_stricmp(argv[1], "--modeset-dpms-hpd-torture") == 0) {
        rc = CmdModesetDpmsHpdTorture(hAdapter);
    } else if (_stricmp(argv[1], "--full") == 0) {
        rc = CmdFullGate(hAdapter);
    } else {
        fprintf(stderr, "Unknown command: %s\n", argv[1]);
        rc = 1;
    }

    CloseVc7Adapter(hAdapter);
    CoUninitialize();
    return rc;
}
