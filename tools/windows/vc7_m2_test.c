/*
 * RasPutWin - Milestone 2.1 WDDM 2.7 Verification Suite (vc7_m2_test.c)
 *
 * Exercises vc7km.sys Full WDDM 2.7 (HwSchMode = 0) strictly through official
 * Windows D3DKMT kernel thunks (d3dkmthk.h / gdi32.lib):
 *   - telemetry      : Query WDDM 2.7 + Display + Node 0 counters via Escape
 *   - query-caps     : Verify WDDM 2.7 driver version & V3D 7.1.6 UMD adapter info
 *   - test-mmu-tfu   : 31-bit GpuMmu + Node 0 TFU DMA + Monitored Fence +
 *                      _CCA=0 Tier-3 MmCached (DC IVAC) vs Tier-1 WC readback benchmark
 *   - test-cl-outomem: Real V3D 7.1 CLE (BCL+RCL) submission on Node 0
 *   - test-fuzz      : Hostile KMD single-fetch / bounds / PTE / Escape fuzz harness
 *   - test-tdr <N>   : N consecutive Node 0 per-engine TDR fault-injection recoveries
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
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <intrin.h>
#include <d3dkmthk.h>

#include "vc7_escape.h"
#include "vc7_drm_cmd.h"
#include "vc7v3d.h"
#include "vc7_test_shaders_gen.h"

#ifndef NT_SUCCESS
#define NT_SUCCESS(Status) (((NTSTATUS)(Status)) >= 0)
#endif

static double
QpcToMs(LARGE_INTEGER t0, LARGE_INTEGER t1, LARGE_INTEGER freq)
{
    return (double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)freq.QuadPart;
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
    AdjustTokenPrivileges(hTok, FALSE, &tp, sizeof(tp), NULL, NULL);
    CloseHandle(hTok);
    return (GetLastError() == ERROR_SUCCESS);
}

static BOOL
OpenVc7Adapter(_Out_ D3DKMT_HANDLE *OutAdapter, _Out_opt_ LUID *OutLuid)
{
    D3DKMT_ENUMADAPTERS2 ea;
    D3DKMT_ADAPTERINFO infos[16];
    NTSTATUS st;

    *OutAdapter = 0;
    if (OutLuid != NULL) {
        ZeroMemory(OutLuid, sizeof(*OutLuid));
    }

    ZeroMemory(&ea, sizeof(ea));
    ZeroMemory(infos, sizeof(infos));
    ea.NumAdapters = 16;
    ea.pAdapters   = infos;

    st = D3DKMTEnumAdapters2(&ea);
    if (!NT_SUCCESS(st) || ea.NumAdapters == 0) {
        fprintf(stderr, "D3DKMTEnumAdapters2 failed: 0x%08lX\n", (unsigned long)st);
        return FALSE;
    }

    for (ULONG i = 0; i < ea.NumAdapters; i++) {
        D3DKMT_QUERYADAPTERINFO qai;
        VC7_UMD_ADAPTER_INFO umdInfo;
        ZeroMemory(&qai, sizeof(qai));
        ZeroMemory(&umdInfo, sizeof(umdInfo));
        qai.hAdapter              = infos[i].hAdapter;
        qai.Type                  = KMTQAITYPE_UMDRIVERPRIVATE;
        qai.pPrivateDriverData    = &umdInfo;
        qai.PrivateDriverDataSize = sizeof(umdInfo);

        if (NT_SUCCESS(D3DKMTQueryAdapterInfo(&qai)) && umdInfo.Magic == VC7_UMD_INFO_MAGIC) {
            *OutAdapter = infos[i].hAdapter;
            if (OutLuid != NULL) {
                *OutLuid = infos[i].AdapterLuid;
            }
            for (ULONG j = 0; j < ea.NumAdapters; j++) {
                if (j != i && infos[j].hAdapter != 0) {
                    D3DKMT_CLOSEADAPTER ca;
                    ca.hAdapter = infos[j].hAdapter;
                    D3DKMTCloseAdapter(&ca);
                }
            }
            return TRUE;
        }
    }

    /* Fallback: match via Escape on first physical adapter (for WddmMode=0 telemetry checks) */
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
            if (OutLuid != NULL) {
                *OutLuid = infos[i].AdapterLuid;
            }
            for (ULONG j = 0; j < ea.NumAdapters; j++) {
                if (j != i && infos[j].hAdapter != 0) {
                    D3DKMT_CLOSEADAPTER ca;
                    ca.hAdapter = infos[j].hAdapter;
                    D3DKMTCloseAdapter(&ca);
                }
            }
            return TRUE;
        }
    }

    for (ULONG j = 0; j < ea.NumAdapters; j++) {
        if (infos[j].hAdapter != 0) {
            D3DKMT_CLOSEADAPTER ca;
            ca.hAdapter = infos[j].hAdapter;
            D3DKMTCloseAdapter(&ca);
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
        D3DKMTCloseAdapter(&ca);
    }
}

static BOOL
QueryWddm2Telemetry(D3DKMT_HANDLE hAdapter, VC7_WDDM2_ESCAPE_PACKET *OutW2)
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

typedef struct _VC7_TEST_BO {
    D3DKMT_HANDLE hResource;
    D3DKMT_HANDLE hAlloc;
    UINT64        GpuVa;
    SIZE_T        SizeBytes;
    ULONG         Tier;
} VC7_TEST_BO;

static BOOL
WaitPagingFence(D3DKMT_HANDLE hDevice, D3DKMT_HANDLE hPagingSync, UINT64 FenceVal)
{
    D3DKMT_WAITFORSYNCHRONIZATIONOBJECTFROMCPU wt;
    HANDLE hEvt;
    NTSTATUS st;

    if (hPagingSync == 0 || FenceVal == 0) {
        return TRUE;
    }

    hEvt = CreateEventW(NULL, FALSE, FALSE, NULL);
    ZeroMemory(&wt, sizeof(wt));
    wt.hDevice           = hDevice;
    wt.ObjectCount       = 1;
    wt.ObjectHandleArray = &hPagingSync;
    wt.FenceValueArray   = &FenceVal;
    wt.hAsyncEvent       = hEvt;
    st = D3DKMTWaitForSynchronizationObjectFromCpu(&wt);
    if (NT_SUCCESS(st) && hEvt != NULL) {
        DWORD wr = WaitForSingleObject(hEvt, 5000);
        if (wr != WAIT_OBJECT_0) {
            st = STATUS_TIMEOUT;
        }
    }
    if (hEvt != NULL) {
        CloseHandle(hEvt);
    }
    return NT_SUCCESS(st);
}

static BOOL
CreateTestBoEx(
    D3DKMT_HANDLE hDevice,
    D3DKMT_HANDLE hPagingQueue,
    D3DKMT_HANDLE hPagingSync,
    SIZE_T SizeBytes,
    ULONG Tier,
    ULONG ExtraFlags,
    ULONG Width,
    ULONG Height,
    ULONG Pitch,
    VC7_TEST_BO *OutBo
)
{
    D3DKMT_CREATEALLOCATION ca;
    D3DDDI_ALLOCATIONINFO2 ai;
    VC7_ALLOC_PRIV priv;
    D3DDDI_MAKERESIDENT mr;
    D3DDDI_MAPGPUVIRTUALADDRESS map;
    NTSTATUS st;

    ZeroMemory(OutBo, sizeof(*OutBo));
    ZeroMemory(&ca, sizeof(ca));
    ZeroMemory(&ai, sizeof(ai));
    ZeroMemory(&priv, sizeof(priv));

    priv.Magic      = VC7_ALLOC_PRIV_MAGIC;
    priv.Version    = VC7_ALLOC_PRIV_VERSION;
    priv.Tier       = Tier;
    priv.Flags      = ExtraFlags | ((Tier == Vc7TierCachedReadback) ? VC7_ALLOC_FLAG_CPU_READBACK : 0);
    priv.SizeBytes  = SizeBytes;
    priv.Width      = Width;
    priv.Height     = Height;
    priv.PitchBytes = Pitch;
    priv.Format     = D3DDDIFMT_A8R8G8B8;

    ai.pPrivateDriverData    = &priv;
    ai.PrivateDriverDataSize = sizeof(priv);

    ca.hDevice          = hDevice;
    ca.NumAllocations   = 1;
    ca.pAllocationInfo2 = &ai;
    ca.Flags.StandardAllocation = 0;

    st = D3DKMTCreateAllocation2(&ca);
    if (!NT_SUCCESS(st)) {
        fprintf(stderr, "D3DKMTCreateAllocation2(tier=%lu, sz=%llu) failed: 0x%08lX\n",
                Tier, (unsigned long long)SizeBytes, (unsigned long)st);
        return FALSE;
    }

    OutBo->hResource = ca.hResource;
    OutBo->hAlloc    = ai.hAllocation;
    OutBo->SizeBytes = SizeBytes;
    OutBo->Tier      = Tier;

    ZeroMemory(&mr, sizeof(mr));
    mr.hPagingQueue   = hPagingQueue;
    mr.NumAllocations = 1;
    mr.AllocationList = &OutBo->hAlloc;
    st = D3DKMTMakeResident(&mr);
    if (!NT_SUCCESS(st) && st != STATUS_PENDING) {
        fprintf(stderr, "D3DKMTMakeResident failed: 0x%08lX\n", (unsigned long)st);
        return FALSE;
    }
    if (st == STATUS_PENDING && !WaitPagingFence(hDevice, hPagingSync, mr.PagingFenceValue)) {
        fprintf(stderr, "WaitPagingFence(MakeResident) timed out\n");
        return FALSE;
    }

    ZeroMemory(&map, sizeof(map));
    map.hPagingQueue        = hPagingQueue;
    map.BaseAddress         = 0;
    map.MinimumAddress      = VC7_USER_GPU_VA_MIN;
    map.MaximumAddress      = VC7_USER_GPU_VA_LIMIT;
    map.hAllocation         = OutBo->hAlloc;
    map.OffsetInPages       = 0;
    map.SizeInPages         = (SizeBytes + 4095ULL) / 4096ULL;
    map.Protection.Write    = 1;
    st = D3DKMTMapGpuVirtualAddress(&map);
    if (!NT_SUCCESS(st) && st != STATUS_PENDING) {
        fprintf(stderr, "D3DKMTMapGpuVirtualAddress failed: 0x%08lX\n", (unsigned long)st);
        return FALSE;
    }
    if (st == STATUS_PENDING && !WaitPagingFence(hDevice, hPagingSync, map.PagingFenceValue)) {
        fprintf(stderr, "WaitPagingFence(MapGpuVa) timed out\n");
        return FALSE;
    }
    OutBo->GpuVa = map.VirtualAddress;
    return TRUE;
}

static BOOL
CreateTestBo(
    D3DKMT_HANDLE hDevice,
    D3DKMT_HANDLE hPagingQueue,
    D3DKMT_HANDLE hPagingSync,
    SIZE_T SizeBytes,
    ULONG Tier,
    ULONG Width,
    ULONG Height,
    ULONG Pitch,
    VC7_TEST_BO *OutBo
)
{
    return CreateTestBoEx(hDevice, hPagingQueue, hPagingSync, SizeBytes, Tier, 0, Width, Height, Pitch, OutBo);
}

static void
DestroyTestBo(D3DKMT_HANDLE hDevice, VC7_TEST_BO *Bo)
{
    if (Bo->hAlloc != 0) {
        D3DKMT_EVICT ev;
        D3DKMT_DESTROYALLOCATION2 da;
        ZeroMemory(&ev, sizeof(ev));
        ev.hDevice        = hDevice;
        ev.NumAllocations = 1;
        ev.AllocationList = &Bo->hAlloc;
        D3DKMTEvict(&ev);

        ZeroMemory(&da, sizeof(da));
        da.hDevice            = hDevice;
        da.hResource          = Bo->hResource;
        da.phAllocationList   = &Bo->hAlloc;
        da.AllocationCount    = 1;
        D3DKMTDestroyAllocation2(&da);
    }
    ZeroMemory(Bo, sizeof(*Bo));
}

static BOOL
LockTestBo(D3DKMT_HANDLE hDevice, VC7_TEST_BO *Bo, PVOID *OutPtr)
{
    D3DKMT_LOCK2 lk;
    NTSTATUS st;
    ZeroMemory(&lk, sizeof(lk));
    lk.hDevice     = hDevice;
    lk.hAllocation = Bo->hAlloc;
    st = D3DKMTLock2(&lk);
    if (!NT_SUCCESS(st) || lk.pData == NULL) {
        fprintf(stderr, "D3DKMTLock2 failed: 0x%08lX\n", (unsigned long)st);
        return FALSE;
    }
    *OutPtr = lk.pData;
    return TRUE;
}

static void
UnlockTestBo(D3DKMT_HANDLE hDevice, VC7_TEST_BO *Bo)
{
    D3DKMT_UNLOCK2 ul;
#if defined(_M_ARM64)
    __dmb(_ARM64_BARRIER_OSHST);
#endif
    ZeroMemory(&ul, sizeof(ul));
    ul.hDevice     = hDevice;
    ul.hAllocation = Bo->hAlloc;
    D3DKMTUnlock2(&ul);
}

static NTSTATUS
SubmitPacketsAndWait(
    D3DKMT_HANDLE hDevice,
    D3DKMT_HANDLE hContext,
    D3DKMT_HANDLE hFence,
    UINT64 *FenceVal,
    VC7_TEST_BO *CmdBo,
    const VC7_CMD_PACKET *Packets,
    ULONG PacketCount,
    DWORD TimeoutMs
)
{
    PVOID cmdPtr = NULL;
    VC7_CMD_STREAM_HEADER hdr;
    D3DKMT_SUBMITCOMMAND sc;
    D3DKMT_SIGNALSYNCHRONIZATIONOBJECTFROMGPU2 sig;
    D3DKMT_WAITFORSYNCHRONIZATIONOBJECTFROMCPU wt;
    HANDLE hEvt = NULL;
    UINT64 targetVal;
    NTSTATUS st;

    if (!LockTestBo(hDevice, CmdBo, &cmdPtr)) {
        return STATUS_UNSUCCESSFUL;
    }
    hdr.Magic       = VC7_CMD_STREAM_MAGIC;
    hdr.Version     = VC7_CMD_STREAM_VERSION;
    hdr.PacketCount = PacketCount;
    hdr.TotalBytes  = (ULONG)(sizeof(hdr) + PacketCount * sizeof(VC7_CMD_PACKET));
    memcpy(cmdPtr, &hdr, sizeof(hdr));
    if (PacketCount > 0) {
        memcpy((PUCHAR)cmdPtr + sizeof(hdr), Packets, PacketCount * sizeof(VC7_CMD_PACKET));
    }
    UnlockTestBo(hDevice, CmdBo);

    ZeroMemory(&sc, sizeof(sc));
    sc.Commands                 = CmdBo->GpuVa;
    sc.CommandLength            = hdr.TotalBytes;
    sc.BroadcastContextCount    = 1;
    sc.BroadcastContext[0]      = hContext;
    st = D3DKMTSubmitCommand(&sc);
    if (!NT_SUCCESS(st)) {
        return st;
    }

    targetVal = ++(*FenceVal);
    ZeroMemory(&sig, sizeof(sig));
    sig.ObjectCount              = 1;
    sig.ObjectHandleArray        = &hFence;
    sig.BroadcastContextCount    = 1;
    sig.BroadcastContextArray    = &hContext;
    sig.MonitoredFenceValueArray = &targetVal;
    st = D3DKMTSignalSynchronizationObjectFromGpu2(&sig);
    if (!NT_SUCCESS(st)) {
        return st;
    }

    hEvt = CreateEventW(NULL, FALSE, FALSE, NULL);
    ZeroMemory(&wt, sizeof(wt));
    wt.hDevice          = hDevice;
    wt.ObjectCount      = 1;
    wt.ObjectHandleArray = &hFence;
    wt.FenceValueArray  = &targetVal;
    wt.hAsyncEvent      = hEvt;
    st = D3DKMTWaitForSynchronizationObjectFromCpu(&wt);
    if (NT_SUCCESS(st) && hEvt != NULL) {
        DWORD wr = WaitForSingleObject(hEvt, TimeoutMs);
        if (wr != WAIT_OBJECT_0) {
            st = STATUS_TIMEOUT;
        }
    }
    if (hEvt != NULL) {
        CloseHandle(hEvt);
    }
    return st;
}

static int
CmdTelemetry(D3DKMT_HANDLE hAdapter)
{
    VC7_WDDM2_ESCAPE_PACKET w2;
    if (!QueryWddm2Telemetry(hAdapter, &w2)) {
        fprintf(stderr, "QueryWddm2Telemetry failed\n");
        return 1;
    }

    printf("FULL_WDDM=%lu HVS_VER=0x%lX TFU_READY=%lu TFU_SELFTEST=%lu LOCAL_VRAM_MB=%llu\n",
           w2.FullWddmActive, w2.Base.HvsVersion, w2.Base.TfuReady, w2.Base.TfuSelfTestPassed,
           (unsigned long long)(w2.LocalVramBytes / (1024ULL * 1024ULL)));
    printf("V3D_HUB_IDENT: id1=0x%08lX id2=0x%08lX id3=0x%08lX\n",
           w2.Base.TfuDiagHubIdent1, w2.V3dHubIdent2, w2.V3dHubIdent3);
    printf("V3D_CORE0_IDENT: id0=0x%08lX id1=0x%08lX id2=0x%08lX\n",
           w2.V3dCore0Ident0, w2.V3dCore0Ident1, w2.V3dCore0Ident2);
    printf("NODE0: subFence=%lu doneFence=%lu tfu=%llu csd=%llu cl=%llu gdi=%llu paging=%llu\n",
           w2.Node0SubmittedFence, w2.Node0CompletedFence,
           (unsigned long long)w2.Node0TfuJobs, (unsigned long long)w2.Node0CsdJobs,
           (unsigned long long)w2.Node0ClJobs, (unsigned long long)w2.Node0GdiJobs,
           (unsigned long long)w2.Node0PagingOps);
    printf("MMU_TDR: syncs=%llu faults=%llu lastVio=0x%08lX outomem=%llu tdrResets=%lu procs=%lu flips=%lu\n",
           (unsigned long long)w2.MmuSyncCount, (unsigned long long)w2.MmuFaultCount,
           w2.LastMmuVioAddr, (unsigned long long)w2.OutomemSpillCount,
           w2.Node0TdrResetCount, w2.ActiveProcesses, w2.PrimaryFlips);
    printf("CACHE_CCA0: cleanBytes=%llu invalBytes=%llu\n",
           (unsigned long long)w2.CachedCleanBytes, (unsigned long long)w2.CachedInvalBytes);
    printf("LATENCY: ISR=%llu DPC=%llu VSYNC0=%llu VSYNC1=%llu MAX_ISR_US=%lu MAX_DPC_US=%lu\n",
           (unsigned long long)w2.Base.IsrCount, (unsigned long long)w2.Base.DpcCount,
           (unsigned long long)w2.Base.VsyncCount[0], (unsigned long long)w2.Base.VsyncCount[1],
           w2.Base.MaxIsrTimeUs, w2.Base.MaxDpcTimeUs);
    for (ULONG t = 0; t < 2; t++) {
        const VC7_TARGET_TELEMETRY *tg = &w2.Base.Targets[t];
        printf("DISPLAY_TGT%lu: conn=%lu edid=%lu(%luB) hdmi=%lu pwr=%lu dpmsOff=%lu mode=%lux%lu@%luHz pvVctl=0x%08lX hpd=%llu\n",
               t, tg->Connected, tg->HasEdid, tg->EdidSize, tg->IsHdmiSink,
               tg->PoweredOn, tg->DpmsOff, tg->ActiveW, tg->ActiveH, tg->ActiveHz,
               tg->PvVControl, (unsigned long long)w2.Base.HpdCount);
    }
    return 0;
}

static int
CmdQueryCaps(D3DKMT_HANDLE hAdapter)
{
    D3DKMT_QUERYADAPTERINFO qai;
    D3DKMT_DRIVERVERSION drvVer = 0;
    VC7_UMD_ADAPTER_INFO umdInfo;
    UCHAR umdInfoV1[VC7_UMD_ADAPTER_INFO_V1_SIZE];
    NTSTATUS st1, st2, stV1;

    ZeroMemory(&qai, sizeof(qai));
    qai.hAdapter              = hAdapter;
    qai.Type                  = KMTQAITYPE_DRIVERVERSION;
    qai.pPrivateDriverData    = &drvVer;
    qai.PrivateDriverDataSize = sizeof(drvVer);
    st1 = D3DKMTQueryAdapterInfo(&qai);

    ZeroMemory(&qai, sizeof(qai));
    ZeroMemory(umdInfoV1, sizeof(umdInfoV1));
    qai.hAdapter              = hAdapter;
    qai.Type                  = KMTQAITYPE_UMDRIVERPRIVATE;
    qai.pPrivateDriverData    = umdInfoV1;
    qai.PrivateDriverDataSize = sizeof(umdInfoV1);
    stV1 = D3DKMTQueryAdapterInfo(&qai);

    ZeroMemory(&qai, sizeof(qai));
    ZeroMemory(&umdInfo, sizeof(umdInfo));
    qai.hAdapter              = hAdapter;
    qai.Type                  = KMTQAITYPE_UMDRIVERPRIVATE;
    qai.pPrivateDriverData    = &umdInfo;
    qai.PrivateDriverDataSize = sizeof(umdInfo);
    st2 = D3DKMTQueryAdapterInfo(&qai);

    printf("DRIVERVERSION: st=0x%08lX ver=%d (expected 2700 for WDDM 2.7)\n", (unsigned long)st1, (int)drvVer);
    printf("UMD_INFO_V1: st=0x%08lX bytes=%u\n", (unsigned long)stV1, (unsigned)sizeof(umdInfoV1));
    printf("UMD_INFO: st=0x%08lX magic=0x%08lX wddmMode=%lu core0Id0=0x%08lX core0Id1=0x%08lX hubId1=0x%08lX clk=%lu cleReadahead=%lu localVramMB=%llu\n",
           (unsigned long)st2, umdInfo.Magic, umdInfo.WddmMode,
           umdInfo.V3dCore0Ident0, umdInfo.V3dCore0Ident1, umdInfo.V3dHubIdent1,
           umdInfo.V3dClockHz, umdInfo.CleReadaheadBytes,
           (unsigned long long)(umdInfo.LocalVramBytes / (1024ULL * 1024ULL)));
    printf("UMD_INFO_V2: abiMinor=%lu feat=0x%08lX nodes=%lu dcache=%lu lbm=%lu ubm=%lu overflowKB=%lu build=0x%08lX sysAperMB=%llu\n",
           umdInfo.AbiMinorVersion, umdInfo.FeatureFlags, umdInfo.ActiveNodeCount,
           umdInfo.DcacheLineBytes, umdInfo.HvsLbmBytes, umdInfo.HvsUbmBytes,
           umdInfo.OverflowPoolBytes / 1024UL, umdInfo.DriverBuildNumber,
           (unsigned long long)(umdInfo.SysApertureBytes / (1024ULL * 1024ULL)));

    if (!NT_SUCCESS(st1) || (int)drvVer != 2700 || !NT_SUCCESS(stV1) || !NT_SUCCESS(st2) ||
        umdInfo.Magic != VC7_UMD_INFO_MAGIC || umdInfo.WddmMode != 1 || umdInfo.V3dHubIdent1 == 0 ||
        umdInfo.AbiMinorVersion < 2 || (umdInfo.FeatureFlags & VC7_FEAT_ABI_V2_SEAMS) == 0) {
        printf("QUERY_CAPS: FAIL\n");
        return 1;
    }
    printf("QUERY_CAPS: PASS\n");
    return 0;
}

static int
CmdTestMmuTfu(D3DKMT_HANDLE hAdapter)
{
    D3DKMT_CREATEDEVICE cd;
    D3DKMT_CREATEPAGINGQUEUE pq;
    D3DKMT_CREATECONTEXTVIRTUAL cc;
    D3DKMT_CREATESYNCHRONIZATIONOBJECT2 cs;
    VC7_TEST_BO cmdBo, srcBo, dstCachedBo, dstWcBo, tsBo;
    VC7_CMD_PACKET pkts[3];
    VC7_CMD_PACKET pkt;
    UINT64 fenceVal = 0;
    ULONGLONG gpuTs0 = 0, gpuTs1 = 0, gpuTsFreq = 0;
    BOOL tsOk = FALSE;
    PVOID ptr = NULL;
    const ULONG W = 1024, H = 1024, PITCH = W * 4;
    const SIZE_T BYTES = (SIZE_T)PITCH * H; /* 4 MB */
    LARGE_INTEGER freq, t0, t1;
    double cachedMs, wcMs, cachedMbps, wcMbps, speedup;
    ULONG mismatches = 0;
    volatile ULONG sink = 0;
    NTSTATUS st;
    int rc = 1;

    QueryPerformanceFrequency(&freq);
    ZeroMemory(&cd, sizeof(cd));
    ZeroMemory(&pq, sizeof(pq));
    ZeroMemory(&cc, sizeof(cc));
    ZeroMemory(&cs, sizeof(cs));
    ZeroMemory(&cmdBo, sizeof(cmdBo));
    ZeroMemory(&srcBo, sizeof(srcBo));
    ZeroMemory(&dstCachedBo, sizeof(dstCachedBo));
    ZeroMemory(&dstWcBo, sizeof(dstWcBo));
    ZeroMemory(&tsBo, sizeof(tsBo));

    cd.hAdapter = hAdapter;
    st = D3DKMTCreateDevice(&cd);
    if (!NT_SUCCESS(st)) {
        fprintf(stderr, "D3DKMTCreateDevice failed: 0x%08lX\n", (unsigned long)st);
        return 1;
    }

    pq.hDevice  = cd.hDevice;
    pq.Priority = D3DDDI_PAGINGQUEUE_PRIORITY_NORMAL;
    st = D3DKMTCreatePagingQueue(&pq);
    if (!NT_SUCCESS(st)) {
        fprintf(stderr, "D3DKMTCreatePagingQueue failed: 0x%08lX\n", (unsigned long)st);
        goto cleanup;
    }

    cc.hDevice     = cd.hDevice;
    cc.NodeOrdinal = 0;
    cc.EngineAffinity = 1;
    st = D3DKMTCreateContextVirtual(&cc);
    if (!NT_SUCCESS(st)) {
        fprintf(stderr, "D3DKMTCreateContextVirtual failed: 0x%08lX\n", (unsigned long)st);
        goto cleanup;
    }

    cs.hDevice   = cd.hDevice;
    cs.Info.Type = D3DDDI_MONITORED_FENCE;
    cs.Info.MonitoredFence.InitialFenceValue = 0;
    st = D3DKMTCreateSynchronizationObject2(&cs);
    if (!NT_SUCCESS(st)) {
        fprintf(stderr, "D3DKMTCreateSynchronizationObject2(MONITORED_FENCE) failed: 0x%08lX\n", (unsigned long)st);
        goto cleanup;
    }

    if (!CreateTestBo(cd.hDevice, pq.hPagingQueue, pq.hSyncObject, 65536, Vc7TierWriteCombined, 16384, 1, 65536, &cmdBo) ||
        !CreateTestBo(cd.hDevice, pq.hPagingQueue, pq.hSyncObject, BYTES, Vc7TierWriteCombined, W, H, PITCH, &srcBo) ||
        !CreateTestBo(cd.hDevice, pq.hPagingQueue, pq.hSyncObject, BYTES, Vc7TierCachedReadback, W, H, PITCH, &dstCachedBo) ||
        !CreateTestBo(cd.hDevice, pq.hPagingQueue, pq.hSyncObject, BYTES, Vc7TierWriteCombined, W, H, PITCH, &dstWcBo) ||
        !CreateTestBo(cd.hDevice, pq.hPagingQueue, pq.hSyncObject, 4096, Vc7TierWriteCombined, 1024, 1, 4096, &tsBo)) {
        goto cleanup;
    }

    printf("MAPPED_GPU_VA: cmd=0x%llX src=0x%llX dstCached=0x%llX dstWc=0x%llX\n",
           (unsigned long long)cmdBo.GpuVa, (unsigned long long)srcBo.GpuVa,
           (unsigned long long)dstCachedBo.GpuVa, (unsigned long long)dstWcBo.GpuVa);

    /* Fill Tier-1 WC source with deterministic 4-MB pattern */
    if (!LockTestBo(cd.hDevice, &srcBo, &ptr)) goto cleanup;
    {
        ULONG *p = (ULONG *)ptr;
        for (ULONG y = 0; y < H; y++) {
            for (ULONG x = 0; x < W; x++) {
                p[y * W + x] = 0xC0DE0000UL | ((y & 0x3FFUL) << 10) | (x & 0x3FFUL);
            }
        }
    }
    UnlockTestBo(cd.hDevice, &srcBo);

    /* Poison Tier-3 MmCached destination so Cortex-A76 L1/L2/L3 cache lines are hot & dirty */
    if (!LockTestBo(cd.hDevice, &dstCachedBo, &ptr)) goto cleanup;
    {
        ULONG *p = (ULONG *)ptr;
        for (SIZE_T i = 0; i < (BYTES / 4); i++) {
            p[i] = 0xBAD0F00DUL;
        }
    }
    UnlockTestBo(cd.hDevice, &dstCachedBo);

    /* Zero GPU timestamp buffer before submitting [Timestamp0, TFU, Timestamp1] */
    if (!LockTestBo(cd.hDevice, &tsBo, &ptr)) goto cleanup;
    ZeroMemory(ptr, 64);
    UnlockTestBo(cd.hDevice, &tsBo);

    /* Kick Node 0 V3D 7.1 TFU DMA into Tier-3 MmCached buffer bracketed by Vc7CmdTimestamp */
    ZeroMemory(pkts, sizeof(pkts));
    pkts[0].Opcode                     = Vc7CmdTimestamp;
    pkts[0].SizeBytes                  = sizeof(VC7_CMD_PACKET);
    pkts[0].u.Timestamp.DstGpuVa       = tsBo.GpuVa;
    pkts[0].u.Timestamp.FrequencyGpuVa = tsBo.GpuVa + 16ULL;

    pkts[1].Opcode                  = Vc7CmdTfuBlit;
    pkts[1].Flags                   = VC7_CMD_FLAG_DST_CACHED;
    pkts[1].SizeBytes               = sizeof(VC7_CMD_PACKET);
    pkts[1].u.TfuBlit.SrcGpuVa      = srcBo.GpuVa;
    pkts[1].u.TfuBlit.DstGpuVa      = dstCachedBo.GpuVa;
    pkts[1].u.TfuBlit.WidthPx       = W;
    pkts[1].u.TfuBlit.HeightPx      = H;
    pkts[1].u.TfuBlit.SrcPitchBytes = PITCH;
    pkts[1].u.TfuBlit.DstPitchBytes = PITCH;

    pkts[2].Opcode                     = Vc7CmdTimestamp;
    pkts[2].SizeBytes                  = sizeof(VC7_CMD_PACKET);
    pkts[2].u.Timestamp.DstGpuVa       = tsBo.GpuVa + 8ULL;
    pkts[2].u.Timestamp.FrequencyGpuVa = 0;

    st = SubmitPacketsAndWait(cd.hDevice, cc.hContext, cs.hSyncObject, &fenceVal, &cmdBo, pkts, 3, 5000);
    if (!NT_SUCCESS(st)) {
        fprintf(stderr, "TFU cached submit/wait failed: 0x%08lX\n", (unsigned long)st);
        goto cleanup;
    }

    if (!LockTestBo(cd.hDevice, &tsBo, &ptr)) goto cleanup;
    {
        const volatile ULONGLONG *tsPtr = (const volatile ULONGLONG *)ptr;
        gpuTs0    = tsPtr[0];
        gpuTs1    = tsPtr[1];
        gpuTsFreq = tsPtr[2];
        tsOk      = (gpuTs0 > 0ULL && gpuTs1 > gpuTs0 && gpuTsFreq > 0ULL);
    }
    UnlockTestBo(cd.hDevice, &tsBo);

    /* Also kick TFU DMA into Tier-1 WC destination for fair readback benchmark */
    pkt = pkts[1];
    pkt.Flags              = 0;
    pkt.u.TfuBlit.DstGpuVa = dstWcBo.GpuVa;
    st = SubmitPacketsAndWait(cd.hDevice, cc.hContext, cs.hSyncObject, &fenceVal, &cmdBo, &pkt, 1, 5000);
    if (!NT_SUCCESS(st)) {
        fprintf(stderr, "TFU WC submit/wait failed: 0x%08lX\n", (unsigned long)st);
        goto cleanup;
    }

    /* Verify every pixel in Tier-3 MmCached destination (zero stale _CCA=0 lines!) */
    if (!LockTestBo(cd.hDevice, &dstCachedBo, &ptr)) goto cleanup;
    {
        const ULONG *p = (const ULONG *)ptr;
        for (ULONG y = 0; y < H; y++) {
            for (ULONG x = 0; x < W; x++) {
                ULONG exp = 0xC0DE0000UL | ((y & 0x3FFUL) << 10) | (x & 0x3FFUL);
                if (p[y * W + x] != exp) {
                    if (mismatches < 5) {
                        fprintf(stderr, "MISMATCH (%lu,%lu): got=0x%08lX exp=0x%08lX\n", x, y, p[y * W + x], exp);
                    }
                    mismatches++;
                }
            }
        }
        /* Benchmark 16 MB readback from Tier-3 MmCached */
        QueryPerformanceCounter(&t0);
        for (int pass = 0; pass < 4; pass++) {
            ULONG acc = 0;
            for (SIZE_T i = 0; i < (BYTES / 4); i++) {
                acc ^= p[i];
            }
            sink ^= acc;
        }
        QueryPerformanceCounter(&t1);
        cachedMs = QpcToMs(t0, t1, freq);
    }
    UnlockTestBo(cd.hDevice, &dstCachedBo);

    /* Benchmark 16 MB readback from Tier-1 MmWriteCombined */
    if (!LockTestBo(cd.hDevice, &dstWcBo, &ptr)) goto cleanup;
    {
        const ULONG *p = (const ULONG *)ptr;
        QueryPerformanceCounter(&t0);
        for (int pass = 0; pass < 4; pass++) {
            ULONG acc = 0;
            for (SIZE_T i = 0; i < (BYTES / 4); i++) {
                acc ^= p[i];
            }
            sink ^= acc;
        }
        QueryPerformanceCounter(&t1);
        wcMs = QpcToMs(t0, t1, freq);
    }
    UnlockTestBo(cd.hDevice, &dstWcBo);

    cachedMbps = (16.0 / (cachedMs / 1000.0));
    wcMbps     = (16.0 / (wcMs / 1000.0));
    speedup    = (cachedMs > 0.0) ? (wcMs / cachedMs) : 0.0;

    printf("GPU_TIMESTAMP: ts0=%llu ts1=%llu deltaUs=%.2f freq=%llu ok=%d\n",
           (unsigned long long)gpuTs0, (unsigned long long)gpuTs1,
           (gpuTsFreq > 0ULL && gpuTs1 >= gpuTs0) ? ((double)(gpuTs1 - gpuTs0) * 1000000.0 / (double)gpuTsFreq) : 0.0,
           (unsigned long long)gpuTsFreq, tsOk ? 1 : 0);
    printf("MMU_TFU_VERIFY: pixels=%llu mismatches=%lu fenceReached=%llu sink=0x%08lX\n",
           (unsigned long long)((SIZE_T)W * H), mismatches,
           (unsigned long long)(*(volatile UINT64 *)cs.Info.MonitoredFence.FenceValueCPUVirtualAddress),
           (unsigned long)sink);
    printf("READBACK_16MB: MmCached=%.2fms (%.1f MB/s) vs MmWriteCombined=%.2fms (%.1f MB/s) => SPEEDUP=%.2fx\n",
           cachedMs, cachedMbps, wcMs, wcMbps, speedup);

    if (mismatches == 0 && speedup >= 5.0 && tsOk) {
        printf("TEST_MMU_TFU: PASS\n");
        rc = 0;
    } else {
        printf("TEST_MMU_TFU: FAIL\n");
    }

cleanup:
    DestroyTestBo(cd.hDevice, &tsBo);
    DestroyTestBo(cd.hDevice, &dstWcBo);
    DestroyTestBo(cd.hDevice, &dstCachedBo);
    DestroyTestBo(cd.hDevice, &srcBo);
    DestroyTestBo(cd.hDevice, &cmdBo);
    if (cs.hSyncObject != 0) {
        D3DKMT_DESTROYSYNCHRONIZATIONOBJECT ds;
        ds.hSyncObject = cs.hSyncObject;
        D3DKMTDestroySynchronizationObject(&ds);
    }
    if (cc.hContext != 0) {
        D3DKMT_DESTROYCONTEXT dc;
        dc.hContext = cc.hContext;
        D3DKMTDestroyContext(&dc);
    }
    if (pq.hPagingQueue != 0) {
        D3DDDI_DESTROYPAGINGQUEUE dpq;
        dpq.hPagingQueue = pq.hPagingQueue;
        D3DKMTDestroyPagingQueue(&dpq);
    }
    if (cd.hDevice != 0) {
        D3DKMT_DESTROYDEVICE dd;
        dd.hDevice = cd.hDevice;
        D3DKMTDestroyDevice(&dd);
    }
    return rc;
}

static int
CmdTestClOutomem(D3DKMT_HANDLE hAdapter)
{
    D3DKMT_CREATEDEVICE cd;
    D3DKMT_CREATEPAGINGQUEUE pq;
    D3DKMT_CREATECONTEXTVIRTUAL cc;
    D3DKMT_CREATESYNCHRONIZATIONOBJECT2 cs;
    VC7_TEST_BO cmdBo, clBo, qmaBo, qtsBo, rtBo;
    VC7_CMD_PACKET pkt;
    VC7_WDDM2_ESCAPE_PACKET wBefore, wAfter;
    UINT64 fenceVal = 0;
    PVOID ptr = NULL;
    const ULONG clearRgba = 0xFF33AA55UL;
    const ULONG zOneBits  = 0x3F800000UL;
    ULONG rclLen = 0;
    ULONG rtMismatches = 0;
    ULONG firstGot = 0;
    NTSTATUS st;
    int rc = 1;

    ZeroMemory(&cd, sizeof(cd));
    ZeroMemory(&pq, sizeof(pq));
    ZeroMemory(&cc, sizeof(cc));
    ZeroMemory(&cs, sizeof(cs));
    ZeroMemory(&cmdBo, sizeof(cmdBo));
    ZeroMemory(&clBo, sizeof(clBo));
    ZeroMemory(&qmaBo, sizeof(qmaBo));
    ZeroMemory(&qtsBo, sizeof(qtsBo));
    ZeroMemory(&rtBo, sizeof(rtBo));

    QueryWddm2Telemetry(hAdapter, &wBefore);

    cd.hAdapter = hAdapter;
    if (!NT_SUCCESS(D3DKMTCreateDevice(&cd))) return 1;
    pq.hDevice = cd.hDevice; pq.Priority = D3DDDI_PAGINGQUEUE_PRIORITY_NORMAL;
    if (!NT_SUCCESS(D3DKMTCreatePagingQueue(&pq))) goto cleanup;
    cc.hDevice = cd.hDevice; cc.NodeOrdinal = 0; cc.EngineAffinity = 1;
    if (!NT_SUCCESS(D3DKMTCreateContextVirtual(&cc))) goto cleanup;
    cs.hDevice = cd.hDevice; cs.Info.Type = D3DDDI_MONITORED_FENCE;
    if (!NT_SUCCESS(D3DKMTCreateSynchronizationObject2(&cs))) goto cleanup;

    /* 64 KB CL buffer includes >= 4 KB zero tail for V3D 7.1 1024-byte cle_readahead */
    if (!CreateTestBo(cd.hDevice, pq.hPagingQueue, pq.hSyncObject, 65536, Vc7TierWriteCombined, 16384, 1, 65536, &cmdBo) ||
        !CreateTestBo(cd.hDevice, pq.hPagingQueue, pq.hSyncObject, 65536, Vc7TierWriteCombined, 16384, 1, 65536, &clBo) ||
        !CreateTestBo(cd.hDevice, pq.hPagingQueue, pq.hSyncObject, 65536, Vc7TierWriteCombined, 16384, 1, 65536, &qmaBo) ||
        !CreateTestBo(cd.hDevice, pq.hPagingQueue, pq.hSyncObject, 65536, Vc7TierWriteCombined, 16384, 1, 65536, &qtsBo) ||
        !CreateTestBo(cd.hDevice, pq.hPagingQueue, pq.hSyncObject, 16384, Vc7TierCachedReadback, 64, 64, 256, &rtBo)) {
        goto cleanup;
    }

    /* Zero QMA & QTS buffers */
    if (!LockTestBo(cd.hDevice, &qmaBo, &ptr)) goto cleanup;
    ZeroMemory(ptr, 65536);
    UnlockTestBo(cd.hDevice, &qmaBo);

    if (!LockTestBo(cd.hDevice, &qtsBo, &ptr)) goto cleanup;
    ZeroMemory(ptr, 65536);
    UnlockTestBo(cd.hDevice, &qtsBo);

    /* Poison 64x64 RGBA8 Tier-3 MmCached render target so stale CPU cache lines would fail verification */
    if (!LockTestBo(cd.hDevice, &rtBo, &ptr)) goto cleanup;
    {
        ULONG *p = (ULONG *)ptr;
        for (ULONG i = 0; i < (64UL * 64UL); i++) {
            p[i] = 0xDEADC0DEUL;
        }
    }
    UnlockTestBo(cd.hDevice, &rtBo);

    if (!LockTestBo(cd.hDevice, &clBo, &ptr)) goto cleanup;
    ZeroMemory(ptr, 65536);
    {
        /* 1. V3D 7.1 BCL at +0x0000 (13 bytes): 64x64 single-tile bin + flush */
        static const UCHAR bclData[13] = {
            119, 0,
            120, (UCHAR)((1U << 4) | (1U << 2)), (UCHAR)((3U << 3) | 3U), 0, 0, 63, 0, 63, 0,
            6,
            4
        };
        UCHAR *bcl = (UCHAR *)ptr;
        UCHAR *ind = (UCHAR *)ptr + 0x0800;
        UCHAR *rcl = (UCHAR *)ptr + 0x1000;
        ULONG indStart = (ULONG)(clBo.GpuVa + 0x0800ULL);
        ULONG indEnd   = indStart + 26UL;
        ULONG rtVa     = (ULONG)rtBo.GpuVa;
        ULONG qmaVa32  = (ULONG)qmaBo.GpuVa;
        ULONG strideShift = (256UL << 4);
        ULONG n = 0;

        memcpy(bcl, bclData, sizeof(bclData));

        /* 2. Indirect Per-Tile Generic Tile List at +0x0800 (26 bytes): clear + raster RGBA8 store to rtBo */
        ind[0]  = 125;
        ind[1]  = 26;
        ind[2]  = 56;
        ind[3]  = 2;
        ind[4]  = 54;
        ind[5]  = 0; ind[6] = 0; ind[7] = 0; ind[8] = 0;
        ind[9]  = 21;
        ind[10] = 0;
        ind[11] = 29;
        ind[12] = 0x00;
        ind[13] = 0xB0;
        ind[14] = 0x05;
        ind[15] = (UCHAR)(strideShift & 0xFFUL);
        ind[16] = (UCHAR)((strideShift >> 8) & 0xFFUL);
        ind[17] = (UCHAR)((strideShift >> 16) & 0xFFUL);
        ind[18] = 0;
        ind[19] = 0;
        memcpy(&ind[20], &rtVa, 4);
        ind[24] = 27;
        ind[25] = 18;

        /* 3. V3D 7.1 RCL at +0x1000 (97 bytes): 64x64 RGBA8 clear=0xFF33AA55 + indirect tile store */
        {
            static const UCHAR cfgCommon[9] = { 121, 0x00, 64, 0, 64, 0, 0x40, 0xB8, 0x01 };
            static const UCHAR cfgRtHead[5] = { 121, 0x02, 0x00, (UCHAR)(31U << 2), (UCHAR)(8U << 3) };
            static const UCHAR cfgZsHead[3] = { 121, 0x01, 0x00 };
            static const UCHAR initBlk[2]   = { 126, 0x05 };
            static const UCHAR superCfg[9]  = { 122, 0, 0, 1, 1, 1, 0x10, 0, 0 };
            static const UCHAR dummyClr[20] = {
                124, 0, 0, 0, 26, 29, 8,
                0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                25, 27
            };

            memcpy(&rcl[n], cfgCommon, sizeof(cfgCommon)); n += sizeof(cfgCommon);
            memcpy(&rcl[n], cfgRtHead, sizeof(cfgRtHead)); n += sizeof(cfgRtHead);
            memcpy(&rcl[n], &clearRgba, 4);                n += 4;
            memcpy(&rcl[n], cfgZsHead, sizeof(cfgZsHead)); n += sizeof(cfgZsHead);
            memcpy(&rcl[n], &zOneBits, 4);                 n += 4;
            rcl[n++] = 0; rcl[n++] = 0;
            memcpy(&rcl[n], initBlk, sizeof(initBlk));     n += sizeof(initBlk);
            memcpy(&rcl[n], superCfg, sizeof(superCfg));   n += sizeof(superCfg);
            memcpy(&rcl[n], dummyClr, sizeof(dummyClr));   n += sizeof(dummyClr);
            memcpy(&rcl[n], dummyClr, sizeof(dummyClr));   n += sizeof(dummyClr);

            rcl[n++] = 19;
            rcl[n++] = 123;
            memcpy(&rcl[n], &qmaVa32, 4);                  n += 4;
            rcl[n++] = 20;
            memcpy(&rcl[n], &indStart, 4);                 n += 4;
            memcpy(&rcl[n], &indEnd, 4);                   n += 4;
            rcl[n++] = 23; rcl[n++] = 0; rcl[n++] = 0;
            rcl[n++] = 13;
            rclLen = n;
        }
    }
    UnlockTestBo(cd.hDevice, &clBo);

    ZeroMemory(&pkt, sizeof(pkt));
    pkt.Opcode           = Vc7CmdClSubmit;
    pkt.Flags            = VC7_CMD_FLAG_DST_CACHED;
    pkt.SizeBytes        = sizeof(pkt);
    pkt.u.Cl.BclStartVa  = clBo.GpuVa;
    pkt.u.Cl.BclEndVa    = clBo.GpuVa + 13ULL;
    pkt.u.Cl.RclStartVa  = clBo.GpuVa + 0x1000ULL;
    pkt.u.Cl.RclEndVa    = clBo.GpuVa + 0x1000ULL + rclLen;
    pkt.u.Cl.QmaVa       = qmaBo.GpuVa;
    pkt.u.Cl.QmsBytes    = 32768;
    pkt.u.Cl.QtsVa       = (ULONG)qtsBo.GpuVa;
    pkt.u.Cl.TargetGpuVa = rtBo.GpuVa;
    pkt.u.Cl.TargetBytes = 16384;

    st = SubmitPacketsAndWait(cd.hDevice, cc.hContext, cs.hSyncObject, &fenceVal, &cmdBo, &pkt, 1, 5000);
    QueryWddm2Telemetry(hAdapter, &wAfter);

    if (LockTestBo(cd.hDevice, &rtBo, &ptr)) {
        const ULONG *p = (const ULONG *)ptr;
        firstGot = p[0];
        for (ULONG i = 0; i < (64UL * 64UL); i++) {
            if (p[i] != clearRgba) {
                rtMismatches++;
            }
        }
        UnlockTestBo(cd.hDevice, &rtBo);
    } else {
        rtMismatches = 4096;
    }

    printf("TEST_CL: st=0x%08lX rclLen=%lu clJobs=%llu->%llu mmuFaults=%llu->%llu outomem=%llu rtMismatches=%lu firstPx=0x%08lX\n",
           (unsigned long)st, rclLen,
           (unsigned long long)wBefore.Node0ClJobs, (unsigned long long)wAfter.Node0ClJobs,
           (unsigned long long)wBefore.MmuFaultCount, (unsigned long long)wAfter.MmuFaultCount,
           (unsigned long long)wAfter.OutomemSpillCount, rtMismatches, firstGot);

    if (NT_SUCCESS(st) && wAfter.Node0ClJobs > wBefore.Node0ClJobs &&
        wAfter.MmuFaultCount == wBefore.MmuFaultCount && rtMismatches == 0) {
        printf("TEST_CL_OUTOMEM: PASS\n");
        rc = 0;
    } else {
        printf("TEST_CL_OUTOMEM: FAIL\n");
    }

cleanup:
    DestroyTestBo(cd.hDevice, &rtBo);
    DestroyTestBo(cd.hDevice, &qtsBo);
    DestroyTestBo(cd.hDevice, &qmaBo);
    DestroyTestBo(cd.hDevice, &clBo);
    DestroyTestBo(cd.hDevice, &cmdBo);
    if (cs.hSyncObject != 0) {
        D3DKMT_DESTROYSYNCHRONIZATIONOBJECT ds = { cs.hSyncObject };
        D3DKMTDestroySynchronizationObject(&ds);
    }
    if (cc.hContext != 0) {
        D3DKMT_DESTROYCONTEXT dc = { cc.hContext };
        D3DKMTDestroyContext(&dc);
    }
    if (pq.hPagingQueue != 0) {
        D3DDDI_DESTROYPAGINGQUEUE dpq = { pq.hPagingQueue };
        D3DKMTDestroyPagingQueue(&dpq);
    }
    if (cd.hDevice != 0) {
        D3DKMT_DESTROYDEVICE dd = { cd.hDevice };
        D3DKMTDestroyDevice(&dd);
    }
    return rc;
}

static int
CmdTestFuzz(D3DKMT_HANDLE hAdapter)
{
    D3DKMT_CREATEDEVICE cd;
    D3DKMT_CREATEPAGINGQUEUE pq;
    D3DKMT_CREATECONTEXTVIRTUAL cc;
    VC7_TEST_BO cmdBo, dataBo;
    PVOID ptr = NULL;
    ULONG rejected = 0;
    ULONG total = 0;
    NTSTATUS st;

    ZeroMemory(&cd, sizeof(cd));
    ZeroMemory(&pq, sizeof(pq));
    ZeroMemory(&cc, sizeof(cc));
    ZeroMemory(&cmdBo, sizeof(cmdBo));
    ZeroMemory(&dataBo, sizeof(dataBo));

    cd.hAdapter = hAdapter;
    if (!NT_SUCCESS(D3DKMTCreateDevice(&cd))) return 1;
    pq.hDevice = cd.hDevice; pq.Priority = D3DDDI_PAGINGQUEUE_PRIORITY_NORMAL;
    if (!NT_SUCCESS(D3DKMTCreatePagingQueue(&pq))) goto cleanup;
    cc.hDevice = cd.hDevice; cc.NodeOrdinal = 0; cc.EngineAffinity = 1;
    if (!NT_SUCCESS(D3DKMTCreateContextVirtual(&cc))) goto cleanup;
    if (!CreateTestBo(cd.hDevice, pq.hPagingQueue, pq.hSyncObject, 65536, Vc7TierWriteCombined, 16384, 1, 65536, &cmdBo) ||
        !CreateTestBo(cd.hDevice, pq.hPagingQueue, pq.hSyncObject, 65536, Vc7TierWriteCombined, 16384, 1, 65536, &dataBo)) {
        goto cleanup;
    }

    /* 1. Unmapped command buffer GPU VA */
    {
        D3DKMT_SUBMITCOMMAND sc;
        ZeroMemory(&sc, sizeof(sc));
        sc.Commands = 0x30000000ULL; sc.CommandLength = 64;
        sc.BroadcastContextCount = 1; sc.BroadcastContext[0] = cc.hContext;
        st = D3DKMTSubmitCommand(&sc);
        total++; if (!NT_SUCCESS(st)) rejected++;
    }
    /* 2. Kernel-reserved KMD internal GPU VA (0x7E100000) */
    {
        D3DKMT_SUBMITCOMMAND sc;
        ZeroMemory(&sc, sizeof(sc));
        sc.Commands = VC7_KMD_GPU_VA_START + 0x100000ULL; sc.CommandLength = 64;
        sc.BroadcastContextCount = 1; sc.BroadcastContext[0] = cc.hContext;
        st = D3DKMTSubmitCommand(&sc);
        total++; if (!NT_SUCCESS(st)) rejected++;
    }
    /* 3. Bad magic in header */
    if (LockTestBo(cd.hDevice, &cmdBo, &ptr)) {
        VC7_CMD_STREAM_HEADER hdr = { 0xDEADBEEFUL, 1, 0, sizeof(VC7_CMD_STREAM_HEADER) };
        D3DKMT_SUBMITCOMMAND sc;
        memcpy(ptr, &hdr, sizeof(hdr));
        UnlockTestBo(cd.hDevice, &cmdBo);
        ZeroMemory(&sc, sizeof(sc));
        sc.Commands = cmdBo.GpuVa; sc.CommandLength = sizeof(hdr);
        sc.BroadcastContextCount = 1; sc.BroadcastContext[0] = cc.hContext;
        st = D3DKMTSubmitCommand(&sc);
        total++; if (!NT_SUCCESS(st)) rejected++;
    }
    /* 4. Integer overflow / excessive PacketCount */
    if (LockTestBo(cd.hDevice, &cmdBo, &ptr)) {
        VC7_CMD_STREAM_HEADER hdr = { VC7_CMD_STREAM_MAGIC, VC7_CMD_STREAM_VERSION, 0x0FFFFFFFUL, 0xFFFFFFF0UL };
        D3DKMT_SUBMITCOMMAND sc;
        memcpy(ptr, &hdr, sizeof(hdr));
        UnlockTestBo(cd.hDevice, &cmdBo);
        ZeroMemory(&sc, sizeof(sc));
        sc.Commands = cmdBo.GpuVa; sc.CommandLength = 256;
        sc.BroadcastContextCount = 1; sc.BroadcastContext[0] = cc.hContext;
        st = D3DKMTSubmitCommand(&sc);
        total++; if (!NT_SUCCESS(st)) rejected++;
    }
    /* 5. Kernel-only opcode (Vc7CmdPagingCopy) from user mode */
    if (LockTestBo(cd.hDevice, &cmdBo, &ptr)) {
        VC7_CMD_STREAM_HEADER hdr = { VC7_CMD_STREAM_MAGIC, VC7_CMD_STREAM_VERSION, 1, (ULONG)(sizeof(hdr) + sizeof(VC7_CMD_PACKET)) };
        VC7_CMD_PACKET pkt;
        D3DKMT_SUBMITCOMMAND sc;
        ZeroMemory(&pkt, sizeof(pkt));
        pkt.Opcode = Vc7CmdPagingCopy; pkt.SizeBytes = sizeof(pkt);
        memcpy(ptr, &hdr, sizeof(hdr));
        memcpy((PUCHAR)ptr + sizeof(hdr), &pkt, sizeof(pkt));
        UnlockTestBo(cd.hDevice, &cmdBo);
        ZeroMemory(&sc, sizeof(sc));
        sc.Commands = cmdBo.GpuVa; sc.CommandLength = hdr.TotalBytes;
        sc.BroadcastContextCount = 1; sc.BroadcastContext[0] = cc.hContext;
        st = D3DKMTSubmitCommand(&sc);
        total++; if (!NT_SUCCESS(st)) rejected++;
    }
    /* 6. TFU blit targeting KMD internal overflow VA (0x7E100000) */
    if (LockTestBo(cd.hDevice, &cmdBo, &ptr)) {
        VC7_CMD_STREAM_HEADER hdr = { VC7_CMD_STREAM_MAGIC, VC7_CMD_STREAM_VERSION, 1, (ULONG)(sizeof(hdr) + sizeof(VC7_CMD_PACKET)) };
        VC7_CMD_PACKET pkt;
        D3DKMT_SUBMITCOMMAND sc;
        ZeroMemory(&pkt, sizeof(pkt));
        pkt.Opcode = Vc7CmdTfuBlit; pkt.SizeBytes = sizeof(pkt);
        pkt.u.TfuBlit.SrcGpuVa = dataBo.GpuVa;
        pkt.u.TfuBlit.DstGpuVa = VC7_KMD_GPU_VA_START + 0x100000ULL;
        pkt.u.TfuBlit.WidthPx = 64; pkt.u.TfuBlit.HeightPx = 16;
        pkt.u.TfuBlit.SrcPitchBytes = 256; pkt.u.TfuBlit.DstPitchBytes = 256;
        memcpy(ptr, &hdr, sizeof(hdr));
        memcpy((PUCHAR)ptr + sizeof(hdr), &pkt, sizeof(pkt));
        UnlockTestBo(cd.hDevice, &cmdBo);
        ZeroMemory(&sc, sizeof(sc));
        sc.Commands = cmdBo.GpuVa; sc.CommandLength = hdr.TotalBytes;
        sc.BroadcastContextCount = 1; sc.BroadcastContext[0] = cc.hContext;
        st = D3DKMTSubmitCommand(&sc);
        total++; if (!NT_SUCCESS(st)) rejected++;
    }
    /* 7. Oversized WidthPx=99999 */
    if (LockTestBo(cd.hDevice, &cmdBo, &ptr)) {
        VC7_CMD_STREAM_HEADER hdr = { VC7_CMD_STREAM_MAGIC, VC7_CMD_STREAM_VERSION, 1, (ULONG)(sizeof(hdr) + sizeof(VC7_CMD_PACKET)) };
        VC7_CMD_PACKET pkt;
        D3DKMT_SUBMITCOMMAND sc;
        ZeroMemory(&pkt, sizeof(pkt));
        pkt.Opcode = Vc7CmdTfuBlit; pkt.SizeBytes = sizeof(pkt);
        pkt.u.TfuBlit.SrcGpuVa = dataBo.GpuVa; pkt.u.TfuBlit.DstGpuVa = dataBo.GpuVa;
        pkt.u.TfuBlit.WidthPx = 99999; pkt.u.TfuBlit.HeightPx = 16;
        pkt.u.TfuBlit.SrcPitchBytes = 400000; pkt.u.TfuBlit.DstPitchBytes = 400000;
        memcpy(ptr, &hdr, sizeof(hdr));
        memcpy((PUCHAR)ptr + sizeof(hdr), &pkt, sizeof(pkt));
        UnlockTestBo(cd.hDevice, &cmdBo);
        ZeroMemory(&sc, sizeof(sc));
        sc.Commands = cmdBo.GpuVa; sc.CommandLength = hdr.TotalBytes;
        sc.BroadcastContextCount = 1; sc.BroadcastContext[0] = cc.hContext;
        st = D3DKMTSubmitCommand(&sc);
        total++; if (!NT_SUCCESS(st)) rejected++;
    }
    /* 8. Malformed Escape (tiny buffer + bad magic) */
    {
        D3DKMT_ESCAPE esc;
        ULONG junk = 0x12345678UL;
        ZeroMemory(&esc, sizeof(esc));
        esc.hAdapter = hAdapter; esc.Type = D3DKMT_ESCAPE_DRIVERPRIVATE;
        esc.pPrivateDriverData = &junk; esc.PrivateDriverDataSize = sizeof(junk);
        st = D3DKMTEscape(&esc);
        total++; if (!NT_SUCCESS(st)) rejected++;
    }
    /* 9. CSD Cfg[5] shader address mismatched against validated ShaderGpuVa */
    if (LockTestBo(cd.hDevice, &cmdBo, &ptr)) {
        VC7_CMD_STREAM_HEADER hdr = { VC7_CMD_STREAM_MAGIC, VC7_CMD_STREAM_VERSION, 1, (ULONG)(sizeof(hdr) + sizeof(VC7_CMD_PACKET)) };
        VC7_CMD_PACKET pkt;
        D3DKMT_SUBMITCOMMAND sc;
        ZeroMemory(&pkt, sizeof(pkt));
        pkt.Opcode = Vc7CmdCsdDispatch; pkt.SizeBytes = sizeof(pkt);
        pkt.u.Csd.ShaderGpuVa = dataBo.GpuVa;
        pkt.u.Csd.ShaderBytes = 4096;
        pkt.u.Csd.Cfg[5]      = (ULONG)(dataBo.GpuVa + 0x1000ULL); /* Mismatched PC */
        memcpy(ptr, &hdr, sizeof(hdr));
        memcpy((PUCHAR)ptr + sizeof(hdr), &pkt, sizeof(pkt));
        UnlockTestBo(cd.hDevice, &cmdBo);
        ZeroMemory(&sc, sizeof(sc));
        sc.Commands = cmdBo.GpuVa; sc.CommandLength = hdr.TotalBytes;
        sc.BroadcastContextCount = 1; sc.BroadcastContext[0] = cc.hContext;
        st = D3DKMTSubmitCommand(&sc);
        total++; if (!NT_SUCCESS(st)) rejected++;
    }
    /* 10. Cl.QtsBytes exceeding mapped BO size */
    if (LockTestBo(cd.hDevice, &cmdBo, &ptr)) {
        VC7_CMD_STREAM_HEADER hdr = { VC7_CMD_STREAM_MAGIC, VC7_CMD_STREAM_VERSION, 1, (ULONG)(sizeof(hdr) + sizeof(VC7_CMD_PACKET)) };
        VC7_CMD_PACKET pkt;
        D3DKMT_SUBMITCOMMAND sc;
        ZeroMemory(&pkt, sizeof(pkt));
        pkt.Opcode = Vc7CmdClSubmit; pkt.SizeBytes = sizeof(pkt);
        pkt.u.Cl.BclStartVa = dataBo.GpuVa;
        pkt.u.Cl.BclEndVa   = dataBo.GpuVa + 64ULL;
        pkt.u.Cl.QtsVa      = (ULONG)dataBo.GpuVa;
        pkt.u.Cl.QtsBytes   = 256UL * 1024UL; /* > 64 KB dataBo + 64 KB cmdBo */
        memcpy(ptr, &hdr, sizeof(hdr));
        memcpy((PUCHAR)ptr + sizeof(hdr), &pkt, sizeof(pkt));
        UnlockTestBo(cd.hDevice, &cmdBo);
        ZeroMemory(&sc, sizeof(sc));
        sc.Commands = cmdBo.GpuVa; sc.CommandLength = hdr.TotalBytes;
        sc.BroadcastContextCount = 1; sc.BroadcastContext[0] = cc.hContext;
        st = D3DKMTSubmitCommand(&sc);
        total++; if (!NT_SUCCESS(st)) rejected++;
    }
    /* 11. Unaligned Vc7CmdTimestamp DstGpuVa */
    if (LockTestBo(cd.hDevice, &cmdBo, &ptr)) {
        VC7_CMD_STREAM_HEADER hdr = { VC7_CMD_STREAM_MAGIC, VC7_CMD_STREAM_VERSION, 1, (ULONG)(sizeof(hdr) + sizeof(VC7_CMD_PACKET)) };
        VC7_CMD_PACKET pkt;
        D3DKMT_SUBMITCOMMAND sc;
        ZeroMemory(&pkt, sizeof(pkt));
        pkt.Opcode = Vc7CmdTimestamp; pkt.SizeBytes = sizeof(pkt);
        pkt.u.Timestamp.DstGpuVa = dataBo.GpuVa + 4ULL; /* Misaligned (must be 8B aligned) */
        memcpy(ptr, &hdr, sizeof(hdr));
        memcpy((PUCHAR)ptr + sizeof(hdr), &pkt, sizeof(pkt));
        UnlockTestBo(cd.hDevice, &cmdBo);
        ZeroMemory(&sc, sizeof(sc));
        sc.Commands = cmdBo.GpuVa; sc.CommandLength = hdr.TotalBytes;
        sc.BroadcastContextCount = 1; sc.BroadcastContext[0] = cc.hContext;
        st = D3DKMTSubmitCommand(&sc);
        total++; if (!NT_SUCCESS(st)) rejected++;
    }
    /* 12. TfuBlit.DstBytesOverride overflowing mapped BO */
    if (LockTestBo(cd.hDevice, &cmdBo, &ptr)) {
        VC7_CMD_STREAM_HEADER hdr = { VC7_CMD_STREAM_MAGIC, VC7_CMD_STREAM_VERSION, 1, (ULONG)(sizeof(hdr) + sizeof(VC7_CMD_PACKET)) };
        VC7_CMD_PACKET pkt;
        D3DKMT_SUBMITCOMMAND sc;
        ZeroMemory(&pkt, sizeof(pkt));
        pkt.Opcode = Vc7CmdTfuBlit; pkt.SizeBytes = sizeof(pkt);
        pkt.u.TfuBlit.SrcGpuVa = dataBo.GpuVa;
        pkt.u.TfuBlit.DstGpuVa = dataBo.GpuVa;
        pkt.u.TfuBlit.WidthPx = 64; pkt.u.TfuBlit.HeightPx = 16;
        pkt.u.TfuBlit.SrcPitchBytes = 256; pkt.u.TfuBlit.DstPitchBytes = 256;
        pkt.u.TfuBlit.DstBytesOverride = 256ULL * 1024ULL; /* > 64 KB dataBo + 64 KB cmdBo */
        memcpy(ptr, &hdr, sizeof(hdr));
        memcpy((PUCHAR)ptr + sizeof(hdr), &pkt, sizeof(pkt));
        UnlockTestBo(cd.hDevice, &cmdBo);
        ZeroMemory(&sc, sizeof(sc));
        sc.Commands = cmdBo.GpuVa; sc.CommandLength = hdr.TotalBytes;
        sc.BroadcastContextCount = 1; sc.BroadcastContext[0] = cc.hContext;
        st = D3DKMTSubmitCommand(&sc);
        total++; if (!NT_SUCCESS(st)) rejected++;
    }

    printf("TEST_FUZZ: rejected=%lu/%lu\n", rejected, total);

cleanup:
    DestroyTestBo(cd.hDevice, &dataBo);
    DestroyTestBo(cd.hDevice, &cmdBo);
    if (cc.hContext != 0) {
        D3DKMT_DESTROYCONTEXT dc = { cc.hContext };
        D3DKMTDestroyContext(&dc);
    }
    if (pq.hPagingQueue != 0) {
        D3DDDI_DESTROYPAGINGQUEUE dpq = { pq.hPagingQueue };
        D3DKMTDestroyPagingQueue(&dpq);
    }
    if (cd.hDevice != 0) {
        D3DKMT_DESTROYDEVICE dd = { cd.hDevice };
        D3DKMTDestroyDevice(&dd);
    }
    if (total >= 12 && rejected == total) {
        printf("TEST_FUZZ: PASS\n");
        return 0;
    }
    printf("TEST_FUZZ: FAIL\n");
    return 1;
}

static int
CmdResetCounters(D3DKMT_HANDLE hAdapter)
{
    VC7_ESCAPE_PACKET pkt;
    D3DKMT_ESCAPE esc;
    NTSTATUS st;

    ZeroMemory(&pkt, sizeof(pkt));
    pkt.Magic   = VC7_ESCAPE_MAGIC;
    pkt.Version = VC7_ESCAPE_VERSION;
    pkt.Op      = Vc7EscapeResetCounters;

    ZeroMemory(&esc, sizeof(esc));
    esc.hAdapter              = hAdapter;
    esc.Type                  = D3DKMT_ESCAPE_DRIVERPRIVATE;
    esc.pPrivateDriverData    = &pkt;
    esc.PrivateDriverDataSize = sizeof(pkt);
    st = D3DKMTEscape(&esc);
    printf("RESET_COUNTERS: st=0x%08lX\n", (unsigned long)st);
    return NT_SUCCESS(st) ? 0 : 1;
}

static int
CmdTestTdrOne(D3DKMT_HANDLE hAdapter, ULONG IterIdx, ULONG TotalCount)
{
    D3DKMT_CREATEDEVICE cd;
    D3DKMT_CREATEPAGINGQUEUE pq;
    D3DKMT_CREATECONTEXTVIRTUAL cc;
    D3DKMT_CREATESYNCHRONIZATIONOBJECT2 cs;
    VC7_TEST_BO cmdBo;
    VC7_CMD_PACKET pkt;
    UINT64 fenceVal = 0;
    VC7_WDDM2_ESCAPE_PACKET wPre, wPost;
    LARGE_INTEGER freq, t0, t1;
    int rc = 1;

    QueryPerformanceFrequency(&freq);
    ZeroMemory(&cd, sizeof(cd));
    ZeroMemory(&pq, sizeof(pq));
    ZeroMemory(&cc, sizeof(cc));
    ZeroMemory(&cs, sizeof(cs));
    ZeroMemory(&cmdBo, sizeof(cmdBo));

    QueryWddm2Telemetry(hAdapter, &wPre);

    cd.hAdapter = hAdapter;
    if (!NT_SUCCESS(D3DKMTCreateDevice(&cd))) {
        fprintf(stderr, "TDR[%lu]: CreateDevice failed\n", IterIdx);
        return 1;
    }
    pq.hDevice = cd.hDevice; pq.Priority = D3DDDI_PAGINGQUEUE_PRIORITY_NORMAL;
    if (!NT_SUCCESS(D3DKMTCreatePagingQueue(&pq))) goto cleanup;
    cc.hDevice = cd.hDevice; cc.NodeOrdinal = 0; cc.EngineAffinity = 1;
    if (!NT_SUCCESS(D3DKMTCreateContextVirtual(&cc))) goto cleanup;
    cs.hDevice = cd.hDevice; cs.Info.Type = D3DDDI_MONITORED_FENCE;
    if (!NT_SUCCESS(D3DKMTCreateSynchronizationObject2(&cs))) goto cleanup;
    if (!CreateTestBo(cd.hDevice, pq.hPagingQueue, pq.hSyncObject, 65536, Vc7TierWriteCombined, 16384, 1, 65536, &cmdBo)) {
        goto cleanup;
    }

    ZeroMemory(&pkt, sizeof(pkt));
    pkt.Opcode            = Vc7CmdTestHang;
    pkt.SizeBytes         = sizeof(pkt);
    pkt.u.TestHang.Cookie = 0x54445200UL | IterIdx;

    QueryPerformanceCounter(&t0);
    (void)SubmitPacketsAndWait(cd.hDevice, cc.hContext, cs.hSyncObject, &fenceVal, &cmdBo, &pkt, 1, 10000);
    QueryPerformanceCounter(&t1);

    for (int wait = 0; wait < 20; wait++) {
        QueryWddm2Telemetry(hAdapter, &wPost);
        if (wPost.Node0TdrResetCount > wPre.Node0TdrResetCount) {
            break;
        }
        Sleep(100);
    }

    printf("TDR[%lu/%lu]: elapsed=%.1fms resets=%lu->%lu\n",
           IterIdx + 1, TotalCount, QpcToMs(t0, t1, freq),
           wPre.Node0TdrResetCount, wPost.Node0TdrResetCount);
    fflush(stdout);

    if (wPost.Node0TdrResetCount > wPre.Node0TdrResetCount) {
        rc = 0;
    }

cleanup:
    DestroyTestBo(cd.hDevice, &cmdBo);
    if (cs.hSyncObject != 0) {
        D3DKMT_DESTROYSYNCHRONIZATIONOBJECT ds = { cs.hSyncObject };
        D3DKMTDestroySynchronizationObject(&ds);
    }
    if (cc.hContext != 0) {
        D3DKMT_DESTROYCONTEXT dc = { cc.hContext };
        D3DKMTDestroyContext(&dc);
    }
    if (pq.hPagingQueue != 0) {
        D3DDDI_DESTROYPAGINGQUEUE dpq = { pq.hPagingQueue };
        D3DKMTDestroyPagingQueue(&dpq);
    }
    if (cd.hDevice != 0) {
        D3DKMT_DESTROYDEVICE dd = { cd.hDevice };
        D3DKMTDestroyDevice(&dd);
    }
    return rc;
}

static int
CmdTestTdr(D3DKMT_HANDLE hAdapter, ULONG Count)
{
    VC7_WDDM2_ESCAPE_PACKET wBefore, wAfter;
    ULONG okCount = 0;
    WCHAR exePath[MAX_PATH];

    if (Count == 0 || Count > 50) Count = 5;
    QueryWddm2Telemetry(hAdapter, &wBefore);

    if (GetModuleFileNameW(NULL, exePath, MAX_PATH) == 0) {
        fprintf(stderr, "GetModuleFileNameW failed\n");
        return 1;
    }

    for (ULONG iter = 0; iter < Count; iter++) {
        WCHAR cmdLine[MAX_PATH + 64];
        STARTUPINFOW si;
        PROCESS_INFORMATION pi;
        DWORD exitCode = 1;

        ZeroMemory(&si, sizeof(si));
        si.cb = sizeof(si);
        ZeroMemory(&pi, sizeof(pi));
        _snwprintf_s(cmdLine, _countof(cmdLine), _TRUNCATE, L"\"%s\" test-tdr-one %lu %lu", exePath, iter, Count);

        if (!CreateProcessW(exePath, cmdLine, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi)) {
            fprintf(stderr, "TDR[%lu]: CreateProcessW failed (%lu)\n", iter, GetLastError());
            break;
        }
        if (WaitForSingleObject(pi.hProcess, 25000) == WAIT_OBJECT_0) {
            GetExitCodeProcess(pi.hProcess, &exitCode);
        } else {
            TerminateProcess(pi.hProcess, 1);
        }
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        if (exitCode == 0) {
            okCount++;
        }
    }

    QueryWddm2Telemetry(hAdapter, &wAfter);
    printf("TEST_TDR_SUMMARY: recovered=%lu/%lu totalResets=%lu->%lu\n",
           okCount, Count, wBefore.Node0TdrResetCount, wAfter.Node0TdrResetCount);

    if (okCount == Count && CmdTestMmuTfu(hAdapter) == 0) {
        printf("TEST_TDR: PASS\n");
        return 0;
    }
    printf("TEST_TDR: FAIL\n");
    return 1;
}

/* =========================================================================
 * M2.2 Hardware Silicon Tests (DXBC->SPIR-V->NIR->V3D 7.1 QPU, TBDR, TMU, CSD)
 * ========================================================================= */

static BOOL
QueryUmdAdapterInfo(D3DKMT_HANDLE hAdapter, VC7_UMD_ADAPTER_INFO *OutInfo)
{
    D3DKMT_QUERYADAPTERINFO qai;
    ZeroMemory(&qai, sizeof(qai));
    ZeroMemory(OutInfo, sizeof(*OutInfo));
    qai.hAdapter              = hAdapter;
    qai.Type                  = KMTQAITYPE_UMDRIVERPRIVATE;
    qai.pPrivateDriverData    = OutInfo;
    qai.PrivateDriverDataSize = sizeof(*OutInfo);
    return NT_SUCCESS(D3DKMTQueryAdapterInfo(&qai)) && OutInfo->Magic == VC7_UMD_INFO_MAGIC;
}

static BOOL
UploadQpuStage(VC7_GPU_ARENA *Arena, const VC7_QPU_BINARY *Bin, uint32_t *OutGpuVa)
{
    uint32_t allocBytes = Bin->CodeBytes + 16u; /* >= 8-byte V3D_QPU_PREFETCH_PAD */
    uint8_t *dst = Vc7V3dArenaAlloc(Arena, allocBytes, 16u, OutGpuVa);
    if (dst == NULL || Bin->Code == NULL || Bin->CodeBytes == 0) {
        return FALSE;
    }
    memcpy(dst, Bin->Code, Bin->CodeBytes);
    memset(dst + Bin->CodeBytes, 0, 16u);
    return TRUE;
}

/* Parse raw SHDR/SHEX + ISGN + OSGN out of a fxc.exe DXBC container to test Vc7V3dWrapD3d11TokensToDxbc */
static BOOL
UnwrapAndRewrapDxbc(
    const uint8_t *OrigDxbc,
    uint32_t OrigSize,
    uint8_t **OutWrapped,
    uint32_t *OutWrappedSize
)
{
    uint32_t chunkCount;
    const uint32_t *codeTokens = NULL;
    uint32_t codeDwords = 0;
    VC7_D3D11_SIG_ENTRY inSig[32];
    VC7_D3D11_SIG_ENTRY outSig[32];
    uint32_t inCount = 0, outCount = 0;

    if (OrigSize < 32u || memcmp(OrigDxbc, "DXBC", 4) != 0) {
        return FALSE;
    }
    memcpy(&chunkCount, OrigDxbc + 28, 4);
    for (uint32_t i = 0; i < chunkCount; i++) {
        uint32_t chunkOff = 0, chunkSize = 0;
        if (32u + (i + 1u) * 4u > OrigSize) break;
        memcpy(&chunkOff, OrigDxbc + 32u + i * 4u, 4);
        if (chunkOff + 8u > OrigSize) continue;
        const uint8_t *ch = OrigDxbc + chunkOff;
        memcpy(&chunkSize, ch + 4, 4);
        if (chunkOff + 8u + chunkSize > OrigSize) continue;
        const uint8_t *body = ch + 8;

        if (memcmp(ch, "SHDR", 4) == 0 || memcmp(ch, "SHEX", 4) == 0) {
            codeTokens = (const uint32_t *)body;
            codeDwords = chunkSize / 4u;
        } else if (memcmp(ch, "ISGN", 4) == 0 || memcmp(ch, "OSGN", 4) == 0) {
            BOOL isIn = (memcmp(ch, "ISGN", 4) == 0);
            uint32_t elemCount = 0;
            memcpy(&elemCount, body, 4);
            for (uint32_t e = 0; e < elemCount && e < 32u; e++) {
                const uint8_t *ent = body + 8u + e * 24u;
                VC7_D3D11_SIG_ENTRY s;
                uint32_t sysVal = 0, compType = 0, regIdx = 0;
                ZeroMemory(&s, sizeof(s));
                memcpy(&sysVal,   ent + 8,  4);
                memcpy(&compType, ent + 12, 4);
                memcpy(&regIdx,   ent + 16, 4);
                s.SystemValue           = sysVal;
                s.Register              = regIdx;
                s.Mask                  = ent[20];
                s.RegisterComponentType = (uint8_t)compType;
                if (isIn) {
                    inSig[inCount++] = s;
                } else {
                    outSig[outCount++] = s;
                }
            }
        }
    }

    if (codeTokens == NULL || codeDwords < 2u) {
        return FALSE;
    }
    return Vc7V3dWrapD3d11TokensToDxbc(
        codeTokens, codeDwords,
        inSig, inCount,
        outSig, outCount,
        OutWrapped, OutWrappedSize
    ) ? TRUE : FALSE;
}

typedef struct _VC7_M22_CTX {
    D3DKMT_HANDLE hDevice;
    D3DKMT_HANDLE hPagingQueue;
    D3DKMT_HANDLE hPagingSync;
    D3DKMT_HANDLE hContext;
    D3DKMT_HANDLE hFence;
    UINT64        FenceVal;
    VC7_TEST_BO   CmdBo;
    VC7_TEST_BO   ArenaBo;
    VC7_TEST_BO   QmaBo;
    VC7_TEST_BO   QtsBo;
} VC7_M22_CTX;

static BOOL
InitM22Ctx(D3DKMT_HANDLE hAdapter, SIZE_T ArenaBytes, VC7_M22_CTX *Ctx)
{
    D3DKMT_CREATEDEVICE cd;
    D3DKMT_CREATEPAGINGQUEUE pq;
    D3DKMT_CREATECONTEXTVIRTUAL cc;
    D3DKMT_CREATESYNCHRONIZATIONOBJECT2 cs;
    PVOID ptr = NULL;

    ZeroMemory(Ctx, sizeof(*Ctx));
    ZeroMemory(&cd, sizeof(cd));
    ZeroMemory(&pq, sizeof(pq));
    ZeroMemory(&cc, sizeof(cc));
    ZeroMemory(&cs, sizeof(cs));

    cd.hAdapter = hAdapter;
    if (!NT_SUCCESS(D3DKMTCreateDevice(&cd))) return FALSE;
    Ctx->hDevice = cd.hDevice;

    pq.hDevice  = cd.hDevice;
    pq.Priority = D3DDDI_PAGINGQUEUE_PRIORITY_NORMAL;
    if (!NT_SUCCESS(D3DKMTCreatePagingQueue(&pq))) return FALSE;
    Ctx->hPagingQueue = pq.hPagingQueue;
    Ctx->hPagingSync  = pq.hSyncObject;

    cc.hDevice        = cd.hDevice;
    cc.NodeOrdinal    = 0;
    cc.EngineAffinity = 1;
    if (!NT_SUCCESS(D3DKMTCreateContextVirtual(&cc))) return FALSE;
    Ctx->hContext = cc.hContext;

    cs.hDevice   = cd.hDevice;
    cs.Info.Type = D3DDDI_MONITORED_FENCE;
    cs.Info.MonitoredFence.InitialFenceValue = 0;
    if (!NT_SUCCESS(D3DKMTCreateSynchronizationObject2(&cs))) return FALSE;
    Ctx->hFence = cs.hSyncObject;

    if (!CreateTestBo(Ctx->hDevice, Ctx->hPagingQueue, Ctx->hPagingSync, 65536, Vc7TierWriteCombined, 16384, 1, 65536, &Ctx->CmdBo) ||
        !CreateTestBo(Ctx->hDevice, Ctx->hPagingQueue, Ctx->hPagingSync, ArenaBytes, Vc7TierWriteCombined, (ULONG)(ArenaBytes / 4), 1, (ULONG)ArenaBytes, &Ctx->ArenaBo) ||
        !CreateTestBo(Ctx->hDevice, Ctx->hPagingQueue, Ctx->hPagingSync, 262144, Vc7TierWriteCombined, 65536, 1, 262144, &Ctx->QmaBo) ||
        !CreateTestBo(Ctx->hDevice, Ctx->hPagingQueue, Ctx->hPagingSync, 65536, Vc7TierWriteCombined, 16384, 1, 65536, &Ctx->QtsBo)) {
        return FALSE;
    }

    if (LockTestBo(Ctx->hDevice, &Ctx->QmaBo, &ptr)) {
        ZeroMemory(ptr, 262144);
        UnlockTestBo(Ctx->hDevice, &Ctx->QmaBo);
    }
    if (LockTestBo(Ctx->hDevice, &Ctx->QtsBo, &ptr)) {
        ZeroMemory(ptr, 65536);
        UnlockTestBo(Ctx->hDevice, &Ctx->QtsBo);
    }
    return TRUE;
}

static void
DestroyM22Ctx(VC7_M22_CTX *Ctx)
{
    if (Ctx->hDevice != 0) {
        DestroyTestBo(Ctx->hDevice, &Ctx->QtsBo);
        DestroyTestBo(Ctx->hDevice, &Ctx->QmaBo);
        DestroyTestBo(Ctx->hDevice, &Ctx->ArenaBo);
        DestroyTestBo(Ctx->hDevice, &Ctx->CmdBo);
    }
    if (Ctx->hFence != 0) {
        D3DKMT_DESTROYSYNCHRONIZATIONOBJECT ds = { Ctx->hFence };
        D3DKMTDestroySynchronizationObject(&ds);
    }
    if (Ctx->hContext != 0) {
        D3DKMT_DESTROYCONTEXT dc = { Ctx->hContext };
        D3DKMTDestroyContext(&dc);
    }
    if (Ctx->hPagingQueue != 0) {
        D3DDDI_DESTROYPAGINGQUEUE dpq = { Ctx->hPagingQueue };
        D3DKMTDestroyPagingQueue(&dpq);
    }
    if (Ctx->hDevice != 0) {
        D3DKMT_DESTROYDEVICE dd = { Ctx->hDevice };
        D3DKMTDestroyDevice(&dd);
    }
    ZeroMemory(Ctx, sizeof(*Ctx));
}

typedef struct _TRI_VERTEX {
    float x, y;
    float r, g, b, a;
} TRI_VERTEX;

static BOOL
CheckTriPixels(const uint32_t *Pixels, uint32_t Width, uint32_t ClearBgra, const char *Label)
{
    uint32_t pCorner0 = Pixels[4u * Width + 4u];
    uint32_t pCorner1 = Pixels[250u * Width + 250u];
    uint32_t pRed     = Pixels[40u * Width + 48u];
    uint32_t pGreen   = Pixels[40u * Width + 208u];
    uint32_t pBlue    = Pixels[200u * Width + 128u];
    uint32_t pCenter  = Pixels[100u * Width + 128u];

    /* BGRA8 little-endian uint32: B=bits[0..7], G=bits[8..15], R=bits[16..23], A=bits[24..31] */
    uint32_t rRed   = (pRed   >> 16) & 0xFFu, gRed   = (pRed   >> 8) & 0xFFu, bRed   = pRed   & 0xFFu;
    uint32_t rGrn   = (pGreen >> 16) & 0xFFu, gGrn   = (pGreen >> 8) & 0xFFu, bGrn   = pGreen & 0xFFu;
    uint32_t rBlu   = (pBlue  >> 16) & 0xFFu, gBlu   = (pBlue  >> 8) & 0xFFu, bBlu   = pBlue  & 0xFFu;
    uint32_t rCtr   = (pCenter >> 16) & 0xFFu, gCtr  = (pCenter >> 8) & 0xFFu, bCtr = pCenter & 0xFFu;

    printf("TRI_PIXELS[%s]: corner0=0x%08X corner1=0x%08X TL_red=0x%08X TR_grn=0x%08X BOT_blu=0x%08X CTR=0x%08X\n",
           Label, pCorner0, pCorner1, pRed, pGreen, pBlue, pCenter);

    if (pCorner0 != ClearBgra || pCorner1 != ClearBgra) return FALSE;
    if (!(rRed > 160u && gRed < 100u && bRed < 100u)) return FALSE;
    if (!(gGrn > 160u && rGrn < 100u && bGrn < 100u)) return FALSE;
    if (!(bBlu > 160u && rBlu < 100u && gBlu < 100u)) return FALSE;
    if (!(rCtr > 25u && gCtr > 25u && bCtr > 25u)) return FALSE;
    return TRUE;
}

static int
CmdTestSpirvTri(D3DKMT_HANDLE hAdapter)
{
    VC7_UMD_ADAPTER_INFO umdInfo;
    PVC7_V3D_COMPILER comp = NULL;
    uint32_t *vsSpv = NULL, *fsSpv = NULL;
    uint32_t vsWords = 0, fsWords = 0;
    VC7_COMPILED_GRAPHICS progOrig, prog;
    uint8_t *blob = NULL;
    uint32_t blobBytes = 0;
    VC7_M22_CTX ctx;
    VC7_TEST_BO rtCached, rtPrim;
    VC7_WDDM2_ESCAPE_PACKET wBefore, wAfter;
    char err[256] = { 0 };
    const uint32_t W = 256, H = 256, PITCH = W * 4;
    const uint32_t CLEAR_BGRA = 0xFF102030u;
    int rc = 1;

    ZeroMemory(&progOrig, sizeof(progOrig));
    ZeroMemory(&prog, sizeof(prog));
    ZeroMemory(&ctx, sizeof(ctx));
    ZeroMemory(&rtCached, sizeof(rtCached));
    ZeroMemory(&rtPrim, sizeof(rtPrim));

    QueryWddm2Telemetry(hAdapter, &wBefore);
    if (!QueryUmdAdapterInfo(hAdapter, &umdInfo)) {
        fprintf(stderr, "QueryUmdAdapterInfo failed\n");
        return 1;
    }
    if (!Vc7V3dCompilerCreate(&umdInfo, &comp)) {
        fprintf(stderr, "Vc7V3dCompilerCreate failed\n");
        return 1;
    }

    if (!Vc7V3dDxbcToSpirv(g_VsTriDxbc, (uint32_t)sizeof(g_VsTriDxbc), &vsSpv, &vsWords, err, sizeof(err)) ||
        !Vc7V3dDxbcToSpirv(g_PsTriDxbc, (uint32_t)sizeof(g_PsTriDxbc), &fsSpv, &fsWords, err, sizeof(err))) {
        fprintf(stderr, "Vc7V3dDxbcToSpirv failed: %s\n", err);
        goto cleanup;
    }

    VC7_FS_COMPILE_KEY fsKey;
    ZeroMemory(&fsKey, sizeof(fsKey));
    fsKey.CbufMask = 0x1;
    fsKey.SamplerIs32b = 0xFFFFFFFFu;

    if (!Vc7V3dCompileGraphicsSpirv(comp, vsSpv, vsWords, "main", fsSpv, fsWords, "main", &fsKey, &progOrig, err, sizeof(err))) {
        fprintf(stderr, "Vc7V3dCompileGraphicsSpirv failed: %s\n", err);
        goto cleanup;
    }

    /* Verify binary cache serialize / CRC corruption check / deserialize roundtrip */
    if (!Vc7V3dSerializeGraphics(&progOrig, &blob, &blobBytes) || blobBytes < 64u) {
        fprintf(stderr, "Vc7V3dSerializeGraphics failed\n");
        goto cleanup;
    }
    blob[blobBytes - 1u] ^= 0x5Au;
    if (Vc7V3dDeserializeGraphics(blob, blobBytes, &prog)) {
        fprintf(stderr, "Vc7V3dDeserializeGraphics accepted corrupted CRC!\n");
        goto cleanup;
    }
    blob[blobBytes - 1u] ^= 0x5Au;
    if (!Vc7V3dDeserializeGraphics(blob, blobBytes, &prog)) {
        fprintf(stderr, "Vc7V3dDeserializeGraphics failed on valid blob\n");
        goto cleanup;
    }
    Vc7V3dFreeGraphics(&progOrig);
    printf("SPIRV_TRI_COMPILE: coord=%uB vs=%uB fs=%uB blob=%uB (CRC roundtrip PASS)\n",
           prog.Coord.CodeBytes, prog.Vs.CodeBytes, prog.Fs.CodeBytes, blobBytes);

    if (!InitM22Ctx(hAdapter, 2u * 1024u * 1024u, &ctx)) {
        fprintf(stderr, "InitM22Ctx failed\n");
        goto cleanup;
    }
    if (!CreateTestBoEx(ctx.hDevice, ctx.hPagingQueue, ctx.hPagingSync, (SIZE_T)PITCH * H, Vc7TierCachedReadback, VC7_ALLOC_FLAG_RENDER_TARGET, W, H, PITCH, &rtCached) ||
        !CreateTestBoEx(ctx.hDevice, ctx.hPagingQueue, ctx.hPagingSync, (SIZE_T)PITCH * H, Vc7TierWriteCombined, VC7_ALLOC_FLAG_PRIMARY | VC7_ALLOC_FLAG_RENDER_TARGET, W, H, PITCH, &rtPrim)) {
        fprintf(stderr, "Failed to create RT BOs\n");
        goto cleanup;
    }

    for (int targetIdx = 0; targetIdx < 2; targetIdx++) {
        VC7_TEST_BO *rtBo = (targetIdx == 0) ? &rtCached : &rtPrim;
        BOOL isCached = (targetIdx == 0);
        PVOID ptr = NULL;
        VC7_GPU_ARENA arena;
        uint32_t coordVa = 0, vsVa = 0, fsVa = 0, vbVa = 0;
        VC7_PASS_BUILDER pass;
        VC7_RT_DESC rtDesc;
        VC7_DRAW_CALL draw;
        VC7_CMD_PACKET pkt;
        NTSTATUS st;

        /* Poison destination */
        if (!LockTestBo(ctx.hDevice, rtBo, &ptr)) goto cleanup;
        for (uint32_t i = 0; i < W * H; i++) ((uint32_t *)ptr)[i] = 0xDEADC0DEu;
        UnlockTestBo(ctx.hDevice, rtBo);

        if (!LockTestBo(ctx.hDevice, &ctx.ArenaBo, &ptr)) goto cleanup;
        ZeroMemory(ptr, 256u * 1024u);
        arena.CpuBase   = (uint8_t *)ptr;
        arena.GpuVaBase = (uint32_t)ctx.ArenaBo.GpuVa;
        arena.Capacity  = 2u * 1024u * 1024u;
        arena.Offset    = 0;

        if (!UploadQpuStage(&arena, &prog.Coord, &coordVa) ||
            !UploadQpuStage(&arena, &prog.Vs,    &vsVa) ||
            !UploadQpuStage(&arena, &prog.Fs,    &fsVa)) {
            UnlockTestBo(ctx.hDevice, &ctx.ArenaBo);
            goto cleanup;
        }

        TRI_VERTEX *vb = (TRI_VERTEX *)Vc7V3dArenaAlloc(&arena, 3u * sizeof(TRI_VERTEX), 16u, &vbVa);
        if (!vb) { UnlockTestBo(ctx.hDevice, &ctx.ArenaBo); goto cleanup; }
        vb[0] = (TRI_VERTEX){ -0.8f,  0.8f, 1.0f, 0.0f, 0.0f, 1.0f }; /* Top-Left Red */
        vb[1] = (TRI_VERTEX){  0.8f,  0.8f, 0.0f, 1.0f, 0.0f, 1.0f }; /* Top-Right Green */
        vb[2] = (TRI_VERTEX){  0.0f, -0.8f, 0.0f, 0.0f, 1.0f, 1.0f }; /* Bottom-Center Blue */

        ZeroMemory(&rtDesc, sizeof(rtDesc));
        rtDesc.GpuVa          = (uint32_t)rtBo->GpuVa;
        rtDesc.Width          = W;
        rtDesc.Height         = H;
        rtDesc.StrideBytes    = PITCH;
        rtDesc.Tiling         = 0; /* V3D_TILING_RASTER */
        rtDesc.Format         = VC7_FMT_B8G8R8A8_UNORM;
        rtDesc.LoadExisting   = false;
        rtDesc.StoreResult    = true;
        rtDesc.ClearColorRgba = CLEAR_BGRA;

        if (!Vc7V3dPassBegin(&pass, &arena, &rtDesc, NULL)) {
            UnlockTestBo(ctx.hDevice, &ctx.ArenaBo);
            goto cleanup;
        }

        ZeroMemory(&draw, sizeof(draw));
        draw.Program              = &prog;
        draw.CoordCodeGpuVa       = coordVa;
        draw.VsCodeGpuVa          = vsVa;
        draw.FsCodeGpuVa          = fsVa;
        draw.Viewport.TopLeftX    = 0.0f;
        draw.Viewport.TopLeftY    = 0.0f;
        draw.Viewport.Width       = (float)W;
        draw.Viewport.Height      = (float)H;
        draw.Viewport.MinDepth    = 0.0f;
        draw.Viewport.MaxDepth    = 1.0f;
        draw.Viewport.FlipYForD3d = true;
        draw.Scissor.Right        = W;
        draw.Scissor.Bottom       = H;
        draw.Raster.CullMode      = VC7_CULL_NONE;
        draw.Raster.DepthClipEnable = true;
        draw.Blend.WriteMask      = 0xFu;
        draw.Topology             = VC7_PRIM_TRIANGLES;
        draw.IndexOrVertexCount   = 3;
        draw.InstanceCount        = 1;
        draw.AttrCount            = 2;
        draw.Attrs[0].Location        = 0;
        draw.Attrs[0].BufferGpuVa     = vbVa;
        draw.Attrs[0].BufferSizeBytes = 3u * sizeof(TRI_VERTEX);
        draw.Attrs[0].OffsetBytes     = 0;
        draw.Attrs[0].StrideBytes     = sizeof(TRI_VERTEX);
        draw.Attrs[0].Format          = VC7_VFMT_R32G32_FLOAT;
        draw.Attrs[1].Location        = 1;
        draw.Attrs[1].BufferGpuVa     = vbVa;
        draw.Attrs[1].BufferSizeBytes = 3u * sizeof(TRI_VERTEX);
        draw.Attrs[1].OffsetBytes     = 8;
        draw.Attrs[1].StrideBytes     = sizeof(TRI_VERTEX);
        draw.Attrs[1].Format          = VC7_VFMT_R32G32B32A32_FLOAT;

        if (!Vc7V3dPassEmitDraw(&pass, &draw) ||
            !Vc7V3dPassEnd(&pass, (uint32_t)ctx.QmaBo.GpuVa, 262144u, (uint32_t)ctx.QtsBo.GpuVa, isCached ? true : false, &pkt)) {
            UnlockTestBo(ctx.hDevice, &ctx.ArenaBo);
            goto cleanup;
        }
        UnlockTestBo(ctx.hDevice, &ctx.ArenaBo);

        st = SubmitPacketsAndWait(ctx.hDevice, ctx.hContext, ctx.hFence, &ctx.FenceVal, &ctx.CmdBo, &pkt, 1, 5000);
        if (!NT_SUCCESS(st)) {
            fprintf(stderr, "SPIRV_TRI submit[%d] failed: 0x%08lX\n", targetIdx, (unsigned long)st);
            goto cleanup;
        }

        if (!LockTestBo(ctx.hDevice, rtBo, &ptr)) goto cleanup;
        BOOL ok = CheckTriPixels((const uint32_t *)ptr, W, CLEAR_BGRA, isCached ? "Seg2_Cached" : "Seg1_Primary");
        UnlockTestBo(ctx.hDevice, rtBo);
        if (!ok) {
            fprintf(stderr, "SPIRV_TRI pixel verification FAILED on target %d\n", targetIdx);
            goto cleanup;
        }
    }

    QueryWddm2Telemetry(hAdapter, &wAfter);
    printf("TEST_SPIRV_TRI_STATS: clJobs=%llu->%llu mmuFaults=%llu->%llu\n",
           (unsigned long long)wBefore.Node0ClJobs, (unsigned long long)wAfter.Node0ClJobs,
           (unsigned long long)wBefore.MmuFaultCount, (unsigned long long)wAfter.MmuFaultCount);

    if (wAfter.MmuFaultCount == wBefore.MmuFaultCount && wAfter.Node0ClJobs >= wBefore.Node0ClJobs + 2ULL) {
        printf("TEST_SPIRV_TRI: PASS\n");
        rc = 0;
    } else {
        printf("TEST_SPIRV_TRI: FAIL\n");
    }

cleanup:
    if (ctx.hDevice != 0) {
        DestroyTestBo(ctx.hDevice, &rtPrim);
        DestroyTestBo(ctx.hDevice, &rtCached);
    }
    DestroyM22Ctx(&ctx);
    Vc7V3dFreeBuffer(blob);
    Vc7V3dFreeBuffer(vsSpv);
    Vc7V3dFreeBuffer(fsSpv);
    Vc7V3dFreeGraphics(&progOrig);
    Vc7V3dFreeGraphics(&prog);
    Vc7V3dCompilerDestroy(comp);
    return rc;
}

typedef struct _QUAD3D_VERTEX {
    float x, y, z;
    float u, v;
} QUAD3D_VERTEX;

typedef struct _QUAD3D_INST {
    float offX, offY, scaleX, scaleY;
    float r, g, b, a;
} QUAD3D_INST;

static int
CmdTestDxbc3d(D3DKMT_HANDLE hAdapter)
{
    VC7_UMD_ADAPTER_INFO umdInfo;
    PVC7_V3D_COMPILER comp = NULL;
    uint8_t *vsWrap = NULL, *fsWrap = NULL;
    uint32_t vsWrapSz = 0, fsWrapSz = 0;
    VC7_COMPILED_GRAPHICS prog;
    VC7_M22_CTX ctx;
    VC7_TEST_BO rtBo, dsBo, texBo;
    VC7_IMAGE_LAYOUT texLayout, dsLayout;
    VC7_WDDM2_ESCAPE_PACKET wBefore, wAfter;
    char err[256] = { 0 };
    const uint32_t W = 256, H = 256, PITCH = W * 4;
    const uint32_t CLEAR_BGRA = 0xFF102030u;
    uint32_t *texLinear = NULL;
    int rc = 1;

    ZeroMemory(&prog, sizeof(prog));
    ZeroMemory(&ctx, sizeof(ctx));
    ZeroMemory(&rtBo, sizeof(rtBo));
    ZeroMemory(&dsBo, sizeof(dsBo));
    ZeroMemory(&texBo, sizeof(texBo));

    QueryWddm2Telemetry(hAdapter, &wBefore);
    if (!QueryUmdAdapterInfo(hAdapter, &umdInfo) || !Vc7V3dCompilerCreate(&umdInfo, &comp)) {
        fprintf(stderr, "CompilerCreate failed\n");
        return 1;
    }

    /* Exercise D3D11 UMD unwrapped token + ISGN/OSGN wrapper -> DXBC -> SPIR-V -> NIR -> V3D 7.1 */
    if (!UnwrapAndRewrapDxbc(g_Vs3dDxbc, (uint32_t)sizeof(g_Vs3dDxbc), &vsWrap, &vsWrapSz) ||
        !UnwrapAndRewrapDxbc(g_Ps3dDxbc, (uint32_t)sizeof(g_Ps3dDxbc), &fsWrap, &fsWrapSz)) {
        fprintf(stderr, "UnwrapAndRewrapDxbc failed\n");
        goto cleanup;
    }

    VC7_FS_COMPILE_KEY fsKey;
    ZeroMemory(&fsKey, sizeof(fsKey));
    fsKey.CbufMask = 0x1;
    fsKey.SamplerIs32b = 0xFFFFFFFFu;
    if (!Vc7V3dCompileGraphicsDxbc(comp, vsWrap, vsWrapSz, fsWrap, fsWrapSz, &fsKey, &prog, err, sizeof(err))) {
        fprintf(stderr, "Vc7V3dCompileGraphicsDxbc failed: %s\n", err);
        goto cleanup;
    }
    printf("DXBC_3D_COMPILE: coord=%uB vs=%uB fs=%uB vsUbos=%u fsTex=%u fsSamp=%u fsIn=%u csVattr=[%u,%u,%u,%u] vsVattr=[%u,%u,%u,%u]\n",
           prog.Coord.CodeBytes, prog.Vs.CodeBytes, prog.Fs.CodeBytes,
           prog.Vs.UboCount, prog.Fs.TexCount, prog.Fs.SampCount, prog.Fs.FsNumInputs,
           prog.Coord.VattrSizes[0], prog.Coord.VattrSizes[1], prog.Coord.VattrSizes[2], prog.Coord.VattrSizes[3],
           prog.Vs.VattrSizes[0], prog.Vs.VattrSizes[1], prog.Vs.VattrSizes[2], prog.Vs.VattrSizes[3]);

    if (!Vc7V3dComputeImageLayout(64, 64, 1, VC7_FMT_R8G8B8A8_UNORM, true, &texLayout) ||
        !Vc7V3dComputeImageLayout(W, H, 1, VC7_FMT_D24_UNORM_S8_UINT, true, &dsLayout)) {
        fprintf(stderr, "ComputeImageLayout failed\n");
        goto cleanup;
    }

    if (!InitM22Ctx(hAdapter, 2u * 1024u * 1024u, &ctx)) goto cleanup;
    if (!CreateTestBoEx(ctx.hDevice, ctx.hPagingQueue, ctx.hPagingSync, (SIZE_T)PITCH * H, Vc7TierCachedReadback, VC7_ALLOC_FLAG_RENDER_TARGET, W, H, PITCH, &rtBo) ||
        !CreateTestBo(ctx.hDevice, ctx.hPagingQueue, ctx.hPagingSync, dsLayout.TotalBytes, Vc7TierWriteCombined, W, H, dsLayout.Slices[0].Stride, &dsBo) ||
        !CreateTestBo(ctx.hDevice, ctx.hPagingQueue, ctx.hPagingSync, texLayout.TotalBytes, Vc7TierWriteCombined, 64, 64, texLayout.Slices[0].Stride, &texBo)) {
        fprintf(stderr, "CreateTestBo(rt/ds/tex) failed\n");
        goto cleanup;
    }

    /* Build 64x64 4-quadrant RGBA8 texture: TL=Red, TR=Green, BL=Blue, BR=Yellow */
    texLinear = (uint32_t *)malloc(64u * 64u * 4u);
    if (!texLinear) goto cleanup;
    for (uint32_t y = 0; y < 64u; y++) {
        for (uint32_t x = 0; x < 64u; x++) {
            uint32_t c;
            if (y < 32u && x < 32u)      c = 0xFF0000FFu; /* RGBA Red */
            else if (y < 32u && x >= 32u) c = 0xFF00FF00u; /* RGBA Green */
            else if (y >= 32u && x < 32u) c = 0xFFFF0000u; /* RGBA Blue */
            else                          c = 0xFF00FFFFu; /* RGBA Yellow */
            texLinear[y * 64u + x] = c;
        }
    }
    {
        PVOID ptr = NULL;
        if (!LockTestBo(ctx.hDevice, &texBo, &ptr)) goto cleanup;
        ZeroMemory(ptr, texLayout.TotalBytes);
        Vc7V3dUploadTiledTexture(ptr, &texLayout, 0, texLinear, 64u * 4u);
        UnlockTestBo(ctx.hDevice, &texBo);
    }

    /* Poison RT */
    {
        PVOID ptr = NULL;
        if (!LockTestBo(ctx.hDevice, &rtBo, &ptr)) goto cleanup;
        for (uint32_t i = 0; i < W * H; i++) ((uint32_t *)ptr)[i] = 0xDEADC0DEu;
        UnlockTestBo(ctx.hDevice, &rtBo);
    }

    /* PASS 1: Depth (D24S8 LESS) + 16-bit & 32-bit Indexed + TMU Textured Quads + CBuffer MVP */
    {
        PVOID ptr = NULL;
        VC7_GPU_ARENA arena;
        uint32_t coordVa = 0, vsVa = 0, fsVa = 0;
        uint32_t cbVa = 0, texStateVa = 0, sampStateVa = 0;
        uint32_t vbBackVa = 0, vbFrontVa = 0, vbBehindVa = 0;
        uint32_t ib16Va = 0, ib32Va = 0;
        uint32_t inst1Va = 0, inst2Va = 0, inst3Va = 0;
        VC7_PASS_BUILDER pass;
        VC7_RT_DESC rtDesc;
        VC7_DS_DESC dsDesc;
        VC7_DRAW_CALL draw;
        VC7_CMD_PACKET pkt;

        if (!LockTestBo(ctx.hDevice, &ctx.ArenaBo, &ptr)) goto cleanup;
        ZeroMemory(ptr, 256u * 1024u);
        arena.CpuBase   = (uint8_t *)ptr;
        arena.GpuVaBase = (uint32_t)ctx.ArenaBo.GpuVa;
        arena.Capacity  = 2u * 1024u * 1024u;
        arena.Offset    = 0;

        if (!UploadQpuStage(&arena, &prog.Coord, &coordVa) ||
            !UploadQpuStage(&arena, &prog.Vs,    &vsVa) ||
            !UploadQpuStage(&arena, &prog.Fs,    &fsVa)) {
            UnlockTestBo(ctx.hDevice, &ctx.ArenaBo);
            goto cleanup;
        }

        /* Identity MVP matrix in cbuffer b0 */
        float *mvp = (float *)Vc7V3dArenaAlloc(&arena, 64u, 16u, &cbVa);
        ZeroMemory(mvp, 64u);
        mvp[0] = 1.0f; mvp[5] = 1.0f; mvp[10] = 1.0f; mvp[15] = 1.0f;

        /* Pack V3D 7.1 TMU Texture & Sampler descriptors */
        uint8_t *texState  = Vc7V3dArenaAlloc(&arena, 32u, 32u, &texStateVa);
        uint8_t *sampState = Vc7V3dArenaAlloc(&arena, 32u, 32u, &sampStateVa);
        Vc7V3dPackTextureState71(&texLayout, (uint32_t)texBo.GpuVa, 0, 1, texState);
        Vc7V3dPackSamplerState71(true, true, true, VC7_WRAP_CLAMP, VC7_WRAP_CLAMP, VC7_WRAP_CLAMP, 0.0f, 0.0f, 0.0f, NULL, sampState);

        /* Unit quad vertices at z=0.7 (back), z=0.3 (front), z=0.9 (behind front) */
        QUAD3D_VERTEX *vbBack   = (QUAD3D_VERTEX *)Vc7V3dArenaAlloc(&arena, 4u * sizeof(QUAD3D_VERTEX), 16u, &vbBackVa);
        QUAD3D_VERTEX *vbFront  = (QUAD3D_VERTEX *)Vc7V3dArenaAlloc(&arena, 4u * sizeof(QUAD3D_VERTEX), 16u, &vbFrontVa);
        QUAD3D_VERTEX *vbBehind = (QUAD3D_VERTEX *)Vc7V3dArenaAlloc(&arena, 4u * sizeof(QUAD3D_VERTEX), 16u, &vbBehindVa);
        const float qx[4] = { -1.0f, 1.0f, 1.0f, -1.0f };
        const float qy[4] = {  1.0f, 1.0f, -1.0f, -1.0f };
        const float qu[4] = {  0.0f, 1.0f,  1.0f,  0.0f };
        const float qv[4] = {  0.0f, 0.0f,  1.0f,  1.0f };
        for (int i = 0; i < 4; i++) {
            vbBack[i]   = (QUAD3D_VERTEX){ qx[i], qy[i], 0.7f, qu[i], qv[i] };
            vbFront[i]  = (QUAD3D_VERTEX){ qx[i], qy[i], 0.3f, qu[i], qv[i] };
            vbBehind[i] = (QUAD3D_VERTEX){ qx[i], qy[i], 0.9f, qu[i], qv[i] };
        }

        uint16_t *ib16 = (uint16_t *)Vc7V3dArenaAlloc(&arena, 16u, 16u, &ib16Va);
        ib16[0] = 0; ib16[1] = 1; ib16[2] = 2; ib16[3] = 0; ib16[4] = 2; ib16[5] = 3;
        uint32_t *ib32 = (uint32_t *)Vc7V3dArenaAlloc(&arena, 32u, 16u, &ib32Va);
        ib32[0] = 0; ib32[1] = 1; ib32[2] = 2; ib32[3] = 0; ib32[4] = 2; ib32[5] = 3;

        QUAD3D_INST *i1 = (QUAD3D_INST *)Vc7V3dArenaAlloc(&arena, sizeof(QUAD3D_INST), 16u, &inst1Va);
        QUAD3D_INST *i2 = (QUAD3D_INST *)Vc7V3dArenaAlloc(&arena, sizeof(QUAD3D_INST), 16u, &inst2Va);
        QUAD3D_INST *i3 = (QUAD3D_INST *)Vc7V3dArenaAlloc(&arena, sizeof(QUAD3D_INST), 16u, &inst3Va);
        *i1 = (QUAD3D_INST){ -0.2f,  0.2f, 0.6f, 0.6f, 1.0f, 1.0f, 1.0f, 1.0f }; /* NDC [-0.8..0.4, -0.4..0.8] -> px [25..179, 25..179] */
        *i2 = (QUAD3D_INST){  0.3f, -0.3f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 1.0f }; /* NDC [-0.2..0.8, -0.8..0.2] -> px [102..230, 102..230] */
        *i3 = (QUAD3D_INST){  0.3f, -0.3f, 0.5f, 0.5f, 1.0f, 0.0f, 1.0f, 1.0f }; /* Same footprint at z=0.9: MUST be occluded */

        ZeroMemory(&rtDesc, sizeof(rtDesc));
        rtDesc.GpuVa          = (uint32_t)rtBo.GpuVa;
        rtDesc.Width          = W;
        rtDesc.Height         = H;
        rtDesc.StrideBytes    = PITCH;
        rtDesc.Tiling         = 0;
        rtDesc.Format         = VC7_FMT_B8G8R8A8_UNORM;
        rtDesc.LoadExisting   = false;
        rtDesc.StoreResult    = true;
        rtDesc.ClearColorRgba = CLEAR_BGRA;

        ZeroMemory(&dsDesc, sizeof(dsDesc));
        dsDesc.Enabled               = true;
        dsDesc.GpuVa                 = (uint32_t)dsBo.GpuVa;
        dsDesc.PaddedHeightUifBlocks = dsLayout.Slices[0].PaddedHeightUifBlocks;
        dsDesc.Tiling                = dsLayout.Slices[0].Tiling;
        dsDesc.Format                = VC7_FMT_D24_UNORM_S8_UINT;
        dsDesc.LoadExisting          = false;
        dsDesc.StoreResult           = true;
        dsDesc.ClearDepth            = 1.0f;
        dsDesc.ClearStencil          = 0;

        if (!Vc7V3dPassBegin(&pass, &arena, &rtDesc, &dsDesc)) {
            UnlockTestBo(ctx.hDevice, &ctx.ArenaBo);
            goto cleanup;
        }

        ZeroMemory(&draw, sizeof(draw));
        draw.Program                 = &prog;
        draw.CoordCodeGpuVa          = coordVa;
        draw.VsCodeGpuVa             = vsVa;
        draw.FsCodeGpuVa             = fsVa;
        draw.Viewport.Width          = (float)W;
        draw.Viewport.Height         = (float)H;
        draw.Viewport.MinDepth       = 0.0f;
        draw.Viewport.MaxDepth       = 1.0f;
        draw.Viewport.FlipYForD3d    = true;
        draw.Scissor.Right           = W;
        draw.Scissor.Bottom          = H;
        draw.Raster.CullMode         = VC7_CULL_NONE;
        draw.Raster.DepthClipEnable  = true;
        draw.Depth.DepthTestEnable   = true;
        draw.Depth.DepthWriteEnable  = true;
        draw.Depth.DepthFunc         = VC7_CMP_LESS;
        draw.Blend.WriteMask         = 0xFu;
        draw.VsBindings.UboGpuVa[0]  = cbVa;
        draw.VsBindings.UboSize[0]   = 64u;
        draw.FsBindings.Textures[0].StateGpuVa = texStateVa;
        draw.FsBindings.Textures[0].Width      = 64u;
        draw.FsBindings.Textures[0].Height     = 64u;
        draw.FsBindings.Textures[0].Depth      = 1u;
        draw.FsBindings.Textures[0].MipLevels  = 1u;
        draw.FsBindings.Samplers[0].StateGpuVa = sampStateVa;
        draw.Topology                = VC7_PRIM_TRIANGLES;
        draw.Indexed                 = true;
        draw.IndexOrVertexCount      = 6;
        draw.InstanceCount           = 1;
        draw.AttrCount               = 4;
        draw.Attrs[0] = (VC7_VERTEX_ATTR){ 0, vbBackVa, 4u * sizeof(QUAD3D_VERTEX), 0,  sizeof(QUAD3D_VERTEX), 0, VC7_VFMT_R32G32B32_FLOAT };
        draw.Attrs[1] = (VC7_VERTEX_ATTR){ 1, vbBackVa, 4u * sizeof(QUAD3D_VERTEX), 12, sizeof(QUAD3D_VERTEX), 0, VC7_VFMT_R32G32_FLOAT };
        draw.Attrs[2] = (VC7_VERTEX_ATTR){ 2, inst1Va,  sizeof(QUAD3D_INST),        0,  sizeof(QUAD3D_INST),   1, VC7_VFMT_R32G32B32A32_FLOAT };
        draw.Attrs[3] = (VC7_VERTEX_ATTR){ 3, inst1Va,  sizeof(QUAD3D_INST),        16, sizeof(QUAD3D_INST),   1, VC7_VFMT_R32G32B32A32_FLOAT };

        /* Draw 1: 16-bit indexed back quad at z=0.7 */
        draw.Index32Bit           = false;
        draw.IndexBufferGpuVa     = ib16Va;
        draw.IndexBufferSizeBytes = 12u;
        if (!Vc7V3dPassEmitDraw(&pass, &draw)) { UnlockTestBo(ctx.hDevice, &ctx.ArenaBo); goto cleanup; }

        /* Draw 2: 32-bit indexed front quad at z=0.3 */
        draw.Index32Bit           = true;
        draw.IndexBufferGpuVa     = ib32Va;
        draw.IndexBufferSizeBytes = 24u;
        draw.Attrs[0].BufferGpuVa = vbFrontVa;
        draw.Attrs[1].BufferGpuVa = vbFrontVa;
        draw.Attrs[2].BufferGpuVa = inst2Va;
        draw.Attrs[3].BufferGpuVa = inst2Va;
        if (!Vc7V3dPassEmitDraw(&pass, &draw)) { UnlockTestBo(ctx.hDevice, &ctx.ArenaBo); goto cleanup; }

        /* Draw 3: 16-bit indexed quad at z=0.9 behind Draw 2 (must be occluded!) */
        draw.Index32Bit           = false;
        draw.IndexBufferGpuVa     = ib16Va;
        draw.IndexBufferSizeBytes = 12u;
        draw.Attrs[0].BufferGpuVa = vbBehindVa;
        draw.Attrs[1].BufferGpuVa = vbBehindVa;
        draw.Attrs[2].BufferGpuVa = inst3Va;
        draw.Attrs[3].BufferGpuVa = inst3Va;
        if (!Vc7V3dPassEmitDraw(&pass, &draw) ||
            !Vc7V3dPassEnd(&pass, (uint32_t)ctx.QmaBo.GpuVa, 262144u, (uint32_t)ctx.QtsBo.GpuVa, true, &pkt)) {
            UnlockTestBo(ctx.hDevice, &ctx.ArenaBo);
            goto cleanup;
        }
        UnlockTestBo(ctx.hDevice, &ctx.ArenaBo);

        NTSTATUS st = SubmitPacketsAndWait(ctx.hDevice, ctx.hContext, ctx.hFence, &ctx.FenceVal, &ctx.CmdBo, &pkt, 1, 5000);
        if (!NT_SUCCESS(st)) {
            fprintf(stderr, "DXBC_3D Pass 1 failed: 0x%08lX\n", (unsigned long)st);
            goto cleanup;
        }

        /* PASS 2: LoadExisting + Hardware TLB Alpha Blending + 4x Instancing */
        if (!LockTestBo(ctx.hDevice, &ctx.ArenaBo, &ptr)) goto cleanup;
        arena.CpuBase = (uint8_t *)ptr;
        /* Reuse already-uploaded shaders/cb/tex/samp/vbFront/ib16 from Pass 1, allocate 4 instances */
        uint32_t inst4Va = 0;
        QUAD3D_INST *i4 = (QUAD3D_INST *)Vc7V3dArenaAlloc(&arena, 4u * sizeof(QUAD3D_INST), 16u, &inst4Va);
        /* 4 corner overlays (alpha = 0.5f), placed cleanly at (16,240), (240,16), (240,240), (16,16) */
        i4[0] = (QUAD3D_INST){ -0.85f, -0.85f, 0.12f, 0.12f, 1.0f, 1.0f, 1.0f, 0.5f }; /* BL corner: px [4..35, 221..252] */
        i4[1] = (QUAD3D_INST){  0.85f,  0.85f, 0.12f, 0.12f, 1.0f, 1.0f, 1.0f, 0.5f }; /* TR corner: px [221..252, 4..35] */
        i4[2] = (QUAD3D_INST){  0.85f, -0.85f, 0.12f, 0.12f, 1.0f, 1.0f, 1.0f, 0.5f }; /* BR corner: px [221..252, 221..252] */
        i4[3] = (QUAD3D_INST){ -0.85f,  0.85f, 0.12f, 0.12f, 1.0f, 1.0f, 1.0f, 0.5f }; /* TL corner: px [4..35, 4..35] */

        rtDesc.LoadExisting = true;
        dsDesc.Enabled      = false;
        if (!Vc7V3dPassBegin(&pass, &arena, &rtDesc, &dsDesc)) {
            UnlockTestBo(ctx.hDevice, &ctx.ArenaBo);
            goto cleanup;
        }

        draw.Depth.DepthTestEnable  = false;
        draw.Depth.DepthWriteEnable = false;
        draw.Blend.Enabled          = true;
        draw.Blend.ColorOp          = VC7_BOP_ADD;
        draw.Blend.SrcColor         = VC7_BF_SRC_ALPHA;
        draw.Blend.DstColor         = VC7_BF_INV_SRC_ALPHA;
        draw.Blend.AlphaOp          = VC7_BOP_ADD;
        draw.Blend.SrcAlpha         = VC7_BF_ONE;
        draw.Blend.DstAlpha         = VC7_BF_ZERO;
        draw.Blend.WriteMask        = 0xFu;
        draw.Index32Bit             = false;
        draw.IndexBufferGpuVa       = ib16Va;
        draw.IndexBufferSizeBytes   = 12u;
        draw.Attrs[0].BufferGpuVa   = vbFrontVa;
        draw.Attrs[1].BufferGpuVa   = vbFrontVa;
        draw.Attrs[2] = (VC7_VERTEX_ATTR){ 2, inst4Va, 4u * sizeof(QUAD3D_INST), 0,  sizeof(QUAD3D_INST), 1, VC7_VFMT_R32G32B32A32_FLOAT };
        draw.Attrs[3] = (VC7_VERTEX_ATTR){ 3, inst4Va, 4u * sizeof(QUAD3D_INST), 16, sizeof(QUAD3D_INST), 1, VC7_VFMT_R32G32B32A32_FLOAT };
        draw.InstanceCount          = 4;
        draw.StartInstance          = 0;

        if (!Vc7V3dPassEmitDraw(&pass, &draw) ||
            !Vc7V3dPassEnd(&pass, (uint32_t)ctx.QmaBo.GpuVa, 262144u, (uint32_t)ctx.QtsBo.GpuVa, true, &pkt)) {
            UnlockTestBo(ctx.hDevice, &ctx.ArenaBo);
            goto cleanup;
        }
        UnlockTestBo(ctx.hDevice, &ctx.ArenaBo);

        st = SubmitPacketsAndWait(ctx.hDevice, ctx.hContext, ctx.hFence, &ctx.FenceVal, &ctx.CmdBo, &pkt, 1, 5000);
        if (!NT_SUCCESS(st)) {
            fprintf(stderr, "DXBC_3D Pass 2 failed: 0x%08lX\n", (unsigned long)st);
            goto cleanup;
        }
    }

    /* Verify Pass 1 (TMU UV orientation + Z-buffer occlusion) & Pass 2 (4x instancing + 50% alpha blend) */
    {
        PVOID ptr = NULL;
        if (!LockTestBo(ctx.hDevice, &rtBo, &ptr)) goto cleanup;
        const uint32_t *px = (const uint32_t *)ptr;
        uint32_t pBackRed   = px[45u  * W + 45u];   /* Draw 1 TL quadrant -> Red */
        uint32_t pBackGrn   = px[45u  * W + 150u];  /* Draw 1 TR quadrant -> Green */
        uint32_t pBackBlu   = px[150u * W + 45u];   /* Draw 1 BL quadrant -> Blue */
        uint32_t pFrontOvl  = px[130u * W + 130u];  /* Overlap: Draw 2 z=0.3 beats Draw 1 z=0.7 & Draw 3 z=0.9 -> 50% Red */
        uint32_t pBlend0    = px[228u * W + 12u];   /* Inst 0 TL red blended 50% over 0x102030 -> R~136 G~16 B~24 */
        uint32_t pBlend1    = px[12u  * W + 228u];  /* Inst 1 TL red blended 50% over 0x102030 */
        uint32_t pBlend2    = px[234u * W + 234u];  /* Inst 2 TL red (outside Draw 2 [102..230]) blended 50% over 0x102030 */
        uint32_t pBlend3    = px[12u  * W + 12u];   /* Inst 3 TL red blended 50% over 0x102030 */
        UnlockTestBo(ctx.hDevice, &rtBo);

        printf("DXBC_3D_PIXELS: backR=0x%08X backG=0x%08X backB=0x%08X frontZ=0x%08X blend=[0x%08X 0x%08X 0x%08X 0x%08X]\n",
               pBackRed, pBackGrn, pBackBlu, pFrontOvl, pBlend0, pBlend1, pBlend2, pBlend3);

        BOOL ok = TRUE;
        if (((pBackRed >> 16) & 0xFFu) < 230u || ((pBackRed >> 8) & 0xFFu) > 15u || (pBackRed & 0xFFu) > 15u) ok = FALSE;
        if (((pBackGrn >> 8)  & 0xFFu) < 230u || ((pBackGrn >> 16) & 0xFFu) > 15u || (pBackGrn & 0xFFu) > 15u) ok = FALSE;
        if ((pBackBlu & 0xFFu) < 230u || ((pBackBlu >> 16) & 0xFFu) > 15u || ((pBackBlu >> 8) & 0xFFu) > 15u) ok = FALSE;
        /* Front quad overlap: half-brightness Red (~128, 0, 0) */
        int fR = (int)((pFrontOvl >> 16) & 0xFFu), fG = (int)((pFrontOvl >> 8) & 0xFFu), fB = (int)(pFrontOvl & 0xFFu);
        if (abs(fR - 128) > 8 || fG > 12 || fB > 12) ok = FALSE;
        /* All 4 instanced 50% alpha blended quads over 0x102030: R ~ 136, G ~ 16, B ~ 24 */
        uint32_t blends[4] = { pBlend0, pBlend1, pBlend2, pBlend3 };
        for (int bi = 0; bi < 4; bi++) {
            int bR = (int)((blends[bi] >> 16) & 0xFFu);
            int bG = (int)((blends[bi] >> 8)  & 0xFFu);
            int bB = (int)(blends[bi] & 0xFFu);
            if (abs(bR - 136) > 6 || abs(bG - 16) > 6 || abs(bB - 24) > 6) {
                ok = FALSE;
            }
        }

        QueryWddm2Telemetry(hAdapter, &wAfter);
        printf("TEST_DXBC_3D_STATS: clJobs=%llu->%llu mmuFaults=%llu->%llu ok=%d\n",
               (unsigned long long)wBefore.Node0ClJobs, (unsigned long long)wAfter.Node0ClJobs,
               (unsigned long long)wBefore.MmuFaultCount, (unsigned long long)wAfter.MmuFaultCount, ok ? 1 : 0);

        if (ok && wAfter.MmuFaultCount == wBefore.MmuFaultCount) {
            printf("TEST_DXBC_3D: PASS\n");
            rc = 0;
        } else {
            printf("TEST_DXBC_3D: FAIL\n");
        }
    }

cleanup:
    free(texLinear);
    if (ctx.hDevice != 0) {
        DestroyTestBo(ctx.hDevice, &texBo);
        DestroyTestBo(ctx.hDevice, &dsBo);
        DestroyTestBo(ctx.hDevice, &rtBo);
    }
    DestroyM22Ctx(&ctx);
    Vc7V3dFreeBuffer(vsWrap);
    Vc7V3dFreeBuffer(fsWrap);
    Vc7V3dFreeGraphics(&prog);
    Vc7V3dCompilerDestroy(comp);
    return rc;
}

static void
UnpackRgb565Cpu(uint16_t c, uint32_t *r, uint32_t *g, uint32_t *b)
{
    uint32_t r5 = (c >> 11) & 31u;
    uint32_t g6 = (c >> 5)  & 63u;
    uint32_t b5 = c & 31u;
    *r = (r5 << 3) | (r5 >> 2);
    *g = (g6 << 2) | (g6 >> 4);
    *b = (b5 << 3) | (b5 >> 2);
}

static void
DecodeBcBlockCpu(
    const uint32_t *Blk,
    VC7_BC_FORMAT Fmt,
    uint32_t *OutRgba,
    uint32_t PitchU32,
    uint32_t Width,
    uint32_t Height,
    uint32_t Bx,
    uint32_t By
)
{
    BOOL isBc1 = (Fmt == VC7_BC1_UNORM);
    BOOL isBc2 = (Fmt == VC7_BC2_UNORM);
    BOOL isBc3 = (Fmt == VC7_BC3_UNORM);
    BOOL hasAlpha = (isBc2 || isBc3);
    uint32_t alphaLo = hasAlpha ? Blk[0] : 0u;
    uint32_t alphaHi = hasAlpha ? Blk[1] : 0u;
    uint32_t cWord0  = hasAlpha ? Blk[2] : Blk[0];
    uint32_t cWord1  = hasAlpha ? Blk[3] : Blk[1];
    uint16_t c0 = (uint16_t)(cWord0 & 0xFFFFu);
    uint16_t c1 = (uint16_t)(cWord0 >> 16);
    uint32_t r[4], g[4], b[4];
    /* BC2 and BC3 always use 4-color opaque interpolation even when c0 <= c1 */
    BOOL gt = hasAlpha ? TRUE : (c0 > c1);

    UnpackRgb565Cpu(c0, &r[0], &g[0], &b[0]);
    UnpackRgb565Cpu(c1, &r[1], &g[1], &b[1]);
    if (gt) {
        r[2] = (2u * r[0] + r[1] + 1u) / 3u;
        g[2] = (2u * g[0] + g[1] + 1u) / 3u;
        b[2] = (2u * b[0] + b[1] + 1u) / 3u;
        r[3] = (r[0] + 2u * r[1] + 1u) / 3u;
        g[3] = (g[0] + 2u * g[1] + 1u) / 3u;
        b[3] = (b[0] + 2u * b[1] + 1u) / 3u;
    } else {
        r[2] = (r[0] + r[1]) / 2u;
        g[2] = (g[0] + g[1]) / 2u;
        b[2] = (b[0] + b[1]) / 2u;
        r[3] = 0u; g[3] = 0u; b[3] = 0u;
    }

    uint32_t aPal[8] = { 255, 255, 255, 255, 255, 255, 255, 255 };
    if (isBc3) {
        uint32_t a0 = alphaLo & 0xFFu;
        uint32_t a1 = (alphaLo >> 8) & 0xFFu;
        aPal[0] = a0;
        aPal[1] = a1;
        if (a0 > a1) {
            aPal[2] = (6u * a0 + 1u * a1 + 3u) / 7u;
            aPal[3] = (5u * a0 + 2u * a1 + 3u) / 7u;
            aPal[4] = (4u * a0 + 3u * a1 + 3u) / 7u;
            aPal[5] = (3u * a0 + 4u * a1 + 3u) / 7u;
            aPal[6] = (2u * a0 + 5u * a1 + 3u) / 7u;
            aPal[7] = (1u * a0 + 6u * a1 + 3u) / 7u;
        } else {
            aPal[2] = (4u * a0 + 1u * a1 + 2u) / 5u;
            aPal[3] = (3u * a0 + 2u * a1 + 2u) / 5u;
            aPal[4] = (2u * a0 + 3u * a1 + 2u) / 5u;
            aPal[5] = (1u * a0 + 4u * a1 + 2u) / 5u;
            aPal[6] = 0u;
            aPal[7] = 255u;
        }
    }

    for (uint32_t ty = 0; ty < 4u; ty++) {
        uint32_t py = By * 4u + ty;
        if (py >= Height) continue;
        for (uint32_t tx = 0; tx < 4u; tx++) {
            uint32_t px = Bx * 4u + tx;
            if (px >= Width) continue;
            uint32_t ti = ty * 4u + tx;
            uint32_t ci = (cWord1 >> (ti * 2u)) & 3u;
            uint32_t pa;
            if (isBc1) {
                pa = (!gt && ci == 3u) ? 0u : 255u;
            } else if (isBc2) {
                uint32_t a4 = (ti < 8u)
                    ? ((alphaLo >> (ti * 4u)) & 0xFu)
                    : ((alphaHi >> ((ti - 8u) * 4u)) & 0xFu);
                pa = (a4 << 4) | a4;
            } else {
                uint32_t bp = 16u + ti * 3u;
                uint32_t ai;
                if (bp + 3u <= 32u) ai = (alphaLo >> bp) & 7u;
                else if (bp >= 32u) ai = (alphaHi >> (bp - 32u)) & 7u;
                else                ai = (alphaLo >> 31) | ((alphaHi & 3u) << 1);
                pa = aPal[ai];
            }
            OutRgba[py * PitchU32 + px] =
                r[ci] | (g[ci] << 8) | (b[ci] << 16) | (pa << 24);
        }
    }
}

static int
CmdTestCsdBc(D3DKMT_HANDLE hAdapter)
{
    VC7_UMD_ADAPTER_INFO umdInfo;
    PVC7_V3D_COMPILER comp = NULL;
    VC7_COMPILED_COMPUTE rawProgs[3];
    VC7_COMPILED_COMPUTE progs[3];
    VC7_M22_CTX ctx;
    VC7_TEST_BO srcBo, dstBo;
    VC7_WDDM2_ESCAPE_PACKET wBefore, wAfter;
    char err[256] = { 0 };
    static const VC7_BC_FORMAT kFormats[3] = { VC7_BC1_UNORM, VC7_BC2_UNORM, VC7_BC3_UNORM };
    static const char *kFmtNames[3]        = { "BC1", "BC2", "BC3" };
    static const struct { uint32_t W; uint32_t H; } kDims[3] = {
        { 64u, 64u },
        { 13u,  7u },
        {  1u,  1u }
    };
    const uint32_t MAX_PIXELS = 64u * 64u;
    uint32_t refImg[64 * 64];
    int rc = 1;

    ZeroMemory(rawProgs, sizeof(rawProgs));
    ZeroMemory(progs, sizeof(progs));
    ZeroMemory(&ctx, sizeof(ctx));
    ZeroMemory(&srcBo, sizeof(srcBo));
    ZeroMemory(&dstBo, sizeof(dstBo));

    QueryWddm2Telemetry(hAdapter, &wBefore);
    if (!QueryUmdAdapterInfo(hAdapter, &umdInfo) || !Vc7V3dCompilerCreate(&umdInfo, &comp)) {
        fprintf(stderr, "CompilerCreate failed\n");
        return 1;
    }

    /* 1. Compile BC1, BC2, BC3 compute kernels + verify CRC32 binary serialize/deserialize roundtrip */
    for (int f = 0; f < 3; f++) {
        uint8_t *blob = NULL;
        uint32_t blobBytes = 0;
        VC7_COMPILED_COMPUTE corruptTest;
        ZeroMemory(&corruptTest, sizeof(corruptTest));

        if (!Vc7V3dCompileBuiltInBcDecodeCs(comp, kFormats[f], &rawProgs[f], err, sizeof(err))) {
            fprintf(stderr, "CompileBuiltInBcDecodeCs(%s) failed: %s\n", kFmtNames[f], err);
            goto cleanup;
        }
        if (!Vc7V3dSerializeCompute(&rawProgs[f], &blob, &blobBytes) || blob == NULL || blobBytes == 0) {
            fprintf(stderr, "Vc7V3dSerializeCompute(%s) failed\n", kFmtNames[f]);
            goto cleanup;
        }
        /* Verify CRC32 detects single-byte corruption */
        blob[blobBytes - 1u] ^= 0xFFu;
        if (Vc7V3dDeserializeCompute(blob, blobBytes, &corruptTest)) {
            fprintf(stderr, "Vc7V3dDeserializeCompute(%s) failed to reject corrupted CRC!\n", kFmtNames[f]);
            Vc7V3dFreeCompute(&corruptTest);
            Vc7V3dFreeBuffer(blob);
            goto cleanup;
        }
        blob[blobBytes - 1u] ^= 0xFFu;

        if (!Vc7V3dDeserializeCompute(blob, blobBytes, &progs[f])) {
            fprintf(stderr, "Vc7V3dDeserializeCompute(%s) failed\n", kFmtNames[f]);
            Vc7V3dFreeBuffer(blob);
            goto cleanup;
        }
        Vc7V3dFreeBuffer(blob);

        if (progs[f].Cs.CodeBytes != rawProgs[f].Cs.CodeBytes ||
            progs[f].Cs.UniformCount != rawProgs[f].Cs.UniformCount ||
            progs[f].Cs.CsLocalSize[0] != 8u || progs[f].Cs.CsLocalSize[1] != 8u || progs[f].Cs.CsLocalSize[2] != 1u ||
            memcmp(progs[f].Cs.Code, rawProgs[f].Cs.Code, rawProgs[f].Cs.CodeBytes) != 0) {
            fprintf(stderr, "Compute blob roundtrip mismatch for %s\n", kFmtNames[f]);
            goto cleanup;
        }
        printf("CSD_BC_COMPILE_%s: code=%uB uniforms=%u wg=%ux%ux%u blob=%uB (CRC roundtrip PASS)\n",
               kFmtNames[f], progs[f].Cs.CodeBytes, progs[f].Cs.UniformCount,
               progs[f].Cs.CsLocalSize[0], progs[f].Cs.CsLocalSize[1], progs[f].Cs.CsLocalSize[2], blobBytes);
    }

    if (!InitM22Ctx(hAdapter, 512u * 1024u, &ctx)) goto cleanup;
    if (!CreateTestBo(ctx.hDevice, ctx.hPagingQueue, ctx.hPagingSync, 16384u, Vc7TierWriteCombined, 4096, 1, 16384, &srcBo) ||
        !CreateTestBo(ctx.hDevice, ctx.hPagingQueue, ctx.hPagingSync, MAX_PIXELS * 4u, Vc7TierCachedReadback, 64, 64, 64u * 4u, &dstBo)) {
        goto cleanup;
    }

    /* 2. Execute deserialized BC1/BC2/BC3 kernels on V3D 7.1.6 CSD across 64x64, 13x7, and 1x1 mip tails */
    for (int f = 0; f < 3; f++) {
        VC7_BC_FORMAT fmt = kFormats[f];
        const VC7_COMPILED_COMPUTE *prog = &progs[f];
        uint32_t blkDwords = (fmt == VC7_BC1_UNORM) ? 2u : 4u;

        for (int d = 0; d < 3; d++) {
            uint32_t W = kDims[d].W;
            uint32_t H = kDims[d].H;
            uint32_t bxCount = (W + 3u) / 4u;
            uint32_t byCount = (H + 3u) / 4u;
            uint32_t groupsX = (bxCount + 7u) / 8u;
            uint32_t groupsY = (byCount + 7u) / 8u;
            PVOID ptr = NULL;
            VC7_GPU_ARENA arena;
            uint32_t csVa = 0, cbVa = 0;
            VC7_RESOURCE_BINDINGS binds;
            VC7_CMD_PACKET pkt;
            uint32_t mismatches = 0;
            uint32_t oobWrites = 0;

            for (uint32_t i = 0; i < MAX_PIXELS; i++) refImg[i] = 0xBAD0BEEFu;

            /* Populate deterministic BC1/BC2/BC3 test blocks covering both endpoint orderings */
            if (!LockTestBo(ctx.hDevice, &srcBo, &ptr)) goto cleanup;
            uint32_t *src = (uint32_t *)ptr;
            for (uint32_t by = 0; by < byCount; by++) {
                for (uint32_t bx = 0; bx < bxCount; bx++) {
                    uint32_t idx = by * bxCount + bx;
                    uint32_t *blk = src + idx * blkDwords;
                    /* Alternate c0>c1 and c0<=c1; for 1x1 BC2 force c0<=c1 to verify 4-color opaque mode */
                    BOOL forceLe = ((idx & 1u) != 0u) || (W == 1u && fmt == VC7_BC2_UNORM);
                    uint16_t c0 = forceLe ? 0x001Fu : 0xF800u;
                    uint16_t c1 = forceLe ? 0xFFE0u : 0x07E0u;
                    uint32_t cBits = 0xE4E4E4E4u ^ ((idx + (uint32_t)f) * 0x01010101u);
                    if (fmt == VC7_BC3_UNORM) {
                        uint8_t a0 = ((idx & 2u) == 0u) ? 240u : 40u; /* alternate a0>a1 and a0<=a1 */
                        uint8_t a1 = ((idx & 2u) == 0u) ? 30u  : 220u;
                        blk[0] = (uint32_t)a0 | ((uint32_t)a1 << 8) | ((0x00007654u ^ (idx << 16)) & 0xFFFF0000u);
                        blk[1] = 0xFAC68824u ^ (idx * 0x13579BDFu);
                        blk[2] = (uint32_t)c0 | ((uint32_t)c1 << 16);
                        blk[3] = cBits;
                    } else if (fmt == VC7_BC2_UNORM) {
                        /* Explicit 4-bit alpha covering all 16 nibble values 0x0..0xF */
                        blk[0] = 0x76543210u ^ (idx * 0x11111111u);
                        blk[1] = 0xFEDCBA98u ^ (idx * 0x11111111u);
                        blk[2] = (uint32_t)c0 | ((uint32_t)c1 << 16);
                        blk[3] = cBits;
                    } else {
                        blk[0] = (uint32_t)c0 | ((uint32_t)c1 << 16);
                        blk[1] = cBits;
                    }
                    DecodeBcBlockCpu(blk, fmt, refImg, W, W, H, bx, by);
                }
            }
            UnlockTestBo(ctx.hDevice, &srcBo);

            /* Poison entire MmCached output buffer so any out-of-bounds write past W*H is caught */
            if (!LockTestBo(ctx.hDevice, &dstBo, &ptr)) goto cleanup;
            for (uint32_t i = 0; i < MAX_PIXELS; i++) ((uint32_t *)ptr)[i] = 0xBAD0BEEFu;
            UnlockTestBo(ctx.hDevice, &dstBo);

            /* Upload CS + UBO params + build V3D 7.1.6 CSD dispatch */
            if (!LockTestBo(ctx.hDevice, &ctx.ArenaBo, &ptr)) goto cleanup;
            ZeroMemory(ptr, 65536u);
            arena.CpuBase   = (uint8_t *)ptr;
            arena.GpuVaBase = (uint32_t)ctx.ArenaBo.GpuVa;
            arena.Capacity  = 512u * 1024u;
            arena.Offset    = 0;

            if (!UploadQpuStage(&arena, &prog->Cs, &csVa)) {
                UnlockTestBo(ctx.hDevice, &ctx.ArenaBo);
                goto cleanup;
            }
            uint32_t *ubo = (uint32_t *)Vc7V3dArenaAlloc(&arena, 16u, 16u, &cbVa);
            ubo[0] = bxCount;
            ubo[1] = byCount;
            ubo[2] = W;
            ubo[3] = (W & 0xFFFFu) | ((H & 0xFFFFu) << 16);

            ZeroMemory(&binds, sizeof(binds));
            binds.UboGpuVa[0]  = cbVa;
            binds.UboSize[0]   = 16u;
            binds.SsboGpuVa[0] = (uint32_t)srcBo.GpuVa;
            binds.SsboSize[0]  = bxCount * byCount * blkDwords * 4u;
            binds.SsboGpuVa[1] = (uint32_t)dstBo.GpuVa;
            binds.SsboSize[1]  = MAX_PIXELS * 4u;

            if (!Vc7V3dBuildCsdDispatch(&arena, prog, csVa, &binds, groupsX, groupsY, 1u,
                                        (uint32_t)dstBo.GpuVa, MAX_PIXELS * 4u, true, &pkt)) {
                UnlockTestBo(ctx.hDevice, &ctx.ArenaBo);
                goto cleanup;
            }
            UnlockTestBo(ctx.hDevice, &ctx.ArenaBo);

            NTSTATUS st = SubmitPacketsAndWait(ctx.hDevice, ctx.hContext, ctx.hFence, &ctx.FenceVal, &ctx.CmdBo, &pkt, 1, 5000);
            if (!NT_SUCCESS(st)) {
                fprintf(stderr, "CSD %s %ux%u dispatch failed: 0x%08lX\n", kFmtNames[f], W, H, (unsigned long)st);
                goto cleanup;
            }

            if (!LockTestBo(ctx.hDevice, &dstBo, &ptr)) goto cleanup;
            const uint32_t *got = (const uint32_t *)ptr;
            uint32_t firstExp = 0, firstGot = 0, firstIdx = 0;
            uint32_t pixelCount = W * H;
            for (uint32_t i = 0; i < pixelCount; i++) {
                uint32_t g = got[i], e = refImg[i];
                int dr = abs((int)(g & 0xFFu) - (int)(e & 0xFFu));
                int dg = abs((int)((g >> 8) & 0xFFu) - (int)((e >> 8) & 0xFFu));
                int db = abs((int)((g >> 16) & 0xFFu) - (int)((e >> 16) & 0xFFu));
                int da = abs((int)((g >> 24) & 0xFFu) - (int)((e >> 24) & 0xFFu));
                if (dr > 1 || dg > 1 || db > 1 || da > 1) {
                    if (mismatches == 0) { firstExp = e; firstGot = g; firstIdx = i; }
                    mismatches++;
                }
            }
            for (uint32_t i = pixelCount; i < MAX_PIXELS; i++) {
                if (got[i] != 0xBAD0BEEFu) {
                    oobWrites++;
                }
            }
            UnlockTestBo(ctx.hDevice, &dstBo);

            printf("CSD_%s_%ux%u_VERIFY: pixels=%u mismatches=%u oobWrites=%u (firstIdx=%u exp=0x%08X got=0x%08X)\n",
                   kFmtNames[f], W, H, pixelCount, mismatches, oobWrites, firstIdx, firstExp, firstGot);
            if (mismatches != 0 || oobWrites != 0) goto cleanup;
        }
    }

    QueryWddm2Telemetry(hAdapter, &wAfter);
    printf("TEST_CSD_BC_STATS: csdJobs=%llu->%llu mmuFaults=%llu->%llu\n",
           (unsigned long long)wBefore.Node0CsdJobs, (unsigned long long)wAfter.Node0CsdJobs,
           (unsigned long long)wBefore.MmuFaultCount, (unsigned long long)wAfter.MmuFaultCount);

    if (wAfter.MmuFaultCount == wBefore.MmuFaultCount && wAfter.Node0CsdJobs >= wBefore.Node0CsdJobs + 9ULL) {
        printf("TEST_CSD_BC: PASS\n");
        rc = 0;
    } else {
        printf("TEST_CSD_BC: FAIL\n");
    }

cleanup:
    if (ctx.hDevice != 0) {
        DestroyTestBo(ctx.hDevice, &dstBo);
        DestroyTestBo(ctx.hDevice, &srcBo);
    }
    DestroyM22Ctx(&ctx);
    for (int f = 0; f < 3; f++) {
        Vc7V3dFreeCompute(&rawProgs[f]);
        Vc7V3dFreeCompute(&progs[f]);
    }
    Vc7V3dCompilerDestroy(comp);
    return rc;
}

static int
CmdTestOutomemStress(D3DKMT_HANDLE hAdapter)
{
    VC7_UMD_ADAPTER_INFO umdInfo;
    PVC7_V3D_COMPILER comp = NULL;
    VC7_COMPILED_GRAPHICS prog;
    VC7_M22_CTX ctx;
    VC7_TEST_BO rtBo, vbBo;
    VC7_WDDM2_ESCAPE_PACKET wBefore, wAfter;
    char err[256] = { 0 };
    const uint32_t W = 256, H = 256, PITCH = W * 4;
    const uint32_t GRID = 128u; /* 128 * 128 * 2 = 32,768 triangles -> 98,304 vertices! */
    const uint32_t TRI_COUNT = GRID * GRID * 2u;
    const uint32_t VERT_COUNT = TRI_COUNT * 3u;
    const uint32_t VB_BYTES = VERT_COUNT * (uint32_t)sizeof(TRI_VERTEX);
    const uint32_t CLEAR_BGRA = 0xFF000000u;
    int rc = 1;

    ZeroMemory(&prog, sizeof(prog));
    ZeroMemory(&ctx, sizeof(ctx));
    ZeroMemory(&rtBo, sizeof(rtBo));
    ZeroMemory(&vbBo, sizeof(vbBo));

    QueryWddm2Telemetry(hAdapter, &wBefore);
    if (!QueryUmdAdapterInfo(hAdapter, &umdInfo) || !Vc7V3dCompilerCreate(&umdInfo, &comp)) {
        return 1;
    }

    VC7_FS_COMPILE_KEY fsKey;
    ZeroMemory(&fsKey, sizeof(fsKey));
    fsKey.CbufMask = 0x1;
    fsKey.SamplerIs32b = 0xFFFFFFFFu;
    if (!Vc7V3dCompileGraphicsDxbc(comp, g_VsTriDxbc, (uint32_t)sizeof(g_VsTriDxbc),
                                   g_PsTriDxbc, (uint32_t)sizeof(g_PsTriDxbc), &fsKey, &prog, err, sizeof(err))) {
        fprintf(stderr, "CompileGraphicsDxbc failed: %s\n", err);
        goto cleanup;
    }

    if (!InitM22Ctx(hAdapter, 512u * 1024u, &ctx)) goto cleanup;
    if (!CreateTestBoEx(ctx.hDevice, ctx.hPagingQueue, ctx.hPagingSync, (SIZE_T)PITCH * H, Vc7TierCachedReadback, VC7_ALLOC_FLAG_RENDER_TARGET, W, H, PITCH, &rtBo) ||
        !CreateTestBo(ctx.hDevice, ctx.hPagingQueue, ctx.hPagingSync, (SIZE_T)VB_BYTES, Vc7TierWriteCombined, VERT_COUNT, 1, VB_BYTES, &vbBo)) {
        goto cleanup;
    }

    /* Generate 32,768 triangles covering the entire framebuffer across all 16 tiles */
    {
        PVOID ptr = NULL;
        if (!LockTestBo(ctx.hDevice, &vbBo, &ptr)) goto cleanup;
        TRI_VERTEX *v = (TRI_VERTEX *)ptr;
        uint32_t vi = 0;
        float step = 2.0f / (float)GRID;
        for (uint32_t gy = 0; gy < GRID; gy++) {
            float y0 = -1.0f + (float)gy * step;
            float y1 = y0 + step;
            for (uint32_t gx = 0; gx < GRID; gx++) {
                float x0 = -1.0f + (float)gx * step;
                float x1 = x0 + step;
                float r = (float)gx / (float)GRID;
                float g = (float)gy / (float)GRID;
                float b = 0.75f;
                v[vi++] = (TRI_VERTEX){ x0, y0, r, g, b, 1.0f };
                v[vi++] = (TRI_VERTEX){ x1, y0, r, g, b, 1.0f };
                v[vi++] = (TRI_VERTEX){ x1, y1, r, g, b, 1.0f };
                v[vi++] = (TRI_VERTEX){ x0, y0, r, g, b, 1.0f };
                v[vi++] = (TRI_VERTEX){ x1, y1, r, g, b, 1.0f };
                v[vi++] = (TRI_VERTEX){ x0, y1, r, g, b, 1.0f };
            }
        }
        UnlockTestBo(ctx.hDevice, &vbBo);
    }

    {
        PVOID ptr = NULL;
        VC7_GPU_ARENA arena;
        uint32_t coordVa = 0, vsVa = 0, fsVa = 0;
        VC7_PASS_BUILDER pass;
        VC7_RT_DESC rtDesc;
        VC7_DRAW_CALL draw;
        VC7_CMD_PACKET pkt;

        if (!LockTestBo(ctx.hDevice, &rtBo, &ptr)) goto cleanup;
        ZeroMemory(ptr, (SIZE_T)PITCH * H);
        UnlockTestBo(ctx.hDevice, &rtBo);

        if (!LockTestBo(ctx.hDevice, &ctx.ArenaBo, &ptr)) goto cleanup;
        ZeroMemory(ptr, 128u * 1024u);
        arena.CpuBase   = (uint8_t *)ptr;
        arena.GpuVaBase = (uint32_t)ctx.ArenaBo.GpuVa;
        arena.Capacity  = 512u * 1024u;
        arena.Offset    = 0;

        if (!UploadQpuStage(&arena, &prog.Coord, &coordVa) ||
            !UploadQpuStage(&arena, &prog.Vs,    &vsVa) ||
            !UploadQpuStage(&arena, &prog.Fs,    &fsVa)) {
            UnlockTestBo(ctx.hDevice, &ctx.ArenaBo);
            goto cleanup;
        }

        ZeroMemory(&rtDesc, sizeof(rtDesc));
        rtDesc.GpuVa          = (uint32_t)rtBo.GpuVa;
        rtDesc.Width          = W;
        rtDesc.Height         = H;
        rtDesc.StrideBytes    = PITCH;
        rtDesc.Tiling         = 0;
        rtDesc.Format         = VC7_FMT_B8G8R8A8_UNORM;
        rtDesc.LoadExisting   = false;
        rtDesc.StoreResult    = true;
        rtDesc.ClearColorRgba = CLEAR_BGRA;

        if (!Vc7V3dPassBegin(&pass, &arena, &rtDesc, NULL)) {
            UnlockTestBo(ctx.hDevice, &ctx.ArenaBo);
            goto cleanup;
        }

        ZeroMemory(&draw, sizeof(draw));
        draw.Program              = &prog;
        draw.CoordCodeGpuVa       = coordVa;
        draw.VsCodeGpuVa          = vsVa;
        draw.FsCodeGpuVa          = fsVa;
        draw.Viewport.Width       = (float)W;
        draw.Viewport.Height      = (float)H;
        draw.Viewport.MinDepth    = 0.0f;
        draw.Viewport.MaxDepth    = 1.0f;
        draw.Viewport.FlipYForD3d = true;
        draw.Scissor.Right        = W;
        draw.Scissor.Bottom       = H;
        draw.Raster.CullMode      = VC7_CULL_NONE;
        draw.Raster.DepthClipEnable = true;
        draw.Blend.WriteMask      = 0xFu;
        draw.Topology             = VC7_PRIM_TRIANGLES;
        draw.IndexOrVertexCount   = VERT_COUNT;
        draw.InstanceCount        = 1;
        draw.AttrCount            = 2;
        draw.Attrs[0] = (VC7_VERTEX_ATTR){ 0, (uint32_t)vbBo.GpuVa, VB_BYTES, 0, sizeof(TRI_VERTEX), 0, VC7_VFMT_R32G32_FLOAT };
        draw.Attrs[1] = (VC7_VERTEX_ATTR){ 1, (uint32_t)vbBo.GpuVa, VB_BYTES, 8, sizeof(TRI_VERTEX), 0, VC7_VFMT_R32G32B32A32_FLOAT };

        /* Small initial QmsBytes = 16384 forces real V3D_CTL_INT_OUTOMEM (GIC 282) spill! */
        if (!Vc7V3dPassEmitDraw(&pass, &draw) ||
            !Vc7V3dPassEnd(&pass, (uint32_t)ctx.QmaBo.GpuVa, 16384u, (uint32_t)ctx.QtsBo.GpuVa, true, &pkt)) {
            UnlockTestBo(ctx.hDevice, &ctx.ArenaBo);
            goto cleanup;
        }
        UnlockTestBo(ctx.hDevice, &ctx.ArenaBo);

        NTSTATUS st = SubmitPacketsAndWait(ctx.hDevice, ctx.hContext, ctx.hFence, &ctx.FenceVal, &ctx.CmdBo, &pkt, 1, 10000);
        if (!NT_SUCCESS(st)) {
            fprintf(stderr, "OUTOMEM stress submit failed: 0x%08lX\n", (unsigned long)st);
            goto cleanup;
        }

        if (!LockTestBo(ctx.hDevice, &rtBo, &ptr)) goto cleanup;
        const uint32_t *px = (const uint32_t *)ptr;
        uint32_t pCtr = px[128u * W + 128u];
        uint32_t pTL  = px[16u  * W + 16u];
        uint32_t pBR  = px[240u * W + 240u];
        UnlockTestBo(ctx.hDevice, &rtBo);

        QueryWddm2Telemetry(hAdapter, &wAfter);
        printf("OUTOMEM_STRESS: tris=%u spills=%llu->%llu clJobs=%llu->%llu mmuFaults=%llu->%llu px=[TL=0x%08X CTR=0x%08X BR=0x%08X]\n",
               TRI_COUNT,
               (unsigned long long)wBefore.OutomemSpillCount, (unsigned long long)wAfter.OutomemSpillCount,
               (unsigned long long)wBefore.Node0ClJobs, (unsigned long long)wAfter.Node0ClJobs,
               (unsigned long long)wBefore.MmuFaultCount, (unsigned long long)wAfter.MmuFaultCount,
               pTL, pCtr, pBR);

        if (wAfter.OutomemSpillCount > wBefore.OutomemSpillCount &&
            wAfter.MmuFaultCount == wBefore.MmuFaultCount &&
            pCtr != CLEAR_BGRA && pTL != CLEAR_BGRA && pBR != CLEAR_BGRA) {
            printf("TEST_OUTOMEM_STRESS: PASS\n");
            rc = 0;
        } else {
            printf("TEST_OUTOMEM_STRESS: FAIL\n");
        }
    }

cleanup:
    if (ctx.hDevice != 0) {
        DestroyTestBo(ctx.hDevice, &vbBo);
        DestroyTestBo(ctx.hDevice, &rtBo);
    }
    DestroyM22Ctx(&ctx);
    Vc7V3dFreeGraphics(&prog);
    Vc7V3dCompilerDestroy(comp);
    return rc;
}

typedef struct _CUBE_VERTEX {
    float x, y;
    float dx, dy, dz;
    float r, g, b, a;
} CUBE_VERTEX;

static BOOL
CheckRgbaApprox(uint32_t BgraPx, int ExpR, int ExpG, int ExpB, int ExpA, int Tol)
{
    int b = (int)(BgraPx & 0xFFu);
    int g = (int)((BgraPx >> 8) & 0xFFu);
    int r = (int)((BgraPx >> 16) & 0xFFu);
    int a = (int)((BgraPx >> 24) & 0xFFu);
    return (abs(r - ExpR) <= Tol &&
            abs(g - ExpG) <= Tol &&
            abs(b - ExpB) <= Tol &&
            (ExpA < 0 || abs(a - ExpA) <= Tol));
}

static void
FillSolidBcBlocks(
    uint8_t *OutBlocks,
    uint32_t Width,
    uint32_t Height,
    VC7_BC_FORMAT Fmt,
    uint16_t Rgb565,
    uint8_t AlphaByte
)
{
    uint32_t bxCount = (Width + 3u) / 4u;
    uint32_t byCount = (Height + 3u) / 4u;
    uint32_t totalBlks = bxCount * byCount;
    uint32_t cWord0 = (uint32_t)Rgb565 | (0u << 16); /* c0 > c1 for non-zero Rgb565 */
    if (Rgb565 == 0u) {
        cWord0 = 0x00010000u; /* c0=0, c1=1 -> index 0 gives black */
    }

    for (uint32_t i = 0; i < totalBlks; i++) {
        uint32_t blk[4] = { 0, 0, 0, 0 };
        if (Fmt == VC7_BC1_UNORM) {
            blk[0] = cWord0;
            blk[1] = 0u; /* all texels select c0 */
            memcpy(OutBlocks + (size_t)i * 8u, blk, 8u);
        } else if (Fmt == VC7_BC2_UNORM) {
            uint32_t a4 = (uint32_t)(AlphaByte >> 4) & 0xFu;
            uint32_t aWord = a4 * 0x11111111u;
            blk[0] = aWord;
            blk[1] = aWord;
            blk[2] = cWord0;
            blk[3] = 0u;
            memcpy(OutBlocks + (size_t)i * 16u, blk, 16u);
        } else {
            /* BC3: a0 = AlphaByte, a1 = 0, all 3-bit indices = 0 -> selects a0 */
            blk[0] = (uint32_t)AlphaByte;
            blk[1] = 0u;
            blk[2] = cWord0;
            blk[3] = 0u;
            memcpy(OutBlocks + (size_t)i * 16u, blk, 16u);
        }
    }
}

static int
CmdTest4096CubeStencil(D3DKMT_HANDLE hAdapter)
{
    VC7_UMD_ADAPTER_INFO umdInfo;
    PVC7_V3D_COMPILER comp = NULL;
    VC7_COMPILED_GRAPHICS prog3d, progCube, progTri;
    VC7_M22_CTX ctx;
    VC7_WDDM2_ESCAPE_PACKET wBefore, wAfter;
    char err[256] = { 0 };
    const uint32_t CLEAR_BGRA = 0xFF102030u;
    int rc = 1;

    ZeroMemory(&prog3d, sizeof(prog3d));
    ZeroMemory(&progCube, sizeof(progCube));
    ZeroMemory(&progTri, sizeof(progTri));
    ZeroMemory(&ctx, sizeof(ctx));

    QueryWddm2Telemetry(hAdapter, &wBefore);
    if (!QueryUmdAdapterInfo(hAdapter, &umdInfo) || !Vc7V3dCompilerCreate(&umdInfo, &comp)) {
        fprintf(stderr, "4096_CUBE_STENCIL: CompilerCreate failed\n");
        return 1;
    }

    VC7_FS_COMPILE_KEY fsKey;
    ZeroMemory(&fsKey, sizeof(fsKey));
    fsKey.CbufMask = 0x1;
    fsKey.SamplerIs32b = 0xFFFFFFFFu;

    if (!Vc7V3dCompileGraphicsDxbc(comp, g_Vs3dDxbc, (uint32_t)sizeof(g_Vs3dDxbc),
                                   g_Ps3dDxbc, (uint32_t)sizeof(g_Ps3dDxbc), &fsKey, &prog3d, err, sizeof(err))) {
        fprintf(stderr, "4096_CUBE_STENCIL: compile 3d failed: %s\n", err);
        goto cleanup;
    }
    if (!Vc7V3dCompileGraphicsDxbc(comp, g_VsCubeDxbc, (uint32_t)sizeof(g_VsCubeDxbc),
                                   g_PsCubeDxbc, (uint32_t)sizeof(g_PsCubeDxbc), &fsKey, &progCube, err, sizeof(err))) {
        fprintf(stderr, "4096_CUBE_STENCIL: compile cube failed: %s\n", err);
        goto cleanup;
    }
    if (!Vc7V3dCompileGraphicsDxbc(comp, g_VsTriDxbc, (uint32_t)sizeof(g_VsTriDxbc),
                                   g_PsTriDxbc, (uint32_t)sizeof(g_PsTriDxbc), &fsKey, &progTri, err, sizeof(err))) {
        fprintf(stderr, "4096_CUBE_STENCIL: compile tri failed: %s\n", err);
        goto cleanup;
    }

    if (!InitM22Ctx(hAdapter, 2u * 1024u * 1024u, &ctx)) {
        fprintf(stderr, "4096_CUBE_STENCIL: InitM22Ctx failed\n");
        goto cleanup;
    }

    BOOL sub1Ok = FALSE;
    /* =========================================================================
     * Subtest 1: 4096x4096 13-mip UIF texture -> 4096x4096 RT (QtsBytes = 1 MB)
     * ========================================================================= */
    {
        const uint32_t W4K = 4096u, H4K = 4096u, PITCH4K = W4K * 4u;
        VC7_IMAGE_LAYOUT tex4kLayout;
        VC7_TEST_BO tex4kBo, rt4kBo, qma4kBo, qts4kBo;
        uint32_t *lin = NULL;
        BOOL subOk = FALSE;

        ZeroMemory(&tex4kBo, sizeof(tex4kBo));
        ZeroMemory(&rt4kBo, sizeof(rt4kBo));
        ZeroMemory(&qma4kBo, sizeof(qma4kBo));
        ZeroMemory(&qts4kBo, sizeof(qts4kBo));

        if (!Vc7V3dComputeImageLayout(W4K, H4K, 13u, VC7_FMT_R8G8B8A8_UNORM, true, &tex4kLayout)) {
            fprintf(stderr, "4096_RT: ComputeImageLayout(4096^2, 13 mips) failed\n");
            goto cleanup;
        }

        uint32_t qts4kBytes = 1024u * 1024u; /* 64x64 tiles * 256B = 1 MB */
        uint32_t qma4kBytes = 2u * 1024u * 1024u;
        if (!CreateTestBo(ctx.hDevice, ctx.hPagingQueue, ctx.hPagingSync, tex4kLayout.TotalBytes, Vc7TierWriteCombined, W4K, H4K, tex4kLayout.Slices[0].Stride, &tex4kBo) ||
            !CreateTestBoEx(ctx.hDevice, ctx.hPagingQueue, ctx.hPagingSync, (SIZE_T)PITCH4K * H4K, Vc7TierCachedReadback, VC7_ALLOC_FLAG_RENDER_TARGET, W4K, H4K, PITCH4K, &rt4kBo) ||
            !CreateTestBo(ctx.hDevice, ctx.hPagingQueue, ctx.hPagingSync, qma4kBytes, Vc7TierWriteCombined, qma4kBytes / 4u, 1u, qma4kBytes, &qma4kBo) ||
            !CreateTestBo(ctx.hDevice, ctx.hPagingQueue, ctx.hPagingSync, qts4kBytes, Vc7TierWriteCombined, qts4kBytes / 4u, 1u, qts4kBytes, &qts4kBo)) {
            fprintf(stderr, "4096_RT: BO creation failed\n");
            goto sub1_cleanup;
        }

        /* Upload mip 0 (4096^2 Red), mip 8 (16^2 Green), mip 12 (1^2 Blue) into UIF mip tree */
        lin = (uint32_t *)malloc((size_t)W4K * H4K * 4u);
        if (!lin) goto sub1_cleanup;
        {
            PVOID ptr = NULL;
            if (!LockTestBo(ctx.hDevice, &tex4kBo, &ptr)) goto sub1_cleanup;
            /* Upload mip 0 = Red (RGBA 0xFF0000FF) */
            for (uint32_t i = 0; i < W4K * H4K; i++) lin[i] = 0xFF0000FFu;
            Vc7V3dUploadTiledTexture(ptr, &tex4kLayout, 0u, lin, W4K * 4u);
            /* Upload mip 8 (16x16) = Green (RGBA 0xFF00FF00) */
            for (uint32_t i = 0; i < 16u * 16u; i++) lin[i] = 0xFF00FF00u;
            Vc7V3dUploadTiledTexture(ptr, &tex4kLayout, 8u, lin, 16u * 4u);
            /* Upload mip 12 (1x1) = Blue (RGBA 0xFFFF0000) */
            lin[0] = 0xFFFF0000u;
            Vc7V3dUploadTiledTexture(ptr, &tex4kLayout, 12u, lin, 4u);
            UnlockTestBo(ctx.hDevice, &tex4kBo);
        }
        free(lin);
        lin = NULL;

        {
            PVOID ptr = NULL;
            if (LockTestBo(ctx.hDevice, &qma4kBo, &ptr)) { ZeroMemory(ptr, qma4kBytes); UnlockTestBo(ctx.hDevice, &qma4kBo); }
            if (LockTestBo(ctx.hDevice, &qts4kBo, &ptr)) { ZeroMemory(ptr, qts4kBytes); UnlockTestBo(ctx.hDevice, &qts4kBo); }
        }

        {
            PVOID ptr = NULL;
            VC7_GPU_ARENA arena;
            uint32_t coordVa = 0, vsVa = 0, fsVa = 0, cbVa = 0, vbVa = 0, ib16Va = 0;
            uint32_t texStateVa = 0, samp0Va = 0, samp8Va = 0, samp12Va = 0;
            uint32_t inst0Va = 0, inst8Va = 0, inst12Va = 0;
            VC7_PASS_BUILDER pass;
            VC7_RT_DESC rtDesc;
            VC7_DRAW_CALL draw;
            VC7_CMD_PACKET pkt;

            if (!LockTestBo(ctx.hDevice, &ctx.ArenaBo, &ptr)) goto sub1_cleanup;
            ZeroMemory(ptr, 512u * 1024u);
            arena.CpuBase   = (uint8_t *)ptr;
            arena.GpuVaBase = (uint32_t)ctx.ArenaBo.GpuVa;
            arena.Capacity  = 2u * 1024u * 1024u;
            arena.Offset    = 0;

            if (!UploadQpuStage(&arena, &prog3d.Coord, &coordVa) ||
                !UploadQpuStage(&arena, &prog3d.Vs,    &vsVa) ||
                !UploadQpuStage(&arena, &prog3d.Fs,    &fsVa)) {
                UnlockTestBo(ctx.hDevice, &ctx.ArenaBo);
                goto sub1_cleanup;
            }

            float *mvp = (float *)Vc7V3dArenaAlloc(&arena, 64u, 16u, &cbVa);
            ZeroMemory(mvp, 64u);
            mvp[0] = 1.0f; mvp[5] = 1.0f; mvp[10] = 1.0f; mvp[15] = 1.0f;

            uint8_t *texSt = Vc7V3dArenaAlloc(&arena, 32u, 32u, &texStateVa);
            uint8_t *s0    = Vc7V3dArenaAlloc(&arena, 32u, 32u, &samp0Va);
            uint8_t *s8    = Vc7V3dArenaAlloc(&arena, 32u, 32u, &samp8Va);
            uint8_t *s12   = Vc7V3dArenaAlloc(&arena, 32u, 32u, &samp12Va);
            Vc7V3dPackTextureState71(&tex4kLayout, (uint32_t)tex4kBo.GpuVa, 0u, 13u, texSt);
            Vc7V3dPackSamplerState71Ex(true, true, true, VC7_WRAP_CLAMP, VC7_WRAP_CLAMP, VC7_WRAP_CLAMP,
                                       0.0f, 0.0f, 0.0f, 16u, false, VC7_CMP_NEVER, NULL, s0);
            Vc7V3dPackSamplerState71(true, true, true, VC7_WRAP_CLAMP, VC7_WRAP_CLAMP, VC7_WRAP_CLAMP,
                                     8.0f, 8.0f, 0.0f, NULL, s8);
            Vc7V3dPackSamplerState71(true, true, true, VC7_WRAP_CLAMP, VC7_WRAP_CLAMP, VC7_WRAP_CLAMP,
                                     12.0f, 12.0f, 0.0f, NULL, s12);

            QUAD3D_VERTEX *vb = (QUAD3D_VERTEX *)Vc7V3dArenaAlloc(&arena, 4u * sizeof(QUAD3D_VERTEX), 16u, &vbVa);
            vb[0] = (QUAD3D_VERTEX){ -1.0f,  1.0f, 0.5f, 0.0f, 0.0f };
            vb[1] = (QUAD3D_VERTEX){  1.0f,  1.0f, 0.5f, 1.0f, 0.0f };
            vb[2] = (QUAD3D_VERTEX){  1.0f, -1.0f, 0.5f, 1.0f, 1.0f };
            vb[3] = (QUAD3D_VERTEX){ -1.0f, -1.0f, 0.5f, 0.0f, 1.0f };
            uint16_t *ib16 = (uint16_t *)Vc7V3dArenaAlloc(&arena, 16u, 16u, &ib16Va);
            ib16[0] = 0; ib16[1] = 1; ib16[2] = 2; ib16[3] = 0; ib16[4] = 2; ib16[5] = 3;

            QUAD3D_INST *i0  = (QUAD3D_INST *)Vc7V3dArenaAlloc(&arena, sizeof(QUAD3D_INST), 16u, &inst0Va);
            QUAD3D_INST *i8  = (QUAD3D_INST *)Vc7V3dArenaAlloc(&arena, sizeof(QUAD3D_INST), 16u, &inst8Va);
            QUAD3D_INST *i12 = (QUAD3D_INST *)Vc7V3dArenaAlloc(&arena, sizeof(QUAD3D_INST), 16u, &inst12Va);
            *i0  = (QUAD3D_INST){ -0.75f,  0.75f, 0.25f, 0.25f, 1.0f, 1.0f, 1.0f, 1.0f }; /* TL [0..1024, 0..1024] */
            *i8  = (QUAD3D_INST){  0.00f,  0.00f, 0.25f, 0.25f, 1.0f, 1.0f, 1.0f, 1.0f }; /* CTR [1536..2560] */
            *i12 = (QUAD3D_INST){  0.75f, -0.75f, 0.25f, 0.25f, 1.0f, 1.0f, 1.0f, 1.0f }; /* BR [3072..4096] */

            ZeroMemory(&rtDesc, sizeof(rtDesc));
            rtDesc.GpuVa          = (uint32_t)rt4kBo.GpuVa;
            rtDesc.Width          = W4K;
            rtDesc.Height         = H4K;
            rtDesc.StrideBytes    = PITCH4K;
            rtDesc.Tiling         = 0;
            rtDesc.Format         = VC7_FMT_B8G8R8A8_UNORM;
            rtDesc.LoadExisting   = false;
            rtDesc.StoreResult    = true;
            rtDesc.ClearColorRgba = CLEAR_BGRA;

            if (!Vc7V3dPassBegin(&pass, &arena, &rtDesc, NULL)) {
                UnlockTestBo(ctx.hDevice, &ctx.ArenaBo);
                goto sub1_cleanup;
            }
            uint32_t reqQts = Vc7V3dPassRequiredQtsBytes(&pass);
            if (reqQts != qts4kBytes) {
                fprintf(stderr, "4096_RT: unexpected reqQts=%u (expected %u)\n", reqQts, qts4kBytes);
                UnlockTestBo(ctx.hDevice, &ctx.ArenaBo);
                goto sub1_cleanup;
            }

            ZeroMemory(&draw, sizeof(draw));
            draw.Program                = &prog3d;
            draw.CoordCodeGpuVa         = coordVa;
            draw.VsCodeGpuVa            = vsVa;
            draw.FsCodeGpuVa            = fsVa;
            draw.Viewport.Width         = (float)W4K;
            draw.Viewport.Height        = (float)H4K;
            draw.Viewport.MinDepth      = 0.0f;
            draw.Viewport.MaxDepth      = 1.0f;
            draw.Viewport.FlipYForD3d   = true;
            draw.Scissor.Right          = W4K;
            draw.Scissor.Bottom         = H4K;
            draw.Raster.CullMode        = VC7_CULL_NONE;
            draw.Raster.DepthClipEnable = true;
            draw.Blend.WriteMask        = 0xFu;
            draw.VsBindings.UboGpuVa[0] = cbVa;
            draw.VsBindings.UboSize[0]  = 64u;
            draw.FsBindings.Textures[0].StateGpuVa = texStateVa;
            draw.FsBindings.Textures[0].Width      = W4K;
            draw.FsBindings.Textures[0].Height     = H4K;
            draw.FsBindings.Textures[0].Depth      = 1u;
            draw.FsBindings.Textures[0].MipLevels  = 13u;
            draw.Topology               = VC7_PRIM_TRIANGLES;
            draw.Indexed                = true;
            draw.IndexBufferGpuVa       = ib16Va;
            draw.IndexBufferSizeBytes   = 12u;
            draw.IndexOrVertexCount     = 6u;
            draw.InstanceCount          = 1u;
            draw.AttrCount              = 4u;
            draw.Attrs[0] = (VC7_VERTEX_ATTR){ 0, vbVa, 4u * sizeof(QUAD3D_VERTEX), 0,  sizeof(QUAD3D_VERTEX), 0, VC7_VFMT_R32G32B32_FLOAT };
            draw.Attrs[1] = (VC7_VERTEX_ATTR){ 1, vbVa, 4u * sizeof(QUAD3D_VERTEX), 12, sizeof(QUAD3D_VERTEX), 0, VC7_VFMT_R32G32_FLOAT };

            /* Draw mip 0 */
            draw.FsBindings.Samplers[0].StateGpuVa = samp0Va;
            draw.Attrs[2] = (VC7_VERTEX_ATTR){ 2, inst0Va, sizeof(QUAD3D_INST), 0,  sizeof(QUAD3D_INST), 1, VC7_VFMT_R32G32B32A32_FLOAT };
            draw.Attrs[3] = (VC7_VERTEX_ATTR){ 3, inst0Va, sizeof(QUAD3D_INST), 16, sizeof(QUAD3D_INST), 1, VC7_VFMT_R32G32B32A32_FLOAT };
            if (!Vc7V3dPassEmitDraw(&pass, &draw)) { UnlockTestBo(ctx.hDevice, &ctx.ArenaBo); goto sub1_cleanup; }

            /* Draw mip 8 */
            draw.FsBindings.Samplers[0].StateGpuVa = samp8Va;
            draw.Attrs[2].BufferGpuVa = inst8Va;
            draw.Attrs[3].BufferGpuVa = inst8Va;
            if (!Vc7V3dPassEmitDraw(&pass, &draw)) { UnlockTestBo(ctx.hDevice, &ctx.ArenaBo); goto sub1_cleanup; }

            /* Draw mip 12 */
            draw.FsBindings.Samplers[0].StateGpuVa = samp12Va;
            draw.Attrs[2].BufferGpuVa = inst12Va;
            draw.Attrs[3].BufferGpuVa = inst12Va;
            if (!Vc7V3dPassEmitDraw(&pass, &draw) ||
                !Vc7V3dPassEndEx(&pass, (uint32_t)qma4kBo.GpuVa, qma4kBytes, (uint32_t)qts4kBo.GpuVa, reqQts, true, &pkt)) {
                UnlockTestBo(ctx.hDevice, &ctx.ArenaBo);
                goto sub1_cleanup;
            }
            UnlockTestBo(ctx.hDevice, &ctx.ArenaBo);

            NTSTATUS st = SubmitPacketsAndWait(ctx.hDevice, ctx.hContext, ctx.hFence, &ctx.FenceVal, &ctx.CmdBo, &pkt, 1, 10000);
            if (!NT_SUCCESS(st)) {
                fprintf(stderr, "4096_RT: submit failed 0x%08lX\n", (unsigned long)st);
                goto sub1_cleanup;
            }

            if (!LockTestBo(ctx.hDevice, &rt4kBo, &ptr)) goto sub1_cleanup;
            const uint32_t *px = (const uint32_t *)ptr;
            uint32_t pMip0  = px[512u  * W4K + 512u];
            uint32_t pMip8  = px[2048u * W4K + 2048u];
            uint32_t pMip12 = px[3584u * W4K + 3584u];
            uint32_t pFarBr = px[4080u * W4K + 4080u];
            uint32_t pClr   = px[512u  * W4K + 3584u];
            UnlockTestBo(ctx.hDevice, &rt4kBo);

            subOk = CheckRgbaApprox(pMip0,  255,   0,   0, 255, 8) &&
                    CheckRgbaApprox(pMip8,    0, 255,   0, 255, 8) &&
                    CheckRgbaApprox(pMip12,   0,   0, 255, 255, 8) &&
                    CheckRgbaApprox(pFarBr,   0,   0, 255, 255, 8) &&
                    (pClr == CLEAR_BGRA);
            printf("TEST_4096_MIPS: mip0=0x%08X mip8=0x%08X mip12=0x%08X farBR=0x%08X clr=0x%08X qtsBytes=%u -> %s\n",
                   pMip0, pMip8, pMip12, pFarBr, pClr, reqQts, subOk ? "PASS" : "FAIL");
        }

sub1_cleanup:
        free(lin);
        DestroyTestBo(ctx.hDevice, &qts4kBo);
        DestroyTestBo(ctx.hDevice, &qma4kBo);
        DestroyTestBo(ctx.hDevice, &rt4kBo);
        DestroyTestBo(ctx.hDevice, &tex4kBo);
        sub1Ok = subOk;
    }

    /* =========================================================================
     * Subtests 2, 3, 4 share a 256x256 cached RT + 256x256 UIF D24S8 DS buffer
     * ========================================================================= */
    {
        const uint32_t W = 256u, H = 256u, PITCH = W * 4u;
        VC7_TEST_BO rtBo, dsBo, cubeBo, bcBo[3], a8Bo;
        VC7_IMAGE_LAYOUT dsLayout, cubeLayout, bcLayout, a8Layout;
        BOOL sub2Ok = FALSE, sub3Ok = FALSE, sub4Ok = FALSE;

        ZeroMemory(&rtBo, sizeof(rtBo));
        ZeroMemory(&dsBo, sizeof(dsBo));
        ZeroMemory(&cubeBo, sizeof(cubeBo));
        ZeroMemory(bcBo, sizeof(bcBo));
        ZeroMemory(&a8Bo, sizeof(a8Bo));

        if (!Vc7V3dComputeImageLayout(W, H, 1u, VC7_FMT_D24_UNORM_S8_UINT, true, &dsLayout) ||
            !Vc7V3dComputeImageLayoutEx(64u, 64u, 1u, 6u, true, VC7_FMT_R8G8B8A8_UNORM, true, &cubeLayout) ||
            !Vc7V3dComputeImageLayout(64u, 64u, 7u, VC7_FMT_R8G8B8A8_UNORM, true, &bcLayout) ||
            !Vc7V3dComputeImageLayout(64u, 64u, 1u, VC7_FMT_A8_UNORM, true, &a8Layout)) {
            fprintf(stderr, "4096_CUBE_STENCIL: sub2-4 ComputeImageLayout failed\n");
            goto sub234_cleanup;
        }

        if (!CreateTestBoEx(ctx.hDevice, ctx.hPagingQueue, ctx.hPagingSync, (SIZE_T)PITCH * H, Vc7TierCachedReadback, VC7_ALLOC_FLAG_RENDER_TARGET, W, H, PITCH, &rtBo) ||
            !CreateTestBo(ctx.hDevice, ctx.hPagingQueue, ctx.hPagingSync, dsLayout.TotalBytes, Vc7TierWriteCombined, W, H, dsLayout.Slices[0].Stride, &dsBo) ||
            !CreateTestBo(ctx.hDevice, ctx.hPagingQueue, ctx.hPagingSync, cubeLayout.TotalBytes, Vc7TierWriteCombined, 64u, 64u * 6u, cubeLayout.Slices[0].Stride, &cubeBo) ||
            !CreateTestBo(ctx.hDevice, ctx.hPagingQueue, ctx.hPagingSync, bcLayout.TotalBytes, Vc7TierWriteCombined, 64u, 64u, bcLayout.Slices[0].Stride, &bcBo[0]) ||
            !CreateTestBo(ctx.hDevice, ctx.hPagingQueue, ctx.hPagingSync, bcLayout.TotalBytes, Vc7TierWriteCombined, 64u, 64u, bcLayout.Slices[0].Stride, &bcBo[1]) ||
            !CreateTestBo(ctx.hDevice, ctx.hPagingQueue, ctx.hPagingSync, bcLayout.TotalBytes, Vc7TierWriteCombined, 64u, 64u, bcLayout.Slices[0].Stride, &bcBo[2]) ||
            !CreateTestBo(ctx.hDevice, ctx.hPagingQueue, ctx.hPagingSync, a8Layout.TotalBytes, Vc7TierWriteCombined, 64u, 64u, a8Layout.Slices[0].Stride, &a8Bo)) {
            fprintf(stderr, "4096_CUBE_STENCIL: sub2-4 BO creation failed\n");
            goto sub234_cleanup;
        }

        /* --- Subtest 2: 6-Face TextureCube (+X Red, -X Cyan, +Y Green, -Y Magenta, +Z Blue, -Z Yellow) + nointerpolation --- */
        {
            static const uint32_t kFaceRgba[6] = {
                0xFF0000FFu, /* +X Red */
                0xFFFFFF00u, /* -X Cyan */
                0xFF00FF00u, /* +Y Green */
                0xFFFF00FFu, /* -Y Magenta */
                0xFFFF0000u, /* +Z Blue */
                0xFF00FFFFu  /* -Z Yellow */
            };
            static const float kFaceDirs[6][3] = {
                {  1.0f,  0.0f,  0.0f },
                { -1.0f,  0.0f,  0.0f },
                {  0.0f,  1.0f,  0.0f },
                {  0.0f, -1.0f,  0.0f },
                {  0.0f,  0.0f,  1.0f },
                {  0.0f,  0.0f, -1.0f }
            };
            static const int kExpRgb[6][3] = {
                { 255,   0,   0 },
                {   0, 255, 255 },
                {   0, 255,   0 },
                { 255,   0, 255 },
                {   0,   0, 255 },
                { 255, 255,   0 }
            };
            uint32_t faceBuf[64 * 64];
            PVOID ptr = NULL;
            if (!LockTestBo(ctx.hDevice, &cubeBo, &ptr)) goto sub234_cleanup;
            ZeroMemory(ptr, cubeLayout.TotalBytes);
            for (uint32_t f = 0; f < 6u; f++) {
                for (uint32_t i = 0; i < 64u * 64u; i++) faceBuf[i] = kFaceRgba[f];
                Vc7V3dUploadTiledLayer(ptr, &cubeLayout, 0u, f, faceBuf, 64u * 4u);
            }
            UnlockTestBo(ctx.hDevice, &cubeBo);

            VC7_GPU_ARENA arena;
            uint32_t coordVa = 0, vsVa = 0, fsVa = 0, vbVa = 0, texStateVa = 0, sampStateVa = 0;
            VC7_PASS_BUILDER pass;
            VC7_RT_DESC rtDesc;
            VC7_DRAW_CALL draw;
            VC7_CMD_PACKET pkt;

            if (!LockTestBo(ctx.hDevice, &ctx.ArenaBo, &ptr)) goto sub234_cleanup;
            ZeroMemory(ptr, 512u * 1024u);
            arena.CpuBase   = (uint8_t *)ptr;
            arena.GpuVaBase = (uint32_t)ctx.ArenaBo.GpuVa;
            arena.Capacity  = 2u * 1024u * 1024u;
            arena.Offset    = 0;

            if (!UploadQpuStage(&arena, &progCube.Coord, &coordVa) ||
                !UploadQpuStage(&arena, &progCube.Vs,    &vsVa) ||
                !UploadQpuStage(&arena, &progCube.Fs,    &fsVa)) {
                UnlockTestBo(ctx.hDevice, &ctx.ArenaBo);
                goto sub234_cleanup;
            }
            uint8_t *texSt  = Vc7V3dArenaAlloc(&arena, 32u, 32u, &texStateVa);
            uint8_t *sampSt = Vc7V3dArenaAlloc(&arena, 32u, 32u, &sampStateVa);
            Vc7V3dPackTextureState71(&cubeLayout, (uint32_t)cubeBo.GpuVa, 0u, 1u, texSt);
            Vc7V3dPackSamplerState71(true, true, true, VC7_WRAP_CLAMP, VC7_WRAP_CLAMP, VC7_WRAP_CLAMP,
                                     0.0f, 0.0f, 0.0f, NULL, sampSt);

            /* 6 quads (3 cols x 2 rows) = 36 vertices; provoking vertex 0 has flatTint=(1,1,1,1),
             * vertices 1 & 2 have (0,0,0,1) to simultaneously prove FLAT_SHADE_FLAGS! */
            CUBE_VERTEX *vb = (CUBE_VERTEX *)Vc7V3dArenaAlloc(&arena, 36u * sizeof(CUBE_VERTEX), 16u, &vbVa);
            for (uint32_t f = 0; f < 6u; f++) {
                uint32_t col = f % 3u;
                uint32_t row = f / 3u;
                float x0 = -0.9f + (float)col * 0.6f;
                float x1 = x0 + 0.5f;
                float y1 =  0.9f - (float)row * 0.9f;
                float y0 = y1 - 0.7f;
                float dx = kFaceDirs[f][0], dy = kFaceDirs[f][1], dz = kFaceDirs[f][2];
                CUBE_VERTEX *q = vb + f * 6u;
                q[0] = (CUBE_VERTEX){ x0, y1, dx, dy, dz, 1.0f, 1.0f, 1.0f, 1.0f };
                q[1] = (CUBE_VERTEX){ x1, y1, dx, dy, dz, 0.0f, 0.0f, 0.0f, 1.0f };
                q[2] = (CUBE_VERTEX){ x1, y0, dx, dy, dz, 0.0f, 0.0f, 0.0f, 1.0f };
                q[3] = (CUBE_VERTEX){ x0, y1, dx, dy, dz, 1.0f, 1.0f, 1.0f, 1.0f };
                q[4] = (CUBE_VERTEX){ x1, y0, dx, dy, dz, 0.0f, 0.0f, 0.0f, 1.0f };
                q[5] = (CUBE_VERTEX){ x0, y0, dx, dy, dz, 0.0f, 0.0f, 0.0f, 1.0f };
            }

            ZeroMemory(&rtDesc, sizeof(rtDesc));
            rtDesc.GpuVa          = (uint32_t)rtBo.GpuVa;
            rtDesc.Width          = W;
            rtDesc.Height         = H;
            rtDesc.StrideBytes    = PITCH;
            rtDesc.Tiling         = 0;
            rtDesc.Format         = VC7_FMT_B8G8R8A8_UNORM;
            rtDesc.LoadExisting   = false;
            rtDesc.StoreResult    = true;
            rtDesc.ClearColorRgba = CLEAR_BGRA;

            if (!Vc7V3dPassBegin(&pass, &arena, &rtDesc, NULL)) {
                UnlockTestBo(ctx.hDevice, &ctx.ArenaBo);
                goto sub234_cleanup;
            }
            ZeroMemory(&draw, sizeof(draw));
            draw.Program                = &progCube;
            draw.CoordCodeGpuVa         = coordVa;
            draw.VsCodeGpuVa            = vsVa;
            draw.FsCodeGpuVa            = fsVa;
            draw.Viewport.Width         = (float)W;
            draw.Viewport.Height        = (float)H;
            draw.Viewport.MinDepth      = 0.0f;
            draw.Viewport.MaxDepth      = 1.0f;
            draw.Viewport.FlipYForD3d   = true;
            draw.Scissor.Right          = W;
            draw.Scissor.Bottom         = H;
            draw.Raster.CullMode        = VC7_CULL_NONE;
            draw.Raster.DepthClipEnable = true;
            draw.Blend.WriteMask        = 0xFu;
            draw.FsBindings.Textures[0].StateGpuVa = texStateVa;
            draw.FsBindings.Textures[0].Width      = 64u;
            draw.FsBindings.Textures[0].Height     = 64u;
            draw.FsBindings.Textures[0].Depth      = 6u;
            draw.FsBindings.Textures[0].MipLevels  = 1u;
            draw.FsBindings.Samplers[0].StateGpuVa = sampStateVa;
            draw.Topology               = VC7_PRIM_TRIANGLES;
            draw.IndexOrVertexCount     = 36u;
            draw.InstanceCount          = 1u;
            draw.AttrCount              = 3u;
            draw.Attrs[0] = (VC7_VERTEX_ATTR){ 0, vbVa, 36u * sizeof(CUBE_VERTEX), 0,  sizeof(CUBE_VERTEX), 0, VC7_VFMT_R32G32_FLOAT };
            draw.Attrs[1] = (VC7_VERTEX_ATTR){ 1, vbVa, 36u * sizeof(CUBE_VERTEX), 8,  sizeof(CUBE_VERTEX), 0, VC7_VFMT_R32G32B32_FLOAT };
            draw.Attrs[2] = (VC7_VERTEX_ATTR){ 2, vbVa, 36u * sizeof(CUBE_VERTEX), 20, sizeof(CUBE_VERTEX), 0, VC7_VFMT_R32G32B32A32_FLOAT };

            if (!Vc7V3dPassEmitDraw(&pass, &draw) ||
                !Vc7V3dPassEnd(&pass, (uint32_t)ctx.QmaBo.GpuVa, 262144u, (uint32_t)ctx.QtsBo.GpuVa, true, &pkt)) {
                UnlockTestBo(ctx.hDevice, &ctx.ArenaBo);
                goto sub234_cleanup;
            }
            UnlockTestBo(ctx.hDevice, &ctx.ArenaBo);

            NTSTATUS st = SubmitPacketsAndWait(ctx.hDevice, ctx.hContext, ctx.hFence, &ctx.FenceVal, &ctx.CmdBo, &pkt, 1, 5000);
            if (!NT_SUCCESS(st)) {
                fprintf(stderr, "CUBE_TEST: submit failed 0x%08lX\n", (unsigned long)st);
                goto sub234_cleanup;
            }

            if (!LockTestBo(ctx.hDevice, &rtBo, &ptr)) goto sub234_cleanup;
            const uint32_t *px = (const uint32_t *)ptr;
            uint32_t got[6];
            sub2Ok = TRUE;
            for (uint32_t f = 0; f < 6u; f++) {
                uint32_t col = f % 3u;
                uint32_t row = f / 3u;
                float cxNdc = -0.9f + (float)col * 0.6f + 0.25f;
                float cyNdc =  0.9f - (float)row * 0.9f - 0.35f;
                uint32_t sx = (uint32_t)((cxNdc * 0.5f + 0.5f) * (float)W);
                uint32_t sy = (uint32_t)((0.5f - cyNdc * 0.5f) * (float)H);
                got[f] = px[sy * W + sx];
                if (!CheckRgbaApprox(got[f], kExpRgb[f][0], kExpRgb[f][1], kExpRgb[f][2], 255, 10)) {
                    sub2Ok = FALSE;
                }
            }
            UnlockTestBo(ctx.hDevice, &rtBo);
            printf("TEST_CUBE_FLAT: +X=0x%08X -X=0x%08X +Y=0x%08X -Y=0x%08X +Z=0x%08X -Z=0x%08X -> %s\n",
                   got[0], got[1], got[2], got[3], got[4], got[5], sub2Ok ? "PASS" : "FAIL");
        }

        /* --- Subtest 3: BC1/BC2/BC3 Mipmapped UIF Transcoder + A8_UNORM Swizzle --- */
        {
            static const VC7_BC_FORMAT kBcFmts[3] = { VC7_BC1_UNORM, VC7_BC2_UNORM, VC7_BC3_UNORM };
            static const uint16_t kMip0Rgb565[3]  = { 0xF800u, 0x07E0u, 0x001Fu }; /* Red, Green, Blue */
            static const uint8_t  kMip0Alpha[3]   = { 0xFFu,   0x88u,   0xCCu   };
            uint8_t bcScratch[16u * 16u * 16u];
            PVOID ptr = NULL;

            for (int f = 0; f < 3; f++) {
                if (!LockTestBo(ctx.hDevice, &bcBo[f], &ptr)) goto sub234_cleanup;
                ZeroMemory(ptr, bcLayout.TotalBytes);
                for (uint32_t m = 0; m < 7u; m++) {
                    uint32_t mw = (64u >> m) ? (64u >> m) : 1u;
                    uint32_t mh = (64u >> m) ? (64u >> m) : 1u;
                    uint16_t col565 = (m == 0u) ? kMip0Rgb565[f] : 0xFFE0u; /* Mip 1..6 = Yellow */
                    uint8_t  aByte  = (m == 0u) ? kMip0Alpha[f]  : 0xFFu;
                    FillSolidBcBlocks(bcScratch, mw, mh, kBcFmts[f], col565, aByte);
                    if (!Vc7V3dTranscodeBcToTiledUif(ptr, &bcLayout, m, 0u, kBcFmts[f], bcScratch, 0u)) {
                        UnlockTestBo(ctx.hDevice, &bcBo[f]);
                        fprintf(stderr, "BC_UIF: TranscodeBcToTiledUif failed f=%d m=%u\n", f, m);
                        goto sub234_cleanup;
                    }
                }
                UnlockTestBo(ctx.hDevice, &bcBo[f]);
            }

            /* Fill 64x64 A8_UNORM texture with 0xC0 */
            {
                uint8_t a8Lin[64 * 64];
                memset(a8Lin, 0xC0, sizeof(a8Lin));
                if (!LockTestBo(ctx.hDevice, &a8Bo, &ptr)) goto sub234_cleanup;
                ZeroMemory(ptr, a8Layout.TotalBytes);
                Vc7V3dUploadTiledTexture(ptr, &a8Layout, 0u, a8Lin, 64u);
                UnlockTestBo(ctx.hDevice, &a8Bo);
            }

            VC7_GPU_ARENA arena;
            uint32_t coordVa = 0, vsVa = 0, fsVa = 0, cbVa = 0, vbVa = 0, ib16Va = 0;
            uint32_t bcTexVa[3] = { 0, 0, 0 }, a8TexVa = 0, sampMip0Va = 0, sampMip6Va = 0;
            VC7_PASS_BUILDER pass;
            VC7_RT_DESC rtDesc;
            VC7_DRAW_CALL draw;
            VC7_CMD_PACKET pkt;

            if (!LockTestBo(ctx.hDevice, &ctx.ArenaBo, &ptr)) goto sub234_cleanup;
            ZeroMemory(ptr, 512u * 1024u);
            arena.CpuBase   = (uint8_t *)ptr;
            arena.GpuVaBase = (uint32_t)ctx.ArenaBo.GpuVa;
            arena.Capacity  = 2u * 1024u * 1024u;
            arena.Offset    = 0;

            if (!UploadQpuStage(&arena, &prog3d.Coord, &coordVa) ||
                !UploadQpuStage(&arena, &prog3d.Vs,    &vsVa) ||
                !UploadQpuStage(&arena, &prog3d.Fs,    &fsVa)) {
                UnlockTestBo(ctx.hDevice, &ctx.ArenaBo);
                goto sub234_cleanup;
            }
            float *mvp = (float *)Vc7V3dArenaAlloc(&arena, 64u, 16u, &cbVa);
            ZeroMemory(mvp, 64u);
            mvp[0] = 1.0f; mvp[5] = 1.0f; mvp[10] = 1.0f; mvp[15] = 1.0f;

            for (int f = 0; f < 3; f++) {
                uint8_t *st = Vc7V3dArenaAlloc(&arena, 32u, 32u, &bcTexVa[f]);
                Vc7V3dPackTextureState71(&bcLayout, (uint32_t)bcBo[f].GpuVa, 0u, 7u, st);
            }
            {
                uint8_t *st = Vc7V3dArenaAlloc(&arena, 32u, 32u, &a8TexVa);
                Vc7V3dPackTextureState71(&a8Layout, (uint32_t)a8Bo.GpuVa, 0u, 1u, st);
            }
            uint8_t *s0 = Vc7V3dArenaAlloc(&arena, 32u, 32u, &sampMip0Va);
            uint8_t *s6 = Vc7V3dArenaAlloc(&arena, 32u, 32u, &sampMip6Va);
            Vc7V3dPackSamplerState71(true, true, true, VC7_WRAP_CLAMP, VC7_WRAP_CLAMP, VC7_WRAP_CLAMP, 0.0f, 0.0f, 0.0f, NULL, s0);
            Vc7V3dPackSamplerState71(true, true, true, VC7_WRAP_CLAMP, VC7_WRAP_CLAMP, VC7_WRAP_CLAMP, 6.0f, 6.0f, 0.0f, NULL, s6);

            QUAD3D_VERTEX *vb = (QUAD3D_VERTEX *)Vc7V3dArenaAlloc(&arena, 4u * sizeof(QUAD3D_VERTEX), 16u, &vbVa);
            vb[0] = (QUAD3D_VERTEX){ -1.0f,  1.0f, 0.5f, 0.0f, 0.0f };
            vb[1] = (QUAD3D_VERTEX){  1.0f,  1.0f, 0.5f, 1.0f, 0.0f };
            vb[2] = (QUAD3D_VERTEX){  1.0f, -1.0f, 0.5f, 1.0f, 1.0f };
            vb[3] = (QUAD3D_VERTEX){ -1.0f, -1.0f, 0.5f, 0.0f, 1.0f };
            uint16_t *ib16 = (uint16_t *)Vc7V3dArenaAlloc(&arena, 16u, 16u, &ib16Va);
            ib16[0] = 0; ib16[1] = 1; ib16[2] = 2; ib16[3] = 0; ib16[4] = 2; ib16[5] = 3;

            /* 7 quads in a 4x2 grid: top row BC1/BC2/BC3 mip0 + A8; bottom row BC1/BC2/BC3 mip6 (1x1 tail) */
            uint32_t instVa[7];
            static const float kQx[7] = { -0.75f, -0.25f,  0.25f,  0.75f, -0.75f, -0.25f,  0.25f };
            static const float kQy[7] = {  0.50f,  0.50f,  0.50f,  0.50f, -0.50f, -0.50f, -0.50f };
            for (int q = 0; q < 7; q++) {
                QUAD3D_INST *ins = (QUAD3D_INST *)Vc7V3dArenaAlloc(&arena, sizeof(QUAD3D_INST), 16u, &instVa[q]);
                *ins = (QUAD3D_INST){ kQx[q], kQy[q], 0.20f, 0.35f, 1.0f, 1.0f, 1.0f, 1.0f };
            }

            ZeroMemory(&rtDesc, sizeof(rtDesc));
            rtDesc.GpuVa          = (uint32_t)rtBo.GpuVa;
            rtDesc.Width          = W;
            rtDesc.Height         = H;
            rtDesc.StrideBytes    = PITCH;
            rtDesc.Tiling         = 0;
            rtDesc.Format         = VC7_FMT_B8G8R8A8_UNORM;
            rtDesc.LoadExisting   = false;
            rtDesc.StoreResult    = true;
            rtDesc.ClearColorRgba = CLEAR_BGRA;

            if (!Vc7V3dPassBegin(&pass, &arena, &rtDesc, NULL)) {
                UnlockTestBo(ctx.hDevice, &ctx.ArenaBo);
                goto sub234_cleanup;
            }
            ZeroMemory(&draw, sizeof(draw));
            draw.Program                = &prog3d;
            draw.CoordCodeGpuVa         = coordVa;
            draw.VsCodeGpuVa            = vsVa;
            draw.FsCodeGpuVa            = fsVa;
            draw.Viewport.Width         = (float)W;
            draw.Viewport.Height        = (float)H;
            draw.Viewport.MinDepth      = 0.0f;
            draw.Viewport.MaxDepth      = 1.0f;
            draw.Viewport.FlipYForD3d   = true;
            draw.Scissor.Right          = W;
            draw.Scissor.Bottom         = H;
            draw.Raster.CullMode        = VC7_CULL_NONE;
            draw.Raster.DepthClipEnable = true;
            draw.Blend.WriteMask        = 0xFu;
            draw.VsBindings.UboGpuVa[0] = cbVa;
            draw.VsBindings.UboSize[0]  = 64u;
            draw.FsBindings.Textures[0].Width     = 64u;
            draw.FsBindings.Textures[0].Height    = 64u;
            draw.FsBindings.Textures[0].Depth     = 1u;
            draw.Topology               = VC7_PRIM_TRIANGLES;
            draw.Indexed                = true;
            draw.IndexBufferGpuVa       = ib16Va;
            draw.IndexBufferSizeBytes   = 12u;
            draw.IndexOrVertexCount     = 6u;
            draw.InstanceCount          = 1u;
            draw.AttrCount              = 4u;
            draw.Attrs[0] = (VC7_VERTEX_ATTR){ 0, vbVa, 4u * sizeof(QUAD3D_VERTEX), 0,  sizeof(QUAD3D_VERTEX), 0, VC7_VFMT_R32G32B32_FLOAT };
            draw.Attrs[1] = (VC7_VERTEX_ATTR){ 1, vbVa, 4u * sizeof(QUAD3D_VERTEX), 12, sizeof(QUAD3D_VERTEX), 0, VC7_VFMT_R32G32_FLOAT };

            for (int q = 0; q < 7; q++) {
                if (q < 3) {
                    draw.FsBindings.Textures[0].StateGpuVa = bcTexVa[q];
                    draw.FsBindings.Textures[0].MipLevels  = 7u;
                    draw.FsBindings.Samplers[0].StateGpuVa = sampMip0Va;
                } else if (q == 3) {
                    draw.FsBindings.Textures[0].StateGpuVa = a8TexVa;
                    draw.FsBindings.Textures[0].MipLevels  = 1u;
                    draw.FsBindings.Samplers[0].StateGpuVa = sampMip0Va;
                } else {
                    draw.FsBindings.Textures[0].StateGpuVa = bcTexVa[q - 4];
                    draw.FsBindings.Textures[0].MipLevels  = 7u;
                    draw.FsBindings.Samplers[0].StateGpuVa = sampMip6Va;
                }
                draw.Attrs[2] = (VC7_VERTEX_ATTR){ 2, instVa[q], sizeof(QUAD3D_INST), 0,  sizeof(QUAD3D_INST), 1, VC7_VFMT_R32G32B32A32_FLOAT };
                draw.Attrs[3] = (VC7_VERTEX_ATTR){ 3, instVa[q], sizeof(QUAD3D_INST), 16, sizeof(QUAD3D_INST), 1, VC7_VFMT_R32G32B32A32_FLOAT };
                if (!Vc7V3dPassEmitDraw(&pass, &draw)) { UnlockTestBo(ctx.hDevice, &ctx.ArenaBo); goto sub234_cleanup; }
            }
            if (!Vc7V3dPassEnd(&pass, (uint32_t)ctx.QmaBo.GpuVa, 262144u, (uint32_t)ctx.QtsBo.GpuVa, true, &pkt)) {
                UnlockTestBo(ctx.hDevice, &ctx.ArenaBo);
                goto sub234_cleanup;
            }
            UnlockTestBo(ctx.hDevice, &ctx.ArenaBo);

            NTSTATUS st = SubmitPacketsAndWait(ctx.hDevice, ctx.hContext, ctx.hFence, &ctx.FenceVal, &ctx.CmdBo, &pkt, 1, 5000);
            if (!NT_SUCCESS(st)) {
                fprintf(stderr, "BC_UIF_A8: submit failed 0x%08lX\n", (unsigned long)st);
                goto sub234_cleanup;
            }

            if (!LockTestBo(ctx.hDevice, &rtBo, &ptr)) goto sub234_cleanup;
            const uint32_t *px = (const uint32_t *)ptr;
            uint32_t p[7];
            for (int q = 0; q < 7; q++) {
                uint32_t sx = (uint32_t)((kQx[q] * 0.5f + 0.5f) * (float)W);
                uint32_t sy = (uint32_t)((0.5f - kQy[q] * 0.5f) * (float)H);
                p[q] = px[sy * W + sx];
            }
            UnlockTestBo(ctx.hDevice, &rtBo);

            sub3Ok = CheckRgbaApprox(p[0], 255,   0,   0, 255,  8) && /* BC1 mip0 Red */
                     CheckRgbaApprox(p[1],   0, 255,   0, 0x88, 8) && /* BC2 mip0 Green A=0x88 */
                     CheckRgbaApprox(p[2],   0,   0, 255, 0xCC, 8) && /* BC3 mip0 Blue A=0xCC */
                     CheckRgbaApprox(p[3],   0,   0,   0, 0xC0, 4) && /* A8_UNORM (0,0,0,0xC0) */
                     CheckRgbaApprox(p[4], 255, 255,   0, 255,  8) && /* BC1 mip6 1x1 Yellow */
                     CheckRgbaApprox(p[5], 255, 255,   0, 255,  8) && /* BC2 mip6 1x1 Yellow */
                     CheckRgbaApprox(p[6], 255, 255,   0, 255,  8);   /* BC3 mip6 1x1 Yellow */
            printf("TEST_BC_UIF_A8: bc1=0x%08X bc2=0x%08X bc3=0x%08X a8=0x%08X tails=[0x%08X 0x%08X 0x%08X] -> %s\n",
                   p[0], p[1], p[2], p[3], p[4], p[5], p[6], sub3Ok ? "PASS" : "FAIL");
        }

        /* --- Subtest 4: D24_UNORM_S8_UINT Hardware Stencil Mask (Pass A write 0x55 -> Pass B EQUAL 0x55) --- */
        {
            PVOID ptr = NULL;
            VC7_GPU_ARENA arena;
            uint32_t coordVa = 0, vsVa = 0, fsVa = 0, vbMaskVa = 0, vbFullVa = 0;
            VC7_PASS_BUILDER pass;
            VC7_RT_DESC rtDesc;
            VC7_DS_DESC dsDesc;
            VC7_DRAW_CALL draw;
            VC7_CMD_PACKET pkt;

            if (!LockTestBo(ctx.hDevice, &ctx.ArenaBo, &ptr)) goto sub234_cleanup;
            ZeroMemory(ptr, 512u * 1024u);
            arena.CpuBase   = (uint8_t *)ptr;
            arena.GpuVaBase = (uint32_t)ctx.ArenaBo.GpuVa;
            arena.Capacity  = 2u * 1024u * 1024u;
            arena.Offset    = 0;

            if (!UploadQpuStage(&arena, &progTri.Coord, &coordVa) ||
                !UploadQpuStage(&arena, &progTri.Vs,    &vsVa) ||
                !UploadQpuStage(&arena, &progTri.Fs,    &fsVa)) {
                UnlockTestBo(ctx.hDevice, &ctx.ArenaBo);
                goto sub234_cleanup;
            }

            /* Central mask quad [-0.5..0.5, -0.5..0.5] -> px [64..192, 64..192] */
            TRI_VERTEX *vMask = (TRI_VERTEX *)Vc7V3dArenaAlloc(&arena, 6u * sizeof(TRI_VERTEX), 16u, &vbMaskVa);
            vMask[0] = (TRI_VERTEX){ -0.5f,  0.5f, 0.25f, 0.25f, 0.25f, 1.0f };
            vMask[1] = (TRI_VERTEX){  0.5f,  0.5f, 0.25f, 0.25f, 0.25f, 1.0f };
            vMask[2] = (TRI_VERTEX){  0.5f, -0.5f, 0.25f, 0.25f, 0.25f, 1.0f };
            vMask[3] = (TRI_VERTEX){ -0.5f,  0.5f, 0.25f, 0.25f, 0.25f, 1.0f };
            vMask[4] = (TRI_VERTEX){  0.5f, -0.5f, 0.25f, 0.25f, 0.25f, 1.0f };
            vMask[5] = (TRI_VERTEX){ -0.5f, -0.5f, 0.25f, 0.25f, 0.25f, 1.0f };

            /* Fullscreen green quad [-1..1, -1..1] */
            TRI_VERTEX *vFull = (TRI_VERTEX *)Vc7V3dArenaAlloc(&arena, 6u * sizeof(TRI_VERTEX), 16u, &vbFullVa);
            vFull[0] = (TRI_VERTEX){ -1.0f,  1.0f, 0.0f, 1.0f, 0.0f, 1.0f };
            vFull[1] = (TRI_VERTEX){  1.0f,  1.0f, 0.0f, 1.0f, 0.0f, 1.0f };
            vFull[2] = (TRI_VERTEX){  1.0f, -1.0f, 0.0f, 1.0f, 0.0f, 1.0f };
            vFull[3] = (TRI_VERTEX){ -1.0f,  1.0f, 0.0f, 1.0f, 0.0f, 1.0f };
            vFull[4] = (TRI_VERTEX){  1.0f, -1.0f, 0.0f, 1.0f, 0.0f, 1.0f };
            vFull[5] = (TRI_VERTEX){ -1.0f, -1.0f, 0.0f, 1.0f, 0.0f, 1.0f };

            /* Pass A: Clear RT + D24S8, draw central quad writing StencilRef = 0x55 with VC7_SOP_REPLACE */
            ZeroMemory(&rtDesc, sizeof(rtDesc));
            rtDesc.GpuVa          = (uint32_t)rtBo.GpuVa;
            rtDesc.Width          = W;
            rtDesc.Height         = H;
            rtDesc.StrideBytes    = PITCH;
            rtDesc.Tiling         = 0;
            rtDesc.Format         = VC7_FMT_B8G8R8A8_UNORM;
            rtDesc.LoadExisting   = false;
            rtDesc.StoreResult    = true;
            rtDesc.ClearColorRgba = CLEAR_BGRA;

            ZeroMemory(&dsDesc, sizeof(dsDesc));
            dsDesc.Enabled               = true;
            dsDesc.GpuVa                 = (uint32_t)dsBo.GpuVa;
            dsDesc.PaddedHeightUifBlocks = dsLayout.Slices[0].PaddedHeightUifBlocks;
            dsDesc.Tiling                = dsLayout.Slices[0].Tiling;
            dsDesc.Format                = VC7_FMT_D24_UNORM_S8_UINT;
            dsDesc.LoadExisting          = false;
            dsDesc.StoreResult           = true;
            dsDesc.ClearDepth            = 1.0f;
            dsDesc.ClearStencil          = 0u;

            if (!Vc7V3dPassBegin(&pass, &arena, &rtDesc, &dsDesc)) {
                UnlockTestBo(ctx.hDevice, &ctx.ArenaBo);
                goto sub234_cleanup;
            }
            ZeroMemory(&draw, sizeof(draw));
            draw.Program                    = &progTri;
            draw.CoordCodeGpuVa             = coordVa;
            draw.VsCodeGpuVa                = vsVa;
            draw.FsCodeGpuVa                = fsVa;
            draw.Viewport.Width             = (float)W;
            draw.Viewport.Height            = (float)H;
            draw.Viewport.MinDepth          = 0.0f;
            draw.Viewport.MaxDepth          = 1.0f;
            draw.Viewport.FlipYForD3d       = true;
            draw.Scissor.Right              = W;
            draw.Scissor.Bottom             = H;
            draw.Raster.CullMode            = VC7_CULL_NONE;
            draw.Raster.DepthClipEnable     = true;
            draw.Depth.StencilEnable        = true;
            draw.Depth.StencilReadMask      = 0xFFu;
            draw.Depth.StencilWriteMask     = 0xFFu;
            draw.Depth.StencilRef           = 0x55u;
            draw.Depth.Front.FailOp         = VC7_SOP_KEEP;
            draw.Depth.Front.DepthFailOp    = VC7_SOP_KEEP;
            draw.Depth.Front.PassOp         = VC7_SOP_REPLACE;
            draw.Depth.Front.Func           = VC7_CMP_ALWAYS;
            draw.Depth.Back                 = draw.Depth.Front;
            draw.Blend.WriteMask            = 0xFu;
            draw.Topology                   = VC7_PRIM_TRIANGLES;
            draw.IndexOrVertexCount         = 6u;
            draw.InstanceCount              = 1u;
            draw.AttrCount                  = 2u;
            draw.Attrs[0] = (VC7_VERTEX_ATTR){ 0, vbMaskVa, 6u * sizeof(TRI_VERTEX), 0, sizeof(TRI_VERTEX), 0, VC7_VFMT_R32G32_FLOAT };
            draw.Attrs[1] = (VC7_VERTEX_ATTR){ 1, vbMaskVa, 6u * sizeof(TRI_VERTEX), 8, sizeof(TRI_VERTEX), 0, VC7_VFMT_R32G32B32A32_FLOAT };

            if (!Vc7V3dPassEmitDraw(&pass, &draw) ||
                !Vc7V3dPassEnd(&pass, (uint32_t)ctx.QmaBo.GpuVa, 262144u, (uint32_t)ctx.QtsBo.GpuVa, true, &pkt)) {
                UnlockTestBo(ctx.hDevice, &ctx.ArenaBo);
                goto sub234_cleanup;
            }
            UnlockTestBo(ctx.hDevice, &ctx.ArenaBo);

            NTSTATUS st = SubmitPacketsAndWait(ctx.hDevice, ctx.hContext, ctx.hFence, &ctx.FenceVal, &ctx.CmdBo, &pkt, 1, 5000);
            if (!NT_SUCCESS(st)) {
                fprintf(stderr, "STENCIL Pass A failed 0x%08lX\n", (unsigned long)st);
                goto sub234_cleanup;
            }

            /* Pass B: LoadExisting RT + LoadExisting D24S8, draw fullscreen green quad with StencilFunc=EQUAL 0x55 */
            if (!LockTestBo(ctx.hDevice, &ctx.ArenaBo, &ptr)) goto sub234_cleanup;
            arena.CpuBase = (uint8_t *)ptr;
            rtDesc.LoadExisting = true;
            dsDesc.LoadExisting = true;
            dsDesc.StoreResult  = false;
            if (!Vc7V3dPassBegin(&pass, &arena, &rtDesc, &dsDesc)) {
                UnlockTestBo(ctx.hDevice, &ctx.ArenaBo);
                goto sub234_cleanup;
            }
            draw.Depth.StencilWriteMask  = 0x00u;
            draw.Depth.StencilRef        = 0x55u;
            draw.Depth.Front.PassOp      = VC7_SOP_KEEP;
            draw.Depth.Front.Func        = VC7_CMP_EQUAL;
            draw.Depth.Back              = draw.Depth.Front;
            draw.Attrs[0].BufferGpuVa    = vbFullVa;
            draw.Attrs[1].BufferGpuVa    = vbFullVa;

            if (!Vc7V3dPassEmitDraw(&pass, &draw) ||
                !Vc7V3dPassEnd(&pass, (uint32_t)ctx.QmaBo.GpuVa, 262144u, (uint32_t)ctx.QtsBo.GpuVa, true, &pkt)) {
                UnlockTestBo(ctx.hDevice, &ctx.ArenaBo);
                goto sub234_cleanup;
            }
            UnlockTestBo(ctx.hDevice, &ctx.ArenaBo);

            st = SubmitPacketsAndWait(ctx.hDevice, ctx.hContext, ctx.hFence, &ctx.FenceVal, &ctx.CmdBo, &pkt, 1, 5000);
            if (!NT_SUCCESS(st)) {
                fprintf(stderr, "STENCIL Pass B failed 0x%08lX\n", (unsigned long)st);
                goto sub234_cleanup;
            }

            if (!LockTestBo(ctx.hDevice, &rtBo, &ptr)) goto sub234_cleanup;
            const uint32_t *px = (const uint32_t *)ptr;
            uint32_t pCtr = px[128u * W + 128u];
            uint32_t pTL  = px[16u  * W + 16u];
            uint32_t pTR  = px[16u  * W + 240u];
            uint32_t pBL  = px[240u * W + 16u];
            uint32_t pBR  = px[240u * W + 240u];
            UnlockTestBo(ctx.hDevice, &rtBo);

            sub4Ok = CheckRgbaApprox(pCtr, 0, 255, 0, 255, 6) &&
                     pTL == CLEAR_BGRA && pTR == CLEAR_BGRA &&
                     pBL == CLEAR_BGRA && pBR == CLEAR_BGRA;
            printf("TEST_STENCIL_D24S8: ctr=0x%08X corners=[0x%08X 0x%08X 0x%08X 0x%08X] -> %s\n",
                   pCtr, pTL, pTR, pBL, pBR, sub4Ok ? "PASS" : "FAIL");
        }

sub234_cleanup:
        DestroyTestBo(ctx.hDevice, &a8Bo);
        DestroyTestBo(ctx.hDevice, &bcBo[2]);
        DestroyTestBo(ctx.hDevice, &bcBo[1]);
        DestroyTestBo(ctx.hDevice, &bcBo[0]);
        DestroyTestBo(ctx.hDevice, &cubeBo);
        DestroyTestBo(ctx.hDevice, &dsBo);
        DestroyTestBo(ctx.hDevice, &rtBo);
        if (!sub1Ok || !sub2Ok || !sub3Ok || !sub4Ok) goto cleanup;
    }

    QueryWddm2Telemetry(hAdapter, &wAfter);
    printf("TEST_4096_CUBE_STENCIL_STATS: clJobs=%llu->%llu mmuFaults=%llu->%llu lastVio=0x%llX\n",
           (unsigned long long)wBefore.Node0ClJobs, (unsigned long long)wAfter.Node0ClJobs,
           (unsigned long long)wBefore.MmuFaultCount, (unsigned long long)wAfter.MmuFaultCount,
           (unsigned long long)wAfter.LastMmuVioAddr);

    if (wAfter.MmuFaultCount == wBefore.MmuFaultCount && wAfter.Node0ClJobs >= wBefore.Node0ClJobs + 5ULL) {
        printf("TEST_4096_CUBE_STENCIL: PASS\n");
        rc = 0;
    } else {
        printf("TEST_4096_CUBE_STENCIL: FAIL\n");
    }

cleanup:
    DestroyM22Ctx(&ctx);
    Vc7V3dFreeGraphics(&progTri);
    Vc7V3dFreeGraphics(&progCube);
    Vc7V3dFreeGraphics(&prog3d);
    Vc7V3dCompilerDestroy(comp);
    return rc;
}

/* =========================================================================
 * GPU-HEADLESS-WP2: DPMS D3 Synthetic CRTC_VSYNC Flip Torture, HPD Trigger
 * & Headless Session 1 SwapChain + Desktop Screenshot Verification
 * (Resolves user32/d3d11/dxgi dynamically so static PE imports remain zero-user32)
 * ========================================================================= */

#ifndef CINTERFACE
#define CINTERFACE
#endif
#ifndef COBJMACROS
#define COBJMACROS
#endif
#include <d3d11_1.h>
#include <dxgi1_2.h>

typedef ATOM    (WINAPI *PFN_RegisterClassExW)(const WNDCLASSEXW *);
typedef HWND    (WINAPI *PFN_CreateWindowExW)(DWORD, LPCWSTR, LPCWSTR, DWORD, int, int, int, int, HWND, HMENU, HINSTANCE, LPVOID);
typedef BOOL    (WINAPI *PFN_ShowWindow)(HWND, int);
typedef BOOL    (WINAPI *PFN_DestroyWindow)(HWND);
typedef LRESULT (WINAPI *PFN_DefWindowProcW)(HWND, UINT, WPARAM, LPARAM);
typedef BOOL    (WINAPI *PFN_PeekMessageW)(LPMSG, HWND, UINT, UINT, UINT);
typedef BOOL    (WINAPI *PFN_TranslateMessage)(const MSG *);
typedef LRESULT (WINAPI *PFN_DispatchMessageW)(const MSG *);
typedef BOOL    (WINAPI *PFN_EnumDisplaySettingsW)(LPCWSTR, DWORD, DEVMODEW *);
typedef HDC     (WINAPI *PFN_GetDC)(HWND);
typedef int     (WINAPI *PFN_ReleaseDC)(HWND, HDC);
typedef int     (WINAPI *PFN_GetSystemMetrics)(int);

typedef HRESULT (WINAPI *PFN_D3D11CreateDevice)(
    IDXGIAdapter *, D3D_DRIVER_TYPE, HMODULE, UINT,
    const D3D_FEATURE_LEVEL *, UINT, UINT,
    ID3D11Device **, D3D_FEATURE_LEVEL *, ID3D11DeviceContext **);
typedef HRESULT (WINAPI *PFN_CreateDXGIFactory1)(REFIID, void **);

typedef struct _DYN_GUI_APIS {
    HMODULE                  hUser32;
    HMODULE                  hD3d11;
    HMODULE                  hDxgi;
    PFN_RegisterClassExW     pRegisterClassExW;
    PFN_CreateWindowExW      pCreateWindowExW;
    PFN_ShowWindow           pShowWindow;
    PFN_DestroyWindow        pDestroyWindow;
    PFN_DefWindowProcW       pDefWindowProcW;
    PFN_PeekMessageW         pPeekMessageW;
    PFN_TranslateMessage     pTranslateMessage;
    PFN_DispatchMessageW     pDispatchMessageW;
    PFN_EnumDisplaySettingsW pEnumDisplaySettingsW;
    PFN_GetDC                pGetDC;
    PFN_ReleaseDC            pReleaseDC;
    PFN_GetSystemMetrics     pGetSystemMetrics;
    PFN_D3D11CreateDevice    pD3D11CreateDevice;
    PFN_CreateDXGIFactory1   pCreateDXGIFactory1;
} DYN_GUI_APIS;

static DYN_GUI_APIS g_Gui;

static LRESULT CALLBACK
Wp3TestWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (g_Gui.pDefWindowProcW != NULL) {
        return g_Gui.pDefWindowProcW(hWnd, msg, wParam, lParam);
    }
    return 0;
}

static BOOL
LoadDynGuiApis(void)
{
    if (g_Gui.pD3D11CreateDevice != NULL) {
        return TRUE;
    }
    g_Gui.hUser32 = LoadLibraryW(L"user32.dll");
    g_Gui.hD3d11  = LoadLibraryW(L"d3d11.dll");
    g_Gui.hDxgi   = LoadLibraryW(L"dxgi.dll");
    if (!g_Gui.hUser32 || !g_Gui.hD3d11 || !g_Gui.hDxgi) {
        fprintf(stderr, "LoadDynGuiApis: LoadLibrary failed\n");
        return FALSE;
    }
    g_Gui.pRegisterClassExW     = (PFN_RegisterClassExW)(void *)GetProcAddress(g_Gui.hUser32, "RegisterClassExW");
    g_Gui.pCreateWindowExW      = (PFN_CreateWindowExW)(void *)GetProcAddress(g_Gui.hUser32, "CreateWindowExW");
    g_Gui.pShowWindow           = (PFN_ShowWindow)(void *)GetProcAddress(g_Gui.hUser32, "ShowWindow");
    g_Gui.pDestroyWindow        = (PFN_DestroyWindow)(void *)GetProcAddress(g_Gui.hUser32, "DestroyWindow");
    g_Gui.pDefWindowProcW       = (PFN_DefWindowProcW)(void *)GetProcAddress(g_Gui.hUser32, "DefWindowProcW");
    g_Gui.pPeekMessageW         = (PFN_PeekMessageW)(void *)GetProcAddress(g_Gui.hUser32, "PeekMessageW");
    g_Gui.pTranslateMessage     = (PFN_TranslateMessage)(void *)GetProcAddress(g_Gui.hUser32, "TranslateMessage");
    g_Gui.pDispatchMessageW     = (PFN_DispatchMessageW)(void *)GetProcAddress(g_Gui.hUser32, "DispatchMessageW");
    g_Gui.pEnumDisplaySettingsW = (PFN_EnumDisplaySettingsW)(void *)GetProcAddress(g_Gui.hUser32, "EnumDisplaySettingsW");
    g_Gui.pGetDC                = (PFN_GetDC)(void *)GetProcAddress(g_Gui.hUser32, "GetDC");
    g_Gui.pReleaseDC            = (PFN_ReleaseDC)(void *)GetProcAddress(g_Gui.hUser32, "ReleaseDC");
    g_Gui.pGetSystemMetrics     = (PFN_GetSystemMetrics)(void *)GetProcAddress(g_Gui.hUser32, "GetSystemMetrics");
    g_Gui.pD3D11CreateDevice    = (PFN_D3D11CreateDevice)(void *)GetProcAddress(g_Gui.hD3d11, "D3D11CreateDevice");
    g_Gui.pCreateDXGIFactory1   = (PFN_CreateDXGIFactory1)(void *)GetProcAddress(g_Gui.hDxgi, "CreateDXGIFactory1");
    return (g_Gui.pRegisterClassExW && g_Gui.pCreateWindowExW && g_Gui.pShowWindow &&
            g_Gui.pDestroyWindow && g_Gui.pDefWindowProcW && g_Gui.pPeekMessageW &&
            g_Gui.pTranslateMessage && g_Gui.pDispatchMessageW && g_Gui.pEnumDisplaySettingsW &&
            g_Gui.pGetDC && g_Gui.pReleaseDC && g_Gui.pGetSystemMetrics &&
            g_Gui.pD3D11CreateDevice && g_Gui.pCreateDXGIFactory1);
}

static void
PumpWndMessagesForMs(DWORD DurationMs)
{
    LARGE_INTEGER freq, t0, now;
    MSG msg;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&t0);
    for (;;) {
        while (g_Gui.pPeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
            g_Gui.pTranslateMessage(&msg);
            g_Gui.pDispatchMessageW(&msg);
        }
        QueryPerformanceCounter(&now);
        if (QpcToMs(t0, now, freq) >= (double)DurationMs) {
            break;
        }
        Sleep(10);
    }
}

static BOOL
SendDpmsEscape(D3DKMT_HANDLE hAdapter, ULONG TargetId, BOOL DpmsOff)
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

static int
CmdSetDpms(D3DKMT_HANDLE hAdapter, const char *TargetStr, ULONG DpmsOff)
{
    ULONG tid = 0xFFFFFFFFUL;
    VC7_WDDM2_ESCAPE_PACKET w2;
    if (_stricmp(TargetStr, "0") == 0) {
        tid = 0UL;
    } else if (_stricmp(TargetStr, "1") == 0) {
        tid = 1UL;
    } else if (_stricmp(TargetStr, "all") == 0) {
        tid = 0xFFFFFFFFUL;
    } else {
        fprintf(stderr, "Invalid target '%s' (expected 0, 1, or all)\n", TargetStr);
        return 1;
    }
    if (!SendDpmsEscape(hAdapter, tid, DpmsOff != 0)) {
        fprintf(stderr, "Vc7EscapeTestDpms(tid=0x%lX, dpmsOff=%lu) failed\n", tid, DpmsOff);
        return 1;
    }
    QueryWddm2Telemetry(hAdapter, &w2);
    printf("SET_DPMS: target=%s dpmsOff=%lu -> tgt0(pwr=%lu dpms=%lu) tgt1(pwr=%lu dpms=%lu)\n",
           TargetStr, DpmsOff,
           w2.Base.Targets[0].PoweredOn, w2.Base.Targets[0].DpmsOff,
           w2.Base.Targets[1].PoweredOn, w2.Base.Targets[1].DpmsOff);
    return 0;
}

static int
CmdTriggerHpd(D3DKMT_HANDLE hAdapter)
{
    D3DKMT_ESCAPE esc;
    VC7_ESCAPE_PACKET pkt;
    VC7_WDDM2_ESCAPE_PACKET w2;
    ZeroMemory(&esc, sizeof(esc));
    ZeroMemory(&pkt, sizeof(pkt));
    pkt.Magic   = VC7_ESCAPE_MAGIC;
    pkt.Version = VC7_ESCAPE_VERSION;
    pkt.Op      = Vc7EscapeRestoreVidPn;
    pkt.Param0  = 1UL; /* Trigger live Vc7ProcessHpdChanges */
    esc.hAdapter              = hAdapter;
    esc.Type                  = D3DKMT_ESCAPE_DRIVERPRIVATE;
    esc.pPrivateDriverData    = &pkt;
    esc.PrivateDriverDataSize = sizeof(pkt);
    if (!NT_SUCCESS(D3DKMTEscape(&esc))) {
        fprintf(stderr, "Vc7EscapeRestoreVidPn(HPD trigger) failed\n");
        return 1;
    }
    QueryWddm2Telemetry(hAdapter, &w2);
    printf("TRIGGER_HPD: hpdCount=%llu tgt0(conn=%lu pwr=%lu mode=%lux%lu@%luHz) tgt1(conn=%lu pwr=%lu mode=%lux%lu@%luHz)\n",
           (unsigned long long)w2.Base.HpdCount,
           w2.Base.Targets[0].Connected, w2.Base.Targets[0].PoweredOn,
           w2.Base.Targets[0].ActiveW, w2.Base.Targets[0].ActiveH, w2.Base.Targets[0].ActiveHz,
           w2.Base.Targets[1].Connected, w2.Base.Targets[1].PoweredOn,
           w2.Base.Targets[1].ActiveW, w2.Base.Targets[1].ActiveH, w2.Base.Targets[1].ActiveHz);
    return 0;
}

typedef struct _WP3_PRESENT_WORKER {
    ID3D11Device           *Dev;
    ID3D11DeviceContext    *Ctx;
    IDXGISwapChain1        *Swap;
    ID3D11RenderTargetView *Rtv;
    volatile LONG           StopFlag;
    volatile LONG           InD3Window;
    volatile LONG           WarmupDone;
    volatile LONG           TotalFrames;
    volatile LONG           D3Frames;
    volatile LONG           OccludedFrames;
    volatile LONG           FailedPresents;
    volatile LONG           LastHr;
    volatile LONG           StallsOver50Ms;
    volatile LONG           StallsOver100Ms;
    volatile LONGLONG       MaxPresentUs;
    volatile LONGLONG       MaxD3PresentUs;
} WP3_PRESENT_WORKER;

static void
AtomicMaxI64(volatile LONGLONG *Dst, LONGLONG Val)
{
    for (;;) {
        LONGLONG cur = *Dst;
        if (Val <= cur) break;
        if (InterlockedCompareExchange64(Dst, Val, cur) == cur) break;
    }
}

static DWORD WINAPI
Wp3PresentThreadProc(LPVOID Param)
{
    WP3_PRESENT_WORKER *w = (WP3_PRESENT_WORKER *)Param;
    LARGE_INTEGER freq, tPrev, tNow;
    UINT frameIdx = 0;

    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&tPrev);

    while (InterlockedCompareExchange(&w->StopFlag, 0, 0) == 0) {
        FLOAT col[4];
        HRESULT hr;
        col[0] = (FLOAT)((frameIdx * 7u) & 0xFFu) / 255.0f;
        col[1] = (FLOAT)(0x40u + ((frameIdx * 3u) & 0x7Fu)) / 255.0f;
        col[2] = (FLOAT)(0x90u + ((frameIdx * 5u) & 0x3Fu)) / 255.0f;
        col[3] = 1.0f;

        ID3D11DeviceContext_OMSetRenderTargets(w->Ctx, 1, &w->Rtv, NULL);
        ID3D11DeviceContext_ClearRenderTargetView(w->Ctx, w->Rtv, col);

        hr = IDXGISwapChain1_Present(w->Swap, 1, 0);
        QueryPerformanceCounter(&tNow);

        if (FAILED(hr)) {
            (VOID)InterlockedExchange(&w->LastHr, (LONG)hr);
            (VOID)InterlockedIncrement(&w->FailedPresents);
            break;
        }
        if (hr == DXGI_STATUS_OCCLUDED) {
            (VOID)InterlockedIncrement(&w->OccludedFrames);
            Sleep(16);
            QueryPerformanceCounter(&tNow);
        }

        if (frameIdx >= 30u) {
            LONGLONG dtUs = ((tNow.QuadPart - tPrev.QuadPart) * 1000000LL) / freq.QuadPart;
            (VOID)InterlockedExchange(&w->WarmupDone, 1L);
            AtomicMaxI64(&w->MaxPresentUs, dtUs);
            if (InterlockedCompareExchange(&w->InD3Window, 0, 0) != 0) {
                (VOID)InterlockedIncrement(&w->D3Frames);
                AtomicMaxI64(&w->MaxD3PresentUs, dtUs);
            }
            if (dtUs > 50000LL) {
                (VOID)InterlockedIncrement(&w->StallsOver50Ms);
            }
            if (dtUs > 100000LL) {
                (VOID)InterlockedIncrement(&w->StallsOver100Ms);
            }
        }

        tPrev = tNow;
        frameIdx++;
        (VOID)InterlockedIncrement(&w->TotalFrames);
    }
    return 0;
}

static BOOL
CreateWp3SwapChainContext(
    UINT Width,
    UINT Height,
    HWND *OutHwnd,
    ID3D11Device **OutDev,
    ID3D11DeviceContext **OutCtx,
    IDXGISwapChain1 **OutSwap,
    ID3D11RenderTargetView **OutRtv
)
{
    static const GUID kIidIdxgiDevice   = { 0x54ec77fa, 0x1377, 0x44e6, { 0x8c, 0x32, 0x88, 0xfd, 0x5f, 0x44, 0xc8, 0x4c } };
    static const GUID kIidIdxgiFactory2 = { 0x50c83a1c, 0xe072, 0x4c48, { 0x87, 0xb0, 0x36, 0x30, 0xfa, 0x36, 0xa6, 0xd0 } };
    static const GUID kIidId3d11Tex2D   = { 0x6f15aaf2, 0xd208, 0x4e89, { 0x9a, 0xb4, 0x48, 0x95, 0x35, 0xd3, 0x4f, 0x9c } };
    static const D3D_FEATURE_LEVEL levels[] = {
        D3D_FEATURE_LEVEL_10_1,
        D3D_FEATURE_LEVEL_10_0,
        D3D_FEATURE_LEVEL_9_3
    };
    static BOOL s_ClassReg = FALSE;
    WNDCLASSEXW wc;
    HWND hwnd = NULL;
    ID3D11Device *dev = NULL;
    ID3D11DeviceContext *ctx = NULL;
    IDXGIDevice *dxgiDev = NULL;
    IDXGIAdapter *adapter = NULL;
    IDXGIFactory2 *factory2 = NULL;
    IDXGISwapChain1 *swap = NULL;
    ID3D11Texture2D *backBuf = NULL;
    ID3D11RenderTargetView *rtv = NULL;
    DXGI_ADAPTER_DESC adDesc;
    DXGI_SWAP_CHAIN_DESC1 scDesc;
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_9_3;
    HRESULT hr;

    *OutHwnd = NULL; *OutDev = NULL; *OutCtx = NULL; *OutSwap = NULL; *OutRtv = NULL;

    if (!LoadDynGuiApis()) {
        return FALSE;
    }

    if (!s_ClassReg) {
        ZeroMemory(&wc, sizeof(wc));
        wc.cbSize        = sizeof(wc);
        wc.lpfnWndProc   = Wp3TestWndProc;
        wc.hInstance     = GetModuleHandleW(NULL);
        wc.lpszClassName = L"Vc7Wp3TestWndClass";
        if (g_Gui.pRegisterClassExW(&wc) != 0) {
            s_ClassReg = TRUE;
        }
    }

    hwnd = g_Gui.pCreateWindowExW(
        0, L"Vc7Wp3TestWndClass", L"VC7 WP3 Present Test",
        WS_POPUP | WS_VISIBLE, 32, 32, (int)Width, (int)Height,
        NULL, NULL, GetModuleHandleW(NULL), NULL
    );
    if (hwnd == NULL) {
        fprintf(stderr, "CreateWindowExW failed (err=%lu; run in interactive Session 1!)\n", GetLastError());
        return FALSE;
    }
    g_Gui.pShowWindow(hwnd, SW_SHOW);
    PumpWndMessagesForMs(50);

    hr = g_Gui.pD3D11CreateDevice(
        NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0,
        levels, (UINT)(sizeof(levels) / sizeof(levels[0])),
        D3D11_SDK_VERSION, &dev, &fl, &ctx
    );
    if (FAILED(hr) || !dev || !ctx) {
        fprintf(stderr, "D3D11CreateDevice(HARDWARE) failed: 0x%08lX\n", (unsigned long)hr);
        g_Gui.pDestroyWindow(hwnd);
        return FALSE;
    }

    if (GetModuleHandleW(L"vc7umd11.dll") == NULL ||
        GetModuleHandleW(L"d3d10warp.dll") != NULL) {
        fprintf(stderr, "ABORT: Expected hardware vc7umd11.dll with 0 WARP (vc7umd=%p warp=%p)\n",
                (void *)GetModuleHandleW(L"vc7umd11.dll"),
                (void *)GetModuleHandleW(L"d3d10warp.dll"));
        ID3D11DeviceContext_Release(ctx);
        ID3D11Device_Release(dev);
        g_Gui.pDestroyWindow(hwnd);
        return FALSE;
    }

    hr = ID3D11Device_QueryInterface(dev, &kIidIdxgiDevice, (void **)&dxgiDev);
    if (SUCCEEDED(hr) && dxgiDev) {
        if (SUCCEEDED(IDXGIDevice_GetAdapter(dxgiDev, &adapter)) && adapter) {
            ZeroMemory(&adDesc, sizeof(adDesc));
            IDXGIAdapter_GetDesc(adapter, &adDesc);
            printf("WP3_D3D11_ADAPTER: '%ls' Vendor=0x%04X Device=0x%04X FL=0x%X\n",
                   adDesc.Description, adDesc.VendorId, adDesc.DeviceId, (unsigned)fl);
            if (adDesc.VendorId == 0x1414) {
                fprintf(stderr, "ABORT: Adapter is Microsoft Basic Render Driver (WARP)!\n");
                IDXGIAdapter_Release(adapter);
                IDXGIDevice_Release(dxgiDev);
                ID3D11DeviceContext_Release(ctx);
                ID3D11Device_Release(dev);
                g_Gui.pDestroyWindow(hwnd);
                return FALSE;
            }
            IDXGIAdapter_Release(adapter);
        }
        IDXGIDevice_Release(dxgiDev);
    }

    hr = g_Gui.pCreateDXGIFactory1(&kIidIdxgiFactory2, (void **)&factory2);
    if (FAILED(hr) || !factory2) {
        fprintf(stderr, "CreateDXGIFactory1(IDXGIFactory2) failed: 0x%08lX\n", (unsigned long)hr);
        ID3D11DeviceContext_Release(ctx);
        ID3D11Device_Release(dev);
        g_Gui.pDestroyWindow(hwnd);
        return FALSE;
    }

    ZeroMemory(&scDesc, sizeof(scDesc));
    scDesc.Width       = Width;
    scDesc.Height      = Height;
    scDesc.Format      = DXGI_FORMAT_B8G8R8A8_UNORM;
    scDesc.SampleDesc.Count = 1;
    scDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    scDesc.BufferCount = 2;
    scDesc.Scaling     = DXGI_SCALING_STRETCH;
    scDesc.SwapEffect  = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    scDesc.AlphaMode   = DXGI_ALPHA_MODE_IGNORE;

    hr = IDXGIFactory2_CreateSwapChainForHwnd(factory2, (IUnknown *)dev, hwnd, &scDesc, NULL, NULL, &swap);
    IDXGIFactory2_Release(factory2);
    if (FAILED(hr) || !swap) {
        fprintf(stderr, "CreateSwapChainForHwnd failed: 0x%08lX\n", (unsigned long)hr);
        ID3D11DeviceContext_Release(ctx);
        ID3D11Device_Release(dev);
        g_Gui.pDestroyWindow(hwnd);
        return FALSE;
    }

    hr = IDXGISwapChain1_GetBuffer(swap, 0, &kIidId3d11Tex2D, (void **)&backBuf);
    if (SUCCEEDED(hr) && backBuf) {
        hr = ID3D11Device_CreateRenderTargetView(dev, (ID3D11Resource *)backBuf, NULL, &rtv);
        ID3D11Texture2D_Release(backBuf);
    }
    if (FAILED(hr) || !rtv) {
        fprintf(stderr, "CreateRenderTargetView failed: 0x%08lX\n", (unsigned long)hr);
        IDXGISwapChain1_Release(swap);
        ID3D11DeviceContext_Release(ctx);
        ID3D11Device_Release(dev);
        g_Gui.pDestroyWindow(hwnd);
        return FALSE;
    }

    *OutHwnd = hwnd;
    *OutDev  = dev;
    *OutCtx  = ctx;
    *OutSwap = swap;
    *OutRtv  = rtv;
    return TRUE;
}

static int
CmdTestDpmsTorture(D3DKMT_HANDLE hAdapter, ULONG Cycles)
{
    WP3_PRESENT_WORKER worker;
    HWND hwnd = NULL;
    HANDLE hThread = NULL;
    VC7_WDDM2_ESCAPE_PACKET wBefore, wAfter;
    LARGE_INTEGER freq;
    double minD3VsyncHz = 9999.0, maxD3VsyncHz = 0.0;
    BOOL allCyclesOk = TRUE;
    int rc = 1;

    if (Cycles == 0) {
        Cycles = 20UL;
    }

    ZeroMemory(&worker, sizeof(worker));
    QueryPerformanceFrequency(&freq);
    QueryWddm2Telemetry(hAdapter, &wBefore);

    if (!CreateWp3SwapChainContext(
            512, 512, &hwnd, &worker.Dev, &worker.Ctx, &worker.Swap, &worker.Rtv)) {
        return 1;
    }

    hThread = CreateThread(NULL, 0, Wp3PresentThreadProc, &worker, 0, NULL);
    if (hThread == NULL) {
        fprintf(stderr, "CreateThread failed\n");
        goto cleanup;
    }

    /* Wait for 30-frame D0 warmup to establish steady-state 60 fps cadence */
    for (ULONG waitIter = 0; waitIter < 100UL && worker.WarmupDone == 0; waitIter++) {
        PumpWndMessagesForMs(20);
    }
    if (worker.WarmupDone == 0 || worker.FailedPresents != 0) {
        fprintf(stderr, "Warmup failed (warmupDone=%ld failed=%ld hr=0x%08lX)\n",
                worker.WarmupDone, worker.FailedPresents, (unsigned long)worker.LastHr);
        goto cleanup;
    }

    printf("DPMS_TORTURE_START: cycles=%lu warmupFrames=%ld\n", Cycles, worker.TotalFrames);

    for (ULONG c = 1; c <= Cycles; c++) {
        VC7_WDDM2_ESCAPE_PACKET wD3Start, wD3End, wD0;
        LARGE_INTEGER tD3Start, tD3End;
        LONG fStart, fEnd;
        double d3Sec, vsyncHz, presentFps;

        if (!SendDpmsEscape(hAdapter, 0xFFFFFFFFUL, TRUE)) {
            fprintf(stderr, "[Cycle %lu] SendDpmsEscape(D3) failed\n", c);
            allCyclesOk = FALSE;
            break;
        }

        QueryWddm2Telemetry(hAdapter, &wD3Start);
        QueryPerformanceCounter(&tD3Start);
        fStart = worker.TotalFrames;
        (VOID)InterlockedExchange(&worker.InD3Window, 1L);

        if (wD3Start.Base.Targets[0].PoweredOn != 0 ||
            wD3Start.Base.Targets[0].DpmsOff != 1 ||
            wD3Start.Base.Targets[1].PoweredOn != 0) {
            fprintf(stderr, "[Cycle %lu] FAIL: Target still powered during D3 (tgt0 pwr=%lu dpms=%lu tgt1 pwr=%lu)\n",
                    c, wD3Start.Base.Targets[0].PoweredOn, wD3Start.Base.Targets[0].DpmsOff,
                    wD3Start.Base.Targets[1].PoweredOn);
            allCyclesOk = FALSE;
        }

        PumpWndMessagesForMs(2000);

        (VOID)InterlockedExchange(&worker.InD3Window, 0L);
        fEnd = worker.TotalFrames;
        QueryPerformanceCounter(&tD3End);
        QueryWddm2Telemetry(hAdapter, &wD3End);

        d3Sec      = QpcToMs(tD3Start, tD3End, freq) / 1000.0;
        vsyncHz    = (d3Sec > 0.1) ? ((double)(wD3End.Base.VsyncCount[0] - wD3Start.Base.VsyncCount[0]) / d3Sec) : 0.0;
        presentFps = (d3Sec > 0.1) ? ((double)(fEnd - fStart) / d3Sec) : 0.0;
        if (vsyncHz < minD3VsyncHz) minD3VsyncHz = vsyncHz;
        if (vsyncHz > maxD3VsyncHz) maxD3VsyncHz = vsyncHz;

        if (wD3End.Base.Targets[0].PoweredOn != 0 || vsyncHz < 52.0 || vsyncHz > 68.0 || presentFps < 50.0) {
            fprintf(stderr, "[Cycle %lu] FAIL in D3: pwr=%lu vsyncHz=%.2f presentFps=%.2f\n",
                    c, wD3End.Base.Targets[0].PoweredOn, vsyncHz, presentFps);
            allCyclesOk = FALSE;
        }

        if (!SendDpmsEscape(hAdapter, 0xFFFFFFFFUL, FALSE)) {
            fprintf(stderr, "[Cycle %lu] SendDpmsEscape(D0) failed\n", c);
            allCyclesOk = FALSE;
            break;
        }

        PumpWndMessagesForMs(250);
        QueryWddm2Telemetry(hAdapter, &wD0);
        if (wD0.Base.Targets[0].Connected != 0 &&
            (wD0.Base.Targets[0].PoweredOn != 1 || wD0.Base.Targets[0].DpmsOff != 0)) {
            fprintf(stderr, "[Cycle %lu] FAIL on D0 wake: pwr=%lu dpms=%lu\n",
                    c, wD0.Base.Targets[0].PoweredOn, wD0.Base.Targets[0].DpmsOff);
            allCyclesOk = FALSE;
        }

        if (c == 1 || c == 5 || c == 10 || c == 15 || c == Cycles || !allCyclesOk) {
            printf("  [Cycle %2lu/%lu] D3_2s: pwr=%lu->%lu vsyncHz=%.2f presentFps=%.2f maxPres=%.2fms stalls50=%ld stalls100=%ld -> D0 pwr=%lu\n",
                   c, Cycles, wD3Start.Base.Targets[0].PoweredOn, wD3End.Base.Targets[0].PoweredOn,
                   vsyncHz, presentFps, (double)worker.MaxPresentUs / 1000.0,
                   worker.StallsOver50Ms, worker.StallsOver100Ms, wD0.Base.Targets[0].PoweredOn);
        }
        if (!allCyclesOk || worker.FailedPresents != 0) {
            break;
        }
    }

    /* Guarantee D0 restored before stopping worker */
    (VOID)SendDpmsEscape(hAdapter, 0xFFFFFFFFUL, FALSE);
    (VOID)InterlockedExchange(&worker.StopFlag, 1L);
    WaitForSingleObject(hThread, 5000);
    CloseHandle(hThread);
    hThread = NULL;

    QueryWddm2Telemetry(hAdapter, &wAfter);

    printf("DPMS_TORTURE_SUMMARY: cycles=%lu totalFrames=%ld d3Frames=%ld occluded=%ld failed=%ld "
           "maxPresMs=%.2f maxD3PresMs=%.2f stallsOver50Ms=%ld stallsOver100Ms=%ld "
           "d3VsyncHz=[%.2f..%.2f] clJobs=%llu->%llu flips=%lu->%lu mmuFaults=%llu->%llu\n",
           Cycles, worker.TotalFrames, worker.D3Frames, worker.OccludedFrames, worker.FailedPresents,
           (double)worker.MaxPresentUs / 1000.0, (double)worker.MaxD3PresentUs / 1000.0,
           worker.StallsOver50Ms, worker.StallsOver100Ms,
           minD3VsyncHz, maxD3VsyncHz,
           (unsigned long long)wBefore.Node0ClJobs, (unsigned long long)wAfter.Node0ClJobs,
           wBefore.PrimaryFlips, wAfter.PrimaryFlips,
           (unsigned long long)wBefore.MmuFaultCount, (unsigned long long)wAfter.MmuFaultCount);

    if (allCyclesOk &&
        worker.FailedPresents == 0 &&
        worker.OccludedFrames == 0 &&
        worker.StallsOver100Ms == 0 &&
        worker.D3Frames >= (LONG)(Cycles * 90UL) &&
        wAfter.MmuFaultCount == wBefore.MmuFaultCount &&
        GetModuleHandleW(L"d3d10warp.dll") == NULL) {
        printf("TEST_DPMS_TORTURE: PASS\n");
        rc = 0;
    } else {
        printf("TEST_DPMS_TORTURE: FAIL\n");
    }

cleanup:
    if (hThread != NULL) {
        (VOID)SendDpmsEscape(hAdapter, 0xFFFFFFFFUL, FALSE);
        (VOID)InterlockedExchange(&worker.StopFlag, 1L);
        WaitForSingleObject(hThread, 5000);
        CloseHandle(hThread);
    }
    if (worker.Rtv)  ID3D11RenderTargetView_Release(worker.Rtv);
    if (worker.Swap) IDXGISwapChain1_Release(worker.Swap);
    if (worker.Ctx)  ID3D11DeviceContext_Release(worker.Ctx);
    if (worker.Dev)  ID3D11Device_Release(worker.Dev);
    if (hwnd)        g_Gui.pDestroyWindow(hwnd);
    return rc;
}

static BOOL
CaptureSessionDesktopBmp(
    const wchar_t *OutBmpPath,
    ULONG *OutWidth,
    ULONG *OutHeight,
    double *OutNonBlackRatio
)
{
    HDC hScreenDc = NULL, hMemDc = NULL;
    HBITMAP hBmp = NULL;
    HGDIOBJ hOld = NULL;
    BITMAPINFO bi;
    BITMAPFILEHEADER bfh;
    BYTE *pixels = NULL;
    HANDLE hFile = INVALID_HANDLE_VALUE;
    DWORD written = 0;
    int w, h;
    SIZE_T stride, imgBytes, nonBlack = 0, totalPx;
    BOOL ok = FALSE;

    *OutWidth = 0; *OutHeight = 0; *OutNonBlackRatio = 0.0;
    if (!LoadDynGuiApis()) return FALSE;

    w = g_Gui.pGetSystemMetrics(SM_CXSCREEN);
    h = g_Gui.pGetSystemMetrics(SM_CYSCREEN);
    if (w <= 0 || h <= 0) return FALSE;

    hScreenDc = g_Gui.pGetDC(NULL);
    if (!hScreenDc) return FALSE;
    hMemDc = CreateCompatibleDC(hScreenDc);
    hBmp   = CreateCompatibleBitmap(hScreenDc, w, h);
    if (!hMemDc || !hBmp) goto cleanup;

    hOld = SelectObject(hMemDc, hBmp);
    if (!BitBlt(hMemDc, 0, 0, w, h, hScreenDc, 0, 0, SRCCOPY)) goto cleanup;

    stride   = (SIZE_T)w * 4ULL;
    imgBytes = stride * (SIZE_T)h;
    pixels   = (BYTE *)malloc(imgBytes);
    if (!pixels) goto cleanup;

    ZeroMemory(&bi, sizeof(bi));
    bi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth       = w;
    bi.bmiHeader.biHeight      = h;
    bi.bmiHeader.biPlanes      = 1;
    bi.bmiHeader.biBitCount    = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    if (GetDIBits(hMemDc, hBmp, 0, (UINT)h, pixels, &bi, DIB_RGB_COLORS) == 0) {
        goto cleanup;
    }

    totalPx = (SIZE_T)w * (SIZE_T)h;
    for (SIZE_T i = 0; i < totalPx; i++) {
        BYTE b = pixels[i * 4 + 0];
        BYTE g = pixels[i * 4 + 1];
        BYTE r = pixels[i * 4 + 2];
        if (r > 4 || g > 4 || b > 4) {
            nonBlack++;
        }
    }

    ZeroMemory(&bfh, sizeof(bfh));
    bfh.bfType    = 0x4D42; /* 'BM' */
    bfh.bfOffBits = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER);
    bfh.bfSize    = bfh.bfOffBits + (DWORD)imgBytes;

    hFile = CreateFileW(OutBmpPath, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile == INVALID_HANDLE_VALUE) goto cleanup;
    if (!WriteFile(hFile, &bfh, sizeof(bfh), &written, NULL) ||
        !WriteFile(hFile, &bi.bmiHeader, sizeof(BITMAPINFOHEADER), &written, NULL) ||
        !WriteFile(hFile, pixels, (DWORD)imgBytes, &written, NULL)) {
        goto cleanup;
    }

    *OutWidth         = (ULONG)w;
    *OutHeight        = (ULONG)h;
    *OutNonBlackRatio = (totalPx > 0) ? ((double)nonBlack / (double)totalPx) : 0.0;
    ok = TRUE;

cleanup:
    if (hFile != INVALID_HANDLE_VALUE) CloseHandle(hFile);
    if (pixels) free(pixels);
    if (hOld && hMemDc) SelectObject(hMemDc, hOld);
    if (hBmp) DeleteObject(hBmp);
    if (hMemDc) DeleteDC(hMemDc);
    if (hScreenDc) g_Gui.pReleaseDC(NULL, hScreenDc);
    return ok;
}

static int
CmdTestHeadlessSession(D3DKMT_HANDLE hAdapter, ULONG DurationSec)
{
    WP3_PRESENT_WORKER worker;
    HWND hwnd = NULL;
    HANDLE hThread = NULL;
    DEVMODEW dm;
    VC7_WDDM2_ESCAPE_PACKET wBefore, wAfter;
    LARGE_INTEGER freq, t0, t1;
    ULONG capW = 0, capH = 0;
    double nonBlack = 0.0, elapsedSec = 0.0, avgFps = 0.0, vsyncHz = 0.0;
    BOOL capOk = FALSE;
    int rc = 1;

    if (DurationSec == 0) {
        DurationSec = 5UL;
    }
    if (!LoadDynGuiApis()) {
        return 1;
    }

    ZeroMemory(&dm, sizeof(dm));
    dm.dmSize = sizeof(dm);
    if (g_Gui.pEnumDisplaySettingsW(NULL, ENUM_CURRENT_SETTINGS, &dm)) {
        printf("HEADLESS_ENUM_DISPLAY: %lux%lu@%luHz (%lu bpp)\n",
               dm.dmPelsWidth, dm.dmPelsHeight, dm.dmDisplayFrequency, dm.dmBitsPerPel);
    } else {
        printf("HEADLESS_ENUM_DISPLAY: none (0 connected outputs)\n");
    }

    ZeroMemory(&worker, sizeof(worker));
    QueryPerformanceFrequency(&freq);
    QueryWddm2Telemetry(hAdapter, &wBefore);

    if (!CreateWp3SwapChainContext(
            640, 480, &hwnd, &worker.Dev, &worker.Ctx, &worker.Swap, &worker.Rtv)) {
        return 1;
    }

    hThread = CreateThread(NULL, 0, Wp3PresentThreadProc, &worker, 0, NULL);
    if (!hThread) goto cleanup;

    for (ULONG wIter = 0; wIter < 100UL && worker.WarmupDone == 0; wIter++) {
        PumpWndMessagesForMs(20);
    }

    {
        LONG fStart = worker.TotalFrames;
        VC7_WDDM2_ESCAPE_PACKET wMid0, wMid1;
        QueryWddm2Telemetry(hAdapter, &wMid0);
        QueryPerformanceCounter(&t0);

        PumpWndMessagesForMs((DurationSec * 1000UL) / 2UL);
        capOk = CaptureSessionDesktopBmp(
            L"C:\\RasPutWinTest\\headless_session1_capture.bmp",
            &capW, &capH, &nonBlack
        );
        PumpWndMessagesForMs((DurationSec * 1000UL) - ((DurationSec * 1000UL) / 2UL));

        QueryPerformanceCounter(&t1);
        QueryWddm2Telemetry(hAdapter, &wMid1);
        elapsedSec = QpcToMs(t0, t1, freq) / 1000.0;
        avgFps     = (elapsedSec > 0.1) ? ((double)(worker.TotalFrames - fStart) / elapsedSec) : 0.0;
        vsyncHz    = (elapsedSec > 0.1) ? ((double)(wMid1.Base.VsyncCount[0] - wMid0.Base.VsyncCount[0]) / elapsedSec) : 0.0;
    }

    (VOID)InterlockedExchange(&worker.StopFlag, 1L);
    WaitForSingleObject(hThread, 5000);
    CloseHandle(hThread);
    hThread = NULL;

    QueryWddm2Telemetry(hAdapter, &wAfter);

    printf("HEADLESS_SESSION_SUMMARY: tgt0(conn=%lu pwr=%lu mode=%lux%lu@%luHz) tgt1(conn=%lu pwr=%lu) "
           "fps=%.2f vsyncHz=%.2f maxPresMs=%.2f stallsOver50Ms=%ld stallsOver100Ms=%ld "
           "capture=%d(%lux%lu nonBlack=%.3f) clJobs=%llu->%llu flips=%lu->%lu mmuFaults=%llu->%llu\n",
           wAfter.Base.Targets[0].Connected, wAfter.Base.Targets[0].PoweredOn,
           wAfter.Base.Targets[0].ActiveW, wAfter.Base.Targets[0].ActiveH, wAfter.Base.Targets[0].ActiveHz,
           wAfter.Base.Targets[1].Connected, wAfter.Base.Targets[1].PoweredOn,
           avgFps, vsyncHz, (double)worker.MaxPresentUs / 1000.0,
           worker.StallsOver50Ms, worker.StallsOver100Ms,
           capOk ? 1 : 0, capW, capH, nonBlack,
           (unsigned long long)wBefore.Node0ClJobs, (unsigned long long)wAfter.Node0ClJobs,
           wBefore.PrimaryFlips, wAfter.PrimaryFlips,
           (unsigned long long)wBefore.MmuFaultCount, (unsigned long long)wAfter.MmuFaultCount);

    if (worker.FailedPresents == 0 &&
        worker.StallsOver100Ms == 0 &&
        wAfter.Base.Targets[0].PoweredOn == 0 &&
        wAfter.Base.Targets[1].PoweredOn == 0 &&
        avgFps >= 52.0 && avgFps <= 68.0 &&
        vsyncHz >= 52.0 && vsyncHz <= 68.0 &&
        capOk && capW == 1920 && capH == 1080 && nonBlack > 0.05 &&
        wAfter.Node0ClJobs > wBefore.Node0ClJobs &&
        wAfter.MmuFaultCount == wBefore.MmuFaultCount &&
        GetModuleHandleW(L"d3d10warp.dll") == NULL) {
        printf("TEST_HEADLESS_SESSION: PASS\n");
        rc = 0;
    } else {
        printf("TEST_HEADLESS_SESSION: FAIL\n");
    }

cleanup:
    if (hThread) {
        (VOID)InterlockedExchange(&worker.StopFlag, 1L);
        WaitForSingleObject(hThread, 5000);
        CloseHandle(hThread);
    }
    if (worker.Rtv)  ID3D11RenderTargetView_Release(worker.Rtv);
    if (worker.Swap) IDXGISwapChain1_Release(worker.Swap);
    if (worker.Ctx)  ID3D11DeviceContext_Release(worker.Ctx);
    if (worker.Dev)  ID3D11Device_Release(worker.Dev);
    if (hwnd)        g_Gui.pDestroyWindow(hwnd);
    return rc;
}

static int
CmdTestHeadlessOffscreen(D3DKMT_HANDLE hAdapter)
{
    static const D3D_FEATURE_LEVEL levels[] = {
        D3D_FEATURE_LEVEL_10_1,
        D3D_FEATURE_LEVEL_10_0,
        D3D_FEATURE_LEVEL_9_3
    };
    ID3D11Device *dev = NULL;
    ID3D11DeviceContext *ctx = NULL;
    ID3D11Texture2D *rtTex = NULL, *stgTex = NULL;
    ID3D11RenderTargetView *rtv = NULL;
    D3D11_TEXTURE2D_DESC td;
    D3D11_MAPPED_SUBRESOURCE mapped;
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_9_3;
    VC7_WDDM2_ESCAPE_PACKET wBefore, wAfter;
    const FLOAT clearRgba[4] = { 0.25f, 0.50f, 0.75f, 1.0f };
    HRESULT hr;
    uint32_t px = 0;
    int rc = 1;

    if (!LoadDynGuiApis()) return 1;
    QueryWddm2Telemetry(hAdapter, &wBefore);

    hr = g_Gui.pD3D11CreateDevice(
        NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0,
        levels, (UINT)(sizeof(levels) / sizeof(levels[0])),
        D3D11_SDK_VERSION, &dev, &fl, &ctx
    );
    if (FAILED(hr) || !dev || !ctx) {
        fprintf(stderr, "Offscreen D3D11CreateDevice failed: 0x%08lX\n", (unsigned long)hr);
        return 1;
    }
    if (GetModuleHandleW(L"vc7umd11.dll") == NULL ||
        GetModuleHandleW(L"d3d10warp.dll") != NULL) {
        fprintf(stderr, "Offscreen expected vc7umd11.dll with 0 WARP\n");
        goto cleanup;
    }

    ZeroMemory(&td, sizeof(td));
    td.Width            = 1920;
    td.Height           = 1080;
    td.MipLevels        = 1;
    td.ArraySize        = 1;
    td.Format           = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage            = D3D11_USAGE_DEFAULT;
    td.BindFlags        = D3D11_BIND_RENDER_TARGET;
    if (FAILED(ID3D11Device_CreateTexture2D(dev, &td, NULL, &rtTex))) goto cleanup;
    if (FAILED(ID3D11Device_CreateRenderTargetView(dev, (ID3D11Resource *)rtTex, NULL, &rtv))) goto cleanup;

    td.Usage          = D3D11_USAGE_STAGING;
    td.BindFlags      = 0;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (FAILED(ID3D11Device_CreateTexture2D(dev, &td, NULL, &stgTex))) goto cleanup;

    ID3D11DeviceContext_OMSetRenderTargets(ctx, 1, &rtv, NULL);
    ID3D11DeviceContext_ClearRenderTargetView(ctx, rtv, clearRgba);
    ID3D11DeviceContext_CopyResource(ctx, (ID3D11Resource *)stgTex, (ID3D11Resource *)rtTex);

    ZeroMemory(&mapped, sizeof(mapped));
    if (FAILED(ID3D11DeviceContext_Map(ctx, (ID3D11Resource *)stgTex, 0, D3D11_MAP_READ, 0, &mapped))) {
        goto cleanup;
    }
    px = *((const uint32_t *)((const BYTE *)mapped.pData + 540u * mapped.RowPitch + 960u * 4u));
    ID3D11DeviceContext_Unmap(ctx, (ID3D11Resource *)stgTex, 0);

    QueryWddm2Telemetry(hAdapter, &wAfter);
    printf("HEADLESS_OFFSCREEN: fl=0x%X px=0x%08X tgt0(conn=%lu pwr=%lu) tgt1(conn=%lu pwr=%lu) clJobs=%llu->%llu mmuFaults=%llu->%llu\n",
           (unsigned)fl, px,
           wAfter.Base.Targets[0].Connected, wAfter.Base.Targets[0].PoweredOn,
           wAfter.Base.Targets[1].Connected, wAfter.Base.Targets[1].PoweredOn,
           (unsigned long long)wBefore.Node0ClJobs, (unsigned long long)wAfter.Node0ClJobs,
           (unsigned long long)wBefore.MmuFaultCount, (unsigned long long)wAfter.MmuFaultCount);

    if (CheckRgbaApprox(px, 64, 128, 191, 255, 4) &&
        wAfter.Base.Targets[0].Connected == 0 &&
        wAfter.Base.Targets[0].PoweredOn == 0 &&
        wAfter.Base.Targets[1].Connected == 0 &&
        wAfter.Base.Targets[1].PoweredOn == 0 &&
        wAfter.Node0ClJobs > wBefore.Node0ClJobs &&
        wAfter.MmuFaultCount == wBefore.MmuFaultCount) {
        printf("TEST_HEADLESS_OFFSCREEN: PASS\n");
        rc = 0;
    } else {
        printf("TEST_HEADLESS_OFFSCREEN: FAIL\n");
    }

cleanup:
    if (rtv)    ID3D11RenderTargetView_Release(rtv);
    if (stgTex) ID3D11Texture2D_Release(stgTex);
    if (rtTex)  ID3D11Texture2D_Release(rtTex);
    if (ctx)    ID3D11DeviceContext_Release(ctx);
    if (dev)    ID3D11Device_Release(dev);
    return rc;
}

static int
CmdAudioTelemetry(D3DKMT_HANDLE hAdapter)
{
    D3DKMT_ESCAPE esc;
    VC7_HDMI_AUDIO_ESCAPE_PACKET ap;
    NTSTATUS st;

    ZeroMemory(&esc, sizeof(esc));
    ZeroMemory(&ap, sizeof(ap));
    ap.Base.Magic   = VC7_ESCAPE_MAGIC;
    ap.Base.Version = VC7_ESCAPE_VERSION;
    ap.Base.Op      = Vc7EscapeTestHdmiAudio;
    ap.Base.Param0  = Vc7AudioEscQueryTelemetry;

    esc.hAdapter              = hAdapter;
    esc.Type                  = D3DKMT_ESCAPE_DRIVERPRIVATE;
    esc.pPrivateDriverData    = &ap;
    esc.PrivateDriverDataSize = sizeof(ap);
    st = D3DKMTEscape(&esc);
    if (!NT_SUCCESS(st)) {
        fprintf(stderr, "Vc7EscapeTestHdmiAudio(QueryTelemetry) failed: 0x%08lX\n", (unsigned long)st);
        return 1;
    }

    printf("AUDIO_HW: steppingD0=%lu hsmClkHz=%lu verified=%lu porMap0=0x%08lX porMap1=0x%08lX\n",
           ap.Base.IsSteppingD0, ap.HsmClockHz, ap.AudioHwVerified,
           ap.TxMaiChannelMapPor[0], ap.TxMaiChannelMapPor[1]);

    for (ULONG t = 0; t < 2; t++) {
        const VC7_HDMI_ELD_INFO *e = &ap.Eld[t];
        printf("AUDIO_REGS_PORT%lu: maiCtl=0x%08lX maiThr=0x%08lX maiFmt=0x%08lX maiSmp=0x%08lX "
               "txMaiCfg=0x%08lX txAudPkt=0x%08lX ramPktCfg=0x%08lX ramPktSt=0x%08lX crpCfg=0x%08lX cts0=%lu\n",
               t, ap.MaiCtl[t], ap.MaiThr[t], ap.MaiFmt[t], ap.MaiSmp[t],
               ap.TxMaiConfig[t], ap.TxAudioPktConfig[t], ap.RamPacketConfig[t],
               ap.RamPacketStatus[t], ap.CrpCfg[t], ap.Cts0[t]);
        printf("AUDIO_ELD_PORT%lu: conn=%u pwr=%u hdmi=%u basicAudio=%u hasAudio=%u name=\"%ls\" "
               "mfg=0x%04X prod=0x%04X maxCh=%u spkAlloc=0x%02X sadCount=%u rates=0x%02lX bits=0x%02lX "
               "pclkHz=%lu dreq=%lu maiDataPhys=0x%llX\n",
               t, (unsigned)e->Connected, (unsigned)e->PoweredOn, (unsigned)e->IsHdmiSink,
               (unsigned)e->BasicAudio, (unsigned)e->HasAudio, e->MonitorName,
               (unsigned)e->ManufacturerId, (unsigned)e->ProductId,
               (unsigned)e->MaxLpcmChannels, (unsigned)e->SpeakerAllocMask, (unsigned)e->SadCount,
               e->SupportedRatesMask, e->SupportedBitsMask,
               e->PixelClockHz, e->DmaDreq, (unsigned long long)e->MaiDataPhysAddr);
        for (ULONG s = 0; s < e->SadCount && s < VC7_HDMI_MAX_SADS; s++) {
            printf("  SAD[%lu]: fmt=%u maxCh=%u rates=0x%02X byte3=0x%02X\n",
                   s, (unsigned)e->Sads[s].FormatCode, (unsigned)e->Sads[s].MaxChannels,
                   (unsigned)e->Sads[s].RatesMask, (unsigned)e->Sads[s].Byte3);
        }
    }

    if (ap.AudioHwVerified == 1UL && ap.TxMaiChannelMapPor[0] == 0x76543210UL) {
        printf("AUDIO_TELEMETRY: PASS\n");
        return 0;
    }
    printf("AUDIO_TELEMETRY: FAIL\n");
    return 1;
}

static int
CmdTestHdmiAudioPkt(D3DKMT_HANDLE hAdapter, int argc, char **argv)
{
    D3DKMT_ESCAPE esc;
    VC7_HDMI_AUDIO_ESCAPE_PACKET ap;
    ULONG targetId   = 0UL;
    ULONG holdMs     = 0UL;
    ULONG keepActive = 0UL;
    NTSTATUS st;

    if (argc >= 3 && _stricmp(argv[2], "stop") == 0) {
        targetId = (argc >= 4) ? (ULONG)strtoul(argv[3], NULL, 10) : 0UL;
        ZeroMemory(&esc, sizeof(esc));
        ZeroMemory(&ap, sizeof(ap));
        ap.Base.Magic    = VC7_ESCAPE_MAGIC;
        ap.Base.Version  = VC7_ESCAPE_VERSION;
        ap.Base.Op       = Vc7EscapeTestHdmiAudio;
        ap.Base.TargetId = targetId;
        ap.Base.Param0   = Vc7AudioEscStopStream;
        esc.hAdapter              = hAdapter;
        esc.Type                  = D3DKMT_ESCAPE_DRIVERPRIVATE;
        esc.pPrivateDriverData    = &ap;
        esc.PrivateDriverDataSize = sizeof(ap);
        st = D3DKMTEscape(&esc);
        printf("STOP_HDMI_AUDIO_PKT: target=%lu st=0x%08lX ramPktSt=0x%08lX maiCtl=0x%08lX\n",
               targetId, (unsigned long)st, ap.RamPacketStatus[targetId & 1UL], ap.MaiCtl[targetId & 1UL]);
        return NT_SUCCESS(st) ? 0 : 1;
    }

    if (argc >= 3) {
        targetId = (ULONG)strtoul(argv[2], NULL, 10);
    }
    if (argc >= 4) {
        holdMs = (ULONG)strtoul(argv[3], NULL, 10);
    }
    if (argc >= 5) {
        keepActive = (ULONG)strtoul(argv[4], NULL, 10);
    }

    ZeroMemory(&esc, sizeof(esc));
    ZeroMemory(&ap, sizeof(ap));
    ap.Base.Magic    = VC7_ESCAPE_MAGIC;
    ap.Base.Version  = VC7_ESCAPE_VERSION;
    ap.Base.Op       = Vc7EscapeTestHdmiAudio;
    ap.Base.TargetId = targetId;
    ap.Base.Param0   = Vc7AudioEscPlayTestTone;
    ap.Base.Param1   = holdMs;
    ap.Base.Param2   = keepActive;

    esc.hAdapter              = hAdapter;
    esc.Type                  = D3DKMT_ESCAPE_DRIVERPRIVATE;
    esc.pPrivateDriverData    = &ap;
    esc.PrivateDriverDataSize = sizeof(ap);
    st = D3DKMTEscape(&esc);

    printf("TEST_HDMI_AUDIO_PKT_DIAG: st=0x%08lX target=%lu frames=%lu/%lu timeouts=%lu N=%lu CTS=%lu "
           "midPktStatus=0x%08lX(avi=%lu,aud=%lu) midMaiCtl=0x%08lX midCrpCfg=0x%08lX midCts0=%lu\n",
           (unsigned long)st, targetId, ap.ToneFramesPushed, ap.ToneFramesTarget, ap.ToneFifoTimeouts,
           ap.ToneAcrN, ap.ToneAcrCts, ap.MidRamPacketStatus,
           (ap.MidRamPacketStatus >> 2) & 1UL, (ap.MidRamPacketStatus >> 4) & 1UL,
           ap.MidMaiCtl, ap.MidCrpCfg, ap.MidCts0);

    if (NT_SUCCESS(st) &&
        ap.ToneFramesTarget == 12000UL &&
        ap.ToneFramesPushed == 12000UL &&
        ap.ToneFifoTimeouts == 0UL &&
        ap.ToneAcrN == 6144UL &&
        ap.ToneAcrCts > 0UL &&
        (ap.MidRamPacketStatus & (1UL << 4)) != 0UL &&
        (ap.MidRamPacketStatus & (1UL << 2)) != 0UL) {
        printf("TEST_HDMI_AUDIO_PKT: PASS\n");
        return 0;
    }
    printf("TEST_HDMI_AUDIO_PKT: FAIL\n");
    return 1;
}

int
main(int argc, char **argv)
{
    D3DKMT_HANDLE hAdapter = 0;
    int rc = 1;

    if (argc < 2) {
        printf("Usage: vc7_m2_test.exe <telemetry|audio-telemetry|test-hdmi-audio-pkt [target] [holdMs] [keepActive]|reset-counters|query-caps|test-mmu-tfu|test-cl-outomem|test-spirv-tri|test-dxbc-3d|test-csd-bc|test-4096-cube-stencil|test-outomem-stress|test-fuzz|test-tdr [N]|set-dpms <0|1|all> <0|1>|trigger-hpd|test-dpms-torture [N]|test-headless-session [sec]|test-headless-offscreen>\n");
        return 1;
    }

    EnableLoadDriverPrivilege();

    if (!OpenVc7Adapter(&hAdapter, NULL)) {
        fprintf(stderr, "Failed to open VideoCore VII WDDM adapter\n");
        return 1;
    }

    if (strcmp(argv[1], "telemetry") == 0) {
        rc = CmdTelemetry(hAdapter);
    } else if (strcmp(argv[1], "audio-telemetry") == 0) {
        rc = CmdAudioTelemetry(hAdapter);
    } else if (strcmp(argv[1], "test-hdmi-audio-pkt") == 0) {
        rc = CmdTestHdmiAudioPkt(hAdapter, argc, argv);
    } else if (strcmp(argv[1], "reset-counters") == 0) {
        rc = CmdResetCounters(hAdapter);
    } else if (strcmp(argv[1], "query-caps") == 0) {
        rc = CmdQueryCaps(hAdapter);
    } else if (strcmp(argv[1], "test-mmu-tfu") == 0) {
        rc = CmdTestMmuTfu(hAdapter);
    } else if (strcmp(argv[1], "test-cl-outomem") == 0) {
        rc = CmdTestClOutomem(hAdapter);
    } else if (strcmp(argv[1], "test-spirv-tri") == 0) {
        rc = CmdTestSpirvTri(hAdapter);
    } else if (strcmp(argv[1], "test-dxbc-3d") == 0) {
        rc = CmdTestDxbc3d(hAdapter);
    } else if (strcmp(argv[1], "test-csd-bc") == 0) {
        rc = CmdTestCsdBc(hAdapter);
    } else if (strcmp(argv[1], "test-4096-cube-stencil") == 0) {
        rc = CmdTest4096CubeStencil(hAdapter);
    } else if (strcmp(argv[1], "test-outomem-stress") == 0) {
        rc = CmdTestOutomemStress(hAdapter);
    } else if (strcmp(argv[1], "test-fuzz") == 0) {
        rc = CmdTestFuzz(hAdapter);
    } else if (strcmp(argv[1], "test-tdr") == 0) {
        ULONG n = (argc >= 3) ? (ULONG)strtoul(argv[2], NULL, 10) : 10UL;
        rc = CmdTestTdr(hAdapter, n);
    } else if (strcmp(argv[1], "test-tdr-one") == 0) {
        ULONG idx = (argc >= 3) ? (ULONG)strtoul(argv[2], NULL, 10) : 0UL;
        ULONG tot = (argc >= 4) ? (ULONG)strtoul(argv[3], NULL, 10) : 1UL;
        rc = CmdTestTdrOne(hAdapter, idx, tot);
    } else if (strcmp(argv[1], "set-dpms") == 0) {
        const char *tgtStr = (argc >= 3) ? argv[2] : "all";
        ULONG dpmsOff      = (argc >= 4) ? (ULONG)strtoul(argv[3], NULL, 10) : 0UL;
        rc = CmdSetDpms(hAdapter, tgtStr, dpmsOff);
    } else if (strcmp(argv[1], "trigger-hpd") == 0) {
        rc = CmdTriggerHpd(hAdapter);
    } else if (strcmp(argv[1], "test-dpms-torture") == 0) {
        ULONG n = (argc >= 3) ? (ULONG)strtoul(argv[2], NULL, 10) : 20UL;
        rc = CmdTestDpmsTorture(hAdapter, n);
    } else if (strcmp(argv[1], "test-headless-session") == 0) {
        ULONG sec = (argc >= 3) ? (ULONG)strtoul(argv[2], NULL, 10) : 5UL;
        rc = CmdTestHeadlessSession(hAdapter, sec);
    } else if (strcmp(argv[1], "test-headless-offscreen") == 0) {
        rc = CmdTestHeadlessOffscreen(hAdapter);
    } else {
        fprintf(stderr, "Unknown command: %s\n", argv[1]);
        rc = 1;
    }

    CloseVc7Adapter(hAdapter);
    return rc;
}
