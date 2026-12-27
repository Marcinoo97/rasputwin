/*
 * RasPutWin - HVS6 Hardware Cursor Sprite Plane (vc7_cursor.c)
 *
 * M1.3: Full 256x256 double-buffered premultiplied ARGB & Monochrome hardware
 * cursor sprite composition as a dedicated second HVS6 plane (0% CPU motion).
 * MaskedColor/XOR-invert cursors return STATUS_NOT_SUPPORTED so win32k cleanly
 * falls back to Color cursors or software composition per WDDM specification.
 *
 * Copyright (c) 2026, RasPutWin Project.
 * SPDX-License-Identifier: BSD-2-Clause-Patent
 */

#include "vc7km.h"

static ULONG
Vc7PremultiplyArgb(
    _In_ ULONG Argb
)
{
    ULONG a = (Argb >> 24) & 0xFFUL;
    ULONG r = (Argb >> 16) & 0xFFUL;
    ULONG g = (Argb >>  8) & 0xFFUL;
    ULONG b = (Argb      ) & 0xFFUL;

    if (a == 0UL) {
        return 0UL;
    }
    if (a == 255UL) {
        return Argb;
    }

    r = (r * a + 127UL) / 255UL;
    g = (g * a + 127UL) / 255UL;
    b = (b * a + 127UL) / 255UL;
    return (a << 24) | (r << 16) | (g << 8) | b;
}

static VOID
Vc7WriteRotatedCursorBuffer(
    _Inout_ PVC7_SOURCE_STATE Src,
    _In_ ULONG BackIdx
)
{
    ULONG w = Src->CursorWidth;
    ULONG h = Src->CursorHeight;
    PUCHAR dstBase = (PUCHAR)Src->CursorVirt[BackIdx];
    CONST ULONG *raw = Src->CursorRawPixels;

    if (dstBase == NULL || raw == NULL || w == 0 || h == 0 ||
        w > VC7_CURSOR_MAX_DIM || h > VC7_CURSOR_MAX_DIM) {
        return;
    }

    RtlZeroMemory(dstBase, VC7_CURSOR_BUF_BYTES);

    switch (Src->Rotation) {
    case D3DKMDT_VPPR_ROTATE90:
        for (ULONG y = 0; y < h; y++) {
            CONST ULONG *srcRow = raw + ((SIZE_T)y * VC7_CURSOR_MAX_DIM);
            for (ULONG x = 0; x < w; x++) {
                ULONG dx = y;
                ULONG dy = w - 1UL - x;
                volatile ULONG *d = (volatile ULONG *)(dstBase + ((SIZE_T)dy * VC7_CURSOR_PITCH) + ((SIZE_T)dx * 4ULL));
                *d = srcRow[x];
            }
        }
        break;
    case D3DKMDT_VPPR_ROTATE180:
        for (ULONG y = 0; y < h; y++) {
            CONST ULONG *srcRow = raw + ((SIZE_T)y * VC7_CURSOR_MAX_DIM);
            ULONG dy = h - 1UL - y;
            for (ULONG x = 0; x < w; x++) {
                ULONG dx = w - 1UL - x;
                volatile ULONG *d = (volatile ULONG *)(dstBase + ((SIZE_T)dy * VC7_CURSOR_PITCH) + ((SIZE_T)dx * 4ULL));
                *d = srcRow[x];
            }
        }
        break;
    case D3DKMDT_VPPR_ROTATE270:
        for (ULONG y = 0; y < h; y++) {
            CONST ULONG *srcRow = raw + ((SIZE_T)y * VC7_CURSOR_MAX_DIM);
            for (ULONG x = 0; x < w; x++) {
                ULONG dx = h - 1UL - y;
                ULONG dy = x;
                volatile ULONG *d = (volatile ULONG *)(dstBase + ((SIZE_T)dy * VC7_CURSOR_PITCH) + ((SIZE_T)dx * 4ULL));
                *d = srcRow[x];
            }
        }
        break;
    default:
        for (ULONG y = 0; y < h; y++) {
            CONST ULONG *srcRow = raw + ((SIZE_T)y * VC7_CURSOR_MAX_DIM);
            PUCHAR dstRow = dstBase + ((SIZE_T)y * VC7_CURSOR_PITCH);
            RtlCopyMemory(dstRow, srcRow, (SIZE_T)w * sizeof(ULONG));
        }
        break;
    }

    __dsb(_ARM64_BARRIER_SY);
    Src->CursorFrontIdx = BackIdx;
}

_Use_decl_annotations_
VOID
Vc7CursorReapplyRotation(
    PVC7_DEVICE_EXTENSION Ext,
    ULONG SourceId
)
{
    PVC7_SOURCE_STATE src;

    if (Ext == NULL || SourceId >= VC7_MAX_DISPLAY_TARGETS) {
        return;
    }
    src = &Ext->Sources[SourceId];
    if (!src->CursorHasShape || src->CursorVirt[0] == NULL || src->CursorVirt[1] == NULL ||
        src->CursorRawPixels == NULL) {
        return;
    }

    Vc7WriteRotatedCursorBuffer(src, src->CursorFrontIdx ^ 1UL);
}

static VOID
Vc7CursorRefreshAttachedTargets(
    _Inout_ PVC7_DEVICE_EXTENSION Ext,
    _In_ ULONG SourceId
)
{
    ULONG mask = Ext->Sources[SourceId].AttachedTargetMask;

    if (Ext->FullWddmMode && Ext->Started && !Ext->Removing) {
        __dmb(_ARM64_BARRIER_ISHST);
        (VOID)InterlockedOr(&Ext->PendingHvsFlipMask, (LONG)(1UL << SourceId));
        if (InterlockedCompareExchange(&Ext->InDxgkDpc, 0L, 0L) == 0L) {
            (VOID)KeInsertQueueDpc(&Ext->HvsFlipDpc, NULL, NULL);
        }
        return;
    }

    for (ULONG t = 0; t < VC7_MAX_DISPLAY_TARGETS; t++) {
        if ((mask & (1UL << t)) != 0 && Ext->Targets[t].PoweredOn && !Ext->Targets[t].DpmsOff) {
            Vc7Hvs6UpdateChannelPlanes(Ext, t, SourceId, !Ext->Sources[SourceId].Visible);
        }
    }
}

_Use_decl_annotations_
NTSTATUS
Vc7SetPointerShape(
    VOID *MiniportDeviceContext,
    CONST DXGKARG_SETPOINTERSHAPE *pSetPointerShape
)
{
    PVC7_DEVICE_EXTENSION ext = (PVC7_DEVICE_EXTENSION)MiniportDeviceContext;
    PVC7_SOURCE_STATE src;
    ULONG sid;
    ULONG w, h;
    ULONG pitch;
    CONST UCHAR *pix;

    if (ext == NULL || pSetPointerShape == NULL ||
        pSetPointerShape->VidPnSourceId >= VC7_MAX_DISPLAY_TARGETS) {
        return STATUS_INVALID_PARAMETER;
    }

    sid = pSetPointerShape->VidPnSourceId;
    src = &ext->Sources[sid];
    w   = pSetPointerShape->Width;
    h   = pSetPointerShape->Height;
    pitch = pSetPointerShape->Pitch;
    pix = (CONST UCHAR *)pSetPointerShape->pPixels;

    if (w == 0 || h == 0 || w > VC7_CURSOR_MAX_DIM || h > VC7_CURSOR_MAX_DIM || pix == NULL) {
        return STATUS_INVALID_PARAMETER;
    }

    if (src->CursorVirt[0] == NULL || src->CursorVirt[1] == NULL || src->CursorRawPixels == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    if (pSetPointerShape->Flags.Color) {
        KIRQL oldIrql;
        if (pitch < (w * 4UL)) {
            return STATUS_INVALID_PARAMETER;
        }
        KeAcquireSpinLock(&ext->HvsLock, &oldIrql);
        RtlZeroMemory(src->CursorRawPixels, VC7_CURSOR_BUF_BYTES);
        for (ULONG y = 0; y < h; y++) {
            CONST ULONG *srcRow = (CONST ULONG *)(pix + ((SIZE_T)y * pitch));
            PULONG dstRow = src->CursorRawPixels + ((SIZE_T)y * VC7_CURSOR_MAX_DIM);
            for (ULONG x = 0; x < w; x++) {
                dstRow[x] = Vc7PremultiplyArgb(srcRow[x]);
            }
        }
        src->CursorWidth    = w;
        src->CursorHeight   = h;
        src->CursorHotX     = pSetPointerShape->XHot;
        src->CursorHotY     = pSetPointerShape->YHot;
        src->CursorHasShape = TRUE;
        Vc7WriteRotatedCursorBuffer(src, src->CursorFrontIdx ^ 1UL);
        KeReleaseSpinLock(&ext->HvsLock, oldIrql);
    } else if (pSetPointerShape->Flags.Monochrome) {
        KIRQL oldIrql;
        ULONG monoStride = (w + 7UL) / 8UL;
        if (pitch < monoStride) {
            return STATUS_INVALID_PARAMETER;
        }
        /* Pre-scan for unsupported pure-XOR invert pixels BEFORE touching live CursorRawPixels */
        for (ULONG y = 0; y < h; y++) {
            CONST UCHAR *andRow = pix + ((SIZE_T)y * pitch);
            CONST UCHAR *xorRow = pix + (((SIZE_T)h + (SIZE_T)y) * pitch);
            for (ULONG x = 0; x < w; x++) {
                UCHAR maskBit = (UCHAR)(0x80U >> (x & 7UL));
                if ((andRow[x >> 3] & maskBit) != 0U && (xorRow[x >> 3] & maskBit) != 0U) {
                    return STATUS_NOT_SUPPORTED;
                }
            }
        }
        KeAcquireSpinLock(&ext->HvsLock, &oldIrql);
        RtlZeroMemory(src->CursorRawPixels, VC7_CURSOR_BUF_BYTES);
        for (ULONG y = 0; y < h; y++) {
            CONST UCHAR *andRow = pix + ((SIZE_T)y * pitch);
            CONST UCHAR *xorRow = pix + (((SIZE_T)h + (SIZE_T)y) * pitch);
            PULONG dstRow = src->CursorRawPixels + ((SIZE_T)y * VC7_CURSOR_MAX_DIM);
            for (ULONG x = 0; x < w; x++) {
                UCHAR maskBit = (UCHAR)(0x80U >> (x & 7UL));
                BOOLEAN andBit = (andRow[x >> 3] & maskBit) ? TRUE : FALSE;
                BOOLEAN xorBit = (xorRow[x >> 3] & maskBit) ? TRUE : FALSE;
                if (!andBit && !xorBit) {
                    dstRow[x] = 0xFF000000UL; /* Opaque black */
                } else if (!andBit && xorBit) {
                    dstRow[x] = 0xFFFFFFFFUL; /* Opaque white */
                } else {
                    dstRow[x] = 0x00000000UL; /* Transparent */
                }
            }
        }
        src->CursorWidth    = w;
        src->CursorHeight   = h;
        src->CursorHotX     = pSetPointerShape->XHot;
        src->CursorHotY     = pSetPointerShape->YHot;
        src->CursorHasShape = TRUE;
        Vc7WriteRotatedCursorBuffer(src, src->CursorFrontIdx ^ 1UL);
        KeReleaseSpinLock(&ext->HvsLock, oldIrql);
    } else {
        /* MaskedColor or unsupported cursor format: win32k will convert cleanly to Color */
        return STATUS_NOT_SUPPORTED;
    }

    Vc7CursorRefreshAttachedTargets(ext, sid);
    return STATUS_SUCCESS;
}

_Use_decl_annotations_
NTSTATUS
Vc7SetPointerPosition(
    VOID *MiniportDeviceContext,
    CONST DXGKARG_SETPOINTERPOSITION *pSetPointerPosition
)
{
    PVC7_DEVICE_EXTENSION ext = (PVC7_DEVICE_EXTENSION)MiniportDeviceContext;
    PVC7_SOURCE_STATE src;
    ULONG sid;

    if (ext == NULL || pSetPointerPosition == NULL ||
        pSetPointerPosition->VidPnSourceId >= VC7_MAX_DISPLAY_TARGETS) {
        return STATUS_INVALID_PARAMETER;
    }

    sid = pSetPointerPosition->VidPnSourceId;
    src = &ext->Sources[sid];
    {
        KIRQL oldIrql;
        KeAcquireSpinLock(&ext->HvsLock, &oldIrql);
        src->CursorVisible = pSetPointerPosition->Flags.Visible ? TRUE : FALSE;
        if (src->CursorVisible) {
            /* Per WDK, dxgkrnl already subtracts XHot/YHot before calling DxgkDdiSetPointerPosition */
            src->CursorX = pSetPointerPosition->X;
            src->CursorY = pSetPointerPosition->Y;
        }
        KeReleaseSpinLock(&ext->HvsLock, oldIrql);
    }

    Vc7CursorRefreshAttachedTargets(ext, sid);
    return STATUS_SUCCESS;
}
