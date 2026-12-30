/*
 * RasPutWin - WinPE First-Stage EEPROM NVRAM Preflight & Setup Launcher
 *
 * Copyright (c) 2026, RasPutWin Project.
 * SPDX-License-Identifier: BSD-2-Clause-Patent
 */

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdlib.h>
#include <stdio.h>
#include <wchar.h>

typedef struct {
    DWORD Magic;
    DWORD Ready;
    DWORD EepromEpoch;
    DWORD SpiErr;
} RASPUTWIN_EEPROM_INFO_VAR;

#define RPI_PLATFORM_FORMSET_GUID_STR L"{677a7ac5-7d92-4288-8bf0-97048102d11c}"
#define RASPUTWIN_EEPROM_INFO_MAGIC   0x45575052U
#define RPI5_MIN_EEPROM_EPOCH         1796169600U
#define RASPUTWIN_PE_LAUNCHER_VERSION "1.1.0"

static BOOL PathExists(LPCWSTR path) {
    return GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
}

static DWORD CopyMatchingFilesInDir(LPCWSTR srcDir, LPCWSTR pattern, LPCWSTR dstDir) {
    WCHAR searchSpec[MAX_PATH];
    if (swprintf_s(searchSpec, _countof(searchSpec), L"%ls\\%ls", srcDir, pattern) < 0) {
        return 0;
    }

    WIN32_FIND_DATAW fd;
    HANDLE hFind = FindFirstFileW(searchSpec, &fd);
    if (hFind == INVALID_HANDLE_VALUE) {
        return 0;
    }

    DWORD copiedCount = 0;
    do {
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            continue;
        }
        WCHAR srcPath[MAX_PATH];
        WCHAR dstPath[MAX_PATH];
        if (swprintf_s(srcPath, _countof(srcPath), L"%ls\\%ls", srcDir, fd.cFileName) >= 0 &&
            swprintf_s(dstPath, _countof(dstPath), L"%ls\\%ls", dstDir, fd.cFileName) >= 0)
        {
            if (CopyFileW(srcPath, dstPath, FALSE)) {
                ++copiedCount;
            }
        }
    } while (FindNextFileW(hFind, &fd));

    FindClose(hFind);
    return copiedCount;
}

static BOOL EnableSystemEnvironmentPrivilege(void) {
    HANDLE hToken = NULL;
    TOKEN_PRIVILEGES tp;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &hToken)) {
        return FALSE;
    }
    ZeroMemory(&tp, sizeof(tp));
    if (!LookupPrivilegeValueW(NULL, SE_SYSTEM_ENVIRONMENT_NAME, &tp.Privileges[0].Luid)) {
        CloseHandle(hToken);
        return FALSE;
    }
    tp.PrivilegeCount = 1;
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    BOOL ok = AdjustTokenPrivileges(hToken, FALSE, &tp, sizeof(tp), NULL, NULL);
    DWORD err = GetLastError();
    CloseHandle(hToken);
    return ok && (err == ERROR_SUCCESS);
}

static BOOL VerifyPi5EepromRequirement(void) {
    RASPUTWIN_EEPROM_INFO_VAR info;
    ZeroMemory(&info, sizeof(info));

    EnableSystemEnvironmentPrivilege();
    DWORD cb = GetFirmwareEnvironmentVariableW(
        L"RasPutWinEepromInfo",
        RPI_PLATFORM_FORMSET_GUID_STR,
        &info,
        sizeof(info)
    );

    if (cb == sizeof(info) &&
        info.Magic == RASPUTWIN_EEPROM_INFO_MAGIC &&
        info.Ready == 1U &&
        info.EepromEpoch >= RPI5_MIN_EEPROM_EPOCH)
    {
        return TRUE;
    }

    WCHAR dateStr[64] = L"Unknown / Legacy UEFI";
    if (cb == sizeof(info) && info.Magic == RASPUTWIN_EEPROM_INFO_MAGIC && info.EepromEpoch > 0) {
        ULONGLONG ticks = ((ULONGLONG)info.EepromEpoch * 10000000ULL) + 116444736000000000ULL;
        FILETIME ft;
        SYSTEMTIME st;
        ft.dwLowDateTime  = (DWORD)(ticks & 0xFFFFFFFFULL);
        ft.dwHighDateTime = (DWORD)(ticks >> 32);
        if (FileTimeToSystemTime(&ft, &st)) {
            swprintf_s(dateStr, _countof(dateStr),
                       L"%04u-%02u-%02u %02u:%02u:%02u UTC (epoch %lu)",
                       st.wYear, st.wMonth, st.wDay,
                       st.wHour, st.wMinute, st.wSecond, info.EepromEpoch);
        }
    }

    WCHAR msg[1024];
    swprintf_s(msg, _countof(msg),
               L"Windows 11 installation on Raspberry Pi 5 cannot continue.\r\n\r\n"
               L"Detected Bootloader EEPROM : %ls\r\n"
               L"Required Minimum EEPROM    : 2026-12-02 or newer (epoch >= %lu)\r\n\r\n"
               L"RasPutWin requires onboard SPI EEPROM NVRAM (RAM-backed variables have been removed).\r\n\r\n"
               L"Please update your Raspberry Pi 5 bootloader EEPROM using:\r\n"
               L"  1. Raspberry Pi Imager -> Choose OS -> Misc utility images -> Bootloader (Pi 5 family)\r\n"
               L"  2. Or in Raspberry Pi OS: sudo rpi-eeprom-update -a\r\n\r\n"
               L"Official Raspberry Pi documentation:\r\n"
               L"https://www.raspberrypi.com/documentation/computers/raspberry-pi.html#raspberry-pi-5-bootloader-configuration",
               dateStr, (DWORD)RPI5_MIN_EEPROM_EPOCH);

    MessageBoxW(NULL, msg, L"RasPutWin - Pi 5 EEPROM Update Required", MB_ICONERROR | MB_OK | MB_SYSTEMMODAL);
    return FALSE;
}

static DWORD RunHiddenProcess(LPCWSTR appPath, LPWSTR cmdLine, LPCWSTR workDir, DWORD timeoutMs) {
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    ZeroMemory(&pi, sizeof(pi));

    if (!CreateProcessW(appPath, cmdLine, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, workDir, &si, &pi)) {
        return 0xFFFFFFFF;
    }

    DWORD waitRc = WaitForSingleObject(pi.hProcess, timeoutMs);
    DWORD exitCode = 0xFFFFFFFF;
    if (waitRc == WAIT_OBJECT_0) {
        if (!GetExitCodeProcess(pi.hProcess, &exitCode)) {
            exitCode = 0xFFFFFFFF;
        }
    } else {
        TerminateProcess(pi.hProcess, 1);
    }

    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return exitCode;
}

/*
 * Prevent WinPE's ephemeral RAM-disk power scheme from blanking HDMI output
 * mid-install while Setup copies files. Strictly scoped to WinPE (X:\);
 * installed Windows 11 power defaults in install.wim remain untouched.
 */
static void PreventWinPeDisplaySleep(void) {
    SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED | ES_DISPLAY_REQUIRED);

    LPCWSTR powerCfg = L"X:\\Windows\\System32\\powercfg.exe";
    if (PathExists(powerCfg)) {
        WCHAR cmdAc[128];
        WCHAR cmdDc[128];
        swprintf_s(cmdAc, _countof(cmdAc), L"\"%ls\" /x -monitor-timeout-ac 0", powerCfg);
        swprintf_s(cmdDc, _countof(cmdDc), L"\"%ls\" /x -monitor-timeout-dc 0", powerCfg);
        RunHiddenProcess(powerCfg, cmdAc, NULL, 5000);
        RunHiddenProcess(powerCfg, cmdDc, NULL, 5000);
    }
}

static BOOL WaitForExclusiveBcdReady(LPCWSTR bcdPath, DWORD maxWaitMs) {
    DWORD waited = 0;
    for (;;) {
        HANDLE hFile = CreateFileW(
            bcdPath,
            GENERIC_READ | GENERIC_WRITE,
            0, /* Exclusive probe: succeeds only after setuphost/bfsvc closes all handles */
            NULL,
            OPEN_EXISTING,
            FILE_ATTRIBUTE_NORMAL,
            NULL
        );
        if (hFile != INVALID_HANDLE_VALUE) {
            CloseHandle(hFile);
            return TRUE;
        }
        if (waited >= maxWaitMs) {
            return FALSE;
        }
        Sleep(200);
        waited += 200;
    }
}

static WCHAR FindFreeTempDriveLetter(void) {
    DWORD mask = GetLogicalDrives();
    static const WCHAR candidates[] = L"TSRQPONMLKJIHGFZYWVU";
    for (size_t i = 0; candidates[i] != L'\0'; ++i) {
        WCHAR c = candidates[i];
        int bit = (int)(c - L'A');
        if ((mask & (1U << bit)) == 0) {
            return c;
        }
    }
    return L'\0';
}

static DWORD RunBcdEditSetTarget(LPCWSTR bcdPath, LPCWSTR objId, LPCWSTR keyName, LPCWSTR valStr) {
    WCHAR cmd[1024];
    DWORD rc = 0xFFFFFFFF;
    for (int attempt = 0; attempt < 5; ++attempt) {
        swprintf_s(cmd, _countof(cmd),
                   L"\"X:\\Windows\\System32\\bcdedit.exe\" /store \"%ls\" /set %ls %ls %ls",
                   bcdPath, objId, keyName, valStr);
        rc = RunHiddenProcess(L"X:\\Windows\\System32\\bcdedit.exe", cmd, NULL, 15000);
        if (rc == 0) {
            return 0;
        }
        Sleep(200);
    }
    return rc;
}

static BOOL g_PostSetupSynced = FALSE;

static void SyncTargetEspVolumes(void) {
    WCHAR freeLetter = FindFreeTempDriveLetter();
    if (freeLetter == L'\0') {
        return;
    }

    WCHAR dosDev[4]  = { freeLetter, L':', L'\0', L'\0' };
    WCHAR dosRoot[8] = { freeLetter, L':', L'\\', L'\0' };
    WCHAR rawVol[16];
    swprintf_s(rawVol, _countof(rawVol), L"\\\\.\\%lc:", freeLetter);

    for (DWORD v = 1; v <= 64; ++v) {
        WCHAR ntDevPath[128];
        swprintf_s(ntDevPath, _countof(ntDevPath), L"\\Device\\HarddiskVolume%lu", v);

        if (!DefineDosDeviceW(DDD_RAW_TARGET_PATH, dosDev, ntDevPath)) {
            continue;
        }

        WCHAR bcdPath[128], bootWimPath[128], installWimPath[128], peShimPath[128], tagPath[128];
        swprintf_s(bcdPath, _countof(bcdPath), L"%lsEFI\\Microsoft\\Boot\\BCD", dosRoot);
        swprintf_s(bootWimPath, _countof(bootWimPath), L"%lssources\\boot.wim", dosRoot);
        swprintf_s(installWimPath, _countof(installWimPath), L"%lssources\\install.wim", dosRoot);
        swprintf_s(peShimPath, _countof(peShimPath), L"%lsEFI\\Boot\\winpe_bootaa64.efi", dosRoot);

        if (!PathExists(bcdPath) ||
            PathExists(bootWimPath) ||
            PathExists(installWimPath) ||
            PathExists(peShimPath))
        {
            DefineDosDeviceW(DDD_REMOVE_DEFINITION | DDD_EXACT_MATCH_ON_REMOVE, dosDev, ntDevPath);
            continue;
        }

        /* Ensure setuphost.exe / bfsvc.exe has completely closed the BCD store */
        WaitForExclusiveBcdReady(bcdPath, 5000);

        WCHAR dstRootNoSlash[8] = { freeLetter, L':', L'\0' };
        WCHAR dstEfiFd[128], dstCfg[128], dstLic[128], dstOvDir[128];
        swprintf_s(dstEfiFd, _countof(dstEfiFd), L"%lsRPI_EFI.fd", dosRoot);
        swprintf_s(dstCfg, _countof(dstCfg), L"%lsconfig.txt", dosRoot);
        swprintf_s(dstLic, _countof(dstLic), L"%lsCOPYING.linux", dosRoot);
        swprintf_s(dstOvDir, _countof(dstOvDir), L"%lsoverlays", dosRoot);

        BOOL ok1 = CopyFileW(L"X:\\RasPutWin\\Firmware\\RPI_EFI.fd", dstEfiFd, FALSE);
        BOOL ok2 = CopyFileW(L"X:\\RasPutWin\\Firmware\\config.txt", dstCfg, FALSE);
        if (PathExists(L"X:\\RasPutWin\\Firmware\\COPYING.linux")) {
            CopyFileW(L"X:\\RasPutWin\\Firmware\\COPYING.linux", dstLic, FALSE);
        }
        DWORD dtbCopied = CopyMatchingFilesInDir(L"X:\\RasPutWin\\Firmware", L"bcm2712*.dtb", dstRootNoSlash);
        CreateDirectoryW(dstOvDir, NULL);
        DWORD ovCopied  = CopyMatchingFilesInDir(L"X:\\RasPutWin\\Firmware\\overlays", L"*", dstOvDir);

        WCHAR efiDir[128], bootDir[128], srcMgfw[128], dstBootAa64[128];
        swprintf_s(efiDir, _countof(efiDir), L"%lsEFI", dosRoot);
        swprintf_s(bootDir, _countof(bootDir), L"%lsEFI\\Boot", dosRoot);
        CreateDirectoryW(efiDir, NULL);
        CreateDirectoryW(bootDir, NULL);

        swprintf_s(srcMgfw, _countof(srcMgfw), L"%lsEFI\\Microsoft\\Boot\\bootmgfw.efi", dosRoot);
        swprintf_s(dstBootAa64, _countof(dstBootAa64), L"%lsEFI\\Boot\\bootaa64.efi", dosRoot);
        if (PathExists(srcMgfw)) {
            CopyFileW(srcMgfw, dstBootAa64, FALSE);
        }

        RunBcdEditSetTarget(bcdPath, L"{bootmgr}", L"nointegritychecks", L"on");
        DWORD rc1 = RunBcdEditSetTarget(bcdPath, L"{default}", L"testsigning", L"on");
        DWORD rc2 = RunBcdEditSetTarget(bcdPath, L"{default}", L"nointegritychecks", L"on");
        RunBcdEditSetTarget(bcdPath, L"{default}", L"bootstatuspolicy", L"IgnoreAllFailures");
        RunBcdEditSetTarget(bcdPath, L"{default}", L"recoveryenabled", L"No");

        swprintf_s(tagPath, _countof(tagPath), L"%lsRasPutWin_ESP_Ready.tag", dosRoot);
        HANDLE hTag = CreateFileW(tagPath, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (hTag != INVALID_HANDLE_VALUE) {
            char logLine[256];
            int n = _snprintf_s(logLine, sizeof(logLine), _TRUNCATE,
                                "vol=%lu efi=%d cfg=%d dtbs=%lu ovs=%lu rc_ts=%lu rc_ni=%lu\r\n",
                                v, (int)ok1, (int)ok2, dtbCopied, ovCopied, rc1, rc2);
            if (n > 0) {
                DWORD written = 0;
                WriteFile(hTag, logLine, (DWORD)n, &written, NULL);
            }
            FlushFileBuffers(hTag);
            CloseHandle(hTag);
        }

        HANDLE hVol = CreateFileW(rawVol, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        if (hVol != INVALID_HANDLE_VALUE) {
            FlushFileBuffers(hVol);
            CloseHandle(hVol);
        }

        DefineDosDeviceW(DDD_REMOVE_DEFINITION | DDD_EXACT_MATCH_ON_REMOVE, dosDev, ntDevPath);
    }
}

static LRESULT CALLBACK ShutdownHookWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_QUERYENDSESSION:
        if (!g_PostSetupSynced) {
            ShutdownBlockReasonCreate(hwnd, L"Provisioning Raspberry Pi 5 UEFI boot partition...");
            SyncTargetEspVolumes();
            g_PostSetupSynced = TRUE;
            ShutdownBlockReasonDestroy(hwnd);
        }
        return TRUE;

    case WM_ENDSESSION:
        if (wParam && !g_PostSetupSynced) {
            SyncTargetEspVolumes();
            g_PostSetupSynced = TRUE;
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static void PumpPendingMessages(void) {
    MSG m;
    while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, PWSTR lpCmdLine, int nCmdShow) {
    (void)hPrevInstance;
    (void)lpCmdLine;
    (void)nCmdShow;

    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX);
    PreventWinPeDisplaySleep();

    if (!VerifyPi5EepromRequirement()) {
        return 1;
    }

    SetProcessShutdownParameters(0x3FF, 0);

    WNDCLASSW hookWc;
    ZeroMemory(&hookWc, sizeof(hookWc));
    hookWc.lpfnWndProc   = ShutdownHookWndProc;
    hookWc.hInstance     = hInstance;
    hookWc.lpszClassName = L"RasPutWinShutdownHookWnd";
    RegisterClassW(&hookWc);

    HWND hHookWnd = CreateWindowExW(
        0,
        L"RasPutWinShutdownHookWnd",
        L"RasPutWin Setup Monitor",
        WS_OVERLAPPEDWINDOW,
        0, 0, 0, 0,
        NULL, NULL, hInstance, NULL
    );

    /*
     * Launch WinPE's standard desktop backdrop host asynchronously (outside the
     * Setup job object so it never blocks post-Setup ESP provisioning) just like
     * stock winpeshl.exe does on x86_64 Windows 11 26H2 install media.
     */
    LPCWSTR wallpaperExe = L"X:\\Windows\\System32\\WallpaperHost.exe";
    if (PathExists(wallpaperExe)) {
        WCHAR wpCmd[128];
        STARTUPINFOW wpSi;
        PROCESS_INFORMATION wpPi;
        ZeroMemory(&wpSi, sizeof(wpSi));
        wpSi.cb = sizeof(wpSi);
        ZeroMemory(&wpPi, sizeof(wpPi));
        swprintf_s(wpCmd, _countof(wpCmd), L"\"%ls\"", wallpaperExe);
        if (CreateProcessW(wallpaperExe, wpCmd, NULL, NULL, FALSE, 0, NULL, L"X:\\Windows\\System32", &wpSi, &wpPi)) {
            CloseHandle(wpPi.hThread);
            CloseHandle(wpPi.hProcess);
        }
    }

    /*
     * Prefer X:\setup.exe (Modern Windows 11 26H2 Setup bootstrapper -> SetupPrep.exe
     * -> SetupHost.exe, which also exposes "Previous version of Setup" in the bottom-left)
     * for full x86_64 Retail ISO visual parity, falling back to X:\sources\setup.exe only
     * if X:\setup.exe is absent.
     */
    LPCWSTR setupExe = L"X:\\setup.exe";
    LPCWSTR workDir  = L"X:\\";
    if (!PathExists(setupExe)) {
        setupExe = L"X:\\sources\\setup.exe";
        workDir  = L"X:\\sources";
    }

    /*
     * Pass /noreboot so Windows Setup suppresses only the Stage-1 WinPE reboot
     * and exits cleanly back to rasputwin_pe_launcher.exe instead of calling
     * NtShutdownSystem before SyncTargetEspVolumes() can configure testsigning
     * and stage RPI_EFI.fd on the newly created target ESP.
     */
    WCHAR cmdLine[160];
    swprintf_s(cmdLine, _countof(cmdLine), L"\"%ls\" /noreboot", setupExe);

    HANDLE hJob = CreateJobObjectW(NULL, NULL);

    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    ZeroMemory(&pi, sizeof(pi));

    if (!CreateProcessW(setupExe, cmdLine, NULL, NULL, FALSE, CREATE_SUSPENDED, NULL, workDir, &si, &pi)) {
        if (hJob) {
            CloseHandle(hJob);
        }
        if (hHookWnd) {
            DestroyWindow(hHookWnd);
        }
        return 1;
    }

    if (hJob) {
        AssignProcessToJobObject(hJob, pi.hProcess);
    }
    ResumeThread(pi.hThread);

    for (;;) {
        DWORD waitRes = MsgWaitForMultipleObjects(1, &pi.hProcess, FALSE, 30000, QS_ALLINPUT);
        if (waitRes == WAIT_OBJECT_0) {
            break;
        }
        if (waitRes == WAIT_OBJECT_0 + 1) {
            PumpPendingMessages();
        } else if (waitRes == WAIT_TIMEOUT) {
            SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED | ES_DISPLAY_REQUIRED);
        } else {
            break;
        }
    }

    /* Wait for any child setup processes (SetupPrep.exe / SetupHost.exe / bfsvc.exe) to exit */
    if (hJob) {
        DWORD keepAwakeTicks = 0;
        for (;;) {
            JOBOBJECT_BASIC_ACCOUNTING_INFORMATION acct;
            ZeroMemory(&acct, sizeof(acct));
            if (!QueryInformationJobObject(hJob, JobObjectBasicAccountingInformation, &acct, sizeof(acct), NULL) ||
                acct.ActiveProcesses == 0)
            {
                break;
            }
            PumpPendingMessages();
            Sleep(200);
            if (++keepAwakeTicks >= 150U) {
                keepAwakeTicks = 0;
                SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED | ES_DISPLAY_REQUIRED);
            }
        }
        CloseHandle(hJob);
    }

    if (!g_PostSetupSynced) {
        SyncTargetEspVolumes();
        g_PostSetupSynced = TRUE;
    }

    if (hHookWnd) {
        DestroyWindow(hHookWnd);
    }

    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 0;
}
