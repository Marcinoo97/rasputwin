/*
 * RasPutWin - VideoCore VII D3D11 UMD Resource Manager & Views (vc7umd_resource.cpp)
 *
 * Implements:
 *   - CheckFormatSupport, CheckMultisampleQualityLevels, CheckCounterInfo, CheckCounter
 *   - CreateResource (11/10), OpenResource, DestroyResource, SetResourceMinLod
 *     enforcing the Frozen 3-Rule Surface Tiling & 3-Tier _CCA=0 Coherency Contracts
 *   - ResourceMap / ResourceUnmap, zero-syscall MAP_WRITE_DISCARD arena renaming
 *     on DYNAMIC buffers (<= 256 KB), MAP_WRITE_NOOVERWRITE, StagingResourceMap,
 *     and ResourceIsStagingBusy
 *   - ShaderResourceView (V3D 7.1 TMU 32B descriptor packing + Rule 3 Linear shadow hook),
 *     RenderTargetView, DepthStencilView, and UnorderedAccessView DDIs
 *
 * Copyright (c) 2026, RasPutWin Project.
 * SPDX-License-Identifier: MIT
 */

#include "vc7umd11.h"
#include <string.h>

#ifndef STATUS_PENDING
#define STATUS_PENDING ((HRESULT)0x00000103L)
#endif

#ifndef DXGI_DDI_ERR_WASSTILLDRAWING
#define DXGI_DDI_ERR_WASSTILLDRAWING ((HRESULT)0x887A000AL)
#endif

namespace {

static inline UINT64 AlignUp64(UINT64 Val, UINT64 Align)
{
    return (Val + Align - 1ull) & ~(Align - 1ull);
}

static inline UINT32 AlignUp32(UINT32 Val, UINT32 Align)
{
    return (Val + Align - 1u) & ~(Align - 1u);
}

static inline UINT32 MinifyDim(UINT32 Dim, UINT32 Mip)
{
    UINT32 d = (Mip < 31u) ? (Dim >> Mip) : 1u;
    return (d > 0u) ? d : 1u;
}

static inline void ResourceWcBarrier(void)
{
    _WriteBarrier();
#if defined(_M_ARM64)
    __dmb(_ARM64_BARRIER_OSHST);
#else
    MemoryBarrier();
#endif
}

static BOOL IsBcDxgiFormat(DXGI_FORMAT Fmt, VC7_BC_FORMAT *OutBc, UINT32 *OutBlockBytes)
{
    switch (Fmt) {
    case DXGI_FORMAT_BC1_TYPELESS:
    case DXGI_FORMAT_BC1_UNORM:
    case DXGI_FORMAT_BC1_UNORM_SRGB:
        if (OutBc) { *OutBc = VC7_BC1_UNORM; }
        if (OutBlockBytes) { *OutBlockBytes = 8u; }
        return TRUE;
    case DXGI_FORMAT_BC2_TYPELESS:
    case DXGI_FORMAT_BC2_UNORM:
    case DXGI_FORMAT_BC2_UNORM_SRGB:
        if (OutBc) { *OutBc = VC7_BC2_UNORM; }
        if (OutBlockBytes) { *OutBlockBytes = 16u; }
        return TRUE;
    case DXGI_FORMAT_BC3_TYPELESS:
    case DXGI_FORMAT_BC3_UNORM:
    case DXGI_FORMAT_BC3_UNORM_SRGB:
        if (OutBc) { *OutBc = VC7_BC3_UNORM; }
        if (OutBlockBytes) { *OutBlockBytes = 16u; }
        return TRUE;
    default:
        if (OutBc) { *OutBc = (VC7_BC_FORMAT)0; }
        if (OutBlockBytes) { *OutBlockBytes = 0u; }
        return FALSE;
    }
}

/* Compute exact linear layout offset/pitches for a given (Mip, ArrayLayer) */
static void ComputeLinearSubresourceInfo(
    const VC7_UMD_RESOURCE *Res,
    UINT32 Mip,
    UINT32 Layer,
    UINT64 *OutOffset,
    UINT32 *OutRowPitch,
    UINT32 *OutDepthPitch,
    UINT64 *OutTotalBytes)
{
    UINT32 blockBytes = 0u;
    BOOL isBc = IsBcDxgiFormat(Res->DxgiFormat, NULL, &blockBytes);
    UINT32 bpp = isBc ? 0u : Vc7UmdDxgiFormatBpp(Res->DxgiFormat);
    if (!isBc && bpp == 0u) {
        bpp = 4u;
    }

    UINT32 mips = (Res->MipLevels > 0u) ? Res->MipLevels : 1u;
    UINT32 layers = (Res->ArraySize > 0u) ? Res->ArraySize : 1u;
    UINT64 layerBytes = 0ull;
    UINT64 targetMipOffset = 0ull;
    UINT32 targetRowPitch = 0u;
    UINT32 targetDepthPitch = 0u;

    for (UINT32 m = 0u; m < mips; ++m) {
        UINT32 mw = MinifyDim(Res->Width, m);
        UINT32 mh = MinifyDim(Res->Height, m);
        UINT32 md = MinifyDim(Res->Depth, m);
        UINT32 rowPitch = 0u;
        UINT32 rows = 0u;

        if (isBc) {
            UINT32 bx = (mw + 3u) / 4u;
            UINT32 by = (mh + 3u) / 4u;
            rowPitch = AlignUp32(bx * blockBytes, 64u);
            rows = by;
        } else {
            UINT32 rawRow = mw * bpp;
            if (Res->IsPrimary && m == 0u) {
                /* Primary scanout matches StandardAllocation Width * Cpp */
                rowPitch = rawRow;
            } else {
                rowPitch = AlignUp32(rawRow, 64u);
            }
            rows = mh;
        }

        UINT32 slicePitch = rowPitch * rows;
        UINT64 mipTotal = (UINT64)slicePitch * (UINT64)md;

        if (m == Mip) {
            targetMipOffset  = layerBytes;
            targetRowPitch   = rowPitch;
            targetDepthPitch = slicePitch;
        }
        layerBytes += AlignUp64(mipTotal, 64ull);
    }

    if (OutOffset) {
        *OutOffset = (UINT64)Layer * layerBytes + targetMipOffset;
    }
    if (OutRowPitch) {
        *OutRowPitch = targetRowPitch;
    }
    if (OutDepthPitch) {
        *OutDepthPitch = targetDepthPitch;
    }
    if (OutTotalBytes) {
        *OutTotalBytes = layerBytes * (UINT64)layers;
    }
}

static HRESULT LockResourceBo(VC7_UMD_DEVICE *Dev, VC7_UMD_BO *Bo, BOOL DoNotWait)
{
    if (!Dev || !Bo || !Bo->hAllocation || !Dev->KTCallbacks.pfnLock2Cb) {
        return E_INVALIDARG;
    }
    if (Bo->Locked && Bo->CpuPtr) {
        return S_OK;
    }
    D3DDDICB_LOCK2 lk;
    memset(&lk, 0, sizeof(lk));
    lk.hAllocation = Bo->hAllocation;
    (void)DoNotWait;
    HRESULT hr = Dev->KTCallbacks.pfnLock2Cb(Dev->hRTDevice.handle, &lk);
    if (FAILED(hr) || !lk.pData) {
        return FAILED(hr) ? hr : E_FAIL;
    }
    Bo->CpuPtr = lk.pData;
    Bo->Locked = TRUE;
    return S_OK;
}

static VOID UnlockResourceBo(VC7_UMD_DEVICE *Dev, VC7_UMD_BO *Bo)
{
    if (!Dev || !Bo || !Bo->Locked || !Bo->hAllocation || !Dev->KTCallbacks.pfnUnlock2Cb) {
        return;
    }
    D3DDDICB_UNLOCK2 ulk;
    memset(&ulk, 0, sizeof(ulk));
    ulk.hAllocation = Bo->hAllocation;
    (void)Dev->KTCallbacks.pfnUnlock2Cb(Dev->hRTDevice.handle, &ulk);
    Bo->CpuPtr = NULL;
    Bo->Locked = FALSE;
}

static HRESULT MakeResidentAndMapBo(
    VC7_UMD_DEVICE *Dev,
    D3DKMT_HANDLE hAllocation,
    UINT64 AlignedBytes,
    VC7_ALLOC_TIER Tier,
    VC7_UMD_BO *OutBo)
{
    if (!Dev || !hAllocation || AlignedBytes == 0 || !OutBo ||
        !Dev->KTCallbacks.pfnMakeResidentCb ||
        !Dev->KTCallbacks.pfnMapGpuVirtualAddressCb) {
        return E_INVALIDARG;
    }

    OutBo->hAllocation = hAllocation;
    OutBo->SizeBytes   = AlignedBytes;
    OutBo->Tier        = Tier;

    D3DDDI_MAKERESIDENT mr;
    memset(&mr, 0, sizeof(mr));
    mr.hPagingQueue   = Dev->hPagingQueue;
    mr.NumAllocations = 1;
    mr.AllocationList = &OutBo->hAllocation;

    HRESULT hr = Dev->KTCallbacks.pfnMakeResidentCb(Dev->hRTDevice.handle, &mr);
    BOOL mrPending = (hr == E_PENDING || hr == STATUS_PENDING);
    if (FAILED(hr) && !mrPending) {
        return hr;
    }
    OutBo->Resident = TRUE;
    if (mrPending || mr.PagingFenceValue > 0) {
        hr = Vc7UmdWaitPagingFence(Dev, mr.PagingFenceValue);
        if (FAILED(hr)) {
            return hr;
        }
    }

    D3DDDI_MAPGPUVIRTUALADDRESS mapVa;
    memset(&mapVa, 0, sizeof(mapVa));
    mapVa.hPagingQueue     = Dev->hPagingQueue;
    mapVa.MinimumAddress   = VC7_USER_GPU_VA_MIN;
    mapVa.MaximumAddress   = VC7_USER_GPU_VA_LIMIT;
    mapVa.hAllocation      = OutBo->hAllocation;
    mapVa.OffsetInPages    = 0;
    mapVa.SizeInPages      = AlignedBytes / 4096ull;
    mapVa.Protection.Write = 1;

    hr = Dev->KTCallbacks.pfnMapGpuVirtualAddressCb(Dev->hRTDevice.handle, &mapVa);
    BOOL mapPending = (hr == E_PENDING || hr == STATUS_PENDING);
    if (FAILED(hr) && !mapPending) {
        return hr;
    }
    OutBo->GpuVa  = mapVa.VirtualAddress;
    OutBo->Mapped = (mapVa.VirtualAddress != 0ull) ? TRUE : FALSE;
    if (mapPending || mapVa.PagingFenceValue > 0) {
        hr = Vc7UmdWaitPagingFence(Dev, mapVa.PagingFenceValue);
        if (FAILED(hr)) {
            return hr;
        }
    }

    if (mapVa.VirtualAddress < VC7_USER_GPU_VA_MIN ||
        mapVa.VirtualAddress + AlignedBytes > VC7_USER_GPU_VA_LIMIT) {
        return E_FAIL;
    }
    return S_OK;
}

static VOID DestroyResourceAllocation(VC7_UMD_DEVICE *Dev, VC7_UMD_RESOURCE *Res)
{
    if (!Dev || !Res) {
        return;
    }

    if (Res->ShadowLinearMirror) {
        HeapFree(GetProcessHeap(), 0, Res->ShadowLinearMirror);
        Res->ShadowLinearMirror      = NULL;
        Res->ShadowLinearMirrorBytes = 0;
    }

    if (Res->ShadowUifValid) {
        Vc7UmdBoDestroy(Dev, &Res->ShadowUifBo);
        Res->ShadowUifValid = FALSE;
    }

    if (Res->HasSeparateStencil) {
        Vc7UmdBoDestroy(Dev, &Res->SeparateStencilBo);
        Res->HasSeparateStencil = FALSE;
    }

    if (Res->DynBoCount > 0u) {
        for (UINT32 s = 0u; s < Res->DynBoCount; ++s) {
            if (s == Res->DynBoCurIdx) {
                Res->DynBoRing[s] = Res->Bo;
            }
            if (Res->DynBoFence[s] > 0ull) {
                (void)Vc7UmdWaitFenceValue(Dev, Res->DynBoFence[s]);
            }
        }
        Res->Bo = Res->DynBoRing[0];
        for (UINT32 s = 1u; s < Res->DynBoCount; ++s) {
            Vc7UmdBoDestroy(Dev, &Res->DynBoRing[s]);
        }
        memset(Res->DynBoRing, 0, sizeof(Res->DynBoRing));
        memset(Res->DynBoFence, 0, sizeof(Res->DynBoFence));
        Res->DynBoCount  = 0u;
        Res->DynBoCurIdx = 0u;
    }
    Res->KeepBoLocked = FALSE;

    VC7_UMD_BO *bo = &Res->Bo;
    if (bo->Locked) {
        UnlockResourceBo(Dev, bo);
    }
    if (bo->Mapped && bo->GpuVa && Dev->KTCallbacks.pfnFreeGpuVirtualAddressCb) {
        D3DDDICB_FREEGPUVIRTUALADDRESS fg;
        memset(&fg, 0, sizeof(fg));
        fg.BaseAddress = bo->GpuVa;
        fg.Size        = bo->SizeBytes;
        (void)Dev->KTCallbacks.pfnFreeGpuVirtualAddressCb(Dev->hRTDevice.handle, &fg);
        bo->Mapped = FALSE;
        bo->GpuVa  = 0;
    }
    if (bo->Resident && bo->hAllocation && Dev->KTCallbacks.pfnEvictCb) {
        D3DDDICB_EVICT ev;
        memset(&ev, 0, sizeof(ev));
        ev.NumAllocations = 1;
        ev.AllocationList = &bo->hAllocation;
        (void)Dev->KTCallbacks.pfnEvictCb(Dev->hRTDevice.handle, &ev);
        bo->Resident = FALSE;
    }
    if (bo->hAllocation) {
        if (Dev->KTCallbacks.pfnDeallocate2Cb) {
            D3DDDICB_DEALLOCATE2 d2;
            memset(&d2, 0, sizeof(d2));
            if (Res->hKMResource != 0 && Res->hRTResource.handle != NULL) {
                d2.hResource      = Res->hRTResource.handle;
                d2.NumAllocations = 0;
                d2.HandleList     = NULL;
            } else {
                d2.NumAllocations = 1;
                d2.HandleList     = &bo->hAllocation;
            }
            (void)Dev->KTCallbacks.pfnDeallocate2Cb(Dev->hRTDevice.handle, &d2);
        } else if (Dev->KTCallbacks.pfnDeallocateCb) {
            D3DDDICB_DEALLOCATE d;
            memset(&d, 0, sizeof(d));
            if (Res->hKMResource != 0 && Res->hRTResource.handle != NULL) {
                d.hResource      = Res->hRTResource.handle;
                d.NumAllocations = 0;
                d.HandleList     = NULL;
            } else {
                d.NumAllocations = 1;
                d.HandleList     = &bo->hAllocation;
            }
            (void)Dev->KTCallbacks.pfnDeallocateCb(Dev->hRTDevice.handle, &d);
        }
        bo->hAllocation = 0;
    }
    memset(bo, 0, sizeof(*bo));
}

static void CreateResourceCommon(
    VC7_UMD_DEVICE *Dev,
    CONST D3D10DDI_MIPINFO *pMipInfoList,
    CONST D3D10_DDIARG_SUBRESOURCE_UP *pInitialDataUP,
    D3D10DDIRESOURCE_TYPE Dimension,
    UINT Usage,
    UINT BindFlags,
    UINT MapFlags,
    UINT MiscFlags,
    DXGI_FORMAT Format,
    UINT MipLevels,
    UINT ArraySize,
    UINT SampleCount,
    DXGI_DDI_PRIMARY_DESC *pPrimaryDesc,
    UINT ByteStride,
    D3D10DDI_HRESOURCE hResource,
    D3D10DDI_HRTRESOURCE hRTResource)
{
    VC7_UMD_RESOURCE *res = (VC7_UMD_RESOURCE *)hResource.pDrvPrivate;
    if (!Dev || Dev->Magic != VC7_UMD_DEVICE_MAGIC || !res || !pMipInfoList) {
        Vc7UmdSetError(Dev, E_INVALIDARG);
        return;
    }
    if (!Dev->KTCallbacks.pfnAllocateCb) {
        Vc7UmdSetError(Dev, E_NOTIMPL);
        return;
    }

    memset(res, 0, sizeof(*res));
    res->Magic        = VC7_UMD_RESOURCE_MAGIC;
    res->hRTResource  = hRTResource;
    res->Dimension    = Dimension;
    res->Usage        = Usage;
    res->BindFlags    = BindFlags;
    res->MapFlags     = MapFlags;
    res->MiscFlags    = MiscFlags;
    res->DxgiFormat   = Format;
    res->ByteStride   = ByteStride;
    res->Width        = (pMipInfoList[0].TexelWidth  > 0u) ? pMipInfoList[0].TexelWidth  : 1u;
    res->Height       = (pMipInfoList[0].TexelHeight > 0u) ? pMipInfoList[0].TexelHeight : 1u;
    res->Depth        = (pMipInfoList[0].TexelDepth  > 0u) ? pMipInfoList[0].TexelDepth  : 1u;
    res->MipLevels    = (MipLevels > 0u) ? MipLevels : 1u;
    if (res->MipLevels > VC7_MAX_MIP_LEVELS) {
        res->MipLevels = VC7_MAX_MIP_LEVELS;
    }
    res->IsCube       = (Dimension == D3D10DDIRESOURCE_TEXTURECUBE) ? TRUE : FALSE;
    res->ArraySize    = (ArraySize > 0u) ? ArraySize : (res->IsCube ? 6u : 1u);
    if (res->IsCube && res->ArraySize < 6u) {
        res->ArraySize = 6u;
    }
    res->SampleCount  = (SampleCount > 0u) ? SampleCount : 1u;
    if (res->SampleCount != 1u && res->SampleCount != 4u) {
        Vc7UmdSetError(Dev, E_INVALIDARG);
        return;
    }
    if (res->SampleCount > 1u && Dimension != D3D10DDIRESOURCE_TEXTURE2D) {
        Vc7UmdSetError(Dev, E_INVALIDARG);
        return;
    }
    const UINT kSharedDdiMiscMask =
        D3D10_DDI_RESOURCE_MISC_SHARED |
        0x100u   /* SHARED_KEYEDMUTEX */ |
        0x800u   /* RESTRICT_SHARED_RESOURCE / SHARED_NTHANDLE */ |
        0x1000u  /* D3D11_1DDI_RESOURCE_MISC_RESTRICT_SHARED_RESOURCE_DRIVER */ |
        0x20000u /* D3DWDDM2_0DDI_RESOURCE_MISC_DISPLAYABLE_SURFACE */;
    res->IsShared = ((MiscFlags & kSharedDdiMiscMask) != 0u) ? TRUE : FALSE;

    if (pPrimaryDesc != NULL) {
        BOOL allowPrimary = TRUE;
        if ((pPrimaryDesc->Flags & 0x1u /* DXGI_DDI_PRIMARY_OPTIONAL */) != 0u) {
            /* DirectFlip-candidate / Flip-model swapchain backbuffer:
             * Allow scanout primary status for full-mode non-sandboxed desktop flip chains
             * (specifically dwm.exe's SYSTEM-integrity desktop swapchain so DWM flips via
             * SetVidPnSourceAddress at 60 Hz with zero StagingSurface readback thrash), while
             * declining direct scanout for sub-screen windowed swapchains, AppContainer
             * sandboxes, and Low/Untrusted-Integrity sandboxes (e.g. msedge.exe GPU process
             * running at Low Integrity with TokenIsAppContainer == 0). */
            static volatile LONG s_isSandboxedProcess = -1;
            LONG isSandboxed = s_isSandboxedProcess;
            if (isSandboxed < 0) {
                typedef BOOL (WINAPI *PFN_GetTokenInfo)(HANDLE, TOKEN_INFORMATION_CLASS, LPVOID, DWORD, PDWORD);
                BOOL detected = FALSE;
                HMODULE hKb = GetModuleHandleW(L"kernelbase.dll");
                if (!hKb) {
                    hKb = GetModuleHandleW(L"kernel32.dll");
                }
                if (hKb) {
                    PFN_GetTokenInfo pfn = (PFN_GetTokenInfo)(void *)GetProcAddress(hKb, "GetTokenInformation");
                    if (pfn) {
                        const HANDLE hCurrToken = (HANDLE)(LONG_PTR)-4; /* GetCurrentProcessToken() (Win8+) */
                        DWORD flagVal = 0u, retLen = 0u;
                        if (pfn(hCurrToken, (TOKEN_INFORMATION_CLASS)29 /* TokenIsAppContainer */,
                                &flagVal, sizeof(flagVal), &retLen) && flagVal != 0u) {
                            detected = TRUE;
                        }
                        if (!detected) {
                            ULONG_PTR labelBuf[32]; /* 256B pointer-aligned TOKEN_MANDATORY_LABEL + SID */
                            DWORD labelLen = 0u;
                            if (pfn(hCurrToken, (TOKEN_INFORMATION_CLASS)25 /* TokenIntegrityLevel */,
                                    labelBuf, (DWORD)sizeof(labelBuf), &labelLen) &&
                                labelLen >= sizeof(TOKEN_MANDATORY_LABEL)) {
                                const TOKEN_MANDATORY_LABEL *tml = (const TOKEN_MANDATORY_LABEL *)labelBuf;
                                const UINT8 *bufStart = (const UINT8 *)labelBuf;
                                const UINT8 *bufEnd   = bufStart + labelLen;
                                const UINT8 *sidPtr   = (const UINT8 *)tml->Label.Sid;
                                if (sidPtr != NULL &&
                                    sidPtr >= bufStart &&
                                    (SIZE_T)(bufEnd - sidPtr) >= offsetof(SID, SubAuthority)) {
                                    const SID *sid = (const SID *)sidPtr;
                                    if (sid->Revision == SID_REVISION &&
                                        sid->SubAuthorityCount >= 1u &&
                                        (SIZE_T)(bufEnd - sidPtr) >=
                                            offsetof(SID, SubAuthority) +
                                            (SIZE_T)sid->SubAuthorityCount * sizeof(DWORD) &&
                                        sid->IdentifierAuthority.Value[0] == 0u &&
                                        sid->IdentifierAuthority.Value[1] == 0u &&
                                        sid->IdentifierAuthority.Value[2] == 0u &&
                                        sid->IdentifierAuthority.Value[3] == 0u &&
                                        sid->IdentifierAuthority.Value[4] == 0u &&
                                        sid->IdentifierAuthority.Value[5] == 16u /* SECURITY_MANDATORY_LABEL_AUTHORITY */) {
                                        DWORD rid = sid->SubAuthority[sid->SubAuthorityCount - 1u];
                                        if (rid < (DWORD)SECURITY_MANDATORY_MEDIUM_RID) {
                                            detected = TRUE;
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
                isSandboxed = detected ? 1 : 0;
                InterlockedExchange(&s_isSandboxedProcess, isSandboxed);
            }
            if (isSandboxed != 0 ||
                pPrimaryDesc->ModeDesc.Width == 0u ||
                pPrimaryDesc->ModeDesc.Height == 0u ||
                res->Width != pPrimaryDesc->ModeDesc.Width ||
                res->Height != pPrimaryDesc->ModeDesc.Height) {
                allowPrimary = FALSE;
            }
        }
        if (allowPrimary) {
            res->IsPrimary            = TRUE;
            res->VidPnSourceId        = pPrimaryDesc->VidPnSourceId;
            pPrimaryDesc->DriverFlags = 0u; /* Allow scanout & multi-buffer Flip */
        } else {
            res->IsPrimary            = FALSE;
            pPrimaryDesc->DriverFlags = 0x1u; /* DXGI_DDI_PRIMARY_DRIVER_FLAG_NO_SCANOUT */
        }
    } else {
        res->IsPrimary = FALSE;
    }

    BOOL isBuffer = (Dimension == D3D10DDIRESOURCE_BUFFER ||
                     Dimension == D3D11DDIRESOURCE_BUFFEREX);
    if (isBuffer) {
        if (res->Width > 0x40000000u) {
            Vc7UmdSetError(Dev, E_OUTOFMEMORY);
            return;
        }
    } else if (res->Width > 16384u || res->Height > 16384u ||
               res->Depth > 2048u || res->ArraySize > 2048u) {
        Vc7UmdSetError(Dev, E_INVALIDARG);
        return;
    }

    res->InternalFormat = Vc7UmdDxgiToPixelFormat(Format, BindFlags, &res->BcFormat);
    if (!isBuffer && res->InternalFormat == VC7_FMT_UNKNOWN) {
        Vc7UmdSetError(Dev, E_INVALIDARG);
        return;
    }

    /* Enforce ABI_AND_SEAMS.md Section 3 (3-Tier _CCA=0) & Section 4 (3-Rule Tiling) */
    VC7_ALLOC_TIER tier = Vc7TierWriteCombined;
    UINT32 allocFlags = 0u;
    if (res->IsPrimary) {
        allocFlags |= VC7_ALLOC_FLAG_PRIMARY;
    }
    if (BindFlags & D3D10_DDI_BIND_RENDER_TARGET) {
        allocFlags |= VC7_ALLOC_FLAG_RENDER_TARGET;
    }
    if (BindFlags & D3D10_DDI_BIND_DEPTH_STENCIL) {
        allocFlags |= VC7_ALLOC_FLAG_DEPTH_STENCIL;
    }
    if (BindFlags & D3D10_DDI_BIND_SHADER_RESOURCE) {
        allocFlags |= VC7_ALLOC_FLAG_SHADER_RESOURCE;
    }
    if (res->IsShared) {
        allocFlags |= VC7_ALLOC_FLAG_SHARED;
    }
    if (res->IsCube) {
        allocFlags |= VC7_ALLOC_FLAG_CUBEMAP;
    }

    UINT64 allocBytes = 4096ull;
    if (res->IsPrimary) {
        /* Rule 1: Display Primary -> Segment 1 Linear WC */
        res->IsLinear = TRUE;
        tier = Vc7TierWriteCombined;
        UINT64 totalLinear = 0ull;
        ComputeLinearSubresourceInfo(res, 0u, 0u, NULL, &res->RowPitch, &res->DepthPitch, &totalLinear);
        res->SizeBytes = totalLinear;
        allocBytes = AlignUp64(totalLinear, 4096ull);
    } else if (isBuffer) {
        /* Rule 1: Linear buffer (Staging read -> Tier 3 CachedReadback, else Tier 1 WC) */
        res->IsLinear = TRUE;
        if (Usage == D3D10_DDI_USAGE_STAGING) {
            allocFlags |= VC7_ALLOC_FLAG_STAGING;
            if (MapFlags & D3D10_DDI_CPU_ACCESS_READ) {
                tier = Vc7TierCachedReadback;
                allocFlags |= VC7_ALLOC_FLAG_CPU_READBACK;
            }
        }
        res->SizeBytes  = (UINT64)res->Width;
        res->RowPitch   = res->Width;
        res->DepthPitch = res->Width;
        allocBytes      = AlignUp64(res->SizeBytes, 4096ull);
    } else if (Usage == D3D10_DDI_USAGE_STAGING || Usage == D3D10_DDI_USAGE_DYNAMIC) {
        /* Rule 1: CPU-mapped Staging or Dynamic texture -> Linear */
        res->IsLinear = TRUE;
        if (Usage == D3D10_DDI_USAGE_STAGING) {
            allocFlags |= VC7_ALLOC_FLAG_STAGING;
            if (MapFlags & D3D10_DDI_CPU_ACCESS_READ) {
                tier = Vc7TierCachedReadback;
                allocFlags |= VC7_ALLOC_FLAG_CPU_READBACK;
            }
        }
        UINT64 totalLinear = 0ull;
        ComputeLinearSubresourceInfo(res, 0u, 0u, NULL, &res->RowPitch, &res->DepthPitch, &totalLinear);
        res->SizeBytes = totalLinear;
        allocBytes = AlignUp64(totalLinear, 4096ull);
    } else {
        /* Rule 2: DEFAULT / IMMUTABLE non-primary 2D/Cube/1D/3D/2DMS -> Vc7LayoutUif (Tier 1 WC) */
        res->IsLinear = FALSE;
        tier = Vc7TierWriteCombined;
        BOOL is3D = (Dimension == D3D10DDIRESOURCE_TEXTURE3D) ? TRUE : FALSE;
        if (!Vc7V3dComputeImageLayout3DMsaa(
                res->Width, res->Height, res->Depth, res->MipLevels,
                res->ArraySize, res->IsCube ? true : false,
                is3D ? true : false, res->SampleCount,
                res->InternalFormat, true, &res->Layout)) {
            Vc7UmdSetError(Dev, E_INVALIDARG);
            return;
        }
        res->RowPitch   = res->Layout.Slices[0].Stride;
        res->DepthPitch = is3D ? res->Layout.Slices[0].SizeBytes : res->Layout.LayerStrideBytes;
        res->SizeBytes  = (UINT64)res->Layout.TotalBytes;
        allocBytes      = AlignUp64(res->SizeBytes, 4096ull);
    }

    if (allocBytes == 0ull) {
        allocBytes = 4096ull;
    }

    /* Populate Frozen 96-byte VC7_ALLOC_PRIV v2 */
    VC7_ALLOC_PRIV *priv = &res->AllocPriv;
    memset(priv, 0, sizeof(*priv));
    priv->Magic         = VC7_ALLOC_PRIV_MAGIC;
    priv->Version       = VC7_ALLOC_PRIV_VERSION_2;
    priv->Tier          = (ULONG)tier;
    priv->Flags         = allocFlags;
    priv->SizeBytes     = allocBytes;
    priv->Width         = res->Width;
    priv->Height        = res->Height;
    priv->PitchBytes    = res->RowPitch;
    priv->Format        = Vc7UmdDxgiToD3dddiFormat(Format);
    priv->Layout        = res->IsLinear ? 0UL : 1UL; /* 0 = Linear, 1 = Uif */
    priv->VidPnSourceId = res->VidPnSourceId;
    priv->MipLevels     = (USHORT)res->MipLevels;
    priv->ArraySize     = (USHORT)((Dimension == D3D10DDIRESOURCE_TEXTURE3D) ? res->Depth : res->ArraySize);
    priv->DxgiFormat    = (ULONG)Format;
    if (res->IsLinear) {
        priv->TilingMode            = VC7_TILING_RASTER;
        priv->UifPaddedHeightBlocks = 0u;
        priv->LayerStrideBytes      = res->DepthPitch;
    } else {
        priv->TilingMode            = res->Layout.Slices[0].Tiling;
        priv->UifPaddedHeightBlocks = res->Layout.Slices[0].PaddedHeightUifBlocks;
        priv->LayerStrideBytes      = res->Layout.LayerStrideBytes;
    }

    /* Allocate kernel BO via pfnAllocateCb */
    D3DDDI_ALLOCATIONINFO2 allocInfo;
    memset(&allocInfo, 0, sizeof(allocInfo));
    allocInfo.pPrivateDriverData    = priv;
    allocInfo.PrivateDriverDataSize = sizeof(*priv);
    if (res->IsPrimary) {
        allocInfo.Flags.Primary = 1;
        allocInfo.VidPnSourceId = res->VidPnSourceId;
    }

    D3DDDICB_ALLOCATE allocCb;
    memset(&allocCb, 0, sizeof(allocCb));
    allocCb.hResource             = hRTResource.handle;
    allocCb.NumAllocations        = 1;
    allocCb.pAllocationInfo2      = &allocInfo;
    /* Always attach frozen 96-byte VC7_ALLOC_PRIV to hKMResource so cross-process
     * FLIP_SEQUENTIAL / FLIP_DISCARD / DComp / SharedImage NT-handle opens succeed
     * even when D3D11 omits legacy D3D10_DDI_RESOURCE_MISC_SHARED (0x2). */
    allocCb.pPrivateDriverData    = priv;
    allocCb.PrivateDriverDataSize = sizeof(*priv);

    HRESULT hr = Dev->KTCallbacks.pfnAllocateCb(Dev->hRTDevice.handle, &allocCb);
    if (FAILED(hr) || !allocInfo.hAllocation) {
        Vc7UmdSetError(Dev, FAILED(hr) ? hr : E_OUTOFMEMORY);
        return;
    }

    res->hKMResource = allocCb.hKMResource;

    hr = MakeResidentAndMapBo(Dev, allocInfo.hAllocation, allocBytes, tier, &res->Bo);
    if (FAILED(hr)) {
        DestroyResourceAllocation(Dev, res);
        Vc7UmdSetError(Dev, hr);
        return;
    }

    res->ActiveGpuVa = res->Bo.GpuVa;

    /* Separate S8 stencil UIF plane for D32_FLOAT_S8X24_UINT / R32G8X24_TYPELESS */
    if (!res->IsLinear && res->InternalFormat == VC7_FMT_D32_FLOAT_S8X24_UINT) {
        BOOL is3D = (Dimension == D3D10DDIRESOURCE_TEXTURE3D) ? TRUE : FALSE;
        if (!Vc7V3dComputeImageLayout3DMsaa(
                res->Width, res->Height, res->Depth, res->MipLevels,
                res->ArraySize, res->IsCube ? true : false,
                is3D ? true : false, res->SampleCount,
                VC7_FMT_R8_UINT, true, &res->SeparateStencilLayout)) {
            DestroyResourceAllocation(Dev, res);
            Vc7UmdSetError(Dev, E_INVALIDARG);
            return;
        }
        UINT64 stencilBytes = AlignUp64((UINT64)res->SeparateStencilLayout.TotalBytes, 4096ull);
        hr = Vc7UmdBoCreate(
            Dev, stencilBytes, Vc7TierWriteCombined,
            VC7_ALLOC_FLAG_DEPTH_STENCIL, FALSE, TRUE,
            &res->SeparateStencilBo);
        if (FAILED(hr)) {
            DestroyResourceAllocation(Dev, res);
            Vc7UmdSetError(Dev, hr);
            return;
        }
        res->HasSeparateStencil = TRUE;
    }

    /* Upload pInitialDataUP if supplied */
    if (pInitialDataUP != NULL) {
        hr = LockResourceBo(Dev, &res->Bo, FALSE);
        if (FAILED(hr)) {
            DestroyResourceAllocation(Dev, res);
            Vc7UmdSetError(Dev, hr);
            return;
        }

        if (isBuffer) {
            if (pInitialDataUP[0].pSysMem && res->SizeBytes > 0) {
                memcpy(res->Bo.CpuPtr, pInitialDataUP[0].pSysMem, (size_t)res->SizeBytes);
                if ((BindFlags & D3D10_DDI_BIND_CONSTANT_BUFFER) != 0u && res->SizeBytes <= 65536ull) {
                    res->CbShadow = (UINT8 *)HeapAlloc(GetProcessHeap(), 0, (SIZE_T)res->SizeBytes);
                    if (res->CbShadow) {
                        memcpy(res->CbShadow, pInitialDataUP[0].pSysMem, (size_t)res->SizeBytes);
                        res->CbShadowValidBytes = (UINT32)res->SizeBytes;
                    }
                }
            }
        } else if (!res->IsLinear) {
            if (Dimension == D3D10DDIRESOURCE_TEXTURE3D) {
                for (UINT32 mip = 0u; mip < res->MipLevels; ++mip) {
                    const D3D10_DDIARG_SUBRESOURCE_UP *up = &pInitialDataUP[mip];
                    if (!up->pSysMem) {
                        continue;
                    }
                    UINT32 md = MinifyDim(res->Depth, mip);
                    UINT32 slicePitch = up->SysMemSlicePitch;
                    for (UINT32 z = 0u; z < md; ++z) {
                        const UINT8 *sliceSrc = (const UINT8 *)up->pSysMem + (SIZE_T)z * slicePitch;
                        if (res->BcFormat != (VC7_BC_FORMAT)0) {
                            if (!Vc7V3dTranscodeBcToTiledUif(
                                    res->Bo.CpuPtr, &res->Layout, mip, z,
                                    res->BcFormat, sliceSrc, up->SysMemPitch)) {
                                UnlockResourceBo(Dev, &res->Bo);
                                DestroyResourceAllocation(Dev, res);
                                Vc7UmdSetError(Dev, E_FAIL);
                                return;
                            }
                        } else {
                            Vc7V3dUploadTiledLayer(
                                res->Bo.CpuPtr, &res->Layout, mip, z,
                                sliceSrc, up->SysMemPitch);
                        }
                    }
                }
            } else {
                UINT32 layers = res->ArraySize;
                for (UINT32 layer = 0u; layer < layers; ++layer) {
                    for (UINT32 mip = 0u; mip < res->MipLevels; ++mip) {
                        UINT32 subIdx = layer * res->MipLevels + mip;
                        const D3D10_DDIARG_SUBRESOURCE_UP *up = &pInitialDataUP[subIdx];
                        if (!up->pSysMem) {
                            continue;
                        }
                        if (res->BcFormat != (VC7_BC_FORMAT)0) {
                            if (!Vc7V3dTranscodeBcToTiledUif(
                                    res->Bo.CpuPtr, &res->Layout, mip, layer,
                                    res->BcFormat, up->pSysMem, up->SysMemPitch)) {
                                UnlockResourceBo(Dev, &res->Bo);
                                DestroyResourceAllocation(Dev, res);
                                Vc7UmdSetError(Dev, E_FAIL);
                                return;
                            }
                        } else {
                            Vc7V3dUploadTiledLayer(
                                res->Bo.CpuPtr, &res->Layout, mip, layer,
                                up->pSysMem, up->SysMemPitch);
                        }
                    }
                }
            }
        } else {
            /* Linear texture upload (1D / 2D / Cube / Array / 3D) */
            UINT32 blockBytes = 0u;
            BOOL isBc = IsBcDxgiFormat(res->DxgiFormat, NULL, &blockBytes);
            UINT32 bpp = isBc ? 0u : Vc7UmdDxgiFormatBpp(res->DxgiFormat);
            if (!isBc && bpp == 0u) { bpp = 4u; }
            BOOL is3D = (Dimension == D3D10DDIRESOURCE_TEXTURE3D) ? TRUE : FALSE;
            UINT32 layers = is3D ? 1u : res->ArraySize;
            for (UINT32 layer = 0u; layer < layers; ++layer) {
                for (UINT32 mip = 0u; mip < res->MipLevels; ++mip) {
                    UINT32 subIdx = is3D ? mip : (layer * res->MipLevels + mip);
                    const D3D10_DDIARG_SUBRESOURCE_UP *up = &pInitialDataUP[subIdx];
                    if (!up->pSysMem) {
                        continue;
                    }
                    UINT64 subOff = 0ull;
                    UINT32 dstPitch = 0u, dstDepthPitch = 0u;
                    ComputeLinearSubresourceInfo(res, mip, layer, &subOff, &dstPitch, &dstDepthPitch, NULL);
                    UINT32 mw = MinifyDim(res->Width, mip);
                    UINT32 mh = MinifyDim(res->Height, mip);
                    UINT32 md = is3D ? MinifyDim(res->Depth, mip) : 1u;
                    UINT32 rows = isBc ? ((mh + 3u) / 4u) : mh;
                    UINT32 copyRowBytes = isBc ? (((mw + 3u) / 4u) * blockBytes) : (mw * bpp);
                    UINT32 srcPitch = (up->SysMemPitch >= copyRowBytes) ? up->SysMemPitch : copyRowBytes;
                    UINT32 minSliceBytes = srcPitch * rows;
                    UINT32 srcSlicePitch = (up->SysMemSlicePitch >= minSliceBytes) ? up->SysMemSlicePitch : minSliceBytes;
                    for (UINT32 z = 0u; z < md; ++z) {
                        UINT8 *dstBase = (UINT8 *)res->Bo.CpuPtr + subOff + (SIZE_T)z * dstDepthPitch;
                        const UINT8 *srcBase = (const UINT8 *)up->pSysMem + (SIZE_T)z * srcSlicePitch;
                        for (UINT32 y = 0u; y < rows; ++y) {
                            memcpy(dstBase + (SIZE_T)y * dstPitch,
                                   srcBase + (SIZE_T)y * srcPitch,
                                   copyRowBytes);
                        }
                    }
                }
            }
        }

        ResourceWcBarrier();
        UnlockResourceBo(Dev, &res->Bo);
        if (res->InternalFormat == VC7_FMT_D24_UNORM_S8_UINT || res->HasSeparateStencil) {
            res->StencilNonZero = TRUE;
        }
    }
}

static void CreateSrvCommon(
    VC7_UMD_DEVICE *Dev,
    D3D10DDI_HRESOURCE hDrvResource,
    DXGI_FORMAT Format,
    D3D10DDIRESOURCE_TYPE ResourceDimension,
    UINT MostDetailedMip,
    UINT MipLevels,
    UINT FirstArraySlice,
    UINT ArraySize,
    UINT FirstElement,
    UINT NumElements,
    UINT BufferFlags,
    D3D10DDI_HSHADERRESOURCEVIEW hView)
{
    VC7_UMD_SRV *srv = (VC7_UMD_SRV *)hView.pDrvPrivate;
    VC7_UMD_RESOURCE *res = (VC7_UMD_RESOURCE *)hDrvResource.pDrvPrivate;
    if (!Dev || Dev->Magic != VC7_UMD_DEVICE_MAGIC || !srv || !res ||
        res->Magic != VC7_UMD_RESOURCE_MAGIC) {
        Vc7UmdSetError(Dev, E_INVALIDARG);
        return;
    }

    memset(srv, 0, sizeof(*srv));
    srv->Magic           = VC7_UMD_SRV_MAGIC;
    srv->Resource        = res;
    srv->ViewFormat      = (Format != DXGI_FORMAT_UNKNOWN) ? Format : res->DxgiFormat;
    srv->Dimension       = ResourceDimension;
    srv->FirstElement    = FirstElement;
    srv->NumElements     = NumElements;
    srv->BufferFlags     = BufferFlags;

    VC7_BC_FORMAT viewBc = (VC7_BC_FORMAT)0;
    srv->InternalFormat = Vc7UmdDxgiToPixelFormat(
        srv->ViewFormat, D3D10_DDI_BIND_SHADER_RESOURCE, &viewBc);
    if (srv->InternalFormat == VC7_FMT_UNKNOWN) {
        srv->InternalFormat = res->InternalFormat;
    }

    BOOL isBuffer = (ResourceDimension == D3D10DDIRESOURCE_BUFFER ||
                     ResourceDimension == D3D11DDIRESOURCE_BUFFEREX);
    if (isBuffer) {
        srv->TexStateValid = FALSE;
        return;
    }

    UINT32 totalLayers = (ResourceDimension == D3D10DDIRESOURCE_TEXTURE3D ||
                          res->Dimension == D3D10DDIRESOURCE_TEXTURE3D)
        ? res->Depth : res->ArraySize;
    UINT32 baseMip = (MostDetailedMip < res->MipLevels) ? MostDetailedMip : 0u;
    UINT32 mipCount = (MipLevels == 0u || MipLevels == 0xFFFFFFFFu || baseMip + MipLevels > res->MipLevels)
        ? (res->MipLevels - baseMip)
        : MipLevels;
    UINT32 firstLayer = (FirstArraySlice < totalLayers) ? FirstArraySlice : 0u;
    UINT32 layerCount = (ArraySize == 0u || ArraySize == 0xFFFFFFFFu || firstLayer + ArraySize > totalLayers)
        ? (totalLayers - firstLayer)
        : ArraySize;
    if (ResourceDimension == D3D10DDIRESOURCE_TEXTURE3D) {
        firstLayer = 0u;
        layerCount = (res->Depth > 0u) ? res->Depth : 1u;
    }

    srv->MostDetailedMip = baseMip;
    srv->MipLevels       = mipCount;
    srv->FirstArraySlice = firstLayer;
    srv->ArraySize       = layerCount;

    if (res->IsLinear) {
        /* Rule 3: SRV on Linear surface -> lazily resolved via UIF shadow BO in WP3 */
        srv->NeedsLinearShadow = TRUE;
        srv->TexStateValid     = FALSE;
        return;
    }

    /* Pack V3D 7.1 32-byte TEXTURE_SHADER_STATE descriptor directly against UIF layout */
    if (srv->ViewFormat == DXGI_FORMAT_X32_TYPELESS_G8X24_UINT && res->HasSeparateStencil) {
        srv->IsStencilView  = TRUE;
        srv->InternalFormat = VC7_FMT_R8_UINT;
        VC7_IMAGE_LAYOUT viewLayout = res->SeparateStencilLayout;
        viewLayout.Format      = VC7_FMT_R8_UINT;
        viewLayout.ArraySize   = layerCount;
        viewLayout.SampleCount = res->SampleCount;
        viewLayout.IsCube      = (ResourceDimension == D3D10DDIRESOURCE_TEXTURECUBE) ? true : res->IsCube;
        srv->LayerOffsetBytes  = (ResourceDimension == D3D10DDIRESOURCE_TEXTURE3D)
            ? 0u : (firstLayer * res->SeparateStencilLayout.LayerStrideBytes);
        UINT32 baseGpuVa = (UINT32)(res->SeparateStencilBo.GpuVa + srv->LayerOffsetBytes);
        if (Vc7V3dPackTextureState71(&viewLayout, baseGpuVa, baseMip, mipCount, srv->TexStateBytes)) {
            srv->PackedGpuVa   = baseGpuVa;
            srv->TexStateValid = TRUE;
        }
        return;
    }

    VC7_IMAGE_LAYOUT viewLayout = res->Layout;
    viewLayout.Format      = srv->InternalFormat;
    viewLayout.ArraySize   = layerCount;
    viewLayout.SampleCount = res->SampleCount;
    viewLayout.IsCube      = (ResourceDimension == D3D10DDIRESOURCE_TEXTURECUBE) ? true : res->IsCube;
    if (ResourceDimension == D3D10DDIRESOURCE_TEXTURE3D || res->Dimension == D3D10DDIRESOURCE_TEXTURE3D) {
        viewLayout.Is3D       = true;
        viewLayout.Depth      = res->Depth;
        srv->LayerOffsetBytes = 0u;
    } else {
        srv->LayerOffsetBytes = firstLayer * res->Layout.LayerStrideBytes;
    }

    UINT32 baseGpuVa = (UINT32)(res->Bo.GpuVa + srv->LayerOffsetBytes);
    if (Vc7V3dPackTextureState71(&viewLayout, baseGpuVa, baseMip, mipCount, srv->TexStateBytes)) {
        srv->PackedGpuVa   = baseGpuVa;
        srv->TexStateValid = TRUE;
    }
}

static void CreateRtvCommon(
    VC7_UMD_DEVICE *Dev,
    D3D10DDI_HRESOURCE hDrvResource,
    DXGI_FORMAT Format,
    D3D10DDIRESOURCE_TYPE ResourceDimension,
    UINT MipSlice,
    UINT FirstArraySlice,
    UINT ArraySize,
    D3D10DDI_HRENDERTARGETVIEW hView)
{
    VC7_UMD_RTV *rtv = (VC7_UMD_RTV *)hView.pDrvPrivate;
    VC7_UMD_RESOURCE *res = (VC7_UMD_RESOURCE *)hDrvResource.pDrvPrivate;
    if (!Dev || Dev->Magic != VC7_UMD_DEVICE_MAGIC || !rtv || !res ||
        res->Magic != VC7_UMD_RESOURCE_MAGIC) {
        Vc7UmdSetError(Dev, E_INVALIDARG);
        return;
    }

    memset(rtv, 0, sizeof(*rtv));
    rtv->Magic           = VC7_UMD_RTV_MAGIC;
    rtv->Resource        = res;
    rtv->ViewFormat      = (Format != DXGI_FORMAT_UNKNOWN) ? Format : res->DxgiFormat;
    rtv->InternalFormat  = Vc7UmdDxgiToPixelFormat(rtv->ViewFormat, D3D10_DDI_BIND_RENDER_TARGET, NULL);
    if (rtv->InternalFormat == VC7_FMT_UNKNOWN) {
        rtv->InternalFormat = res->InternalFormat;
    }
    rtv->Dimension       = ResourceDimension;
    rtv->MipSlice        = (MipSlice < res->MipLevels) ? MipSlice : 0u;
    UINT32 maxLayers     = (res->Dimension == D3D10DDIRESOURCE_TEXTURE3D)
        ? MinifyDim(res->Depth, rtv->MipSlice) : res->ArraySize;
    rtv->FirstArraySlice = (FirstArraySlice < maxLayers) ? FirstArraySlice : 0u;
    rtv->ArraySize       = (ArraySize > 0u) ? ArraySize : 1u;
    rtv->Width           = MinifyDim(res->Width, rtv->MipSlice);
    rtv->Height          = MinifyDim(res->Height, rtv->MipSlice);

    if (res->IsLinear) {
        UINT64 off = 0ull;
        ComputeLinearSubresourceInfo(res, rtv->MipSlice, rtv->FirstArraySlice, &off, NULL, NULL, NULL);
        rtv->SliceOffsetBytes = (UINT32)off;
    } else {
        UINT32 layerStride = res->Layout.Is3D
            ? res->Layout.Slices[rtv->MipSlice].SizeBytes
            : res->Layout.LayerStrideBytes;
        rtv->SliceOffsetBytes = res->Layout.Slices[rtv->MipSlice].Offset +
                                rtv->FirstArraySlice * layerStride;
    }
}

static void CreateDsvCommon(
    VC7_UMD_DEVICE *Dev,
    D3D10DDI_HRESOURCE hDrvResource,
    DXGI_FORMAT Format,
    D3D10DDIRESOURCE_TYPE ResourceDimension,
    UINT Flags,
    UINT MipSlice,
    UINT FirstArraySlice,
    UINT ArraySize,
    D3D10DDI_HDEPTHSTENCILVIEW hView)
{
    VC7_UMD_DSV *dsv = (VC7_UMD_DSV *)hView.pDrvPrivate;
    VC7_UMD_RESOURCE *res = (VC7_UMD_RESOURCE *)hDrvResource.pDrvPrivate;
    if (!Dev || Dev->Magic != VC7_UMD_DEVICE_MAGIC || !dsv || !res ||
        res->Magic != VC7_UMD_RESOURCE_MAGIC) {
        Vc7UmdSetError(Dev, E_INVALIDARG);
        return;
    }

    memset(dsv, 0, sizeof(*dsv));
    dsv->Magic           = VC7_UMD_DSV_MAGIC;
    dsv->Resource        = res;
    dsv->ViewFormat      = (Format != DXGI_FORMAT_UNKNOWN) ? Format : res->DxgiFormat;
    dsv->InternalFormat  = Vc7UmdDxgiToPixelFormat(dsv->ViewFormat, D3D10_DDI_BIND_DEPTH_STENCIL, NULL);
    if (dsv->InternalFormat == VC7_FMT_UNKNOWN) {
        dsv->InternalFormat = res->InternalFormat;
    }
    dsv->Dimension       = ResourceDimension;
    dsv->Flags           = Flags;
    dsv->MipSlice        = (MipSlice < res->MipLevels) ? MipSlice : 0u;
    dsv->FirstArraySlice = (FirstArraySlice < res->ArraySize) ? FirstArraySlice : 0u;
    dsv->ArraySize       = (ArraySize > 0u) ? ArraySize : 1u;
    dsv->Width           = MinifyDim(res->Width, dsv->MipSlice);
    dsv->Height          = MinifyDim(res->Height, dsv->MipSlice);

    if (res->IsLinear) {
        UINT64 off = 0ull;
        ComputeLinearSubresourceInfo(res, dsv->MipSlice, dsv->FirstArraySlice, &off, NULL, NULL, NULL);
        dsv->SliceOffsetBytes = (UINT32)off;
    } else {
        dsv->SliceOffsetBytes = res->Layout.Slices[dsv->MipSlice].Offset +
                                dsv->FirstArraySlice * res->Layout.LayerStrideBytes;
        if (res->HasSeparateStencil) {
            dsv->StencilSliceOffsetBytes =
                res->SeparateStencilLayout.Slices[dsv->MipSlice].Offset +
                dsv->FirstArraySlice * res->SeparateStencilLayout.LayerStrideBytes;
        }
    }
}

static void CreateUavCommon(
    VC7_UMD_DEVICE *Dev,
    D3D10DDI_HRESOURCE hDrvResource,
    DXGI_FORMAT Format,
    D3D10DDIRESOURCE_TYPE ResourceDimension,
    UINT FirstElement,
    UINT NumElements,
    UINT BufferFlags,
    UINT MipSlice,
    UINT FirstArraySlice,
    UINT ArraySize,
    D3D11DDI_HUNORDEREDACCESSVIEW hView)
{
    VC7_UMD_UAV *uav = (VC7_UMD_UAV *)hView.pDrvPrivate;
    VC7_UMD_RESOURCE *res = (VC7_UMD_RESOURCE *)hDrvResource.pDrvPrivate;
    if (!Dev || Dev->Magic != VC7_UMD_DEVICE_MAGIC || !uav || !res ||
        res->Magic != VC7_UMD_RESOURCE_MAGIC) {
        Vc7UmdSetError(Dev, E_INVALIDARG);
        return;
    }

    memset(uav, 0, sizeof(*uav));
    uav->Magic           = VC7_UMD_UAV_MAGIC;
    uav->Resource        = res;
    uav->ViewFormat      = (Format != DXGI_FORMAT_UNKNOWN) ? Format : res->DxgiFormat;
    uav->Dimension       = ResourceDimension;
    uav->FirstElement    = FirstElement;
    uav->NumElements     = NumElements;
    uav->BufferFlags     = BufferFlags;
    uav->MipSlice        = MipSlice;
    uav->FirstArraySlice = FirstArraySlice;
    uav->ArraySize       = (ArraySize > 0u) ? ArraySize : 1u;

    if (ResourceDimension == D3D10DDIRESOURCE_BUFFER ||
        ResourceDimension == D3D11DDIRESOURCE_BUFFEREX) {
        UINT32 elemSize = 4u;
        if (BufferFlags & D3D11_DDI_BUFFER_UAV_FLAG_RAW) {
            elemSize = 4u;
        } else if (res->ByteStride > 0u) {
            elemSize = res->ByteStride;
        } else {
            UINT32 bpp = Vc7UmdDxgiFormatBpp(uav->ViewFormat);
            if (bpp > 0u) {
                elemSize = bpp;
            }
        }
        UINT64 byteOff64  = (UINT64)FirstElement * (UINT64)elemSize;
        UINT64 byteSize64 = (UINT64)NumElements * (UINT64)elemSize;
        if (byteOff64 >= res->SizeBytes) {
            uav->ByteOffset = 0u;
            uav->ByteSize   = 0u;
        } else {
            UINT64 maxRem = res->SizeBytes - byteOff64;
            if (byteSize64 == 0ull || byteSize64 > maxRem) {
                byteSize64 = maxRem;
            }
            uav->ByteOffset = (UINT32)byteOff64;
            uav->ByteSize   = (byteSize64 <= 0xFFFFFFFFull) ? (UINT32)byteSize64 : 0xFFFFFFFFu;
        }
    } else {
        UINT32 mip = (MipSlice < res->MipLevels) ? MipSlice : 0u;
        UINT32 maxLayers = (res->Dimension == D3D10DDIRESOURCE_TEXTURE3D)
            ? MinifyDim(res->Depth, mip) : res->ArraySize;
        UINT32 firstLayer = (FirstArraySlice < maxLayers) ? FirstArraySlice : 0u;
        UINT32 layerCount = (uav->ArraySize <= (maxLayers - firstLayer))
            ? uav->ArraySize : (maxLayers - firstLayer);
        uav->MipSlice        = mip;
        uav->FirstArraySlice = firstLayer;
        uav->ArraySize       = (layerCount > 0u) ? layerCount : 1u;
        if (res->IsLinear) {
            UINT64 off = 0ull;
            UINT32 dp  = 0u;
            ComputeLinearSubresourceInfo(res, mip, firstLayer, &off, NULL, &dp, NULL);
            uav->ByteOffset = (UINT32)off;
            uav->ByteSize   = dp * uav->ArraySize;
        } else {
            UINT32 layerStride = res->Layout.Is3D
                ? res->Layout.Slices[mip].SizeBytes
                : res->Layout.LayerStrideBytes;
            uav->ByteOffset = res->Layout.Slices[mip].Offset + firstLayer * layerStride;
            uav->ByteSize   = res->Layout.Slices[mip].SizeBytes * uav->ArraySize;
        }
    }
}

} /* anonymous namespace */

/* =========================================================================
 * Public Format Conversion Helpers
 * ========================================================================= */

extern "C" VC7_PIXEL_FORMAT Vc7UmdDxgiToPixelFormat(
    DXGI_FORMAT Fmt, UINT32 BindFlags, VC7_BC_FORMAT *OutBc)
{
    if (OutBc) {
        *OutBc = (VC7_BC_FORMAT)0;
    }

    switch (Fmt) {
    case DXGI_FORMAT_B8G8R8A8_UNORM:
    case DXGI_FORMAT_B8G8R8A8_TYPELESS:
        return VC7_FMT_B8G8R8A8_UNORM;
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
        return VC7_FMT_B8G8R8A8_SRGB;
    case DXGI_FORMAT_B8G8R8X8_UNORM:
    case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB:
    case DXGI_FORMAT_B8G8R8X8_TYPELESS:
        return VC7_FMT_B8G8R8X8_UNORM;
    case DXGI_FORMAT_R8G8B8A8_UNORM:
    case DXGI_FORMAT_R8G8B8A8_TYPELESS:
        return VC7_FMT_R8G8B8A8_UNORM;
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
        return VC7_FMT_R8G8B8A8_SRGB;
    case DXGI_FORMAT_R8G8B8A8_SNORM:
        return VC7_FMT_R8G8B8A8_SNORM;
    case DXGI_FORMAT_R8G8B8A8_UINT:
        return VC7_FMT_R8G8B8A8_UINT;
    case DXGI_FORMAT_R8G8B8A8_SINT:
        return VC7_FMT_R8G8B8A8_SINT;
    case DXGI_FORMAT_R10G10B10A2_UNORM:
    case DXGI_FORMAT_R10G10B10A2_TYPELESS:
        return VC7_FMT_R10G10B10A2_UNORM;
    case DXGI_FORMAT_R10G10B10A2_UINT:
        return VC7_FMT_R10G10B10A2_UINT;
    case DXGI_FORMAT_R11G11B10_FLOAT:
        return VC7_FMT_R11G11B10_FLOAT;
    case DXGI_FORMAT_R9G9B9E5_SHAREDEXP:
        return VC7_FMT_R9G9B9E5_SHAREDEXP;
    case DXGI_FORMAT_B5G6R5_UNORM:
        return VC7_FMT_B5G6R5_UNORM;
    case DXGI_FORMAT_B5G5R5A1_UNORM:
        return VC7_FMT_B5G5R5A1_UNORM;
    case DXGI_FORMAT_B4G4R4A4_UNORM:
        return VC7_FMT_B4G4R4A4_UNORM;
    case DXGI_FORMAT_R16G16B16A16_FLOAT:
    case DXGI_FORMAT_R16G16B16A16_TYPELESS:
        return VC7_FMT_R16G16B16A16_FLOAT;
    case DXGI_FORMAT_R16G16B16A16_UNORM:
        return VC7_FMT_R16G16B16A16_UNORM;
    case DXGI_FORMAT_R16G16B16A16_SNORM:
        return VC7_FMT_R16G16B16A16_SNORM;
    case DXGI_FORMAT_R16G16B16A16_UINT:
        return VC7_FMT_R16G16B16A16_UINT;
    case DXGI_FORMAT_R16G16B16A16_SINT:
        return VC7_FMT_R16G16B16A16_SINT;
    case DXGI_FORMAT_R16G16_FLOAT:
    case DXGI_FORMAT_R16G16_TYPELESS:
        return VC7_FMT_R16G16_FLOAT;
    case DXGI_FORMAT_R16G16_UNORM:
        return VC7_FMT_R16G16_UNORM;
    case DXGI_FORMAT_R16G16_SNORM:
        return VC7_FMT_R16G16_SNORM;
    case DXGI_FORMAT_R16G16_UINT:
        return VC7_FMT_R16G16_UINT;
    case DXGI_FORMAT_R16G16_SINT:
        return VC7_FMT_R16G16_SINT;
    case DXGI_FORMAT_R8_UNORM:
    case DXGI_FORMAT_R8_TYPELESS:
        return VC7_FMT_R8_UNORM;
    case DXGI_FORMAT_R8_SNORM:
        return VC7_FMT_R8_SNORM;
    case DXGI_FORMAT_R8_UINT:
        return VC7_FMT_R8_UINT;
    case DXGI_FORMAT_R8_SINT:
        return VC7_FMT_R8_SINT;
    case DXGI_FORMAT_A8_UNORM:
        return VC7_FMT_A8_UNORM;
    case DXGI_FORMAT_R8G8_UNORM:
    case DXGI_FORMAT_R8G8_TYPELESS:
        return VC7_FMT_R8G8_UNORM;
    case DXGI_FORMAT_R8G8_SNORM:
        return VC7_FMT_R8G8_SNORM;
    case DXGI_FORMAT_R8G8_UINT:
        return VC7_FMT_R8G8_UINT;
    case DXGI_FORMAT_R8G8_SINT:
        return VC7_FMT_R8G8_SINT;
    case DXGI_FORMAT_R16_FLOAT:
        return VC7_FMT_R16_FLOAT;
    case DXGI_FORMAT_R16_UNORM:
        return (BindFlags & D3D10_DDI_BIND_DEPTH_STENCIL) ? VC7_FMT_D16_UNORM : VC7_FMT_R16_UNORM;
    case DXGI_FORMAT_R16_SNORM:
        return VC7_FMT_R16_SNORM;
    case DXGI_FORMAT_R16_UINT:
        return VC7_FMT_R16_UINT;
    case DXGI_FORMAT_R16_SINT:
        return VC7_FMT_R16_SINT;
    case DXGI_FORMAT_R16_TYPELESS:
        return (BindFlags & D3D10_DDI_BIND_DEPTH_STENCIL) ? VC7_FMT_D16_UNORM : VC7_FMT_R16_FLOAT;
    case DXGI_FORMAT_D16_UNORM:
        return VC7_FMT_D16_UNORM;
    case DXGI_FORMAT_R32_FLOAT:
        return VC7_FMT_R32_FLOAT;
    case DXGI_FORMAT_R32_UINT:
        return VC7_FMT_R32_UINT;
    case DXGI_FORMAT_R32_SINT:
        return VC7_FMT_R32_SINT;
    case DXGI_FORMAT_R32_TYPELESS:
        return (BindFlags & D3D10_DDI_BIND_DEPTH_STENCIL) ? VC7_FMT_D32_FLOAT : VC7_FMT_R32_FLOAT;
    case DXGI_FORMAT_D32_FLOAT:
        return VC7_FMT_D32_FLOAT;
    case DXGI_FORMAT_D24_UNORM_S8_UINT:
    case DXGI_FORMAT_R24G8_TYPELESS:
    case DXGI_FORMAT_R24_UNORM_X8_TYPELESS:
    case DXGI_FORMAT_X24_TYPELESS_G8_UINT:
        return VC7_FMT_D24_UNORM_S8_UINT;
    case DXGI_FORMAT_D32_FLOAT_S8X24_UINT:
    case DXGI_FORMAT_R32G8X24_TYPELESS:
        return VC7_FMT_D32_FLOAT_S8X24_UINT;
    case DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS:
        return VC7_FMT_R32_FLOAT;
    case DXGI_FORMAT_X32_TYPELESS_G8X24_UINT:
        return VC7_FMT_R8_UINT;
    case DXGI_FORMAT_R32G32_FLOAT:
    case DXGI_FORMAT_R32G32_TYPELESS:
        return VC7_FMT_R32G32_FLOAT;
    case DXGI_FORMAT_R32G32_UINT:
        return VC7_FMT_R32G32_UINT;
    case DXGI_FORMAT_R32G32_SINT:
        return VC7_FMT_R32G32_SINT;
    case DXGI_FORMAT_R32G32B32A32_FLOAT:
    case DXGI_FORMAT_R32G32B32A32_TYPELESS:
        return VC7_FMT_R32G32B32A32_FLOAT;
    case DXGI_FORMAT_R32G32B32A32_UINT:
        return VC7_FMT_R32G32B32A32_UINT;
    case DXGI_FORMAT_R32G32B32A32_SINT:
        return VC7_FMT_R32G32B32A32_SINT;
    case DXGI_FORMAT_BC1_UNORM:
    case DXGI_FORMAT_BC1_TYPELESS:
        if (OutBc) { *OutBc = VC7_BC1_UNORM; }
        return VC7_FMT_R8G8B8A8_UNORM;
    case DXGI_FORMAT_BC1_UNORM_SRGB:
        if (OutBc) { *OutBc = VC7_BC1_UNORM; }
        return VC7_FMT_R8G8B8A8_SRGB;
    case DXGI_FORMAT_BC2_UNORM:
    case DXGI_FORMAT_BC2_TYPELESS:
        if (OutBc) { *OutBc = VC7_BC2_UNORM; }
        return VC7_FMT_R8G8B8A8_UNORM;
    case DXGI_FORMAT_BC2_UNORM_SRGB:
        if (OutBc) { *OutBc = VC7_BC2_UNORM; }
        return VC7_FMT_R8G8B8A8_SRGB;
    case DXGI_FORMAT_BC3_UNORM:
    case DXGI_FORMAT_BC3_TYPELESS:
        if (OutBc) { *OutBc = VC7_BC3_UNORM; }
        return VC7_FMT_R8G8B8A8_UNORM;
    case DXGI_FORMAT_BC3_UNORM_SRGB:
        if (OutBc) { *OutBc = VC7_BC3_UNORM; }
        return VC7_FMT_R8G8B8A8_SRGB;
    default:
        return VC7_FMT_UNKNOWN;
    }
}

extern "C" UINT32 Vc7UmdDxgiFormatBpp(DXGI_FORMAT Fmt)
{
    switch (Fmt) {
    case DXGI_FORMAT_R8_UNORM:
    case DXGI_FORMAT_R8_SNORM:
    case DXGI_FORMAT_R8_UINT:
    case DXGI_FORMAT_R8_SINT:
    case DXGI_FORMAT_R8_TYPELESS:
    case DXGI_FORMAT_A8_UNORM:
        return 1u;
    case DXGI_FORMAT_R8G8_UNORM:
    case DXGI_FORMAT_R8G8_SNORM:
    case DXGI_FORMAT_R8G8_UINT:
    case DXGI_FORMAT_R8G8_SINT:
    case DXGI_FORMAT_R8G8_TYPELESS:
    case DXGI_FORMAT_R16_FLOAT:
    case DXGI_FORMAT_R16_UNORM:
    case DXGI_FORMAT_R16_SNORM:
    case DXGI_FORMAT_R16_UINT:
    case DXGI_FORMAT_R16_SINT:
    case DXGI_FORMAT_R16_TYPELESS:
    case DXGI_FORMAT_D16_UNORM:
    case DXGI_FORMAT_B5G6R5_UNORM:
    case DXGI_FORMAT_B5G5R5A1_UNORM:
    case DXGI_FORMAT_B4G4R4A4_UNORM:
        return 2u;
    case DXGI_FORMAT_B8G8R8A8_UNORM:
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
    case DXGI_FORMAT_B8G8R8A8_TYPELESS:
    case DXGI_FORMAT_B8G8R8X8_UNORM:
    case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB:
    case DXGI_FORMAT_B8G8R8X8_TYPELESS:
    case DXGI_FORMAT_R8G8B8A8_UNORM:
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
    case DXGI_FORMAT_R8G8B8A8_SNORM:
    case DXGI_FORMAT_R8G8B8A8_TYPELESS:
    case DXGI_FORMAT_R8G8B8A8_UINT:
    case DXGI_FORMAT_R8G8B8A8_SINT:
    case DXGI_FORMAT_R10G10B10A2_UNORM:
    case DXGI_FORMAT_R10G10B10A2_UINT:
    case DXGI_FORMAT_R10G10B10A2_TYPELESS:
    case DXGI_FORMAT_R11G11B10_FLOAT:
    case DXGI_FORMAT_R9G9B9E5_SHAREDEXP:
    case DXGI_FORMAT_R16G16_FLOAT:
    case DXGI_FORMAT_R16G16_UNORM:
    case DXGI_FORMAT_R16G16_SNORM:
    case DXGI_FORMAT_R16G16_UINT:
    case DXGI_FORMAT_R16G16_SINT:
    case DXGI_FORMAT_R16G16_TYPELESS:
    case DXGI_FORMAT_R32_FLOAT:
    case DXGI_FORMAT_R32_UINT:
    case DXGI_FORMAT_R32_SINT:
    case DXGI_FORMAT_R32_TYPELESS:
    case DXGI_FORMAT_D32_FLOAT:
    case DXGI_FORMAT_D24_UNORM_S8_UINT:
    case DXGI_FORMAT_R24G8_TYPELESS:
    case DXGI_FORMAT_R24_UNORM_X8_TYPELESS:
    case DXGI_FORMAT_X24_TYPELESS_G8_UINT:
        return 4u;
    case DXGI_FORMAT_R16G16B16A16_FLOAT:
    case DXGI_FORMAT_R16G16B16A16_UNORM:
    case DXGI_FORMAT_R16G16B16A16_SNORM:
    case DXGI_FORMAT_R16G16B16A16_UINT:
    case DXGI_FORMAT_R16G16B16A16_SINT:
    case DXGI_FORMAT_R16G16B16A16_TYPELESS:
    case DXGI_FORMAT_R32G32_FLOAT:
    case DXGI_FORMAT_R32G32_UINT:
    case DXGI_FORMAT_R32G32_SINT:
    case DXGI_FORMAT_R32G32_TYPELESS:
    case DXGI_FORMAT_D32_FLOAT_S8X24_UINT:
    case DXGI_FORMAT_R32G8X24_TYPELESS:
    case DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS:
    case DXGI_FORMAT_X32_TYPELESS_G8X24_UINT:
        return 8u;
    case DXGI_FORMAT_R32G32B32_FLOAT:
    case DXGI_FORMAT_R32G32B32_UINT:
    case DXGI_FORMAT_R32G32B32_SINT:
        return 12u;
    case DXGI_FORMAT_R32G32B32A32_FLOAT:
    case DXGI_FORMAT_R32G32B32A32_UINT:
    case DXGI_FORMAT_R32G32B32A32_SINT:
    case DXGI_FORMAT_R32G32B32A32_TYPELESS:
        return 16u;
    default:
        return 0u;
    }
}

extern "C" BOOL Vc7UmdDxgiToVertexFormat(
    DXGI_FORMAT Fmt, VC7_VERTEX_FORMAT *OutFmt, BOOL *OutIsBgra)
{
    if (OutIsBgra) {
        *OutIsBgra = FALSE;
    }
    VC7_VERTEX_FORMAT vf = VC7_VFMT_R32G32B32A32_FLOAT;
    switch (Fmt) {
    case DXGI_FORMAT_R32_FLOAT:            vf = VC7_VFMT_R32_FLOAT; break;
    case DXGI_FORMAT_R32G32_FLOAT:         vf = VC7_VFMT_R32G32_FLOAT; break;
    case DXGI_FORMAT_R32G32B32_FLOAT:      vf = VC7_VFMT_R32G32B32_FLOAT; break;
    case DXGI_FORMAT_R32G32B32A32_FLOAT:   vf = VC7_VFMT_R32G32B32A32_FLOAT; break;
    case DXGI_FORMAT_R8_UNORM:             vf = VC7_VFMT_R8_UNORM; break;
    case DXGI_FORMAT_R8_SNORM:             vf = VC7_VFMT_R8_SNORM; break;
    case DXGI_FORMAT_R8_UINT:              vf = VC7_VFMT_R8_UINT; break;
    case DXGI_FORMAT_R8_SINT:              vf = VC7_VFMT_R8_SINT; break;
    case DXGI_FORMAT_R8G8_UNORM:           vf = VC7_VFMT_R8G8_UNORM; break;
    case DXGI_FORMAT_R8G8_SNORM:           vf = VC7_VFMT_R8G8_SNORM; break;
    case DXGI_FORMAT_R8G8_UINT:            vf = VC7_VFMT_R8G8_UINT; break;
    case DXGI_FORMAT_R8G8_SINT:            vf = VC7_VFMT_R8G8_SINT; break;
    case DXGI_FORMAT_R8G8B8A8_UNORM:       vf = VC7_VFMT_R8G8B8A8_UNORM; break;
    case DXGI_FORMAT_R8G8B8A8_SNORM:       vf = VC7_VFMT_R8G8B8A8_SNORM; break;
    case DXGI_FORMAT_B8G8R8A8_UNORM:
        vf = VC7_VFMT_B8G8R8A8_UNORM;
        if (OutIsBgra) { *OutIsBgra = TRUE; }
        break;
    case DXGI_FORMAT_R8G8B8A8_UINT:        vf = VC7_VFMT_R8G8B8A8_UINT; break;
    case DXGI_FORMAT_R8G8B8A8_SINT:        vf = VC7_VFMT_R8G8B8A8_SINT; break;
    case DXGI_FORMAT_R16_FLOAT:            vf = VC7_VFMT_R16_FLOAT; break;
    case DXGI_FORMAT_R16_UNORM:            vf = VC7_VFMT_R16_UNORM; break;
    case DXGI_FORMAT_R16_SNORM:            vf = VC7_VFMT_R16_SNORM; break;
    case DXGI_FORMAT_R16_UINT:             vf = VC7_VFMT_R16_UINT; break;
    case DXGI_FORMAT_R16_SINT:             vf = VC7_VFMT_R16_SINT; break;
    case DXGI_FORMAT_R16G16_FLOAT:         vf = VC7_VFMT_R16G16_FLOAT; break;
    case DXGI_FORMAT_R16G16B16A16_FLOAT:   vf = VC7_VFMT_R16G16B16A16_FLOAT; break;
    case DXGI_FORMAT_R16G16_UNORM:         vf = VC7_VFMT_R16G16_UNORM; break;
    case DXGI_FORMAT_R16G16B16A16_UNORM:   vf = VC7_VFMT_R16G16B16A16_UNORM; break;
    case DXGI_FORMAT_R16G16_SNORM:         vf = VC7_VFMT_R16G16_SNORM; break;
    case DXGI_FORMAT_R16G16B16A16_SNORM:   vf = VC7_VFMT_R16G16B16A16_SNORM; break;
    case DXGI_FORMAT_R16G16_UINT:          vf = VC7_VFMT_R16G16_UINT; break;
    case DXGI_FORMAT_R16G16_SINT:          vf = VC7_VFMT_R16G16_SINT; break;
    case DXGI_FORMAT_R16G16B16A16_UINT:    vf = VC7_VFMT_R16G16B16A16_UINT; break;
    case DXGI_FORMAT_R16G16B16A16_SINT:    vf = VC7_VFMT_R16G16B16A16_SINT; break;
    case DXGI_FORMAT_R32_UINT:             vf = VC7_VFMT_R32_UINT; break;
    case DXGI_FORMAT_R32_SINT:             vf = VC7_VFMT_R32_SINT; break;
    case DXGI_FORMAT_R32G32_UINT:          vf = VC7_VFMT_R32G32_UINT; break;
    case DXGI_FORMAT_R32G32_SINT:          vf = VC7_VFMT_R32G32_SINT; break;
    case DXGI_FORMAT_R32G32B32_UINT:       vf = VC7_VFMT_R32G32B32_UINT; break;
    case DXGI_FORMAT_R32G32B32_SINT:       vf = VC7_VFMT_R32G32B32_SINT; break;
    case DXGI_FORMAT_R32G32B32A32_UINT:    vf = VC7_VFMT_R32G32B32A32_UINT; break;
    case DXGI_FORMAT_R32G32B32A32_SINT:    vf = VC7_VFMT_R32G32B32A32_SINT; break;
    case DXGI_FORMAT_R10G10B10A2_UNORM:    vf = VC7_VFMT_R10G10B10A2_UNORM; break;
    case DXGI_FORMAT_R10G10B10A2_UINT:     vf = VC7_VFMT_R10G10B10A2_UINT; break;
    default:
        return FALSE;
    }
    if (OutFmt) {
        *OutFmt = vf;
    }
    return TRUE;
}

extern "C" ULONG Vc7UmdDxgiToD3dddiFormat(DXGI_FORMAT Fmt)
{
    switch (Fmt) {
    case DXGI_FORMAT_B8G8R8A8_UNORM:
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
    case DXGI_FORMAT_B8G8R8A8_TYPELESS:       return (ULONG)D3DDDIFMT_A8R8G8B8;
    case DXGI_FORMAT_B8G8R8X8_UNORM:
    case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB:
    case DXGI_FORMAT_B8G8R8X8_TYPELESS:       return (ULONG)D3DDDIFMT_X8R8G8B8;
    case DXGI_FORMAT_R8G8B8A8_UNORM:
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
    case DXGI_FORMAT_R8G8B8A8_TYPELESS:       return (ULONG)D3DDDIFMT_A8B8G8R8;
    case DXGI_FORMAT_R10G10B10A2_UNORM:
    case DXGI_FORMAT_R10G10B10A2_TYPELESS:    return (ULONG)D3DDDIFMT_A2B10G10R10;
    case DXGI_FORMAT_R16G16B16A16_FLOAT:
    case DXGI_FORMAT_R16G16B16A16_TYPELESS:   return (ULONG)D3DDDIFMT_A16B16G16R16F;
    case DXGI_FORMAT_A8_UNORM:                return (ULONG)D3DDDIFMT_A8;
    case DXGI_FORMAT_R8_UNORM:                return (ULONG)D3DDDIFMT_L8;
    case DXGI_FORMAT_R8G8_UNORM:              return (ULONG)D3DDDIFMT_A8L8;
    case DXGI_FORMAT_R16_FLOAT:               return (ULONG)D3DDDIFMT_R16F;
    case DXGI_FORMAT_R32_FLOAT:               return (ULONG)D3DDDIFMT_R32F;
    case DXGI_FORMAT_D24_UNORM_S8_UINT:
    case DXGI_FORMAT_R24G8_TYPELESS:          return (ULONG)D3DDDIFMT_D24S8;
    case DXGI_FORMAT_D16_UNORM:               return (ULONG)D3DDDIFMT_D16;
    case DXGI_FORMAT_D32_FLOAT:               return (ULONG)D3DDDIFMT_D32F_LOCKABLE;
    case DXGI_FORMAT_D32_FLOAT_S8X24_UINT:
    case DXGI_FORMAT_R32G8X24_TYPELESS:       return (ULONG)D3DDDIFMT_D32F_LOCKABLE;
    case DXGI_FORMAT_B4G4R4A4_UNORM:          return (ULONG)D3DDDIFMT_A4R4G4B4;
    default:                                  return (ULONG)D3DDDIFMT_A8R8G8B8;
    }
}

extern "C" DXGI_FORMAT Vc7UmdD3dddiToDxgiFormat(ULONG D3dddiFmt)
{
    switch ((D3DDDIFORMAT)D3dddiFmt) {
    case D3DDDIFMT_A8R8G8B8:       return DXGI_FORMAT_B8G8R8A8_UNORM;
    case D3DDDIFMT_X8R8G8B8:       return DXGI_FORMAT_B8G8R8X8_UNORM;
    case D3DDDIFMT_A8B8G8R8:       return DXGI_FORMAT_R8G8B8A8_UNORM;
    case D3DDDIFMT_A2B10G10R10:    return DXGI_FORMAT_R10G10B10A2_UNORM;
    case D3DDDIFMT_A16B16G16R16F:  return DXGI_FORMAT_R16G16B16A16_FLOAT;
    case D3DDDIFMT_A8:             return DXGI_FORMAT_A8_UNORM;
    case D3DDDIFMT_L8:             return DXGI_FORMAT_R8_UNORM;
    case D3DDDIFMT_A8L8:           return DXGI_FORMAT_R8G8_UNORM;
    case D3DDDIFMT_R16F:           return DXGI_FORMAT_R16_FLOAT;
    case D3DDDIFMT_R32F:           return DXGI_FORMAT_R32_FLOAT;
    case D3DDDIFMT_D24S8:          return DXGI_FORMAT_D24_UNORM_S8_UINT;
    case D3DDDIFMT_D16:            return DXGI_FORMAT_D16_UNORM;
    case D3DDDIFMT_D32F_LOCKABLE:  return DXGI_FORMAT_D32_FLOAT;
    default:                       return DXGI_FORMAT_B8G8R8A8_UNORM;
    }
}

/* =========================================================================
 * Format Support, MSAA & Counter Queries
 * ========================================================================= */

extern "C" VOID APIENTRY Vc7CheckFormatSupport(
    D3D10DDI_HDEVICE hDevice, DXGI_FORMAT Format, _Out_ UINT *pFormatCaps)
{
    (void)hDevice;
    if (!pFormatCaps) {
        return;
    }

    const UINT kFullRtBlend =
        D3D10_DDI_FORMAT_SUPPORT_SHADER_SAMPLE |
        D3D10_DDI_FORMAT_SUPPORT_RENDERTARGET |
        D3D10_DDI_FORMAT_SUPPORT_BLENDABLE |
        D3D10_DDI_FORMAT_SUPPORT_MULTISAMPLE_RENDERTARGET |
        D3D10_DDI_FORMAT_SUPPORT_MULTISAMPLE_LOAD;
    const UINT kFloat32Rt =
        D3D10_DDI_FORMAT_SUPPORT_SHADER_SAMPLE |
        D3D10_DDI_FORMAT_SUPPORT_RENDERTARGET |
        D3D10_DDI_FORMAT_SUPPORT_MULTISAMPLE_RENDERTARGET |
        D3D10_DDI_FORMAT_SUPPORT_MULTISAMPLE_LOAD;
    const UINT kIntRt =
        D3D10_DDI_FORMAT_SUPPORT_RENDERTARGET |
        D3D10_DDI_FORMAT_SUPPORT_MULTISAMPLE_RENDERTARGET |
        D3D10_DDI_FORMAT_SUPPORT_MULTISAMPLE_LOAD;

    UINT caps = 0u;
    switch (Format) {
    /* Full 2D + Cube + Mip + RenderTarget + Blendable + 4x MSAA + VB/Buffer */
    case DXGI_FORMAT_B8G8R8A8_UNORM:
    case DXGI_FORMAT_R8G8B8A8_UNORM:
    case DXGI_FORMAT_R16G16B16A16_FLOAT:
    case DXGI_FORMAT_R10G10B10A2_UNORM:
        caps = kFullRtBlend |
               D3D11_1DDI_FORMAT_SUPPORT_VERTEX_BUFFER |
               D3D11_1DDI_FORMAT_SUPPORT_BUFFER;
        break;

    /* sRGB / X8 formats (never typed BUFFER or VERTEX_BUFFER) */
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
    case DXGI_FORMAT_B8G8R8X8_UNORM:
    case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB:
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
        caps = kFullRtBlend;
        break;

    /* Mandatory FL 10_1 UNORM / SNORM / FP16 blendable + 4x MSAA + VB/Buffer formats */
    case DXGI_FORMAT_R8_UNORM:
    case DXGI_FORMAT_R8_SNORM:
    case DXGI_FORMAT_R8G8_UNORM:
    case DXGI_FORMAT_R8G8_SNORM:
    case DXGI_FORMAT_R8G8B8A8_SNORM:
    case DXGI_FORMAT_R16_FLOAT:
    case DXGI_FORMAT_R16_UNORM:
    case DXGI_FORMAT_R16_SNORM:
    case DXGI_FORMAT_R16G16_FLOAT:
    case DXGI_FORMAT_R16G16_UNORM:
    case DXGI_FORMAT_R16G16_SNORM:
    case DXGI_FORMAT_R16G16B16A16_UNORM:
    case DXGI_FORMAT_R16G16B16A16_SNORM:
        caps = kFullRtBlend |
               D3D11_1DDI_FORMAT_SUPPORT_VERTEX_BUFFER |
               D3D11_1DDI_FORMAT_SUPPORT_BUFFER;
        break;

    /* Packed HDR float RT (no VB) */
    case DXGI_FORMAT_R11G11B10_FLOAT:
        caps = kFullRtBlend |
               D3D11_1DDI_FORMAT_SUPPORT_BUFFER;
        break;

    /* 16-bit packed color & Direct2D/XAML A8 alpha-mask RTs (no VB/Buffer) */
    case DXGI_FORMAT_B5G6R5_UNORM:
    case DXGI_FORMAT_B5G5R5A1_UNORM:
    case DXGI_FORMAT_B4G4R4A4_UNORM:
    case DXGI_FORMAT_A8_UNORM:
        caps = kFullRtBlend;
        break;

    /* Sampled-only compressed and shared-exp formats */
    case DXGI_FORMAT_BC1_UNORM:
    case DXGI_FORMAT_BC1_UNORM_SRGB:
    case DXGI_FORMAT_BC2_UNORM:
    case DXGI_FORMAT_BC2_UNORM_SRGB:
    case DXGI_FORMAT_BC3_UNORM:
    case DXGI_FORMAT_BC3_UNORM_SRGB:
    case DXGI_FORMAT_BC4_UNORM:
    case DXGI_FORMAT_BC4_SNORM:
    case DXGI_FORMAT_BC5_UNORM:
    case DXGI_FORMAT_BC5_SNORM:
    case DXGI_FORMAT_R9G9B9E5_SHAREDEXP:
        caps = D3D10_DDI_FORMAT_SUPPORT_SHADER_SAMPLE;
        break;

    /* Float32 RT + Sampled + 4x MSAA (non-blendable) */
    case DXGI_FORMAT_R32_FLOAT:
    case DXGI_FORMAT_R32G32_FLOAT:
    case DXGI_FORMAT_R32G32B32A32_FLOAT:
        caps = kFloat32Rt |
               D3D11_1DDI_FORMAT_SUPPORT_VERTEX_BUFFER |
               D3D11_1DDI_FORMAT_SUPPORT_BUFFER;
        break;

    /* Integer RTs (STRICTLY NO SHADER_SAMPLE and NO BLENDABLE in D3D10/11!) */
    case DXGI_FORMAT_R32_UINT:
    case DXGI_FORMAT_R32_SINT:
    case DXGI_FORMAT_R32G32_UINT:
    case DXGI_FORMAT_R32G32_SINT:
    case DXGI_FORMAT_R32G32B32A32_UINT:
    case DXGI_FORMAT_R32G32B32A32_SINT:
    case DXGI_FORMAT_R8_UINT:
    case DXGI_FORMAT_R8_SINT:
    case DXGI_FORMAT_R8G8_UINT:
    case DXGI_FORMAT_R8G8_SINT:
    case DXGI_FORMAT_R8G8B8A8_UINT:
    case DXGI_FORMAT_R8G8B8A8_SINT:
    case DXGI_FORMAT_R16_UINT:
    case DXGI_FORMAT_R16_SINT:
    case DXGI_FORMAT_R16G16_UINT:
    case DXGI_FORMAT_R16G16_SINT:
    case DXGI_FORMAT_R16G16B16A16_UINT:
    case DXGI_FORMAT_R16G16B16A16_SINT:
    case DXGI_FORMAT_R10G10B10A2_UINT:
        caps = kIntRt |
               D3D11_1DDI_FORMAT_SUPPORT_VERTEX_BUFFER |
               D3D11_1DDI_FORMAT_SUPPORT_BUFFER;
        break;

    /* Depth SRV views (sampleable + ld2dms) */
    case DXGI_FORMAT_R24_UNORM_X8_TYPELESS:
    case DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS:
        caps = D3D10_DDI_FORMAT_SUPPORT_SHADER_SAMPLE |
               D3D10_DDI_FORMAT_SUPPORT_MULTISAMPLE_LOAD;
        break;

    /* Stencil SRV views (integer: ld2dms only, NO SHADER_SAMPLE) */
    case DXGI_FORMAT_X24_TYPELESS_G8_UINT:
    case DXGI_FORMAT_X32_TYPELESS_G8X24_UINT:
        caps = D3D10_DDI_FORMAT_SUPPORT_MULTISAMPLE_LOAD;
        break;

    /* Depth/Stencil concrete formats: MUST advertise MULTISAMPLE_RENDERTARGET
     * to match CheckMultisampleQualityLevels(fmt, 4) == 1 in d3d11.dll! */
    case DXGI_FORMAT_D24_UNORM_S8_UINT:
    case DXGI_FORMAT_D16_UNORM:
    case DXGI_FORMAT_D32_FLOAT:
    case DXGI_FORMAT_D32_FLOAT_S8X24_UINT:
        caps = D3D10_DDI_FORMAT_SUPPORT_MULTISAMPLE_RENDERTARGET;
        break;

    /* Typeless parents: MUST return 0 in CheckFormatSupport */
    case DXGI_FORMAT_R24G8_TYPELESS:
    case DXGI_FORMAT_R16_TYPELESS:
    case DXGI_FORMAT_R32_TYPELESS:
    case DXGI_FORMAT_R32G8X24_TYPELESS:
        caps = 0u;
        break;

    /* Vertex / Buffer-only 96-bit formats */
    case DXGI_FORMAT_R32G32B32_FLOAT:
    case DXGI_FORMAT_R32G32B32_UINT:
    case DXGI_FORMAT_R32G32B32_SINT:
        caps = D3D11_1DDI_FORMAT_SUPPORT_VERTEX_BUFFER |
               D3D11_1DDI_FORMAT_SUPPORT_BUFFER;
        break;

    case DXGI_FORMAT_R10G10B10_XR_BIAS_A2_UNORM:
        caps = D3D10_DDI_FORMAT_SUPPORT_NOT_SUPPORTED;
        break;

    default:
        caps = 0u;
        break;
    }

    *pFormatCaps = caps;
}

extern "C" VOID APIENTRY Vc7CheckMultisampleQualityLevels(
    D3D10DDI_HDEVICE hDevice, DXGI_FORMAT Format, UINT SampleCount, UINT Flags,
    _Out_ UINT *pNumQualityLevels)
{
    (void)hDevice;
    if (!pNumQualityLevels) {
        return;
    }
    if (Flags != 0u) {
        *pNumQualityLevels = 0u;
        return;
    }
    if (Format == DXGI_FORMAT_R10G10B10_XR_BIAS_A2_UNORM) {
        *pNumQualityLevels = 0u;
        return;
    }
    if (SampleCount == 1u) {
        *pNumQualityLevels = 1u;
        return;
    }
    if (SampleCount != 4u) {
        *pNumQualityLevels = 0u;
        return;
    }
    /* V3D 7.1 native 4x MSAA supported on all FL 10_1 color & depth/stencil formats */
    switch (Format) {
    case DXGI_FORMAT_B8G8R8A8_UNORM:
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
    case DXGI_FORMAT_B8G8R8A8_TYPELESS:
    case DXGI_FORMAT_B8G8R8X8_UNORM:
    case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB:
    case DXGI_FORMAT_B8G8R8X8_TYPELESS:
    case DXGI_FORMAT_R8G8B8A8_UNORM:
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
    case DXGI_FORMAT_R8G8B8A8_SNORM:
    case DXGI_FORMAT_R8G8B8A8_TYPELESS:
    case DXGI_FORMAT_R8G8B8A8_UINT:
    case DXGI_FORMAT_R8G8B8A8_SINT:
    case DXGI_FORMAT_R10G10B10A2_UNORM:
    case DXGI_FORMAT_R10G10B10A2_UINT:
    case DXGI_FORMAT_R10G10B10A2_TYPELESS:
    case DXGI_FORMAT_R11G11B10_FLOAT:
    case DXGI_FORMAT_B5G6R5_UNORM:
    case DXGI_FORMAT_B5G5R5A1_UNORM:
    case DXGI_FORMAT_B4G4R4A4_UNORM:
    case DXGI_FORMAT_R8_UNORM:
    case DXGI_FORMAT_R8_SNORM:
    case DXGI_FORMAT_R8_UINT:
    case DXGI_FORMAT_R8_SINT:
    case DXGI_FORMAT_R8_TYPELESS:
    case DXGI_FORMAT_A8_UNORM:
    case DXGI_FORMAT_R8G8_UNORM:
    case DXGI_FORMAT_R8G8_SNORM:
    case DXGI_FORMAT_R8G8_UINT:
    case DXGI_FORMAT_R8G8_SINT:
    case DXGI_FORMAT_R8G8_TYPELESS:
    case DXGI_FORMAT_R16_FLOAT:
    case DXGI_FORMAT_R16_UNORM:
    case DXGI_FORMAT_R16_SNORM:
    case DXGI_FORMAT_R16_UINT:
    case DXGI_FORMAT_R16_SINT:
    case DXGI_FORMAT_R16_TYPELESS:
    case DXGI_FORMAT_R16G16_FLOAT:
    case DXGI_FORMAT_R16G16_UNORM:
    case DXGI_FORMAT_R16G16_SNORM:
    case DXGI_FORMAT_R16G16_UINT:
    case DXGI_FORMAT_R16G16_SINT:
    case DXGI_FORMAT_R16G16_TYPELESS:
    case DXGI_FORMAT_R16G16B16A16_FLOAT:
    case DXGI_FORMAT_R16G16B16A16_UNORM:
    case DXGI_FORMAT_R16G16B16A16_SNORM:
    case DXGI_FORMAT_R16G16B16A16_UINT:
    case DXGI_FORMAT_R16G16B16A16_SINT:
    case DXGI_FORMAT_R16G16B16A16_TYPELESS:
    case DXGI_FORMAT_R32_FLOAT:
    case DXGI_FORMAT_R32_UINT:
    case DXGI_FORMAT_R32_SINT:
    case DXGI_FORMAT_R32_TYPELESS:
    case DXGI_FORMAT_R32G32_FLOAT:
    case DXGI_FORMAT_R32G32_UINT:
    case DXGI_FORMAT_R32G32_SINT:
    case DXGI_FORMAT_R32G32_TYPELESS:
    case DXGI_FORMAT_R32G32B32A32_FLOAT:
    case DXGI_FORMAT_R32G32B32A32_UINT:
    case DXGI_FORMAT_R32G32B32A32_SINT:
    case DXGI_FORMAT_R32G32B32A32_TYPELESS:
    case DXGI_FORMAT_D16_UNORM:
    case DXGI_FORMAT_D24_UNORM_S8_UINT:
    case DXGI_FORMAT_R24G8_TYPELESS:
    case DXGI_FORMAT_D32_FLOAT:
    case DXGI_FORMAT_D32_FLOAT_S8X24_UINT:
    case DXGI_FORMAT_R32G8X24_TYPELESS:
        *pNumQualityLevels = 1u;
        break;
    default:
        *pNumQualityLevels = 0u;
        break;
    }
}

extern "C" VOID APIENTRY Vc7CheckMultisampleQualityLevels10(
    D3D10DDI_HDEVICE hDevice, DXGI_FORMAT Format, UINT SampleCount,
    _Out_ UINT *pNumQualityLevels)
{
    Vc7CheckMultisampleQualityLevels(hDevice, Format, SampleCount, 0u, pNumQualityLevels);
}

extern "C" VOID APIENTRY Vc7CheckCounterInfo(
    D3D10DDI_HDEVICE hDevice, _Out_ D3D10DDI_COUNTER_INFO *pCounterInfo)
{
    (void)hDevice;
    if (pCounterInfo) {
        memset(pCounterInfo, 0, sizeof(*pCounterInfo));
    }
}

extern "C" VOID APIENTRY Vc7CheckCounter(
    D3D10DDI_HDEVICE hDevice, D3D10DDI_QUERY Query,
    _Out_ D3D10DDI_COUNTER_TYPE *pCounterType, _Out_ UINT *pActiveCounters,
    _Out_writes_to_opt_(*pNameLength, *pNameLength) LPSTR pName, _Inout_opt_ UINT *pNameLength,
    _Out_writes_to_opt_(*pUnitsLength, *pUnitsLength) LPSTR pUnits, _Inout_opt_ UINT *pUnitsLength,
    _Out_writes_to_opt_(*pDescriptionLength, *pDescriptionLength) LPSTR pDescription,
    _Inout_opt_ UINT *pDescriptionLength)
{
    (void)hDevice;
    (void)Query;
    if (pCounterType) { *pCounterType = (D3D10DDI_COUNTER_TYPE)0; }
    if (pActiveCounters) { *pActiveCounters = 0u; }
    if (pName && pNameLength && *pNameLength > 0u) { pName[0] = '\0'; }
    if (pNameLength) { *pNameLength = 0u; }
    if (pUnits && pUnitsLength && *pUnitsLength > 0u) { pUnits[0] = '\0'; }
    if (pUnitsLength) { *pUnitsLength = 0u; }
    if (pDescription && pDescriptionLength && *pDescriptionLength > 0u) { pDescription[0] = '\0'; }
    if (pDescriptionLength) { *pDescriptionLength = 0u; }
}

/* =========================================================================
 * Resource Lifecycle: CreateResource / OpenResource / DestroyResource
 * ========================================================================= */

extern "C" SIZE_T APIENTRY Vc7CalcPrivateResourceSize11(
    D3D10DDI_HDEVICE hDevice, _In_ CONST D3D11DDIARG_CREATERESOURCE *pCreateResource)
{
    (void)hDevice;
    (void)pCreateResource;
    return sizeof(VC7_UMD_RESOURCE);
}

extern "C" VOID APIENTRY Vc7CreateResource11(
    D3D10DDI_HDEVICE hDevice, _In_ CONST D3D11DDIARG_CREATERESOURCE *pCreateResource,
    D3D10DDI_HRESOURCE hResource, D3D10DDI_HRTRESOURCE hRTResource)
{
    VC7_UMD_DEVICE *dev = (VC7_UMD_DEVICE *)hDevice.pDrvPrivate;
    if (!pCreateResource) {
        Vc7UmdSetError(dev, E_INVALIDARG);
        return;
    }
    CreateResourceCommon(
        dev,
        pCreateResource->pMipInfoList,
        pCreateResource->pInitialDataUP,
        pCreateResource->ResourceDimension,
        pCreateResource->Usage,
        pCreateResource->BindFlags,
        pCreateResource->MapFlags,
        pCreateResource->MiscFlags,
        pCreateResource->Format,
        pCreateResource->MipLevels,
        pCreateResource->ArraySize,
        pCreateResource->SampleDesc.Count,
        pCreateResource->pPrimaryDesc,
        pCreateResource->ByteStride,
        hResource,
        hRTResource);
}

extern "C" SIZE_T APIENTRY Vc7CalcPrivateResourceSize10(
    D3D10DDI_HDEVICE hDevice, _In_ CONST D3D10DDIARG_CREATERESOURCE *pCreateResource)
{
    (void)hDevice;
    (void)pCreateResource;
    return sizeof(VC7_UMD_RESOURCE);
}

extern "C" VOID APIENTRY Vc7CreateResource10(
    D3D10DDI_HDEVICE hDevice, _In_ CONST D3D10DDIARG_CREATERESOURCE *pCreateResource,
    D3D10DDI_HRESOURCE hResource, D3D10DDI_HRTRESOURCE hRTResource)
{
    VC7_UMD_DEVICE *dev = (VC7_UMD_DEVICE *)hDevice.pDrvPrivate;
    if (!pCreateResource) {
        Vc7UmdSetError(dev, E_INVALIDARG);
        return;
    }
    CreateResourceCommon(
        dev,
        pCreateResource->pMipInfoList,
        pCreateResource->pInitialDataUP,
        pCreateResource->ResourceDimension,
        pCreateResource->Usage,
        pCreateResource->BindFlags,
        pCreateResource->MapFlags,
        pCreateResource->MiscFlags,
        pCreateResource->Format,
        pCreateResource->MipLevels,
        pCreateResource->ArraySize,
        pCreateResource->SampleDesc.Count,
        pCreateResource->pPrimaryDesc,
        0u,
        hResource,
        hRTResource);
}

extern "C" SIZE_T APIENTRY Vc7CalcPrivateOpenedResourceSize(
    D3D10DDI_HDEVICE hDevice, _In_ CONST D3D10DDIARG_OPENRESOURCE *pOpenResource)
{
    (void)hDevice;
    (void)pOpenResource;
    return sizeof(VC7_UMD_RESOURCE);
}

extern "C" VOID APIENTRY Vc7OpenResource(
    D3D10DDI_HDEVICE hDevice, _In_ CONST D3D10DDIARG_OPENRESOURCE *pOpenResource,
    D3D10DDI_HRESOURCE hResource, D3D10DDI_HRTRESOURCE hRTResource)
{
    VC7_UMD_DEVICE *dev = (VC7_UMD_DEVICE *)hDevice.pDrvPrivate;
    VC7_UMD_RESOURCE *res = (VC7_UMD_RESOURCE *)hResource.pDrvPrivate;
    if (!dev || dev->Magic != VC7_UMD_DEVICE_MAGIC || !res ||
        !pOpenResource || pOpenResource->NumAllocations == 0u ||
        !pOpenResource->pOpenAllocationInfo2) {
        Vc7UmdSetError(dev, E_INVALIDARG);
        return;
    }

    D3DDDI_OPENALLOCATIONINFO2 *oa = &pOpenResource->pOpenAllocationInfo2[0];
    if (!oa->hAllocation) {
        Vc7UmdSetError(dev, E_INVALIDARG);
        return;
    }

    /* Locate frozen VC7_ALLOC_PRIV (prefer per-allocation private data, fallback resource data) */
    const VOID *rawPriv = NULL;
    UINT rawPrivSize = 0u;
    if (oa->pPrivateDriverData && oa->PrivateDriverDataSize >= VC7_ALLOC_PRIV_V1_SIZE) {
        rawPriv     = oa->pPrivateDriverData;
        rawPrivSize = oa->PrivateDriverDataSize;
    } else if (pOpenResource->pPrivateDriverData &&
               pOpenResource->PrivateDriverDataSize >= VC7_ALLOC_PRIV_V1_SIZE) {
        rawPriv     = pOpenResource->pPrivateDriverData;
        rawPrivSize = pOpenResource->PrivateDriverDataSize;
    } else {
        Vc7UmdSetError(dev, E_INVALIDARG);
        return;
    }

    VC7_ALLOC_PRIV priv;
    memset(&priv, 0, sizeof(priv));
    SIZE_T copyBytes = (rawPrivSize < sizeof(priv)) ? rawPrivSize : sizeof(priv);
    memcpy(&priv, rawPriv, copyBytes);
    if (priv.Magic != VC7_ALLOC_PRIV_MAGIC ||
        (priv.Version != VC7_ALLOC_PRIV_VERSION_1 && priv.Version != VC7_ALLOC_PRIV_VERSION_2)) {
        Vc7UmdSetError(dev, E_INVALIDARG);
        return;
    }

    BOOL isV2 = (priv.Version == VC7_ALLOC_PRIV_VERSION_2 && rawPrivSize >= sizeof(VC7_ALLOC_PRIV));

    memset(res, 0, sizeof(*res));
    res->Magic         = VC7_UMD_RESOURCE_MAGIC;
    res->hRTResource   = hRTResource;
    res->hKMResource   = pOpenResource->hKMResource.handle;
    res->AllocPriv     = priv;
    res->IsShared      = TRUE;
    res->IsOpened      = TRUE;
    res->IsPrimary     = ((priv.Flags & VC7_ALLOC_FLAG_PRIMARY) != 0u) ? TRUE : FALSE;
    res->IsCube        = ((priv.Flags & VC7_ALLOC_FLAG_CUBEMAP) != 0u) ? TRUE : FALSE;
    res->IsLinear      = (priv.Layout == 0u) ? TRUE : FALSE;
    res->Usage         = D3D10_DDI_USAGE_DEFAULT;
    res->MiscFlags     = D3D10_DDI_RESOURCE_MISC_SHARED;
    res->VidPnSourceId = priv.VidPnSourceId;

    if (priv.Flags & VC7_ALLOC_FLAG_RENDER_TARGET) { res->BindFlags |= D3D10_DDI_BIND_RENDER_TARGET; }
    if (priv.Flags & VC7_ALLOC_FLAG_DEPTH_STENCIL) { res->BindFlags |= D3D10_DDI_BIND_DEPTH_STENCIL; }
    if (priv.Flags & VC7_ALLOC_FLAG_SHADER_RESOURCE) { res->BindFlags |= D3D10_DDI_BIND_SHADER_RESOURCE; }
    if (res->IsPrimary) { res->BindFlags |= D3D10_DDI_BIND_PRESENT | D3D10_DDI_BIND_RENDER_TARGET; }

    res->Width     = (priv.Width > 0u) ? priv.Width : 1u;
    res->Height    = (priv.Height > 0u) ? priv.Height : 1u;
    res->Depth     = 1u;
    res->MipLevels   = (isV2 && priv.MipLevels > 0u) ? priv.MipLevels : 1u;
    res->ArraySize   = (isV2 && priv.ArraySize > 0u) ? priv.ArraySize : (res->IsCube ? 6u : 1u);
    res->SampleCount = 1u;
    res->Dimension   = res->IsCube ? D3D10DDIRESOURCE_TEXTURECUBE : D3D10DDIRESOURCE_TEXTURE2D;

    if (isV2 && priv.DxgiFormat != 0u) {
        res->DxgiFormat = (DXGI_FORMAT)priv.DxgiFormat;
    } else {
        res->DxgiFormat = Vc7UmdD3dddiToDxgiFormat(priv.Format);
    }

    res->InternalFormat = Vc7UmdDxgiToPixelFormat(res->DxgiFormat, res->BindFlags, &res->BcFormat);
    if (res->InternalFormat == VC7_FMT_UNKNOWN) {
        res->InternalFormat = VC7_FMT_B8G8R8A8_UNORM;
    }

    if (!res->IsLinear) {
        if (!Vc7V3dComputeImageLayout3DMsaa(
                res->Width, res->Height, 1u, res->MipLevels,
                res->ArraySize, res->IsCube ? true : false,
                false, 1u,
                res->InternalFormat, true, &res->Layout)) {
            Vc7UmdSetError(dev, E_FAIL);
            return;
        }
        res->RowPitch   = res->Layout.Slices[0].Stride;
        res->DepthPitch = res->Layout.LayerStrideBytes;
        res->SizeBytes  = (UINT64)res->Layout.TotalBytes;
    } else {
        res->RowPitch   = priv.PitchBytes;
        res->DepthPitch = (isV2 && priv.LayerStrideBytes > 0u)
            ? priv.LayerStrideBytes
            : (priv.PitchBytes * res->Height);
        res->SizeBytes  = priv.SizeBytes;
    }

    UINT64 alignedBytes = AlignUp64((priv.SizeBytes > 0ull) ? priv.SizeBytes : res->SizeBytes, 4096ull);
    HRESULT hr = MakeResidentAndMapBo(dev, oa->hAllocation, alignedBytes, (VC7_ALLOC_TIER)priv.Tier, &res->Bo);
    if (FAILED(hr)) {
        /* Unmap/evict partial residency without deallocating caller's runtime opened allocation handle */
        if (res->Bo.Mapped && res->Bo.GpuVa && dev->KTCallbacks.pfnFreeGpuVirtualAddressCb) {
            D3DDDICB_FREEGPUVIRTUALADDRESS fg;
            memset(&fg, 0, sizeof(fg));
            fg.BaseAddress = res->Bo.GpuVa;
            fg.Size        = res->Bo.SizeBytes;
            (void)dev->KTCallbacks.pfnFreeGpuVirtualAddressCb(dev->hRTDevice.handle, &fg);
        }
        if (res->Bo.Resident && res->Bo.hAllocation && dev->KTCallbacks.pfnEvictCb) {
            D3DDDICB_EVICT ev;
            memset(&ev, 0, sizeof(ev));
            ev.NumAllocations = 1;
            ev.AllocationList = &res->Bo.hAllocation;
            (void)dev->KTCallbacks.pfnEvictCb(dev->hRTDevice.handle, &ev);
        }
        memset(&res->Bo, 0, sizeof(res->Bo));
        res->Magic = 0u;
        Vc7UmdSetError(dev, hr);
        return;
    }

    oa->GpuVirtualAddress = res->Bo.GpuVa;
    res->ActiveGpuVa      = res->Bo.GpuVa;
}

extern "C" VOID APIENTRY Vc7DestroyResource(D3D10DDI_HDEVICE hDevice, D3D10DDI_HRESOURCE hResource)
{
    VC7_UMD_DEVICE *dev = (VC7_UMD_DEVICE *)hDevice.pDrvPrivate;
    VC7_UMD_RESOURCE *res = (VC7_UMD_RESOURCE *)hResource.pDrvPrivate;
    if (!dev || dev->Magic != VC7_UMD_DEVICE_MAGIC || !res ||
        res->Magic != VC7_UMD_RESOURCE_MAGIC) {
        return;
    }

    Vc7UmdForgetPendingClear(dev, res);
    Vc7UmdEndPassIfReferencing(dev, res);
    Vc7UmdUntrackArenaRenamed(dev, res);

    for (UINT s = 0u; s < VC7_UMD_MAX_VB_SLOTS; ++s) {
        if (dev->State.VertexBuffers[s] == res) {
            dev->State.VertexBuffers[s] = NULL;
            dev->DirtyFlags |= VC7_DIRTY_VB;
        }
    }
    if (dev->State.IndexBuffer == res) {
        dev->State.IndexBuffer = NULL;
        dev->DirtyFlags |= VC7_DIRTY_IB;
    }
    {
        VC7_UMD_STAGE_BINDINGS *stages[4] = {
            &dev->State.VsStage, &dev->State.PsStage,
            &dev->State.CsStage, &dev->State.GsStage
        };
        for (UINT st = 0u; st < 4u; ++st) {
            for (UINT c = 0u; c < VC7_UMD_MAX_CB_SLOTS; ++c) {
                if (stages[st]->Cb[c] == res) {
                    stages[st]->Cb[c] = NULL;
                    dev->DirtyFlags |= VC7_DIRTY_CB;
                }
            }
        }
    }

    if (res->CbShadow) {
        HeapFree(GetProcessHeap(), 0, res->CbShadow);
        res->CbShadow = NULL;
    }

    /* Wait for any pending GPU work referencing this resource before unmapping/deallocating */
    UINT64 waitFence = (res->LastWriteFence > res->LastReadFence)
        ? res->LastWriteFence : res->LastReadFence;
    if (waitFence > 0ull) {
        (void)Vc7UmdWaitFenceValue(dev, waitFence);
    }

    DestroyResourceAllocation(dev, res);
    res->Magic = 0u;
}

extern "C" VOID APIENTRY Vc7SetResourceMinLod(
    D3D10DDI_HDEVICE hDevice, D3D10DDI_HRESOURCE hResource, FLOAT MinLod)
{
    (void)hDevice;
    VC7_UMD_RESOURCE *res = (VC7_UMD_RESOURCE *)hResource.pDrvPrivate;
    if (res && res->Magic == VC7_UMD_RESOURCE_MAGIC) {
        res->MinLod = MinLod;
    }
}

/* =========================================================================
 * ResourceMap / ResourceUnmap & Zero-Syscall DYNAMIC DISCARD Fast Path
 * ========================================================================= */

static void MarkDynamicBufferDirty(VC7_UMD_DEVICE *Dev, const VC7_UMD_RESOURCE *Res)
{
    if (Res->BindFlags & D3D10_DDI_BIND_CONSTANT_BUFFER) {
        Dev->DirtyFlags |= VC7_DIRTY_CB;
    }
    if (Res->BindFlags & D3D10_DDI_BIND_VERTEX_BUFFER) {
        Dev->DirtyFlags |= VC7_DIRTY_VB;
    }
    if (Res->BindFlags & D3D10_DDI_BIND_INDEX_BUFFER) {
        Dev->DirtyFlags |= VC7_DIRTY_IB;
    }
}

static BOOL IsArenaDynamicBuffer(const VC7_UMD_RESOURCE *Res)
{
    BOOL isBuffer = (Res->Dimension == D3D10DDIRESOURCE_BUFFER ||
                     Res->Dimension == D3D11DDIRESOURCE_BUFFEREX);
    if (!isBuffer || Res->Usage != D3D10_DDI_USAGE_DYNAMIC || Res->SizeBytes == 0ull) {
        return FALSE;
    }
    if ((Res->BindFlags & D3D10_DDI_BIND_CONSTANT_BUFFER) != 0u) {
        return (Res->SizeBytes <= (UINT64)VC7_UMD_DYNAMIC_DISCARD_MAX) ? TRUE : FALSE;
    }
    return (Res->SizeBytes <= (UINT64)VC7_UMD_DYN_ARENA_NON_CB_MAX) ? TRUE : FALSE;
}

static BOOL IsStreamingBoRingBuffer(const VC7_UMD_RESOURCE *Res)
{
    BOOL isBuffer = (Res->Dimension == D3D10DDIRESOURCE_BUFFER ||
                     Res->Dimension == D3D11DDIRESOURCE_BUFFEREX);
    return (isBuffer &&
            Res->Usage == D3D10_DDI_USAGE_DYNAMIC &&
            (Res->BindFlags & D3D10_DDI_BIND_CONSTANT_BUFFER) == 0u &&
            Res->SizeBytes > (UINT64)VC7_UMD_DYN_ARENA_NON_CB_MAX)
               ? TRUE
               : FALSE;
}

extern "C" VOID APIENTRY Vc7DynamicBufferMapDiscard(
    D3D10DDI_HDEVICE hDevice, D3D10DDI_HRESOURCE hResource, UINT SubResource,
    D3D10_DDI_MAP MapType, UINT MapFlags, _Out_ D3D10DDI_MAPPED_SUBRESOURCE *pMappedSubResource)
{
    (void)SubResource;
    VC7_UMD_DEVICE *dev = (VC7_UMD_DEVICE *)hDevice.pDrvPrivate;
    VC7_UMD_RESOURCE *res = (VC7_UMD_RESOURCE *)hResource.pDrvPrivate;
    if (!dev || dev->Magic != VC7_UMD_DEVICE_MAGIC || !res ||
        res->Magic != VC7_UMD_RESOURCE_MAGIC || !pMappedSubResource) {
        Vc7UmdSetError(dev, E_INVALIDARG);
        return;
    }

    /* 1. Zero-syscall, zero-WC-read cached CbShadow + WC Arena path for CBs (<= 64 KB) & small dynamic buffers (<= 16 KB).
     *    Flush any prior dirty CbShadow slice first, then defer the new slice's WC copy until FlushCommandStream
     *    (or the next MapDiscard) so 1,000+ MapNoOverwrite updates in one frame perform only 1 WC memcpy! */
    if (IsArenaDynamicBuffer(res) && dev->RingInitialized) {
        UINT32 sz = (UINT32)res->SizeBytes;
        Vc7UmdFlushRenamedBufferShadow(res);
        if (!res->CbShadow) {
            res->CbShadow = (UINT8 *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sz);
        }
        UINT32 newGpuVa = 0u;
        UINT8 *arenaPtr = Vc7UmdArenaAlloc(dev, sz, 64u, &newGpuVa);
        if (arenaPtr) {
            res->ActiveGpuVa        = (D3DGPU_VIRTUAL_ADDRESS)newGpuVa;
            res->ActiveCpuPtr       = arenaPtr;
            res->ActiveAllocBytes   = sz;
            res->CbShadowValidBytes = sz;
            res->ActiveRingSlot     = dev->CurRingSlot;
            res->ArenaRenamed      = TRUE;
            Vc7UmdTrackArenaRenamed(dev, res, dev->CurRingSlot);
            res->MapWasWrite       = TRUE;
            res->MappedViaCbShadow = FALSE;
            res->ShadowNeedsFlush  = (res->CbShadow != NULL) ? TRUE : FALSE;
            res->MapRefCount++;

            pMappedSubResource->pData      = res->CbShadow ? (VOID *)res->CbShadow : (VOID *)arenaPtr;
            pMappedSubResource->RowPitch   = (UINT)sz;
            pMappedSubResource->DepthPitch = (UINT)sz;

            MarkDynamicBufferDirty(dev, res);
            return;
        }
    }

    /* 2. Zero-copy persistent 4-slot BO ring for > 16 KB streaming DYNAMIC VB/IBs (ANGLE & Skia GaneshGL):
     *    Eliminates cross-frame MapNoOverwrite WC memcpy stalls completely! */
    if (IsStreamingBoRingBuffer(res) && dev->RingInitialized) {
        BOOL doNotWait = ((MapFlags & D3D10_DDI_MAP_FLAG_DONOTWAIT) != 0u);
        Vc7UmdUntrackArenaRenamed(dev, res);
        res->ArenaRenamed      = FALSE;
        res->MappedViaCbShadow = FALSE;

        UINT64 busyFence = (res->LastWriteFence > res->LastReadFence)
            ? res->LastWriteFence : res->LastReadFence;
        UINT64 doneFence = dev->pFenceCpuVa ? *(volatile UINT64 *)dev->pFenceCpuVa : 0ull;

        if (busyFence > 0ull && doneFence < busyFence) {
            if (res->DynBoCount == 0u) {
                res->DynBoRing[0]  = res->Bo;
                res->DynBoFence[0] = busyFence;
                res->DynBoCount    = 1u;
                res->DynBoCurIdx   = 0u;
            } else {
                res->DynBoRing[res->DynBoCurIdx]  = res->Bo;
                res->DynBoFence[res->DynBoCurIdx] = busyFence;
            }

            INT32 freeSlot = -1;
            for (UINT32 step = 1u; step < res->DynBoCount; ++step) {
                UINT32 cand = (res->DynBoCurIdx + step) % res->DynBoCount;
                if (res->DynBoFence[cand] <= doneFence) {
                    freeSlot = (INT32)cand;
                    break;
                }
            }

            if (freeSlot < 0 && res->DynBoCount < VC7_UMD_DYN_BO_RING) {
                UINT32 newIdx = res->DynBoCount;
                UINT64 alignedBytes = AlignUp64(res->SizeBytes, 4096ull);
                if (SUCCEEDED(Vc7UmdBoCreate(dev, alignedBytes, res->Bo.Tier, 0u, TRUE, FALSE, &res->DynBoRing[newIdx]))) {
                    res->DynBoFence[newIdx] = 0ull;
                    res->DynBoCount++;
                    freeSlot = (INT32)newIdx;
                }
            }

            if (freeSlot < 0) {
                /* All 4 ring BOs are in flight: pick the oldest fence and retire it */
                UINT32 oldest = 0u;
                for (UINT32 s = 1u; s < res->DynBoCount; ++s) {
                    if (res->DynBoFence[s] < res->DynBoFence[oldest]) {
                        oldest = s;
                    }
                }
                UINT64 waitF = res->DynBoFence[oldest];
                if (waitF > dev->NextFenceValue &&
                    (dev->ActivePass.Active || dev->Ring[dev->CurRingSlot].PacketCount > 0u)) {
                    (void)Vc7UmdFlushCommandStream(dev, FALSE);
                }
                doneFence = dev->pFenceCpuVa ? *(volatile UINT64 *)dev->pFenceCpuVa : 0ull;
                if (doneFence < waitF) {
                    if (doNotWait) {
                        Vc7UmdSetError(dev, DXGI_DDI_ERR_WASSTILLDRAWING);
                        return;
                    }
                    if (FAILED(Vc7UmdWaitFenceValue(dev, waitF))) {
                        Vc7UmdSetError(dev, E_FAIL);
                        return;
                    }
                }
                freeSlot = (INT32)oldest;
            }

            res->DynBoCurIdx    = (UINT32)freeSlot;
            res->Bo             = res->DynBoRing[res->DynBoCurIdx];
            res->LastReadFence  = 0ull;
            res->LastWriteFence = 0ull;
        }

        if (!res->Bo.Locked || !res->Bo.CpuPtr) {
            HRESULT hrLk = LockResourceBo(dev, &res->Bo, doNotWait);
            if (FAILED(hrLk)) {
                Vc7UmdSetError(dev, hrLk);
                return;
            }
        }
        res->KeepBoLocked  = TRUE;
        res->ActiveGpuVa   = res->Bo.GpuVa;
        res->ActiveCpuPtr  = res->Bo.CpuPtr;
        res->MapWasWrite   = TRUE;
        res->MapRefCount++;

        pMappedSubResource->pData      = res->Bo.CpuPtr;
        pMappedSubResource->RowPitch   = (UINT)res->SizeBytes;
        pMappedSubResource->DepthPitch = (UINT)res->SizeBytes;
        MarkDynamicBufferDirty(dev, res);
        return;
    }

    /* Fallback for oversized dynamic constant buffers (> 64 KB) or dynamic textures */
    Vc7ResourceMap(hDevice, hResource, SubResource, MapType, MapFlags, pMappedSubResource);
}

extern "C" VOID APIENTRY Vc7DynamicBufferMapNoOverwrite(
    D3D10DDI_HDEVICE hDevice, D3D10DDI_HRESOURCE hResource, UINT SubResource,
    D3D10_DDI_MAP MapType, UINT MapFlags, _Out_ D3D10DDI_MAPPED_SUBRESOURCE *pMappedSubResource)
{
    VC7_UMD_DEVICE *dev = (VC7_UMD_DEVICE *)hDevice.pDrvPrivate;
    VC7_UMD_RESOURCE *res = (VC7_UMD_RESOURCE *)hResource.pDrvPrivate;
    if (!dev || dev->Magic != VC7_UMD_DEVICE_MAGIC || !res ||
        res->Magic != VC7_UMD_RESOURCE_MAGIC || !pMappedSubResource) {
        Vc7UmdSetError(dev, E_INVALIDARG);
        return;
    }

    /* O(1) zero-copy, zero-syscall direct return for > 16 KB streaming DYNAMIC VB/IBs across frames */
    if (IsStreamingBoRingBuffer(res)) {
        if (!res->Bo.Locked || !res->Bo.CpuPtr) {
            HRESULT hrLk = LockResourceBo(dev, &res->Bo, ((MapFlags & D3D10_DDI_MAP_FLAG_DONOTWAIT) != 0u));
            if (FAILED(hrLk)) {
                Vc7UmdSetError(dev, hrLk);
                return;
            }
        }
        res->KeepBoLocked      = TRUE;
        res->MappedViaCbShadow = FALSE;
        res->ActiveGpuVa       = res->Bo.GpuVa;
        res->ActiveCpuPtr      = res->Bo.CpuPtr;
        res->MapWasWrite       = TRUE;
        res->MapRefCount++;
        pMappedSubResource->pData      = res->Bo.CpuPtr;
        pMappedSubResource->RowPitch   = (UINT)res->SizeBytes;
        pMappedSubResource->DepthPitch = (UINT)res->SizeBytes;
        return;
    }

    if (res->ArenaRenamed && res->ActiveCpuPtr && IsArenaDynamicBuffer(res) && dev->RingInitialized) {
        UINT32 sz = (UINT32)res->SizeBytes;
        if (!res->CbShadow) {
            res->CbShadow = (UINT8 *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sz);
        }
        if (res->ActiveRingSlot == dev->CurRingSlot) {
            if (res->ActiveAllocBytes == sz) {
                res->CbShadowValidBytes = sz;
                res->MapWasWrite        = TRUE;
                res->MappedViaCbShadow  = FALSE;
                res->ShadowNeedsFlush   = (res->CbShadow != NULL) ? TRUE : FALSE;
                res->MapRefCount++;
                pMappedSubResource->pData      = res->CbShadow ? (VOID *)res->CbShadow : res->ActiveCpuPtr;
                pMappedSubResource->RowPitch   = (UINT)sz;
                pMappedSubResource->DepthPitch = (UINT)sz;
                return;
            }
            Vc7UmdFlushRenamedBufferShadow(res);
        }

        /* Crossed a flush boundary (or grew from partial box slice): allocate full sz slice */
        UINT32 newGpuVa = 0u;
        UINT8 *arenaPtr = Vc7UmdArenaAlloc(dev, sz, 64u, &newGpuVa);
        if (arenaPtr) {
            if (!res->CbShadow) {
                memset(arenaPtr, 0, sz);
            }
            res->ActiveGpuVa        = (D3DGPU_VIRTUAL_ADDRESS)newGpuVa;
            res->ActiveCpuPtr       = arenaPtr;
            res->ActiveAllocBytes   = sz;
            res->CbShadowValidBytes = sz;
            res->ActiveRingSlot     = dev->CurRingSlot;
            res->ArenaRenamed      = TRUE;
            Vc7UmdTrackArenaRenamed(dev, res, dev->CurRingSlot);
            res->MapWasWrite       = TRUE;
            res->MappedViaCbShadow = FALSE;
            res->ShadowNeedsFlush  = (res->CbShadow != NULL) ? TRUE : FALSE;
            res->MapRefCount++;
            pMappedSubResource->pData      = res->CbShadow ? (VOID *)res->CbShadow : (VOID *)arenaPtr;
            pMappedSubResource->RowPitch   = (UINT)sz;
            pMappedSubResource->DepthPitch = (UINT)sz;
            MarkDynamicBufferDirty(dev, res);
            return;
        }
    }

    Vc7ResourceMap(hDevice, hResource, SubResource, MapType, MapFlags, pMappedSubResource);
}

extern "C" VOID APIENTRY Vc7DynamicBufferUnmap(
    D3D10DDI_HDEVICE hDevice, D3D10DDI_HRESOURCE hResource, UINT SubResource)
{
    (void)SubResource;
    VC7_UMD_DEVICE *dev = (VC7_UMD_DEVICE *)hDevice.pDrvPrivate;
    VC7_UMD_RESOURCE *res = (VC7_UMD_RESOURCE *)hResource.pDrvPrivate;
    if (!dev || dev->Magic != VC7_UMD_DEVICE_MAGIC || !res ||
        res->Magic != VC7_UMD_RESOURCE_MAGIC) {
        return;
    }

    if (res->ArenaRenamed) {
        if (res->MappedViaCbShadow && res->CbShadow && res->ActiveCpuPtr && res->SizeBytes > 0ull) {
            memcpy(res->ActiveCpuPtr, res->CbShadow, (size_t)res->SizeBytes);
            res->MappedViaCbShadow = FALSE;
            res->ShadowNeedsFlush  = FALSE;
        }
        /* Vc7UmdFlushCommandStream drains CbShadow -> WC Arena and issues a single __dmb(OSHST) before submit */
        if (res->MapRefCount > 0u) {
            res->MapRefCount--;
        }
        return;
    }

    if (res->KeepBoLocked) {
        if (res->MapRefCount > 0u) {
            res->MapRefCount--;
        }
        return;
    }

    Vc7ResourceUnmap(hDevice, hResource, SubResource);
}

extern "C" VOID APIENTRY Vc7ResourceMap(
    D3D10DDI_HDEVICE hDevice, D3D10DDI_HRESOURCE hResource, UINT SubResource,
    D3D10_DDI_MAP MapType, UINT MapFlags, _Out_ D3D10DDI_MAPPED_SUBRESOURCE *pMappedSubResource)
{
    VC7_UMD_DEVICE *dev = (VC7_UMD_DEVICE *)hDevice.pDrvPrivate;
    VC7_UMD_RESOURCE *res = (VC7_UMD_RESOURCE *)hResource.pDrvPrivate;
    if (!dev || dev->Magic != VC7_UMD_DEVICE_MAGIC || !res ||
        res->Magic != VC7_UMD_RESOURCE_MAGIC || !pMappedSubResource) {
        Vc7UmdSetError(dev, E_INVALIDARG);
        return;
    }

    memset(pMappedSubResource, 0, sizeof(*pMappedSubResource));

    /* Route eligible DYNAMIC DISCARD / NOOVERWRITE buffers directly through zero-syscall arena or streaming BO ring path */
    BOOL isBuffer = (res->Dimension == D3D10DDIRESOURCE_BUFFER ||
                     res->Dimension == D3D11DDIRESOURCE_BUFFEREX);
    UINT32 totalMips   = (res->MipLevels > 0u) ? res->MipLevels : 1u;
    UINT32 totalLayers = isBuffer ? 1u
                       : (res->Dimension == D3D10DDIRESOURCE_TEXTURE3D) ? 1u
                       : ((res->ArraySize > 0u) ? res->ArraySize : 1u);
    if (SubResource >= (isBuffer ? 1u : (totalMips * totalLayers))) {
        Vc7UmdSetError(dev, E_INVALIDARG);
        return;
    }
    if ((IsArenaDynamicBuffer(res) || IsStreamingBoRingBuffer(res)) && dev->RingInitialized) {
        if (MapType == D3D10_DDI_MAP_WRITE_DISCARD) {
            Vc7DynamicBufferMapDiscard(hDevice, hResource, SubResource, MapType, MapFlags, pMappedSubResource);
            return;
        }
        if (MapType == D3D10_DDI_MAP_WRITE_NOOVERWRITE && (res->ArenaRenamed || IsStreamingBoRingBuffer(res))) {
            Vc7DynamicBufferMapNoOverwrite(hDevice, hResource, SubResource, MapType, MapFlags, pMappedSubResource);
            return;
        }
    }

    /* Ensure any deferred clears or active TBDR pass touching this resource are emitted first */
    Vc7UmdMaterializePendingClear(dev, res);
    Vc7UmdEndPassIfReferencing(dev, res);

    /* Wait for in-flight GPU writes (or reads on non-NOOVERWRITE writes) */
    BOOL doNotWait = ((MapFlags & D3D10_DDI_MAP_FLAG_DONOTWAIT) != 0u);
    UINT64 syncFence = 0ull;
    if (MapType == D3D10_DDI_MAP_READ || MapType == D3D10_DDI_MAP_READWRITE) {
        syncFence = res->LastWriteFence;
    } else if (MapType != D3D10_DDI_MAP_WRITE_NOOVERWRITE) {
        syncFence = (res->LastWriteFence > res->LastReadFence)
            ? res->LastWriteFence : res->LastReadFence;
    }

    if (syncFence > 0ull) {
        BOOL completed = (dev->pFenceCpuVa && *(volatile UINT64 *)dev->pFenceCpuVa >= syncFence);
        if (!completed) {
            if (syncFence > dev->NextFenceValue &&
                (dev->ActivePass.Active || dev->Ring[dev->CurRingSlot].PacketCount > 0u)) {
                (void)Vc7UmdFlushCommandStream(dev, FALSE);
            }
            completed = (dev->pFenceCpuVa && *(volatile UINT64 *)dev->pFenceCpuVa >= syncFence);
            if (!completed) {
                if (doNotWait) {
                    Vc7UmdSetError(dev, DXGI_DDI_ERR_WASSTILLDRAWING);
                    return;
                }
                HRESULT hrWait = Vc7UmdWaitFenceValue(dev, syncFence);
                if (FAILED(hrWait)) {
                    Vc7UmdSetError(dev, hrWait);
                    return;
                }
            }
        }
    }

    HRESULT hr = LockResourceBo(dev, &res->Bo, doNotWait);
    if (FAILED(hr)) {
        Vc7UmdSetError(dev, hr);
        return;
    }

    /* Reset arena renaming if falling back to backing BO */
    Vc7UmdUntrackArenaRenamed(dev, res);
    res->ArenaRenamed     = FALSE;
    res->ActiveAllocBytes = 0u;
    res->ActiveGpuVa      = res->Bo.GpuVa;
    res->ActiveCpuPtr     = res->Bo.CpuPtr;
    res->MapRefCount++;
    res->MapWasWrite  = (MapType != D3D10_DDI_MAP_READ);
    if (res->MapWasWrite && isBuffer) {
        res->CbShadowValidBytes = (UINT32)res->SizeBytes;
        MarkDynamicBufferDirty(dev, res);
    }

    if (isBuffer) {
        pMappedSubResource->pData      = res->Bo.CpuPtr;
        pMappedSubResource->RowPitch   = (UINT)res->SizeBytes;
        pMappedSubResource->DepthPitch = (UINT)res->SizeBytes;
    } else {
        UINT32 mips  = (res->MipLevels > 0u) ? res->MipLevels : 1u;
        UINT32 mip   = SubResource % mips;
        UINT32 layer = SubResource / mips;
        if (res->IsLinear) {
            UINT64 subOff = 0ull;
            UINT32 rowPitch = 0u, depthPitch = 0u;
            ComputeLinearSubresourceInfo(res, mip, layer, &subOff, &rowPitch, &depthPitch, NULL);
            pMappedSubResource->pData      = (UINT8 *)res->Bo.CpuPtr + subOff;
            pMappedSubResource->RowPitch   = rowPitch;
            pMappedSubResource->DepthPitch = depthPitch;
        } else {
            UINT32 off = res->Layout.Slices[mip].Offset + layer * res->Layout.LayerStrideBytes;
            pMappedSubResource->pData      = (UINT8 *)res->Bo.CpuPtr + off;
            pMappedSubResource->RowPitch   = res->Layout.Slices[mip].Stride;
            pMappedSubResource->DepthPitch = res->Layout.LayerStrideBytes;
        }
    }

    if (res->MapWasWrite && res->IsLinear) {
        res->ShadowUifDirty = TRUE;
        dev->DirtyFlags    |= VC7_DIRTY_SRV;
    }
}

extern "C" VOID APIENTRY Vc7ResourceUnmap(
    D3D10DDI_HDEVICE hDevice, D3D10DDI_HRESOURCE hResource, UINT SubResource)
{
    (void)SubResource;
    VC7_UMD_DEVICE *dev = (VC7_UMD_DEVICE *)hDevice.pDrvPrivate;
    VC7_UMD_RESOURCE *res = (VC7_UMD_RESOURCE *)hResource.pDrvPrivate;
    if (!dev || dev->Magic != VC7_UMD_DEVICE_MAGIC || !res ||
        res->Magic != VC7_UMD_RESOURCE_MAGIC) {
        return;
    }

    if (res->ArenaRenamed) {
        Vc7UmdFlushRenamedBufferShadow(res);
        if (res->MappedViaCbShadow && res->CbShadow && res->ActiveCpuPtr && res->SizeBytes > 0ull) {
            memcpy(res->ActiveCpuPtr, res->CbShadow, (size_t)res->SizeBytes);
            res->MappedViaCbShadow = FALSE;
        }
        ResourceWcBarrier();
        if (res->MapRefCount > 0u) {
            res->MapRefCount--;
        }
        return;
    }

    if (res->MapWasWrite) {
        ResourceWcBarrier();
    }
    if (res->MapRefCount > 0u) {
        res->MapRefCount--;
    }
    if (res->MapRefCount == 0u && res->Bo.Locked && !res->KeepBoLocked) {
        UnlockResourceBo(dev, &res->Bo);
        res->ActiveCpuPtr = NULL;
    }
}

extern "C" BOOL APIENTRY Vc7ResourceIsStagingBusy(
    D3D10DDI_HDEVICE hDevice, D3D10DDI_HRESOURCE hResource)
{
    VC7_UMD_DEVICE *dev = (VC7_UMD_DEVICE *)hDevice.pDrvPrivate;
    VC7_UMD_RESOURCE *res = (VC7_UMD_RESOURCE *)hResource.pDrvPrivate;
    if (!dev || dev->Magic != VC7_UMD_DEVICE_MAGIC || !res ||
        res->Magic != VC7_UMD_RESOURCE_MAGIC) {
        return FALSE;
    }
    if (res->LastWriteFence == 0ull) {
        return FALSE;
    }
    if (dev->pFenceCpuVa && *(volatile UINT64 *)dev->pFenceCpuVa >= res->LastWriteFence) {
        return FALSE;
    }
    return TRUE;
}

/* =========================================================================
 * ShaderResourceView (SRV) DDIs
 * ========================================================================= */

extern "C" SIZE_T APIENTRY Vc7CalcPrivateShaderResourceViewSize20(
    D3D10DDI_HDEVICE hDevice, _In_ CONST D3DWDDM2_0DDIARG_CREATESHADERRESOURCEVIEW *pCreate)
{
    (void)hDevice; (void)pCreate;
    return sizeof(VC7_UMD_SRV);
}

extern "C" VOID APIENTRY Vc7CreateShaderResourceView20(
    D3D10DDI_HDEVICE hDevice, _In_ CONST D3DWDDM2_0DDIARG_CREATESHADERRESOURCEVIEW *pCreate,
    D3D10DDI_HSHADERRESOURCEVIEW hView, D3D10DDI_HRTSHADERRESOURCEVIEW hRTView)
{
    (void)hRTView;
    VC7_UMD_DEVICE *dev = (VC7_UMD_DEVICE *)hDevice.pDrvPrivate;
    if (!pCreate) {
        Vc7UmdSetError(dev, E_INVALIDARG);
        return;
    }
    UINT baseMip = 0u, mips = 1u, firstSlice = 0u, slices = 1u, firstElem = 0u, numElems = 0u, bufFlags = 0u;
    switch (pCreate->ResourceDimension) {
    case D3D10DDIRESOURCE_BUFFER:
        firstElem = pCreate->Buffer.FirstElement;
        numElems  = pCreate->Buffer.NumElements;
        break;
    case D3D11DDIRESOURCE_BUFFEREX:
        firstElem = pCreate->BufferEx.FirstElement;
        numElems  = pCreate->BufferEx.NumElements;
        bufFlags  = pCreate->BufferEx.Flags;
        break;
    case D3D10DDIRESOURCE_TEXTURE1D:
        baseMip    = pCreate->Tex1D.MostDetailedMip;
        mips       = pCreate->Tex1D.MipLevels;
        firstSlice = pCreate->Tex1D.FirstArraySlice;
        slices     = pCreate->Tex1D.ArraySize;
        break;
    case D3D10DDIRESOURCE_TEXTURE2D:
        baseMip    = pCreate->Tex2D.MostDetailedMip;
        mips       = pCreate->Tex2D.MipLevels;
        firstSlice = pCreate->Tex2D.FirstArraySlice;
        slices     = pCreate->Tex2D.ArraySize;
        break;
    case D3D10DDIRESOURCE_TEXTURE3D:
        baseMip = pCreate->Tex3D.MostDetailedMip;
        mips    = pCreate->Tex3D.MipLevels;
        break;
    case D3D10DDIRESOURCE_TEXTURECUBE:
        baseMip    = pCreate->TexCube.MostDetailedMip;
        mips       = pCreate->TexCube.MipLevels;
        firstSlice = pCreate->TexCube.First2DArrayFace;
        slices     = (pCreate->TexCube.NumCubes > 0u) ? (pCreate->TexCube.NumCubes * 6u) : 6u;
        break;
    default:
        break;
    }
    CreateSrvCommon(dev, pCreate->hDrvResource, pCreate->Format, pCreate->ResourceDimension,
                    baseMip, mips, firstSlice, slices, firstElem, numElems, bufFlags, hView);
}

extern "C" SIZE_T APIENTRY Vc7CalcPrivateShaderResourceViewSize11(
    D3D10DDI_HDEVICE hDevice, _In_ CONST D3D11DDIARG_CREATESHADERRESOURCEVIEW *pCreate)
{
    (void)hDevice; (void)pCreate;
    return sizeof(VC7_UMD_SRV);
}

extern "C" VOID APIENTRY Vc7CreateShaderResourceView11(
    D3D10DDI_HDEVICE hDevice, _In_ CONST D3D11DDIARG_CREATESHADERRESOURCEVIEW *pCreate,
    D3D10DDI_HSHADERRESOURCEVIEW hView, D3D10DDI_HRTSHADERRESOURCEVIEW hRTView)
{
    (void)hRTView;
    VC7_UMD_DEVICE *dev = (VC7_UMD_DEVICE *)hDevice.pDrvPrivate;
    if (!pCreate) {
        Vc7UmdSetError(dev, E_INVALIDARG);
        return;
    }
    UINT baseMip = 0u, mips = 1u, firstSlice = 0u, slices = 1u, firstElem = 0u, numElems = 0u, bufFlags = 0u;
    switch (pCreate->ResourceDimension) {
    case D3D10DDIRESOURCE_BUFFER:
        firstElem = pCreate->Buffer.FirstElement;
        numElems  = pCreate->Buffer.NumElements;
        break;
    case D3D11DDIRESOURCE_BUFFEREX:
        firstElem = pCreate->BufferEx.FirstElement;
        numElems  = pCreate->BufferEx.NumElements;
        bufFlags  = pCreate->BufferEx.Flags;
        break;
    case D3D10DDIRESOURCE_TEXTURE1D:
        baseMip    = pCreate->Tex1D.MostDetailedMip;
        mips       = pCreate->Tex1D.MipLevels;
        firstSlice = pCreate->Tex1D.FirstArraySlice;
        slices     = pCreate->Tex1D.ArraySize;
        break;
    case D3D10DDIRESOURCE_TEXTURE2D:
        baseMip    = pCreate->Tex2D.MostDetailedMip;
        mips       = pCreate->Tex2D.MipLevels;
        firstSlice = pCreate->Tex2D.FirstArraySlice;
        slices     = pCreate->Tex2D.ArraySize;
        break;
    case D3D10DDIRESOURCE_TEXTURE3D:
        baseMip = pCreate->Tex3D.MostDetailedMip;
        mips    = pCreate->Tex3D.MipLevels;
        break;
    case D3D10DDIRESOURCE_TEXTURECUBE:
        baseMip    = pCreate->TexCube.MostDetailedMip;
        mips       = pCreate->TexCube.MipLevels;
        firstSlice = pCreate->TexCube.First2DArrayFace;
        slices     = (pCreate->TexCube.NumCubes > 0u) ? (pCreate->TexCube.NumCubes * 6u) : 6u;
        break;
    default:
        break;
    }
    CreateSrvCommon(dev, pCreate->hDrvResource, pCreate->Format, pCreate->ResourceDimension,
                    baseMip, mips, firstSlice, slices, firstElem, numElems, bufFlags, hView);
}

extern "C" SIZE_T APIENTRY Vc7CalcPrivateShaderResourceViewSize10_1(
    D3D10DDI_HDEVICE hDevice, _In_ CONST D3D10_1DDIARG_CREATESHADERRESOURCEVIEW *pCreate)
{
    (void)hDevice; (void)pCreate;
    return sizeof(VC7_UMD_SRV);
}

extern "C" VOID APIENTRY Vc7CreateShaderResourceView10_1(
    D3D10DDI_HDEVICE hDevice, _In_ CONST D3D10_1DDIARG_CREATESHADERRESOURCEVIEW *pCreate,
    D3D10DDI_HSHADERRESOURCEVIEW hView, D3D10DDI_HRTSHADERRESOURCEVIEW hRTView)
{
    (void)hRTView;
    VC7_UMD_DEVICE *dev = (VC7_UMD_DEVICE *)hDevice.pDrvPrivate;
    if (!pCreate) {
        Vc7UmdSetError(dev, E_INVALIDARG);
        return;
    }
    UINT baseMip = 0u, mips = 1u, firstSlice = 0u, slices = 1u, firstElem = 0u, numElems = 0u;
    switch (pCreate->ResourceDimension) {
    case D3D10DDIRESOURCE_BUFFER:
        firstElem = pCreate->Buffer.FirstElement;
        numElems  = pCreate->Buffer.NumElements;
        break;
    case D3D10DDIRESOURCE_TEXTURE1D:
        baseMip    = pCreate->Tex1D.MostDetailedMip;
        mips       = pCreate->Tex1D.MipLevels;
        firstSlice = pCreate->Tex1D.FirstArraySlice;
        slices     = pCreate->Tex1D.ArraySize;
        break;
    case D3D10DDIRESOURCE_TEXTURE2D:
        baseMip    = pCreate->Tex2D.MostDetailedMip;
        mips       = pCreate->Tex2D.MipLevels;
        firstSlice = pCreate->Tex2D.FirstArraySlice;
        slices     = pCreate->Tex2D.ArraySize;
        break;
    case D3D10DDIRESOURCE_TEXTURE3D:
        baseMip = pCreate->Tex3D.MostDetailedMip;
        mips    = pCreate->Tex3D.MipLevels;
        break;
    case D3D10DDIRESOURCE_TEXTURECUBE:
        baseMip    = pCreate->TexCube.MostDetailedMip;
        mips       = pCreate->TexCube.MipLevels;
        firstSlice = pCreate->TexCube.First2DArrayFace;
        slices     = (pCreate->TexCube.NumCubes > 0u) ? (pCreate->TexCube.NumCubes * 6u) : 6u;
        break;
    default:
        break;
    }
    CreateSrvCommon(dev, pCreate->hDrvResource, pCreate->Format, pCreate->ResourceDimension,
                    baseMip, mips, firstSlice, slices, firstElem, numElems, 0u, hView);
}

extern "C" SIZE_T APIENTRY Vc7CalcPrivateShaderResourceViewSize10(
    D3D10DDI_HDEVICE hDevice, _In_ CONST D3D10DDIARG_CREATESHADERRESOURCEVIEW *pCreate)
{
    (void)hDevice; (void)pCreate;
    return sizeof(VC7_UMD_SRV);
}

extern "C" VOID APIENTRY Vc7CreateShaderResourceView10(
    D3D10DDI_HDEVICE hDevice, _In_ CONST D3D10DDIARG_CREATESHADERRESOURCEVIEW *pCreate,
    D3D10DDI_HSHADERRESOURCEVIEW hView, D3D10DDI_HRTSHADERRESOURCEVIEW hRTView)
{
    (void)hRTView;
    VC7_UMD_DEVICE *dev = (VC7_UMD_DEVICE *)hDevice.pDrvPrivate;
    if (!pCreate) {
        Vc7UmdSetError(dev, E_INVALIDARG);
        return;
    }
    UINT baseMip = 0u, mips = 1u, firstSlice = 0u, slices = 1u, firstElem = 0u, numElems = 0u;
    switch (pCreate->ResourceDimension) {
    case D3D10DDIRESOURCE_BUFFER:
        firstElem = pCreate->Buffer.FirstElement;
        numElems  = pCreate->Buffer.NumElements;
        break;
    case D3D10DDIRESOURCE_TEXTURE1D:
        baseMip    = pCreate->Tex1D.MostDetailedMip;
        mips       = pCreate->Tex1D.MipLevels;
        firstSlice = pCreate->Tex1D.FirstArraySlice;
        slices     = pCreate->Tex1D.ArraySize;
        break;
    case D3D10DDIRESOURCE_TEXTURE2D:
        baseMip    = pCreate->Tex2D.MostDetailedMip;
        mips       = pCreate->Tex2D.MipLevels;
        firstSlice = pCreate->Tex2D.FirstArraySlice;
        slices     = pCreate->Tex2D.ArraySize;
        break;
    case D3D10DDIRESOURCE_TEXTURE3D:
        baseMip = pCreate->Tex3D.MostDetailedMip;
        mips    = pCreate->Tex3D.MipLevels;
        break;
    case D3D10DDIRESOURCE_TEXTURECUBE:
        baseMip = pCreate->TexCube.MostDetailedMip;
        mips    = pCreate->TexCube.MipLevels;
        slices  = 6u;
        break;
    default:
        break;
    }
    CreateSrvCommon(dev, pCreate->hDrvResource, pCreate->Format, pCreate->ResourceDimension,
                    baseMip, mips, firstSlice, slices, firstElem, numElems, 0u, hView);
}

extern "C" VOID APIENTRY Vc7DestroyShaderResourceView(
    D3D10DDI_HDEVICE hDevice, D3D10DDI_HSHADERRESOURCEVIEW hView)
{
    VC7_UMD_DEVICE *dev = (VC7_UMD_DEVICE *)hDevice.pDrvPrivate;
    VC7_UMD_SRV *srv = (VC7_UMD_SRV *)hView.pDrvPrivate;
    if (srv) {
        if (dev && dev->Magic == VC7_UMD_DEVICE_MAGIC) {
            VC7_UMD_STAGE_BINDINGS *stages[4] = {
                &dev->State.VsStage, &dev->State.PsStage,
                &dev->State.CsStage, &dev->State.GsStage
            };
            BOOL wasBound = FALSE;
            for (UINT st = 0u; st < 4u; ++st) {
                UINT limit = (stages[st]->MaxSrvBoundPlus1 <= VC7_UMD_MAX_SRV_SLOTS)
                    ? stages[st]->MaxSrvBoundPlus1 : VC7_UMD_MAX_SRV_SLOTS;
                for (UINT i = 0u; i < limit; ++i) {
                    if (stages[st]->Srv[i] == srv) {
                        stages[st]->Srv[i] = NULL;
                        wasBound = TRUE;
                    }
                }
            }
            if (wasBound) {
                dev->DirtyFlags |= VC7_DIRTY_SRV;
            }
        }
        srv->Magic = 0u;
    }
}

/* =========================================================================
 * RenderTargetView (RTV) DDIs
 * ========================================================================= */

extern "C" SIZE_T APIENTRY Vc7CalcPrivateRenderTargetViewSize20(
    D3D10DDI_HDEVICE hDevice, _In_ CONST D3DWDDM2_0DDIARG_CREATERENDERTARGETVIEW *pCreate)
{
    (void)hDevice; (void)pCreate;
    return sizeof(VC7_UMD_RTV);
}

extern "C" VOID APIENTRY Vc7CreateRenderTargetView20(
    D3D10DDI_HDEVICE hDevice, _In_ CONST D3DWDDM2_0DDIARG_CREATERENDERTARGETVIEW *pCreate,
    D3D10DDI_HRENDERTARGETVIEW hView, D3D10DDI_HRTRENDERTARGETVIEW hRTView)
{
    (void)hRTView;
    VC7_UMD_DEVICE *dev = (VC7_UMD_DEVICE *)hDevice.pDrvPrivate;
    if (!pCreate) {
        Vc7UmdSetError(dev, E_INVALIDARG);
        return;
    }
    UINT mip = 0u, firstSlice = 0u, slices = 1u;
    switch (pCreate->ResourceDimension) {
    case D3D10DDIRESOURCE_TEXTURE1D:
        mip        = pCreate->Tex1D.MipSlice;
        firstSlice = pCreate->Tex1D.FirstArraySlice;
        slices     = pCreate->Tex1D.ArraySize;
        break;
    case D3D10DDIRESOURCE_TEXTURE2D:
        mip        = pCreate->Tex2D.MipSlice;
        firstSlice = pCreate->Tex2D.FirstArraySlice;
        slices     = pCreate->Tex2D.ArraySize;
        break;
    case D3D10DDIRESOURCE_TEXTURE3D:
        mip        = pCreate->Tex3D.MipSlice;
        firstSlice = pCreate->Tex3D.FirstW;
        slices     = pCreate->Tex3D.WSize;
        break;
    case D3D10DDIRESOURCE_TEXTURECUBE:
        mip        = pCreate->TexCube.MipSlice;
        firstSlice = pCreate->TexCube.FirstArraySlice;
        slices     = pCreate->TexCube.ArraySize;
        break;
    default:
        break;
    }
    CreateRtvCommon(dev, pCreate->hDrvResource, pCreate->Format, pCreate->ResourceDimension,
                    mip, firstSlice, slices, hView);
}

extern "C" SIZE_T APIENTRY Vc7CalcPrivateRenderTargetViewSize10(
    D3D10DDI_HDEVICE hDevice, _In_ CONST D3D10DDIARG_CREATERENDERTARGETVIEW *pCreate)
{
    (void)hDevice; (void)pCreate;
    return sizeof(VC7_UMD_RTV);
}

extern "C" VOID APIENTRY Vc7CreateRenderTargetView10(
    D3D10DDI_HDEVICE hDevice, _In_ CONST D3D10DDIARG_CREATERENDERTARGETVIEW *pCreate,
    D3D10DDI_HRENDERTARGETVIEW hView, D3D10DDI_HRTRENDERTARGETVIEW hRTView)
{
    (void)hRTView;
    VC7_UMD_DEVICE *dev = (VC7_UMD_DEVICE *)hDevice.pDrvPrivate;
    if (!pCreate) {
        Vc7UmdSetError(dev, E_INVALIDARG);
        return;
    }
    UINT mip = 0u, firstSlice = 0u, slices = 1u;
    switch (pCreate->ResourceDimension) {
    case D3D10DDIRESOURCE_TEXTURE1D:
        mip        = pCreate->Tex1D.MipSlice;
        firstSlice = pCreate->Tex1D.FirstArraySlice;
        slices     = pCreate->Tex1D.ArraySize;
        break;
    case D3D10DDIRESOURCE_TEXTURE2D:
        mip        = pCreate->Tex2D.MipSlice;
        firstSlice = pCreate->Tex2D.FirstArraySlice;
        slices     = pCreate->Tex2D.ArraySize;
        break;
    case D3D10DDIRESOURCE_TEXTURE3D:
        mip        = pCreate->Tex3D.MipSlice;
        firstSlice = pCreate->Tex3D.FirstW;
        slices     = pCreate->Tex3D.WSize;
        break;
    case D3D10DDIRESOURCE_TEXTURECUBE:
        mip        = pCreate->TexCube.MipSlice;
        firstSlice = pCreate->TexCube.FirstArraySlice;
        slices     = pCreate->TexCube.ArraySize;
        break;
    default:
        break;
    }
    CreateRtvCommon(dev, pCreate->hDrvResource, pCreate->Format, pCreate->ResourceDimension,
                    mip, firstSlice, slices, hView);
}

extern "C" VOID APIENTRY Vc7DestroyRenderTargetView(
    D3D10DDI_HDEVICE hDevice, D3D10DDI_HRENDERTARGETVIEW hView)
{
    VC7_UMD_DEVICE *dev = (VC7_UMD_DEVICE *)hDevice.pDrvPrivate;
    VC7_UMD_RTV *rtv = (VC7_UMD_RTV *)hView.pDrvPrivate;
    if (rtv) {
        if (dev && dev->Magic == VC7_UMD_DEVICE_MAGIC) {
            for (UINT i = 0u; i < VC7_UMD_MAX_RTVS; ++i) {
                if (dev->State.Rtvs[i] == rtv) {
                    dev->State.Rtvs[i] = NULL;
                    dev->DirtyFlags |= VC7_DIRTY_RT;
                }
            }
        }
        rtv->Magic = 0u;
    }
}

/* =========================================================================
 * DepthStencilView (DSV) DDIs
 * ========================================================================= */

extern "C" SIZE_T APIENTRY Vc7CalcPrivateDepthStencilViewSize11(
    D3D10DDI_HDEVICE hDevice, _In_ CONST D3D11DDIARG_CREATEDEPTHSTENCILVIEW *pCreate)
{
    (void)hDevice; (void)pCreate;
    return sizeof(VC7_UMD_DSV);
}

extern "C" VOID APIENTRY Vc7CreateDepthStencilView11(
    D3D10DDI_HDEVICE hDevice, _In_ CONST D3D11DDIARG_CREATEDEPTHSTENCILVIEW *pCreate,
    D3D10DDI_HDEPTHSTENCILVIEW hView, D3D10DDI_HRTDEPTHSTENCILVIEW hRTView)
{
    (void)hRTView;
    VC7_UMD_DEVICE *dev = (VC7_UMD_DEVICE *)hDevice.pDrvPrivate;
    if (!pCreate) {
        Vc7UmdSetError(dev, E_INVALIDARG);
        return;
    }
    UINT mip = 0u, firstSlice = 0u, slices = 1u;
    switch (pCreate->ResourceDimension) {
    case D3D10DDIRESOURCE_TEXTURE1D:
        mip        = pCreate->Tex1D.MipSlice;
        firstSlice = pCreate->Tex1D.FirstArraySlice;
        slices     = pCreate->Tex1D.ArraySize;
        break;
    case D3D10DDIRESOURCE_TEXTURE2D:
        mip        = pCreate->Tex2D.MipSlice;
        firstSlice = pCreate->Tex2D.FirstArraySlice;
        slices     = pCreate->Tex2D.ArraySize;
        break;
    case D3D10DDIRESOURCE_TEXTURECUBE:
        mip        = pCreate->TexCube.MipSlice;
        firstSlice = pCreate->TexCube.FirstArraySlice;
        slices     = pCreate->TexCube.ArraySize;
        break;
    default:
        break;
    }
    CreateDsvCommon(dev, pCreate->hDrvResource, pCreate->Format, pCreate->ResourceDimension,
                    pCreate->Flags, mip, firstSlice, slices, hView);
}

extern "C" SIZE_T APIENTRY Vc7CalcPrivateDepthStencilViewSize10(
    D3D10DDI_HDEVICE hDevice, _In_ CONST D3D10DDIARG_CREATEDEPTHSTENCILVIEW *pCreate)
{
    (void)hDevice; (void)pCreate;
    return sizeof(VC7_UMD_DSV);
}

extern "C" VOID APIENTRY Vc7CreateDepthStencilView10(
    D3D10DDI_HDEVICE hDevice, _In_ CONST D3D10DDIARG_CREATEDEPTHSTENCILVIEW *pCreate,
    D3D10DDI_HDEPTHSTENCILVIEW hView, D3D10DDI_HRTDEPTHSTENCILVIEW hRTView)
{
    (void)hRTView;
    VC7_UMD_DEVICE *dev = (VC7_UMD_DEVICE *)hDevice.pDrvPrivate;
    if (!pCreate) {
        Vc7UmdSetError(dev, E_INVALIDARG);
        return;
    }
    UINT mip = 0u, firstSlice = 0u, slices = 1u;
    switch (pCreate->ResourceDimension) {
    case D3D10DDIRESOURCE_TEXTURE1D:
        mip        = pCreate->Tex1D.MipSlice;
        firstSlice = pCreate->Tex1D.FirstArraySlice;
        slices     = pCreate->Tex1D.ArraySize;
        break;
    case D3D10DDIRESOURCE_TEXTURE2D:
        mip        = pCreate->Tex2D.MipSlice;
        firstSlice = pCreate->Tex2D.FirstArraySlice;
        slices     = pCreate->Tex2D.ArraySize;
        break;
    case D3D10DDIRESOURCE_TEXTURECUBE:
        mip        = pCreate->TexCube.MipSlice;
        firstSlice = pCreate->TexCube.FirstArraySlice;
        slices     = pCreate->TexCube.ArraySize;
        break;
    default:
        break;
    }
    CreateDsvCommon(dev, pCreate->hDrvResource, pCreate->Format, pCreate->ResourceDimension,
                    0u, mip, firstSlice, slices, hView);
}

extern "C" VOID APIENTRY Vc7DestroyDepthStencilView(
    D3D10DDI_HDEVICE hDevice, D3D10DDI_HDEPTHSTENCILVIEW hView)
{
    VC7_UMD_DEVICE *dev = (VC7_UMD_DEVICE *)hDevice.pDrvPrivate;
    VC7_UMD_DSV *dsv = (VC7_UMD_DSV *)hView.pDrvPrivate;
    if (dsv) {
        if (dev && dev->Magic == VC7_UMD_DEVICE_MAGIC && dev->State.Dsv == dsv) {
            dev->State.Dsv = NULL;
            dev->DirtyFlags |= VC7_DIRTY_RT;
        }
        dsv->Magic = 0u;
    }
}

/* =========================================================================
 * UnorderedAccessView (UAV) DDIs
 * ========================================================================= */

extern "C" SIZE_T APIENTRY Vc7CalcPrivateUnorderedAccessViewSize20(
    D3D10DDI_HDEVICE hDevice, _In_ CONST D3DWDDM2_0DDIARG_CREATEUNORDEREDACCESSVIEW *pCreate)
{
    (void)hDevice; (void)pCreate;
    return sizeof(VC7_UMD_UAV);
}

extern "C" VOID APIENTRY Vc7CreateUnorderedAccessView20(
    D3D10DDI_HDEVICE hDevice, _In_ CONST D3DWDDM2_0DDIARG_CREATEUNORDEREDACCESSVIEW *pCreate,
    D3D11DDI_HUNORDEREDACCESSVIEW hView, D3D11DDI_HRTUNORDEREDACCESSVIEW hRTView)
{
    (void)hRTView;
    VC7_UMD_DEVICE *dev = (VC7_UMD_DEVICE *)hDevice.pDrvPrivate;
    if (!pCreate) {
        Vc7UmdSetError(dev, E_INVALIDARG);
        return;
    }
    UINT firstElem = 0u, numElems = 0u, bufFlags = 0u, mip = 0u, firstSlice = 0u, slices = 1u;
    switch (pCreate->ResourceDimension) {
    case D3D10DDIRESOURCE_BUFFER:
    case D3D11DDIRESOURCE_BUFFEREX:
        firstElem = pCreate->Buffer.FirstElement;
        numElems  = pCreate->Buffer.NumElements;
        bufFlags  = pCreate->Buffer.Flags;
        break;
    case D3D10DDIRESOURCE_TEXTURE1D:
        mip        = pCreate->Tex1D.MipSlice;
        firstSlice = pCreate->Tex1D.FirstArraySlice;
        slices     = pCreate->Tex1D.ArraySize;
        break;
    case D3D10DDIRESOURCE_TEXTURE2D:
        mip        = pCreate->Tex2D.MipSlice;
        firstSlice = pCreate->Tex2D.FirstArraySlice;
        slices     = pCreate->Tex2D.ArraySize;
        break;
    case D3D10DDIRESOURCE_TEXTURE3D:
        mip        = pCreate->Tex3D.MipSlice;
        firstSlice = pCreate->Tex3D.FirstW;
        slices     = pCreate->Tex3D.WSize;
        break;
    default:
        break;
    }
    CreateUavCommon(dev, pCreate->hDrvResource, pCreate->Format, pCreate->ResourceDimension,
                    firstElem, numElems, bufFlags, mip, firstSlice, slices, hView);
}

extern "C" SIZE_T APIENTRY Vc7CalcPrivateUnorderedAccessViewSize11(
    D3D10DDI_HDEVICE hDevice, _In_ CONST D3D11DDIARG_CREATEUNORDEREDACCESSVIEW *pCreate)
{
    (void)hDevice; (void)pCreate;
    return sizeof(VC7_UMD_UAV);
}

extern "C" VOID APIENTRY Vc7CreateUnorderedAccessView11(
    D3D10DDI_HDEVICE hDevice, _In_ CONST D3D11DDIARG_CREATEUNORDEREDACCESSVIEW *pCreate,
    D3D11DDI_HUNORDEREDACCESSVIEW hView, D3D11DDI_HRTUNORDEREDACCESSVIEW hRTView)
{
    (void)hRTView;
    VC7_UMD_DEVICE *dev = (VC7_UMD_DEVICE *)hDevice.pDrvPrivate;
    if (!pCreate) {
        Vc7UmdSetError(dev, E_INVALIDARG);
        return;
    }
    UINT firstElem = 0u, numElems = 0u, bufFlags = 0u, mip = 0u, firstSlice = 0u, slices = 1u;
    switch (pCreate->ResourceDimension) {
    case D3D10DDIRESOURCE_BUFFER:
    case D3D11DDIRESOURCE_BUFFEREX:
        firstElem = pCreate->Buffer.FirstElement;
        numElems  = pCreate->Buffer.NumElements;
        bufFlags  = pCreate->Buffer.Flags;
        break;
    case D3D10DDIRESOURCE_TEXTURE1D:
        mip        = pCreate->Tex1D.MipSlice;
        firstSlice = pCreate->Tex1D.FirstArraySlice;
        slices     = pCreate->Tex1D.ArraySize;
        break;
    case D3D10DDIRESOURCE_TEXTURE2D:
        mip        = pCreate->Tex2D.MipSlice;
        firstSlice = pCreate->Tex2D.FirstArraySlice;
        slices     = pCreate->Tex2D.ArraySize;
        break;
    case D3D10DDIRESOURCE_TEXTURE3D:
        mip        = pCreate->Tex3D.MipSlice;
        firstSlice = pCreate->Tex3D.FirstW;
        slices     = pCreate->Tex3D.WSize;
        break;
    default:
        break;
    }
    CreateUavCommon(dev, pCreate->hDrvResource, pCreate->Format, pCreate->ResourceDimension,
                    firstElem, numElems, bufFlags, mip, firstSlice, slices, hView);
}

extern "C" VOID APIENTRY Vc7DestroyUnorderedAccessView(
    D3D10DDI_HDEVICE hDevice, D3D11DDI_HUNORDEREDACCESSVIEW hView)
{
    VC7_UMD_DEVICE *dev = (VC7_UMD_DEVICE *)hDevice.pDrvPrivate;
    VC7_UMD_UAV *uav = (VC7_UMD_UAV *)hView.pDrvPrivate;
    if (uav) {
        if (dev && dev->Magic == VC7_UMD_DEVICE_MAGIC) {
            for (UINT i = 0u; i < VC7_UMD_MAX_UAV_SLOTS; ++i) {
                if (dev->State.CsUavs[i] == uav) {
                    dev->State.CsUavs[i] = NULL;
                    dev->DirtyFlags |= VC7_DIRTY_UAV;
                }
                if (dev->State.OmUavs[i] == uav) {
                    dev->State.OmUavs[i] = NULL;
                    dev->DirtyFlags |= VC7_DIRTY_RT;
                }
            }
        }
        uav->Magic = 0u;
    }
}
