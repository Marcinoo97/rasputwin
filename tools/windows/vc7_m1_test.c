/*
 * RasPutWin - M1 Display Driver User-Mode Test & Benchmark Harness (vc7_m1_test.c)
 *
 * Subcommands:
 *   listmodes [devIdx]
 *   setmode <w> <h> <hz> <rot:0|90|180|270> [devIdx]
 *   colorbars [hold_ms]
 *   rotmarkers [hold_ms]
 *   dpms <off|on>
 *   bench-cursor [seconds]
 *   bench-blit [seconds]
 *   bench-cpu [seconds]
 *   telemetry
 *   reset-stats
 *   pattern <0|90|180|270> [markers:0|1] [target]
 *   modeset <target> <w> <h> <hz>
 *   restore-vidpn
 *   dpms-kmd <target> <off|on>
 *
 * Copyright (c) 2026, RasPutWin Project.
 * SPDX-License-Identifier: BSD-2-Clause-Patent
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
typedef LONG NTSTATUS;
#include <d3dkmthk.h>
#include "vc7_escape.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static ULONGLONG
FileTimeToU64(
    const FILETIME *ft
)
{
    ULARGE_INTEGER u;
    u.LowPart  = ft->dwLowDateTime;
    u.HighPart = ft->dwHighDateTime;
    return u.QuadPart;
}

typedef struct _CPU_SAMPLE {
    ULONGLONG Idle;
    ULONGLONG Kernel;
    ULONGLONG User;
    LARGE_INTEGER Qpc;
} CPU_SAMPLE;

static void
SampleCpu(
    CPU_SAMPLE *s
)
{
    FILETIME id, kn, us;
    GetSystemTimes(&id, &kn, &us);
    s->Idle   = FileTimeToU64(&id);
    s->Kernel = FileTimeToU64(&kn);
    s->User   = FileTimeToU64(&us);
    QueryPerformanceCounter(&s->Qpc);
}

static void
PrintCpuDelta(
    const char *Tag,
    const CPU_SAMPLE *A,
    const CPU_SAMPLE *B,
    ULONG Iterations
)
{
    LARGE_INTEGER freq;
    QueryPerformanceFrequency(&freq);
    double secs = (double)(B->Qpc.QuadPart - A->Qpc.QuadPart) / (double)freq.QuadPart;
    ULONGLONG dIdle   = B->Idle - A->Idle;
    ULONGLONG dKernel = B->Kernel - A->Kernel; /* includes idle time */
    ULONGLONG dUser   = B->User - A->User;
    ULONGLONG total   = dKernel + dUser;
    ULONGLONG busy    = (total > dIdle) ? (total - dIdle) : 0;
    ULONGLONG kernBusy = (dKernel > dIdle) ? (dKernel - dIdle) : 0;
    double cpuPct  = (total > 0) ? (100.0 * (double)busy / (double)total) : 0.0;
    double kernPct = (total > 0) ? (100.0 * (double)kernBusy / (double)total) : 0.0;
    double userPct = (total > 0) ? (100.0 * (double)dUser / (double)total) : 0.0;
    double rate    = (secs > 0.0) ? ((double)Iterations / secs) : 0.0;

    printf("%s: elapsed=%.3fs iters=%lu rate=%.1f/s cpu_total=%.2f%% kernel=%.2f%% user=%.2f%%\n",
           Tag, secs, (unsigned long)Iterations, rate, cpuPct, kernPct, userPct);
    fflush(stdout);
}

static int
CmdListModes(
    DWORD devIdx
)
{
    DISPLAY_DEVICEW dd;
    ZeroMemory(&dd, sizeof(dd));
    dd.cb = sizeof(dd);
    if (!EnumDisplayDevicesW(NULL, devIdx, &dd, 0)) {
        printf("EnumDisplayDevicesW(%lu) failed: %lu\n", (unsigned long)devIdx, GetLastError());
        return 1;
    }
    wprintf(L"Device[%lu]: name=%s string=%s flags=0x%lx\n",
            (unsigned long)devIdx, dd.DeviceName, dd.DeviceString, (unsigned long)dd.StateFlags);

    DEVMODEW cur;
    ZeroMemory(&cur, sizeof(cur));
    cur.dmSize = sizeof(cur);
    if (EnumDisplaySettingsW(dd.DeviceName, ENUM_CURRENT_SETTINGS, &cur)) {
        wprintf(L"Current: %lux%lu @ %luHz rot=%lu\n",
                (unsigned long)cur.dmPelsWidth,
                (unsigned long)cur.dmPelsHeight,
                (unsigned long)cur.dmDisplayFrequency,
                (unsigned long)(cur.dmDisplayOrientation * 90UL));
    }

    DEVMODEW dm;
    DWORD idx = 0;
    while (1) {
        ZeroMemory(&dm, sizeof(dm));
        dm.dmSize = sizeof(dm);
        if (!EnumDisplaySettingsW(dd.DeviceName, idx, &dm)) {
            break;
        }
        printf("  Mode[%3lu]: %lux%lu %lubpp @ %luHz\n",
               (unsigned long)idx,
               (unsigned long)dm.dmPelsWidth,
               (unsigned long)dm.dmPelsHeight,
               (unsigned long)dm.dmBitsPerPel,
               (unsigned long)dm.dmDisplayFrequency);
        idx++;
    }
    return 0;
}

static int
CmdSetMode(
    DWORD w,
    DWORD h,
    DWORD hz,
    DWORD rotDeg,
    DWORD devIdx
)
{
    DISPLAY_DEVICEW dd;
    ZeroMemory(&dd, sizeof(dd));
    dd.cb = sizeof(dd);
    if (!EnumDisplayDevicesW(NULL, devIdx, &dd, 0)) {
        printf("EnumDisplayDevicesW(%lu) failed: %lu\n", (unsigned long)devIdx, GetLastError());
        return 1;
    }

    DWORD ori = DMDO_DEFAULT;
    if (rotDeg == 90) ori = DMDO_90;
    else if (rotDeg == 180) ori = DMDO_180;
    else if (rotDeg == 270) ori = DMDO_270;

    DEVMODEW dm;
    ZeroMemory(&dm, sizeof(dm));
    dm.dmSize = sizeof(dm);
    if (!EnumDisplaySettingsW(dd.DeviceName, ENUM_CURRENT_SETTINGS, &dm)) {
        printf("EnumDisplaySettingsW failed: %lu\n", GetLastError());
        return 1;
    }

    dm.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_DISPLAYFREQUENCY | DM_DISPLAYORIENTATION | DM_BITSPERPEL;
    dm.dmBitsPerPel = 32;
    dm.dmPelsWidth  = w;
    dm.dmPelsHeight = h;
    dm.dmDisplayFrequency = hz;
    dm.dmDisplayOrientation = ori;

    LONG rc = ChangeDisplaySettingsExW(dd.DeviceName, &dm, NULL, CDS_UPDATEREGISTRY | CDS_GLOBAL, NULL);
    printf("ChangeDisplaySettingsExW(%lux%lu @ %luHz rot=%lu -> dev=%lu) = %ld\n",
           (unsigned long)w, (unsigned long)h, (unsigned long)hz,
           (unsigned long)rotDeg, (unsigned long)devIdx, rc);
    return (rc == DISP_CHANGE_SUCCESSFUL) ? 0 : 2;
}

static LRESULT CALLBACK
PatternWndProc(
    HWND hwnd,
    UINT msg,
    WPARAM wParam,
    LPARAM lParam
)
{
    static int g_Mode = 0; /* 0 = colorbars, 1 = rotmarkers */
    if (msg == WM_CREATE) {
        CREATESTRUCTW *cs = (CREATESTRUCTW *)lParam;
        g_Mode = (int)(INT_PTR)cs->lpCreateParams;
        return 0;
    }
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc;
        GetClientRect(hwnd, &rc);
        int W = rc.right - rc.left;
        int H = rc.bottom - rc.top;
        int midX = W / 2;
        int midY = H / 2;

        HBRUSH brR = CreateSolidBrush(RGB(255, 0, 0));
        HBRUSH brG = CreateSolidBrush(RGB(0, 255, 0));
        HBRUSH brB = CreateSolidBrush(RGB(0, 0, 255));
        HBRUSH brW = CreateSolidBrush(RGB(255, 255, 255));

        RECT qTL = { 0, 0, midX, midY };
        RECT qTR = { midX, 0, W, midY };
        RECT qBL = { 0, midY, midX, H };
        RECT qBR = { midX, midY, W, H };

        FillRect(hdc, &qTL, brR);
        FillRect(hdc, &qTR, brG);
        FillRect(hdc, &qBL, brB);
        FillRect(hdc, &qBR, brW);

        if (g_Mode == 1) {
            /* Outer corner badges for rotation orientation verification */
            int s = (W < H ? W : H) / 6;
            if (s < 40) s = 40;
            HBRUSH brY = CreateSolidBrush(RGB(255, 255, 0));
            HBRUSH brC = CreateSolidBrush(RGB(0, 255, 255));
            HBRUSH brM = CreateSolidBrush(RGB(255, 0, 255));
            HBRUSH brK = CreateSolidBrush(RGB(16, 16, 16));
            RECT cTL = { 0, 0, s, s };
            RECT cTR = { W - s, 0, W, s };
            RECT cBL = { 0, H - s, s, H };
            RECT cBR = { W - s, H - s, W, H };
            FillRect(hdc, &cTL, brY);
            FillRect(hdc, &cTR, brC);
            FillRect(hdc, &cBL, brM);
            FillRect(hdc, &cBR, brK);
            DeleteObject(brY);
            DeleteObject(brC);
            DeleteObject(brM);
            DeleteObject(brK);
        }

        DeleteObject(brR);
        DeleteObject(brG);
        DeleteObject(brB);
        DeleteObject(brW);
        EndPaint(hwnd, &ps);
        return 0;
    }
    if (msg == WM_KEYDOWN || msg == WM_DESTROY) {
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static int
CmdPattern(
    int Mode,
    DWORD HoldMs
)
{
    WNDCLASSW wc;
    ZeroMemory(&wc, sizeof(wc));
    wc.lpfnWndProc   = PatternWndProc;
    wc.hInstance     = GetModuleHandleW(NULL);
    wc.lpszClassName = L"Vc7PatternWnd";
    wc.hCursor       = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    RegisterClassW(&wc);

    int W = GetSystemMetrics(SM_CXSCREEN);
    int H = GetSystemMetrics(SM_CYSCREEN);
    HWND hwnd = CreateWindowExW(
        WS_EX_TOPMOST,
        wc.lpszClassName,
        L"Vc7M1Pattern",
        WS_POPUP | WS_VISIBLE,
        0, 0, W, H,
        NULL, NULL, wc.hInstance,
        (LPVOID)(INT_PTR)Mode
    );
    if (!hwnd) {
        printf("CreateWindowExW failed: %lu\n", GetLastError());
        return 1;
    }

    UpdateWindow(hwnd);
    DWORD start = GetTickCount();
    MSG msg;
    while ((GetTickCount() - start) < HoldMs) {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                DestroyWindow(hwnd);
                return 0;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Sleep(25);
    }

    DestroyWindow(hwnd);
    return 0;
}

static int
CmdDpms(
    const char *State
)
{
    if (_stricmp(State, "off") == 0) {
        SendMessageTimeoutW(HWND_BROADCAST, WM_SYSCOMMAND, SC_MONITORPOWER, (LPARAM)2,
                            SMTO_ABORTIFHUNG, 2000, NULL);
        printf("DPMS off sent\n");
        return 0;
    }
    if (_stricmp(State, "on") == 0) {
        INPUT in[2];
        ZeroMemory(in, sizeof(in));
        in[0].type = INPUT_MOUSE;
        in[0].mi.dwFlags = MOUSEEVENTF_MOVE;
        in[0].mi.dx = 1;
        in[0].mi.dy = 0;
        in[1].type = INPUT_MOUSE;
        in[1].mi.dwFlags = MOUSEEVENTF_MOVE;
        in[1].mi.dx = -1;
        in[1].mi.dy = 0;
        SendMessageTimeoutW(HWND_BROADCAST, WM_SYSCOMMAND, SC_MONITORPOWER, (LPARAM)-1,
                            SMTO_ABORTIFHUNG, 2000, NULL);
        SendInput(2, in, sizeof(INPUT));
        printf("DPMS on sent\n");
        return 0;
    }
    printf("Usage: dpms <off|on>\n");
    return 1;
}

static int
CmdBenchCursor(
    DWORD Seconds
)
{
    int W = GetSystemMetrics(SM_CXSCREEN);
    int H = GetSystemMetrics(SM_CYSCREEN);
    LARGE_INTEGER freq, t0, tNow, nextTick;
    QueryPerformanceFrequency(&freq);

    CPU_SAMPLE s0, s1;
    SampleCpu(&s0);
    QueryPerformanceCounter(&t0);
    nextTick.QuadPart = t0.QuadPart;
    LONGLONG stepTicks = freq.QuadPart / 1000LL; /* 1,000 Hz */
    LONGLONG endTick   = t0.QuadPart + ((LONGLONG)Seconds * freq.QuadPart);
    ULONG iters = 0;

    while (1) {
        QueryPerformanceCounter(&tNow);
        if (tNow.QuadPart >= endTick) {
            break;
        }
        if (tNow.QuadPart >= nextTick.QuadPart) {
            int x = (int)((iters * 7UL) % (ULONG)(W > 20 ? W : 1280));
            int y = (int)((iters * 5UL) % (ULONG)(H > 20 ? H : 720));
            SetCursorPos(x, y);
            iters++;
            nextTick.QuadPart += stepTicks;
            if (nextTick.QuadPart < tNow.QuadPart) {
                nextTick.QuadPart = tNow.QuadPart + stepTicks;
            }
        } else {
            Sleep(0);
        }
    }

    SampleCpu(&s1);
    PrintCpuDelta("BENCH_CURSOR_1000HZ", &s0, &s1, iters);
    return 0;
}

static LRESULT CALLBACK
BlitWndProc(
    HWND hwnd,
    UINT msg,
    WPARAM wParam,
    LPARAM lParam
)
{
    static DWORD g_Frame = 0;
    if (msg == WM_ERASEBKGND) {
        return 1;
    }
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc;
        GetClientRect(hwnd, &rc);
        int W = rc.right - rc.left;
        int H = rc.bottom - rc.top;
        HDC memDc = CreateCompatibleDC(hdc);
        HBITMAP bmp = CreateCompatibleBitmap(hdc, W, H);
        HGDIOBJ old = SelectObject(memDc, bmp);

        COLORREF c1 = RGB((g_Frame * 13) & 255, (g_Frame * 5) & 255, 200);
        COLORREF c2 = RGB(40, (g_Frame * 17) & 255, (g_Frame * 9) & 255);
        HBRUSH b1 = CreateSolidBrush(c1);
        HBRUSH b2 = CreateSolidBrush(c2);
        RECT rTop = { 0, 0, W, H / 2 };
        RECT rBot = { 0, H / 2, W, H };
        FillRect(memDc, &rTop, b1);
        FillRect(memDc, &rBot, b2);
        DeleteObject(b1);
        DeleteObject(b2);

        BitBlt(hdc, 0, 0, W, H, memDc, 0, 0, SRCCOPY);
        SelectObject(memDc, old);
        DeleteObject(bmp);
        DeleteDC(memDc);
        EndPaint(hwnd, &ps);
        g_Frame++;
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static int
CmdBenchBlit(
    DWORD Seconds
)
{
    WNDCLASSW wc;
    ZeroMemory(&wc, sizeof(wc));
    wc.lpfnWndProc   = BlitWndProc;
    wc.hInstance     = GetModuleHandleW(NULL);
    wc.lpszClassName = L"Vc7BenchBlitWnd";
    RegisterClassW(&wc);

    int scrW = GetSystemMetrics(SM_CXSCREEN);
    int scrH = GetSystemMetrics(SM_CYSCREEN);
    int winW = (scrW >= 1024) ? 960 : (scrW * 3) / 4;
    int winH = (scrH >= 600) ? 540 : (scrH * 3) / 4;

    HWND hwnd = CreateWindowExW(
        0,
        wc.lpszClassName,
        L"Vc7M1BenchBlit",
        WS_OVERLAPPEDWINDOW | WS_VISIBLE,
        20, 20, winW, winH,
        NULL, NULL, wc.hInstance, NULL
    );
    if (!hwnd) {
        printf("CreateWindowExW failed: %lu\n", GetLastError());
        return 1;
    }

    UpdateWindow(hwnd);
    CPU_SAMPLE s0, s1;
    SampleCpu(&s0);
    DWORD start = GetTickCount();
    ULONG frames = 0;
    MSG msg;

    while ((GetTickCount() - start) < (Seconds * 1000UL)) {
        int px = 20 + (int)((frames * 11UL) % (ULONG)((scrW > winW + 40) ? (scrW - winW - 20) : 16));
        int py = 20 + (int)((frames * 7UL)  % (ULONG)((scrH > winH + 40) ? (scrH - winH - 20) : 16));
        SetWindowPos(hwnd, HWND_TOP, px, py, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
        RedrawWindow(hwnd, NULL, NULL, RDW_INVALIDATE | RDW_UPDATENOW);
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        frames++;
    }

    SampleCpu(&s1);
    DestroyWindow(hwnd);
    PrintCpuDelta("BENCH_BLIT", &s0, &s1, frames);
    return 0;
}

static int
CmdBenchCpu(
    DWORD Seconds
)
{
    CPU_SAMPLE s0, s1;
    SampleCpu(&s0);
    Sleep(Seconds * 1000UL);
    SampleCpu(&s1);
    PrintCpuDelta("BENCH_CPU", &s0, &s1, Seconds);
    return 0;
}

static BOOL
EnableLoadDriverPrivilege(
    void
)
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
    tp.PrivilegeCount = 1;
    tp.Privileges[0].Luid = luid;
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    BOOL ok = AdjustTokenPrivileges(hTok, FALSE, &tp, sizeof(tp), NULL, NULL);
    DWORD err = GetLastError();
    CloseHandle(hTok);
    return (ok && err == ERROR_SUCCESS);
}

static NTSTATUS
InvokeVc7Escape(
    VC7_ESCAPE_PACKET *Pkt
)
{
    if (!EnableLoadDriverPrivilege()) {
        printf("Warning: could not enable SeLoadDriverPrivilege (err=%lu)\n", GetLastError());
    }

    typedef NTSTATUS (APIENTRY *PFN_D3DKMT_ENUMADAPTERS3)(D3DKMT_ENUMADAPTERS3 *);
    PFN_D3DKMT_ENUMADAPTERS3 pEnum3 =
        (PFN_D3DKMT_ENUMADAPTERS3)(VOID *)GetProcAddress(GetModuleHandleA("gdi32.dll"), "D3DKMTEnumAdapters3");
    if (!pEnum3) {
        printf("D3DKMTEnumAdapters3 not exported\n");
        return -1;
    }

    D3DKMT_ENUMADAPTERS3 en;
    ZeroMemory(&en, sizeof(en));
    en.Filter.IncludeComputeOnly = 1;
    en.Filter.IncludeDisplayOnly = 1;
    NTSTATUS st = pEnum3(&en);
    if (st != 0 || en.NumAdapters == 0) {
        printf("D3DKMTEnumAdapters3(count) failed: 0x%08lX (Num=%lu)\n", (unsigned long)st, (unsigned long)en.NumAdapters);
        return (st != 0) ? st : -1;
    }

    D3DKMT_ADAPTERINFO *list = (D3DKMT_ADAPTERINFO *)calloc(en.NumAdapters, sizeof(D3DKMT_ADAPTERINFO));
    if (!list) {
        return -1;
    }
    en.pAdapters = list;
    st = pEnum3(&en);
    if (st != 0) {
        printf("D3DKMTEnumAdapters3(list) failed: 0x%08lX\n", (unsigned long)st);
        free(list);
        return st;
    }

    NTSTATUS foundSt = (NTSTATUS)0xC0000225L; /* STATUS_NOT_FOUND */
    for (ULONG i = 0; i < en.NumAdapters; i++) {
        VC7_ESCAPE_PACKET probe;
        ZeroMemory(&probe, sizeof(probe));
        probe.Magic   = VC7_ESCAPE_MAGIC;
        probe.Version = VC7_ESCAPE_VERSION;
        probe.Op      = Vc7EscapeQueryTelemetry;

        D3DKMT_ESCAPE esc;
        ZeroMemory(&esc, sizeof(esc));
        esc.hAdapter              = list[i].hAdapter;
        esc.Type                  = D3DKMT_ESCAPE_DRIVERPRIVATE;
        esc.pPrivateDriverData    = &probe;
        esc.PrivateDriverDataSize = sizeof(probe);

        NTSTATUS est = D3DKMTEscape(&esc);
        if (est != 0 && est != (NTSTATUS)0xC00000BBL && est != (NTSTATUS)0xC0000002L) {
            D3DKMT_ADAPTERREGISTRYINFO regInfo;
            ZeroMemory(&regInfo, sizeof(regInfo));
            D3DKMT_QUERYADAPTERINFO qai;
            ZeroMemory(&qai, sizeof(qai));
            qai.hAdapter              = list[i].hAdapter;
            qai.Type                  = KMTQAITYPE_ADAPTERREGISTRYINFO;
            qai.pPrivateDriverData    = &regInfo;
            qai.PrivateDriverDataSize = sizeof(regInfo);
            D3DKMTQueryAdapterInfo(&qai);
            wprintf(L"  Adapter[%lu] (%s) esc=0x%08lX\n", (unsigned long)i, regInfo.AdapterString, (unsigned long)est);
        }
        if (est == 0 && probe.Magic == VC7_ESCAPE_MAGIC && probe.HvsVersion != 0) {
            D3DKMT_ESCAPE req;
            ZeroMemory(&req, sizeof(req));
            req.hAdapter              = list[i].hAdapter;
            req.Type                  = D3DKMT_ESCAPE_DRIVERPRIVATE;
            req.pPrivateDriverData    = Pkt;
            req.PrivateDriverDataSize = sizeof(*Pkt);
            foundSt = D3DKMTEscape(&req);
            break;
        }
    }

    for (ULONG i = 0; i < en.NumAdapters; i++) {
        D3DKMT_CLOSEADAPTER ca;
        ca.hAdapter = list[i].hAdapter;
        D3DKMTCloseAdapter(&ca);
    }
    free(list);
    return foundSt;
}

static int
CmdTelemetry(
    void
)
{
    VC7_ESCAPE_PACKET pkt;
    ZeroMemory(&pkt, sizeof(pkt));
    pkt.Magic   = VC7_ESCAPE_MAGIC;
    pkt.Version = VC7_ESCAPE_VERSION;
    pkt.Op      = Vc7EscapeQueryTelemetry;

    NTSTATUS st = InvokeVc7Escape(&pkt);
    if (st != 0) {
        printf("Vc7Escape(telemetry) failed: 0x%08lX\n", (unsigned long)st);
        return 2;
    }

    printf("HVS_VER=0x%02lX D0=%lu TFU_READY=%lu TFU_SELFTEST=%lu\n",
           (unsigned long)pkt.HvsVersion,
           (unsigned long)pkt.IsSteppingD0,
           (unsigned long)pkt.TfuReady,
           (unsigned long)pkt.TfuSelfTestPassed);
    printf("ISR=%llu DPC=%llu VSYNC0=%llu VSYNC1=%llu HPD=%llu TFU_BLITS=%llu MAX_ISR_US=%lu MAX_DPC_US=%lu\n",
           (unsigned long long)pkt.IsrCount,
           (unsigned long long)pkt.DpcCount,
           (unsigned long long)pkt.VsyncCount[0],
           (unsigned long long)pkt.VsyncCount[1],
           (unsigned long long)pkt.HpdCount,
           (unsigned long long)pkt.TfuBlitCount,
           (unsigned long)pkt.MaxIsrTimeUs,
           (unsigned long)pkt.MaxDpcTimeUs);
    printf("SRC_ROT=[%lu, %lu]\n",
           (unsigned long)pkt.SourceRotation[0],
           (unsigned long)pkt.SourceRotation[1]);
    printf("TFU_DIAG: stage=%lu smsRee=0x%08lX hubIdent1=0x%08lX mmuCtl=0x%08lX intSts=0x%08lX div=0x%06lX got=0x%08lX exp=0x%08lX\n",
           (unsigned long)pkt.TfuDiagStage,
           (unsigned long)pkt.TfuDiagSmsRee,
           (unsigned long)pkt.TfuDiagHubIdent1,
           (unsigned long)pkt.TfuDiagMmuCtl,
           (unsigned long)pkt.TfuDiagIntSts,
           (unsigned long)pkt.TfuDiagDivPack,
           (unsigned long)pkt.TfuDiagSampleGot,
           (unsigned long)pkt.TfuDiagSampleExp);
    for (ULONG t = 0; t < 2; t++) {
        printf("TGT[%lu]: conn=%lu edid=%lu(%luB) hdmi=%lu scdc=%lu scram=%lu pwr=%lu dpmsOff=%lu mode=%lux%lu@%luHz pclk=%lu dispSts=0x%08lX pvVCtl=0x%08lX scramCtl=0x%08lX frcnt=%lu\n",
               (unsigned long)t,
               (unsigned long)pkt.Targets[t].Connected,
               (unsigned long)pkt.Targets[t].HasEdid,
               (unsigned long)pkt.Targets[t].EdidSize,
               (unsigned long)pkt.Targets[t].IsHdmiSink,
               (unsigned long)pkt.Targets[t].SupportsScdc,
               (unsigned long)pkt.Targets[t].ScramblingActive,
               (unsigned long)pkt.Targets[t].PoweredOn,
               (unsigned long)pkt.Targets[t].DpmsOff,
               (unsigned long)pkt.Targets[t].ActiveW,
               (unsigned long)pkt.Targets[t].ActiveH,
               (unsigned long)pkt.Targets[t].ActiveHz,
               (unsigned long)pkt.Targets[t].PixelClockHz,
               (unsigned long)pkt.Targets[t].HvsDispStatus,
               (unsigned long)pkt.Targets[t].PvVControl,
               (unsigned long)pkt.Targets[t].HdmiScramblerCtl,
               (unsigned long)pkt.Targets[t].HdFrameCount);
    }
    return 0;
}

int
main(
    int argc,
    char **argv
)
{
    if (argc < 2) {
        printf("Usage: vc7_m1_test <listmodes|setmode|colorbars|rotmarkers|dpms|bench-cursor|bench-blit|bench-cpu|telemetry|reset-stats|pattern|modeset|restore-vidpn|dpms-kmd> ...\n");
        return 1;
    }

    if (_stricmp(argv[1], "listmodes") == 0) {
        DWORD dev = (argc >= 3) ? (DWORD)strtoul(argv[2], NULL, 0) : 0;
        return CmdListModes(dev);
    }
    if (_stricmp(argv[1], "setmode") == 0 && argc >= 6) {
        DWORD w   = (DWORD)strtoul(argv[2], NULL, 0);
        DWORD h   = (DWORD)strtoul(argv[3], NULL, 0);
        DWORD hz  = (DWORD)strtoul(argv[4], NULL, 0);
        DWORD rot = (DWORD)strtoul(argv[5], NULL, 0);
        DWORD dev = (argc >= 7) ? (DWORD)strtoul(argv[6], NULL, 0) : 0;
        return CmdSetMode(w, h, hz, rot, dev);
    }
    if (_stricmp(argv[1], "colorbars") == 0) {
        DWORD ms = (argc >= 3) ? (DWORD)strtoul(argv[2], NULL, 0) : 8000;
        return CmdPattern(0, ms);
    }
    if (_stricmp(argv[1], "rotmarkers") == 0) {
        DWORD ms = (argc >= 3) ? (DWORD)strtoul(argv[2], NULL, 0) : 8000;
        return CmdPattern(1, ms);
    }
    if (_stricmp(argv[1], "dpms") == 0 && argc >= 3) {
        return CmdDpms(argv[2]);
    }
    if (_stricmp(argv[1], "bench-cursor") == 0) {
        DWORD sec = (argc >= 3) ? (DWORD)strtoul(argv[2], NULL, 0) : 10;
        return CmdBenchCursor(sec);
    }
    if (_stricmp(argv[1], "bench-blit") == 0) {
        DWORD sec = (argc >= 3) ? (DWORD)strtoul(argv[2], NULL, 0) : 10;
        return CmdBenchBlit(sec);
    }
    if (_stricmp(argv[1], "bench-cpu") == 0) {
        DWORD sec = (argc >= 3) ? (DWORD)strtoul(argv[2], NULL, 0) : 10;
        return CmdBenchCpu(sec);
    }
    if (_stricmp(argv[1], "telemetry") == 0) {
        return CmdTelemetry();
    }
    if (_stricmp(argv[1], "reset-stats") == 0) {
        VC7_ESCAPE_PACKET pkt;
        ZeroMemory(&pkt, sizeof(pkt));
        pkt.Magic   = VC7_ESCAPE_MAGIC;
        pkt.Version = VC7_ESCAPE_VERSION;
        pkt.Op      = Vc7EscapeResetCounters;
        NTSTATUS st = InvokeVc7Escape(&pkt);
        printf("reset-stats rc=0x%08lX\n", (unsigned long)st);
        return (st == 0) ? 0 : 2;
    }
    if (_stricmp(argv[1], "pattern") == 0 && argc >= 3) {
        VC7_ESCAPE_PACKET pkt;
        ZeroMemory(&pkt, sizeof(pkt));
        pkt.Magic    = VC7_ESCAPE_MAGIC;
        pkt.Version  = VC7_ESCAPE_VERSION;
        pkt.Op       = Vc7EscapeDrawPattern;
        pkt.Param0   = (ULONG)strtoul(argv[2], NULL, 0);
        pkt.Param1   = (argc >= 4) ? (ULONG)strtoul(argv[3], NULL, 0) : 0;
        pkt.TargetId = (argc >= 5) ? (ULONG)strtoul(argv[4], NULL, 0) : 0;
        NTSTATUS st  = InvokeVc7Escape(&pkt);
        printf("pattern(rot=%lu markers=%lu tgt=%lu) rc=0x%08lX\n",
               (unsigned long)pkt.Param0, (unsigned long)pkt.Param1,
               (unsigned long)pkt.TargetId, (unsigned long)st);
        return (st == 0) ? 0 : 2;
    }
    if (_stricmp(argv[1], "modeset") == 0 && argc >= 6) {
        VC7_ESCAPE_PACKET pkt;
        ZeroMemory(&pkt, sizeof(pkt));
        pkt.Magic    = VC7_ESCAPE_MAGIC;
        pkt.Version  = VC7_ESCAPE_VERSION;
        pkt.Op       = Vc7EscapeTestModeset;
        pkt.TargetId = (ULONG)strtoul(argv[2], NULL, 0);
        pkt.Param0   = (ULONG)strtoul(argv[3], NULL, 0);
        pkt.Param1   = (ULONG)strtoul(argv[4], NULL, 0);
        pkt.Param2   = (ULONG)strtoul(argv[5], NULL, 0);
        NTSTATUS st  = InvokeVc7Escape(&pkt);
        printf("modeset(tgt=%lu %lux%lu@%luHz) rc=0x%08lX\n",
               (unsigned long)pkt.TargetId, (unsigned long)pkt.Param0,
               (unsigned long)pkt.Param1, (unsigned long)pkt.Param2, (unsigned long)st);
        return (st == 0) ? 0 : 2;
    }
    if (_stricmp(argv[1], "restore-vidpn") == 0) {
        VC7_ESCAPE_PACKET pkt;
        ZeroMemory(&pkt, sizeof(pkt));
        pkt.Magic   = VC7_ESCAPE_MAGIC;
        pkt.Version = VC7_ESCAPE_VERSION;
        pkt.Op      = Vc7EscapeRestoreVidPn;
        NTSTATUS st = InvokeVc7Escape(&pkt);
        printf("restore-vidpn rc=0x%08lX\n", (unsigned long)st);
        return (st == 0) ? 0 : 2;
    }
    if (_stricmp(argv[1], "dpms-kmd") == 0 && argc >= 4) {
        VC7_ESCAPE_PACKET pkt;
        ZeroMemory(&pkt, sizeof(pkt));
        pkt.Magic    = VC7_ESCAPE_MAGIC;
        pkt.Version  = VC7_ESCAPE_VERSION;
        pkt.Op       = Vc7EscapeTestDpms;
        pkt.TargetId = (ULONG)strtoul(argv[2], NULL, 0);
        pkt.Param0   = (_stricmp(argv[3], "off") == 0) ? 1UL : 0UL;
        NTSTATUS st  = InvokeVc7Escape(&pkt);
        printf("dpms-kmd(tgt=%lu off=%lu) rc=0x%08lX\n",
               (unsigned long)pkt.TargetId, (unsigned long)pkt.Param0, (unsigned long)st);
        return (st == 0) ? 0 : 2;
    }
    if (_stricmp(argv[1], "test-tfu") == 0) {
        ULONG iters = (argc >= 3) ? (ULONG)strtoul(argv[2], NULL, 0) : 60UL;
        if (iters == 0) { iters = 60UL; }
        VC7_ESCAPE_PACKET pkt;
        ZeroMemory(&pkt, sizeof(pkt));
        pkt.Magic   = VC7_ESCAPE_MAGIC;
        pkt.Version = VC7_ESCAPE_VERSION;
        pkt.Op      = Vc7EscapeTestTfuBlit;
        pkt.Param0  = iters;
        LARGE_INTEGER f, t0, t1;
        QueryPerformanceFrequency(&f);
        QueryPerformanceCounter(&t0);
        NTSTATUS st = InvokeVc7Escape(&pkt);
        QueryPerformanceCounter(&t1);
        double ms = (f.QuadPart > 0) ? (1000.0 * (double)(t1.QuadPart - t0.QuadPart) / (double)f.QuadPart) : 0.0;
        double bytes = (double)iters * 1280.0 * 720.0 * 4.0;
        double gbps = (ms > 0.0) ? (bytes / (ms * 1e6)) : 0.0;
        printf("TFU_BENCH: rc=0x%08lX iters=%lu elapsed_ms=%.2f throughput_gbps=%.2f\n",
               (unsigned long)st, (unsigned long)iters, ms, gbps);
        (void)CmdTelemetry();
        return (st == 0) ? 0 : 2;
    }

    printf("Invalid arguments.\n");
    return 1;
}
