/*
 * RasPutWin - VideoCore VII D3D11 UMD DXGI Presentation & Blt Engine (vc7umd_dxgi.cpp)
 *
 * Implements DXGI 1.0 .. 1.6.1 Base DDI functions:
 *   - Present / Present1 / Present1_6_1 (flushes TBDR passes + optional Blt -> pfnPresentCb)
 *   - Blt / Blt1 (GPU V3D 7.1 RCL FullscreenBlit & TFU linear copy with rotation)
 *   - RotateResourceIdentities (CRITICAL for DWM & FLIP_DISCARD/FLIP_SEQUENTIAL swapchains)
 *   - ResolveSharedResource (cross-process shared UIF flush for DWM window composition)
 *   - SetResourcePriority, QueryResourceResidency, TrimResidencySet, GammaCaps,
 *     OfferResources/ReclaimResources, and MPO stubs (FALSE until M3.2)
 *
 * Copyright (c) 2026, RasPutWin Project.
 * SPDX-License-Identifier: MIT
 */

#include "vc7umd11.h"
#include <string.h>

namespace {

static VC7_UMD_DEVICE *DeviceFromDxgi(DXGI_DDI_HDEVICE hDevice)
{
    VC7_UMD_DEVICE *dev = (VC7_UMD_DEVICE *)hDevice;
    if (!dev || dev->Magic != VC7_UMD_DEVICE_MAGIC) {
        return NULL;
    }
    return dev;
}

static VC7_UMD_RESOURCE *ResourceFromDxgi(DXGI_DDI_HRESOURCE hRes)
{
    VC7_UMD_RESOURCE *res = (VC7_UMD_RESOURCE *)hRes;
    if (!res || res->Magic != VC7_UMD_RESOURCE_MAGIC) {
        return NULL;
    }
    return res;
}

static HRESULT PresentCommon(
    VC7_UMD_DEVICE *Dev,
    VC7_UMD_RESOURCE *SrcRes,
    UINT32 SrcSub,
    VC7_UMD_RESOURCE *DstRes,
    UINT32 DstSub,
    VOID *pDXGIContext,
    DXGI_DDI_PRESENT_FLAGS Flags,
    const RECT *pDirtyRects,
    UINT DirtyRectCount)
{
    if (!Dev) {
        return E_INVALIDARG;
    }

    if (SrcRes) {
        Vc7UmdMaterializePendingClear(Dev, SrcRes);
        if (SrcRes->DxgiFormat == DXGI_FORMAT_YUY2 && SrcRes->Plane1OffsetBytes > 0u && SrcRes->Yuy2ScanoutDirty) {
            (void)Vc7UmdSyncYuy2MpoScanout(Dev, SrcRes);
        }
        if (SrcRes->LastHevcFence != 0 && SrcRes->LastHevcWriteFence > 0ull) {
            (void)Vc7UmdWaitHevcFenceOnNode0(Dev, SrcRes, SrcSub);
        }
    }
    if (DstRes && DstRes != SrcRes) {
        Vc7UmdMaterializePendingClear(Dev, DstRes);
    }
    (void)Vc7UmdEndPass(Dev);
    Vc7UmdFlushAllPendingClears(Dev);

    /*
     * In WDDM 2.x, Flip presents have hDstResource == 0 (or == hSrc) and dxgkrnl
     * invokes DxgkDdiSetVidPnSourceAddress after hContext drains.
     * Blt presents supply a distinct hDstResource (e.g. windowed swapchain or DWM
     * staging copy); honor DXGI Present1 pDirtyRects when matching dimensions so
     * partial Chrome/DWM updates only DMA dirty regions instead of full-frame surfaces.
     */
    if (SrcRes && DstRes && DstRes != SrcRes && (Flags.Blt || !Flags.Flip)) {
        HRESULT hrBlit = S_OK;
        if (DirtyRectCount > 0u && pDirtyRects != NULL &&
            SrcRes->Width > 0u && SrcRes->Height > 0u &&
            SrcRes->Width == DstRes->Width && SrcRes->Height == DstRes->Height) {
            LONG maxW = (LONG)SrcRes->Width;
            LONG maxH = (LONG)SrcRes->Height;
            UINT64 fullArea  = (UINT64)SrcRes->Width * (UINT64)SrcRes->Height;
            UINT64 sumArea   = 0ull;
            UINT32 validCnt  = 0u;
            D3D10_DDI_RECT clipped[8];
            D3D10_DDI_RECT unionR = { maxW, maxH, 0, 0 };

            for (UINT r = 0u; r < DirtyRectCount; ++r) {
                LONG l = (pDirtyRects[r].left   > 0)    ? pDirtyRects[r].left   : 0;
                LONG t = (pDirtyRects[r].top    > 0)    ? pDirtyRects[r].top    : 0;
                LONG ri = (pDirtyRects[r].right  < maxW) ? pDirtyRects[r].right  : maxW;
                LONG b = (pDirtyRects[r].bottom < maxH) ? pDirtyRects[r].bottom : maxH;
                if (l >= ri || t >= b) {
                    continue;
                }
                sumArea += (UINT64)(ri - l) * (UINT64)(b - t);
                if (l  < unionR.left)   unionR.left   = l;
                if (t  < unionR.top)    unionR.top    = t;
                if (ri > unionR.right)  unionR.right  = ri;
                if (b  > unionR.bottom) unionR.bottom = b;
                if (validCnt < 8u) {
                    clipped[validCnt].left   = l;
                    clipped[validCnt].top    = t;
                    clipped[validCnt].right  = ri;
                    clipped[validCnt].bottom = b;
                }
                validCnt++;
            }

            if (validCnt == 0u) {
                hrBlit = S_OK;
            } else if (validCnt <= 8u && sumArea * 4ull < fullArea * 3ull) {
                for (UINT32 k = 0u; k < validCnt; ++k) {
                    hrBlit = Vc7UmdGpuBlitSubresource(
                        Dev, DstRes, DstSub, &clipped[k], SrcRes, SrcSub, &clipped[k],
                        DXGI_DDI_MODE_ROTATION_IDENTITY, FALSE, TRUE);
                    if (FAILED(hrBlit)) {
                        break;
                    }
                }
            } else {
                UINT64 unionArea = (UINT64)(unionR.right - unionR.left) *
                                   (UINT64)(unionR.bottom - unionR.top);
                if (unionArea * 4ull < fullArea * 3ull) {
                    hrBlit = Vc7UmdGpuBlitSubresource(
                        Dev, DstRes, DstSub, &unionR, SrcRes, SrcSub, &unionR,
                        DXGI_DDI_MODE_ROTATION_IDENTITY, FALSE, TRUE);
                } else {
                    hrBlit = Vc7UmdGpuBlitSubresource(
                        Dev, DstRes, DstSub, NULL, SrcRes, SrcSub, NULL,
                        DXGI_DDI_MODE_ROTATION_IDENTITY, FALSE, TRUE);
                }
            }
        } else {
            hrBlit = Vc7UmdGpuBlitSubresource(
                Dev, DstRes, DstSub, NULL, SrcRes, SrcSub, NULL,
                DXGI_DDI_MODE_ROTATION_IDENTITY, FALSE, TRUE);
        }
        if (FAILED(hrBlit)) {
            return hrBlit;
        }
    }

    /* Flush all pending V3D Node 0 commands BEFORE submitting the DXGI present token */
    HRESULT hrFlush = Vc7UmdFlushCommandStream(Dev, FALSE);
    if (FAILED(hrFlush)) {
        return hrFlush;
    }

    if (!Dev->HasDXGICallbacks || !Dev->DXGICallbacks.pfnPresentCb) {
        return S_OK;
    }

    DXGIDDICB_PRESENT cb;
    memset(&cb, 0, sizeof(cb));
    cb.hSrcAllocation = SrcRes ? SrcRes->Bo.hAllocation : 0;
    cb.hDstAllocation = DstRes ? DstRes->Bo.hAllocation : 0;
    cb.pDXGIContext   = pDXGIContext;
    cb.hContext       = Dev->hContext;

    return Dev->DXGICallbacks.pfnPresentCb(Dev->hRTDevice.handle, &cb);
}

static HRESULT __stdcall Vc7DxgiPresent(DXGI_DDI_ARG_PRESENT *p)
{
    if (!p) return E_INVALIDARG;
    VC7_UMD_DEVICE *dev   = DeviceFromDxgi(p->hDevice);
    VC7_UMD_RESOURCE *src = ResourceFromDxgi(p->hSurfaceToPresent);
    VC7_UMD_RESOURCE *dst = ResourceFromDxgi(p->hDstResource);
    return PresentCommon(dev, src, p->SrcSubResourceIndex, dst, p->DstSubResourceIndex,
                         p->pDXGIContext, p->Flags, NULL, 0u);
}

static HRESULT __stdcall Vc7DxgiPresent1(DXGI_DDI_ARG_PRESENT1 *p)
{
    if (!p) return E_INVALIDARG;
    VC7_UMD_DEVICE *dev = DeviceFromDxgi(p->hDevice);
    VC7_UMD_RESOURCE *src = NULL;
    UINT32 srcSub = 0u;
    if (p->SurfacesToPresent > 0u && p->phSurfacesToPresent) {
        src    = ResourceFromDxgi(p->phSurfacesToPresent[0].hSurface);
        srcSub = p->phSurfacesToPresent[0].SubResourceIndex;
    }
    VC7_UMD_RESOURCE *dst = ResourceFromDxgi(p->hDstResource);
    p->BackBufferMultiplicity = 1u;
    return PresentCommon(dev, src, srcSub, dst, p->DstSubResourceIndex,
                         p->pDXGIContext, p->Flags, p->pDirtyRects, p->DirtyRects);
}

static HRESULT __stdcall Vc7DxgiPresent1_6_1(DXGI1_6_1_DDI_ARG_PRESENT *p)
{
    if (!p) return E_INVALIDARG;
    VC7_UMD_DEVICE *dev = DeviceFromDxgi(p->hDevice);
    VC7_UMD_RESOURCE *src = NULL;
    UINT32 srcSub = 0u;
    if (p->SurfacesToPresent > 0u && p->phSurfacesToPresent) {
        src    = ResourceFromDxgi(p->phSurfacesToPresent[0].hSurface);
        srcSub = p->phSurfacesToPresent[0].SubResourceIndex;
    }
    VC7_UMD_RESOURCE *dst = ResourceFromDxgi(p->hDstResource);
    p->BackBufferMultiplicity = 1u;
    return PresentCommon(dev, src, srcSub, dst, p->DstSubResourceIndex,
                         p->pDXGIContext, p->Flags, p->pDirtyRects, p->DirtyRects);
}

static HRESULT __stdcall Vc7DxgiBlt(DXGI_DDI_ARG_BLT *p)
{
    if (!p) return E_INVALIDARG;
    VC7_UMD_DEVICE *dev   = DeviceFromDxgi(p->hDevice);
    VC7_UMD_RESOURCE *dst = ResourceFromDxgi(p->hDstResource);
    VC7_UMD_RESOURCE *src = ResourceFromDxgi(p->hSrcResource);
    if (!dev || !dst || !src) {
        return E_INVALIDARG;
    }

    D3D10_DDI_RECT dRect;
    dRect.left   = (LONG)p->DstLeft;
    dRect.top    = (LONG)p->DstTop;
    dRect.right  = (LONG)p->DstRight;
    dRect.bottom = (LONG)p->DstBottom;

    BOOL linear = (p->Flags.Stretch != 0u);
    BOOL raw    = (p->Flags.Convert == 0u);

    HRESULT hr = Vc7UmdGpuBlitSubresource(
        dev, dst, p->DstSubresource, &dRect, src, p->SrcSubresource, NULL,
        p->Rotate, linear, raw);
    if (SUCCEEDED(hr) && p->Flags.Present) {
        hr = Vc7UmdFlushCommandStream(dev, FALSE);
    }
    return hr;
}

static HRESULT __stdcall Vc7DxgiBlt1(DXGI_DDI_ARG_BLT1 *p)
{
    if (!p) return E_INVALIDARG;
    VC7_UMD_DEVICE *dev   = DeviceFromDxgi(p->hDevice);
    VC7_UMD_RESOURCE *dst = ResourceFromDxgi(p->hDstResource);
    VC7_UMD_RESOURCE *src = ResourceFromDxgi(p->hSrcResource);
    if (!dev || !dst || !src) {
        return E_INVALIDARG;
    }

    D3D10_DDI_RECT dRect;
    dRect.left   = (LONG)p->DstLeft;
    dRect.top    = (LONG)p->DstTop;
    dRect.right  = (LONG)p->DstRight;
    dRect.bottom = (LONG)p->DstBottom;

    D3D10_DDI_RECT sRect;
    sRect.left   = (LONG)p->SrcLeft;
    sRect.top    = (LONG)p->SrcTop;
    sRect.right  = (LONG)p->SrcRight;
    sRect.bottom = (LONG)p->SrcBottom;

    BOOL linear = (p->Flags.Stretch != 0u) ||
                  ((sRect.right - sRect.left) != (dRect.right - dRect.left)) ||
                  ((sRect.bottom - sRect.top) != (dRect.bottom - dRect.top));
    BOOL raw    = (p->Flags.Convert == 0u);

    HRESULT hr = Vc7UmdGpuBlitSubresource(
        dev, dst, p->DstSubresource, &dRect, src, p->SrcSubresource, &sRect,
        p->Rotate, linear, raw);
    if (SUCCEEDED(hr) && p->Flags.Present) {
        hr = Vc7UmdFlushCommandStream(dev, FALSE);
    }
    return hr;
}

static HRESULT __stdcall Vc7DxgiRotateResourceIdentities(DXGI_DDI_ARG_ROTATE_RESOURCE_IDENTITIES *p)
{
    if (!p) return E_INVALIDARG;
    VC7_UMD_DEVICE *dev = DeviceFromDxgi(p->hDevice);
    if (!dev) return E_INVALIDARG;
    if (p->Resources < 2u || !p->pResources) {
        return S_OK;
    }

    /* Flush any pending clears & active TBDR pass referencing any participating buffer FIRST */
    for (UINT i = 0u; i < p->Resources; ++i) {
        VC7_UMD_RESOURCE *r = ResourceFromDxgi(p->pResources[i]);
        if (!r) {
            return E_INVALIDARG;
        }
        Vc7UmdMaterializePendingClear(dev, r);
        Vc7UmdEndPassIfReferencing(dev, r);
        if (r->ArenaRenamed) {
            (void)Vc7UmdPromoteArenaRenamedToBo(dev, r);
        }
    }

    /*
     * Rotate underlying GPU allocations: res[0] <- res[1] <- ... <- res[N-1] <- old res[0]
     * Preserve each slot's hRTResource handle while swapping all BO/layout/shadow/HEVC/fence identities!
     */
    auto CopyRotatableFields = [](VC7_UMD_RESOURCE *dst, const VC7_UMD_RESOURCE *src) {
        dst->hKMResource             = src->hKMResource;
        dst->RowPitch                = src->RowPitch;
        dst->DepthPitch              = src->DepthPitch;
        dst->SizeBytes               = src->SizeBytes;
        dst->IsPrimary               = src->IsPrimary;
        dst->IsLinear                = src->IsLinear;
        dst->VidPnSourceId           = src->VidPnSourceId;
        dst->Bo                      = src->Bo;
        dst->ActiveGpuVa             = src->ActiveGpuVa;
        dst->ActiveCpuPtr            = src->ActiveCpuPtr;
        dst->ActiveRingSlot          = src->ActiveRingSlot;
        dst->ArenaRenamed            = src->ArenaRenamed;
        dst->KeepBoLocked            = src->KeepBoLocked;
        dst->ShadowUifBo             = src->ShadowUifBo;
        dst->ShadowUifLayout         = src->ShadowUifLayout;
        dst->ShadowPlane1UifLayout   = src->ShadowPlane1UifLayout;
        dst->ShadowPlane1OffsetBytes = src->ShadowPlane1OffsetBytes;
        dst->ShadowUifValid          = src->ShadowUifValid;
        dst->ShadowUifDirty          = src->ShadowUifDirty;
        dst->ShadowUifRefreshedSeq   = src->ShadowUifRefreshedSeq;
        dst->ShadowLinearMirror      = src->ShadowLinearMirror;
        dst->ShadowLinearMirrorBytes = src->ShadowLinearMirrorBytes;
        dst->Plane1OffsetBytes       = src->Plane1OffsetBytes;
        dst->Plane1PitchBytes        = src->Plane1PitchBytes;
        dst->TilingMode              = src->TilingMode;
        dst->SandCol128StrideRows    = src->SandCol128StrideRows;
        dst->SandUvCol128StrideRows  = src->SandUvCol128StrideRows;
        dst->SandSliceBindBytes      = src->SandSliceBindBytes;
        dst->SandSwapMetaPage4K      = src->SandSwapMetaPage4K;
        dst->RuntimeSandUvOffBytes   = src->RuntimeSandUvOffBytes;
        dst->RuntimeSandWriteSeq     = src->RuntimeSandWriteSeq;
        dst->RuntimeSand128Active    = src->RuntimeSand128Active;
        dst->LinearBoStaleFromUif    = src->LinearBoStaleFromUif;
        dst->Yuy2ScanoutDirty        = src->Yuy2ScanoutDirty;
        dst->IsHevcDpb               = src->IsHevcDpb;
        dst->HevcAllocSlot           = src->HevcAllocSlot;
        dst->LastHevcContext         = src->LastHevcContext;
        dst->LastHevcFence           = src->LastHevcFence;
        dst->LastHevcFenceCpuVa      = src->LastHevcFenceCpuVa;
        dst->LastHevcWriteFence      = src->LastHevcWriteFence;
        memcpy(dst->SliceHevcFence, src->SliceHevcFence, sizeof(dst->SliceHevcFence));
        memcpy(dst->SliceWriteGen, src->SliceWriteGen, sizeof(dst->SliceWriteGen));
        dst->ShadowUifCachedSlice    = src->ShadowUifCachedSlice;
        dst->ShadowUifCachedGen      = src->ShadowUifCachedGen;
        dst->ShadowUifSingleSlice    = src->ShadowUifSingleSlice;
        dst->Layout                  = src->Layout;
        dst->AllocPriv               = src->AllocPriv;
        dst->LastWriteFence          = src->LastWriteFence;
        dst->LastReadFence           = src->LastReadFence;
        dst->LastWrittenPassId       = src->LastWrittenPassId;
        dst->StencilNonZero          = src->StencilNonZero;
        dst->CpuCacheDirty           = src->CpuCacheDirty;
        dst->GpuWroteNeedsCacheInval = src->GpuWroteNeedsCacheInval;
        dst->DirtySubresource        = src->DirtySubresource;
    };

    VC7_UMD_RESOURCE saved0;
    memset(&saved0, 0, sizeof(saved0));
    CopyRotatableFields(&saved0, ResourceFromDxgi(p->pResources[0]));

    for (UINT i = 0u; i + 1u < p->Resources; ++i) {
        VC7_UMD_RESOURCE *dst = ResourceFromDxgi(p->pResources[i]);
        VC7_UMD_RESOURCE *src = ResourceFromDxgi(p->pResources[i + 1u]);
        CopyRotatableFields(dst, src);
    }

    VC7_UMD_RESOURCE *rLast = ResourceFromDxgi(p->pResources[p->Resources - 1u]);
    CopyRotatableFields(rLast, &saved0);

    dev->DirtyFlags |= (VC7_DIRTY_RT | VC7_DIRTY_SRV);
    return S_OK;
}

static HRESULT __stdcall Vc7DxgiResolveSharedResource(DXGI_DDI_ARG_RESOLVESHAREDRESOURCE *p)
{
    if (!p) return E_INVALIDARG;
    VC7_UMD_DEVICE *dev   = DeviceFromDxgi(p->hDevice);
    VC7_UMD_RESOURCE *res = ResourceFromDxgi(p->hResource);
    if (!dev) return E_INVALIDARG;
    if (res) {
        res->ShadowUifDirty        = TRUE;
        res->ShadowUifRefreshedSeq = 0ull;
        Vc7UmdMaterializePendingClear(dev, res);
        Vc7UmdEndPassIfReferencing(dev, res);
    }
    return Vc7UmdFlushCommandStream(dev, FALSE);
}

static HRESULT __stdcall Vc7DxgiGetGammaCaps(DXGI_DDI_ARG_GET_GAMMA_CONTROL_CAPS *p)
{
    if (!p || !p->pGammaCapabilities) {
        return E_INVALIDARG;
    }
    DXGI_GAMMA_CONTROL_CAPABILITIES *caps = p->pGammaCapabilities;
    memset(caps, 0, sizeof(*caps));
    caps->ScaleAndOffsetSupported = FALSE;
    caps->MaxConvertedValue       = 1.0f;
    caps->MinConvertedValue       = 0.0f;
    caps->NumGammaControlPoints   = 1025u;
    for (UINT i = 0u; i < 1025u; ++i) {
        caps->ControlPointPositions[i] = (FLOAT)i / 1024.0f;
    }
    return S_OK;
}

static HRESULT __stdcall Vc7DxgiSetDisplayMode(DXGI_DDI_ARG_SETDISPLAYMODE *p)
{
    if (!p) return E_INVALIDARG;
    VC7_UMD_DEVICE   *dev = DeviceFromDxgi(p->hDevice);
    VC7_UMD_RESOURCE *res = ResourceFromDxgi(p->hResource);
    if (!dev) return E_INVALIDARG;

    if (res) {
        Vc7UmdMaterializePendingClear(dev, res);
    }
    (void)Vc7UmdEndPass(dev);
    (void)Vc7UmdFlushCommandStream(dev, FALSE);

    if (dev->KTCallbacks.pfnSetDisplayModeCb && res && res->Bo.hAllocation) {
        D3DDDICB_SETDISPLAYMODE sdm;
        memset(&sdm, 0, sizeof(sdm));
        sdm.hPrimaryAllocation = res->Bo.hAllocation;
        return dev->KTCallbacks.pfnSetDisplayModeCb(dev->hRTDevice.handle, &sdm);
    }
    return S_OK;
}

static HRESULT __stdcall Vc7DxgiSetResourcePriority(DXGI_DDI_ARG_SETRESOURCEPRIORITY *p)
{
    if (!p) return E_INVALIDARG;
    VC7_UMD_DEVICE *dev   = DeviceFromDxgi(p->hDevice);
    VC7_UMD_RESOURCE *res = ResourceFromDxgi(p->hResource);
    if (!dev || !res) {
        return E_INVALIDARG;
    }
    if (dev->KTCallbacks.pfnSetPriorityCb && res->Bo.hAllocation) {
        D3DDDICB_SETPRIORITY sp;
        memset(&sp, 0, sizeof(sp));
        sp.NumAllocations = 1u;
        sp.HandleList     = &res->Bo.hAllocation;
        sp.pPriorities    = &p->Priority;
        (void)dev->KTCallbacks.pfnSetPriorityCb(dev->hRTDevice.handle, &sp);
    }
    return S_OK;
}

static HRESULT __stdcall Vc7DxgiQueryResourceResidency(DXGI_DDI_ARG_QUERYRESOURCERESIDENCY *p)
{
    if (!p || !p->pStatus) {
        return E_INVALIDARG;
    }
    for (SIZE_T i = 0; i < p->Resources; ++i) {
        VC7_UMD_RESOURCE *res = p->pResources ? ResourceFromDxgi(p->pResources[i]) : NULL;
        p->pStatus[i] = (res && res->Bo.Resident)
            ? DXGI_DDI_RESIDENCY_FULLY_RESIDENT
            : DXGI_DDI_RESIDENCY_RESIDENT_IN_SHARED_MEMORY;
    }
    return S_OK;
}

static HRESULT __stdcall Vc7DxgiOfferResources(DXGI_DDI_ARG_OFFERRESOURCES *p)
{
    (void)p;
    return S_OK;
}

static HRESULT __stdcall Vc7DxgiOfferResources1(DXGI_DDI_ARG_OFFERRESOURCES1 *p)
{
    (void)p;
    return S_OK;
}

static HRESULT __stdcall Vc7DxgiReclaimResources(DXGI_DDI_ARG_RECLAIMRESOURCES *p)
{
    if (p && p->pDiscarded) {
        for (UINT i = 0u; i < p->Resources; ++i) {
            p->pDiscarded[i] = FALSE;
        }
    }
    return S_OK;
}

static HRESULT __stdcall Vc7DxgiReclaimResources1(DXGI_DDI_ARG_RECLAIMRESOURCES1 *p)
{
    if (p && p->pResults) {
        for (UINT i = 0u; i < p->Resources; ++i) {
            p->pResults[i] = D3DDDI_RECLAIM_RESULT_OK;
        }
    }
    return S_OK;
}

static BOOL IsMpo3EnabledOnAdapter(const VC7_UMD_DEVICE *Dev)
{
    return (Dev != NULL && Dev->Adapter != NULL &&
            (Dev->Adapter->Info.FeatureFlags & VC7_FEAT_HVS6_MPO_NV12_P010) != 0UL)
        ? TRUE : FALSE;
}

static HRESULT __stdcall Vc7DxgiGetMpoCaps(DXGI_DDI_ARG_GETMULTIPLANEOVERLAYCAPS *p)
{
    if (!p) return E_INVALIDARG;
    VC7_UMD_DEVICE *dev = DeviceFromDxgi(p->hDevice);
    if (!dev) return E_INVALIDARG;
    if (!IsMpo3EnabledOnAdapter(dev)) {
        p->MultiplaneOverlayCaps.MaxPlanes           = 0u;
        p->MultiplaneOverlayCaps.NumCapabilityGroups = 0u;
        return E_NOTIMPL;
    }
    p->MultiplaneOverlayCaps.MaxPlanes           = 3u;
    p->MultiplaneOverlayCaps.NumCapabilityGroups = 2u;
    return S_OK;
}

static HRESULT __stdcall Vc7DxgiGetMpoGroupCaps(DXGI_DDI_ARG_GETMULTIPLANEOVERLAYGROUPCAPS *p)
{
    if (!p) return E_INVALIDARG;
    VC7_UMD_DEVICE *dev = DeviceFromDxgi(p->hDevice);
    if (!dev) return E_INVALIDARG;
    if (!IsMpo3EnabledOnAdapter(dev)) {
        return E_NOTIMPL;
    }

    const UINT baseCaps =
        DXGI_DDI_MULTIPLANE_OVERLAY_FEATURE_CAPS_VERTICAL_FLIP |
        DXGI_DDI_MULTIPLANE_OVERLAY_FEATURE_CAPS_HORIZONTAL_FLIP |
        DXGI_DDI_MULTIPLANE_OVERLAY_FEATURE_CAPS_RGB |
        DXGI_DDI_MULTIPLANE_OVERLAY_FEATURE_CAPS_BILINEAR_FILTER |
        DXGI_DDI_MULTIPLANE_OVERLAY_FEATURE_CAPS_HIGH_FILTER |
        DXGI_DDI_MULTIPLANE_OVERLAY_FEATURE_CAPS_SHARED;

    if (p->GroupIndex == 0u) {
        p->MultiplaneOverlayGroupCaps.NumPlanes        = 2u;
        p->MultiplaneOverlayGroupCaps.MaxStretchFactor = 4.0f;
        p->MultiplaneOverlayGroupCaps.MaxShrinkFactor  = 0.125f;
        p->MultiplaneOverlayGroupCaps.OverlayCaps      = baseCaps;
        p->MultiplaneOverlayGroupCaps.StereoCaps       = 0u;
        return S_OK;
    }
    if (p->GroupIndex == 1u) {
        p->MultiplaneOverlayGroupCaps.NumPlanes        = 1u;
        p->MultiplaneOverlayGroupCaps.MaxStretchFactor = 4.0f;
        p->MultiplaneOverlayGroupCaps.MaxShrinkFactor  = 0.125f;
        p->MultiplaneOverlayGroupCaps.OverlayCaps      = baseCaps | DXGI_DDI_MULTIPLANE_OVERLAY_FEATURE_CAPS_YUV;
        p->MultiplaneOverlayGroupCaps.StereoCaps       = 0u;
        return S_OK;
    }
    return E_INVALIDARG;
}

static HRESULT __stdcall Vc7DxgiPresentMpo(DXGI_DDI_ARG_PRESENTMULTIPLANEOVERLAY *p)
{
    if (!p) return E_INVALIDARG;
    VC7_UMD_DEVICE *dev = DeviceFromDxgi(p->hDevice);
    if (!dev) return E_INVALIDARG;
    if (!IsMpo3EnabledOnAdapter(dev)) {
        return E_NOTIMPL;
    }

    DXGIDDICB_PRESENT_MULTIPLANE_OVERLAY cb;
    memset(&cb, 0, sizeof(cb));
    cb.pDXGIContext = p->pDXGIContext;
    cb.hContext     = dev->hContext;

    for (UINT i = 0u; i < p->PresentPlaneCount && p->pPresentPlanes != NULL; ++i) {
        if (!p->pPresentPlanes[i].Enabled) {
            continue;
        }
        VC7_UMD_RESOURCE *res = ResourceFromDxgi(p->pPresentPlanes[i].hResource);
        if (res) {
            Vc7UmdMaterializePendingClear(dev, res);
            if (res->DxgiFormat == DXGI_FORMAT_YUY2 && res->Plane1OffsetBytes > 0u && res->Yuy2ScanoutDirty) {
                (void)Vc7UmdSyncYuy2MpoScanout(dev, res);
            }
            if (res->LastHevcFence != 0 && res->LastHevcWriteFence > 0ull) {
                (void)Vc7UmdWaitHevcFenceCpu(dev, res, p->pPresentPlanes[i].SubResourceIndex);
            }
            if (cb.AllocationInfoCount < DXGI_DDI_MAX_MULTIPLANE_OVERLAY_ALLOCATIONS &&
                res->Bo.hAllocation != 0) {
                cb.AllocationInfo[cb.AllocationInfoCount].PresentAllocation = res->Bo.hAllocation;
                cb.AllocationInfo[cb.AllocationInfoCount].SubResourceIndex  = p->pPresentPlanes[i].SubResourceIndex;
                cb.AllocationInfoCount++;
            }
        }
    }

    (void)Vc7UmdEndPass(dev);
    Vc7UmdFlushAllPendingClears(dev);
    HRESULT hrFlush = Vc7UmdFlushCommandStream(dev, FALSE);
    if (FAILED(hrFlush)) {
        return hrFlush;
    }

    if (!dev->HasDXGICallbacks || !dev->DXGICallbacks.pfnPresentMultiplaneOverlayCb) {
        return S_OK;
    }
    return dev->DXGICallbacks.pfnPresentMultiplaneOverlayCb(dev->hRTDevice.handle, &cb);
}

static HRESULT PresentMpo1Common(
    VC7_UMD_DEVICE *Dev,
    VOID *pDXGIContext,
    UINT PresentPlaneCount,
    const DXGI_DDI_PRESENT_MULTIPLANE_OVERLAY1 *pPresentPlanes)
{
    if (!Dev) return E_INVALIDARG;
    if (!IsMpo3EnabledOnAdapter(Dev)) {
        return E_NOTIMPL;
    }
    if (PresentPlaneCount > DXGI_DDI_MAX_MULTIPLANE_OVERLAY_ALLOCATIONS) {
        return E_INVALIDARG;
    }

    DXGIDDI_MULTIPLANE_OVERLAY_PLANE_INFO  planeInfos[DXGI_DDI_MAX_MULTIPLANE_OVERLAY_ALLOCATIONS];
    DXGIDDI_MULTIPLANE_OVERLAY_PLANE_INFO *pPlaneInfos[DXGI_DDI_MAX_MULTIPLANE_OVERLAY_ALLOCATIONS];
    HANDLE                                 ctxHandles[DXGI_DDI_MAX_MULTIPLANE_OVERLAY_ALLOCATIONS][2];
    D3DKMT_HANDLE                          allocHandles[DXGI_DDI_MAX_MULTIPLANE_OVERLAY_ALLOCATIONS];
    BOOL canAsyncMpo1 = (Dev->HasDXGICallbacks &&
                         Dev->Interface >= D3DWDDM2_2_DDI_INTERFACE_VERSION &&
                         Dev->DXGICallbacks.pfnPresentMultiplaneOverlay1Cb != NULL);
    memset(planeInfos, 0, sizeof(planeInfos));
    memset(ctxHandles, 0, sizeof(ctxHandles));

    for (UINT i = 0u; i < PresentPlaneCount && pPresentPlanes != NULL; ++i) {
        pPlaneInfos[i] = &planeInfos[i];
        if (!pPresentPlanes[i].Enabled) {
            continue;
        }
        VC7_UMD_RESOURCE *res = ResourceFromDxgi(pPresentPlanes[i].hResource);
        if (res) {
            UINT32 subIdx = pPresentPlanes[i].SubResourceIndex;
            BOOL attachHevcCtx = FALSE;
            Vc7UmdMaterializePendingClear(Dev, res);
            if (res->DxgiFormat == DXGI_FORMAT_YUY2 && res->Plane1OffsetBytes > 0u && res->Yuy2ScanoutDirty) {
                (void)Vc7UmdSyncYuy2MpoScanout(Dev, res);
            }
            if (res->LastHevcFence != 0 && res->LastHevcWriteFence > 0ull) {
                UINT64 targetVal = (subIdx < VC7_UMD_MAX_HEVC_DPB_SLICES)
                    ? res->SliceHevcFence[subIdx]
                    : res->LastHevcWriteFence;
                BOOL hevcPending = (targetVal > 0ull) &&
                                   (!res->LastHevcFenceCpuVa || *res->LastHevcFenceCpuVa < targetVal);
                if (hevcPending) {
                    if (canAsyncMpo1 && res->LastHevcContext != NULL &&
                        res->LastHevcContext != Dev->hContext) {
                        /* BD-02: Hand Node 1's hHevcContext directly to VidSch via pContextList
                         * so MPO flip queues behind Phase-2 SignalFence DMA_COMPLETED with 0 CPU spin! */
                        attachHevcCtx = TRUE;
                    } else {
                        (void)Vc7UmdWaitHevcFenceCpu(Dev, res, subIdx);
                    }
                }
            }
            if (res->Bo.hAllocation != 0) {
                ctxHandles[i][0] = Dev->hContext;
                if (attachHevcCtx) {
                    ctxHandles[i][1]          = res->LastHevcContext;
                    planeInfos[i].ContextCount = 2u;
                } else {
                    planeInfos[i].ContextCount = 1u;
                }
                allocHandles[i]               = res->Bo.hAllocation;
                planeInfos[i].pContextList    = &ctxHandles[i][0];
                planeInfos[i].pAllocationList = &allocHandles[i];
            }
        }
    }

    (void)Vc7UmdEndPass(Dev);
    Vc7UmdFlushAllPendingClears(Dev);
    HRESULT hrFlush = Vc7UmdFlushCommandStream(Dev, FALSE);
    if (FAILED(hrFlush)) {
        return hrFlush;
    }

    if (!Dev->HasDXGICallbacks) {
        return S_OK;
    }

    if (Dev->Interface >= D3DWDDM2_2_DDI_INTERFACE_VERSION &&
        Dev->DXGICallbacks.pfnPresentMultiplaneOverlay1Cb != NULL) {
        DXGIDDICB_PRESENT_MULTIPLANE_OVERLAY1 cb1;
        memset(&cb1, 0, sizeof(cb1));
        cb1.pDXGIContext      = pDXGIContext;
        cb1.PresentPlaneCount = (DWORD)PresentPlaneCount;
        cb1.ppPresentPlanes   = (PresentPlaneCount > 0u) ? pPlaneInfos : NULL;
        return Dev->DXGICallbacks.pfnPresentMultiplaneOverlay1Cb(Dev->hRTDevice.handle, &cb1);
    }

    if (Dev->DXGICallbacks.pfnPresentMultiplaneOverlayCb != NULL) {
        DXGIDDICB_PRESENT_MULTIPLANE_OVERLAY cb;
        memset(&cb, 0, sizeof(cb));
        cb.pDXGIContext = pDXGIContext;
        cb.hContext     = Dev->hContext;
        for (UINT i = 0u; i < PresentPlaneCount && pPresentPlanes != NULL; ++i) {
            if (pPresentPlanes[i].Enabled && planeInfos[i].ContextCount > 0u) {
                cb.AllocationInfo[cb.AllocationInfoCount].PresentAllocation = allocHandles[i];
                cb.AllocationInfo[cb.AllocationInfoCount].SubResourceIndex  = pPresentPlanes[i].SubResourceIndex;
                cb.AllocationInfoCount++;
            }
        }
        return Dev->DXGICallbacks.pfnPresentMultiplaneOverlayCb(Dev->hRTDevice.handle, &cb);
    }

    return S_OK;
}

static HRESULT __stdcall Vc7DxgiPresentMpo1(DXGI_DDI_ARG_PRESENTMULTIPLANEOVERLAY1 *p)
{
    if (!p) return E_INVALIDARG;
    VC7_UMD_DEVICE *dev = DeviceFromDxgi(p->hDevice);
    return PresentMpo1Common(dev, p->pDXGIContext, p->PresentPlaneCount, p->pPresentPlanes);
}

static HRESULT __stdcall Vc7DxgiPresentMpo1_6_1(DXGI1_6_1_DDI_ARG_PRESENTMULTIPLANEOVERLAY *p)
{
    if (!p) return E_INVALIDARG;
    VC7_UMD_DEVICE *dev = DeviceFromDxgi(p->hDevice);
    return PresentMpo1Common(dev, p->pDXGIContext, p->PresentPlaneCount, p->pPresentPlanes);
}

static HRESULT __stdcall Vc7DxgiCheckPresentDuration(DXGI_DDI_ARG_CHECKPRESENTDURATIONSUPPORT *p)
{
    if (!p) return E_INVALIDARG;
    VC7_UMD_DEVICE *dev = DeviceFromDxgi(p->hDevice);
    if (dev && IsMpo3EnabledOnAdapter(dev) && p->DesiredPresentDuration > 0u) {
        /* Standard 60 Hz scanout interval (166667 x 100 ns) */
        p->ClosestSmallerDuration = 166667u;
        p->ClosestLargerDuration  = 166667u;
    } else {
        p->ClosestSmallerDuration = 0u;
        p->ClosestLargerDuration  = 0u;
    }
    return S_OK;
}

static HRESULT __stdcall Vc7DxgiTrimResidencySet(DXGI_DDI_ARG_TRIMRESIDENCYSET *p)
{
    if (p) {
        VC7_UMD_DEVICE *dev = DeviceFromDxgi(p->hDevice);
        if (dev && dev->RingInitialized && dev->Ring[dev->CurRingSlot].PacketCount > 0u) {
            (void)Vc7UmdFlushCommandStream(dev, FALSE);
        }
    }
    return S_OK;
}

static HRESULT __stdcall Vc7DxgiCheckMpoColorSpace(DXGI_DDI_ARG_CHECKMULTIPLANEOVERLAYCOLORSPACESUPPORT *p)
{
    if (!p) return E_INVALIDARG;
    p->Supported = FALSE;
    VC7_UMD_DEVICE *dev = DeviceFromDxgi(p->hDevice);
    if (!dev || !IsMpo3EnabledOnAdapter(dev)) {
        return S_OK;
    }

    switch (p->Format) {
    case DXGI_FORMAT_B8G8R8A8_UNORM:
    case DXGI_FORMAT_B8G8R8X8_UNORM:
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
    case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB:
    case DXGI_FORMAT_R8G8B8A8_UNORM:
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
        if (p->ColorSpace == D3DDDI_COLOR_SPACE_RGB_FULL_G22_NONE_P709 ||
            p->ColorSpace == D3DDDI_COLOR_SPACE_RGB_STUDIO_G22_NONE_P709 ||
            p->ColorSpace == D3DDDI_COLOR_SPACE_RGB_FULL_G22_NONE_P2020) {
            p->Supported = TRUE;
        }
        break;
    case DXGI_FORMAT_NV12:
    case DXGI_FORMAT_P010:
        switch (p->ColorSpace) {
        case D3DDDI_COLOR_SPACE_YCBCR_FULL_G22_NONE_P709_X601:
        case D3DDDI_COLOR_SPACE_YCBCR_STUDIO_G22_LEFT_P601:
        case D3DDDI_COLOR_SPACE_YCBCR_FULL_G22_LEFT_P601:
        case D3DDDI_COLOR_SPACE_YCBCR_STUDIO_G22_LEFT_P709:
        case D3DDDI_COLOR_SPACE_YCBCR_FULL_G22_LEFT_P709:
        case D3DDDI_COLOR_SPACE_YCBCR_STUDIO_G22_LEFT_P2020:
        case D3DDDI_COLOR_SPACE_YCBCR_FULL_G22_LEFT_P2020:
        case D3DDDI_COLOR_SPACE_YCBCR_STUDIO_G22_TOPLEFT_P2020:
        case D3DDDI_COLOR_SPACE_YCBCR_STUDIO_G24_LEFT_P709:
        case D3DDDI_COLOR_SPACE_YCBCR_STUDIO_G24_LEFT_P2020:
        case D3DDDI_COLOR_SPACE_YCBCR_STUDIO_G24_TOPLEFT_P2020:
        case D3DDDI_COLOR_SPACE_YCBCR_STUDIO_G2084_LEFT_P2020:
        case D3DDDI_COLOR_SPACE_YCBCR_STUDIO_G2084_TOPLEFT_P2020:
            p->Supported = TRUE;
            break;
        default:
            break;
        }
        break;
    default:
        break;
    }
    return S_OK;
}

static HRESULT __stdcall Vc7DxgiReserved(void *p)
{
    (void)p;
    return E_NOTIMPL;
}

} /* anonymous namespace */

extern "C" VOID Vc7UmdPopulateDxgiBaseFuncs(D3D10DDIARG_CREATEDEVICE *pCreateData)
{
    if (!pCreateData || !pCreateData->DXGIBaseDDI.pDXGIDDIBaseFunctions) {
        return;
    }

    UINT iface = pCreateData->Interface;
    UINT ver   = pCreateData->Version;
    (void)ver;

    if (iface >= D3DWDDM2_2_DDI_INTERFACE_VERSION &&
        pCreateData->DXGIBaseDDI.pDXGIDDIBaseFunctions6_1) {
        DXGI1_6_1_DDI_BASE_FUNCTIONS *dx = pCreateData->DXGIBaseDDI.pDXGIDDIBaseFunctions6_1;
        dx->pfnPresent                                = Vc7DxgiPresent;
        dx->pfnGetGammaCaps                           = Vc7DxgiGetGammaCaps;
        dx->pfnSetDisplayMode                         = Vc7DxgiSetDisplayMode;
        dx->pfnSetResourcePriority                    = Vc7DxgiSetResourcePriority;
        dx->pfnQueryResourceResidency                 = Vc7DxgiQueryResourceResidency;
        dx->pfnRotateResourceIdentities               = Vc7DxgiRotateResourceIdentities;
        dx->pfnBlt                                    = Vc7DxgiBlt;
        dx->pfnResolveSharedResource                  = Vc7DxgiResolveSharedResource;
        dx->pfnBlt1                                   = Vc7DxgiBlt1;
        dx->pfnOfferResources1                        = Vc7DxgiOfferResources1;
        dx->pfnReclaimResources                       = Vc7DxgiReclaimResources;
        dx->pfnGetMultiplaneOverlayCaps               = Vc7DxgiGetMpoCaps;
        dx->pfnGetMultiplaneOverlayGroupCaps          = Vc7DxgiGetMpoGroupCaps;
        dx->pfnReserved1                              = Vc7DxgiReserved;
        dx->pfnPresentMultiplaneOverlay               = Vc7DxgiPresentMpo;
        dx->pfnReserved2                              = Vc7DxgiReserved;
        dx->pfnPresent1                               = Vc7DxgiPresent1_6_1;
        dx->pfnCheckPresentDurationSupport            = Vc7DxgiCheckPresentDuration;
        dx->pfnTrimResidencySet                       = Vc7DxgiTrimResidencySet;
        dx->pfnCheckMultiplaneOverlayColorSpaceSupport = Vc7DxgiCheckMpoColorSpace;
        dx->pfnPresentMultiplaneOverlay1              = Vc7DxgiPresentMpo1_6_1;
        dx->pfnReclaimResources1                      = Vc7DxgiReclaimResources1;
    } else if (IS_DXGI1_5_BASE_FUNCTIONS(iface, ver) &&
               pCreateData->DXGIBaseDDI.pDXGIDDIBaseFunctions6) {
        DXGI1_5_DDI_BASE_FUNCTIONS *dx = pCreateData->DXGIBaseDDI.pDXGIDDIBaseFunctions6;
        dx->pfnPresent                                = Vc7DxgiPresent;
        dx->pfnGetGammaCaps                           = Vc7DxgiGetGammaCaps;
        dx->pfnSetDisplayMode                         = Vc7DxgiSetDisplayMode;
        dx->pfnSetResourcePriority                    = Vc7DxgiSetResourcePriority;
        dx->pfnQueryResourceResidency                 = Vc7DxgiQueryResourceResidency;
        dx->pfnRotateResourceIdentities               = Vc7DxgiRotateResourceIdentities;
        dx->pfnBlt                                    = Vc7DxgiBlt;
        dx->pfnResolveSharedResource                  = Vc7DxgiResolveSharedResource;
        dx->pfnBlt1                                   = Vc7DxgiBlt1;
        dx->pfnOfferResources1                        = Vc7DxgiOfferResources1;
        dx->pfnReclaimResources                       = Vc7DxgiReclaimResources;
        dx->pfnGetMultiplaneOverlayCaps               = Vc7DxgiGetMpoCaps;
        dx->pfnGetMultiplaneOverlayGroupCaps          = Vc7DxgiGetMpoGroupCaps;
        dx->pfnReserved1                              = Vc7DxgiReserved;
        dx->pfnPresentMultiplaneOverlay               = Vc7DxgiPresentMpo;
        dx->pfnReserved2                              = Vc7DxgiReserved;
        dx->pfnPresent1                               = Vc7DxgiPresent1;
        dx->pfnCheckPresentDurationSupport            = Vc7DxgiCheckPresentDuration;
        dx->pfnTrimResidencySet                       = Vc7DxgiTrimResidencySet;
        dx->pfnCheckMultiplaneOverlayColorSpaceSupport = Vc7DxgiCheckMpoColorSpace;
        dx->pfnPresentMultiplaneOverlay1              = Vc7DxgiPresentMpo1;
        dx->pfnReclaimResources1                      = Vc7DxgiReclaimResources1;
    } else if (IS_DXGI1_4_BASE_FUNCTIONS(iface, ver) &&
               pCreateData->DXGIBaseDDI.pDXGIDDIBaseFunctions5) {
        DXGI1_4_DDI_BASE_FUNCTIONS *dx = pCreateData->DXGIBaseDDI.pDXGIDDIBaseFunctions5;
        dx->pfnPresent                                = Vc7DxgiPresent;
        dx->pfnGetGammaCaps                           = Vc7DxgiGetGammaCaps;
        dx->pfnSetDisplayMode                         = Vc7DxgiSetDisplayMode;
        dx->pfnSetResourcePriority                    = Vc7DxgiSetResourcePriority;
        dx->pfnQueryResourceResidency                 = Vc7DxgiQueryResourceResidency;
        dx->pfnRotateResourceIdentities               = Vc7DxgiRotateResourceIdentities;
        dx->pfnBlt                                    = Vc7DxgiBlt;
        dx->pfnResolveSharedResource                  = Vc7DxgiResolveSharedResource;
        dx->pfnBlt1                                   = Vc7DxgiBlt1;
        dx->pfnOfferResources                         = Vc7DxgiOfferResources;
        dx->pfnReclaimResources                       = Vc7DxgiReclaimResources;
        dx->pfnGetMultiplaneOverlayCaps               = Vc7DxgiGetMpoCaps;
        dx->pfnGetMultiplaneOverlayGroupCaps          = Vc7DxgiGetMpoGroupCaps;
        dx->pfnReserved1                              = Vc7DxgiReserved;
        dx->pfnPresentMultiplaneOverlay               = Vc7DxgiPresentMpo;
        dx->pfnReserved2                              = Vc7DxgiReserved;
        dx->pfnPresent1                               = Vc7DxgiPresent1;
        dx->pfnCheckPresentDurationSupport            = Vc7DxgiCheckPresentDuration;
        dx->pfnTrimResidencySet                       = Vc7DxgiTrimResidencySet;
        dx->pfnCheckMultiplaneOverlayColorSpaceSupport = Vc7DxgiCheckMpoColorSpace;
        dx->pfnPresentMultiplaneOverlay1              = Vc7DxgiPresentMpo1;
    } else {
        DXGI_DDI_BASE_FUNCTIONS *dx = pCreateData->DXGIBaseDDI.pDXGIDDIBaseFunctions;
        dx->pfnPresent                  = Vc7DxgiPresent;
        dx->pfnGetGammaCaps             = Vc7DxgiGetGammaCaps;
        dx->pfnSetDisplayMode           = Vc7DxgiSetDisplayMode;
        dx->pfnSetResourcePriority      = Vc7DxgiSetResourcePriority;
        dx->pfnQueryResourceResidency   = Vc7DxgiQueryResourceResidency;
        dx->pfnRotateResourceIdentities = Vc7DxgiRotateResourceIdentities;
        dx->pfnBlt                      = Vc7DxgiBlt;
    }
}
