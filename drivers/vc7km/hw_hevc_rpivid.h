/*
 * RasPutWin - BCM2712 BRCM2716 Stateless HEVC Decoder Hardware Definitions (hw_hevc_rpivid.h)
 *
 * Strictly clean-room Room B register, bitfield, Command-FIFO, SRAM, and L2 INTC
 * definitions derived solely from docs/blueprints/BCM2712_VIDEO_HW_SPEC.md Section 2.
 *
 * Apertures (mapped via ACPI\BRCM2720):
 *   - Vc7MmioHevcDec  (MMIO[31]): 0x1000800000 (64 KB)
 *   - Vc7MmioHevcIntc (MMIO[32]): 0x1000840000 (4 KB)
 *   - Vc7IrqHevc      (IRQ[7]) : GIC SPI 130 (level-sensitive, exclusive)
 *   - Clock                    : RPI_CLK_ID_HEVC (11)
 *
 * Copyright (c) 2026, RasPutWin Project.
 * SPDX-License-Identifier: BSD-2-Clause-Patent
 */

#ifndef _HW_HEVC_RPIVID_H_
#define _HW_HEVC_RPIVID_H_

/* =========================================================================
 * 1. HEVC_INTC ("ARGI" L2 Interrupt Controller @ 0x1000840000, GIC 130)
 * ========================================================================= */
#define HEVC_INTC_ICTRL                 0x0000UL
#define HEVC_INTC_ICFG0                 0x0004UL
#define HEVC_INTC_ICFG1                 0x0008UL
#define HEVC_INTC_ICFG2                 0x000CUL

#define HEVC_INTC_P1_PEND               (1UL << 0)  /* 0x01: Phase-1 complete IRQ pending (W1C) */
#define HEVC_INTC_P1_EN                 (1UL << 2)  /* 0x04: Phase-1 IRQ enable */
#define HEVC_INTC_P2_PEND               (1UL << 4)  /* 0x10: Phase-2 complete IRQ pending (W1C) */
#define HEVC_INTC_P2_EN                 (1UL << 6)  /* 0x40: Phase-2 IRQ enable */
#define HEVC_INTC_ENABLE_ALL            (HEVC_INTC_P1_EN | HEVC_INTC_P2_EN)     /* 0x44 */
#define HEVC_INTC_CLEAR_ALL             (HEVC_INTC_P1_PEND | HEVC_INTC_P2_PEND) /* 0x11 */
#define HEVC_INTC_ICFG1_POR             0x00005555UL

/* =========================================================================
 * 2. Phase-1 CABAC / Entropy / Command-FIFO Registers (0x1000800000)
 * ========================================================================= */
#define HEVC_P1_SPS_CFG0                0x0000UL
#define HEVC_P1_SPS_CFG1                0x0004UL
#define HEVC_P1_PPS_CFG                 0x0008UL
#define HEVC_P1_SLICE_CFG               0x000CUL
#define HEVC_P1_TILE_START              0x0010UL
#define HEVC_P1_TILE_END                0x0014UL
#define HEVC_P1_SLICE_START             0x0018UL
#define HEVC_P1_SYNC_EDGE               0x001CUL
#define HEVC_P1_SLICE_QP                0x0030UL
#define HEVC_P1_SEG_START               0x0034UL
#define HEVC_P1_SEG_TRIGGER             0x0038UL
#define HEVC_P1_HW_CAPS                 0x003CUL
#define HEVC_P1_BS_BASE                 0x0040UL
#define HEVC_P1_BS_LEN                  0x0044UL
#define HEVC_P1_BS_CTRL                 0x0048UL
#define HEVC_P1_BS_STATUS               0x004CUL
#define HEVC_P1_PU_BASE                 0x0050UL
#define HEVC_P1_PU_STRIDE               0x0054UL
#define HEVC_P1_COEFF_BASE              0x0058UL
#define HEVC_P1_COEFF_STRIDE            0x005CUL
#define HEVC_P1_SRAM4000_CTL            0x0060UL
#define HEVC_P1_PIC_CTB_MAX             0x0064UL
#define HEVC_P1_CMD_WAIT                0x0068UL
#define HEVC_P1_CMD_BASE                0x006CUL
#define HEVC_P1_CMD_LEN                 0x0070UL
#define HEVC_P1_CMD_RDPTR               0x0074UL

/* Phase-1 On-Chip SRAM Windows */
#define HEVC_P1_SRAM_CABAC              0x1000UL    /* 154 bytes = 39 u32 words */
#define HEVC_P1_SRAM_CABAC_WORDS        39UL
#define HEVC_P1_SRAM_CABAC_BYTES        154UL
#define HEVC_P1_SRAM_SCALING            0x2000UL    /* 4064 bytes = 1016 u32 words */
#define HEVC_P1_SRAM_SCALING_WORDS      1016UL
#define HEVC_P1_SRAM_SLICE              0x4000UL

/* Phase-1 Bitfield & Control Constants */
#define HEVC_P1_SPS1_CHROMA_420         (1UL << 16)
#define HEVC_P1_SPS1_AMP_EN             (1UL << 18)
#define HEVC_P1_SPS1_PCM_EN             (1UL << 19)
#define HEVC_P1_SPS1_SCALING_LIST_EN    (1UL << 20)
#define HEVC_P1_SPS1_STRONG_SMOOTH_EN   (1UL << 21)

#define HEVC_P1_PPS_CU_QP_DELTA_EN      (1UL << 4)
#define HEVC_P1_PPS_TRANSQUANT_BYPASS   (1UL << 5)
#define HEVC_P1_PPS_TRANSFORM_SKIP_EN   (1UL << 6)
#define HEVC_P1_PPS_SIGN_DATA_HIDING    (1UL << 7)
#define HEVC_P1_PPS_CONSTRAINED_INTRA   (1UL << 24)

#define HEVC_P1_SLICE_SAO_LUMA          (1UL << 14)
#define HEVC_P1_SLICE_SAO_CHROMA        (1UL << 15)

#define HEVC_P1_TRIG_END_SLICE          0x01UL
#define HEVC_P1_TRIG_END_SEG            0x02UL
#define HEVC_P1_TRIG_WPP_SAVE           0x05UL

#define HEVC_P1_STATUS_IDLE_OK          0x01UL
#define HEVC_P1_STATUS_ERROR            0x04UL

#define HEVC_P1_BS_CTRL_RESET           0x80UL
#define HEVC_P1_BS_CTRL_START           0x40UL

#define HEVC_P1_WAIT_BS_CABAC           0x00014500UL
#define HEVC_P1_WAIT_SUBSTREAM          0x00014014UL

/* =========================================================================
 * 3. Phase-2 Reconstruction / DPB / SAND128 / ColMV Registers (0x8000..0x90FC)
 * ========================================================================= */
#define HEVC_P2_PU_BASE                 0x8000UL
#define HEVC_P2_PU_STRIDE               0x8004UL
#define HEVC_P2_COEFF_BASE              0x8008UL
#define HEVC_P2_COEFF_STRIDE            0x800CUL
#define HEVC_P2_START_CTB_ROWS          0x8010UL
#define HEVC_P2_CONFIG                  0x8014UL
#define HEVC_P2_DST_Y_BASE              0x8018UL
#define HEVC_P2_DST_Y_STRIDE            0x801CUL
#define HEVC_P2_DST_C_BASE              0x8020UL
#define HEVC_P2_DST_C_STRIDE            0x8024UL
#define HEVC_P2_STATUS_CTB              0x8028UL
#define HEVC_P2_PIC_SIZE                0x802CUL
#define HEVC_P2_COLMV_WR_BASE           0x8030UL
#define HEVC_P2_COLMV_WR_STRIDE         0x8034UL
#define HEVC_P2_COLMV_RD_BASE           0x8038UL
#define HEVC_P2_COLMV_RD_STRIDE         0x803CUL
#define HEVC_P2_CURR_POC                0x8040UL

#define HEVC_P2_DPB_BASE                0x9000UL
#define HEVC_P2_DPB_SLOT_STRIDE         0x0010UL

#define HEVC_P2_CFG_P030_10BIT          (3UL << 8)
#define HEVC_P2_CFG_CONSTR_INTRA        (1UL << 13)
#define HEVC_P2_CFG_STRONG_SMOOTH       (1UL << 14)
#define HEVC_P2_CFG_COLMV_WR_EN         (1UL << 15)
#define HEVC_P2_CFG_CONST_EN            (1UL << 17)
#define HEVC_P2_CFG_COLMV_RD_EN         (1UL << 19)

/* =========================================================================
 * 4. Command-FIFO Entry & Contiguous 38-Bit Memory Sizing
 * ========================================================================= */
typedef struct _BRCM2716_CMD_ENTRY {
    ULONG MmioOffset;
    ULONG Value;
} BRCM2716_CMD_ENTRY, *PBRCM2716_CMD_ENTRY;

#define VC7_HEVC_PHYS_LIMIT_38BIT       0x3FFFFFFFFFULL /* phys_addr >> 6 fits in 32 bits */
#define VC7_HEVC_ADDR_SHIFT             6UL

/* Lazy Phase-1 PU + COEFF contiguous scratch pool: 32 MB initial -> 64 MB auto-grow */
#define VC7_HEVC_SCRATCH_INIT_PU_BYTES    (6ULL * 1024ULL * 1024ULL)
#define VC7_HEVC_SCRATCH_INIT_COEFF_BYTES (26ULL * 1024ULL * 1024ULL)
#define VC7_HEVC_SCRATCH_INIT_TOTAL_BYTES (VC7_HEVC_SCRATCH_INIT_PU_BYTES + VC7_HEVC_SCRATCH_INIT_COEFF_BYTES)
#define VC7_HEVC_SCRATCH_MAX_PU_BYTES     (12ULL * 1024ULL * 1024ULL)
#define VC7_HEVC_SCRATCH_MAX_COEFF_BYTES  (52ULL * 1024ULL * 1024ULL)
#define VC7_HEVC_SCRATCH_MAX_TOTAL_BYTES  (VC7_HEVC_SCRATCH_MAX_PU_BYTES + VC7_HEVC_SCRATCH_MAX_COEFF_BYTES)

#define VC7_HEVC_CMDBUF_BYTES             (256ULL * 1024ULL) /* 32,768 Command-FIFO entries */
#define VC7_HEVC_CMDBUF_MAX_ENTRIES       ((ULONG)(VC7_HEVC_CMDBUF_BYTES / sizeof(BRCM2716_CMD_ENTRY)))
#define VC7_HEVC_BS_INIT_BYTES            (4ULL * 1024ULL * 1024ULL)
#define VC7_HEVC_BS_MAX_BYTES             (16ULL * 1024ULL * 1024ULL)
#define VC7_HEVC_MAX_DPB_ARRAY_SLICES     128UL

#endif /* _HW_HEVC_RPIVID_H_ */
