# RasPutWin in Action — Hero Screenshots & GIF Videos

*Genuine Retail Windows 11 ARM64 (`26H2`, `OS Build 26300.10253`) on Raspberry Pi 5 — hardware-accelerated Direct3D 11 graphics, Gigabit networking, PCIe NVMe storage, and zero unknown devices.*

[![0 Unknown Devices](https://img.shields.io/badge/Device%20Manager-0%20Unknown%20Devices-2ea043?style=flat-square)](#4-complete-native-pi-5-driver-stack-zero-unknown-devices)
[![60 fps D3D11 GPU](https://img.shields.io/badge/VideoCore%20VII-WDDM%202.7%20%7C%2060%20fps%20D3D11-0969da?style=flat-square)](#1-hardware-accelerated-3d-graphics--60-fps-desktop)
[![PCIe NVMe + GbE/Wi-Fi](https://img.shields.io/badge/I%2FO-PCIe%20NVMe%20%2B%201GbE%20%2B%20Wi--Fi%205-8250df?style=flat-square)](#3-fast-networking--pcie-nvme-storage)
[![Native EL3 fTPM 2.0](https://img.shields.io/badge/Security-Native%20EL3%20fTPM%202.0%20%7C%200%20OTP%20Fuses-bf8700?style=flat-square)](#4-complete-native-pi-5-driver-stack-zero-unknown-devices)

![RasPutWin Hero Desktop — Retail Windows 11 26H2 ARM64 running on Raspberry Pi 5](assets/showcase/hero-desktop-overview.png)
*Retail GA **Windows 11 Pro `Version 26H2` (`OS Build 26300.10253`)** running natively on Raspberry Pi 5 (`BCM2712C1` @ `2.40 GHz`, `8.0 GB` RAM, `VideoCore VII`), with stock Google Chrome rendering the 1,000-fish WebGL Aquarium at `~60 fps` alongside Task Manager and `winver`.*

🏠 **[Overview (`README.md`)](../README.md)** · 📖 **[Installation & Setup Guide](INSTALL_GUIDE.md)** · 📊 **[Performance Benchmarks vs. Raspberry Pi OS](BENCHMARKS.md)** · 🔀 **[Dual-Boot Guide](DUAL_BOOT_GUIDE.md)** · ❓ **[FAQ](FAQ.md)**

---

## 1. Hardware-Accelerated 3D Graphics & 60 fps Desktop

RasPutWin ships a clean-room **WDDM 2.7 Direct3D 11** driver stack (`vc7km.sys` + `vc7umd11.dll`) driving the Pi 5's `VideoCore VII` (`V3D 7.1.6` @ up to `960 MHz` dynamic boost) and `HVS6` display pipeline — delivering locked `60.00 fps` desktop compositing and hardware-accelerated browser WebGL, WebGL2, and WebGPU out of the box with zero browser flags.

![60 fps WebGL 1,000-Fish Aquarium in stock Chrome on Raspberry Pi 5 VideoCore VII](assets/showcase/gif-webgl-aquarium-60fps.gif)
*Zero-overhead external HDMI capture: official Khronos **WebGL Aquarium (1,000 Fish)** running locked at **`60 FPS`** in stock Google Chrome on Raspberry Pi 5 — rendered on real `VideoCore VII` silicon via ANGLE Direct3D 11 (up to `1.68×` faster than Raspberry Pi OS at 20,000 fish).*

| Real-Time 3D PBR Reflections (`Three.js` @ `60 FPS`) | 60 fps Desktop Fluidity & Mica Compositing |
| :---: | :---: |
| ![Three.js Ferrari 458 PBR 3D car reflections running at 60 FPS on VideoCore VII](assets/showcase/gif-d3d11-3d-showcase.gif) | ![Smooth 60 fps Windows 11 Desktop dragging RasPutWin Config over Chrome](assets/showcase/gif-desktop-fluidity.gif) |
| *Interactive **Three.js PBR Ferrari 458** running at **`60 FPS`** with real-time clearcoat reflections, dynamic shadows, and orbit camera via `vc7umd11.dll` (`D3D11 Feature Level 10_1`).* | *Tear-free 60 fps `dwm.exe` window dragging, Fluent Mica UI (`RasPutWin Config` showing live SoC temp & dynamic `CPPC` clocks), and responsive Chrome browsing.* |

| Browser GPU Verification (`chrome://gpu`) | DirectX Diagnostic Tool (`dxdiag`) |
| :---: | :---: |
| ![chrome://gpu showing Hardware accelerated Canvas, Compositing, WebGL, and WebGPU](assets/showcase/gpu-browser-acceleration.png) | ![dxdiag Display tab showing VideoCore VII WDDM 2.7 Direct3D 11](assets/showcase/gpu-dxdiag.png) |
| *Stock **Chrome `159` ARM64** (`chrome://gpu`) confirming **Hardware accelerated** Canvas, Compositing, WebGL, and WebGPU on Windows `10.0.26300.10253`.* | *`dxdiag` reporting `Raspberry Pi 5 VideoCore VII Display & Graphics`, **`vc7umd11.dll` `0.3.8.3`**, **WDDM 2.7**, `Feature Levels 10_1`, and Direct3D Acceleration **Enabled** (`No problems found`).* |

---

## 2. Everyday Multimedia Desktop (Chrome & Modern Apps)

With `8 GB` or `16 GB` RAM, an M.2 NVMe SSD, and hardware-accelerated desktop compositing, Raspberry Pi 5 runs modern ARM64 applications — Google Chrome, Microsoft Edge, Visual Studio Code, Windows Terminal, Office/web apps — plus standard x86/x64 desktop software via Microsoft's built-in **Prism** emulator.

![Everyday Multimedia Desktop — Chrome YouTube 4K60, VS Code ARM64, and Windows Terminal on Raspberry Pi 5](assets/showcase/desktop-multimedia-chrome.png)
*A real daily-driver Raspberry Pi 5 Windows 11 workspace: **Google Chrome** streaming YouTube alongside native **VS Code (ARM64)** editing `rasputwin_diag.c` and **Windows Terminal** confirming `0` non-OK devices.*

| Dual-HDMI WaveRT Audio (`vc7aud.sys`) | Dual Micro-HDMI Displays (`HDMI0` + `HDMI1`) |
| :---: | :---: |
| ![Windows 11 Sound Output flyout with VideoCore VII Dual-HDMI Audio endpoints](assets/showcase/audio-dual-hdmi-bluetooth.png) | ![Windows 11 Display Settings showing dual micro-HDMI displays extended](assets/showcase/display-dual-hdmi.png) |
| *Native **PortCls WaveRT Dual-HDMI Audio** (`vc7aud.sys`) exposing independent EDID-named endpoints (`RasPutWinHD` on `HDMI0` and `SONY TV` on `HDMI1`) right in the Windows 11 `Win + Ctrl + V` Sound Output flyout.* | *Independent dual micro-HDMI (`HDMI0` + `HDMI1`) extended side-by-side with native EDID modes, hot-plug detection, and hardware rotation (`0°/90°/180°/270°`).* |

---

## 3. Fast Networking & PCIe NVMe Storage

RasPutWin's custom StorPort NVMe, NetAdapterCx Gigabit Ethernet, and WifiCx wireless drivers deliver **`93% – 106%` of Official Raspberry Pi OS raw hardware throughput** ([full benchmark methodology & charts](BENCHMARKS.md)).

| RP1 Gigabit Ethernet Speed Test (`rp1eth.sys`) | Native Windows 11 Wi-Fi Network List (`brcmfmac.sys`) |
| :---: | :---: |
| ![Gigabit Ethernet OpenSpeedTest 958.6 Mbps and iperf3 937-947 Mbps on rp1eth.sys](assets/showcase/net-gigabit-speedtest.png) | ![Windows 11 Settings and Quick Settings Wi-Fi list showing live SSIDs](assets/showcase/net-wifi-list-flyout.png) |
| *Wire-speed **Gigabit Ethernet**: **`958.6 Mbps` Down (`1 ms` ping)** in Chrome `OpenSpeedTest` alongside **`937 Mbps` TX / `947 Mbps` RX** in 4-stream `iperf3` via hardware checksum + LSOv2/TSO offloads (`rp1eth 1.1.2.0`).* | *Onboard **`CYW43455` 802.11ac dual-band Wi-Fi** natively inside Windows 11 Settings and Quick Settings (`Win + A`) — supporting `WPA2-PSK`, `WPA3-SAE`, and encrypted `OWE` with zero USB dongles *(SSIDs redacted for privacy)*.* |

| Onboard Bluetooth 5.0 & Peripheral Stack | PCIe NVMe Storage (`CrystalDiskMark 9 ARM64`) |
| :---: | :---: |
| ![Windows 11 Bluetooth and devices panel with Bluetooth 5.0 radio On](assets/showcase/net-wifi-bt-live.png) | ![CrystalDiskMark 9.0.1 ARM64 running on Raspberry Pi 5 M.2 NVMe SSD](assets/showcase/storage-nvme-benchmark.png) |
| *Native **`BthCx` Bluetooth 5.0** (`bcm2712bth.sys` on `CYW43455`) active and discoverable alongside RP1 USB 3.0 HID and Dual-HDMI Audio devices.* | ***CrystalDiskMark 9.0.1 ARM64** on the stock **PCIe Gen 2 (`5.0 GT/s`)** link hitting **`400 MB/s` Read / `369 MB/s` Write** (`brcmnvme 1.6.0.0`); flip one switch in RasPutWin Config for **PCIe Gen 3** (`~836 MB/s`, `111.8k IOPS`).* |

---

## 4. Complete Native Pi 5 Driver Stack (Zero Unknown Devices)

Every populated `BCM2712` and `RP1` peripheral enumerates cleanly on first boot — including the autonomous PWM active thermal fan controller, 40-pin WinRT GPIO/I2C/SPI/UART header, and bare-metal EL3 Firmware TPM 2.0.

![Device Manager on Raspberry Pi 5 showing 0 unknown devices and every native RasPutWin driver](assets/showcase/drivers-device-manager.png)
***Zero unknown devices, zero yellow warning triangles:** `VideoCore VII Display & Graphics`, Dual-HDMI Audio (`RasPutWinHD` & `SONY TV`), `NVMe SAMSUNG` SSD, `RP1 Gigabit Ethernet`, `CYW43455 802.11ac Wi-Fi`, and `Bluetooth 5.0` cleanly enumerated.*

| Native Fluent GUI — RasPutWin Config (System) | 18-Subsystem Silicon Diagnostics (`rasputwin_diag.exe`) |
| :---: | :---: |
| ![RasPutWin Config System page showing Raspberry Pi 5, 2026-12-02 bootloader, 48.3 C, 2400 MHz, PSU Good](assets/showcase/app-rasputwin-config.png) | ![Windows Terminal running rasputwin_diag.exe with ALL DRIVERS PASS 0 failures](assets/showcase/diag-18-subsystems-pass.png) |
| ***RasPutWin Config** (`C:\Program Files\RasPutWin\rasputwin_config.exe`): live board identity, SPI bootloader date (`2026-12-02`), live SoC temperature (`48.3 °C`), CPU clock (`2400 MHz`), PSU health, and Activity LED control.* | ***`rasputwin_diag.exe`** verifying all **18 hardware subsystems** (`bcm2712mbox`, `rp1core`, `rp1pwm` active fan, 40-pin `rhproxy`, `vc7km`, `vc7aud`, `brcmnvme`, `rp1eth`, Wi-Fi/BT, `EL3 fTPM 2.0`) — **`ALL DRIVERS PASS (0 failures)`**.* |

| Native EL3 Firmware TPM 2.0 (`tpm.msc`) + `winver` | One-Click Hardware Controls (`RasPutWin Config`) |
| :---: | :---: |
| ![tpm.msc showing TPM ready for use Spec 2.0 alongside winver Windows 11 Version 26H2](assets/showcase/parity-ftpm-and-setup.png) | ![RasPutWin Config Interfaces page with PCIe Gen 2/Gen 3, 1.6 A USB, and Debug UART](assets/showcase/app-rasputwin-config-interfaces.png) |
| *Native **`ACPI\MSFT0101` TPM 2.0** (`Specification Version: 2.0`, *The TPM is ready for use*) running in ARMv8-A EL3 (`ftpm-el3`) backed by rewritable SPI EEPROM — **zero OTP fuses burned** — beside genuine Retail **`Windows 11 Version 26H2 (OS Build 26300.10253)`**.* | ***RasPutWin Config → Interfaces:** switch external M.2 PCIe speed between official **Gen 2 (`5.0 GT/s`)** and **Gen 3 (`8.0 GT/s`)**, enable full `1.6 A` USB port current, or toggle the 3-pin debug UART without editing config files manually.* |

---

## Ready to Install RasPutWin on Your Raspberry Pi 5?

You only need a **Raspberry Pi 5** (`8 GB+` recommended), an **M.2 NVMe SSD** (or USB 3.2 SSD), an **active cooler**, a **27W USB-C PSU**, and a spare **16 GB+ USB flash drive**:

1. **Update your Pi 5 Bootloader EEPROM (`>= 2026-12-02`)** in ~30 seconds with Raspberry Pi Imager (*zero OTP fuses touched*).
2. **Create the Windows 11 `26H2` USB Installer** on any Windows 10/11 PC with a single PowerShell command (`build_rasputwin_media.ps1`).
3. **Boot from USB & Install** onto your NVMe or USB SSD using standard Microsoft Windows 11 Setup.

👉 **[Start the Step-by-Step Installation Guide](INSTALL_GUIDE.md)** · **[Dual-Boot with Raspberry Pi OS](DUAL_BOOT_GUIDE.md)** · **[Read the FAQ](FAQ.md)**

---

<details>
<summary><strong>Test Hardware & Capture Specifications</strong></summary>

- **Board:** Raspberry Pi 5 Model B (`8 GB` LPDDR4X-4267, `BCM2712C1` @ `2.40 GHz` dynamic CPPC) with Official Active Cooler (`rp1pwm.sys`) and Official 27W USB-C PD PSU
- **Storage:** Samsung `MZALQ512HALU-000L2` `512 GB` M.2 NVMe SSD via M.2 HAT+ (`brcmnvme.sys 1.6.0.0`, PCIe Gen 2 default / Gen 3 toggleable)
- **Operating System:** Genuine Retail GA **Windows 11 Pro ARM64 `Version 26H2` (`OS Build 26300.10253`)**
- **Display & Capture:**
  - Static UI screenshots captured natively inside Windows 11 at `1920×1080` RGB (`125%` DPI scaling) for razor-sharp text.
  - Animated 60 fps motion GIFs captured externally on the `HDMI0` wire (`1280×720 @ 60 Hz`) via a `TC358743` HDMI-to-CSI hardware capture rig (`0%` CPU/GPU capture overhead on the Pi 5) and palette-optimized with 2-pass `ffmpeg`.
- **Watermark Note:** Windows `Test Mode` (`testsigning Yes`) is intentionally left visible for 100% unedited authenticity; see the [FAQ](FAQ.md#why-does-the-corner-say-test-mode-and-build-26100ge_release-can-i-turn-test-mode-off) for details.

</details>
