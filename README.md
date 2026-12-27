# RasPutWin

[![CI — ARM64 Firmware & Drivers](https://github.com/jay0lee/RasPutWin/actions/workflows/ci.yml/badge.svg)](https://github.com/jay0lee/RasPutWin/actions/workflows/ci.yml)
[![Releases](docs/assets/release-badge.svg)](https://github.com/jay0lee/RasPutWin/releases/latest)
[![License: BSD-2-Clause-Patent](docs/assets/license-badge.svg)](LICENSE)

*Retail Windows 11 ARM64 on Raspberry Pi 5 with a standard PC install experience and full hardware support.*

- **Windows 11 Installer:** Installs directly from official Windows 11 26H2 ARM64 media with interactive edition choice, standard Windows Setup, OOBE, and Windows Update.
- **Rich Raspberry Pi 5 hardware support:**Onboard peripheral work out of the box with zero unknown devices in Device Manager.
- **Fast desktop & browser graphics:** Hardware-accelerated Direct3D 11 powers a smooth 60 fps desktop, dual HDMI displays, WebGL2, and WebGPU.
- **Onboard WiFi and Ethernet** Network connectivity during install and on first boot.
- **Safe & reversible:** UEFI settings and TPM state live in onboard SPI flash with zero permanent OTP fuse changes.

📖 **[Installation & Setup Guide](docs/INSTALL_GUIDE.md)** · 🖼️ **[Image Showcase](docs/SHOWCASE.md)** · 📊 **[Performance Benchmarks](docs/BENCHMARKS.md)** · 🔀 **[Dual-Boot Guide](docs/DUAL_BOOT_GUIDE.md)** · ❓ **[FAQ](docs/FAQ.md)**

💖 **[Sponsor](https://github.com/sponsors/jay0lee?frequency=one-time&sponsor=jay0lee)** · ☕ **[Ko-fi](https://ko-fi.com/jay0lee)** · 🍓 **[Pi 5 16GB](https://www.amazon.com/RasTech-Raspberry-Pi-16GB-Readers/dp/B0DSP2FVY8?crid=3NII1O2ISZU1B&dib=eyJ2IjoiMSJ9.2HYV3HrA64NwuonC5PSqC0GSiecTK8rO2Rl5g4EO7UobDDGzFWO6Cxua6-WDH9oIvHRLWzAvuPOc22xjMSKwQyM2gHHFFsbjVWvgU82OXn2BPgf1xSsrNE4MKizJMksiVHNLdscVImfQatTAS2xQJwwaJLFPnKRjXqJAYujYcYZIYMPm_67c5AlTv1P1yFAjUpOrgEg4GbVTxkYoRjifcJkYPKaDgbllyAWFkJ7yUc53RVoN_sglNs2kgP3vWFc9_Pgf4NAoJR9bAX4myimUd9v7iIFnWYheZ2pBHAnen_g.g8xTVpa2omX9lBmG71PQQ8u1WL6SUJ9qaXp83M7cywc&dib_tag=se&keywords=raspberry+pi+5+16gb+kit&qid=1798401827&s=electronics&sprefix=raspberry+pi+5+16gb+kit%2Celectronics%2C122&sr=1-1&linkCode=ll2&tag=rasputwin-20&linkId=5a806601b4d7e3373a722f0a4aeb01a2&language=en_US&gaOptInStatus=true&ref_=as_li_ss_tl)** · 🔌 **[NVMe HAT](https://www.amazon.com/Geekworm-X1001-Key-M-Peripheral-Raspberry/dp/B0CPPGGDQT?crid=1H40VKUCBF1BP&dib=eyJ2IjoiMSJ9.jrm5BVV8ox0IQwDBQ8IM4ogI56Smrl3bqgHcznPYIunTZ_zNPQro_R3yzNdAEhnBZujDtQZABPD0ZMlR31rgiZ7CeQjEOEoIhgg_mi6dvxjZJrH1r3LXJ-ZdC7OEvfdEIXJD6bZySiXoZaUDYJlFfGM7atzT0k41nOEPI6zW8MiLEKhFcF6g0UjoCsDpe-sZkoQ7P87DKEK-7ljZeKXAc7fwwBXyVOwcEqaX2OOLGzINQM9EdS5tT1HGzB_hBB5cm-_hy4MsJMv5eOczBkWI_1sDtCeIJtx-1k9DoStRvh8.P5qk-cMY9dXosTK_2j48NMHGu1O4_blmOxI4Cycnwiw&dib_tag=se&keywords=raspberry+pi+nvme+hat&qid=1798401899&s=electronics&sprefix=raspberry+pi+nvme+hat%2Celectronics%2C125&sr=1-1&linkCode=ll2&tag=rasputwin-20&linkId=fdb3a6e10201bf86d227e863321eb738&language=en_US&gaOptInStatus=true&ref_=as_li_ss_tl)** · 💾 **[1TB NVMe](https://www.amazon.com/Samsung-Collectors-Archivists-MZ-V9V1T0B-AM/dp/B0H1NH99GX?crid=3S75EYH1BOIZS&dib=eyJ2IjoiMSJ9.qh6mOaAOZYpLA6RrxzQ_IgXwxrSeB3idX_9L8A9oE-NQHfMNSbCci1oaefTG2mRhuMFx9ZlRPhVZfH2GqvVK61fYr_e7orLNvEvmhcirnEQbstKCw9xEwWxcANKELq32sXGk-I2-HO-kwgJZKINOBXfactfG1Z5oQZiE7Bnoc7D877j0EnJu-SHkSMbrpZEEf8Zv7zfB9Q-MqcUMEuQ_IcP86Th0IRmZpCGjPw2uQGfXxmd0WDIQrYUcbc7VgVv2A5DuI3i9aQcZlDQloqon8z2RoXbOndq5RCDfCDvCHhU.3LSM5ccEt7jeszU25WhqIMrWeY6ccMROBK2z8NceKeY&dib_tag=se&keywords=nvme%2Bssd%2B1tb&qid=1798401936&s=electronics&sprefix=nvme%2Bssd%2B1tb%2Celectronics%2C132&sr=1-3&th=1&linkCode=ll2&tag=rasputwin-20&linkId=cdf7d5091d051403950c823be1e8bcd1&language=en_US&gaOptInStatus=true&ref_=as_li_ss_tl)**

---

## Image Showcase

[![RasPutWin Windows 11 Desktop on Raspberry Pi 5](docs/assets/showcase/desktop-overview.png)](docs/SHOWCASE.md)

Browse native 1080p screenshots and external 60 fps HDMI captures across 3D graphics, dual displays, networking, storage, and hardware controls in the **[Image Showcase](docs/SHOWCASE.md)**.

---

## Hardware & Feature Support

| Area | What Works on Raspberry Pi 5 |
| :--- | :--- |
| **Graphics & Display** | Hardware-accelerated Direct3D 11, 60 fps desktop compositing, dual HDMI output, screen rotation, WebGL2, and WebGPU |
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
- **Create the USB installer:** Run the included media builder on any Windows 10 or Windows 11 PC using a 16 GB or larger USB 3 flash drive.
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

---

## License

- **First-party kernel drivers, firmware platform code, and utilities:** Licensed under **[BSD-2-Clause-Patent](LICENSE)**.
- **First-party user-mode Direct3D 11 graphics libraries:** Licensed under **MIT**.
- **Third-party open-source software and wireless firmware:** Documented in **[Third-Party Notices](THIRD_PARTY_NOTICES.md)** and **[Graphics Third-Party Notices](umd/THIRD_PARTY_NOTICES.md)**.

---

*As an Amazon Associate I earn from qualifying purchases.*
