# RasPutWin

[![CI — ARM64 Firmware & Drivers](https://github.com/jay0lee/RasPutWin/actions/workflows/ci.yml/badge.svg)](https://github.com/jay0lee/RasPutWin/actions/workflows/ci.yml)
[![Releases](https://img.shields.io/github/v/release/jay0lee/RasPutWin?include_prereleases&label=Release)](https://github.com/jay0lee/RasPutWin/releases)
[![License: BSD-2-Clause-Patent](https://img.shields.io/badge/License-BSD--2--Clause--Patent-blue.svg)](LICENSE)

*Installing Retail Windows 11 ARM64 (`26H2`) on Raspberry Pi 5 with official Microsoft x86_64 PC ISO parity.*

RasPutWin brings a standard, uncompromised **Retail GA Windows 11 (`26H2` / `26300.xxxx`)** installation experience to **Raspberry Pi 5 (`BCM2712` + `RP1`)** — complete with interactive edition selection, unmodified Microsoft Windows Setup and OOBE, full 8 GB / 16 GB RAM addressing, hardware-accelerated Direct3D 11 desktop graphics, and **zero irreversible OTP fuse writes**.

👉 **New User?** Start with the step-by-step **[Installation & Setup Guide](docs/INSTALL_GUIDE.md)** · **[Single-Drive Dual-Boot Guide](docs/DUAL_BOOT_GUIDE.md)**
🖼️ **See it in action:** Browse the **[Hero Screenshots & 60 fps GIF Showcase](docs/SHOWCASE.md)** (Device Manager, 60 fps 3D WebGL, Gigabit Ethernet, NVMe & Multimedia Chrome Desktop)
📊 **Curious about speed?** Check out the **[RasPutWin vs. Raspberry Pi OS Performance Benchmarks](docs/BENCHMARKS.md)** ([detailed engineering tables](docs/BENCHMARKS_DETAILED.md))
❓ **Have questions?** Read the **[Frequently Asked Questions (FAQ)](docs/FAQ.md)** (hardware requirements, Windows Update, BitLocker, `Test Mode`, licensing & limitations)

[![RasPutWin Windows 11 26H2 Hero Desktop on Raspberry Pi 5](docs/assets/showcase/hero-desktop-overview.png)](docs/SHOWCASE.md)

---

## Hardware & Driver Support Matrix

Every populated Raspberry Pi 5 motherboard peripheral enumerates cleanly in Device Manager (**0 unknown devices** out of the box):

| Subsystem | Driver / Component | Highlights |
| :--- | :--- | :--- |
| **UEFI & NVRAM** | `RPI_EFI.fd` (`SpiFlashFvbRuntimeDxe`) | Persistent UEFI variables on onboard SPI EEPROM (`>= 2026-12-02`); **no OTP fuses burned** |
| **Firmware TPM 2.0** | `ftpm-el3` + `Tpm2DeviceLibRpi5Smc` | Native Windows 11 TPM 2.0 (`ACPI\MSFT0101`) in ARMv8-A EL3 (`TF-A BL31`) — passes Windows 11 Setup & BitLocker checks without bypasses |
| **CPU & Thermal Fan** | ACPI `CPPC` (`Ssdt.asl` / `Pcct.aslc`) + `rp1pwm.sys` | Dynamic `600–2400+ MHz` OS DVFS + autonomous MMIO closed-loop active cooling fan control (`PWM1` + tachometer) |
| **Display & 3D GPU** | `vc7km.sys` + `vc7umd11.dll` | Full **WDDM 2.7** Direct3D 11 (`V3D 7.1.6` + `HVS6`), dual micro-HDMI (`HDMI0`/`HDMI1`), hardware DWM/Mica, WebGL2 & WebGPU |
| **PCIe NVMe Storage** | `brcmnvme.sys` (`1.6.0+`) | Non-coherent `_CCA=0` `MmCached` 4-queue StorPort NVMe miniport (`M.2 HAT+` Gen 2 / Gen 3), Host Memory Buffer, TRIM, SMART health & crash-dump support |
| **Gigabit Ethernet** | `rp1eth.sys` (`1.1.2+`) | `NetAdapterCx 2.1` Cadence GEM + Broadcom `BCM54213PE` RGMII PHY with hardware checksum & LSOv2/TSO offloads; live during OOBE |
| **Wi-Fi & Bluetooth** | `brcmfmac_sdio.sys`, `brcmfmac.sys` (`1.0.48+`), `bcm2712bth.sys` | `WifiCx 1.1` 802.11ac dual-band WLAN (`WPA2-PSK`, `WPA3-SAE`, encrypted `OWE`) + `BthCx` Bluetooth 5.0 (`CYW43455`) with factory board MACs |
| **40-Pin GPIO / Buses** | `rp1gpio.sys`, `rp1i2c.sys`, `rp1spi.sys`, `rp1uart.sys` | Native `Windows.Devices.*` (`ACPI\MSFT8000` `rhproxy`) across 28 header GPIOs, 4 I2C buses, 5 SPI buses, and 5 `COM` UARTs (`COM3..COM7`) with runtime `FUNCSEL` muxing and internal motherboard pin guards (`GPIO 28..53`) |
| **SoC & RP1 Core** | `rp1bus`, `rp1core`, `rp1clk`, `rp1adc`, `bcm2712mbox`, `bcm2712gpio`, `bcm2712rng`, `bcm2712pm`, `rasputwin_system` | RP1 PCIe endpoint bus, shared IRQ router, PLL/FC0 clocks, 12-bit SAR ADC + die temp, `iproc-rng200` TRNG, and hardware watchdog |
| **Audio** | `vc7aud.sys` (`1.0.0+`) + USB / Bluetooth A2DP | Native **PortCls WaveRT Dual-HDMI Audio** (`HDMI0` & `HDMI1` independent EDID/ELD jack endpoints via `vc7km` HVS MAI bridge), plus USB DACs & Bluetooth A2DP |

---

## Quick Start (3 Steps)

See [docs/INSTALL_GUIDE.md](docs/INSTALL_GUIDE.md) for full details, screenshots, and troubleshooting.

1. **Update Raspberry Pi 5 Bootloader EEPROM (`>= 2026-12-02`):**
   Use **Raspberry Pi Imager** -> *Choose OS* -> *Misc utility images* -> *Bootloader (Pi 5 family)* -> *NVMe/USB Boot*, boot the Pi 5 once until the green screen/LED flashes, then power off.
2. **Build the Bootable USB Installer (on any Windows 10/11 PC):**
   Place `RasPutWin-Bundle-ARM64.zip` alongside [build_rasputwin_media.ps1](tools/windows/build_rasputwin_media.ps1) (or assemble `C:\RasPutWin\ga_bundle` from local builds using [sync_ga_bundle.ps1](tools/windows/sync_ga_bundle.ps1)), insert a **16 GB–128 GB USB 3.x flash drive**, and run from an **Administrator PowerShell** prompt:
   ```powershell
   powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\windows\build_rasputwin_media.ps1
   ```
   Choose your Windows 11 edition (`Home`, `Pro`, `Home+Pro`, or `All`) when prompted, or pass `-IsoPath C:\path\to\Win11_26H2_Arm64.iso` to build offline from an official Microsoft Windows 11 ARM64 ISO in minutes. No third-party package managers (such as Chocolatey) are required.
3. **Install Windows 11 `26H2` on Your Raspberry Pi 5:**
   Insert the USB installer into a blue USB 3.0 port on the Pi 5, power on, press any key at `"Press any key to boot from USB..."`, and install Windows 11 onto your NVMe SSD (or USB SSD) using standard Microsoft Windows Setup. On reboot, leave the prompt untouched for 10 seconds to continue straight into NVMe Stage 2 and interactive Windows 11 OOBE.

---

## Bundled Desktop & Diagnostic Utilities

- **RasPutWin Config (`C:\Program Files\RasPutWin\rasputwin_config.exe`):**
  Installed on the Desktop and Start Menu. Inspect live board identity, SoC temperature, CPU clock, and power-supply health, and configure boot order, PCIe Gen 2 / Gen 3 link speed, CPU clock presets, HDMI options, and debug UART settings.
- **Live Silicon Diagnostics (`C:\Windows\RasPutWin\rasputwin_diag.exe`):**
  Run from an Administrator Terminal/PowerShell window to verify all 18 BCM2712, RP1, VideoCore VII WDDM 2.7 GPU, Dual-HDMI Audio (`vc7aud`), NVMe, wireless, 40-pin WinRT `RHPX`, and EL3 fTPM 2.0 subsystems in one pass.

---

## Repository Layout

- [firmware/](firmware): Custom TF-A (`ftpm-el3`), EDK2 RPi 5 platform drivers (`SpiFlashFvbRuntimeDxe`, `RpiPlatformDxe`, `PlatformSmbiosDxe`), ACPI tables (`Dsdt.asl`, `Ssdt.asl`, `Pcct.aslc`, `Rp1.asi`), and `firmware/out/RPI_EFI.fd` (see [firmware/README.md](firmware/README.md)).
- [drivers/](drivers): Native Windows 11 ARM64 WDF / WDDM 2.7 / PortCls WaveRT / StorPort / NetAdapterCx / WifiCx / BthX / GpioClx / SpbCx / SerCx2 kernel-mode drivers and shared hardware headers (`drivers/include/`).
- [umd/](umd): VideoCore VII `V3D 7.1.6` user-mode shader/TBDR/CSD core (`vc7v3d`) and Direct3D 11 user-mode display driver (`vc7umd11.dll`).
- [tools/windows/](tools/windows):
  - [build_all.ps1](tools/windows/build_all.ps1) & [New-DriverSigningCert.ps1](tools/windows/New-DriverSigningCert.ps1) — One-command ARM64 WDK/MSVC/LLVM driver & utility build orchestrator and local driver-signing CA bootstrapper.
  - [build_rasputwin_media.ps1](tools/windows/build_rasputwin_media.ps1) — Retail GA `26H2` Microsoft ARM64 ISO / UUP media acquisition, offline DISM driver servicing, and dual-partition USB creator.
  - [sync_ga_bundle.ps1](tools/windows/sync_ga_bundle.ps1) — Assembles, verifies, and optionally zips `ga_bundle` (`RasPutWin-Bundle-ARM64.zip`) from build outputs.
  - [rasputwin_config/](tools/windows/rasputwin_config) — Native Win32/Fluent hardware configuration GUI (`build_rasputwin_config.ps1`).
  - [rasputwin_diag.c](tools/windows/rasputwin_diag.c) — 18-subsystem live silicon & driver verification CLI (`build_diag.ps1`).
  - [rasputwin_pe_launcher.c](tools/windows/rasputwin_pe_launcher.c) & [rasputwin_usb_boot.c](tools/windows/rasputwin_usb_boot.c) — WinPE EEPROM gate / ESP provisioner and 10-second UEFI USB boot handoff shim.
- [docs/](docs):
  - [INSTALL_GUIDE.md](docs/INSTALL_GUIDE.md) — Step-by-step end-user USB build, bare-metal installation walkthrough, post-install utilities, and quick troubleshooting.
  - [FAQ.md](docs/FAQ.md) — Comprehensive FAQ covering hardware compatibility, Windows Update, BitLocker, x86/x64 emulation, `Test Mode`, licensing, and unsupported interfaces.
  - [DUAL_BOOT_GUIDE.md](docs/DUAL_BOOT_GUIDE.md) — Installing Windows 11 and Raspberry Pi OS side-by-side on a single NVMe SSD without wiping partitions.
  - [SHOWCASE.md](docs/SHOWCASE.md) — Native `1080p` desktop screenshots and zero-overhead `60 fps` HDMI motion GIFs across every hardware subsystem.
  - [BENCHMARKS.md](docs/BENCHMARKS.md) & [BENCHMARKS_DETAILED.md](docs/BENCHMARKS_DETAILED.md) — Head-to-head hardware parity benchmarks vs. Official Raspberry Pi OS (`64-bit`).

---

## Automated Native ARM64 CI/CD & Building From Source

All RasPutWin UEFI/EL3 firmware, Windows kernel-mode drivers, Direct3D 11 user-mode libraries, and utilities compile and run automated verification natively on ARM64 GitHub Actions runners:

- **[`.github/workflows/ci.yml`](.github/workflows/ci.yml):**
  - **`firmware-arm64` (`ubuntu-24.04-arm`):** Natively compiles `ftpm-el3` (`libftpm_el3.a`), `TF-A BL31`, and pinned `EDK2` / `edk2-platforms` into `RPI_EFI.fd`, verifies Firmware Volume & FDT invariants, and runs the portable SPI EEPROM / NVRAM / `config.txt` unit suite.
  - **`drivers-windows-arm64` (`windows-11-arm`):** Natively compiles all 22 ARM64 driver packages (`/W4 /WX /Qspectre` + `InfVerif` + `Inf2Cat` + Authenticode), Mesa `26.3.2` NIR/V3D 7.1 + `dxbc-spirv` (`vc7v3d.lib` + `vc7umd11.dll`), UEFI shims, and userland tools; runs native ARM64 unit tests (`test_portable_core.exe`) and offline D3D11 UMD / V3D 7.1.6 QPU shader compiler verification (`vc7_d3d11_test.exe --ci-offline`); and publishes `RasPutWin-Bundle-ARM64.zip`.
- **[`.github/workflows/release.yml`](.github/workflows/release.yml):** Builds and tests from source, packages `RasPutWin-Installer-Kit-<tag>.zip`, `RasPutWin-Bundle-ARM64.zip`, `RasPutWin-UEFI-Firmware-<tag>.zip`, PDB symbols, and `SHA256SUMS.txt` with SLSA build provenance attestations, and supports staging **Pre-releases** and one-click `promote-to-latest` GA release promotion.

To build locally on a Windows 11 ARM64 (native `Hostarm64`) or x64 machine with **Visual Studio 2022 / 2026** (MSVC ARM64 C/C++ + Spectre-mitigated ARM64 libs), **Windows Driver Kit (WDK) `10.0.26100.0`**, **LLVM (`clang`/`clang++`)**, **Ninja**, and **Python 3** (`pip install mako pyyaml`):

```powershell
# 1. Create or export local driver-signing CA certificate (Administrator PowerShell)
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\windows\New-DriverSigningCert.ps1 -InstallLocalTrust

# 2. Build all ARM64 drivers, UMD, UEFI shims, userland tools & tests, and package RasPutWin-Bundle-ARM64.zip
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\windows\build_all.ps1 -BuildTests -SyncBundle -CreateZip

# 3. Run offline unit, D3D11/V3D71 QPU shader, PE 0xAA64, and Authenticode verification gates
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\windows\Test-RasPutWinBuild.ps1
```

---

## License

RasPutWin first-party Windows kernel-mode drivers (`drivers/`), UEFI/EL3 platform glue (`firmware/`), and host/target utilities (`tools/`) are licensed under **[`BSD-2-Clause-Patent`](LICENSE)**, and first-party user-mode Direct3D 11 / V3D 7.1 graphics libraries (`umd/`) are licensed under **`MIT`**. Third-party open-source components (including `BSD-2-Clause-Patent` EDK2, `BSD-3-Clause` TF-A, `MIT` Mesa / `dxbc-spirv` / `SPIRV-Headers` / `ms-tpm-20-ref`, `ISC` Broadcom FullMAC wire definitions, `GPL-3.0-or-later` `wolfCrypt` isolated inside the standalone EL3 `BL31` monitor with Complete Corresponding Source in `firmware/third_party/`, and `LICENCE.cypress` wireless firmware blobs) are documented in **[`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md)** and **[`umd/THIRD_PARTY_NOTICES.md`](umd/THIRD_PARTY_NOTICES.md)**.
