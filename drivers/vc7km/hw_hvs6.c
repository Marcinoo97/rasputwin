/*
 * RasPutWin - BCM2712 HVS6 (SCALER6 C1 / D0) Display Compositor (hw_hvs6.c)
 *
 * Implements:
 *   - SCALER6 hardware initialization (CFC1 / PI_CMP CSC tables, arbiter priority)
 *   - Per-channel 16-slot display list ring (eliminating POS3 context corruption)
 *   - Per-plane UPM (UBM) prefetch allocation & 40-bit AXI physical pointers
 *   - Multi-plane Primary + Hardware Cursor composition (Plane 0 + Plane 1)
 *   - Lock-free HIGH_LEVEL BSOD SystemDisplay handover
 *
 * Copyright (c) 2026, RasPutWin Project.
 * SPDX-License-Identifier: BSD-2-Clause-Patent
 */

#include "vc7km.h"

#define CFC1_N_NL_CSC_CTRL(x)       (0xA000UL + ((x) * 0x3000UL))
#define CFC1_N_MA_CSC_COEFF(x, r, c) (0xA008UL + ((x) * 0x3000UL) + (((r) * 5UL + (c)) * 4UL))

#define PI_CMP_CSC_RED0(x)          (0x0200UL + ((x) * 0x40UL))
#define PI_CMP_CSC_RED1(x)          (0x0204UL + ((x) * 0x40UL))
#define PI_CMP_CSC_RED_CLAMP(x)     (0x0208UL + ((x) * 0x40UL))
#define PI_CMP_CSC_CFG(x)           (0x020CUL + ((x) * 0x40UL))
#define PI_CMP_CSC_GREEN0(x)        (0x0210UL + ((x) * 0x40UL))
#define PI_CMP_CSC_GREEN1(x)        (0x0214UL + ((x) * 0x40UL))
#define PI_CMP_CSC_GREEN_CLAMP(x)   (0x0218UL + ((x) * 0x40UL))
#define PI_CMP_CSC_BLUE0(x)         (0x0220UL + ((x) * 0x40UL))
#define PI_CMP_CSC_BLUE1(x)         (0x0224UL + ((x) * 0x40UL))
#define PI_CMP_CSC_BLUE_CLAMP(x)    (0x0228UL + ((x) * 0x40UL))

/*
 * Clean-room ITU-R Rec. BT.601 / BT.709 / BT.2020 YCbCr-to-RGB S9.22 / S8.23
 * fixed-point generator for HVS6 C1 CFC1 slots [0..2 = Limited, 3..5 = Full]:
 *   BT.601  : Kr = 0.2990, Kb = 0.1140 (Kg = 0.5870)
 *   BT.709  : Kr = 0.2126, Kb = 0.0722 (Kg = 0.7152)
 *   BT.2020 : Kr = 0.2627, Kb = 0.0593 (Kg = 0.6780)
 * Note: vc7km scans out RGBA8888 planes with HVS CSC disabled; CFC1 is
 * initialized from standard ITU-R transfer equations for deterministic POR state.
 */
static VOID
Vc7HvsProgramItuCscSlot(
    _In_ const VC7_DEVICE_EXTENSION *Ext,
    _In_ ULONG SlotIndex,
    _In_ LONGLONG Kr1e4,
    _In_ LONGLONG Kb1e4,
    _In_ BOOLEAN LimitedRange
)
{
    const LONGLONG oneS9_22 = 1LL << 22;
    const LONGLONG kg1e4    = 10000LL - Kr1e4 - Kb1e4;
    LONGLONG cy, crR, cbG, crG, cbB, yBiasS8_23;
    LONGLONG rows[3][5];
    ULONG r, c;

    if (LimitedRange) {
        cy  = (oneS9_22 * 255LL) / 219LL;
        crR = (2LL * (10000LL - Kr1e4) * oneS9_22 * 255LL) / (10000LL * 224LL);
        cbG = -((2LL * Kb1e4 * (10000LL - Kb1e4) * oneS9_22 * 255LL) / (10000LL * kg1e4 * 224LL));
        crG = -((2LL * Kr1e4 * (10000LL - Kr1e4) * oneS9_22 * 255LL) / (10000LL * kg1e4 * 224LL));
        cbB = (2LL * (10000LL - Kb1e4) * oneS9_22 * 255LL) / (10000LL * 224LL);
        yBiasS8_23 = -((cy * 32LL) / 255LL);

        rows[0][0] = cy; rows[0][1] = 0;   rows[0][2] = crR; rows[0][3] = 0;
        rows[0][4] = yBiasS8_23 - ((crR * 256LL) / 255LL);
        rows[1][0] = cy; rows[1][1] = cbG; rows[1][2] = crG; rows[1][3] = 0;
        rows[1][4] = yBiasS8_23 - (((cbG + crG) * 256LL) / 255LL);
        rows[2][0] = cy; rows[2][1] = cbB; rows[2][2] = 0;   rows[2][3] = 0;
        rows[2][4] = yBiasS8_23 - ((cbB * 256LL) / 255LL);
    } else {
        cy  = oneS9_22;
        crR = (2LL * (10000LL - Kr1e4) * oneS9_22) / 10000LL;
        cbG = -((2LL * Kb1e4 * (10000LL - Kb1e4) * oneS9_22) / (10000LL * kg1e4));
        crG = -((2LL * Kr1e4 * (10000LL - Kr1e4) * oneS9_22) / (10000LL * kg1e4));
        cbB = (2LL * (10000LL - Kb1e4) * oneS9_22) / 10000LL;

        rows[0][0] = cy; rows[0][1] = 0;   rows[0][2] = crR; rows[0][3] = 0; rows[0][4] = -crR;
        rows[1][0] = cy; rows[1][1] = cbG; rows[1][2] = crG; rows[1][3] = 0; rows[1][4] = -(cbG + crG);
        rows[2][0] = cy; rows[2][1] = cbB; rows[2][2] = 0;   rows[2][3] = 0; rows[2][4] = -cbB;
    }

    for (r = 0; r < 3UL; r++) {
        for (c = 0; c < 5UL; c++) {
            Vc7MmioWrite32(
                Ext,
                Vc7MmioHvs,
                CFC1_N_MA_CSC_COEFF(SlotIndex, r, c),
                (ULONG)((ULONGLONG)rows[r][c] & 0xFFFFFFFFULL)
            );
        }
    }
    Vc7MmioWrite32(Ext, Vc7MmioHvs, CFC1_N_NL_CSC_CTRL(SlotIndex), (1UL << 15));
}

FORCEINLINE ULONG
Vc7HvsChanOffset(
    _In_ const VC7_DEVICE_EXTENSION *Ext,
    _In_ ULONG Channel,
    _In_ ULONG RegIndex /* 0=CTRL0,1=CTRL1,2=BGND,3=LPTRS,4=COB,5=STATUS,6=DL */
)
{
    static const ULONG c1Off[7] = { 0x30, 0x34, 0x38, 0x3C, 0x40, 0x44, 0x48 };
    static const ULONG d0Off[7] = { 0x100, 0x104, 0x108, 0x110, 0x114, 0x118, 0x11C };

    if (Ext->IsSteppingD0) {
        return d0Off[RegIndex] + (Channel * SCALER6D0_CH_STRIDE);
    }
    return c1Off[RegIndex] + (Channel * SCALER6_C_CH_STRIDE);
}

FORCEINLINE VOID
Vc7HvsWriteDlistWord(
    _In_ const VC7_DEVICE_EXTENSION *Ext,
    _In_ ULONG WordIndex,
    _In_ ULONG Value
)
{
    Vc7MmioWrite32(Ext, Vc7MmioHvs, SCALER6_DLIST_OFFSET + (WordIndex * 4UL), Value);
}

FORCEINLINE VOID
Vc7HvsWriteDlistWordNoFence(
    _In_ const VC7_DEVICE_EXTENSION *Ext,
    _In_ ULONG WordIndex,
    _In_ ULONG Value
)
{
    Vc7MmioWrite32NoFence(Ext, Vc7MmioHvs, SCALER6_DLIST_OFFSET + (WordIndex * 4UL), Value);
}

static ULONG
Vc7HvsBuildPlaneWords(
    _In_ const VC7_DEVICE_EXTENSION *Ext,
    _Out_writes_(9) PULONG OutWords,
    _In_ LONG DestX,
    _In_ LONG DestY,
    _In_ ULONG Width,
    _In_ ULONG Height,
    _In_ ULONG PitchBytes,
    _In_ ULONGLONG PhysAddr,
    _In_ ULONG UpmBaseWord,
    _In_ ULONG UpmHandle,
    _In_ BOOLEAN UsePerPixelAlpha
)
{
    ULONG ctl0;
    ULONG ctl2;
    ULONG ptr0;

    if (Width == 0 || Height == 0) {
        RtlZeroMemory(OutWords, 9 * sizeof(ULONG));
        return 0;
    }

    /* Word 0: CTL0 (VALID | NEXT | LINEAR | UNITY | ORDERRGBA=ARGB | RGBA8888) */
    ctl0 = SCALER6_CTL0_VALID |
           SCALER6_CTL0_NEXT(9) |
           SCALER6_CTL0_ADDR_LINEAR |
           SCALER6_CTL0_UNITY |
           SCALER6_CTL0_ORDERRGBA(HVS_PIXEL_ORDER_ARGB) |
           SCALER6_CTL0_PIXEL_FORMAT(HVS_PIXEL_FORMAT_RGBA8888);

    /* Word 1: POS0 */
    /* Word 2: CTL2 */
    if (Ext->IsSteppingD0) {
        if (!UsePerPixelAlpha) {
            ctl0 |= SCALER6_CTL0_ALPHA_MASK_FIXED;
        }
        ctl2 = (UsePerPixelAlpha ? SCALER6_CTL2_ALPHA_PREMULT : 0UL) |
               SCALER6_CTL2_ALPHA(0xFFF);
    } else {
        if (UsePerPixelAlpha) {
            ctl2 = SCALER6_CTL2_ALPHA_MODE_PIPE |
                   SCALER6_CTL2_ALPHA_PREMULT |
                   SCALER6_CTL2_ALPHA(0xFFF);
        } else {
            ctl2 = SCALER6_CTL2_ALPHA_MODE_FIXED |
                   SCALER6_CTL2_ALPHA(0xFFF);
        }
    }

    /* Word 5: PTR0 */
    ptr0 = SCALER6_PTR0_UPM_BASE(UpmBaseWord) |
           SCALER6_PTR0_UPM_HANDLE(UpmHandle) |
           SCALER6_PTR0_UPM_BUFF_2LINES |
           SCALER6_PTR0_UPPER_ADDR(PhysAddr);

    OutWords[0] = ctl0;
    OutWords[1] = SCALER6_POS0_START_Y(DestY) | SCALER6_POS0_START_X(DestX);
    OutWords[2] = ctl2;
    OutWords[3] = SCALER6_POS2_SRC_LINES(Height - 1) | SCALER6_POS2_SRC_WIDTH(Width - 1);
    OutWords[4] = 0xC0C0C0C0UL;
    OutWords[5] = ptr0;
    OutWords[6] = (ULONG)(PhysAddr & 0xFFFFFFFFULL);
    OutWords[7] = SCALER6_PTR2_PITCH(PitchBytes);
    /* Zero-pad word 8 inside the 9-word plane slot; caller terminates the final plane with SCALER6_CTL0_END */
    OutWords[8] = 0UL;

    return 9;
}

static ULONG
Vc7HvsAppendPlaneDlist(
    _In_ const VC7_DEVICE_EXTENSION *Ext,
    _In_ ULONG BaseWord,
    _In_ LONG DestX,
    _In_ LONG DestY,
    _In_ ULONG Width,
    _In_ ULONG Height,
    _In_ ULONG PitchBytes,
    _In_ ULONGLONG PhysAddr,
    _In_ ULONG UpmBaseWord,
    _In_ ULONG UpmHandle,
    _In_ BOOLEAN UsePerPixelAlpha
)
{
    ULONG words[9];
    ULONG count = Vc7HvsBuildPlaneWords(
        Ext, words, DestX, DestY, Width, Height, PitchBytes,
        PhysAddr, UpmBaseWord, UpmHandle, UsePerPixelAlpha
    );
    for (ULONG i = 0; i < count; i++) {
        Vc7HvsWriteDlistWord(Ext, BaseWord + i, words[i]);
    }
    return count;
}

_Use_decl_annotations_
VOID
Vc7Hvs6HwInit(
    PVC7_DEVICE_EXTENSION Ext
)
{
    ULONG i;

    /* Assign non-overlapping UPM prefetch partitions per channel & plane:
     *   Ch0 Primary: handle 0, words [0..127]   (32 KB, supports up to 3840x32bpp)
     *   Ch0 Cursor : handle 1, words [128..143] (4 KB,  supports 256x32bpp)
     *   Ch1 Primary: handle 2, words [256..383] (32 KB)
     *   Ch1 Cursor : handle 3, words [384..399] (4 KB)
     */
    Ext->Targets[0].UpmHandle[0]   = 0;
    Ext->Targets[0].UpmBaseWord[0] = 0;
    Ext->Targets[0].UpmHandle[1]   = 1;
    Ext->Targets[0].UpmBaseWord[1] = 128;

    Ext->Targets[1].UpmHandle[0]   = 2;
    Ext->Targets[1].UpmBaseWord[0] = 256;
    Ext->Targets[1].UpmHandle[1]   = 3;
    Ext->Targets[1].UpmBaseWord[1] = 384;

    for (i = 0; i < VC7_MAX_DISPLAY_TARGETS; i++) {
        (VOID)InterlockedExchange(&Ext->Targets[i].UpdatesSinceVsync, (LONG)VC7_DLIST_RING_SLOTS);
        RtlZeroMemory(Ext->Targets[i].SlotWordCount, sizeof(Ext->Targets[i].SlotWordCount));
    }

    Vc7MmioWrite32(
        Ext,
        Vc7MmioHvs,
        SCALER6_CONTROL,
        SCALER6_CONTROL_HVS_EN | SCALER6_CONTROL_PF_LINES(8) | SCALER6_CONTROL_MAX_REQS(15)
    );

    if (Ext->IsSteppingD0) {
        Vc7MmioWrite32(Ext, Vc7MmioHvs, SCALER6D0_PRI_MAP0, 0xFFFFFFFFUL);
        Vc7MmioWrite32(Ext, Vc7MmioHvs, SCALER6D0_PRI_MAP1, 0xFFFFFFFFUL);

        for (i = 0; i < 8; i++) {
            Vc7MmioWrite32(Ext, Vc7MmioHvs, PI_CMP_CSC_RED0(i),       0x1F002566UL);
            Vc7MmioWrite32(Ext, Vc7MmioHvs, PI_CMP_CSC_RED1(i),       0x00003994UL);
            Vc7MmioWrite32(Ext, Vc7MmioHvs, PI_CMP_CSC_RED_CLAMP(i),  0xFFF00000UL);
            Vc7MmioWrite32(Ext, Vc7MmioHvs, PI_CMP_CSC_CFG(i),        0x00000001UL);
            Vc7MmioWrite32(Ext, Vc7MmioHvs, PI_CMP_CSC_GREEN0(i),     0x18002566UL);
            Vc7MmioWrite32(Ext, Vc7MmioHvs, PI_CMP_CSC_GREEN1(i),     0xF927EEE2UL);
            Vc7MmioWrite32(Ext, Vc7MmioHvs, PI_CMP_CSC_GREEN_CLAMP(i),0xFFF00000UL);
            Vc7MmioWrite32(Ext, Vc7MmioHvs, PI_CMP_CSC_BLUE0(i),      0x18002566UL);
            Vc7MmioWrite32(Ext, Vc7MmioHvs, PI_CMP_CSC_BLUE1(i),      0x43D80000UL);
            Vc7MmioWrite32(Ext, Vc7MmioHvs, PI_CMP_CSC_BLUE_CLAMP(i), 0xFFF00000UL);
        }
    } else {
        Vc7MmioWrite32(Ext, Vc7MmioHvs, SCALER6_PRI_MAP0, 0xFFFFFFFFUL);
        Vc7MmioWrite32(Ext, Vc7MmioHvs, SCALER6_PRI_MAP1, 0xFFFFFFFFUL);

        Vc7HvsProgramItuCscSlot(Ext, 0UL, 2990LL, 1140LL, TRUE);  /* ITU-R BT.601 Limited */
        Vc7HvsProgramItuCscSlot(Ext, 1UL, 2126LL,  722LL, TRUE);  /* ITU-R BT.709 Limited */
        Vc7HvsProgramItuCscSlot(Ext, 2UL, 2627LL,  593LL, TRUE);  /* ITU-R BT.2020 Limited */
        Vc7HvsProgramItuCscSlot(Ext, 3UL, 2990LL, 1140LL, FALSE); /* ITU-R BT.601 Full */
        Vc7HvsProgramItuCscSlot(Ext, 4UL, 2126LL,  722LL, FALSE); /* ITU-R BT.709 Full */
        Vc7HvsProgramItuCscSlot(Ext, 5UL, 2627LL,  593LL, FALSE); /* ITU-R BT.2020 Full */
    }

    /* Program COB only for inactive channels so live GOP on Ch0 doesn't glitch */
    if ((Vc7MmioRead32(Ext, Vc7MmioHvs, Vc7HvsChanOffset(Ext, 2, 0)) & SCALER6_DISPX_CTRL0_ENB) == 0) {
        Vc7MmioWrite32(Ext, Vc7MmioHvs, Vc7HvsChanOffset(Ext, 2, 4), SCALER6_DISPX_COB_VAL(3840, 0));
    }
    if ((Vc7MmioRead32(Ext, Vc7MmioHvs, Vc7HvsChanOffset(Ext, 1, 0)) & SCALER6_DISPX_CTRL0_ENB) == 0) {
        Vc7MmioWrite32(Ext, Vc7MmioHvs, Vc7HvsChanOffset(Ext, 1, 4), SCALER6_DISPX_COB_VAL(19200, 3856));
    }
    if ((Vc7MmioRead32(Ext, Vc7MmioHvs, Vc7HvsChanOffset(Ext, 0, 0)) & SCALER6_DISPX_CTRL0_ENB) == 0) {
        Vc7MmioWrite32(Ext, Vc7MmioHvs, Vc7HvsChanOffset(Ext, 0, 4), SCALER6_DISPX_COB_VAL(34560, 19216));
    }
}

_Use_decl_annotations_
VOID
Vc7Hvs6StopChannel(
    PVC7_DEVICE_EXTENSION Ext,
    ULONG Channel
)
{
    ULONG ctrl0Off = Vc7HvsChanOffset(Ext, Channel, 0);
    ULONG statusOff = Vc7HvsChanOffset(Ext, Channel, 5);
    ULONG val = Vc7MmioRead32(Ext, Vc7MmioHvs, ctrl0Off);

    if (Channel < VC7_MAX_DISPLAY_TARGETS) {
        (VOID)InterlockedExchange(&Ext->Targets[Channel].UpdatesSinceVsync, (LONG)VC7_DLIST_RING_SLOTS);
        RtlZeroMemory(Ext->Targets[Channel].SlotWordCount, sizeof(Ext->Targets[Channel].SlotWordCount));
    }

    if ((val & SCALER6_DISPX_CTRL0_ENB) == 0) {
        return;
    }

    Vc7MmioWrite32(Ext, Vc7MmioHvs, ctrl0Off, val | SCALER6_DISPX_CTRL0_RESET);
    Vc7MmioWrite32(Ext, Vc7MmioHvs, ctrl0Off, (val & ~SCALER6_DISPX_CTRL0_ENB));

    for (ULONG tries = 0; tries < 400; tries++) {
        ULONG st = Vc7MmioRead32(Ext, Vc7MmioHvs, statusOff);
        if (((st & SCALER6_DISPX_STATUS_MODE_MASK) >> SCALER6_DISPX_STATUS_MODE_SHIFT) ==
            SCALER6_DISPX_STATUS_MODE_DISABLED) {
            break;
        }
        KeStallExecutionProcessor(50);
    }
}

_Use_decl_annotations_
VOID
Vc7Hvs6InitChannel(
    PVC7_DEVICE_EXTENSION Ext,
    ULONG Channel,
    const VC7_DISPLAY_TIMING *Timing
)
{
    ULONG ctrl0Off = Vc7HvsChanOffset(Ext, Channel, 0);
    ULONG ctrl1Off = Vc7HvsChanOffset(Ext, Channel, 1);
    ULONG cobOff   = Vc7HvsChanOffset(Ext, Channel, 4);
    ULONG bgndOff  = Vc7HvsChanOffset(Ext, Channel, 2);
    ULONG ctrl1;

    Vc7Hvs6StopChannel(Ext, Channel);
    if (Channel < VC7_MAX_DISPLAY_TARGETS) {
        (VOID)InterlockedExchange(&Ext->Targets[Channel].UpdatesSinceVsync, (LONG)VC7_DLIST_RING_SLOTS);
        RtlZeroMemory(Ext->Targets[Channel].SlotWordCount, sizeof(Ext->Targets[Channel].SlotWordCount));
    }

    if (Channel == 0) {
        Vc7MmioWrite32(Ext, Vc7MmioHvs, cobOff, SCALER6_DISPX_COB_VAL(34560, 19216));
    } else if (Channel == 1) {
        Vc7MmioWrite32(Ext, Vc7MmioHvs, cobOff, SCALER6_DISPX_COB_VAL(19200, 3856));
    }

    Vc7MmioWrite32(Ext, Vc7MmioHvs, ctrl0Off, SCALER6_DISPX_CTRL0_RESET);
    Vc7MmioWrite32(Ext, Vc7MmioHvs, bgndOff, 0x00000000UL);

    ctrl1 = Vc7MmioRead32(Ext, Vc7MmioHvs, ctrl1Off);
    ctrl1 |= SCALER6_DISPX_CTRL1_BGENB;
    if (Timing->Interlaced) {
        ctrl1 |= SCALER6_DISPX_CTRL1_INTLACE;
    } else {
        ctrl1 &= ~SCALER6_DISPX_CTRL1_INTLACE;
    }
    Vc7MmioWrite32(Ext, Vc7MmioHvs, ctrl1Off, ctrl1);

    Vc7MmioWrite32(
        Ext,
        Vc7MmioHvs,
        ctrl0Off,
        SCALER6_DISPX_CTRL0_ENB |
        SCALER6_DISPX_CTRL0_FWIDTH(Timing->HActive - 1) |
        SCALER6_DISPX_CTRL0_LINES(Timing->VActive - 1)
    );
}

static VOID
Vc7TransformCursorToTarget(
    _In_ const VC7_SOURCE_STATE *Src,
    _In_ const VC7_TARGET_STATE *Tgt,
    _Out_ PLONG OutX,
    _Out_ PLONG OutY,
    _Out_ PULONG OutW,
    _Out_ PULONG OutH
)
{
    LONG tx = Src->CursorX;
    LONG ty = Src->CursorY;
    ULONG tw = Src->CursorWidth;
    ULONG th = Src->CursorHeight;
    LONG sw = (LONG)Src->Width;
    LONG sh = (LONG)Src->Height;
    LONG dw = (LONG)Tgt->ActiveTiming.HActive;
    LONG dh = (LONG)Tgt->ActiveTiming.VActive;

    switch (Src->Rotation) {
    case D3DKMDT_VPPR_ROTATE90:
        /* Per WDK bltfuncs.cxx: rotated 90 maps source (sx, sy) to target (sy, dh - 1 - sx) */
        tx = Src->CursorY;
        ty = dh - (Src->CursorX + (LONG)Src->CursorWidth);
        tw = Src->CursorHeight;
        th = Src->CursorWidth;
        UNREFERENCED_PARAMETER(sw);
        UNREFERENCED_PARAMETER(sh);
        break;
    case D3DKMDT_VPPR_ROTATE180:
        tx = dw - (Src->CursorX + (LONG)Src->CursorWidth);
        ty = dh - (Src->CursorY + (LONG)Src->CursorHeight);
        break;
    case D3DKMDT_VPPR_ROTATE270:
        /* Per WDK bltfuncs.cxx: rotated 270 maps source (sx, sy) to target (dw - 1 - sy, sx) */
        tx = dw - (Src->CursorY + (LONG)Src->CursorHeight);
        ty = Src->CursorX;
        tw = Src->CursorHeight;
        th = Src->CursorWidth;
        break;
    default:
        break;
    }

    *OutX = tx;
    *OutY = ty;
    *OutW = tw;
    *OutH = th;
}

_Use_decl_annotations_
VOID
Vc7Hvs6UpdateChannelPlanes(
    PVC7_DEVICE_EXTENSION Ext,
    ULONG TargetId,
    ULONG SourceId,
    BOOLEAN ForceBlank
)
{
    KIRQL oldIrql = PASSIVE_LEVEL;
    BOOLEAN locked = FALSE;
    PVC7_TARGET_STATE tgt;
    PVC7_SOURCE_STATE src;
    ULONG baseWord;
    ULONG slotBase;
    ULONG dlistWords[VC7_DLIST_MAX_PLANE_WORDS];
    ULONG wordCount = 0;
    BOOLEAN showPrimary;
    ULONG chosenSlot;
    LONG updCount;

    if (TargetId >= VC7_MAX_DISPLAY_TARGETS || SourceId >= VC7_MAX_DISPLAY_TARGETS) {
        return;
    }

    if (KeGetCurrentIrql() <= DISPATCH_LEVEL) {
        KeAcquireSpinLock(&Ext->HvsLock, &oldIrql);
        locked = TRUE;
    }

    tgt = &Ext->Targets[TargetId];
    src = &Ext->Sources[SourceId];

    baseWord   = (TargetId == 0) ? VC7_DLIST_CH0_BASE_WORD : VC7_DLIST_CH1_BASE_WORD;
    updCount   = InterlockedIncrement(&tgt->UpdatesSinceVsync);
    chosenSlot = (ULONG)InterlockedIncrement(&tgt->DlistSlotIndex) % VC7_DLIST_RING_SLOTS;

    /* With a 16-slot ring reset on each VSync, updates 1..12 per frame are guaranteed
     * disjoint from both activeDl and LastLptrsSlot without non-posted AXI MMIO reads. */
    if (updCount >= (LONG)(VC7_DLIST_RING_SLOTS - 3UL)) {
        ULONG activeDl = Vc7MmioRead32(Ext, Vc7MmioHvs, Vc7HvsChanOffset(Ext, TargetId, 6)) & SCALER6_DISPX_DL_MASK;
        ULONG lptrs    = baseWord + ((tgt->LastLptrsSlot % VC7_DLIST_RING_SLOTS) * VC7_DLIST_SLOT_WORDS);
        for (ULONG step = 0; step < VC7_DLIST_RING_SLOTS; step++) {
            ULONG candidateSlot = (chosenSlot + step) % VC7_DLIST_RING_SLOTS;
            ULONG startW = baseWord + (candidateSlot * VC7_DLIST_SLOT_WORDS);
            ULONG endW   = startW + VC7_DLIST_SLOT_WORDS;
            if (!((activeDl >= startW && activeDl < endW) || (lptrs >= startW && lptrs < endW))) {
                chosenSlot = candidateSlot;
                (VOID)InterlockedExchange(&tgt->DlistSlotIndex, (LONG)chosenSlot);
                break;
            }
        }
    }

    slotBase = baseWord + (chosenSlot * VC7_DLIST_SLOT_WORDS);

    showPrimary = (!ForceBlank && src->Visible &&
                   (src->PrimarySurface.PhysAddr != 0 ||
                    (!Ext->FullWddmMode && src->ScanoutPhys.QuadPart != 0)) &&
                   tgt->ActiveTiming.HActive > 0 && tgt->ActiveTiming.VActive > 0);

    if (showPrimary) {
        ULONGLONG primaryPhys = (src->PrimarySurface.PhysAddr != 0)
                                    ? src->PrimarySurface.PhysAddr
                                    : (ULONGLONG)src->ScanoutPhys.QuadPart;
        ULONG primaryW = (src->PrimarySurface.Width > 0) ? src->PrimarySurface.Width : tgt->ActiveTiming.HActive;
        ULONG primaryH = (src->PrimarySurface.Height > 0) ? src->PrimarySurface.Height : tgt->ActiveTiming.VActive;
        ULONG basePitch = (src->PrimarySurface.PitchBytes > 0) ? src->PrimarySurface.PitchBytes : src->Pitch;
        ULONG stride = (!Ext->FullWddmMode &&
                        (src->Rotation == D3DKMDT_VPPR_ROTATE90 || src->Rotation == D3DKMDT_VPPR_ROTATE270))
                           ? (tgt->ActiveTiming.HActive * 4UL)
                           : basePitch;
        wordCount += Vc7HvsBuildPlaneWords(
            Ext,
            &dlistWords[wordCount],
            0,
            0,
            primaryW,
            primaryH,
            stride,
            primaryPhys,
            tgt->UpmBaseWord[0],
            tgt->UpmHandle[0],
            FALSE
        );

        if (src->CursorVisible && src->CursorHasShape) {
            LONG cx, cy;
            ULONG cw, ch;
            Vc7TransformCursorToTarget(src, tgt, &cx, &cy, &cw, &ch);

            /* Clip cursor plane against active scanout bounds */
            LONG clipLeft = (cx < 0) ? -cx : 0;
            LONG clipTop  = (cy < 0) ? -cy : 0;
            LONG dstX     = (cx < 0) ? 0 : cx;
            LONG dstY     = (cy < 0) ? 0 : cy;
            LONG visW     = (LONG)cw - clipLeft;
            LONG visH     = (LONG)ch - clipTop;

            if (dstX + visW > (LONG)tgt->ActiveTiming.HActive) {
                visW = (LONG)tgt->ActiveTiming.HActive - dstX;
            }
            if (dstY + visH > (LONG)tgt->ActiveTiming.VActive) {
                visH = (LONG)tgt->ActiveTiming.VActive - dstY;
            }

            if (visW > 0 && visH > 0) {
                ULONGLONG cursorPhys = (ULONGLONG)src->CursorPhys[src->CursorFrontIdx].QuadPart +
                                       ((ULONGLONG)clipTop * VC7_CURSOR_PITCH) +
                                       ((ULONGLONG)clipLeft * 4ULL);
                wordCount += Vc7HvsBuildPlaneWords(
                    Ext,
                    &dlistWords[wordCount],
                    dstX,
                    dstY,
                    (ULONG)visW,
                    (ULONG)visH,
                    VC7_CURSOR_PITCH,
                    cursorPhys,
                    tgt->UpmBaseWord[1],
                    tgt->UpmHandle[1],
                    TRUE
                );
            }
        }
    }

    dlistWords[wordCount++] = SCALER6_CTL0_END;

    /* Delta DLIST SRAM update: when a 16-slot ring entry already holds matching static plane
     * descriptors, write ONLY changed words (e.g. PTR1/PTR0) plus HVS6-mutated context words
     * (words 4 & 8 per plane). Cuts steady-state Display GISB non-posted writes from 20 -> 4..6! */
    if (tgt->SlotWordCount[chosenSlot] == (UCHAR)wordCount) {
        for (ULONG wi = 0; wi < wordCount; wi++) {
            BOOLEAN isCtxWord = (wi == 4UL || wi == 8UL || wi == 13UL || wi == 17UL);
            if (isCtxWord || tgt->SlotWords[chosenSlot][wi] != dlistWords[wi]) {
                Vc7HvsWriteDlistWordNoFence(Ext, slotBase + wi, dlistWords[wi]);
                tgt->SlotWords[chosenSlot][wi] = dlistWords[wi];
            }
        }
    } else {
        for (ULONG wi = 0; wi < wordCount; wi++) {
            Vc7HvsWriteDlistWordNoFence(Ext, slotBase + wi, dlistWords[wi]);
            tgt->SlotWords[chosenSlot][wi] = dlistWords[wi];
        }
        tgt->SlotWordCount[chosenSlot] = (UCHAR)wordCount;
    }
    tgt->LastLptrsSlot = chosenSlot;

    __dsb(_ARM64_BARRIER_SY);
    Vc7MmioWrite32NoFence(Ext, Vc7MmioHvs, Vc7HvsChanOffset(Ext, TargetId, 3), slotBase);
    __dmb(_ARM64_BARRIER_OSH);

    if (locked) {
        KeReleaseSpinLock(&Ext->HvsLock, oldIrql);
    }
}

_Use_decl_annotations_
VOID
Vc7Hvs6SystemDisplaySwitch(
    PVC7_DEVICE_EXTENSION Ext,
    PHYSICAL_ADDRESS FbPhys,
    ULONG Width,
    ULONG Height,
    ULONG Pitch
)
{
    ULONG cursor = VC7_DLIST_BSOD_SLOT_WORD;

    cursor += Vc7HvsAppendPlaneDlist(
        Ext,
        cursor,
        0,
        0,
        Width,
        Height,
        Pitch,
        (ULONGLONG)FbPhys.QuadPart,
        Ext->Targets[0].UpmBaseWord[0],
        Ext->Targets[0].UpmHandle[0],
        FALSE
    );
    Vc7HvsWriteDlistWord(Ext, cursor, SCALER6_CTL0_END);
    __dsb(_ARM64_BARRIER_SY);
    Vc7MmioWrite32(Ext, Vc7MmioHvs, Vc7HvsChanOffset(Ext, 0, 3), VC7_DLIST_BSOD_SLOT_WORD);
}

_Use_decl_annotations_
ULONG
Vc7Hvs6GetScanLine(
    const VC7_DEVICE_EXTENSION *Ext,
    ULONG Channel,
    PBOOLEAN InVBlank
)
{
    ULONG status;
    ULONG yLine;
    ULONG vActive;

    if (Channel >= VC7_MAX_DISPLAY_TARGETS) {
        *InVBlank = TRUE;
        return 0;
    }

    status = Vc7MmioRead32(Ext, Vc7MmioHvs, Vc7HvsChanOffset(Ext, Channel, 5));
    yLine  = status & SCALER6_DISPX_STATUS_YLINE_MASK;
    vActive = Ext->Targets[Channel].ActiveTiming.VActive;

    *InVBlank = (vActive == 0 || yLine >= vActive) ? TRUE : FALSE;
    return yLine;
}

_Use_decl_annotations_
ULONG
Vc7Hvs6GetDispStatus(
    const VC7_DEVICE_EXTENSION *Ext,
    ULONG Channel
)
{
    if (Channel >= VC7_MAX_DISPLAY_TARGETS) {
        return 0;
    }
    return Vc7MmioRead32(Ext, Vc7MmioHvs, Vc7HvsChanOffset(Ext, Channel, 5));
}

_Use_decl_annotations_
BOOLEAN
Vc7Hvs6CheckBudget(
    const VC7_DEVICE_EXTENSION *Ext,
    ULONG ActiveWidth0,
    ULONG ActiveWidth1,
    BOOLEAN ScaledPlane
)
{
    ULONG upmTotalWords = (Ext->HvsUbmSize > 0) ? (Ext->HvsUbmSize / sizeof(ULONG)) : 1024UL;
    ULONG upmNeeded = 0;

    if (upmTotalWords < 288UL) {
        upmTotalWords = 1024UL;
    }

    if (ActiveWidth0 > 0) {
        ULONG w0 = (ActiveWidth0 * 4UL + 255UL) / 256UL;
        if (ScaledPlane) {
            w0 *= 2UL;
        }
        if (w0 > 128UL) {
            return FALSE;
        }
        upmNeeded += 128UL;
    }
    if (ActiveWidth1 > 0) {
        ULONG w1 = (ActiveWidth1 * 4UL + 255UL) / 256UL;
        if (ScaledPlane) {
            w1 *= 2UL;
        }
        if (w1 > 128UL) {
            return FALSE;
        }
        upmNeeded += 128UL;
    }
    /* Reserve 32 words for dual hardware cursor sprite planes */
    upmNeeded += 32UL;
    return (upmNeeded <= upmTotalWords) ? TRUE : FALSE;
}
