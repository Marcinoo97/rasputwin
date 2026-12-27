/*
 * SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * Copyright (c) 2026, RasPutWin Project. All rights reserved.
 *
 * Clean-room IEC 60958-1 / IEC 60958-3 Consumer Subframe Formatter
 * and Windows WAVEFORMATEXTENSIBLE <-> CEA-861 Channel Order Mapper.
 */

#include "vc7aud.h"

static UCHAR
Vc7AudRateToIec958Fs(
    _In_ ULONG SampleRateHz
)
{
    /* IEC 60958-3 Section 5.2.2 byte 3 [3:0] sampling frequency codes */
    switch (SampleRateHz) {
    case 32000:  return 0x03U;
    case 44100:  return 0x00U;
    case 48000:  return 0x02U;
    case 88200:  return 0x08U;
    case 96000:  return 0x0AU;
    case 176400: return 0x0CU;
    case 192000: return 0x0EU;
    default:     return 0x01U; /* Not indicated */
    }
}

static UCHAR
Vc7AudBitsToIec958WordLen(
    _In_ ULONG ValidBitsPerSample
)
{
    /* IEC 60958-3 byte 4 [3:0] max word length + sample word length */
    switch (ValidBitsPerSample) {
    case 16: return 0x02U; /* Max 20 bits, 16-bit sample */
    case 20: return 0x0AU; /* Max 24 bits, 20-bit sample */
    case 24:
    default: return 0x0BU; /* Max 24 bits, 24-bit sample */
    }
}

UCHAR
Vc7AudChannelMaskToCeaAlloc(
    _In_ ULONG Channels,
    _In_ DWORD ChannelMask
)
{
    /* CEA-861-G Table 20 Audio InfoFrame byte 4 CA speaker allocation */
    if (Channels <= 2) {
        return 0x00U; /* FL/FR */
    }
    if (Channels == 4) {
        if ((ChannelMask & (SPEAKER_FRONT_CENTER | SPEAKER_LOW_FREQUENCY)) ==
            (SPEAKER_FRONT_CENTER | SPEAKER_LOW_FREQUENCY)) {
            return 0x03U; /* FL/FR/LFE/FC (3.1) */
        }
        return 0x08U; /* FL/FR/RL/RR (Quad) */
    }
    if (Channels == 6) {
        return 0x0BU; /* FL/FR/LFE/FC/RL/RR (5.1) */
    }
    return 0x13U;     /* FL/FR/LFE/FC/RL/RR/RLC/RRC (7.1) */
}

VOID
Vc7AudIec958Init(
    _Out_ PVC7AUD_IEC958_STATE State,
    _In_ ULONG SampleRateHz,
    _In_ ULONG Channels,
    _In_ ULONG ValidBitsPerSample,
    _In_ ULONG ContainerBitsPerSample,
    _In_ UCHAR CeaChannelAlloc
)
{
    UCHAR chStatus[24];
    ULONG f;

    RtlZeroMemory(State, sizeof(*State));
    RtlZeroMemory(chStatus, sizeof(chStatus));

    State->Channels               = Channels;
    State->SampleRateHz           = SampleRateHz;
    State->ValidBitsPerSample     = ValidBitsPerSample;
    State->ContainerBitsPerSample = ContainerBitsPerSample;
    State->FrameMod192            = 0;
    State->SwapCh2Ch3             = (Channels >= 6UL || (Channels == 4UL && CeaChannelAlloc == 0x03U)) ? TRUE : FALSE;

    /*
     * 192-bit Consumer Channel Status Block (IEC 60958-3):
     *   Byte 0 = 0x04: consumer (bit0=0), LPCM (bit1=0), SW copy permitted (bit2=1),
     *                  2ch/multichannel linear PCM without pre-emphasis (bits[5:3]=0).
     *   Byte 1 = 0x00: category general.
     *   Byte 2 = 0x00: source/channel unnumbered.
     *   Byte 3 = Fs code.
     *   Byte 4 = word length.
     */
    chStatus[0] = 0x04U;
    chStatus[1] = 0x00U;
    chStatus[2] = 0x00U;
    chStatus[3] = Vc7AudRateToIec958Fs(SampleRateHz);
    chStatus[4] = Vc7AudBitsToIec958WordLen(ValidBitsPerSample);

    /* Pre-expand C bit into bit 30 (0x40000000) for all 192 frames */
    for (f = 0; f < 192UL; f++) {
        State->CBitMask[f] =
            ((chStatus[f >> 3] & (1U << (f & 7U))) != 0) ? 0x40000000UL : 0UL;
    }
}

static __forceinline ULONG
Vc7AudPackSubframe24(
    _In_ ULONG Pcm24Unsigned,
    _In_ ULONG CBit,
    _In_ ULONG Preamble
)
{
    ULONG w = ((Pcm24Unsigned & 0xFFFFFFUL) << 4) | CBit;
    ULONG p = w;
    p ^= (p >> 16);
    p ^= (p >> 8);
    p ^= (p >> 4);
    p ^= (p >> 2);
    p ^= (p >> 1);
    return w | ((p & 1UL) << 31) | Preamble;
}

_Use_decl_annotations_
VOID
Vc7AudIec958FormatFrames(
    PVC7AUD_IEC958_STATE State,
    const VOID *PcmSrc,
    SIZE_T SrcBytes,
    PULONG IecDst,
    SIZE_T DstBytes,
    ULONG FrameCount
)
{
    const ULONG channels = State->Channels;
    ULONG frameMod = State->FrameMod192;
    const ULONG *cMask = State->CBitMask;

    if (FrameCount == 0 || channels == 0 || channels > 8UL ||
        (channels & 1UL) != 0 ||
        (State->ContainerBitsPerSample != 16UL && State->ContainerBitsPerSample != 32UL)) {
        if (DstBytes > 0) {
            Vc7AudZeroUncached(IecDst, DstBytes);
        }
        return;
    }

    const SIZE_T bytesPerSample = State->ContainerBitsPerSample >> 3;
    const SIZE_T frameSrcBytes  = (SIZE_T)channels * bytesPerSample;
    const SIZE_T frameDstBytes  = (SIZE_T)channels * sizeof(ULONG);
    if (SrcBytes < (SIZE_T)FrameCount * frameSrcBytes ||
        DstBytes < (SIZE_T)FrameCount * frameDstBytes) {
        if (DstBytes > 0) {
            Vc7AudZeroUncached(IecDst, DstBytes);
        }
        return;
    }

    /*
     * Fast path 1: Stereo 16-bit PCM (S16_LE, 4 bytes/frame -> 8 bytes/frame IEC958).
     * Gather 8 stereo frames (32B = 4x 64-bit loads) into integer registers before
     * storing 64B (8x 64-bit stores) so Cortex-A76 merges Non-Cacheable bursts.
     */
    if (channels == 2UL && State->ContainerBitsPerSample == 16UL) {
        const ULONGLONG *src64 = (const ULONGLONG *)PcmSrc;
        PULONGLONG dst64 = (PULONGLONG)IecDst;
        const SIZE_T srcQwords = SrcBytes / sizeof(ULONGLONG);
        const SIZE_T dstQwords = DstBytes / sizeof(ULONGLONG);
        SIZE_T pairs = (SIZE_T)(FrameCount >> 1);
        if (pairs > srcQwords) {
            pairs = srcQwords;
        }
        if (pairs * 2U > dstQwords) {
            pairs = dstQwords / 2U;
        }

        SIZE_T pIdx = 0;
        for (; pIdx + 4U <= pairs; pIdx += 4U) {
            ULONGLONG rawA = src64[pIdx + 0U];
            ULONGLONG rawB = src64[pIdx + 1U];
            ULONGLONG rawC = src64[pIdx + 2U];
            ULONGLONG rawD = src64[pIdx + 3U];
            ULONGLONG out[8];
            ULONGLONG raws[4] = { rawA, rawB, rawC, rawD };

            for (ULONG k = 0; k < 4UL; k++) {
                ULONGLONG raw2 = raws[k];
                ULONG c0 = cMask[frameMod];
                ULONG pre0 = (frameMod == 0) ? 0x8UL : 0x2UL;
                ULONG w0L = Vc7AudPackSubframe24(((ULONG)(USHORT)(raw2 & 0xFFFFULL)) << 8, c0, pre0);
                ULONG w0R = Vc7AudPackSubframe24(((ULONG)(USHORT)((raw2 >> 16) & 0xFFFFULL)) << 8, c0, 0x4UL);
                if (++frameMod == 192UL) { frameMod = 0; }

                ULONG c1 = cMask[frameMod];
                ULONG pre1 = (frameMod == 0) ? 0x8UL : 0x2UL;
                ULONG w1L = Vc7AudPackSubframe24(((ULONG)(USHORT)((raw2 >> 32) & 0xFFFFULL)) << 8, c1, pre1);
                ULONG w1R = Vc7AudPackSubframe24(((ULONG)(USHORT)((raw2 >> 48) & 0xFFFFULL)) << 8, c1, 0x4UL);
                if (++frameMod == 192UL) { frameMod = 0; }

                out[k * 2U + 0U] = ((ULONGLONG)w0R << 32) | (ULONGLONG)w0L;
                out[k * 2U + 1U] = ((ULONGLONG)w1R << 32) | (ULONGLONG)w1L;
            }

            SIZE_T dBase = pIdx * 2U;
            dst64[dBase + 0U] = out[0];
            dst64[dBase + 1U] = out[1];
            dst64[dBase + 2U] = out[2];
            dst64[dBase + 3U] = out[3];
            dst64[dBase + 4U] = out[4];
            dst64[dBase + 5U] = out[5];
            dst64[dBase + 6U] = out[6];
            dst64[dBase + 7U] = out[7];
        }

        for (; pIdx < pairs; pIdx++) {
            ULONGLONG raw2 = src64[pIdx];

            ULONG c0 = cMask[frameMod];
            ULONG pre0 = (frameMod == 0) ? 0x8UL : 0x2UL;
            ULONG s0L = ((ULONG)(USHORT)(raw2 & 0xFFFFULL)) << 8;
            ULONG s0R = ((ULONG)(USHORT)((raw2 >> 16) & 0xFFFFULL)) << 8;
            ULONG w0L = Vc7AudPackSubframe24(s0L, c0, pre0);
            ULONG w0R = Vc7AudPackSubframe24(s0R, c0, 0x4UL);
            if (++frameMod == 192UL) {
                frameMod = 0;
            }

            ULONG c1 = cMask[frameMod];
            ULONG pre1 = (frameMod == 0) ? 0x8UL : 0x2UL;
            ULONG s1L = ((ULONG)(USHORT)((raw2 >> 32) & 0xFFFFULL)) << 8;
            ULONG s1R = ((ULONG)(USHORT)((raw2 >> 48) & 0xFFFFULL)) << 8;
            ULONG w1L = Vc7AudPackSubframe24(s1L, c1, pre1);
            ULONG w1R = Vc7AudPackSubframe24(s1R, c1, 0x4UL);
            if (++frameMod == 192UL) {
                frameMod = 0;
            }

            dst64[pIdx * 2U]      = ((ULONGLONG)w0R << 32) | (ULONGLONG)w0L;
            dst64[pIdx * 2U + 1U] = ((ULONGLONG)w1R << 32) | (ULONGLONG)w1L;
        }

        if ((FrameCount & 1UL) != 0 &&
            ((SIZE_T)FrameCount * sizeof(ULONG) <= SrcBytes) &&
            (pairs * 2U < dstQwords)) {
            const ULONG *src32 = (const ULONG *)PcmSrc;
            ULONG raw = src32[FrameCount - 1UL];
            ULONG c0 = cMask[frameMod];
            ULONG pre0 = (frameMod == 0) ? 0x8UL : 0x2UL;
            ULONG wL = Vc7AudPackSubframe24(((raw & 0xFFFFUL) << 8), c0, pre0);
            ULONG wR = Vc7AudPackSubframe24((((raw >> 16) & 0xFFFFUL) << 8), c0, 0x4UL);
            dst64[pairs * 2U] = ((ULONGLONG)wR << 32) | (ULONGLONG)wL;
            if (++frameMod == 192UL) {
                frameMod = 0;
            }
        }

        State->FrameMod192 = frameMod;
        return;
    }

    /*
     * Fast path 2: Stereo 24-in-32 / 32-bit PCM (8 bytes/frame -> 8 bytes/frame IEC958).
     * Gather 8 stereo frames (64B full burst) into general-purpose integer registers
     * BEFORE any Non-Cacheable store so Cortex-A76 merges all 8 loads into one AXI burst,
     * then emit 8 sequential 64-bit stores (64B Write-Combine burst).
     */
    if (channels == 2UL && State->ContainerBitsPerSample == 32UL) {
        const ULONGLONG *src64 = (const ULONGLONG *)PcmSrc;
        PULONGLONG dst64 = (PULONGLONG)IecDst;
        const SIZE_T maxFrames = min((SIZE_T)FrameCount, min(SrcBytes, DstBytes) / sizeof(ULONGLONG));

        SIZE_T f = 0;
        for (; f + 8U <= maxFrames; f += 8U) {
            ULONGLONG r0 = src64[f + 0U];
            ULONGLONG r1 = src64[f + 1U];
            ULONGLONG r2 = src64[f + 2U];
            ULONGLONG r3 = src64[f + 3U];
            ULONGLONG r4 = src64[f + 4U];
            ULONGLONG r5 = src64[f + 5U];
            ULONGLONG r6 = src64[f + 6U];
            ULONGLONG r7 = src64[f + 7U];

            #define VC7_FMT_STEREO32_ONE(rawVal, outVar) do { \
                ULONG cB_ = cMask[frameMod]; \
                ULONG pr_ = (frameMod == 0UL) ? 0x8UL : 0x2UL; \
                ULONG sL_ = ((ULONG)((rawVal) & 0xFFFFFFFFULL)) >> 8; \
                ULONG sR_ = ((ULONG)((rawVal) >> 32)) >> 8; \
                (outVar)  = ((ULONGLONG)Vc7AudPackSubframe24(sR_, cB_, 0x4UL) << 32) | \
                            (ULONGLONG)Vc7AudPackSubframe24(sL_, cB_, pr_); \
                if (++frameMod == 192UL) { frameMod = 0UL; } \
            } while (0)

            ULONGLONG o0, o1, o2, o3, o4, o5, o6, o7;
            VC7_FMT_STEREO32_ONE(r0, o0);
            VC7_FMT_STEREO32_ONE(r1, o1);
            VC7_FMT_STEREO32_ONE(r2, o2);
            VC7_FMT_STEREO32_ONE(r3, o3);
            VC7_FMT_STEREO32_ONE(r4, o4);
            VC7_FMT_STEREO32_ONE(r5, o5);
            VC7_FMT_STEREO32_ONE(r6, o6);
            VC7_FMT_STEREO32_ONE(r7, o7);
            #undef VC7_FMT_STEREO32_ONE

            dst64[f + 0U] = o0;
            dst64[f + 1U] = o1;
            dst64[f + 2U] = o2;
            dst64[f + 3U] = o3;
            dst64[f + 4U] = o4;
            dst64[f + 5U] = o5;
            dst64[f + 6U] = o6;
            dst64[f + 7U] = o7;
        }

        for (; f < maxFrames; f++) {
            ULONGLONG raw = src64[f];
            ULONG c0 = cMask[frameMod];
            ULONG pre0 = (frameMod == 0) ? 0x8UL : 0x2UL;
            ULONG sL = ((ULONG)(raw & 0xFFFFFFFFULL)) >> 8;
            ULONG sR = ((ULONG)(raw >> 32)) >> 8;
            ULONG wL = Vc7AudPackSubframe24(sL, c0, pre0);
            ULONG wR = Vc7AudPackSubframe24(sR, c0, 0x4UL);
            dst64[f] = ((ULONGLONG)wR << 32) | (ULONGLONG)wL;
            if (++frameMod == 192UL) {
                frameMod = 0;
            }
        }

        State->FrameMod192 = frameMod;
        return;
    }

    /*
     * General multichannel path (4, 6, 8 channels, 16-bit or 32-bit container).
     * Swaps Windows WAVEFORMATEXTENSIBLE ch 2 (FC) & ch 3 (LFE) -> CEA-861 ch 2 (LFE) & ch 3 (FC)
     * ONLY for 3.1 / 5.1 / 7.1 layouts (State->SwapCh2Ch3); preserves RL/RR order on 4ch Quad (CA=0x08).
     */
    const SIZE_T dstPairsPerFrame = (SIZE_T)(channels >> 1);
    const SIZE_T totalDstQwords   = DstBytes / sizeof(ULONGLONG);
    PULONGLONG dst64              = (PULONGLONG)IecDst;

    if (State->ContainerBitsPerSample == 16UL) {
        const USHORT *src16       = (const USHORT *)PcmSrc;
        const SIZE_T totalSamples = SrcBytes / sizeof(USHORT);

        for (SIZE_T f = 0; f < (SIZE_T)FrameCount; f++) {
            const SIZE_T sOff = f * (SIZE_T)channels;
            const SIZE_T dOff = f * dstPairsPerFrame;
            if (sOff + (SIZE_T)channels > totalSamples ||
                dOff + dstPairsPerFrame > totalDstQwords) {
                break;
            }

            ULONG cBit = cMask[frameMod];
            ULONG pre0 = (frameMod == 0) ? 0x8UL : 0x2UL;

            ULONG pair0 = *(const ULONG *)(&src16[sOff]);
            ULONG s0 = ((ULONG)(USHORT)(pair0 & 0xFFFFUL)) << 8;
            ULONG s1 = ((ULONG)(USHORT)((pair0 >> 16) & 0xFFFFUL)) << 8;
            dst64[dOff] = ((ULONGLONG)Vc7AudPackSubframe24(s1, cBit, 0x4UL) << 32) |
                          (ULONGLONG)Vc7AudPackSubframe24(s0, cBit, pre0);

            if (channels >= 4UL && dstPairsPerFrame >= 2U) {
                ULONG pair1 = *(const ULONG *)(&src16[sOff + 2U]);
                ULONG s2 = ((ULONG)(USHORT)(pair1 & 0xFFFFUL)) << 8;
                ULONG s3 = ((ULONG)(USHORT)((pair1 >> 16) & 0xFFFFUL)) << 8;
                if (State->SwapCh2Ch3) {
                    dst64[dOff + 1U] = ((ULONGLONG)Vc7AudPackSubframe24(s2, cBit, 0x4UL) << 32) |
                                       (ULONGLONG)Vc7AudPackSubframe24(s3, cBit, 0x4UL);
                } else {
                    dst64[dOff + 1U] = ((ULONGLONG)Vc7AudPackSubframe24(s3, cBit, 0x4UL) << 32) |
                                       (ULONGLONG)Vc7AudPackSubframe24(s2, cBit, 0x4UL);
                }
            }
            if (channels >= 6UL && dstPairsPerFrame >= 3U) {
                ULONG s4 = ((ULONG)src16[sOff + 4U]) << 8;
                ULONG s5 = ((ULONG)src16[sOff + 5U]) << 8;
                dst64[dOff + 2U] = ((ULONGLONG)Vc7AudPackSubframe24(s5, cBit, 0x4UL) << 32) |
                                   (ULONGLONG)Vc7AudPackSubframe24(s4, cBit, 0x4UL);
            }
            if (channels >= 8UL && dstPairsPerFrame >= 4U) {
                ULONG s6 = ((ULONG)src16[sOff + 6U]) << 8;
                ULONG s7 = ((ULONG)src16[sOff + 7U]) << 8;
                dst64[dOff + 3U] = ((ULONGLONG)Vc7AudPackSubframe24(s7, cBit, 0x4UL) << 32) |
                                   (ULONGLONG)Vc7AudPackSubframe24(s6, cBit, 0x4UL);
            }

            if (++frameMod == 192UL) {
                frameMod = 0;
            }
        }
    } else {
        const ULONGLONG *src64    = (const ULONGLONG *)PcmSrc;
        const SIZE_T totalSrcQw   = SrcBytes / sizeof(ULONGLONG);

        for (SIZE_T f = 0; f < (SIZE_T)FrameCount; f++) {
            const SIZE_T off = f * dstPairsPerFrame;
            if (off + dstPairsPerFrame > totalSrcQw ||
                off + dstPairsPerFrame > totalDstQwords) {
                break;
            }

            ULONG cBit = cMask[frameMod];
            ULONG pre0 = (frameMod == 0) ? 0x8UL : 0x2UL;

            ULONGLONG p0 = src64[off];
            ULONG s0 = ((ULONG)(p0 & 0xFFFFFFFFULL)) >> 8;
            ULONG s1 = ((ULONG)(p0 >> 32)) >> 8;
            dst64[off] = ((ULONGLONG)Vc7AudPackSubframe24(s1, cBit, 0x4UL) << 32) |
                         (ULONGLONG)Vc7AudPackSubframe24(s0, cBit, pre0);

            if (dstPairsPerFrame >= 2U) {
                ULONGLONG p1 = src64[off + 1U];
                ULONG s2 = ((ULONG)(p1 & 0xFFFFFFFFULL)) >> 8;
                ULONG s3 = ((ULONG)(p1 >> 32)) >> 8;
                if (State->SwapCh2Ch3) {
                    dst64[off + 1U] = ((ULONGLONG)Vc7AudPackSubframe24(s2, cBit, 0x4UL) << 32) |
                                      (ULONGLONG)Vc7AudPackSubframe24(s3, cBit, 0x4UL);
                } else {
                    dst64[off + 1U] = ((ULONGLONG)Vc7AudPackSubframe24(s3, cBit, 0x4UL) << 32) |
                                      (ULONGLONG)Vc7AudPackSubframe24(s2, cBit, 0x4UL);
                }
            }

            for (SIZE_T pair = 2U; pair < dstPairsPerFrame; pair++) {
                ULONGLONG pk = src64[off + pair];
                ULONG sA = ((ULONG)(pk & 0xFFFFFFFFULL)) >> 8;
                ULONG sB = ((ULONG)(pk >> 32)) >> 8;
                dst64[off + pair] = ((ULONGLONG)Vc7AudPackSubframe24(sB, cBit, 0x4UL) << 32) |
                                    (ULONGLONG)Vc7AudPackSubframe24(sA, cBit, 0x4UL);
            }

            if (++frameMod == 192UL) {
                frameMod = 0;
            }
        }
    }

    State->FrameMod192 = frameMod;
}
