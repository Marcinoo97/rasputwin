# Developer & Build Guide

**[Overview](../README.md)** · **[Installation & Setup Guide](INSTALL_GUIDE.md)** · **[Image Showcase](SHOWCASE.md)** · **[Performance Benchmarks](BENCHMARKS.md)** · **[Dual-Boot Guide](DUAL_BOOT_GUIDE.md)** · **[FAQ](FAQ.md)** · **[Sponsor](SPONSOR.md)**

This guide covers the RasPutWin repository layout, driver and firmware component map, automated native ARM64 GitHub Actions CI/CD pipelines, and local source build instructions.

---

## Repository Layout

- **[`.github/workflows/`](../.github/workflows)** — Native ARM64 GitHub Actions workflows for continuous integration (`ci.yml`), release packaging/promotion (`release.yml`), and automatic GitHub Wiki publishing (`sync-wiki.yml`).
- **[`firmware/`](../firmware)** — Custom Trusted Firmware-A (`ftpm-el3` bare-metal Firmware TPM 2.0), EDK2 Raspberry Pi 5 platform drivers (`SpiFlashFvbRuntimeDxe`, `RpiPlatformDxe`, `PlatformSmbiosDxe`), ACPI tables (`Dsdt.asl`, `Ssdt.asl`, `Pcct.aslc`, `Rp1.asi`), and `firmware/out/RPI_EFI.fd` — see [`firmware/README.md`](../firmware/README.md).
- **[`drivers/`](../drivers)** — Native Windows 11 ARM64 kernel-mode drivers across WDF, WDDM 2.7, PortCls WaveRT, StorPort, NetAdapterCx, WifiCx, BthX, GpioClx, SpbCx, and SerCx2, plus shared hardware headers in [`drivers/include/`](../drivers/include).
- **[`umd/`](../umd)** — VideoCore VII `V3D 7.1.6` user-mode shader/TBDR/CSD core (`vc7v3d`), Direct3D 11 + `D3D11VA` HEVC / `VideoProcessor` user-mode display driver (`vc7umd11.dll`), and isolated `dirid 13` asynchronous Hardware Media Foundation HEVC decoder MFT (`vc7hevcmft.dll`).
- **[`tools/windows/`](../tools/windows)** — PowerShell build scripts, USB media builder, userland utilities, and hardware/driver test suites:
  - [`Resolve-BuildToolchain.ps1`](../tools/windows/Resolve-BuildToolchain.ps1) — Native ARM64 Visual Studio / WDK / LLVM / Ninja toolchain discovery helper.
  - [`build_all.ps1`](../tools/windows/build_all.ps1) & [`New-DriverSigningCert.ps1`](../tools/windows/New-DriverSigningCert.ps1) — One-command ARM64 driver, UMD, shim, and utility build orchestrator plus local driver-signing CA generator.
  - [`Test-RasPutWinBuild.ps1`](../tools/windows/Test-RasPutWinBuild.ps1) — Automated AST syntax, portable unit test, offline Direct3D 11 / V3D 7.1.6 QPU shader & `D3D11VA` / `vc7hevcmft.dll` verification (`vc7_d3d11_test.exe` + `vc7_m3_video_test.exe --ci-offline`), PE `0xAA64`, and Authenticode verification suite.
  - [`sync_ga_bundle.ps1`](../tools/windows/sync_ga_bundle.ps1) — Assembles, verifies, and zips `ga_bundle` into `RasPutWin-Bundle-ARM64.zip`.
  - [`build_rasputwin_media.ps1`](../tools/windows/build_rasputwin_media.ps1) — Retail Windows 11 ARM64 ISO / UUP media builder, offline DISM driver servicing, and dual-partition USB creator.
  - [`rasputwin_config/`](../tools/windows/rasputwin_config) — Native Win32/Fluent desktop hardware configuration utility (`rasputwin_config.exe`).
  - [`rasputwin_diag.c`](../tools/windows/rasputwin_diag.c) — 18-subsystem live silicon and driver verification CLI (`rasputwin_diag.exe`).
  - [`rasputwin_pe_launcher.c`](../tools/windows/rasputwin_pe_launcher.c) & [`rasputwin_usb_boot.c`](../tools/windows/rasputwin_usb_boot.c) — WinPE EEPROM safety gate / ESP provisioner and 10-second UEFI USB boot handoff shim.
- **[`docs/`](.)** — End-user installation, dual-boot, FAQ, image showcase, benchmark, developer, and sponsorship documentation.

---

## Driver & Firmware Component Map

| Subsystem | Components | Technical Role |
| :--- | :--- | :--- |
| **UEFI & NVRAM** | `RPI_EFI.fd`, `SpiFlashFvbRuntimeDxe` | Persistent UEFI runtime variables in onboard SPI flash (`>= 2026-12-02`), zero OTP fuse writes |
| **Firmware TPM 2.0** | `ftpm-el3`, `Tpm2DeviceLibRpi5Smc` | ARMv8-A EL3 `ACPI\MSFT0101` TPM 2.0 inside `TF-A BL31` for Windows 11 Setup and BitLocker |
| **CPU DVFS & Fan** | `Ssdt.asl`, `Pcct.aslc`, `rp1pwm.sys` | ACPI `CPPC` dynamic `600–2400+ MHz` scaling and closed-loop PWM1 active cooler control |
| **Display, 3D & 4K HEVC GPU** | `vc7km.sys`, `vc7umd11.dll`, `vc7hevcmft.dll`, `vc7v3d.lib` | WDDM 2.7 `Node 0` (`V3D 7.1.6` D3D11 + VideoProcessor), `Node 1` (`BRCM2716` 4Kp60 8/10-bit HEVC `D3D11VA` + `dirid 13` MFT), `HVS6 MPO3`, and dual micro-HDMI |
| **Dual-HDMI Audio** | `vc7aud.sys` | PortCls WaveRT dual-HDMI audio with independent EDID/ELD jack detection via `vc7km` |
| **PCIe NVMe Storage** | `brcmnvme.sys` | Non-coherent `_CCA=0` `MmCached` 4-queue StorPort NVMe miniport with HMB, TRIM, and crash dump |
| **Gigabit Ethernet** | `rp1eth.sys` | `NetAdapterCx 2.1` Cadence GEM + `BCM54213PE` RGMII PHY with hardware checksum and LSOv2/TSO |
| **Wi-Fi & Bluetooth** | `brcmfmac_sdio.sys`, `brcmfmac.sys`, `bcm2712bth.sys` | `WifiCx 1.1` `CYW43455` 802.11ac (`WPA2-PSK`, `WPA3-SAE`, `OWE`) and `BthCx` Bluetooth 5.0 |
| **40-Pin Header** | `rp1gpio.sys`, `rp1i2c.sys`, `rp1spi.sys`, `rp1uart.sys` | `ACPI\MSFT8000` `rhproxy` WinRT buses across 28 header GPIOs, 4 I2C, 5 SPI, and `COM3..COM7` |
| **SoC & RP1 Core** | `rp1bus`, `rp1core`, `rp1clk`, `rp1adc`, `bcm2712mbox`, `bcm2712gpio`, `bcm2712rng`, `bcm2712pm`, `rasputwin_system` | RP1 PCIe endpoint bus, shared IRQ router, PLL/FC0 clocks, SAR ADC + die temp, hardware RNG, and watchdog |

---

## Automated Native ARM64 GitHub Actions CI/CD

All firmware, kernel-mode drivers, user-mode graphics libraries, and utilities compile and run automated tests natively on ARM64 GitHub Actions runners without cross-compilation:

- **Continuous Integration — [`.github/workflows/ci.yml`](../.github/workflows/ci.yml)**
  - **`firmware-arm64` (`ubuntu-24.04-arm`):** Validates repository Markdown links and anchors, natively compiles `libftpm_el3.a`, `TF-A BL31`, and pinned `EDK2` / `edk2-platforms` into `RPI_EFI.fd` via [`firmware/build_firmware_ci.sh`](../firmware/build_firmware_ci.sh), verifies Firmware Volume and FDT invariants, and runs the portable SPI EEPROM / NVRAM / `config.txt` unit suite.
  - **`drivers-windows-arm64` (`windows-11-arm`):** Natively compiles all 22 ARM64 driver packages (`/W4 /WX /Qspectre` + `InfVerif` + `Inf2Cat` + Authenticode), Mesa `26.3.2` NIR/V3D 7.1 + `dxbc-spirv` (`vc7v3d.lib` + `vc7umd11.dll` + `vc7hevcmft.dll`), UEFI shims, and userland tools; runs native ARM64 unit tests (`test_portable_core.exe`) and offline Direct3D 11 / V3D 7.1.6 QPU shader & HEVC MFT verification (`vc7_d3d11_test.exe --ci-offline` + `vc7_m3_video_test.exe --ci-offline`); archives 90-day `.pdb` symbols (`RasPutWin-Symbols-ARM64`); and builds `ga_bundle`.
- **Release Packaging & Promotion — [`.github/workflows/release.yml`](../.github/workflows/release.yml)**
  - **UTC datetime versioning (`vYYYY.MM.DD-HHMM`):** Releases use UTC datetime tags such as `v2026.12.27-1845` (or `v2026.12.27-1845-rc` for pre-releases), auto-generated when `tag` is left blank on `workflow_dispatch` while individual `.inf` driver versions remain independent.
  - **Pre-release or direct GA publishing:** Pushing a `v*` tag or dispatching `create-prerelease` / `create-release` runs the full source build and test pipeline, embeds `RasPutWin-<tag>` into `RPI_EFI.fd`, packages the all-in-one **`RasPutWin-Installer-Kit-<tag>.zip`** (containing `ga_bundle/`, `build_rasputwin_media.ps1`, and docs) with SLSA build provenance attestation and generated component version/changelog notes, and publishes the GitHub Release.
  - **GA promotion:** Dispatching `promote-to-latest` downloads and verifies `RasPutWin-Installer-Kit-<tag>.zip` against its SHA-256 digest and promotes the release to **Latest**.
- **Automatic GitHub Wiki Sync — [`.github/workflows/sync-wiki.yml`](../.github/workflows/sync-wiki.yml)**
  - Watches `README.md` and `docs/**` on `main`, runs [`tools/sync_wiki.py`](../tools/sync_wiki.py) to generate `Home.md`, all Wiki subpages, `_Sidebar.md`, `_Footer.md`, and `assets/` with rewritten Wiki links and verified anchors, and pushes updates to `RasPutWin.wiki.git`.

---

## Building From Source Locally

### 1. UEFI & EL3 fTPM 2.0 Firmware (`aarch64` Linux)

```bash
sudo apt-get update && sudo apt-get install -y \
    build-essential acpica-tools uuid-dev python3 git nasm device-tree-compiler rsync

./firmware/build_firmware_ci.sh
```

See [`firmware/README.md`](../firmware/README.md) for firmware architecture and memory map details.

### 2. Windows 11 ARM64 Drivers, Direct3D 11 UMD & Utilities

Prerequisites on a Windows 11 ARM64 host:
- **Visual Studio 2022 or 2026** with MSVC ARM64 C/C++ tools and Spectre-mitigated ARM64 libraries
- **Windows Software Development Kit & Windows Driver Kit `10.0.26100.0`**
- **LLVM** (`clang` / `clang++`), **Ninja**, and **Python 3** (`pip install mako pyyaml`)

From an **Administrator PowerShell** prompt:

```powershell
# 1. Create and trust a local driver-signing CA certificate
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\windows\New-DriverSigningCert.ps1 -InstallLocalTrust

# 2. Build all ARM64 drivers, D3D11 UMD, UEFI shims, tools & tests, and create RasPutWin-Bundle-ARM64.zip
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\windows\build_all.ps1 -BuildTests -SyncBundle -CreateZip

# 3. Run unit, offline D3D11/V3D71 QPU shader, PE 0xAA64, and Authenticode verification gates
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\windows\Test-RasPutWinBuild.ps1
```

---

## Contributing

- **Questions vs. bugs:** Post setup and general questions in **[GitHub Discussions](https://github.com/jay0lee/rasputwin/discussions)**; use the structured forms in the **[Issue Tracker](https://github.com/jay0lee/rasputwin/issues/new/choose)** for reproducible bugs, feature requests, and documentation fixes.
- **Pull requests:** For non-trivial driver or firmware changes, open an issue or Discussion thread first to align on approach. Ensure all native ARM64 checks in [`.github/workflows/ci.yml`](../.github/workflows/ci.yml) pass cleanly.
- **Clean-room licensing:** First-party code under [`drivers/`](../drivers), [`firmware/`](../firmware), and [`tools/`](../tools) is licensed under **[BSD-2-Clause-Patent](../LICENSE)**, and first-party graphics code under [`umd/`](../umd) is licensed under **MIT**. Never copy GPLv2 or LGPL code into any Windows kernel-mode or user-mode driver.
