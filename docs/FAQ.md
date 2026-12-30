# RasPutWin Frequently Asked Questions

**[Overview](../README.md)** · **[Installation & Setup Guide](INSTALL_GUIDE.md)** · **[Image Showcase](SHOWCASE.md)** · **[Performance Benchmarks](BENCHMARKS.md)** · **[Dual-Boot Guide](DUAL_BOOT_GUIDE.md)** · **[Developer Guide](DEVELOPMENT.md)** · **[Sponsor](SPONSOR.md)**

Welcome to the RasPutWin FAQ. If you are looking for step-by-step setup instructions, start with the [Installation & Setup Guide](INSTALL_GUIDE.md). Have a question not covered here? Ask in [GitHub Discussions](https://github.com/jay0lee/rasputwin/discussions), or report confirmed bugs in the [Issue Tracker](https://github.com/jay0lee/rasputwin/issues).

---

## About the Project

### Why does this exist? Windows on a Raspberry Pi is stupid.

I believe in OS choice. I have always enjoyed [getting Linux running on hardware it was never intended to run on](https://github.com/jay0lee/nexus-player-linux), and I find it ironically fun — and genuinely funny — to do the exact same thing in reverse by getting full retail Windows 11 running properly on a Raspberry Pi.

Beyond the engineering challenge, it also gives people a low-power ARM64 Windows 11 desktop with real hardware acceleration, native 40-pin GPIO/I2C/SPI/UART access, and a clean PC-like install flow.

### Is this AI slop?

I develop software and have extensive hardware and OS experience, but I am not a kernel-level driver developer by trade. I guided Gemini through designing, writing, debugging, and verifying this driver stack on real Raspberry Pi 5 hardware — testing against Windows Driver Verifier, HDMI hardware capture, stress tests, and real Windows 11 workloads.

I believe this work is genuinely useful to others, which is why I'm publishing it. If you disagree, take care (and bye).

### Is this entirely your work?

Not at all. RasPutWin would not exist without the foundational open-source work and documentation of many people and projects:

- **[Windows on Raspberry / WoR Project](https://worproject.com/)** — pioneering Raspberry Pi UEFI, ACPI, and Windows-on-ARM enablement via the [worproject GitHub repositories](https://github.com/worproject).
- **[TianoCore EDK2](https://github.com/tianocore/edk2)**, **[edk2-platforms](https://github.com/tianocore/edk2-platforms)**, and **[ARM Trusted Firmware-A](https://github.com/ARM-software/arm-trusted-firmware)** — the UEFI and EL3 firmware foundations behind RPI_EFI.fd.
- **Raspberry Pi Ltd & Broadcom** — the upstream [Raspberry Pi Linux kernel](https://github.com/raspberrypi/linux) drivers, [Raspberry Pi firmware](https://github.com/raspberrypi/firmware), [Raspberry Pi 5 hardware documentation](https://www.raspberrypi.com/documentation/computers/raspberry-pi-5.html), and the [RP1 Peripherals Datasheet](https://datasheets.raspberrypi.com/rp1/rp1-peripherals.pdf).
- **[Mesa 3D](https://www.mesa3d.org/)**, **[dxbc-spirv](https://github.com/doitsujin/dxbc-spirv)**, and **[Khronos SPIRV-Headers](https://github.com/KhronosGroup/SPIRV-Headers)** — permissive user-mode shader compiler libraries powering our Direct3D 11 shader pipeline.
- **[Microsoft ms-tpm-20-ref](https://github.com/microsoft/ms-tpm-20-ref)** and **[wolfSSL / wolfCrypt](https://github.com/wolfSSL/wolfssl)** — powering the bare-metal EL3 Firmware TPM 2.0 implementation.

### Is this open source? Are there licensing, copyright, or trademark issues?

Yes, RasPutWin is open source and built with strict attention to license compatibility and clean-room boundaries:

- **Clean-Room First-Party Code:** All first-party Windows kernel-mode drivers under [drivers/](../drivers), UEFI/EL3 platform glue under [firmware/](../firmware), and host/target utilities under [tools/](../tools) are clean-room implementations licensed under [BSD-2-Clause-Patent](../LICENSE). The first-party user-mode Direct3D 11 and V3D 7.1 graphics libraries under [umd/](../umd) are licensed under MIT. Zero GPLv2 or LGPL code is linked into any Windows kernel-mode or user-mode driver.
- **Third-Party Components:** Every third-party open-source dependency and redistributable firmware blob is documented with full license texts and pinned upstream revisions in [THIRD_PARTY_NOTICES.md](../THIRD_PARTY_NOTICES.md) and [umd/THIRD_PARTY_NOTICES.md](../umd/THIRD_PARTY_NOTICES.md). The standalone EL3 Secure Monitor BL31 embedded in RPI_EFI.fd links [wolfCrypt](https://github.com/wolfSSL/wolfssl) under GPL-3.0-or-later, and 100% of its Complete Corresponding Source is included directly in the repository under [firmware/](../firmware). Onboard Cypress/Infineon CYW43455 Wi-Fi and Bluetooth firmware blobs are redistributed under Infineon/Cypress's LICENCE.cypress.
- **Windows 11 Is Never Redistributed:** You either supply your own official [Microsoft Windows 11 ARM64 ISO](https://www.microsoft.com/software-download/windows11), or the installer builder downloads Retail GA Windows 11 files directly from Microsoft servers onto your PC.
- **Trademarks:** Raspberry Pi is a trademark of Raspberry Pi Ltd. Windows, DirectX, and BitLocker are trademarks of Microsoft Corporation. Broadcom and VideoCore are trademarks of Broadcom Inc. RasPutWin is an independent community project and is not affiliated with, sponsored by, or endorsed by Raspberry Pi Ltd, Microsoft, or Broadcom.
- **Questions or Concerns?** If you believe there is any licensing, attribution, copyright, or trademark issue anywhere in this repository, please open an issue in the [Issue Tracker](https://github.com/jay0lee/rasputwin/issues) or email Jay directly at [jay0lee@gmail.com](mailto:jay0lee@gmail.com) and it will be addressed promptly.

### How is RasPutWin different from older Windows-on-Pi guides?

RasPutWin aims for a standard Windows 11 installation experience, just like installing from an official Microsoft ISO on a regular PC:

- Targets the latest stable Retail GA Windows 11 ARM64 26H2 release, build 26300 — never Insider, Dev, or Canary builds.
- Uses unmodified Microsoft Windows Setup and interactive OOBE, letting you choose your edition, partitions, account, and privacy settings.
- Boots with zero unknown devices in Device Manager, including hardware-accelerated WDDM 2.7 Direct3D 11 graphics, 4Kp60 8-bit/10-bit HEVC hardware video decode (`D3D11VA` + inbox Media Foundation MFT + `HVS6 MPO3`), dual micro-HDMI display and dual-HDMI audio, native PCIe NVMe storage, Gigabit Ethernet, Wi-Fi and Bluetooth, autonomous PWM fan control, 40-pin GPIO/I2C/SPI/UART via Windows.Devices APIs, and native EL3 Firmware TPM 2.0.
- Uses onboard SPI EEPROM NVRAM from bootloader 2026-12-02 or newer with zero irreversible OTP fuse writes.

---

## Hardware & Compatibility

### Can you make RasPutWin run on a Raspberry Pi 4 or older?

**No — Raspberry Pi 5 or newer is a hard requirement.**

1. **CPU Architecture Requirement:** Starting with Windows 11 24H2 and 26H2, Microsoft requires ARMv8.1-A instructions — specifically [Arm Large System Extensions atomics](https://developer.arm.com/documentation/learn-the-architecture/understanding-the-armv8-x-and-armv9-x-extensions/latest/large-system-extensions) — as reflected in [Microsoft's Windows 11 24H2 supported ARM processor list](https://learn.microsoft.com/en-us/windows-hardware/design/minimum/supported/windows-11-24h2-supported-qualcomm-processors) and [reported for first-generation ARMv8.0 Windows on ARM devices](https://www.osnews.com/story/139585/first-generation-windows-on-arm-pcs-will-not-be-able-to-run-windows-11-24h2/). The Raspberry Pi 4 uses the [Arm Cortex-A72](https://www.arm.com/products/silicon-ip-cpu/cortex-a/cortex-a72), which implements ARMv8.0-A without LSE, so modern Retail Windows 11 will not boot on a Pi 4.
2. **Performance & I/O:** Even setting the instruction-set requirement aside, the Pi 4 lacks PCIe NVMe and has significantly slower CPU and graphics performance, making Windows 11 unusably slow.

### What hardware should I use?

For the best experience, use:

- **Board:** Raspberry Pi 5 with 8 GB or 16 GB of RAM strongly recommended. The 4 GB model *should* boot and run, but it has not been tested yet — please share your results in [GitHub Discussions](https://github.com/jay0lee/rasputwin/discussions) or report bugs in the [Issue Tracker](https://github.com/jay0lee/rasputwin/issues) if you try it. Modern Windows 11 and web browsers benefit heavily from 8 GB or more.
- **Cooling:** An active cooling fan, such as the official Raspberry Pi 5 Active Cooler or a case with a 4-pin JST PWM fan. Our fan driver automatically runs a closed-loop thermal fan curve directly from the SoC temperature sensor.
- **Storage:** An M.2 NVMe SSD on an M.2 HAT+. An external USB 3.2 SSD also works if you don't have an M.2 HAT+, though NVMe is cleaner and faster.
- **Power Supply:** The official Raspberry Pi 27W 5V/5A USB-C PD power supply. Phone chargers and weaker 5V/3A supplies frequently cause brownouts or NVMe and USB instability under load.
- **Installer Stick:** A separate 16 GB to 128 GB USB 3.x flash drive to build the Windows 11 installer. All contents on this drive will be erased.
- **Display & Input:** A micro-HDMI cable connected to HDMI0 — the port closest to the USB-C power connector — plus a USB keyboard and mouse. Dual monitors across HDMI0 and HDMI1 are also supported.

If you are shopping for a Raspberry Pi 5 kit, NVMe HAT, or SSD, consider buying through the links on the **[Sponsor page](SPONSOR.md)** to help support RasPutWin development at no extra cost.

### What about Raspberry Pi 500 or Compute Module 5?

RasPutWin is developed and tested on the Raspberry Pi 5 Model B. While the Raspberry Pi 500 and Compute Module 5 share the same BCM2712 SoC and some board-detection groundwork exists, they have not been formally verified yet and have hardware differences — for example, CM5 carrier boards use the BCM2712 on-die GENET Gigabit MAC rather than the RP1 Ethernet controller and may use onboard eMMC. Treat Pi 500 and CM5 as experimental and unsupported for now.

### Can I install Windows 11 onto a microSD card?

**Not recommended.** Windows 11 generates heavy random 4K read and write traffic from OS paging, Windows Update, Defender, and NTFS journaling. That makes microSD cards and USB thumb drives painfully slow and wears them out rapidly. Use an M.2 NVMe SSD or an external USB 3.2 SSD as your Windows drive.

If you still want to install onto a microSD card or USB flash drive for temporary testing, an optional manual-load storage filter driver is included on the installer stick — expand **Not recommended: Install to a USB flash drive or microSD card** under Step 3 of the [Installation & Setup Guide](INSTALL_GUIDE.md#4-step-3--install-windows-11-on-raspberry-pi-5). Otherwise, you only need a spare microSD card briefly during Step 1 to update the Pi 5's bootloader EEPROM with [Raspberry Pi Imager](https://www.raspberrypi.com/software/).

### Does RasPutWin burn OTP fuses or permanently modify my Raspberry Pi 5?

**No.** RasPutWin stores UEFI NVRAM variables and fTPM 2.0 state inside the Pi 5's rewritable onboard SPI flash EEPROM. No one-time-programmable fuses are ever touched, and you can switch back to Raspberry Pi OS — or dual-boot it — at any time without leaving permanent changes on the board.

### Can I enable PCIe Gen 3 or adjust CPU clocks?

Yes. Open **RasPutWin Config** from the Desktop or Start Menu:

- **PCIe Link Speed:** Defaults to Gen 2 at 5.0 GT/s, which is Raspberry Pi's officially rated spec. You can switch to Gen 3 at 8.0 GT/s for higher NVMe throughput if your M.2 HAT+ and SSD are stable at Gen 3.
- **CPU Clocks:** By default, ACPI CPPC dynamically scales CPU frequency between 600 MHz and 2400 MHz under Windows power management. RasPutWin Config also provides clock presets if you have adequate active cooling and a 27W power supply.

---

## Installation & Setup

### Where do I download RasPutWin, and how are releases versioned?

Download **`RasPutWin-Installer-Kit-<version>.zip`** from **[GitHub Releases](https://github.com/jay0lee/RasPutWin/releases/latest)**.

RasPutWin releases use UTC datetime tags in `vYYYY.MM.DD-HHMM` format — for example, `v2026.12.27-1853` — so it is immediately clear when a bundle was built, while individual Windows `.inf` driver versions increment independently.

### Why do I need a Windows PC to build the USB installer?

Building the bootable installer uses Windows' built-in DISM, DiskPart, PowerShell 5.1, and `curl.exe` tools to assemble `boot.wim` and `install.wim`, offline-inject the RasPutWin ARM64 driver stack into both WinPE and the target Windows 11 image, and create a dual-partition removable USB flash drive (`RPI5_BOOT` FAT32 + `WIN11_SETUP` NTFS). You do not need Visual Studio, the WDK, or third-party package managers like Chocolatey.

- **Minimum supported OS:** **64-bit Windows 10, version 22H2 (Build 19045) or newer**, or **Windows 11** (x64 or ARM64). Windows 11 is recommended, especially if you pass `-IncludeUpdates` to slipstream cumulative updates offline.
- **Will Windows 7 or Windows 8/8.1 work?** **No.** Windows 7, Windows 8/8.1, 32-bit Windows, and early Windows 10 builds (`< 1803`) are not supported — the builder requires 64-bit Windows (for `aria2c`), native multi-partition removable USB support (added in Windows 10 `1703`), inbox `C:\Windows\System32\curl.exe` (added in Windows 10 `1803`), PowerShell 5.1 Storage/PKI/DISM/Archive cmdlets, and modern DISM + TLS 1.2+ support.

Once the USB flash drive is created, everything else happens directly on the Raspberry Pi 5 just like installing Windows on a regular PC.

### Do I need to download a Windows 11 ISO separately?

No, it is optional:

- **Automatic (fast base build, ~15–25 min):** Running [build_rasputwin_media.ps1](../tools/windows/build_rasputwin_media.ps1) with no ISO argument downloads the core Retail GA Windows 11 ARM64 base packages (~2.6 GB) and skips offline cumulative-update integration so the USB stick builds quickly, at the tradeoff of needing multiple **Windows Updates** after first boot (which also takes time on the Pi 5). Pass `-IncludeUpdates` if you prefer to slipstream cumulative updates offline into the USB installer instead (expect **a couple of hours or more** depending on your PC and USB drive speed).
- **Bring Your Own ISO:** If you already downloaded an official Retail Windows 11 26H2 ARM64 ISO from [Microsoft's Windows 11 download page](https://www.microsoft.com/software-download/windows11), pass `-IsoPath C:\path\to\Win11_26H2_Arm64.iso` for the fastest way to get an already-updated image without UUP conversion.

### Why is a Pi 5 bootloader EEPROM dated 2026-12-02 or newer required?

Newer Raspberry Pi 5 bootloader EEPROMs expose the SPI flash layout and boot behavior needed for RasPutWin's persistent UEFI NVRAM and EL3 fTPM 2.0 storage without touching OTP fuses.

Updating takes about 30 seconds using [Raspberry Pi Imager](https://www.raspberrypi.com/software/) under **Misc utility images -> Bootloader (Pi 5 family) -> NVMe/USB Boot**. If your EEPROM is older than 2026-12-02, the WinPE installer detects it and stops safely before modifying any disks.

### Can I dual-boot Windows 11 and Raspberry Pi OS?

Yes. You have two clean options:

1. **Separate Drives — Easiest:** Keep Raspberry Pi OS on a microSD card or a second USB drive, and install Windows 11 onto your NVMe SSD.
2. **Same NVMe Drive:** During Windows Setup, leave unallocated space or create a dedicated partition for Windows so you can install Raspberry Pi OS alongside it without overwriting the whole disk. See our [Single-Drive Dual-Boot Guide](DUAL_BOOT_GUIDE.md) for step-by-step instructions on copying Raspberry Pi OS into a separate partition instead of flashing the entire NVMe drive.

Press **F12** at the UEFI splash screen for a one-time boot menu, or adjust the default boot order inside **RasPutWin Config**.

### Do I need a Windows 11 license or product key?

**Yes.** RasPutWin installs genuine, unmodified Retail GA Windows 11 and does not include, crack, or bypass Windows activation. Just like installing Windows on a custom-built PC, you can click *"I don't have a product key"* during Setup to install and test first, then activate later with a legitimate Windows 11 Home or Pro retail key or a Microsoft Account digital license.

---

## Everyday Use & Standard Windows Maintenance

### Why does the corner say Test Mode and Build 26100.ge_release? Can I turn Test Mode off?

1. **Why Test Mode is on:** Windows 11 ARM64 requires every kernel-mode driver to be either Microsoft WHQL-signed or loaded with Windows Test Signing enabled, trusting the included RasPutWin Kernel Driver Signing CA.
2. **Why it says 26100.ge_release:** Windows 11 24H2, 25H2, and 26H2 all share Microsoft's Germanium base kernel servicing branch at build 26100. Press **Win + R** and run `winver` to see the full retail OS version: Version 26H2, OS Build 26300.

> [!CAUTION]
> **NEVER disable Test Signing in Windows Boot Configuration Data!**
> Turning off Test Signing prevents Windows Boot Manager from loading the RasPutWin NVMe and RP1 bus drivers, leaving Windows unbootable with error 0xC0000428 or INACCESSIBLE_BOOT_DEVICE until you boot WinPE and re-enable Test Signing.

**Can I hide the Test Mode watermark without disabling Test Signing?**
Windows hardcodes the Test Mode corner watermark whenever Test Signing is active, so there is no built-in Windows command or registry setting that hides it while keeping Test Signing on. If you only want to suppress the cosmetic text for screenshots or presentations while keeping Test Signing active, you can use a UI-only resource patcher such as [Universal Watermark Disabler](https://winaero.com/download-universal-watermark-disabler/) — see the [Installation & Setup Guide](INSTALL_GUIDE.md#optional-how-can-i-hide-the-cosmetic-test-mode-corner-watermark) for precautions and how to confirm Test Signing is still enabled with `bcdedit /enum "{current}" | findstr /i testsigning` before rebooting.

### Can I install Windows Updates normally?

**Yes.** Standard monthly Windows Cumulative Updates, Microsoft Defender security intelligence updates, .NET updates, and Microsoft Store app updates work normally via Windows Update.

A few normal maintenance notes to keep in mind:

- **Major annual feature upgrades:** In-place OS upgrades can sometimes replace BCD boot settings or require updated RasPutWin drivers. Always back up important data before running a major Windows feature upgrade, and verify `bcdedit /enum "{current}"` still shows `testsigning Yes`.
- **Watermark disablers:** If you used a UI-only tool to hide the Test Mode text, monthly Windows updates replace system resource files and will restore the watermark until re-applied.
- **Skip third-party driver updater tools:** Generic driver-booster utilities do not understand Raspberry Pi 5 hardware and can break custom RasPutWin drivers.

### How do I update RasPutWin drivers and firmware later?

When a new **`RasPutWin-Installer-Kit-<version>.zip`** release is published on [GitHub Releases](https://github.com/jay0lee/RasPutWin/releases/latest), extract it on your Raspberry Pi 5:

- **Drivers:** Install updated signed driver packages from an Administrator Terminal with:
  ```powershell
  pnputil /add-driver <extracted-kit>\ga_bundle\drivers_os\*.inf /subdirs /install
  ```
  Boot-critical drivers such as the NVMe and RP1 bus drivers apply on the next reboot.
- **UEFI Firmware:** Copy `<extracted-kit>\ga_bundle\uefi\RPI_EFI.fd` — and any updated `config.txt` or device tree files noted in the release notes — onto the FAT32 EFI System Partition.
- **Verify:** Run `C:\Windows\RasPutWin\rasputwin_diag.exe` as Administrator after rebooting to confirm all 18 hardware subsystems pass.

### Does BitLocker work with the Firmware TPM 2.0?

It should, but it has not been extensively tested and is not considered very secure. Our EL3 firmware exposes a native Windows 11 TPM 2.0 device that satisfies Windows 11 Setup and BitLocker checks without registry bypasses, but because its state lives in the Pi 5's rewritable onboard SPI flash without hardware-fused root-of-trust keys, it does not offer the physical tamper resistance of a discrete hardware TPM.

> [!IMPORTANT]
> If you enable BitLocker or Device Encryption:
> 1. **Always save your 48-digit BitLocker recovery key** somewhere off the Pi, such as your Microsoft account or a printed copy.
> 2. **Suspend BitLocker before updating RPI_EFI.fd or reflashing the Pi 5 SPI bootloader EEPROM.** Updating firmware changes PCR measurements, and resetting the SPI EEPROM can clear fTPM NVRAM state — either of which will prompt for your BitLocker recovery key if BitLocker was not suspended first.

### Will x86 and x64 Windows applications and games run on Raspberry Pi 5?

**Most standard user-mode x86 and x64 apps work out of the box** thanks to Microsoft's built-in Prism emulator in Windows 11 ARM64. Native ARM64 apps — such as Microsoft Edge, VS Code, Office, Python, PowerShell, and 7-Zip — run at full native speed.

**What won't work:** x86 and x64 kernel-mode drivers cannot load on ARM64 Windows. That rules out kernel-level game anti-cheat like Vanguard or x64 Easy Anti-Cheat and BattlEye, legacy x86/x64 printer or scanner drivers, and VPN clients that rely on x64 TAP or Wintun drivers. Use ARM64-native VPN clients such as WireGuard or OpenVPN instead.

### What is real-world performance like?

With an NVMe SSD, 8 GB or more of RAM, and active cooling, Windows 11 on Raspberry Pi 5 feels surprisingly responsive for an SBC:

- **Smooth 60 fps desktop** with hardware-accelerated DWM, Mica and Acrylic transparency, and dual micro-HDMI displays.
- **Hardware-accelerated browsing & 4Kp60 HEVC video** in Microsoft Edge, Google Chrome, VLC, inbox Windows *Media Player*, and `mpv` with Canvas, Compositing, WebGL2, WebGPU, `D3D11VA` (`Feature Level 11_0`) 4Kp60 8-bit/10-bit HEVC decode, and zero-copy `HVS6 MPO3` overlays.
- **Fast storage and networking** via native PCIe NVMe, Gigabit Ethernet, and 802.11ac Wi-Fi.
- **Hardware tinkering** via native Windows 11 WinRT GPIO, I2C, and SPI APIs plus COM3 through COM7 UARTs on the 40-pin header.

See real captures and 60 fps HDMI GIFs in the **[Image Showcase](SHOWCASE.md)**, or dive into full head-to-head numbers in **[Performance Benchmarks](BENCHMARKS.md)**.

Keep expectations realistic: it is still a quad-core 2.4 GHz ARM Cortex-A76 SBC with a mobile-class VideoCore VII GPU. It is great for web browsing, office productivity, remote desktop or thin-client use, light development, GPIO projects, and light or retro Direct3D 11 titles — not modern AAA PC gaming or heavy 4K video editing.

### Why does netsh wlan show networks ask for Location permission?

Starting in Windows 11 24H2 and 26H2, Microsoft restricts command-line and API Wi-Fi BSSID queries such as `netsh wlan show networks` unless **Settings -> Privacy & security -> Location -> Location services** is turned **On**. Connecting to Wi-Fi through the Windows 11 taskbar Quick Settings flyout with **Win + A** works regardless of your Location setting.

---

## What Isn't Supported

### What hardware features are not supported?

Every populated motherboard peripheral is cleanly handled in Device Manager with zero unknown devices, but the following Raspberry Pi 5 interfaces do not currently have Windows drivers:

- **MIPI CSI-2 cameras and the PiSP ISP backend** — use USB UVC webcams instead.
- **MIPI DSI displays** such as the Raspberry Pi Touch Display — use micro-HDMI on HDMI0 or HDMI1 instead.
- **Composite VEC and Parallel DPI video output.**
- **RP1 GPIO I2S and PWM-PDM audio** — use Dual-HDMI audio, USB audio DACs or headsets, or Bluetooth A2DP instead.
- **RP1 PIO Programmable I/O controller.**
- **USB-C OTG / gadget mode** — the USB-C port is reserved for power.

### What graphics and media APIs are supported, and what is still planned?

- **Supported today:**
  - Native hardware-accelerated Direct3D 11 at Feature Level 11_0 (Shader Model 5.0) via our WDDM 2.7 display driver stack, including 4× MSAA, 8-MRT, compute shaders, UAVs, indirect draw/dispatch, 60 fps desktop compositing, Direct2D/XAML, and Edge/Chrome WebGL, WebGL2, and WebGPU.
  - Hardware 4Kp60 8-bit (`Main`) and 10-bit (`Main 10`) HEVC / H.265 video decoding (`Node 1` `BRCM2716` via `D3D11VA` and our driver-bundled `dirid 13` Hardware Media Foundation Transform `vc7hevcmft.dll`), `Node 0` `ID3D11VideoContext::VideoProcessorBlt` (`BT.601`/`BT.709`/`BT.2020`), and zero-copy `HVS6` Multi-Plane Overlays (`MPO3` across `NV12`, `P010`, and `SAND128`) — enabling smooth `< 6%` CPU 4Kp60 HEVC playback out of the box in inbox Windows *Media Player*, plus automatic `D3D11VA` hardware HEVC decode in Google Chrome, VLC (`3.0.24+` ARM64), and `mpv` without purchasing Store codec extensions *(Microsoft Edge requires Microsoft's Store `HEVC Video Extensions` for HTML5 H.265 demuxing)*.
  - Dual micro-HDMI on HDMI0 and HDMI1 with independent EDID, display rotation at 0°/90°/180°/270°, hot-plug detection, and Dual-HDMI WaveRT audio.
- **Not yet supported — planned milestones:**
  - **Non-HEVC video codecs (H.264, VP9, AV1)** — Raspberry Pi 5 (`BCM2712`) silicon only includes a dedicated hardware decode engine for HEVC (`BRCM2716`); H.264, VP9, and AV1 use CPU decoding with hardware Direct3D 11 / `HVS6 MPO3` presentation.
  - **Native Khronos Vulkan 1.3** via [Mesa](https://www.mesa3d.org/) v3dv is planned for Milestone M4.
  - **Native Direct3D 12 and OpenGL ICDs** are not currently shipped. Compatible apps may fall back to Microsoft WARP or the Microsoft Store *OpenCL, OpenGL, and Vulkan Compatibility Pack* where applicable.

### Does Sleep or Standby work?

No. Raspberry Pi 5 hardware does not implement PC-style ACPI S3 Sleep or S0ix Modern Standby low-power suspend states.

Display turn-off via DPMS works cleanly — monitors power down on idle and wake cleanly without hanging the GPU. When you are done using the Pi, use **Shut down** or **Restart**.

### Can I enable UEFI Secure Boot?

**Not while running RasPutWin's custom-signed drivers.** Although the UEFI firmware includes Secure Boot infrastructure, Windows enforces that Test Signing cannot be used while Secure Boot is enabled. Because RasPutWin's kernel drivers are signed by the project's CA rather than Microsoft WHQL, Secure Boot must remain disabled so Windows 11 can load the storage, bus, and graphics drivers at boot.

---

## Getting Help, Reporting Bugs & Contributing

### I have a question or can't figure out how to get something working — where do I go?

Start with the [Installation & Setup Guide](INSTALL_GUIDE.md) and this FAQ. If you are still stuck on installation, boot, dual-booting, or hardware setup — or just have a general question — post in **[GitHub Discussions](https://github.com/jay0lee/rasputwin/discussions)** rather than opening an issue. Include your Pi 5 RAM size, power supply, and NVMe HAT or USB SSD model so others can help quickly.

### I found a bug or want to request a feature — how do I report it?

Use the structured forms in the **[Issue Tracker](https://github.com/jay0lee/rasputwin/issues/new/choose)**:

- **Reproducible driver, firmware, or installer bugs (`Bug Report`):**
  1. Open **Terminal (Admin)** or **PowerShell (Admin)** and run the built-in 18-subsystem diagnostic tool:
     ```powershell
     C:\Windows\RasPutWin\rasputwin_diag.exe
     ```
  2. Open **RasPutWin Config** to check your board revision, RAM size, bootloader EEPROM date, live SoC temperature, and power-supply health.
  3. Check **Device Manager** for warnings and **Event Viewer -> Windows Logs -> System** for errors.
  4. Submit a **[Bug Report](https://github.com/jay0lee/rasputwin/issues/new?template=01-bug-report.yml)** with your RasPutWin release tag, Pi 5 RAM variant, power supply, SSD/HAT model, bootloader EEPROM date, `winver` build, steps to reproduce, and `rasputwin_diag.exe` output.
- **Feature requests (`Feature Request`):** Check the planned milestones above first, then file a **[Feature Request](https://github.com/jay0lee/rasputwin/issues/new?template=02-feature-request.yml)** describing the hardware or use case.
- **Broken links or guide fixes (`Documentation Issue`):** File a **[Documentation Issue](https://github.com/jay0lee/rasputwin/issues/new?template=03-documentation.yml)** noting the page and section.

### How can I help or contribute to RasPutWin?

Contributions of all kinds are welcome:

- **Test hardware and share reports:** Try RasPutWin across different NVMe HATs, SSDs, monitors, 40-pin GPIO/I2C/SPI/UART devices, or untested boards such as the 4 GB Pi 5, Pi 500, and Compute Module 5, and share your findings in **[GitHub Discussions](https://github.com/jay0lee/rasputwin/discussions)**.
- **Help others and improve documentation:** Answer setup questions in Discussions or submit pull requests improving guides under [docs/](../docs).
- **Contribute driver, firmware, or tool code:** Check the **[Developer & Build Guide](DEVELOPMENT.md)** for the repository layout, native ARM64 build steps, and automated test suites. For large changes, open a thread in Discussions or an issue first to align on design. All first-party code must be clean-room original work compatible with [BSD-2-Clause-Patent](../LICENSE) — or MIT under [umd/](../umd) — with zero GPLv2 or LGPL code in any Windows driver.
- **Sponsor the project:** Help fund ongoing development and test hardware through the **[Sponsor page](SPONSOR.md)**.

### How can I sponsor or financially support the project?

See **[Sponsor RasPutWin](SPONSOR.md)** for links to [GitHub Sponsors](https://github.com/sponsors/jay0lee?frequency=one-time&sponsor=jay0lee), [Ko-fi](https://ko-fi.com/jay0lee), and optional Amazon Associates links for Raspberry Pi 5 hardware that support the project at no extra cost.
