# RasPutWin

[![CI — ARM64 Firmware & Drivers](https://github.com/jay0lee/RasPutWin/actions/workflows/ci.yml/badge.svg)](https://github.com/jay0lee/RasPutWin/actions/workflows/ci.yml)
[![Releases](docs/assets/release-badge.svg)](https://github.com/jay0lee/RasPutWin/releases/latest)
[![License: BSD-2-Clause-Patent](docs/assets/license-badge.svg)](LICENSE)

*Retail Windows 11 ARM64 on Raspberry Pi 5 with a standard PC install experience and full hardware support.*

- **Windows 11 Installer:** Installs directly from official Windows 11 26H2 ARM64 media with interactive edition choice, standard Windows Setup, OOBE, and Windows Update.
- **Rich Raspberry Pi 5 hardware support:** Onboard peripherals work out of the box with zero unknown devices in Device Manager.
- **Fast desktop, browser & 4K video graphics:** Hardware-accelerated Direct3D 11 and 4K 60 fps HEVC (H.265) video decoding power a smooth 60 fps desktop, dual HDMI displays, WebGL2, and WebGPU.
- **Onboard WiFi and Ethernet:** Network connectivity during install and on first boot.
- **Safe & reversible:** UEFI settings and TPM state live in onboard SPI flash with zero permanent OTP fuse changes.

**[Installation & Setup Guide](docs/INSTALL_GUIDE.md)** · **[Image Showcase](docs/SHOWCASE.md)** · **[Performance Benchmarks](docs/BENCHMARKS.md)** · **[Dual-Boot Guide](docs/DUAL_BOOT_GUIDE.md)** · **[FAQ](docs/FAQ.md)** · **[Sponsor](docs/SPONSOR.md)**

---

## Image Showcase

[![RasPutWin Windows 11 Desktop on Raspberry Pi 5](docs/assets/showcase/desktop-overview.png)](docs/SHOWCASE.md)

Browse native 1080p screenshots and external 60 fps HDMI captures across 3D graphics, dual displays, networking, storage, and hardware controls in the **[Image Showcase](docs/SHOWCASE.md)**.

---

## Hardware & Feature Support

| Area | What Works on Raspberry Pi 5 |
| :--- | :--- |
| **Graphics, Video & Display** | Hardware-accelerated Direct3D 11, 4K 60 fps 8-bit/10-bit HEVC hardware video decode, 60 fps desktop compositing, dual HDMI output, screen rotation, WebGL2, and WebGPU |
| **Audio** | Independent dual HDMI digital audio outputs, USB audio devices, and Bluetooth audio |
| **Storage** | Bootable M.2 PCIe NVMe SSDs at Gen 2 or 3 speeds with TRIM and health monitoring, plus external USB 3 SSDs |
| **Wired & Wireless Networking** | Gigabit Ethernet or dual-band Wi-Fi during setup and OOBE |
| **Security & Firmware** | Built-in Firmware TPM 2.0, UEFI Secure Boot, persistent UEFI settings, and BitLocker drive encryption |
| **CPU & Cooling** | Dynamic CPU frequency scaling from 600 MHz to 2.4 GHz+ and automatic 4-pin active cooler fan control |
| **40-Pin Expansion Header** | Native Windows GPIO, I2C, SPI, and serial UART access across the 40-pin header with motherboard pin protection |
| **System Utilities** | Desktop settings app for boot order, PCIe link speed, CPU clocks, and live thermals, plus a one-command hardware health check |

For unsupported interfaces such as MIPI cameras, DSI panels, and S3 sleep, see the **[FAQ](docs/FAQ.md#what-hardware-features-are-not-supported)**.

---

## Getting Started

- **Prepare the Raspberry Pi 5:** Update the onboard bootloader EEPROM with Raspberry Pi Imager so NVMe boot and UEFI storage are ready.
- **Create the USB installer:** Run the included media builder on a 64-bit Windows 10 (22H2+) or Windows 11 PC using a 16 GB or larger USB 3 flash drive.
- **Install Windows 11:** Boot the Raspberry Pi 5 from USB and install Windows 11 onto your NVMe SSD or USB SSD through standard Microsoft Windows Setup.

Follow the **[Installation & Setup Guide](docs/INSTALL_GUIDE.md)** for full prerequisites and step-by-step instructions, or the **[Dual-Boot Guide](docs/DUAL_BOOT_GUIDE.md)** to share a single NVMe drive with Raspberry Pi OS.

---

## Documentation

- **[Installation & Setup Guide](docs/INSTALL_GUIDE.md)** — Hardware requirements, USB installer creation, and first-boot walkthrough
- **[Image Showcase](docs/SHOWCASE.md)** — Unedited desktop screenshots and 60 fps HDMI captures
- **[Performance Benchmarks](docs/BENCHMARKS.md)** — Current Windows 11 driver throughput compared with Raspberry Pi OS
- **[Dual-Boot Guide](docs/DUAL_BOOT_GUIDE.md)** — Running Windows 11 and Raspberry Pi OS side by side on one NVMe SSD
- **[Frequently Asked Questions](docs/FAQ.md)** — Compatibility, Windows Update, BitLocker, x86/x64 app emulation, licensing, and known limits
- **[Developer & Build Guide](docs/DEVELOPMENT.md)** — Repository layout, driver architecture, native ARM64 CI/CD, and building from source
- **[Sponsor](docs/SPONSOR.md)** — Support RasPutWin via GitHub Sponsors, Ko-fi, or hardware links

---

## Help & Bug Reports

- **Questions & setup help:** Ask in **[GitHub Discussions](https://github.com/jay0lee/rasputwin/discussions)**.
- **Driver or firmware bugs:** Report reproducible issues in the **[Issue Tracker](https://github.com/jay0lee/rasputwin/issues)**.

---

## License

- **First-party kernel drivers, firmware platform code, and utilities:** Licensed under **[BSD-2-Clause-Patent](LICENSE)**.
- **First-party user-mode Direct3D 11 graphics libraries:** Licensed under **MIT**.
- **Third-party open-source software and wireless firmware:** Documented in **[Third-Party Notices](THIRD_PARTY_NOTICES.md)** and **[Graphics Third-Party Notices](umd/THIRD_PARTY_NOTICES.md)**.
