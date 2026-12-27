# Developer & Build Guide

🏠 **[Overview](../README.md)** · 📖 **[Installation & Setup Guide](INSTALL_GUIDE.md)** · 🖼️ **[Image Showcase](SHOWCASE.md)** · 📊 **[Performance Benchmarks](BENCHMARKS.md)** · 🔀 **[Dual-Boot Guide](DUAL_BOOT_GUIDE.md)** · ❓ **[FAQ](FAQ.md)**

💖 **[Sponsor](https://github.com/sponsors/jay0lee?frequency=one-time&sponsor=jay0lee)** · ☕ **[Ko-fi](https://ko-fi.com/jay0lee)** · 🍓 **[Pi 5 16GB](https://www.amazon.com/RasTech-Raspberry-Pi-16GB-Readers/dp/B0DSP2FVY8?crid=3NII1O2ISZU1B&dib=eyJ2IjoiMSJ9.2HYV3HrA64NwuonC5PSqC0GSiecTK8rO2Rl5g4EO7UobDDGzFWO6Cxua6-WDH9oIvHRLWzAvuPOc22xjMSKwQyM2gHHFFsbjVWvgU82OXn2BPgf1xSsrNE4MKizJMksiVHNLdscVImfQatTAS2xQJwwaJLFPnKRjXqJAYujYcYZIYMPm_67c5AlTv1P1yFAjUpOrgEg4GbVTxkYoRjifcJkYPKaDgbllyAWFkJ7yUc53RVoN_sglNs2kgP3vWFc9_Pgf4NAoJR9bAX4myimUd9v7iIFnWYheZ2pBHAnen_g.g8xTVpa2omX9lBmG71PQQ8u1WL6SUJ9qaXp83M7cywc&dib_tag=se&keywords=raspberry+pi+5+16gb+kit&qid=1798401827&s=electronics&sprefix=raspberry+pi+5+16gb+kit%2Celectronics%2C122&sr=1-1&linkCode=ll2&tag=rasputwin-20&linkId=5a806601b4d7e3373a722f0a4aeb01a2&language=en_US&gaOptInStatus=true&ref_=as_li_ss_tl)** · 🔌 **[NVMe HAT](https://www.amazon.com/Geekworm-X1001-Key-M-Peripheral-Raspberry/dp/B0CPPGGDQT?crid=1H40VKUCBF1BP&dib=eyJ2IjoiMSJ9.jrm5BVV8ox0IQwDBQ8IM4ogI56Smrl3bqgHcznPYIunTZ_zNPQro_R3yzNdAEhnBZujDtQZABPD0ZMlR31rgiZ7CeQjEOEoIhgg_mi6dvxjZJrH1r3LXJ-ZdC7OEvfdEIXJD6bZySiXoZaUDYJlFfGM7atzT0k41nOEPI6zW8MiLEKhFcF6g0UjoCsDpe-sZkoQ7P87DKEK-7ljZeKXAc7fwwBXyVOwcEqaX2OOLGzINQM9EdS5tT1HGzB_hBB5cm-_hy4MsJMv5eOczBkWI_1sDtCeIJtx-1k9DoStRvh8.P5qk-cMY9dXosTK_2j48NMHGu1O4_blmOxI4Cycnwiw&dib_tag=se&keywords=raspberry+pi+nvme+hat&qid=1798401899&s=electronics&sprefix=raspberry+pi+nvme+hat%2Celectronics%2C125&sr=1-1&linkCode=ll2&tag=rasputwin-20&linkId=fdb3a6e10201bf86d227e863321eb738&language=en_US&gaOptInStatus=true&ref_=as_li_ss_tl)** · 💾 **[1TB NVMe](https://www.amazon.com/Samsung-Collectors-Archivists-MZ-V9V1T0B-AM/dp/B0H1NH99GX?crid=3S75EYH1BOIZS&dib=eyJ2IjoiMSJ9.qh6mOaAOZYpLA6RrxzQ_IgXwxrSeB3idX_9L8A9oE-NQHfMNSbCci1oaefTG2mRhuMFx9ZlRPhVZfH2GqvVK61fYr_e7orLNvEvmhcirnEQbstKCw9xEwWxcANKELq32sXGk-I2-HO-kwgJZKINOBXfactfG1Z5oQZiE7Bnoc7D877j0EnJu-SHkSMbrpZEEf8Zv7zfB9Q-MqcUMEuQ_IcP86Th0IRmZpCGjPw2uQGfXxmd0WDIQrYUcbc7VgVv2A5DuI3i9aQcZlDQloqon8z2RoXbOndq5RCDfCDvCHhU.3LSM5ccEt7jeszU25WhqIMrWeY6ccMROBK2z8NceKeY&dib_tag=se&keywords=nvme%2Bssd%2B1tb&qid=1798401936&s=electronics&sprefix=nvme%2Bssd%2B1tb%2Celectronics%2C132&sr=1-3&th=1&linkCode=ll2&tag=rasputwin-20&linkId=cdf7d5091d051403950c823be1e8bcd1&language=en_US&gaOptInStatus=true&ref_=as_li_ss_tl)**

This guide covers the RasPutWin repository layout, driver and firmware component map, automated native ARM64 GitHub Actions CI/CD pipelines, and local source build instructions.

---

## Repository Layout

- **[`.github/workflows/`](../.github/workflows)** — Native ARM64 GitHub Actions workflows for continuous integration (`ci.yml`), release packaging/promotion (`release.yml`), and automatic GitHub Wiki publishing (`sync-wiki.yml`).
- **[`firmware/`](../firmware)** — Custom Trusted Firmware-A (`ftpm-el3` bare-metal Firmware TPM 2.0), EDK2 Raspberry Pi 5 platform drivers (`SpiFlashFvbRuntimeDxe`, `RpiPlatformDxe`, `PlatformSmbiosDxe`), ACPI tables (`Dsdt.asl`, `Ssdt.asl`, `Pcct.aslc`, `Rp1.asi`), and `firmware/out/RPI_EFI.fd` — see [`firmware/README.md`](../firmware/README.md).
- **[`drivers/`](../drivers)** — Native Windows 11 ARM64 kernel-mode drivers across WDF, WDDM 2.7, PortCls WaveRT, StorPort, NetAdapterCx, WifiCx, BthX, GpioClx, SpbCx, and SerCx2, plus shared hardware headers in [`drivers/include/`](../drivers/include).
- **[`umd/`](../umd)** — VideoCore VII `V3D 7.1.6` user-mode shader/TBDR/CSD core (`vc7v3d`) and Direct3D 11 user-mode display driver (`vc7umd11.dll`).
- **[`tools/windows/`](../tools/windows)** — PowerShell build scripts, USB media builder, userland utilities, and hardware/driver test suites:
  - [`Resolve-BuildToolchain.ps1`](../tools/windows/Resolve-BuildToolchain.ps1) — Native ARM64 Visual Studio / WDK / LLVM / Ninja toolchain discovery helper.
  - [`build_all.ps1`](../tools/windows/build_all.ps1) & [`New-DriverSigningCert.ps1`](../tools/windows/New-DriverSigningCert.ps1) — One-command ARM64 driver, UMD, shim, and utility build orchestrator plus local driver-signing CA generator.
  - [`Test-RasPutWinBuild.ps1`](../tools/windows/Test-RasPutWinBuild.ps1) — Automated AST syntax, portable unit test, offline Direct3D 11 / V3D 7.1.6 QPU shader, PE `0xAA64`, and Authenticode verification suite.
  - [`sync_ga_bundle.ps1`](../tools/windows/sync_ga_bundle.ps1) — Assembles, verifies, and zips `ga_bundle` into `RasPutWin-Bundle-ARM64.zip`.
  - [`build_rasputwin_media.ps1`](../tools/windows/build_rasputwin_media.ps1) — Retail Windows 11 ARM64 ISO / UUP media builder, offline DISM driver servicing, and dual-partition USB creator.
  - [`rasputwin_config/`](../tools/windows/rasputwin_config) — Native Win32/Fluent desktop hardware configuration utility (`rasputwin_config.exe`).
  - [`rasputwin_diag.c`](../tools/windows/rasputwin_diag.c) — 18-subsystem live silicon and driver verification CLI (`rasputwin_diag.exe`).
  - [`rasputwin_pe_launcher.c`](../tools/windows/rasputwin_pe_launcher.c) & [`rasputwin_usb_boot.c`](../tools/windows/rasputwin_usb_boot.c) — WinPE EEPROM safety gate / ESP provisioner and 10-second UEFI USB boot handoff shim.
- **[`docs/`](.)** — End-user installation, dual-boot, FAQ, image showcase, benchmark, and developer documentation.

---

## Driver & Firmware Component Map

| Subsystem | Components | Technical Role |
| :--- | :--- | :--- |
| **UEFI & NVRAM** | `RPI_EFI.fd`, `SpiFlashFvbRuntimeDxe` | Persistent UEFI runtime variables in onboard SPI flash (`>= 2026-12-02`), zero OTP fuse writes |
| **Firmware TPM 2.0** | `ftpm-el3`, `Tpm2DeviceLibRpi5Smc` | ARMv8-A EL3 `ACPI\MSFT0101` TPM 2.0 inside `TF-A BL31` for Windows 11 Setup and BitLocker |
| **CPU DVFS & Fan** | `Ssdt.asl`, `Pcct.aslc`, `rp1pwm.sys` | ACPI `CPPC` dynamic `600–2400+ MHz` scaling and closed-loop PWM1 active cooler control |
| **Display & 3D GPU** | `vc7km.sys`, `vc7umd11.dll`, `vc7v3d.lib` | WDDM 2.7 Direct3D 11 (`V3D 7.1.6` + `HVS6`), dual micro-HDMI, DWM/Mica, WebGL2, and WebGPU |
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
  - **`drivers-windows-arm64` (`windows-11-arm`):** Natively compiles all 22 ARM64 driver packages (`/W4 /WX /Qspectre` + `InfVerif` + `Inf2Cat` + Authenticode), Mesa `26.3.2` NIR/V3D 7.1 + `dxbc-spirv` (`vc7v3d.lib` + `vc7umd11.dll`), UEFI shims, and userland tools; runs native ARM64 unit tests (`test_portable_core.exe`) and offline Direct3D 11 / V3D 7.1.6 QPU shader verification (`vc7_d3d11_test.exe --ci-offline`); and publishes `RasPutWin-Bundle-ARM64.zip`.
- **Release Packaging & Promotion — [`.github/workflows/release.yml`](../.github/workflows/release.yml)**
  - **UTC datetime versioning (`vYYYY.MM.DD-HHMM`):** Releases use UTC datetime tags such as `v2026.12.27-1845` (or `v2026.12.27-1845-rc` for pre-releases), auto-generated when `tag` is left blank on `workflow_dispatch` while individual `.inf` driver versions remain independent.
  - **Pre-release or direct GA publishing:** Pushing a `v*` tag or dispatching `create-prerelease` / `create-release` runs the full source build and test pipeline, embeds `RasPutWin-<tag>` into `RPI_EFI.fd`, packages `RasPutWin-Installer-Kit-<tag>.zip`, `RasPutWin-Bundle-ARM64.zip`, `RasPutWin-UEFI-Firmware-<tag>.zip`, PDB symbols, and `SHA256SUMS.txt` with SLSA build provenance attestations, and publishes the GitHub Release.
  - **GA promotion:** Dispatching `promote-to-latest` downloads the staged release archives, verifies every asset against `SHA256SUMS.txt`, and promotes the release to **Latest**.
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

*As an Amazon Associate I earn from qualifying purchases.*
