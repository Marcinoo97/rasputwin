/** @file
 *
 *  Broadcom BCM2712 (C1 & D0) Complete Register & Interrupt Definitions
 *
 *  Copyright (c) 2023-2024, Mario Bălănică <mariobalanica02@gmail.com>
 *  Copyright (c) 2026, RasPutWin Contributors
 *
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#ifndef __BCM2712_H__
#define __BCM2712_H__

#define BCM2712_IO_BASE                                   0x1000000000
#define BCM2712_IO_LENGTH                                 0x1000000000

#define BCM2712_LEGACY_BUS_BASE                           0x107c000000
#define BCM2712_LEGACY_BUS_LENGTH                         0x4000000

//
// Core SoC Peripherals (0x107c000000 .. 0x107fffffff)
//
#define BCM2712_SYSTEM_TIMER_BASE                         0x107c003000
#define BCM2712_SYSTEM_TIMER_LENGTH                       0x1000

#define BCM2712_VC_MBOX_BASE                              0x107c013880
#define BCM2712_VC_MBOX_LENGTH                            0x40

#define BCM2712_PL011_UART0_BASE                          0x107d001000
#define BCM2712_PL011_LENGTH                              0x200

#define BCM2712_SPI10_BASE                                0x107d004000
#define BCM2712_SPI10_LENGTH                              0x200

#define BCM2712_I2C10_BASE                                0x107d005600
#define BCM2712_I2C10_LENGTH                              0x20

#define BCM2712_PM_WDT_BASE                               0x107d200000
#define BCM2712_PM_WDT_LENGTH                             0x308

#define BCM2712_RNG200_BASE                               0x107d208000
#define BCM2712_RNG200_LENGTH                             0x28

#define BCM2712_SOC_L2_INTC_BASE                          0x107d503000
#define BCM2712_SOC_L2_INTC_LENGTH                        0x18

#define BCM2712_PINCTRL_BASE                              0x107d504100
#define BCM2712_PINCTRL_LENGTH                            0x30
#define BCM2712_D0_PINCTRL_LENGTH                         0x20

#define BCM2712_BSC_L2_INTC_BASE                          0x107d508380
#define BCM2712_BSC_L2_INTC_LENGTH                        0x10

#define BCM2712_GIO_L2_INTC_BASE                          0x107d508400
#define BCM2712_GIO_L2_INTC_LENGTH                        0x10

#define BCM2712_BRCMSTB_GIO_BASE                          0x107d508500
#define BCM2712_BRCMSTB_GIO_LENGTH                        0x40

#define BCM2712_BT_UART_BASE                              0x107d50c000
#define BCM2712_BT_UART_LENGTH                            0x20

#define BCM2712_AON_L2_INTC_BASE                          0x107d510600
#define BCM2712_AON_L2_INTC_LENGTH                        0x30

#define BCM2712_PINCTRL_AON_BASE                          0x107d510700
#define BCM2712_PINCTRL_AON_LENGTH                        0x20
#define BCM2712_D0_PINCTRL_AON_LENGTH                     0x1C

#define BCM2712_BRCMSTB_GIO_AON_BASE                      0x107d517c00
#define BCM2712_BRCMSTB_GIO_AON_LENGTH                    0x40

#define BCM2712_AVS_MONITOR_BASE                          0x107d542000
#define BCM2712_AVS_MONITOR_LENGTH                        0xf00
#define BCM2712_AVS_RO_TEMP_STATUS                        0x107d542200

//
// VideoCore VII Display Engine & Dual HDMI Video/Audio (0x107c400000 .. 0x107d511100)
//
#define BCM2712_PV0_BASE                                  0x107c410000
#define BCM2712_PV1_BASE                                  0x107c411000
#define BCM2712_PV_LENGTH                                 0x100

#define BCM2712_MOP_BASE                                  0x107c500000
#define BCM2712_MOP_LENGTH                                0x28
#define BCM2712_MOPLET_BASE                               0x107c501000
#define BCM2712_MOPLET_LENGTH                             0x20
#define BCM2712_DISP_L2_INTC_BASE                         0x107c502000
#define BCM2712_DISP_L2_INTC_LENGTH                       0x30
#define BCM2712_HVS_BASE                                  0x107c580000
#define BCM2712_HVS_LENGTH                                0x1a000

#define BCM2712_DVP_BASE                                  0x107c700000
#define BCM2712_DVP_LENGTH                                0x10
#define BCM2712_MAI_HD_BASE                               0x107c720000
#define BCM2712_MAI_HD_LENGTH                             0x100

#define BCM2712_HDMI0_CSC_BASE                            0x107c700100
#define BCM2712_HDMI0_DVP_BASE                            0x107c701000
#define BCM2712_HDMI0_TX_BASE                             0x107c701400
#define BCM2712_HDMI0_PHY_BASE                            0x107c701d00
#define BCM2712_HDMI0_RM_BASE                             0x107c702000
#define BCM2712_HDMI0_PKT_BASE                            0x107c703800
#define BCM2712_HDMI0_META_BASE                           0x107c704000
#define BCM2712_HDMI0_DDC_BASE                            0x107d508200
#define BCM2712_HDMI0_CEC_BASE                            0x107d510800

#define BCM2712_HDMI1_CSC_BASE                            0x107c700180
#define BCM2712_HDMI1_DVP_BASE                            0x107c706000
#define BCM2712_HDMI1_TX_BASE                             0x107c706400
#define BCM2712_HDMI1_PHY_BASE                            0x107c706d00
#define BCM2712_HDMI1_RM_BASE                             0x107c707000
#define BCM2712_HDMI1_PKT_BASE                            0x107c708800
#define BCM2712_HDMI1_META_BASE                           0x107c709000
#define BCM2712_HDMI1_DDC_BASE                            0x107d508280
#define BCM2712_HDMI1_CEC_BASE                            0x107d511000

//
// AXI Bus High-Throughput Subsystems (0x1000000000 .. 0x1003ffffff)
//
#define BCM2712_IOMMU0_BASE                               0x1000005100
#define BCM2712_IOMMU1_BASE                               0x1000005200
#define BCM2712_IOMMU2_BASE                               0x1000005280
#define BCM2712_IOMMUC_BASE                               0x1000005b00
#define BCM2712_IOMMU_LENGTH                              0x80

#define BCM2712_DMA0_BASE                                 0x1000010000
#define BCM2712_DMA1_BASE                                 0x1000010600
#define BCM2712_DMA_LENGTH                                0x600

#define BCM2712_MIP0_BASE                                 0x1000130000
#define BCM2712_MIP1_BASE                                 0x1000131000
#define BCM2712_MIP_LENGTH                                0xc0

#define BCM2712_USB_OTG_BASE                              0x1000480000
#define BCM2712_USB_OTG_LENGTH                            0x10000

#define BCM2712_HEVC_DEC_BASE                             0x1000800000
#define BCM2712_HEVC_DEC_LENGTH                           0x10000
#define BCM2712_HEVC_INTC_BASE                            0x1000840000
#define BCM2712_HEVC_INTC_LENGTH                          0x1000

#define BCM2712_PISP_BE_BASE                              0x1000880000
#define BCM2712_PISP_BE_LENGTH                            0x4000

#define BCM2712_BRCMSTB_SDIO1_HOST_BASE                   0x1000fff000
#define BCM2712_BRCMSTB_SDIO1_CFG_BASE                    0x1000fff400
#define BCM2712_BRCMSTB_SDIO2_HOST_BASE                   0x1001100000
#define BCM2712_BRCMSTB_SDIO2_CFG_BASE                    0x1001100400
#define BCM2712_BRCMSTB_SDIO_HOST_LENGTH                  0x260
#define BCM2712_BRCMSTB_SDIO_CFG_LENGTH                   0x200

#define BCM2712_GENET_BASE                                0x1001300000
#define BCM2712_GENET_LENGTH                              0x20010

#define BCM2712_V3D_HUB_BASE                              0x1002000000
#define BCM2712_V3D_HUB_LENGTH                            0x4000
#define BCM2712_V3D_CORE0_BASE                            0x1002008000
#define BCM2712_V3D_CORE0_LENGTH                          0x6000
#define BCM2712_V3D_SMS_BASE                              0x1002030800
#define BCM2712_V3D_SMS_LENGTH                            0x700

#define BCM2712_BRCMSTB_PCIE0_BASE                        0x1000100000
#define BCM2712_BRCMSTB_PCIE0_CPU_MEM_BASE                0x1700000000
#define BCM2712_BRCMSTB_PCIE0_CPU_MEM64_BASE              0x1400000000
#define BCM2712_BRCMSTB_PCIE1_BASE                        0x1000110000
#define BCM2712_BRCMSTB_PCIE1_CPU_MEM_BASE                0x1b00000000
#define BCM2712_BRCMSTB_PCIE1_CPU_MEM64_BASE              0x1800000000
#define BCM2712_BRCMSTB_PCIE2_BASE                        0x1000120000
#define BCM2712_BRCMSTB_PCIE2_CPU_MEM_BASE                0x1f00000000
#define BCM2712_BRCMSTB_PCIE2_CPU_MEM64_BASE              0x1c00000000
#define BCM2712_BRCMSTB_PCIE_LENGTH                       0x9310
#define BCM2712_BRCMSTB_PCIE_MEM_SIZE                     0xfffffffc
#define BCM2712_BRCMSTB_PCIE_MEM64_SIZE                   0x300000000
#define BCM2712_BRCMSTB_PCIE_COUNT                        3

#endif // __BCM2712_H__
