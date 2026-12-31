/*
 * RasPutWin - Live Silicon Hardware & Driver Verification Utility (rasputwin_diag.exe)
 * Queries BCM2712 SoC, RP1 Southbridge, VideoCore VII WDDM 2.7 GPU, Dual-HDMI Audio,
 * PCIe NVMe, Active Thermal Fan PWM, 40-Pin WinRT RHPX / Serial / SPB Buses, Wireless,
 * and EL3 fTPM 2.0 live on Raspberry Pi 5 (Windows 11 ARM64).
 *
 * Copyright (c) 2026, RasPutWin Project.
 * SPDX-License-Identifier: BSD-2-Clause-Patent
 */
#define WIN32_LEAN_AND_MEAN
#define WIN32_NO_STATUS
#include <windows.h>
#undef WIN32_NO_STATUS
#include <ntstatus.h>
typedef LONG NTSTATUS;
#include <winioctl.h>
#include <ntddscsi.h>
#include <cfgmgr32.h>
#include <d3dkmthk.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "rasputwin_hw.h"
#include "brcmnvme_ioctl.h"
#include "vc7_abi.h"
#include "vc7_escape.h"

#ifndef NT_SUCCESS
#define NT_SUCCESS(Status) (((NTSTATUS)(Status)) >= 0)
#endif

#define RASPUTWIN_DIAG_VERSION "1.0.1"

/* TBS TPM Device Info (tbs.dll!Tbsi_GetDeviceInfo) */
typedef struct _RASPUTWIN_TPM_DEVICE_INFO {
    UINT32 structVersion;
    UINT32 tpmVersion;
    UINT32 tpmInterfaceType;
    UINT32 tpmImpRevision;
} RASPUTWIN_TPM_DEVICE_INFO;

typedef UINT32 (WINAPI *PFN_Tbsi_GetDeviceInfo)(UINT32 Size, PVOID Info);

static BOOL EnablePrivilegeByName(LPCWSTR privName)
{
    HANDLE hTok = NULL;
    TOKEN_PRIVILEGES tp;
    LUID luid;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &hTok)) {
        return FALSE;
    }
    if (!LookupPrivilegeValueW(NULL, privName, &luid)) {
        CloseHandle(hTok);
        return FALSE;
    }
    ZeroMemory(&tp, sizeof(tp));
    tp.PrivilegeCount           = 1;
    tp.Privileges[0].Luid       = luid;
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    AdjustTokenPrivileges(hTok, FALSE, &tp, sizeof(tp), NULL, NULL);
    DWORD err = GetLastError();
    CloseHandle(hTok);
    return (err == ERROR_SUCCESS);
}

static BOOL CheckDevNodeStarted(LPCWSTR instanceId, ULONG *outStatus, ULONG *outProblem)
{
    DEVINST devInst = 0;
    ULONG status = 0, problem = 0;
    if (outStatus) *outStatus = 0;
    if (outProblem) *outProblem = 0;

    CONFIGRET cr = CM_Locate_DevNodeW(&devInst, (DEVINSTID_W)instanceId, CM_LOCATE_DEVNODE_NORMAL);
    if (cr != CR_SUCCESS) {
        return FALSE;
    }
    cr = CM_Get_DevNode_Status(&status, &problem, devInst, 0);
    if (cr != CR_SUCCESS) {
        return FALSE;
    }
    if (outStatus) *outStatus = status;
    if (outProblem) *outProblem = problem;
    return ((status & DN_STARTED) != 0) && (problem == 0);
}

static int CheckRp1PwmThermalFan(void)
{
    DWORD bytes = 0;
    HANDLE h = CreateFileW(RP1_PWM_FAN_SYMLINK_USER, GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        printf("[FAIL] Open %ls failed (err=%lu)\n\n", RP1_PWM_FAN_SYMLINK_USER, GetLastError());
        return 1;
    }

    RP1_PWM_THERMAL_DIAG pwm;
    ZeroMemory(&pwm, sizeof(pwm));
    BOOL ok = DeviceIoControl(h, IOCTL_RP1_PWM_GET_THERMAL_DIAG, NULL, 0, &pwm, sizeof(pwm), &bytes, NULL);
    CloseHandle(h);

    if (!ok || pwm.Version < RP1_PWM_THERMAL_DIAG_VERSION) {
        printf("[FAIL] IOCTL_RP1_PWM_GET_THERMAL_DIAG failed (ok=%d ver=%lu err=%lu)\n\n",
               ok, pwm.Version, GetLastError());
        return 1;
    }

    printf("[PASS] rp1pwm.sys (ACPI\\RP1B0007 - PWM1 Active Thermal Fan Controller):\n");
    printf("       AVS Die Temp     : %.2f C (LastSample=%.2f C, Raw=0x%08lX, MboxCalls=%lu)\n",
           (double)pwm.LiveTempMilliC / 1000.0, (double)pwm.LastTempMilliC / 1000.0,
           pwm.AvsRaw, pwm.MboxSubmitCalls);
    printf("       Fan Control Loop : State=%lu, Duty=%lu%% (Range=%lu), Tach=%lu, Polls=%llu\n\n",
           pwm.CurrentState, pwm.CurrentDutyPercent, pwm.FanRange, pwm.LastTachRaw, pwm.PollCount);
    return 0;
}

static int CheckVc7Gpu(void)
{
    D3DKMT_ENUMADAPTERS2 ea;
    D3DKMT_ADAPTERINFO infos[16];
    ZeroMemory(&ea, sizeof(ea));
    ZeroMemory(&infos, sizeof(infos));
    ea.NumAdapters = 16;
    ea.pAdapters   = infos;

    NTSTATUS st = D3DKMTEnumAdapters2(&ea);
    if (!NT_SUCCESS(st) || ea.NumAdapters == 0) {
        printf("[FAIL] vc7km.sys: D3DKMTEnumAdapters2 failed (status=0x%08lX)\n\n", (unsigned long)st);
        return 1;
    }

    D3DKMT_HANDLE hVc7 = 0;
    VC7_UMD_ADAPTER_INFO umdInfo;
    BOOL haveUmdInfo = FALSE;
    VC7_WDDM2_ESCAPE_PACKET escPkt;
    NTSTATUS escSt = (NTSTATUS)0xC0000001L;
    ZeroMemory(&umdInfo, sizeof(umdInfo));
    ZeroMemory(&escPkt, sizeof(escPkt));

    EnablePrivilegeByName(L"SeLoadDriverPrivilege");

    for (ULONG i = 0; i < ea.NumAdapters; i++) {
        D3DKMT_QUERYADAPTERINFO qai;
        VC7_UMD_ADAPTER_INFO cand;
        ZeroMemory(&qai, sizeof(qai));
        ZeroMemory(&cand, sizeof(cand));
        qai.hAdapter              = infos[i].hAdapter;
        qai.Type                  = KMTQAITYPE_UMDRIVERPRIVATE;
        qai.pPrivateDriverData    = &cand;
        qai.PrivateDriverDataSize = sizeof(cand);

        if (hVc7 == 0 && NT_SUCCESS(D3DKMTQueryAdapterInfo(&qai)) && cand.Magic == VC7_UMD_INFO_MAGIC) {
            hVc7        = infos[i].hAdapter;
            umdInfo     = cand;
            haveUmdInfo = TRUE;
            continue;
        }

        /* Fallback for WddmMode=0 (KMDOD), where KMTQAITYPE_UMDRIVERPRIVATE returns STATUS_NOT_SUPPORTED */
        if (hVc7 == 0 && infos[i].hAdapter != 0) {
            VC7_WDDM2_ESCAPE_PACKET probe;
            D3DKMT_ESCAPE esc;
            ZeroMemory(&probe, sizeof(probe));
            ZeroMemory(&esc, sizeof(esc));
            probe.Base.Magic          = VC7_ESCAPE_MAGIC;
            probe.Base.Version        = VC7_ESCAPE_VERSION;
            probe.Base.Op             = Vc7EscapeQueryWddm2Telemetry;
            esc.hAdapter              = infos[i].hAdapter;
            esc.Type                  = D3DKMT_ESCAPE_DRIVERPRIVATE;
            esc.pPrivateDriverData    = &probe;
            esc.PrivateDriverDataSize = sizeof(probe);
            NTSTATUS pSt = D3DKMTEscape(&esc);
            if (NT_SUCCESS(pSt) && probe.Base.Magic == VC7_ESCAPE_MAGIC && probe.Base.HvsVersion != 0UL) {
                hVc7   = infos[i].hAdapter;
                escPkt = probe;
                escSt  = pSt;
                continue;
            }
        }

        if (infos[i].hAdapter != 0) {
            D3DKMT_CLOSEADAPTER ca;
            ca.hAdapter = infos[i].hAdapter;
            D3DKMTCloseAdapter(&ca);
        }
    }

    if (hVc7 == 0) {
        printf("[FAIL] vc7km.sys: VideoCore VII WDDM adapter not found in D3DKMTEnumAdapters2\n\n");
        return 1;
    }

    D3DKMT_UMDFILENAMEINFO umdFile;
    ZeroMemory(&umdFile, sizeof(umdFile));
    umdFile.Version = KMTUMDVERSION_DX11;
    D3DKMT_QUERYADAPTERINFO qUmd;
    ZeroMemory(&qUmd, sizeof(qUmd));
    qUmd.hAdapter              = hVc7;
    qUmd.Type                  = KMTQAITYPE_UMDRIVERNAME;
    qUmd.pPrivateDriverData    = &umdFile;
    qUmd.PrivateDriverDataSize = sizeof(umdFile);
    BOOL haveUmdName = haveUmdInfo && NT_SUCCESS(D3DKMTQueryAdapterInfo(&qUmd)) && (umdFile.UmdFileName[0] != L'\0');
    BOOL umdExists   = haveUmdName && (GetFileAttributesW(umdFile.UmdFileName) != INVALID_FILE_ATTRIBUTES);

    if (!NT_SUCCESS(escSt)) {
        ZeroMemory(&escPkt, sizeof(escPkt));
        escPkt.Base.Magic   = VC7_ESCAPE_MAGIC;
        escPkt.Base.Version = VC7_ESCAPE_VERSION;
        escPkt.Base.Op      = Vc7EscapeQueryWddm2Telemetry;

        D3DKMT_ESCAPE esc;
        ZeroMemory(&esc, sizeof(esc));
        esc.hAdapter              = hVc7;
        esc.Type                  = D3DKMT_ESCAPE_DRIVERPRIVATE;
        esc.pPrivateDriverData    = &escPkt;
        esc.PrivateDriverDataSize = sizeof(escPkt);
        escSt = D3DKMTEscape(&esc);
    }

    D3DKMT_CLOSEADAPTER ca;
    ca.hAdapter = hVc7;
    D3DKMTCloseAdapter(&ca);

    BOOL isFullWddm = haveUmdInfo ? (umdInfo.WddmMode == 1UL) : (NT_SUCCESS(escSt) && escPkt.FullWddmActive != 0UL);
    int fail = 0;
    if (isFullWddm && !umdExists) {
        fail = 1;
    }
    if (NT_SUCCESS(escSt) && escPkt.MmuFaultCount != 0) {
        fail = 1;
    }

    ULONG bld = haveUmdInfo ? umdInfo.DriverBuildNumber : 0UL;
    ULONG hvsVer = haveUmdInfo ? umdInfo.HvsVersion : (NT_SUCCESS(escSt) ? escPkt.Base.HvsVersion : 0UL);
    const char *stepStr = (NT_SUCCESS(escSt) && escPkt.Base.IsSteppingD0 != 0UL) ? "D0" : "C0/C1";

    printf("[%s] vc7km.sys%s (ACPI\\BRCM2720 - VideoCore VII %s):\n",
           fail ? "FAIL" : "PASS",
           isFullWddm ? " + vc7umd11.dll" : "",
           isFullWddm ? "WDDM 2.7 GPU" : "KMDOD Display-Only");
    if (haveUmdInfo) {
        printf("       WDDM Mode / Build: %s (Build %lu.%lu.%lu.%lu, HVS=0x%02lX [%s], V3D=%lu MHz, HSM=%lu MHz)\n",
               isFullWddm ? "Full WDDM 2.7" : "KMDOD (WddmMode=0)",
               (bld >> 24) & 0xFFUL, (bld >> 16) & 0xFFUL, (bld >> 8) & 0xFFUL, bld & 0xFFUL,
               hvsVer, stepStr, umdInfo.V3dClockHz / 1000000UL,
               NT_SUCCESS(escSt) ? (escPkt.HsmClockHz / 1000000UL) : 0UL);
        printf("       GPU Memory / UMD : Seg1=%llu MB (PA=0x%010llX), Seg2=%llu MB | DX11 UMD=%s\n",
               umdInfo.LocalVramBytes / (1024ULL * 1024ULL),
               NT_SUCCESS(escSt) ? escPkt.LocalVramPhys : 0ULL,
               umdInfo.SysApertureBytes / (1024ULL * 1024ULL),
               umdExists ? "PRESENT" : "MISSING");
    } else {
        printf("       WDDM Mode / Build: KMDOD (WddmMode=0, HVS=0x%02lX [%s], HSM=%lu MHz, TFU=%s)\n",
               hvsVer, stepStr,
               NT_SUCCESS(escSt) ? (escPkt.HsmClockHz / 1000000UL) : 0UL,
               (NT_SUCCESS(escSt) && escPkt.Base.TfuReady != 0UL) ? "READY" : "OFF");
    }
    if (NT_SUCCESS(escSt)) {
        printf("       Display Targets  : HDMI0=%s (%lux%lu@%luHz) | HDMI1=%s (%lux%lu@%luHz)\n",
               escPkt.Base.Targets[0].Connected ? "Connected" : "Disconnected",
               escPkt.Base.Targets[0].ActiveW, escPkt.Base.Targets[0].ActiveH, escPkt.Base.Targets[0].ActiveHz,
               escPkt.Base.Targets[1].Connected ? "Connected" : "Disconnected",
               escPkt.Base.Targets[1].ActiveW, escPkt.Base.Targets[1].ActiveH, escPkt.Base.Targets[1].ActiveHz);
        for (ULONG t = 0; t < 2; t++) {
            const VC7_TARGET_TELEMETRY *tt = &escPkt.Base.Targets[t];
            const UCHAR *h = escPkt.TargetEdidHdr[t];
            printf("       HDMI%lu EDID / DDC : HasEdid=%s (%lu B, Sink=%s) | St=0x%08lX Stage=%lu IIC=0x%02lX Retries=%lu Hdr=%02X%02X%02X%02X%02X%02X%02X%02X\n",
                   t,
                   tt->HasEdid ? "YES" : "NO",
                   tt->EdidSize,
                   tt->IsHdmiSink ? "HDMI" : "DVI",
                   escPkt.TargetEdidStatus[t],
                   escPkt.TargetEdidStage[t],
                   escPkt.TargetDdcIic[t],
                   escPkt.TargetEdidRetries[t],
                   h[0], h[1], h[2], h[3], h[4], h[5], h[6], h[7]);
            if (tt->Connected) {
                ULONG pw = (escPkt.PrimaryWH[t] >> 16) & 0xFFFFUL;
                ULONG ph = escPkt.PrimaryWH[t] & 0xFFFFUL;
                printf("       HDMI%lu Pipe Regs  : HVS_ST=0x%08lX PV_V=0x%08lX Frames=%lu PClk=%lu Hz | Primary=0x%010llX (%lux%lu) Cur=%u\n",
                       t, tt->HvsDispStatus, tt->PvVControl, tt->HdFrameCount, tt->PixelClockHz,
                       escPkt.PrimaryPhys[t], pw, ph, (unsigned)((escPkt.CursorVisibleMask >> t) & 1UL));
            }
        }
        printf("       V3D / TFU Silicon: Core0=0x%08lX/0x%08lX Hub1=0x%08lX | TFU=%s SelfTest=%s (Stage=%lu SMS=0x%08lX MMU=0x%08lX Int=0x%08lX)\n",
               escPkt.V3dCore0Ident0, escPkt.V3dCore0Ident1, escPkt.Base.TfuDiagHubIdent1,
               escPkt.Base.TfuReady ? "READY" : "OFF",
               escPkt.Base.TfuSelfTestPassed ? "PASS" : "FAIL",
               escPkt.Base.TfuDiagStage, escPkt.Base.TfuDiagSmsRee,
               escPkt.Base.TfuDiagMmuCtl, escPkt.Base.TfuDiagIntSts);
        {
            ULONG vaBits = 30UL + ((escPkt.V3dMmuDebugInfo >> 4) & 0xFUL);
            ULONG paBits = 30UL + ((escPkt.V3dMmuDebugInfo >> 8) & 0xFUL);
            ULONG rev    = (escPkt.V3dHubIdent3 >> 8) & 0xFFUL;
            ULONG crev   = (escPkt.V3dHubIdent3 >> 16) & 0xFFUL;
            printf("       V3D Hub / MMU Cfg: Hub2=0x%08lX Hub3=0x%08lX (rev=%lu compat=%lu) UIF=0x%08lX MmuDbg=0x%08lX (VA=%lub PA=%lub)\n",
                   escPkt.V3dHubIdent2, escPkt.V3dHubIdent3, rev, crev,
                   escPkt.V3dHubUifCfg, escPkt.V3dMmuDebugInfo, vaBits, paBits);
        }
        printf("       V3D Node 0 Health: CL=%llu CSD=%llu TFU=%llu Flips=%lu Fence=%lu/%lu MmuFaults=%llu (Vio=0x%08lX) TDRs=%lu (MaxISR=%luus MaxDPC=%luus)\n",
               escPkt.Node0ClJobs, escPkt.Node0CsdJobs, escPkt.Node0TfuJobs,
               escPkt.PrimaryFlips, escPkt.Node0SubmittedFence, escPkt.Node0CompletedFence,
               escPkt.MmuFaultCount, escPkt.LastMmuVioAddr, escPkt.Node0TdrResetCount,
               escPkt.Base.MaxIsrTimeUs, escPkt.Base.MaxDpcTimeUs);
        if (escPkt.MmuFaultCount != 0) {
            static const char *const kAxiClients[8] = {
                "L2T", "PTB", "PSE", "TLB", "CLE", "TFU", "MMU", "GMP"
            };
            static const char *const kStages[6] = {
                "IDLE", "TFU", "BCL", "RCL", "CSD", "HANG"
            };
            ULONG vaBits = 30UL + ((escPkt.V3dMmuDebugInfo >> 4) & 0xFUL);
            ULONG vaShift = (vaBits > 32UL && vaBits <= 48UL) ? (vaBits - 32UL) : 0UL;
            ULONGLONG va1 = ((ULONGLONG)escPkt.FirstMmuFaultVioAddr) << vaShift;
            ULONGLONG va2 = ((ULONGLONG)escPkt.LastMmuVioAddr) << vaShift;
            ULONG c1 = (escPkt.FirstMmuFaultVioId >> 5) & 0x7UL;
            ULONG c2 = (escPkt.LastMmuFaultVioId >> 5) & 0x7UL;
            const char *s1 = (escPkt.FirstMmuFaultStage < 6UL) ? kStages[escPkt.FirstMmuFaultStage] : "?";
            const char *s2 = (escPkt.LastMmuFaultStage < 6UL) ? kStages[escPkt.LastMmuFaultStage] : "?";
            printf("       MMU Fault (First): HubSts=0x%02lX Client=%s(id=0x%02lX) Stage=%s VA=0x%09llX(raw=0x%08lX) MmuCtl=0x%08lX Gmp=0x%08lX/0x%08lX HwPte=0x%08lX ShPte=0x%08lX\n",
                   escPkt.FirstMmuFaultHubSts, kAxiClients[c1], escPkt.FirstMmuFaultVioId, s1,
                   va1, escPkt.FirstMmuFaultVioAddr, escPkt.FirstMmuFaultMmuCtl,
                   escPkt.FirstMmuFaultGmpSts, escPkt.FirstMmuFaultGmpVioAddr,
                   escPkt.FirstMmuFaultHwPte, escPkt.FirstMmuFaultShadowPte);
            printf("       MMU Fault (Last) : HubSts=0x%02lX Client=%s(id=0x%02lX) Stage=%s VA=0x%09llX(raw=0x%08lX) MmuCtl=0x%08lX Gmp=0x%08lX/0x%08lX HwPte=0x%08lX ShPte=0x%08lX\n",
                   escPkt.LastMmuFaultHubSts, kAxiClients[c2], escPkt.LastMmuFaultVioId, s2,
                   va2, escPkt.LastMmuVioAddr, escPkt.LastMmuFaultMmuCtl,
                   escPkt.LastMmuFaultGmpSts, escPkt.LastMmuFaultGmpVioAddr,
                   escPkt.LastMmuFaultHwPte, escPkt.LastMmuFaultShadowPte);
        }
        printf("\n");
    } else {
        printf("       KMD Escape Stats : Skipped (status=0x%08lX; run as Administrator for live V3D/ISR telemetry)\n\n",
               (unsigned long)escSt);
    }

    return fail;
}

static int CheckVc7HdmiAudio(void)
{
    ULONG st0 = 0, prob0 = 0;
    ULONG st1 = 0, prob1 = 0;
    BOOL h0Ok = CheckDevNodeStarted(L"ACPI\\BRCM271D\\0", &st0, &prob0);
    BOOL h1Ok = CheckDevNodeStarted(L"ACPI\\BRCM271D\\1", &st1, &prob1);

    ULONG activeSinks = 0;
    WCHAR sinkSummary[384] = L"";
    ULONG cchList = 0;

    if (CM_Get_Device_ID_List_SizeW(&cchList, L"SWD\\MMDEVAPI", CM_GETIDLIST_FILTER_ENUMERATOR) == CR_SUCCESS &&
        cchList > 1)
    {
        WCHAR *idList = (WCHAR *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (SIZE_T)cchList * sizeof(WCHAR));
        if (idList != NULL) {
            if (CM_Get_Device_ID_ListW(L"SWD\\MMDEVAPI", idList, cchList, CM_GETIDLIST_FILTER_ENUMERATOR) == CR_SUCCESS) {
                for (const WCHAR *id = idList; *id != L'\0'; id += wcslen(id) + 1) {
                    DEVINST devInst = 0;
                    ULONG epSt = 0, epProb = 0;
                    if (CM_Locate_DevNodeW(&devInst, (DEVINSTID_W)id, CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS) {
                        continue;
                    }
                    if (CM_Get_DevNode_Status(&epSt, &epProb, devInst, 0) != CR_SUCCESS ||
                        (epSt & DN_STARTED) == 0 || epProb != 0)
                    {
                        continue;
                    }

                    WCHAR friendly[160] = L"";
                    ULONG propType = 0;
                    ULONG cbFriendly = sizeof(friendly);
                    if (CM_Get_DevNode_Registry_PropertyW(devInst, CM_DRP_FRIENDLYNAME, &propType,
                                                          friendly, &cbFriendly, 0) == CR_SUCCESS &&
                        wcsstr(friendly, L"VideoCore VII") != NULL)
                    {
                        activeSinks++;
                        if (sinkSummary[0] != L'\0') {
                            wcscat_s(sinkSummary, _countof(sinkSummary), L"; ");
                        }
                        wcscat_s(sinkSummary, _countof(sinkSummary), friendly);
                    }
                }
            }
            HeapFree(GetProcessHeap(), 0, idList);
        }
    }

    int fail = (!h0Ok || !h1Ok) ? 1 : 0;
    printf("[%s] vc7aud.sys (ACPI\\BRCM271D - VideoCore VII PortCls WaveRT Dual-HDMI Audio):\n",
           fail ? "FAIL" : "PASS");
    printf("       WaveRT Controllers: HDMI0=%s (Problem=%lu) | HDMI1=%s (Problem=%lu)\n",
           h0Ok ? "STARTED" : "NOT READY", prob0,
           h1Ok ? "STARTED" : "NOT READY", prob1);
    printf("       Active Audio Sinks: %lu (%ls)\n\n",
           activeSinks,
           sinkSummary[0] ? sinkSummary : L"none connected / DVI mode");

    return fail;
}

static int CheckBrcmNvme(void)
{
    UCHAR buf[4096];
    BOOL foundAny = FALSE;
    BOOL deniedOnly = FALSE;

    for (ULONG port = 0; port < 8; port++) {
        WCHAR scsiPath[32];
        swprintf_s(scsiPath, _countof(scsiPath), L"\\\\.\\Scsi%lu:", port);
        HANDLE h = CreateFileW(scsiPath, GENERIC_READ | GENERIC_WRITE,
                               FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        if (h == INVALID_HANDLE_VALUE) {
            if (GetLastError() == ERROR_ACCESS_DENIED) {
                deniedOnly = TRUE;
            }
            continue;
        }

        ZeroMemory(buf, sizeof(buf));
        SRB_IO_CONTROL *hdr = (SRB_IO_CONTROL *)buf;
        hdr->HeaderLength = sizeof(SRB_IO_CONTROL);
        memcpy(hdr->Signature, BRCMNVME_DIAG_SIGNATURE, BRCMNVME_DIAG_SIGNATURE_LEN);
        hdr->Timeout     = 10;
        hdr->ControlCode = BRCMNVME_DIAG_OP_GET_TELEMETRY;
        hdr->ReturnCode  = 0xFFFFFFFFUL;
        hdr->Length      = (ULONG)(sizeof(buf) - sizeof(SRB_IO_CONTROL));

        DWORD bytesRet = 0;
        BOOL ok = DeviceIoControl(h, IOCTL_SCSI_MINIPORT, buf, sizeof(buf), buf, sizeof(buf), &bytesRet, NULL);
        CloseHandle(h);

        if (!ok || hdr->ReturnCode != BRCMNVME_DIAG_STATUS_OK) {
            continue;
        }

        const BRCMNVME_TELEMETRY_V1 *tel = (const BRCMNVME_TELEMETRY_V1 *)(buf + sizeof(SRB_IO_CONTROL));
        if (tel->Version < BRCMNVME_TELEMETRY_VERSION_1 || tel->Size < sizeof(BRCMNVME_TELEMETRY_V1)) {
            continue;
        }

        foundAny = TRUE;
        int fail = (tel->NvmeIoErrors != 0 || tel->SmartCritWarn != 0) ? 1 : 0;
        ULONG dv = tel->DriverVersion;
        printf("[%s] brcmnvme.sys (%ls - BCM2712 Non-Coherent PCIe NVMe StorPort):\n",
               fail ? "FAIL" : "PASS", scsiPath);
        printf("       Model / Version  : %s | Driver %lu.%lu.%lu.%lu (CachedBounce=%lu, QD=%lu, Slots=%lu)\n",
               tel->Model[0] ? tel->Model : "NVMe SSD",
               (dv >> 24) & 0xFFUL, (dv >> 16) & 0xFFUL, (dv >> 8) & 0xFFUL, dv & 0xFFUL,
               tel->CachedBounceEnabled, tel->IoQueueDepth, tel->MaxSlots);
        printf("       I/O & Health     : Reads=%llu Writes=%llu Flushes=%llu | Resets=%lu IoErr=%lu\n",
               tel->TotalReads, tel->TotalWrites, tel->TotalFlushes,
               tel->BusResetCount, tel->NvmeIoErrors);
        printf("       SMART & Latency  : Temp=%u C, Spare=%u%%, Used=%u%%, CritWarn=0x%02X | MaxISR=%luus MaxDPC=%luus\n\n",
               tel->TempCelsius, tel->AvailableSpare, tel->PercentageUsed, tel->SmartCritWarn,
               tel->MaxIsrUs, tel->MaxDpcUs);
        return fail;
    }

    if (!foundAny) {
        ULONG st = 0, prob = 0;
        if (deniedOnly) {
            printf("[INFO] brcmnvme.sys: Run as Administrator to query \\\\.\\ScsiN: NVMe miniport telemetry\n\n");
        } else if (!CheckDevNodeStarted(L"ACPI\\BRCM2714\\0", &st, &prob)) {
            printf("[INFO] brcmnvme.sys: No PCIe NVMe SSD populated (USB/SD boot configuration)\n\n");
        }
    }
    return 0;
}

static int CheckRp1HeaderAndSerialBuses(void)
{
    ULONG rhSt = 0, rhProb = 0;
    BOOL rhOk = CheckDevNodeStarted(L"ACPI\\MSFT8000\\1", &rhSt, &rhProb);

    ULONG i2cMask = 0;
    static const ULONG headerI2c[] = { 0, 1, 2, 3 };
    for (size_t i = 0; i < _countof(headerI2c); i++) {
        WCHAR path[32];
        swprintf_s(path, _countof(path), L"\\\\.\\Rp1I2c%lu", headerI2c[i]);
        HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        if (h != INVALID_HANDLE_VALUE) {
            RP1_I2C_INFO info = {0};
            DWORD br = 0;
            if (DeviceIoControl(h, IOCTL_RP1_I2C_GET_INFO, NULL, 0, &info, sizeof(info), &br, NULL) &&
                info.CompType == 0x44570140UL)
            {
                i2cMask |= (1UL << headerI2c[i]);
            }
            CloseHandle(h);
        }
    }

    ULONG spiMask = 0;
    static const ULONG headerSpi[] = { 0, 1, 2, 3, 5 };
    for (size_t i = 0; i < _countof(headerSpi); i++) {
        WCHAR path[32];
        swprintf_s(path, _countof(path), L"\\\\.\\Rp1Spi%lu", headerSpi[i]);
        HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        if (h != INVALID_HANDLE_VALUE) {
            RP1_SPI_INFO info = {0};
            DWORD br = 0;
            if (DeviceIoControl(h, IOCTL_RP1_SPI_GET_INFO, NULL, 0, &info, sizeof(info), &br, NULL) &&
                info.FifoDepth > 0)
            {
                spiMask |= (1UL << headerSpi[i]);
            }
            CloseHandle(h);
        }
    }

    ULONG uartCount = 0;
    WCHAR comSummary[160] = L"";
    HKEY hKey = NULL;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DEVICEMAP\\SERIALCOMM", 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        for (ULONG u = 0; u <= 4; u++) {
            WCHAR valName[32];
            WCHAR comPort[32] = L"";
            DWORD cb = sizeof(comPort);
            DWORD type = 0;
            swprintf_s(valName, _countof(valName), L"\\Device\\Rp1Uart%lu", u);
            if (RegQueryValueExW(hKey, valName, NULL, &type, (LPBYTE)comPort, &cb) == ERROR_SUCCESS &&
                type == REG_SZ && comPort[0] != L'\0')
            {
                uartCount++;
                if (comSummary[0] != L'\0') {
                    wcscat_s(comSummary, _countof(comSummary), L", ");
                }
                WCHAR item[32];
                swprintf_s(item, _countof(item), L"UART%lu=%ls", u, comPort);
                wcscat_s(comSummary, _countof(comSummary), item);
            }
        }
        RegCloseKey(hKey);
    }

    BOOL dbgUartOk = CheckDevNodeStarted(L"ACPI\\ARMH0011\\0", NULL, NULL);

    BOOL allI2c  = (i2cMask == 0x0FUL);
    BOOL allSpi  = (spiMask == ((1UL << 0) | (1UL << 1) | (1UL << 2) | (1UL << 3) | (1UL << 5)));
    BOOL allUart = (uartCount == 5UL);
    int fail     = (!rhOk || !allI2c || !allSpi || !allUart || !dbgUartOk) ? 1 : 0;

    printf("[%s] RP1 40-Pin Header & Serial/SPB Buses (rhproxy + rp1i2c + rp1spi + rp1uart):\n",
           fail ? "FAIL" : "PASS");
    printf("       WinRT RHPX Node  : ACPI\\MSFT8000\\1=%s (Status=0x%08lX Problem=%lu) | Debug PL011=%s\n",
           rhOk ? "STARTED" : "NOT READY", rhSt, rhProb, dbgUartOk ? "STARTED" : "NOT READY");
    printf("       Header SPB Buses : I2C[0..3]=0x%02lX (%s), SPI[0,1,2,3,5]=0x%02lX (%s)\n",
           i2cMask, allI2c ? "4/4 OK" : "INCOMPLETE", spiMask, allSpi ? "5/5 OK" : "INCOMPLETE");
    printf("       Header UART COMs : %lu/5 (%ls)\n\n",
           uartCount, comSummary[0] ? comSummary : L"none");

    return fail;
}

static int CheckFtpm20(void)
{
    ULONG tpmSt = 0, tpmProb = 0;
    BOOL pnpOk = CheckDevNodeStarted(L"ACPI\\MSFT0101\\0", &tpmSt, &tpmProb) ||
                 CheckDevNodeStarted(L"ACPI\\MSFT0101\\1", &tpmSt, &tpmProb);

    RASPUTWIN_TPM_DEVICE_INFO info;
    ZeroMemory(&info, sizeof(info));
    UINT32 tbsRc = 0xFFFFFFFFU;

    HMODULE hTbs = LoadLibraryExW(L"tbs.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (hTbs != NULL) {
        PFN_Tbsi_GetDeviceInfo pfn = (PFN_Tbsi_GetDeviceInfo)(void *)GetProcAddress(hTbs, "Tbsi_GetDeviceInfo");
        if (pfn != NULL) {
            tbsRc = pfn(sizeof(info), &info);
        }
        FreeLibrary(hTbs);
    }

    BOOL tbsOk = (tbsRc == 0U && info.tpmVersion == 2U);
    int fail   = (!pnpOk || !tbsOk) ? 1 : 0;

    printf("[%s] EL3 Firmware TPM 2.0 (ACPI\\MSFT0101 -> TF-A SMC/FFA fTPM):\n",
           fail ? "FAIL" : "PASS");
    printf("       PnP / TBS State  : DevNode=%s (Problem=%lu), TBS=%s (TPM v%u.0, IfType=%u, Rev=%u)\n\n",
           pnpOk ? "STARTED" : "NOT READY", tpmProb,
           (tbsRc == 0U) ? "READY" : "ERROR", info.tpmVersion, info.tpmInterfaceType, info.tpmImpRevision);

    return fail;
}

int main(void)
{
    HANDLE h;
    DWORD bytes = 0;
    int failures = 0;

    printf("================================================================\n");
    printf(" RasPutWin Live Silicon Verification (Windows 11 ARM64)\n");
    printf("================================================================\n\n");

    /* 1. Test BCM2712 VideoCore VII Property Mailbox (\\.\Bcm2712Mbox) */
    h = CreateFileW(BCM2712_MBOX_SYMLINK_USER, GENERIC_READ | GENERIC_WRITE,
                    FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        printf("[FAIL] Open %ls failed (err=%lu)\n", BCM2712_MBOX_SYMLINK_USER, GetLastError());
        failures++;
    } else {
        BCM2712_MBOX_SUMMARY mbox = {0};
        if (DeviceIoControl(h, IOCTL_BCM2712_MBOX_GET_INFO, NULL, 0, &mbox, sizeof(mbox), &bytes, NULL)) {
            printf("[PASS] bcm2712mbox.sys (ACPI\\BRCM2835):\n");
            printf("       VPU Firmware Rev : 0x%08lX\n", mbox.FirmwareRevision);
            printf("       Board Revision   : 0x%06lX (Model 0x%lX)\n", mbox.BoardRevision, mbox.BoardModel);
            printf("       Board Serial     : 0x%016llX\n", mbox.BoardSerial);
            printf("       ARM Clock        : %lu MHz (Max %lu MHz)\n", mbox.ArmClockHz / 1000000UL, mbox.ArmMaxClockHz / 1000000UL);
            printf("       VPU Core Clock   : %lu MHz\n", mbox.CoreClockHz / 1000000UL);
            printf("       SoC Temperature  : %.2f C (%lu mC)\n", (double)mbox.SocTempMilliC / 1000.0, mbox.SocTempMilliC);
            printf("       Throttled Flags  : 0x%08lX\n\n", mbox.ThrottledFlags);
        } else {
            printf("[FAIL] IOCTL_BCM2712_MBOX_GET_INFO failed (err=%lu)\n\n", GetLastError());
            failures++;
        }
        CloseHandle(h);
    }

    /* 2. Test RP1 Southbridge System & Interrupt Controller (\\.\Rp1Core) */
    h = CreateFileW(RP1_CORE_SYMLINK_USER, GENERIC_READ,
                    FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        printf("[FAIL] Open %ls failed (err=%lu)\n", RP1_CORE_SYMLINK_USER, GetLastError());
        failures++;
    } else {
        RP1_CORE_INFO rp1 = {0};
        if (DeviceIoControl(h, IOCTL_RP1_CORE_GET_INFO, NULL, 0, &rp1, sizeof(rp1), &bytes, NULL)) {
            printf("[PASS] rp1core.sys (ACPI\\RP1B0000):\n");
            printf("       RP1 Chip ID      : 0x%08lX (Platform 0x%lX)\n", rp1.ChipId, rp1.Platform);
            printf("       BAR1 SYSINFO PA  : 0x%016llX\n", rp1.Bar1SysInfoPhys);
            printf("       Enabled IRQ Mask : 0x%016llX\n", rp1.EnabledIrqMask);
            printf("       Pending IRQ Mask : 0x%016llX\n", rp1.PendingIrqMask);
            printf("       Resets / Done    : 0x%08lX / 0x%08lX\n\n", rp1.ResetState, rp1.ResetDone);
        } else {
            printf("[FAIL] IOCTL_RP1_CORE_GET_INFO failed (err=%lu)\n\n", GetLastError());
            failures++;
        }
        CloseHandle(h);
    }

    /* 3. Test RP1 Clock & PLL Generator + Hardware Frequency Counter FC0 (\\.\Rp1Clk) */
    h = CreateFileW(RP1_CLK_SYMLINK_USER, GENERIC_READ,
                    FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        printf("[FAIL] Open %ls failed (err=%lu)\n", RP1_CLK_SYMLINK_USER, GetLastError());
        failures++;
    } else {
        RP1_CLK_SUMMARY clk = {0};
        if (DeviceIoControl(h, IOCTL_RP1_CLK_GET_SUMMARY, NULL, 0, &clk, sizeof(clk), &bytes, NULL)) {
            printf("[PASS] rp1clk.sys (ACPI\\RP1B0001):\n");
            printf("       XOSC Reference   : %lu Hz\n", clk.XoscHz);
            printf("       PLL_SYS_CORE     : %lu Hz\n", clk.PllSysCoreHz);
            printf("       PLL_SYS / PRI_PH : %lu Hz / %lu Hz\n", clk.PllSysHz, clk.PllSysPriPhHz);
            printf("       PLL_SYS_SEC      : %lu Hz\n", clk.PllSysSecHz);
            printf("       CLK_SYS          : %lu Hz (FC0 Silicon Measured: %lu kHz)\n", clk.ClkSysHz, clk.Fc0MeasuredClkSysKhz);
            printf("       CLK_ETH (RGMII)  : %lu Hz (FC0 Silicon Measured: %lu kHz)\n", clk.ClkEthHz, clk.Fc0MeasuredClkEthKhz);
            printf("       CLK_ETH_TSU      : %lu Hz\n", clk.ClkEthTsuHz);
            printf("       CLK_DMA / UART   : %lu Hz / %lu Hz\n\n", clk.ClkDmaHz, clk.ClkUartHz);
        } else {
            printf("[FAIL] IOCTL_RP1_CLK_GET_SUMMARY failed (err=%lu)\n\n", GetLastError());
            failures++;
        }
        CloseHandle(h);
    }

    /* 4. Test RP1 54-Pin GpioClx & Pinmux Controller (\\.\Rp1Gpio) */
    h = CreateFileW(RP1_GPIO_SYMLINK_USER, GENERIC_READ,
                    FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        printf("[FAIL] Open %ls failed (err=%lu)\n\n", RP1_GPIO_SYMLINK_USER, GetLastError());
        failures++;
    } else {
        RP1_GPIO_SUMMARY gpio = {0};
        if (DeviceIoControl(h, IOCTL_RP1_GPIO_GET_SUMMARY, NULL, 0, &gpio, sizeof(gpio), &bytes, NULL)) {
            printf("[PASS] rp1gpio.sys (ACPI\\RP1B0003 - GpioClx + Pinmux):\n");
            printf("       Total Pins       : %lu (54-bit RIO IN=0x%014llX OUT=0x%014llX OE=0x%014llX)\n",
                   gpio.TotalPins, gpio.RioInMask, gpio.RioOutMask, gpio.RioOeMask);
            printf("       GPIO 32 (ETH RST): CTRL=0x%08lX (FSEL=%lu) PAD=0x%08lX\n",
                   gpio.Gpio32Ctrl, gpio.Gpio32Ctrl & 0x1FUL, gpio.Gpio32Pad);
            printf("       GPIO 45 (FAN PWM): CTRL=0x%08lX (FSEL=%lu) PAD=0x%08lX\n\n",
                   gpio.Gpio45Ctrl, gpio.Gpio45Ctrl & 0x1FUL, gpio.Gpio45Pad);
        } else {
            printf("[FAIL] IOCTL_RP1_GPIO_GET_SUMMARY failed (err=%lu)\n\n", GetLastError());
            failures++;
        }
        CloseHandle(h);
    }

    /* 5. Test RP1 PWM1 Active Thermal Fan Controller (\\.\Rp1PwmFan) */
    failures += CheckRp1PwmThermalFan();

    /* 6. Test RP1 40-Pin Header & Serial/SPB Buses (MSFT8000 rhproxy, I2C, SPI, UART) */
    failures += CheckRp1HeaderAndSerialBuses();

    /* 7. Test VideoCore VII WDDM 2.7 Direct3D 11 GPU (vc7km.sys + vc7umd11.dll) */
    failures += CheckVc7Gpu();

    /* 8. Test VideoCore VII PortCls WaveRT Dual-HDMI Audio (vc7aud.sys) */
    failures += CheckVc7HdmiAudio();

    /* 9. Test BCM2712 Non-Coherent PCIe NVMe StorPort Miniport (brcmnvme.sys) */
    failures += CheckBrcmNvme();

    /* 9. Test RP1 Cadence GEM Gigabit Ethernet (\\.\Rp1Eth) if installed */
    h = CreateFileW(RP1_ETH_SYMLINK_USER, GENERIC_READ,
                    FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (h != INVALID_HANDLE_VALUE) {
        RP1_ETH_DIAG_EX ethEx = {0};
        RP1_ETH_DIAG eth = {0};
        BOOL haveEx = DeviceIoControl(h, IOCTL_RP1_ETH_GET_DIAG_EX, NULL, 0, &ethEx, sizeof(ethEx), &bytes, NULL);
        BOOL haveBase = haveEx ? TRUE : DeviceIoControl(h, IOCTL_RP1_ETH_GET_DIAG, NULL, 0, &eth, sizeof(eth), &bytes, NULL);
        const RP1_ETH_DIAG *ep = haveEx ? &ethEx.Base : &eth;
        if (haveBase) {
            printf("[PASS] rp1eth.sys (ACPI\\RP1B0002 - NetAdapterCx 2.1):\n");
            printf("       Cadence GEM MID  : 0x%08lX (DCFG1=0x%08lX DCFG6=0x%08lX)\n",
                   ep->ModuleId, ep->DesignCfg1, ep->DesignCfg6);
            printf("       Factory MAC Addr : %02X:%02X:%02X:%02X:%02X:%02X\n",
                   ep->MacAddress[0], ep->MacAddress[1], ep->MacAddress[2],
                   ep->MacAddress[3], ep->MacAddress[4], ep->MacAddress[5]);
            printf("       BCM54213PE PHY   : ID=0x%08lX (Addr=%lu, BMSR=0x%04lX)\n",
                   ep->PhyId, ep->PhyAddr, ep->Bmsr);
            printf("       Link State       : %s (%lu Mbps %s-Duplex)\n",
                   ep->LinkUp ? "UP" : "DOWN (Cable Unplugged)",
                   ep->SpeedMbps, ep->FullDuplex ? "Full" : "Half");
            printf("       Counters         : TX=%llu pkts (%llu B), RX=%llu pkts (%llu B), IRQs=%llu\n",
                   ep->TxPackets, ep->TxBytes, ep->RxPackets, ep->RxBytes, ep->IrqCount);
            if (haveEx) {
                printf("       GEM Regs         : NCR=0x%08lX NCFGR=0x%08lX RSR=0x%08lX TSR=0x%08lX IMR=0x%08lX\n",
                       ethEx.GemNcr, ethEx.GemNcfgr, ethEx.GemRsr, ethEx.GemTsr, ethEx.GemImr);
                printf("       DMA State        : RxTail=%lu (SlotLo=0x%08lX) TxH/T=%lu/%lu HwRst=%lu LastIsr=0x%08lX RxFull=%lu\n\n",
                       ethEx.RxTail, ethEx.RxSlotAddrLo, ethEx.TxHead, ethEx.TxTail,
                       ethEx.HwResetCount, ethEx.LastIsrFlags, ethEx.RxRingFullHits);
            } else {
                printf("\n");
            }
        } else {
            printf("[FAIL] IOCTL_RP1_ETH_GET_DIAG failed (err=%lu)\n\n", GetLastError());
            failures++;
        }
        CloseHandle(h);
    }

    /* 10. Test BCM2712 SoC GPIO & Pinmux (\\.\Bcm2712Gpio) if installed */
    h = CreateFileW(BCM2712_GPIO_SYMLINK_USER, GENERIC_READ,
                    FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (h != INVALID_HANDLE_VALUE) {
        BCM2712_GPIO_SUMMARY bgio = {0};
        if (DeviceIoControl(h, IOCTL_BCM2712_GPIO_GET_SUMMARY, NULL, 0, &bgio, sizeof(bgio), &bytes, NULL)) {
            printf("[PASS] bcm2712gpio.sys (ACPI\\BRCM2710 GIO0 + BRCM271A GIOA):\n");
            printf("       Silicon Stepping : %s (GIO PA=0x%010llX Pinctrl PA=0x%010llX)\n",
                   bgio.IsSteppingD0 ? "D0" : "C0/C1", bgio.GioPhysBase, bgio.PinctrlPhysBase);
            printf("       Bank0 DATA/IODIR : 0x%08lX / 0x%08lX (UART Mux=0x%08lX)\n",
                   bgio.Bank0Data, bgio.Bank0IoDir, bgio.UartMuxReg);
            printf("       Wireless Pins    : WL_ON (GPIO28)=%lu, BT_ON (GPIO29)=%lu\n\n",
                   bgio.WlOnLevel, bgio.BtOnLevel);
        } else {
            printf("[FAIL] IOCTL_BCM2712_GPIO_GET_SUMMARY failed (err=%lu)\n\n", GetLastError());
            failures++;
        }
        CloseHandle(h);
    }

    /* 11. Test BCM2712 Bluetooth 5.0 HCI Transport (\\.\Bcm2712Bth) if installed */
    h = CreateFileW(BCM2712_BTH_SYMLINK_USER, GENERIC_READ,
                    FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (h != INVALID_HANDLE_VALUE) {
        BCM2712_BTH_DIAG bth = {0};
        if (DeviceIoControl(h, IOCTL_BCM2712_BTH_GET_DIAG, NULL, 0, &bth, sizeof(bth), &bytes, NULL)) {
            printf("[PASS] bcm2712bth.sys (ACPI\\BRCM7271 -> CYW43455 Bluetooth 5.0):\n");
            printf("       PatchRAM Loaded  : %s (%lu HCD cmds @ %lu baud, BTHX v%lu)\n",
                   bth.FirmwareLoaded ? "YES" : "NO", bth.HcdCommandsSent, bth.OperationalBaud, bth.BthxVersion);
            printf("       Factory BD_ADDR  : %02X:%02X:%02X:%02X:%02X:%02X\n",
                   bth.BdAddr[0], bth.BdAddr[1], bth.BdAddr[2],
                   bth.BdAddr[3], bth.BdAddr[4], bth.BdAddr[5]);
            printf("       HCI / LMP Ver    : HCI=0x%02X (Rev 0x%04X), LMP=0x%02X (Subver 0x%04X)\n",
                   bth.HciVersion, bth.HciRevision, bth.LmpVersion, bth.LmpSubversion);
            printf("       H4 HCI Counters  : TX=%llu pkts (%llu B), RX Evt=%llu ACL=%llu (%llu B), IRQs=%llu, FrameErr=%llu\n\n",
                   bth.TxHciPackets, bth.TxBytes, bth.RxHciEvents, bth.RxHciAclPackets,
                   bth.RxBytes, bth.UartIrqCount, bth.RxFrameErrors);
            if (!bth.FirmwareLoaded) {
                failures++;
            }
        } else {
            printf("[FAIL] IOCTL_BCM2712_BTH_GET_DIAG failed (err=%lu)\n\n", GetLastError());
            failures++;
        }
        CloseHandle(h);
    }

    /* 12. Test CYW43455 802.11ac SDIO Backplane & Firmware Loader (\\.\BrcmFmacFn1) if installed */
    h = CreateFileW(BRCMFMAC_FN1_SYMLINK_USER, GENERIC_READ,
                    FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (h != INVALID_HANDLE_VALUE) {
        BRCMFMAC_SDIO_DIAG sdio = {0};
        if (DeviceIoControl(h, IOCTL_BRCMFMAC_SDIO_GET_DIAG, NULL, 0, &sdio, sizeof(sdio), &bytes, NULL)) {
            printf("[PASS] brcmfmac_sdio.sys (SD\\VID_02D0&PID_4345&FN_1 - CYW43455 Backplane):\n");
            printf("       Silicon Chip ID  : 0x%04lX Rev %lu (CC=0x%08lX SDIO=0x%08lX Rev %lu CR4=0x%08lX D11=0x%08lX)\n",
                   sdio.ChipId, sdio.ChipRev, sdio.ChipCommonBase, sdio.SdioCoreBase, sdio.SdioCoreRev,
                   sdio.ArmCr4Base, sdio.D11CoreBase);
            printf("       ARM CR4 TCM RAM  : Base=0x%08lX Size=%lu KB (FW=%lu B, NVRAM=%lu B, Loaded=%s)\n",
                   sdio.TcmRamBase, sdio.TcmRamSize / 1024UL, sdio.FirmwareBytes, sdio.NvramBytes,
                   sdio.FirmwareLoaded ? "YES" : "NO");
            printf("       Factory Wi-Fi MAC: %02X:%02X:%02X:%02X:%02X:%02X\n",
                   sdio.WifiMac[0], sdio.WifiMac[1], sdio.WifiMac[2],
                   sdio.WifiMac[3], sdio.WifiMac[4], sdio.WifiMac[5]);
            printf("       SDIO CCCR / CLK  : IOE=0x%02X IOR=0x%02X (F1Rdy=%u F2Rdy=%u) CLKCSR=0x%02X INTST=0x%08lX\n\n",
                   sdio.CccrIoEnable, sdio.CccrIoReady,
                   (sdio.CccrIoReady & 0x02U) ? 1U : 0U,
                   (sdio.CccrIoReady & 0x04U) ? 1U : 0U,
                   sdio.ChipClkCsr, sdio.SdioIntStatus);
            if (!sdio.FirmwareLoaded || sdio.ChipId != 0x4345UL) {
                failures++;
            }
        } else {
            printf("[FAIL] IOCTL_BRCMFMAC_SDIO_GET_DIAG failed (err=%lu)\n\n", GetLastError());
            failures++;
        }
        CloseHandle(h);
    }

    /* 13. Test CYW43455 802.11ac WifiCx 1.1 WLAN Adapter (\\.\BrcmFmacWifi) if installed */
    h = CreateFileW(BRCMFMAC_WIFI_SYMLINK_USER, GENERIC_READ,
                    FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (h != INVALID_HANDLE_VALUE) {
        BRCMFMAC_WIFI_DIAG wifi = {0};
        if (DeviceIoControl(h, IOCTL_BRCMFMAC_WIFI_GET_DIAG, NULL, 0, &wifi, sizeof(wifi), &bytes, NULL)) {
            printf("[PASS] brcmfmac.sys (SD\\VID_02D0&PID_4345&FN_2 - CYW43455 802.11ac WifiCx 1.1):\n");
            printf("       Dongle FW Ver    : %s\n", wifi.FirmwareVer[0] ? wifi.FirmwareVer : "(unknown)");
            printf("       CLM / Radio Up   : CLM=%s (%lu B), RadioUp=%s, SDPCM=v%lu (TxSeq=%lu/%lu RxSeq=%lu)\n",
                   wifi.ClmLoaded ? "YES" : "NO", wifi.ClmBytes, wifi.RadioUp ? "YES" : "NO",
                   wifi.SdpcmVersion, wifi.TxSeq, wifi.TxMax, wifi.RxSeq);
            printf("       WLAN MAC / State : %02X:%02X:%02X:%02X:%02X:%02X | Connected=%s (Ch=%lu RSSI=%ld dBm)\n",
                   wifi.MacAddress[0], wifi.MacAddress[1], wifi.MacAddress[2],
                   wifi.MacAddress[3], wifi.MacAddress[4], wifi.MacAddress[5],
                   wifi.Connected ? "YES" : "NO", wifi.ConnectedChannel, wifi.ConnectedRssi);
            printf("       Counters         : BCDC=%lu Evt=%lu Scans=%lu (LastBSS=%lu) WDI=%lu (Last=%lu) TX=%llu RX=%llu\n\n",
                   wifi.BcdcCtrlSent, wifi.RxEvents, wifi.ScanCount, wifi.LastScanBssCount,
                   wifi.WdiCommandsHandled, wifi.LastWdiMessageId, wifi.TxDataPackets, wifi.RxDataPackets);
            if (!wifi.RadioUp) {
                failures++;
            }
        } else {
            printf("[FAIL] IOCTL_BRCMFMAC_WIFI_GET_DIAG failed (err=%lu)\n\n", GetLastError());
            failures++;
        }
        CloseHandle(h);
    }

    /* 14. Test BCM2712 iproc-rng200 Hardware RNG (\\.\Bcm2712Rng) if installed */
    h = CreateFileW(BCM2712_RNG_SYMLINK_USER, GENERIC_READ,
                    FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (h != INVALID_HANDLE_VALUE) {
        BCM2712_RNG_DIAG rng = {0};
        UCHAR entropy[16] = {0};
        DWORD rndRead = 0;
        BOOL okDiag = DeviceIoControl(h, IOCTL_BCM2712_RNG_GET_DIAG, NULL, 0, &rng, sizeof(rng), &bytes, NULL);
        BOOL okRead = DeviceIoControl(h, IOCTL_BCM2712_RNG_READ, NULL, 0, entropy, sizeof(entropy), &rndRead, NULL);
        if (okDiag && okRead && rndRead == sizeof(entropy)) {
            printf("[PASS] bcm2712rng.sys (ACPI\\BRCM2718 - iproc-rng200):\n");
            printf("       CTRL / INT / FIFO: CTRL=0x%08lX INT=0x%08lX FIFO=%lu Resets=%lu\n",
                   rng.Ctrl, rng.IntStatus, rng.FifoCount, rng.WarmupResets);
            printf("       16-Byte Sample   : %02X%02X%02X%02X-%02X%02X%02X%02X-%02X%02X%02X%02X-%02X%02X%02X%02X (Total=%llu B)\n\n",
                   entropy[0], entropy[1], entropy[2], entropy[3],
                   entropy[4], entropy[5], entropy[6], entropy[7],
                   entropy[8], entropy[9], entropy[10], entropy[11],
                   entropy[12], entropy[13], entropy[14], entropy[15],
                   rng.BytesGenerated);
        } else {
            printf("[FAIL] BCM2712 RNG IOCTL failed (diag=%d read=%d err=%lu)\n\n", okDiag, okRead, GetLastError());
            failures++;
        }
        CloseHandle(h);
    }

    /* 15. Test BCM2712 Power Management & Watchdog (\\.\Bcm2712Pm) if installed */
    h = CreateFileW(BCM2712_PM_SYMLINK_USER, GENERIC_READ,
                    FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (h != INVALID_HANDLE_VALUE) {
        BCM2712_PM_INFO pm = {0};
        if (DeviceIoControl(h, IOCTL_BCM2712_PM_GET_INFO, NULL, 0, &pm, sizeof(pm), &bytes, NULL)) {
            printf("[PASS] bcm2712pm.sys (ACPI\\BRCM2719 - PM / Watchdog):\n");
            printf("       PM_RSTS / RSTC   : 0x%08lX / 0x%08lX (BootPart=%lu, WasWdog=%s)\n",
                   pm.Rsts, pm.Rstc, pm.BootPartition, pm.WasWatchdogReset ? "YES" : "NO");
            printf("       Watchdog State   : %s (Configured=%lu ms, Remaining=%lu ms)\n\n",
                   pm.WatchdogRunning ? "ARMED" : "DISARMED",
                   pm.ConfiguredTimeoutMs, pm.TimeoutMsRemaining);
        } else {
            printf("[FAIL] IOCTL_BCM2712_PM_GET_INFO failed (err=%lu)\n\n", GetLastError());
            failures++;
        }
        CloseHandle(h);
    }

    /* 16. Test RP1 5-Channel 12-Bit SAR ADC (\\.\Rp1Adc) if installed */
    h = CreateFileW(RP1_ADC_SYMLINK_USER, GENERIC_READ,
                    FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (h != INVALID_HANDLE_VALUE) {
        RP1_ADC_SUMMARY adc = {0};
        if (DeviceIoControl(h, IOCTL_RP1_ADC_GET_SUMMARY, NULL, 0, &adc, sizeof(adc), &bytes, NULL)) {
            printf("[PASS] rp1adc.sys (ACPI\\RP1B000A - RP1 12-bit SAR ADC):\n");
            printf("       CS / DIV / CLK   : CS=0x%08lX DIV=0x%08lX ClkEn=%lu Errors=%lu\n",
                   adc.CsReg, adc.DivReg, adc.ClockEnabled, adc.ConversionErrors);
            printf("       AIN0..3 (mV)     : %u, %u, %u, %u mV | RP1 Die Temp=%.2f C (%ld mC)\n\n",
                   adc.ChannelMv[0], adc.ChannelMv[1], adc.ChannelMv[2], adc.ChannelMv[3],
                   (double)adc.TempMilliC / 1000.0, adc.TempMilliC);
        } else {
            printf("[FAIL] IOCTL_RP1_ADC_GET_SUMMARY failed (err=%lu)\n\n", GetLastError());
            failures++;
        }
        CloseHandle(h);
    }

    /* 17. Test EL3 Firmware TPM 2.0 (ACPI\MSFT0101) */
    failures += CheckFtpm20();

    printf("================================================================\n");
    printf(" Overall Result: %s (%d failures)\n", (failures == 0) ? "ALL DRIVERS PASS" : "FAILED", failures);
    printf("================================================================\n");
    return (failures == 0) ? 0 : 1;
}
