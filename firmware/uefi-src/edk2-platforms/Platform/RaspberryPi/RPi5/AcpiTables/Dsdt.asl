/** @file
 *
 *  Differentiated System Definition Table (DSDT) — Complete RPi5 Topology
 *
 *  Covers all BCM2712 (C1 & D0) SoC, VideoCore VII GPU/Display/Audio/HEVC,
 *  PiSP ISP, DMA, IOMMU, MIP, SDHCI, Wi-Fi, Bluetooth, GPIO, Watchdog, RNG,
 *  VPU Mailbox, Power Button, PCIe Root Complexes, and RP1 Southbridge devices.
 *
 *  Copyright (c) 2023-2024, Mario Bălănică <mariobalanica02@gmail.com>
 *  Copyright (c) 2026, RasPutWin Contributors
 *
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#include <IndustryStandard/Bcm2712.h>
#include <RpiPlatformVarStoreData.h>

#include "AcpiTables.h"

DefinitionBlock ("Dsdt.aml", "DSDT", 2, "RPIFDN", "RPI5    ", 3)
{
  Scope (\_SB_)
  {
    //
    // Runtime silicon stepping flag patched by RpiPlatformDxe (0 = C1, 1 = D0)
    //
    Name (ISDO, 0x0)

    //
    // Platform-Wide OSPM Capabilities (\_SB._OSC, ACPI 6.5 Section 6.2.11.2)
    // Acknowledges CPPC v1/v2/v3 & Flexible Address Space (bits 5, 6, 12) for
    // Windows 11 Processor Power Management and Linux cppc_cpufreq.
    //
    Method (_OSC, 4, Serialized) {
      CreateDWordField (Arg3, 0x00, STS0)
      CreateDWordField (Arg3, 0x04, CAP0)

      If (Arg0 == ToUUID ("0811b06e-4a27-44f9-8d60-3cbbc22e7b48")) {
        If (Arg1 == 1) {
          STS0 &= ~0x1E

          If ((CAP0 & 0x0180) != 0) {
            CAP0 &= ~0x0180
            STS0 |= 0x10
          }
        } Else {
          STS0 = (STS0 & ~0x1E) | 0x0A
        }
      } Else {
        STS0 = (STS0 & ~0x1E) | 0x06
      }

      Return (Arg3)
    }

    //
    // 4x ARM Cortex-A76 Cores (2.4 GHz nominal, DVFS via VPU Mailbox)
    //
    Device (CPU0) {
      Name (_HID, "ACPI0007")
      Name (_UID, 0x0)
      Name (_STA, 0xF)
    }

    Device (CPU1) {
      Name (_HID, "ACPI0007")
      Name (_UID, 0x1)
      Name (_STA, 0xF)
    }

    Device (CPU2) {
      Name (_HID, "ACPI0007")
      Name (_UID, 0x2)
      Name (_STA, 0xF)
    }

    Device (CPU3) {
      Name (_HID, "ACPI0007")
      Name (_UID, 0x3)
      Name (_STA, 0xF)
    }

    //
    // Control-Method Power Button
    //
    Device (PWRB) {
      Name (_HID, "PNP0C0C")
      Name (_UID, 0x0)
      Name (_STA, 0xF)
    }

    //
    // BCM2712 Legacy SoC Bus (0x107c000000 .. 0x107fffffff)
    // NOTE: No _DMA 1 GB cap is placed on SOCB itself; bcm2712mbox enforces <1 GB
    // allocation via MmAllocateContiguousMemorySpecifyCache for VPU mailbox buffers,
    // while VideoCore VII display/GPU/HEVC engines require full 40-bit SDRAM DMA.
    //
    Device (SOCB) {
      Name (_HID, "ACPI0004")
      Name (_UID, 0x0)
      Name (_CCA, 0x0)

      //
      // PL011 3-Pin Debug UART Port (C1 GSIV 153 / D0 GSIV 152)
      // Inbox Windows SerPL011.sys requires a full 4 KB (0x1000) PrimeCell register
      // aperture in _CRS (otherwise failing PrepareHardware with 0xC014000F), and
      // SerCx2.sys reads "SerCx-FriendlyName" from _DSD to publish GUID_DEVINTERFACE_COMPORT.
      //
      Device (URT0) {
        Name (_HID, "ARMH0011")
        Name (_UID, 0x0)
        Name (_CCA, 0x0)
        Name (UINT, PL011_DEBUG_INTERRUPT)

        Method (_CRS, 0x0, Serialized) {
          Name (RBUF, ResourceTemplate () {
            QWORDMEMORY_BUF (00, ResourceConsumer)
            Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive,,, UI01) { PL011_DEBUG_INTERRUPT }
          })
          QWORD_SET (00, PL011_DEBUG_BASE_ADDRESS, 0x1000, 0)
          CreateDwordField (RBUF, UI01._INT, IN01)
          IN01 = UINT
          Return (RBUF)
        }

        Name (_DSD, Package () {
          ToUUID ("daffd814-6eba-4d8c-8a91-bc9bbf4aa301"),
          Package () {
            Package () { "clock-frequency", PL011_DEBUG_CLOCK_FREQUENCY },
            Package () { "SerCx-FriendlyName", "DebugUART" }
          }
        })
      }

      //
      // VideoCore VII VPU Property Mailbox (Firmware Clocks, Power, RTC, OTP, SPI Flash)
      //
      Device (MBOX) {
        Name (_HID, "BRCM2835")
        Name (_UID, 0x0)
        Name (_CCA, 0x0)

        Method (_CRS, 0x0, Serialized) {
          Name (RBUF, ResourceTemplate () {
            QWORDMEMORY_BUF (00, ResourceConsumer)
            Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 65 }
          })
          QWORD_SET (00, BCM2712_VC_MBOX_BASE, BCM2712_VC_MBOX_LENGTH, 0)
          Return (RBUF)
        }
      }

      //
      // BCM2712 1 MHz System Timer
      //
      Device (STMR) {
        Name (_HID, "BRCM2836")
        Name (_UID, 0x0)
        Name (_CCA, 0x0)

        Method (_CRS, 0x0, Serialized) {
          Name (RBUF, ResourceTemplate () {
            QWORDMEMORY_BUF (00, ResourceConsumer)
            Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 96, 97, 98, 99 }
          })
          QWORD_SET (00, BCM2712_SYSTEM_TIMER_BASE, BCM2712_SYSTEM_TIMER_LENGTH, 0)
          Return (RBUF)
        }
      }

      //
      // BCM2712 Main GPIO & Pinmux Controller (GIO + C1/D0 Pinctrl + L2 INTC)
      //
      Device (GIO0) {
        Name (_HID, "BRCM2710")
        Name (_UID, 0x0)
        Name (_CCA, 0x0)

        Method (_CRS, 0x0, Serialized) {
          Name (RBUF, ResourceTemplate () {
            QWORDMEMORY_BUF (00, ResourceConsumer) // GIO
            QWORDMEMORY_BUF (01, ResourceConsumer) // PINCTRL (0x30 C1 / 0x20 D0)
            QWORDMEMORY_BUF (02, ResourceConsumer) // GIO L2 INTC
            Interrupt (ResourceConsumer, Level, ActiveHigh, Shared) { 276 }
          })
          If (ISDO == 1) {
            Local0 = BCM2712_D0_PINCTRL_LENGTH
          } Else {
            Local0 = BCM2712_PINCTRL_LENGTH
          }
          QWORD_SET (00, BCM2712_BRCMSTB_GIO_BASE, BCM2712_BRCMSTB_GIO_LENGTH, 0)
          QWORD_SET (01, BCM2712_PINCTRL_BASE, Local0, 0)
          QWORD_SET (02, BCM2712_GIO_L2_INTC_BASE, BCM2712_GIO_L2_INTC_LENGTH, 0)
          Return (RBUF)
        }

        Name (_DSD, Package () {
          ToUUID ("daffd814-6eba-4d8c-8a91-bc9bbf4aa301"),
          Package () {
            Package () { "pwr-button-gpio", 20 },
            Package () { "wl-on-gpio", 28 },
            Package () { "bt-on-gpio", 29 }
          }
        })
      }

      //
      // BCM2712 Always-On GPIO & Pinmux Controller (GIO_AON + C1/D0 AON Pinctrl)
      //
      Device (GIOA) {
        Name (_HID, "BRCM271A")
        Name (_UID, 0x0)
        Name (_CCA, 0x0)

        Method (_CRS, 0x0, Serialized) {
          Name (RBUF, ResourceTemplate () {
            QWORDMEMORY_BUF (00, ResourceConsumer) // GIO_AON
            QWORDMEMORY_BUF (01, ResourceConsumer) // PINCTRL_AON (0x20 C1 / 0x1C D0)
          })
          If (ISDO == 1) {
            Local0 = BCM2712_D0_PINCTRL_AON_LENGTH
          } Else {
            Local0 = BCM2712_PINCTRL_AON_LENGTH
          }
          QWORD_SET (00, BCM2712_BRCMSTB_GIO_AON_BASE, BCM2712_BRCMSTB_GIO_AON_LENGTH, 0)
          QWORD_SET (01, BCM2712_PINCTRL_AON_BASE, Local0, 0)
          Return (RBUF)
        }

        Name (_DSD, Package () {
          ToUUID ("daffd814-6eba-4d8c-8a91-bc9bbf4aa301"),
          Package () {
            Package () { "sd-1v8-gpio", 3 },
            Package () { "sd-cdet-gpio", 5 },
            Package () { "act-led-gpio", 9 }
          }
        })
      }

      //
      // BCM7271 High-Speed HCI UART & CYW43455 Bluetooth 5.0 Radio
      //
      Device (UABT) {
        Name (_HID, "BRCM7271")
        Name (_UID, 0x0)
        Name (_CCA, 0x0)

        Method (_CRS, 0x0, Serialized) {
          Name (RBUF, ResourceTemplate () {
            QWORDMEMORY_BUF (00, ResourceConsumer)
            Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 308 }
          })
          QWORD_SET (00, BCM2712_BT_UART_BASE, BCM2712_BT_UART_LENGTH, 0)
          Return (RBUF)
        }

        Name (_DSD, Package () {
          ToUUID ("daffd814-6eba-4d8c-8a91-bc9bbf4aa301"),
          Package () {
            Package () { "clock-frequency", 96000000 },
            Package () { "reg-shift", 2 },
            Package () { "reg-io-width", 4 }
          }
        })

        Device (BTH0) {
          Name (_HID, "BCM2E7E")
          Name (_UID, 0x0)

          // Patched at boot by RpiPlatformDxe with 48-bit factory OTP BD_ADDR
          Name (BMAC, 0x0000D83ADD980BD9)

          Method (_CRS, 0x0, Serialized) {
            Name (SBUF, ResourceTemplate () {
              UartSerialBusV2 (
                115200,
                DataBitsEight,
                StopBitsOne,
                0xC0,
                LittleEndian,
                ParityTypeNone,
                FlowControlHardware,
                64,
                64,
                "\\_SB.SOCB.UABT",
                0x00,
                ResourceConsumer
              )
            })
            Return (SBUF)
          }

          Method (_DSD, 0, Serialized) {
            Name (BDAD, Package (6) { 0, 0, 0, 0, 0, 0 })
            BDAD[0] = (BMAC >> 0) & 0xFF
            BDAD[1] = (BMAC >> 8) & 0xFF
            BDAD[2] = (BMAC >> 16) & 0xFF
            BDAD[3] = (BMAC >> 24) & 0xFF
            BDAD[4] = (BMAC >> 32) & 0xFF
            BDAD[5] = (BMAC >> 40) & 0xFF

            Return (Package () {
              ToUUID ("daffd814-6eba-4d8c-8a91-bc9bbf4aa301"),
              Package () {
                Package () { "max-speed", 3000000 },
                Package () { "bt-on-gpio", 29 },
                Package () { "local-bd-address", BDAD }
              }
            })
          }
        }
      }

      //
      // BCM2711/2712 RNG200 True Hardware Random Number Generator
      //
      Device (RNG0) {
        Name (_HID, "BRCM2718")
        Name (_UID, 0x0)
        Name (_CCA, 0x0)

        Method (_CRS, 0x0, Serialized) {
          Name (RBUF, ResourceTemplate () {
            QWORDMEMORY_BUF (00, ResourceConsumer)
          })
          QWORD_SET (00, BCM2712_RNG200_BASE, BCM2712_RNG200_LENGTH, 0)
          Return (RBUF)
        }
      }

      //
      // BCM2712 Power Management & Hardware Watchdog Timer
      //
      Device (WDT0) {
        Name (_HID, "BRCM2719")
        Name (_UID, 0x0)
        Name (_CCA, 0x0)

        Method (_CRS, 0x0, Serialized) {
          Name (RBUF, ResourceTemplate () {
            QWORDMEMORY_BUF (00, ResourceConsumer)
          })
          QWORD_SET (00, BCM2712_PM_WDT_BASE, BCM2712_PM_WDT_LENGTH, 0)
          Return (RBUF)
        }
      }

      //
      // BCM2712 Boot SPI10 Controller & BSC I2C10
      //
      Device (SP10) {
        Name (_HID, "BRCM2715")
        Name (_UID, 0x0)
        Name (_CCA, 0x0)

        Method (_CRS, 0x0, Serialized) {
          Name (RBUF, ResourceTemplate () {
            QWORDMEMORY_BUF (00, ResourceConsumer)
            Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 150 }
          })
          QWORD_SET (00, BCM2712_SPI10_BASE, BCM2712_SPI10_LENGTH, 0)
          Return (RBUF)
        }

        Method (_DSD, 0, Serialized) {
          If (ISDO == 1) {
            Return (Package () {
              ToUUID ("daffd814-6eba-4d8c-8a91-bc9bbf4aa301"),
              Package () {
                Package () { "tx-dma-dreq", 3 },
                Package () { "rx-dma-dreq", 4 }
              }
            })
          }
          Return (Package () {
            ToUUID ("daffd814-6eba-4d8c-8a91-bc9bbf4aa301"),
            Package () {
              Package () { "tx-dma-dreq", 6 },
              Package () { "rx-dma-dreq", 7 }
            }
          })
        }
      }

      Device (IC10) {
        Name (_HID, "BRCM271B")
        Name (_UID, 0x0)
        Name (_CCA, 0x0)

        Method (_CRS, 0x0, Serialized) {
          Name (RBUF, ResourceTemplate () {
            QWORDMEMORY_BUF (00, ResourceConsumer)
            Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 149 }
          })
          QWORD_SET (00, BCM2712_I2C10_BASE, BCM2712_I2C10_LENGTH, 0)
          Return (RBUF)
        }
      }

      //
      // BCM2712 AVS Ring-Oscillator & Die Thermal/Voltage Sensor Block
      //
      Device (AVSM) {
        Name (_HID, "BRCM2714")
        Name (_UID, 0x0)
        Name (_CCA, 0x0)

        Method (_CRS, 0x0, Serialized) {
          Name (RBUF, ResourceTemplate () {
            QWORDMEMORY_BUF (00, ResourceConsumer)
          })
          QWORD_SET (00, BCM2712_AVS_MONITOR_BASE, BCM2712_AVS_MONITOR_LENGTH, 0)
          Return (RBUF)
        }
      }

    } // Device (SOCB)

    //
    // Unified VideoCore VII WDDM Graphics Adapter (HVS6 + Dual HDMI 2.0 + V3D 7.1.6 + 4Kp60 HEVC)
    //
    // Consolidated under a single ACPI\BRCM2720 node with unrestricted 40-bit AXI SDRAM DMA so
    // Windows dxgkrnl.sys manages Display, Node 0 (V3D 7.1.6), and Node 1 (BRCM2716 HEVC)
    // natively inside one unified vc7km.sys WDDM miniport with zero cross-driver shims.
    //
    Device (VC7D) {
      Name (_HID, "BRCM2720")
      Name (_UID, 0x0)
      Name (_CCA, 0x0)
      Name (_STA, 0x0F)
      Name (_DEP, Package () { \_SB.SOCB.MBOX })

      Method (_CRS, 0x0, Serialized) {
        Name (RBUF, ResourceTemplate () {
          QWORDMEMORY_BUF (00, ResourceConsumer) // 00: HVS6 Compositor    (0x107c580000)
          QWORDMEMORY_BUF (01, ResourceConsumer) // 01: MOP                (0x107c500000)
          QWORDMEMORY_BUF (02, ResourceConsumer) // 02: MOPLET             (0x107c501000)
          QWORDMEMORY_BUF (03, ResourceConsumer) // 03: DISP L2 INTC       (0x107c502000)
          QWORDMEMORY_BUF (04, ResourceConsumer) // 04: PixelValve0        (0x107c410000)
          QWORDMEMORY_BUF (05, ResourceConsumer) // 05: PixelValve1        (0x107c411000)
          QWORDMEMORY_BUF (06, ResourceConsumer) // 06: DVP Clocks         (0x107c700000)
          QWORDMEMORY_BUF (07, ResourceConsumer) // 07: MAI HDMI Audio     (0x107c720000)
          QWORDMEMORY_BUF (08, ResourceConsumer) // 08: AON HDMI INTC      (0x107d510600)
          QWORDMEMORY_BUF (09, ResourceConsumer) // 09: BSC DDC INTC       (0x107d508380)
          QWORDMEMORY_BUF (10, ResourceConsumer) // 10: HDMI0 TX           (0x107c701400)
          QWORDMEMORY_BUF (11, ResourceConsumer) // 11: HDMI0 DVP          (0x107c701000)
          QWORDMEMORY_BUF (12, ResourceConsumer) // 12: HDMI0 PHY          (0x107c701d00)
          QWORDMEMORY_BUF (13, ResourceConsumer) // 13: HDMI0 RM           (0x107c702000)
          QWORDMEMORY_BUF (14, ResourceConsumer) // 14: HDMI0 Packet RAM   (0x107c703800)
          QWORDMEMORY_BUF (15, ResourceConsumer) // 15: HDMI0 Metadata     (0x107c704000)
          QWORDMEMORY_BUF (16, ResourceConsumer) // 16: HDMI0 CSC          (0x107c700100)
          QWORDMEMORY_BUF (17, ResourceConsumer) // 17: HDMI0 CEC          (0x107d510800)
          QWORDMEMORY_BUF (18, ResourceConsumer) // 18: HDMI0 DDC I2C      (0x107d508200)
          QWORDMEMORY_BUF (19, ResourceConsumer) // 19: HDMI1 TX           (0x107c706400)
          QWORDMEMORY_BUF (20, ResourceConsumer) // 20: HDMI1 DVP          (0x107c706000)
          QWORDMEMORY_BUF (21, ResourceConsumer) // 21: HDMI1 PHY          (0x107c706d00)
          QWORDMEMORY_BUF (22, ResourceConsumer) // 22: HDMI1 RM           (0x107c707000)
          QWORDMEMORY_BUF (23, ResourceConsumer) // 23: HDMI1 Packet RAM   (0x107c708800)
          QWORDMEMORY_BUF (24, ResourceConsumer) // 24: HDMI1 Metadata     (0x107c709000)
          QWORDMEMORY_BUF (25, ResourceConsumer) // 25: HDMI1 CSC          (0x107c700180)
          QWORDMEMORY_BUF (26, ResourceConsumer) // 26: HDMI1 CEC          (0x107d511000)
          QWORDMEMORY_BUF (27, ResourceConsumer) // 27: HDMI1 DDC I2C      (0x107d508280)
          QWORDMEMORY_BUF (28, ResourceConsumer) // 28: V3D 7.1.6 Hub      (0x1002000000)
          QWORDMEMORY_BUF (29, ResourceConsumer) // 29: V3D 7.1.6 Core0    (0x1002008000)
          QWORDMEMORY_BUF (30, ResourceConsumer) // 30: V3D 7.1.6 SMS      (0x1002030800)
          QWORDMEMORY_BUF (31, ResourceConsumer) // 31: HEVC Decoder       (0x1000800000)
          QWORDMEMORY_BUF (32, ResourceConsumer) // 32: HEVC L2 INTC       (0x1000840000)
          Interrupt (ResourceConsumer, Level, ActiveHigh, Shared)    { 129 } // IRQ 0: DISP L2 INTC
          Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 133 } // IRQ 1: PixelValve0
          Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 142 } // IRQ 2: PixelValve1
          Interrupt (ResourceConsumer, Level, ActiveHigh, Shared)    { 271 } // IRQ 3: AON HDMI INTC
          Interrupt (ResourceConsumer, Level, ActiveHigh, Shared)    { 274 } // IRQ 4: BSC DDC INTC
          Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 282 } // IRQ 5: V3D Core0
          Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 281 } // IRQ 6: V3D Hub
          Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 130 } // IRQ 7: HEVC Decoder
        })
        QWORD_SET (00, BCM2712_HVS_BASE,          BCM2712_HVS_LENGTH,          0)
        QWORD_SET (01, BCM2712_MOP_BASE,          BCM2712_MOP_LENGTH,          0)
        QWORD_SET (02, BCM2712_MOPLET_BASE,       BCM2712_MOPLET_LENGTH,       0)
        QWORD_SET (03, BCM2712_DISP_L2_INTC_BASE, BCM2712_DISP_L2_INTC_LENGTH, 0)
        QWORD_SET (04, BCM2712_PV0_BASE,          BCM2712_PV_LENGTH,           0)
        QWORD_SET (05, BCM2712_PV1_BASE,          BCM2712_PV_LENGTH,           0)
        QWORD_SET (06, BCM2712_DVP_BASE,          BCM2712_DVP_LENGTH,          0)
        QWORD_SET (07, BCM2712_MAI_HD_BASE,       BCM2712_MAI_HD_LENGTH,       0)
        QWORD_SET (08, BCM2712_AON_L2_INTC_BASE,  BCM2712_AON_L2_INTC_LENGTH,  0)
        QWORD_SET (09, BCM2712_BSC_L2_INTC_BASE,  BCM2712_BSC_L2_INTC_LENGTH,  0)
        QWORD_SET (10, BCM2712_HDMI0_TX_BASE,     0x300,                       0)
        QWORD_SET (11, BCM2712_HDMI0_DVP_BASE,    0x200,                       0)
        QWORD_SET (12, BCM2712_HDMI0_PHY_BASE,    0x300,                       0)
        QWORD_SET (13, BCM2712_HDMI0_RM_BASE,     0x080,                       0)
        QWORD_SET (14, BCM2712_HDMI0_PKT_BASE,    0x200,                       0)
        QWORD_SET (15, BCM2712_HDMI0_META_BASE,   0x800,                       0)
        QWORD_SET (16, BCM2712_HDMI0_CSC_BASE,    0x080,                       0)
        QWORD_SET (17, BCM2712_HDMI0_CEC_BASE,    0x100,                       0)
        QWORD_SET (18, BCM2712_HDMI0_DDC_BASE,    0x058,                       0)
        QWORD_SET (19, BCM2712_HDMI1_TX_BASE,     0x300,                       0)
        QWORD_SET (20, BCM2712_HDMI1_DVP_BASE,    0x200,                       0)
        QWORD_SET (21, BCM2712_HDMI1_PHY_BASE,    0x300,                       0)
        QWORD_SET (22, BCM2712_HDMI1_RM_BASE,     0x080,                       0)
        QWORD_SET (23, BCM2712_HDMI1_PKT_BASE,    0x200,                       0)
        QWORD_SET (24, BCM2712_HDMI1_META_BASE,   0x800,                       0)
        QWORD_SET (25, BCM2712_HDMI1_CSC_BASE,    0x080,                       0)
        QWORD_SET (26, BCM2712_HDMI1_CEC_BASE,    0x100,                       0)
        QWORD_SET (27, BCM2712_HDMI1_DDC_BASE,    0x058,                       0)
        QWORD_SET (28, BCM2712_V3D_HUB_BASE,      BCM2712_V3D_HUB_LENGTH,      0)
        QWORD_SET (29, BCM2712_V3D_CORE0_BASE,    BCM2712_V3D_CORE0_LENGTH,    0)
        QWORD_SET (30, BCM2712_V3D_SMS_BASE,      BCM2712_V3D_SMS_LENGTH,      0)
        QWORD_SET (31, BCM2712_HEVC_DEC_BASE,     BCM2712_HEVC_DEC_LENGTH,     0)
        QWORD_SET (32, BCM2712_HEVC_INTC_BASE,    BCM2712_HEVC_INTC_LENGTH,    0)
        Return (RBUF)
      }

      Method (_DSD, 0, Serialized) {
        Name (D0DQ, 0x0A)
        Name (D1DQ, 0x11)
        If (ISDO == 1) {
          D0DQ = 0x0C
          D1DQ = 0x0D
        }
        Return (Package () {
          ToUUID ("daffd814-6eba-4d8c-8a91-bc9bbf4aa301"),
          Package () {
            Package () { "hdmi0-audio-dma-dreq", D0DQ },
            Package () { "hdmi0-ddc-l2-irq", 1 },
            Package () { "hdmi0-hpd-l2-irqs", Package () { 7, 8 } },
            Package () { "hdmi1-audio-dma-dreq", D1DQ },
            Package () { "hdmi1-ddc-l2-irq", 2 },
            Package () { "hdmi1-hpd-l2-irqs", Package () { 14, 15 } }
          }
        })
      }
    } // Device (VC7D)

    //
    // AXI High-Bandwidth SoC Devices (0x1000000000 .. 0x1003ffffff)
    //

    //
    // Raspberry Pi PiSP Camera ISP Backend
    //
    Device (PISP) {
      Name (_HID, "BRCM2717")
      Name (_UID, 0x0)
      Name (_CCA, 0x0)

      Method (_CRS, 0x0, Serialized) {
        Name (RBUF, ResourceTemplate () {
          QWORDMEMORY_BUF (00, ResourceConsumer)
          Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 104 }
        })
        QWORD_SET (00, BCM2712_PISP_BE_BASE, BCM2712_PISP_BE_LENGTH, 0)
        Return (RBUF)
      }
    }

    //
    // BCM2712 40-bit DMA Controllers (DMA0 Channels 0..5, DMA1 Channels 6..11)
    //
    Device (DMA0) {
      Name (_HID, "BRCM271D")
      Name (_UID, 0x0)
      Name (_CCA, 0x0)

      Method (_CRS, 0x0, Serialized) {
        Name (RBUF, ResourceTemplate () {
          QWORDMEMORY_BUF (00, ResourceConsumer)
          Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 112, 113, 114, 115, 116, 117 }
        })
        QWORD_SET (00, BCM2712_DMA0_BASE, BCM2712_DMA_LENGTH, 0)
        Return (RBUF)
      }
    }

    Device (DMA1) {
      Name (_HID, "BRCM271D")
      Name (_UID, 0x1)
      Name (_CCA, 0x0)

      Method (_CRS, 0x0, Serialized) {
        Name (RBUF, ResourceTemplate () {
          QWORDMEMORY_BUF (00, ResourceConsumer)
          Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 118, 119, 120, 121, 122, 123 }
        })
        QWORD_SET (00, BCM2712_DMA1_BASE, BCM2712_DMA_LENGTH, 0)
        Return (RBUF)
      }
    }

    //
    // BCM2712 USB-C Port Synopsys DWC2 USB 2.0 OTG / Dual-Role Controller
    //
    Device (USB0) {
      Name (_HID, "BRCM2848")
      Name (_UID, 0x0)
      Name (_CCA, 0x0)

      Method (_CRS, 0x0, Serialized) {
        Name (RBUF, ResourceTemplate () {
          QWORDMEMORY_BUF (00, ResourceConsumer)
          Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 105 }
        })
        QWORD_SET (00, BCM2712_USB_OTG_BASE, BCM2712_USB_OTG_LENGTH, 0)
        Return (RBUF)
      }
    }

    //
    // BCM2712 System IOMMUs (MMU0..2 + MMUC Cache) & MIP MSI Controllers
    //
    Device (MMU0) {
      Name (_HID, "BRCM271E")
      Name (_UID, 0x0)

      Method (_CRS, 0x0, Serialized) {
        Name (RBUF, ResourceTemplate () {
          QWORDMEMORY_BUF (00, ResourceConsumer)
          QWORDMEMORY_BUF (01, ResourceConsumer)
          QWORDMEMORY_BUF (02, ResourceConsumer)
          QWORDMEMORY_BUF (03, ResourceConsumer)
        })
        QWORD_SET (00, BCM2712_IOMMU0_BASE, BCM2712_IOMMU_LENGTH, 0)
        QWORD_SET (01, BCM2712_IOMMU1_BASE, BCM2712_IOMMU_LENGTH, 0)
        QWORD_SET (02, BCM2712_IOMMU2_BASE, BCM2712_IOMMU_LENGTH, 0)
        QWORD_SET (03, BCM2712_IOMMUC_BASE, BCM2712_IOMMU_LENGTH, 0)
        Return (RBUF)
      }
    }

    Device (MIP0) {
      Name (_HID, "BRCM271F")
      Name (_UID, 0x0)

      Method (_CRS, 0x0, Serialized) {
        Name (RBUF, ResourceTemplate () {
          QWORDMEMORY_BUF (00, ResourceConsumer)
        })
        // MIP0 (0x1000130000) is owned exclusively by ACPI PCCT Subspace 0 Doorbell
        QWORD_SET (00, BCM2712_MIP1_BASE, BCM2712_MIP_LENGTH, 0)
        Return (RBUF)
      }
    }

    //
    // ARM TrustZone Firmware TPM 2.0 (fTPM 2.0 CRB over SMC, StartMethod = 11)
    //
    Device (TPM0) {
      Name (_HID, "MSFT0101")
      Name (_STR, Unicode ("RasPutWin ARM TrustZone fTPM 2.0"))
      Name (_UID, 0x0)
      Name (_STA, 0x0F)

      Name (_CRS, ResourceTemplate () {
        Memory32Fixed (ReadWrite, 0x00210000, 0x00001000)
      })

      //
      // TCG Hardware Information, Physical Presence Interface (PPI 1.3),
      // and Memory Clear Interface (MOR) _DSM so Windows Get-Tpm / tpm.msc
      // cleanly query PPI state without returning 0x80284001.
      //
      Method (_DSM, 4, Serialized) {
        // TCG Hardware Information UUID
        If (LEqual (Arg0, ToUUID ("cf8e16a5-c1e8-4e25-b712-4f54a96702c8"))) {
          Switch (ToInteger (Arg2)) {
            Case (0) { Return (Buffer () { 0x03 }) }
            Case (1) { Return (Package () { 0x01, Package () { 0x02, 0x00 } }) }
          }
          Return (Buffer () { 0x00 })
        }

        // TCG Physical Presence Interface UUID
        If (LEqual (Arg0, ToUUID ("3dddfaa6-361b-4eb4-a424-8d10089d1653"))) {
          Switch (ToInteger (Arg2)) {
            Case (0) { Return (Buffer () { 0xFF, 0x01 }) }
            Case (1) { Return ("1.3") }
            Case (2) { Return (1) }                       // Submit op: Not Implemented
            Case (3) { Return (Package () { 0, 0 }) }     // Get pending op: Success, None
            Case (4) { Return (2) }                       // Transition: Reboot
            Case (5) { Return (Package () { 0, 0, 0 }) }  // Last response: Success, None, 0
            Case (6) { Return (3) }                       // Preferred language: Deprecated/Not Impl
            Case (7) { Return (1) }                       // Submit op v2: Not Implemented
            Case (8) { Return (0) }                       // Confirmation status: Not Implemented
          }
          Return (Buffer () { 0x00 })
        }

        // TCG Memory Clear Interface UUID
        If (LEqual (Arg0, ToUUID ("376054ed-cc13-4675-901c-4756d7f2d45d"))) {
          Switch (ToInteger (Arg2)) {
            Case (0) { Return (Buffer () { 0x03 }) }
            Case (1) { Return (0) }
          }
          Return (Buffer () { 0x00 })
        }

        Return (Buffer () { 0x00 })
      }
    }

    //
    // BCM2712 On-Die GENETv5 Gigabit MAC (Disabled on Pi 5 Model B where RP1 ETH0 is used; active on CM5)
    //
    Device (GNET) {
      Name (_HID, "BRCM2711")
      Name (_UID, 0x0)
      Name (_CCA, 0x0)
      Name (_STA, 0x0)

      Method (_CRS, 0x0, Serialized) {
        Name (RBUF, ResourceTemplate () {
          QWORDMEMORY_BUF (00, ResourceConsumer)
          Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 297, 298 }
        })
        QWORD_SET (00, BCM2712_GENET_BASE, BCM2712_GENET_LENGTH, 0)
        Return (RBUF)
      }
    }

    //
    // PCIe Root Complexes
    //
    // These (and _STA) are patched by the platform driver:
    //
    Name (PBMA, ACPI_PATCH_BYTE_VALUE)
    Name (BB32, ACPI_PATCH_QWORD_VALUE)
    Name (MS32, ACPI_PATCH_QWORD_VALUE)

    Device (PCI0) {
      Name (_SEG, 0)
      Name (_STA, 0xF)

      Name (CFGB, BCM2712_BRCMSTB_PCIE0_BASE)
      Name (CFGS, BCM2712_BRCMSTB_PCIE_LENGTH)
      Name (MB32, BCM2712_BRCMSTB_PCIE0_CPU_MEM_BASE)
      Name (MB64, BCM2712_BRCMSTB_PCIE0_CPU_MEM64_BASE)
      Name (MS64, BCM2712_BRCMSTB_PCIE_MEM64_SIZE)

      Name (_PRT, Package () {
        Package (4) { 0x0FFFF, 0, 0, 241 },
        Package (4) { 0x0FFFF, 1, 0, 242 },
        Package (4) { 0x0FFFF, 2, 0, 243 },
        Package (4) { 0x0FFFF, 3, 0, 244 }
      })

      Include ("PcieCommon.asi")
    }

    Device (PCI1) {
      Name (_SEG, 1)
      Name (_STA, 0xF)

      Name (CFGB, BCM2712_BRCMSTB_PCIE1_BASE)
      Name (CFGS, BCM2712_BRCMSTB_PCIE_LENGTH)
      Name (MB32, BCM2712_BRCMSTB_PCIE1_CPU_MEM_BASE)
      Name (MB64, BCM2712_BRCMSTB_PCIE1_CPU_MEM64_BASE)
      Name (MS64, BCM2712_BRCMSTB_PCIE_MEM64_SIZE)

      Name (_PRT, Package () {
        Package (4) { 0x0FFFF, 0, 0, 251 },
        Package (4) { 0x0FFFF, 1, 0, 252 },
        Package (4) { 0x0FFFF, 2, 0, 253 },
        Package (4) { 0x0FFFF, 3, 0, 254 }
      })

      Include ("PcieCommon.asi")
    }

    Device (PCI2) {
      Name (_SEG, 2)
      Name (_STA, 0xF)

      Name (CFGB, BCM2712_BRCMSTB_PCIE2_BASE)
      Name (CFGS, BCM2712_BRCMSTB_PCIE_LENGTH)
      Name (MB32, BCM2712_BRCMSTB_PCIE2_CPU_MEM_BASE)
      Name (MB64, BCM2712_BRCMSTB_PCIE2_CPU_MEM64_BASE)
      Name (MS64, BCM2712_BRCMSTB_PCIE_MEM64_SIZE)

      Name (_PRT, Package () {
        Package (4) { 0x0FFFF, 0, 0, 261 },
        Package (4) { 0x0FFFF, 1, 0, 262 },
        Package (4) { 0x0FFFF, 2, 0, 263 },
        Package (4) { 0x0FFFF, 3, 0, 264 }
      })

      Include ("PcieCommon.asi")
    }

    //
    // RP1 Southbridge I/O Hub (Connected over PCIe2 x4)
    //
    Device (RP1B) {
      Name (_HID, "ACPI0004")
      Name (_UID, 0x1)

      // Parent bus is non-coherent
      Name (_CCA, 0x0)

      // Firmware mapped BAR - patched by platform driver
      Name (PBAR, ACPI_PATCH_QWORD_VALUE)

      // Shared level interrupt - PCIE2 INTA# SPI
      Name (PINT, 261)

      Method (_STA) {
        If (PBAR == ACPI_PATCH_QWORD_VALUE) {
          Return (0x0)
        }
        Return (0xF)
      }

      Method (_CRS, 0, Serialized) {
        Name (RBUF, ResourceTemplate () {
          QWORDMEMORY_BUF (00, ResourceProducer)
        })
        If (PBAR != ACPI_PATCH_QWORD_VALUE) {
          Local0 = PBAR
        } Else {
          Local0 = 0x1F00000000
        }
        QWORD_SET (00, Local0, 0x410000, 0)
        Return (RBUF)
      }

      Include ("Rp1.asi")
    }

    //
    // Broadcom STB SDHCI controllers (Arasan IP)
    //
    Name (SDCM, 0x0) // Compatibility Mode
    Name (SDLU, 0x0) // Limit UHS-I
    Name (OSWN, 0x0) // Booting Windows OS (patched at ExitBootServices)

    Device (SDC0) {
      Method (_HID) {
        If (SDCM == ACPI_SD_COMPAT_MODE_FULL_BAYTRAIL) {
          Return ("80860F16")
        } Else {
          Return ("BRCM5D12")
        }
      }
      Method (_CID, 0, NotSerialized) {
        If (OSWN == 1) {
          Return (Package () { "80860F16", "VEN_8086&DEV_0F14" })
        }
        Return (Package () { "80860F16" })
      }
      Name (_UID, 0x0)
      Name (_CCA, 0x0)

      Method (_CRS, 0x0, Serialized) {
        Name (RBUF, ResourceTemplate () {
          QWORDMEMORY_BUF (00, ResourceConsumer)
          Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 305 }
        })
        QWORD_SET (00, BCM2712_BRCMSTB_SDIO1_HOST_BASE, BCM2712_BRCMSTB_SDIO_HOST_LENGTH, 0)
        Return (RBUF)
      }

      OperationRegion (GPIO, SystemMemory, BCM2712_BRCMSTB_GIO_AON_BASE, BCM2712_BRCMSTB_GIO_AON_LENGTH)
      Field (GPIO, DWordAcc, NoLock, Preserve) {
        Offset (0x4),
        DATA, 32,     // BIT3 = GPIO 3, 1.8v switch
      }

      Method (_INI, 0, Serialized) {
        DATA &= ~(1 << 3)
      }

      Method (_DSM, 4, Serialized) {
        If (Arg0 == ToUUID ("f6c13ea5-65cd-461f-ab7a-29f7e8d5bd61")) {
          If (Arg1 >= 0) {
            Switch (ToInteger (Arg2)) {
              Case (0) {
                Return (Buffer () { 0x19, 0x01 }) // 0x119
              }
              Case (3) {
                DATA |= (1 << 3)
                Return (Buffer () { 0x00 })
              }
              Case (4) {
                DATA &= ~(1 << 3)
                Return (Buffer () { 0x00 })
              }
              Case (8) {
                If (SDLU == 1) {
                  Return (Buffer () { 0x02 }) // DDR50
                } Else {
                  Return (Buffer () { 0x0F }) // All
                }
              }
            }
          }
        }
        Return (Buffer () { 0x0 })
      }

      Method (_DSD, 0, Serialized) {
        Name (CAPM, 0x0000000000000000)
        CAPM |= (1 << 47) | (1 << 46)

        If (SDLU == 1) {
          CAPM |= (1 << 33) | (1 << 32)
          If (SDCM != ACPI_SD_COMPAT_MODE_FULL_BAYTRAIL) {
            CAPM |= (1 << 34)
          }
        }

        Return (Package () {
          ToUUID ("daffd814-6eba-4d8c-8a91-bc9bbf4aa301"),
          Package () {
            Package () { "sdhci-caps-mask", CAPM }
          }
        })
      }

      Device (SDMM) {
        Name (_ADR, 0x0)

        Method (_RMV) {
          Return (1)
        }
      }
    } // Device (SDC0)

    //
    // CYW43455 802.11ac SDIO Wi-Fi Controller (DDR50 + Factory OTP MAC)
    //
    Device (SDC1) {
      Name (_HID, "BRCM5D12")
      Method (_CID, 0, NotSerialized) {
        If (OSWN == 1) {
          Return (Package () { "80860F16", "VEN_8086&DEV_0F14" })
        }
        Return (Package () { "80860F16" })
      }
      Name (_UID, 0x1)
      Name (_CCA, 0x0)
      Name (WMAC, 0x0000D70B98DD3AD8)

      Method (_CRS, 0x0, Serialized) {
        Name (RBUF, ResourceTemplate () {
          QWORDMEMORY_BUF (00, ResourceConsumer)
          Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 306 }
        })
        QWORD_SET (00, BCM2712_BRCMSTB_SDIO2_HOST_BASE, BCM2712_BRCMSTB_SDIO_HOST_LENGTH, 0)
        Return (RBUF)
      }

      Method (_DSM, 4, Serialized) {
        If (Arg0 == ToUUID ("f6c13ea5-65cd-461f-ab7a-29f7e8d5bd61")) {
          If (Arg1 >= 0) {
            Switch (ToInteger (Arg2)) {
              Case (0) {
                Return (Buffer () { 0x01, 0x01 }) // 0x101
              }
              Case (8) {
                Return (Buffer () { 0x02 }) // DDR50
              }
            }
          }
        }
        Return (Buffer () { 0x0 })
      }

      Method (_DSD, 0x0, Serialized) {
        Return (Package () {
          ToUUID ("daffd814-6eba-4d8c-8a91-bc9bbf4aa301"),
          Package () {
            Package () { "sdhci-caps-mask", (1 << 47) | (1 << 46) | (1 << 33) | (1 << 32) }
          }
        })
      }

      OperationRegion (WLGP, SystemMemory, BCM2712_BRCMSTB_GIO_BASE, 0x20)
      Field (WLGP, DWordAcc, NoLock, Preserve) {
        Offset (0x00),
        WODN, 32,
        Offset (0x04),
        WDTA, 32,
        Offset (0x08),
        WDIR, 32
      }

      Method (_PSC, 0, NotSerialized) {
        If ((WDTA & (1 << 28)) != 0) {
          Return (0)
        }
        Return (3)
      }

      Method (_PS0, 0, Serialized) {
        WODN &= ~(1 << 28)
        WDIR &= ~(1 << 28)
        If ((WDTA & (1 << 28)) == 0) {
          Sleep (50)
          WDTA |= (1 << 28)
          Sleep (200)
        }
      }

      Method (_PS3, 0, Serialized) {
        WODN &= ~(1 << 28)
        WDIR &= ~(1 << 28)
        WDTA &= ~(1 << 28)
      }

      //
      // Fixed CYW43455 SDIO Wi-Fi Child Function 1 (Factory OTP MAC injected into _DSD)
      //
      Device (WLAN) {
        Name (_ADR, 0x1)

        // Patched at boot by RpiPlatformDxe with 48-bit factory OTP Wi-Fi MAC
        Name (WMAC, 0x0000D70B98DD3AD8)

        Method (_RMV) {
          Return (0)
        }

        Method (_DSD, 0, Serialized) {
          Name (MACB, Package (6) { 0, 0, 0, 0, 0, 0 })
          MACB[0] = (WMAC >> 0) & 0xFF
          MACB[1] = (WMAC >> 8) & 0xFF
          MACB[2] = (WMAC >> 16) & 0xFF
          MACB[3] = (WMAC >> 24) & 0xFF
          MACB[4] = (WMAC >> 32) & 0xFF
          MACB[5] = (WMAC >> 40) & 0xFF

          Return (Package () {
            ToUUID ("daffd814-6eba-4d8c-8a91-bc9bbf4aa301"),
            Package () {
              Package () { "mac-address", MACB },
              Package () { "local-mac-address", MACB }
            }
          })
        }
      }
    } // Device (SDC1)

  } // Scope (\_SB_)
} // DefinitionBlock
