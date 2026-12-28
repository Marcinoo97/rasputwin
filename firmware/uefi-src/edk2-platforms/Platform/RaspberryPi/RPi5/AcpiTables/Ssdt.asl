/** @file
 *
 *  Secondary System Description Table (SSDT)
 *    - \_SB.CPU0..3._CPC & _PSD: Hardware CPU Frequency Scaling (600 - 2400 MHz via PCCT Subspace 0)
 *    - \_SI._SST: Hardware Activity LED control on BCM2712 GIO_AON Pin 9
 *    - \_TZ.TZ00: Live BCM2712 AVS Ring-Oscillator SoC Thermal Zone (Windows AcpiThermal & Linux acpitz)
 *
 *  Copyright (c) 2026, RasPutWin Contributors
 *
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#include <IndustryStandard/Bcm2712.h>
#include "AcpiTables.h"

#define RPI5_CPPC_PACKAGE                                                        \
  Package () {                                                                   \
    23,                                                                          \
    3,                                                                           \
    2400,                                                        /* Highest */   \
    2400,                                                        /* Nominal */   \
    1500,                                                        /* Nonlinear */ \
    600,                                                         /* Lowest */    \
    ResourceTemplate () { Register (SystemMemory, 0, 0, 0, 0) }, /* Guaranteed */\
    ResourceTemplate () { Register (PCC, 32, 0, 0x00, 0) },      /* Desired */   \
    ResourceTemplate () { Register (SystemMemory, 0, 0, 0, 0) }, /* MinPerf */   \
    ResourceTemplate () { Register (SystemMemory, 0, 0, 0, 0) }, /* MaxPerf */   \
    ResourceTemplate () { Register (SystemMemory, 0, 0, 0, 0) }, /* RedTol */    \
    ResourceTemplate () { Register (SystemMemory, 0, 0, 0, 0) }, /* TimeWin */   \
    ResourceTemplate () { Register (SystemMemory, 0, 0, 0, 0) }, /* WrapTime */  \
    ResourceTemplate () { Register (PCC, 64, 0, 0x08, 0) },      /* RefCtr */    \
    ResourceTemplate () { Register (PCC, 64, 0, 0x10, 0) },      /* DelivCtr */  \
    ResourceTemplate () { Register (PCC, 32, 0, 0x18, 0) },      /* PerfLim */   \
    ResourceTemplate () { Register (SystemMemory, 0, 0, 0, 0) }, /* Enable */    \
    ResourceTemplate () { Register (SystemMemory, 0, 0, 0, 0) }, /* AutoSel */   \
    ResourceTemplate () { Register (SystemMemory, 0, 0, 0, 0) }, /* AutoWin */   \
    ResourceTemplate () { Register (SystemMemory, 0, 0, 0, 0) }, /* EPP */       \
    2400,                                                        /* RefPerf */   \
    600,                                                         /* LowFreq */   \
    2400                                                         /* NomFreq */   \
  }

#define RPI5_PSD_PACKAGE                                                         \
  Package () {                                                                   \
    Package () { 5, 0, 0, 0xFD, 4 }                                              \
  }

DefinitionBlock ("Ssdt.aml", "SSDT", 2, "RPIFDN", "RPI5SSDT", 2)
{
  External (\_SB.CPU0, DeviceObj)
  External (\_SB.CPU1, DeviceObj)
  External (\_SB.CPU2, DeviceObj)
  External (\_SB.CPU3, DeviceObj)

  //
  // Collaborative Processor Performance Control (_CPC) & Shared Clock Domain (_PSD)
  // Scales Cortex-A76 cluster dynamically from 600 MHz up to the active VPU arm_freq
  // ceiling (underclocked 600..2399 MHz, 2400 MHz stock, or up to 3200 MHz boost).
  //
  OperationRegion (CPPM, SystemMemory, 0x00219024, 0x04)
  Field (CPPM, DWordAcc, NoLock, Preserve) {
    MMAX, 32
  }

  Method (GCPC, 0, Serialized) {
    Name (CPCP, RPI5_CPPC_PACKAGE)
    Local0 = MMAX
    If (LAnd (LGreaterEqual (Local0, 600), LLessEqual (Local0, 3200))) {
      Index (CPCP, 2) = Local0
      If (LLess (Local0, 2400)) {
        Index (CPCP, 3)  = Local0
        Index (CPCP, 20) = Local0
        Index (CPCP, 22) = Local0
        If (LLess (Local0, 1500)) {
          Index (CPCP, 4) = Local0
        }
      }
    }
    Return (CPCP)
  }

  Scope (\_SB.CPU0) {
    Method (_CPC, 0, Serialized) { Return (\GCPC ()) }
    Name (_PSD, RPI5_PSD_PACKAGE)
  }

  Scope (\_SB.CPU1) {
    Method (_CPC, 0, Serialized) { Return (\GCPC ()) }
    Name (_PSD, RPI5_PSD_PACKAGE)
  }

  Scope (\_SB.CPU2) {
    Method (_CPC, 0, Serialized) { Return (\GCPC ()) }
    Name (_PSD, RPI5_PSD_PACKAGE)
  }

  Scope (\_SB.CPU3) {
    Method (_CPC, 0, Serialized) { Return (\GCPC ()) }
    Name (_PSD, RPI5_PSD_PACKAGE)
  }

  //
  // System Status Indicator (\_SI._SST) driving Pi 5 Green Activity LED (GIO_AON Pin 9, active-low)
  //
  Scope (\_SI_)
  {
    OperationRegion (SLED, SystemMemory, BCM2712_BRCMSTB_GIO_AON_BASE, 0x10)
    Field (SLED, DWordAcc, NoLock, Preserve) {
      Offset (0x04),
      LDAT, 32,
      LDIR, 32
    }

    Method (_SST, 1, Serialized) {
      LDIR &= ~(1 << 9)

      Switch (ToInteger (Arg0)) {
        Case (1) {
          LDAT &= ~(1 << 9)
        }
        Case (2) {
          LDAT &= ~(1 << 9)
        }
        Default {
          LDAT |= (1 << 9)
        }
      }
    }
  }

  //
  // BCM2712 Live Hardware Thermal Zone (\_TZ.TZ00)
  // Reads AVS_RO_TEMP_STATUS (0x107d542200) directly in tenths of Kelvin.
  //
  Scope (\_TZ_)
  {
    OperationRegion (AVST, SystemMemory, BCM2712_AVS_RO_TEMP_STATUS, 0x04)
    Field (AVST, DWordAcc, NoLock, Preserve) {
      TVAL, 32
    }

    ThermalZone (TZ00) {
      Method (_TMP, 0, Serialized) {
        Local0 = TVAL
        If ((Local0 & 0x00010400) == 0) {
          Return (3182)
        }

        Local1 = Local0 & 0x03FF
        If (Local1 > 818) {
          Return (2732)
        }
        Local2 = 450000 - (550 * Local1)
        Return (2732 + (Local2 / 100))
      }

      Method (_CRT, 0, NotSerialized) {
        Return (3832)
      }

      Method (_HOT, 0, NotSerialized) {
        Return (3782)
      }

      Method (_PSV, 0, NotSerialized) {
        Return (3582)
      }

      Name (_PSL, Package () {
        \_SB.CPU0,
        \_SB.CPU1,
        \_SB.CPU2,
        \_SB.CPU3
      })

      Name (_TC1, 2)
      Name (_TC2, 5)
      Name (_TSP, 50)
      Name (_TZP, 10)
    }
  }
}
