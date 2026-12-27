/*
 * RasPutWin - ACPI\MSFT8000 (rhproxy.sys) Resource Hub Proxy Table
 *
 * Included at the end of Rp1.asi under \_SB.RP1B so Microsoft's inbox
 * rhproxy.sys driver exposes all 28 external Raspberry Pi 5 40-pin header
 * GPIO lines (RP1 Bank 0 GPIO 0..27) and general-purpose RP1 header I2C
 * (I2C0..I2C3), SPI (SPI0, SPI1, SPI2, SPI3, SPI5), and UART (UART0..UART4)
 * buses to standard WinRT Windows.Devices.{Gpio,I2c,Spi,SerialCommunication}
 * applications with zero board-hat assumptions and strict isolation from
 * internal motherboard traces (GPIO 28..53).
 *
 * Copyright (c) 2026, RasPutWin Project.
 * SPDX-License-Identifier: BSD-2-Clause-Patent
 */

#define RP1_RHPX_GPIO_PIN(PinNum)                                               \
  GpioIo (Shared, PullDefault, 0, 0, IoRestrictionNone,                         \
    "\\_SB.RP1B.GPI0", 0, ResourceConsumer, , ) { PinNum }                      \
  GpioInt (Edge, ActiveBoth, Shared, PullDefault, 0,                            \
    "\\_SB.RP1B.GPI0", 0, ResourceConsumer, , ) { PinNum }

Device (RHPX) {
  Name (_HID, "MSFT8000")
  Name (_CID, "MSFT8000")
  Name (_UID, 0x1)

  Name (_CRS, ResourceTemplate () {
    // Index 0..3: 40-pin header RP1 DesignWare I2C buses (I2C0..I2C3)
    I2cSerialBusV2 (0x0000, ControllerInitiated, 400000, AddressingMode7Bit,
      "\\_SB.RP1B.I2C0", 0x00, ResourceConsumer, , Exclusive,)
    I2cSerialBusV2 (0x0000, ControllerInitiated, 400000, AddressingMode7Bit,
      "\\_SB.RP1B.I2C1", 0x00, ResourceConsumer, , Exclusive,)
    I2cSerialBusV2 (0x0000, ControllerInitiated, 400000, AddressingMode7Bit,
      "\\_SB.RP1B.I2C2", 0x00, ResourceConsumer, , Exclusive,)
    I2cSerialBusV2 (0x0000, ControllerInitiated, 400000, AddressingMode7Bit,
      "\\_SB.RP1B.I2C3", 0x00, ResourceConsumer, , Exclusive,)

    // Index 4..5: SPI0 (GPIO 9..11 MISO/MOSI/SCLK, CE0=GPIO 8, CE1=GPIO 7)
    SpiSerialBusV2 (0, PolarityLow, FourWireMode, 8, ControllerInitiated,
      4000000, ClockPolarityLow, ClockPhaseFirst,
      "\\_SB.RP1B.SPI0", 0, ResourceConsumer, , Exclusive,)
    SpiSerialBusV2 (1, PolarityLow, FourWireMode, 8, ControllerInitiated,
      4000000, ClockPolarityLow, ClockPhaseFirst,
      "\\_SB.RP1B.SPI0", 0, ResourceConsumer, , Exclusive,)

    // Index 6..8: SPI1 (GPIO 19..21 MISO/MOSI/SCLK, CE0=GPIO 18, CE1=GPIO 17, CE2=GPIO 16)
    SpiSerialBusV2 (0, PolarityLow, FourWireMode, 8, ControllerInitiated,
      4000000, ClockPolarityLow, ClockPhaseFirst,
      "\\_SB.RP1B.SPI1", 0, ResourceConsumer, , Exclusive,)
    SpiSerialBusV2 (1, PolarityLow, FourWireMode, 8, ControllerInitiated,
      4000000, ClockPolarityLow, ClockPhaseFirst,
      "\\_SB.RP1B.SPI1", 0, ResourceConsumer, , Exclusive,)
    SpiSerialBusV2 (2, PolarityLow, FourWireMode, 8, ControllerInitiated,
      4000000, ClockPolarityLow, ClockPhaseFirst,
      "\\_SB.RP1B.SPI1", 0, ResourceConsumer, , Exclusive,)

    // Index 9..10: SPI2 (GPIO 1..3 MISO/MOSI/SCLK, CE0=GPIO 0, CE1=GPIO 24)
    SpiSerialBusV2 (0, PolarityLow, FourWireMode, 8, ControllerInitiated,
      4000000, ClockPolarityLow, ClockPhaseFirst,
      "\\_SB.RP1B.SPI2", 0, ResourceConsumer, , Exclusive,)
    SpiSerialBusV2 (1, PolarityLow, FourWireMode, 8, ControllerInitiated,
      4000000, ClockPolarityLow, ClockPhaseFirst,
      "\\_SB.RP1B.SPI2", 0, ResourceConsumer, , Exclusive,)

    // Index 11..12: SPI3 (GPIO 5..7 MISO/MOSI/SCLK, CE0=GPIO 4, CE1=GPIO 25)
    SpiSerialBusV2 (0, PolarityLow, FourWireMode, 8, ControllerInitiated,
      4000000, ClockPolarityLow, ClockPhaseFirst,
      "\\_SB.RP1B.SPI3", 0, ResourceConsumer, , Exclusive,)
    SpiSerialBusV2 (1, PolarityLow, FourWireMode, 8, ControllerInitiated,
      4000000, ClockPolarityLow, ClockPhaseFirst,
      "\\_SB.RP1B.SPI3", 0, ResourceConsumer, , Exclusive,)

    // Index 13..14: SPI5 (GPIO 13..15 MISO/MOSI/SCLK, CE0=GPIO 12, CE1=GPIO 26)
    SpiSerialBusV2 (0, PolarityLow, FourWireMode, 8, ControllerInitiated,
      4000000, ClockPolarityLow, ClockPhaseFirst,
      "\\_SB.RP1B.SPI5", 0, ResourceConsumer, , Exclusive,)
    SpiSerialBusV2 (1, PolarityLow, FourWireMode, 8, ControllerInitiated,
      4000000, ClockPolarityLow, ClockPhaseFirst,
      "\\_SB.RP1B.SPI5", 0, ResourceConsumer, , Exclusive,)

    // Index 15..19: 40-pin header RP1 PL011 UART buses (UART0..UART4)
    UartSerialBusV2 (115200, DataBitsEight, StopBitsOne, 0xC0, LittleEndian,
      ParityTypeNone, FlowControlNone, 32, 32,
      "\\_SB.RP1B.URT0", 0, ResourceConsumer, , Exclusive,)
    UartSerialBusV2 (115200, DataBitsEight, StopBitsOne, 0xC0, LittleEndian,
      ParityTypeNone, FlowControlNone, 32, 32,
      "\\_SB.RP1B.URT1", 0, ResourceConsumer, , Exclusive,)
    UartSerialBusV2 (115200, DataBitsEight, StopBitsOne, 0xC0, LittleEndian,
      ParityTypeNone, FlowControlNone, 32, 32,
      "\\_SB.RP1B.URT2", 0, ResourceConsumer, , Exclusive,)
    UartSerialBusV2 (115200, DataBitsEight, StopBitsOne, 0xC0, LittleEndian,
      ParityTypeNone, FlowControlNone, 32, 32,
      "\\_SB.RP1B.URT3", 0, ResourceConsumer, , Exclusive,)
    UartSerialBusV2 (115200, DataBitsEight, StopBitsOne, 0xC0, LittleEndian,
      ParityTypeNone, FlowControlNone, 32, 32,
      "\\_SB.RP1B.URT4", 0, ResourceConsumer, , Exclusive,)

    // All 28 external 40-pin header GPIO lines (RP1 Bank 0 GPIO 0..27)
    RP1_RHPX_GPIO_PIN (0)
    RP1_RHPX_GPIO_PIN (1)
    RP1_RHPX_GPIO_PIN (2)
    RP1_RHPX_GPIO_PIN (3)
    RP1_RHPX_GPIO_PIN (4)
    RP1_RHPX_GPIO_PIN (5)
    RP1_RHPX_GPIO_PIN (6)
    RP1_RHPX_GPIO_PIN (7)
    RP1_RHPX_GPIO_PIN (8)
    RP1_RHPX_GPIO_PIN (9)
    RP1_RHPX_GPIO_PIN (10)
    RP1_RHPX_GPIO_PIN (11)
    RP1_RHPX_GPIO_PIN (12)
    RP1_RHPX_GPIO_PIN (13)
    RP1_RHPX_GPIO_PIN (14)
    RP1_RHPX_GPIO_PIN (15)
    RP1_RHPX_GPIO_PIN (16)
    RP1_RHPX_GPIO_PIN (17)
    RP1_RHPX_GPIO_PIN (18)
    RP1_RHPX_GPIO_PIN (19)
    RP1_RHPX_GPIO_PIN (20)
    RP1_RHPX_GPIO_PIN (21)
    RP1_RHPX_GPIO_PIN (22)
    RP1_RHPX_GPIO_PIN (23)
    RP1_RHPX_GPIO_PIN (24)
    RP1_RHPX_GPIO_PIN (25)
    RP1_RHPX_GPIO_PIN (26)
    RP1_RHPX_GPIO_PIN (27)
  })

  Name (_DSD, Package () {
    ToUUID ("daffd814-6eba-4d8c-8a91-bc9bbf4aa301"),
    Package () {
      Package () { "bus-I2C-I2C0", Package () { 0 } },
      Package () { "bus-I2C-I2C1", Package () { 1 } },
      Package () { "bus-I2C-I2C2", Package () { 2 } },
      Package () { "bus-I2C-I2C3", Package () { 3 } },

      Package () { "bus-SPI-SPI0", Package () { 4, 5 } },
      Package () { "SPI0-MinClockInHz", 100000 },
      Package () { "SPI0-MaxClockInHz", 50000000 },
      Package () { "SPI0-SupportedDataBitLengths", Package () { 8, 16, 32 } },

      Package () { "bus-SPI-SPI1", Package () { 6, 7, 8 } },
      Package () { "SPI1-MinClockInHz", 100000 },
      Package () { "SPI1-MaxClockInHz", 50000000 },
      Package () { "SPI1-SupportedDataBitLengths", Package () { 8, 16, 32 } },

      Package () { "bus-SPI-SPI2", Package () { 9, 10 } },
      Package () { "SPI2-MinClockInHz", 100000 },
      Package () { "SPI2-MaxClockInHz", 50000000 },
      Package () { "SPI2-SupportedDataBitLengths", Package () { 8, 16, 32 } },

      Package () { "bus-SPI-SPI3", Package () { 11, 12 } },
      Package () { "SPI3-MinClockInHz", 100000 },
      Package () { "SPI3-MaxClockInHz", 50000000 },
      Package () { "SPI3-SupportedDataBitLengths", Package () { 8, 16, 32 } },

      Package () { "bus-SPI-SPI5", Package () { 13, 14 } },
      Package () { "SPI5-MinClockInHz", 100000 },
      Package () { "SPI5-MaxClockInHz", 50000000 },
      Package () { "SPI5-SupportedDataBitLengths", Package () { 8, 16, 32 } },

      Package () { "bus-UART-UART0", Package () { 15 } },
      Package () { "bus-UART-UART1", Package () { 16 } },
      Package () { "bus-UART-UART2", Package () { 17 } },
      Package () { "bus-UART-UART3", Package () { 18 } },
      Package () { "bus-UART-UART4", Package () { 19 } },

      Package () { "GPIO-PinCount", 28 },
      Package () { "GPIO-UseDescriptorPinNumbers", 1 },
      Package () { "GPIO-SupportedDriveModes", 0x0F }
    }
  })
}
