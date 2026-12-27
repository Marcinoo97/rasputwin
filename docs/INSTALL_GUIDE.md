# RasPutWin End-User Installation & Setup Guide

🏠 **[Overview](../README.md)** · 🖼️ **[Image Showcase](SHOWCASE.md)** · 📊 **[Performance Benchmarks](BENCHMARKS.md)** · 🔀 **[Dual-Boot Guide](DUAL_BOOT_GUIDE.md)** · ❓ **[FAQ](FAQ.md)** · 🛠️ **[Developer Guide](DEVELOPMENT.md)**

💖 **[Sponsor](https://github.com/sponsors/jay0lee?frequency=one-time&sponsor=jay0lee)** · ☕ **[Ko-fi](https://ko-fi.com/jay0lee)** · 🍓 **[Pi 5 16GB](https://www.amazon.com/RasTech-Raspberry-Pi-16GB-Readers/dp/B0DSP2FVY8?crid=3NII1O2ISZU1B&dib=eyJ2IjoiMSJ9.2HYV3HrA64NwuonC5PSqC0GSiecTK8rO2Rl5g4EO7UobDDGzFWO6Cxua6-WDH9oIvHRLWzAvuPOc22xjMSKwQyM2gHHFFsbjVWvgU82OXn2BPgf1xSsrNE4MKizJMksiVHNLdscVImfQatTAS2xQJwwaJLFPnKRjXqJAYujYcYZIYMPm_67c5AlTv1P1yFAjUpOrgEg4GbVTxkYoRjifcJkYPKaDgbllyAWFkJ7yUc53RVoN_sglNs2kgP3vWFc9_Pgf4NAoJR9bAX4myimUd9v7iIFnWYheZ2pBHAnen_g.g8xTVpa2omX9lBmG71PQQ8u1WL6SUJ9qaXp83M7cywc&dib_tag=se&keywords=raspberry+pi+5+16gb+kit&qid=1798401827&s=electronics&sprefix=raspberry+pi+5+16gb+kit%2Celectronics%2C122&sr=1-1&linkCode=ll2&tag=rasputwin-20&linkId=5a806601b4d7e3373a722f0a4aeb01a2&language=en_US&gaOptInStatus=true&ref_=as_li_ss_tl)** · 🔌 **[NVMe HAT](https://www.amazon.com/Geekworm-X1001-Key-M-Peripheral-Raspberry/dp/B0CPPGGDQT?crid=1H40VKUCBF1BP&dib=eyJ2IjoiMSJ9.jrm5BVV8ox0IQwDBQ8IM4ogI56Smrl3bqgHcznPYIunTZ_zNPQro_R3yzNdAEhnBZujDtQZABPD0ZMlR31rgiZ7CeQjEOEoIhgg_mi6dvxjZJrH1r3LXJ-ZdC7OEvfdEIXJD6bZySiXoZaUDYJlFfGM7atzT0k41nOEPI6zW8MiLEKhFcF6g0UjoCsDpe-sZkoQ7P87DKEK-7ljZeKXAc7fwwBXyVOwcEqaX2OOLGzINQM9EdS5tT1HGzB_hBB5cm-_hy4MsJMv5eOczBkWI_1sDtCeIJtx-1k9DoStRvh8.P5qk-cMY9dXosTK_2j48NMHGu1O4_blmOxI4Cycnwiw&dib_tag=se&keywords=raspberry+pi+nvme+hat&qid=1798401899&s=electronics&sprefix=raspberry+pi+nvme+hat%2Celectronics%2C125&sr=1-1&linkCode=ll2&tag=rasputwin-20&linkId=fdb3a6e10201bf86d227e863321eb738&language=en_US&gaOptInStatus=true&ref_=as_li_ss_tl)** · 💾 **[1TB NVMe](https://www.amazon.com/Samsung-Collectors-Archivists-MZ-V9V1T0B-AM/dp/B0H1NH99GX?crid=3S75EYH1BOIZS&dib=eyJ2IjoiMSJ9.qh6mOaAOZYpLA6RrxzQ_IgXwxrSeB3idX_9L8A9oE-NQHfMNSbCci1oaefTG2mRhuMFx9ZlRPhVZfH2GqvVK61fYr_e7orLNvEvmhcirnEQbstKCw9xEwWxcANKELq32sXGk-I2-HO-kwgJZKINOBXfactfG1Z5oQZiE7Bnoc7D877j0EnJu-SHkSMbrpZEEf8Zv7zfB9Q-MqcUMEuQ_IcP86Th0IRmZpCGjPw2uQGfXxmd0WDIQrYUcbc7VgVv2A5DuI3i9aQcZlDQloqon8z2RoXbOndq5RCDfCDvCHhU.3LSM5ccEt7jeszU25WhqIMrWeY6ccMROBK2z8NceKeY&dib_tag=se&keywords=nvme%2Bssd%2B1tb&qid=1798401936&s=electronics&sprefix=nvme%2Bssd%2B1tb%2Celectronics%2C132&sr=1-3&th=1&linkCode=ll2&tag=rasputwin-20&linkId=cdf7d5091d051403950c823be1e8bcd1&language=en_US&gaOptInStatus=true&ref_=as_li_ss_tl)**

This guide walks through building a bootable **Retail GA Windows 11 ARM64 (`26H2`)** USB installer on a standard Windows PC and performing a clean bare-metal installation on **Raspberry Pi 5**.

---

## 1. Prerequisites

### Raspberry Pi 5 Hardware
- **Board:** Raspberry Pi 5 (`8 GB` or `16 GB` model strongly recommended; the `4 GB` model should boot and run, though it has not been tested yet — see the [FAQ](FAQ.md#what-hardware-should-i-use)).
- **Power Supply:** Official Raspberry Pi **27W USB-C PD** (5V / 5A) power supply recommended, especially when powering an M.2 NVMe SSD and USB peripherals.
- **Active Cooler / Fan:** Active Cooler or case fan connected to the 4-pin JST fan header (`rp1pwm.sys` automatically manages fan speed via hardware thermal sensors).
- **Target OS Drive:**
  - **Recommended:** M.2 2230/2242/2280 **NVMe SSD** on an M.2 HAT+ (`brcmnvme.sys` supports PCIe Gen 2 default and Gen 3 via **RasPutWin Config**), *or*
  - **Supported:** External USB 3.2 SSD (`AllowExternalUSBDeployment` is enabled in Setup).
- **USB Installer Flash Drive:** A separate **16 GB – 128 GB** USB 3.x flash drive (all contents on this USB stick will be erased when creating the installer).
- **Display & Input:** Micro-HDMI to HDMI cable (connected to `HDMI0`, closest to the USB-C power port) + USB keyboard and mouse.

### Windows Build PC (to create the USB stick)
- Any **Windows 10 or Windows 11** PC (x64 or ARM64) with Administrator rights, an Internet connection, and **~25 GB of free disk space**.

---

## 2. Step 1 — Update Raspberry Pi 5 Bootloader EEPROM (`>= 2026-12-02`)

RasPutWin stores UEFI NVRAM variables and firmware TPM 2.0 state safely inside the Pi 5's onboard SPI flash EEPROM (`>= 2026-12-02`) without burning any one-time-programmable (OTP) fuses.

1. On any computer, open **Raspberry Pi Imager**:
   - **Choose Device:** `Raspberry Pi 5`
   - **Choose OS:** `Misc utility images` -> `Bootloader (Pi 5 family)` -> **`NVMe/USB Boot`**
   - Write to a spare microSD card.
2. Insert that microSD card into your powered-off Raspberry Pi 5 and connect power.
3. Wait **10–20 seconds** until the HDMI screen turns **solid green** (and the green activity LED blinks rapidly and steadily).
4. Disconnect power and remove the microSD card.

*(Alternative if you currently run Raspberry Pi OS `trixie` / `bookworm` on the Pi 5: run `sudo rpi-eeprom-update -a && sudo reboot` and verify `vcgencmd bootloader_version` shows `2026/12/02` or newer.)*

> [!NOTE]
> If your EEPROM is older than `2026-12-02`, the RasPutWin installer will stop safely before Windows Setup and display the detected EEPROM date with instructions to update.

---

## 3. Step 2 — Build the Windows 11 `26H2` USB Installer

### Option A: End-User Build (From GitHub Releases)
1. Download **`RasPutWin-Installer-Kit-<version>.zip`** from [GitHub Releases](https://github.com/jay0lee/RasPutWin/releases) and extract it on your Windows PC (for example, `C:\RasPutWin-Kit`), **or** clone this repository and place **`RasPutWin-Bundle-ARM64.zip`** in `tools\windows\` (or pass `-BundleZip C:\path\to\RasPutWin-Bundle-ARM64.zip`).
2. Plug in your **16 GB – 128 GB** target USB flash drive (disconnect any other non-system USB flash drives so the safety check selects your target drive unambiguously).
3. Open **Windows PowerShell as Administrator** (`Win + X` -> **Terminal (Admin)** or **PowerShell (Admin)**) and run:

```powershell
cd C:\RasPutWin-Kit
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\windows\build_rasputwin_media.ps1
```

*(Fastest option: if you already downloaded an official Retail **Windows 11 `26H2` ARM64 ISO** from `microsoft.com/software-download/windows11`, pass `-IsoPath C:\Users\You\Downloads\Win11_26H2_English_Arm64.iso` to seed directly from the local ISO offline and save ~20 minutes of UUP download/conversion time.)*

> [!TIP]
> Stock Windows 11 keeps PowerShell's system-wide `ExecutionPolicy` set to `Restricted` by default. Passing `-ExecutionPolicy Bypass` on the command line runs this script for the current session only without changing your PC's security settings.

5. When prompted, select which official Retail GA Windows 11 `26H2` ARM64 edition(s) to include:
   - `[1] Windows 11 Home` *(~6 min DISM driver servicing)*
   - `[2] Windows 11 Pro` *(~6 min DISM driver servicing)*
   - `[3] Windows 11 Home + Pro` *(~15 min DISM driver servicing — pick Home or Pro during Windows Setup)*
   - `[4] All Retail/Virtual Editions` *(~35 min DISM driver servicing — Home, Pro, Education, Enterprise, Pro for Workstations)*

The script will:
1. Resolve and download the latest stable Retail GA Windows 11 `26H2` (`26300.xxxx`) ARM64 UUP files directly from Microsoft servers and build clean `boot.wim` and `install.wim` images.
2. Offline-inject the RasPutWin ARM64 driver stack and `RPI_EFI.fd` firmware via `dism.exe`.
3. Partition and format your USB flash drive as a dual-partition UEFI installer (`RPI5_BOOT` FAT32 + `WIN11_SETUP` NTFS).

### Option B: Developer Build (Assembling `ga_bundle` from Local Driver/UEFI Builds)
If you compiled drivers and `RPI_EFI.fd` from source, run [sync_ga_bundle.ps1](../tools/windows/sync_ga_bundle.ps1) first to populate and hash-verify `C:\RasPutWin\ga_bundle` (and optionally emit `RasPutWin-Bundle-ARM64.zip`):

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\windows\sync_ga_bundle.ps1 -CreateZip
```

To re-flash a second USB stick offline from an already-staged `C:\RasPutWin\ga_work` directory without re-querying UUP Dump or re-mounting WIMs:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\windows\build_rasputwin_media.ps1 -UsbOnly
```

---

## 4. Step 3 — Install Windows 11 on Raspberry Pi 5

1. **Boot from USB:**
   - Insert the USB installer into one of the **blue USB 3.0 ports** on your Raspberry Pi 5.
   - Connect HDMI (`HDMI0`, and optionally a second display on `HDMI1`), keyboard/mouse, and Ethernet (optional — Wi-Fi is also supported during OOBE), then power on.
   - RasPutWin UEFI automatically prioritizes an attached RasPutWin USB installer on both USB 2.0 and blue RP1 USB 3.0 ports (you can also press **`F12`** at the `ESC (setup), F12 (boot menu), F1 (shell), ENTER (boot)` splash bar for a direct one-key PC Boot Menu).
   - When you see:
     ```text
     Press any key to boot from USB... 9s
     ```
     press **Space** or **Enter** to launch the Windows 11 installer. *(UEFI runs at full `2.40 GHz`, and WinPE keeps HDMI output awake throughout file copy.)*

2. **Standard Microsoft Windows 11 Setup:**
   - Choose your language/keyboard, accept the license terms, and pick your edition (if using multi-edition media).
   - Select your NVMe SSD (`Disk 0`) or external USB SSD:
     - For a completely clean install on a previously used drive, delete any existing partitions on that drive until it shows **Unallocated Space**, select the unallocated space (or click **Create Partition** to use only part of the drive — see the **[Single-Drive Dual-Boot Guide](DUAL_BOOT_GUIDE.md)** for sharing one NVMe SSD with Raspberry Pi OS), and click **Next**.
     - *Note:* Because `AllowExternalUSBDeployment` is enabled so you can install Windows onto an external USB 3.2 SSD, your USB installer flash drive also appears in the disk list labeled **`RPI5_BOOT`** (`1.5 GB`) and **`WIN11_SETUP`**. Leave those two installer partitions untouched and select your target NVMe (`Disk 0`) or target external SSD.
     - Windows Setup will create Microsoft's standard 4-partition GPT layout (`EFI` + `MSR` + `Windows` + `Recovery`), copy files, and automatically stage `RPI_EFI.fd` onto the target EFI System Partition before rebooting.

3. **Automatic First-Reboot Handoff:**
   - Leave the USB drive plugged in or remove it — if left plugged in, `RasPutWinUsbBoot.efi` will count down `10s` and **automatically hand boot off to your internal NVMe/SSD** so Stage 2 (`Getting devices ready`) continues seamlessly.

4. **Interactive Windows 11 OOBE:**
   - Complete Windows 11 Out-of-Box Experience just like on a standard x86_64 PC (region, keyboard, Ethernet or Wi-Fi connection, Microsoft account or domain-join/local account, and your preferred privacy settings).

---

## 5. Post-Install Utilities

### RasPutWin Configuration (`RasPutWin Config`)
Double-click **RasPutWin Config** on the Desktop (or launch it from the Start Menu):
- **System:** View board model/RAM/stepping, serial number, bootloader EEPROM date, live SoC temperature, CPU clock, power-supply status, green Activity LED toggle, and CPU clock presets.
- **Boot:** Adjust NVMe / USB / SD boot order in SPI EEPROM.
- **Display:** Configure HDMI resolution/overscan options in `config.txt`.
- **Interfaces:** Switch external M.2 PCIe link speed between **Gen 2 (`5.0 GT/s` — official default)** and **Gen 3 (`8.0 GT/s` — maximum NVMe throughput)**, toggle maximum `1.6 A` USB port current, or configure the 3-pin debug UART header.

### Hardware & Driver Verification (`rasputwin_diag.exe`)
Open **Terminal (Admin)** / **PowerShell (Admin)** and run:
```powershell
C:\Windows\RasPutWin\rasputwin_diag.exe
```
This queries all 18 hardware subsystems (`bcm2712mbox`, `rp1core`, `rp1clk`, `rp1gpio`, `rp1pwm` thermal fan, `MSFT8000` 40-pin WinRT `RHPX` + I2C/SPI/UART `COM3..COM7`, `vc7km` WDDM 2.7 GPU, `vc7aud` PortCls WaveRT Dual-HDMI Audio, `brcmnvme` PCIe NVMe, `rp1eth` Gigabit Ethernet, `bcm2712gpio`, `bcm2712bth` Bluetooth 5.0, `brcmfmac` 802.11ac Wi-Fi, `bcm2712rng`, `bcm2712pm`, `rp1adc`, and `EL3 fTPM 2.0`) and verifies `ALL DRIVERS PASS (0 failures)`.

---

## 6. Quick Troubleshooting

> [!TIP]
> Have more questions about hardware compatibility (Pi 4 / Pi 500 / CM5), Windows Update, BitLocker, x86/x64 Prism app emulation, dual-booting, or unsupported peripherals? Check the full **[Frequently Asked Questions (`FAQ.md`)](FAQ.md)**.

### Why does the bottom-right corner say `Test Mode` and `Build 26100.ge_release`?
1. **Why `Test Mode` is enabled (Working as Intended):**
   Windows 11 ARM64 requires kernel-mode drivers (`brcmnvme.sys`, `vc7km.sys`, `rp1eth.sys`, `rp1bus.sys`, etc.) to be either Microsoft WHQL-signed or loaded with Windows **Test Signing** enabled (`testsigning Yes`), trusting the included `RasPutWin Kernel Driver Signing CA`.
2. **Why `26100.ge_release` vs `26300.xxxx`:**
   Windows 11 `24H2`, `25H2`, and `26H2` all share Microsoft's `ge_release` (*Germanium*, base kernel `26100`) servicing baseline. Run `winver` (`Win + R` -> `winver`) to see the full retail OS version: **`Version 26H2 (OS Build 26300.xxxx)`**.

> [!CAUTION]
> **NEVER run `bcdedit /set testsigning off` on Raspberry Pi 5!**
> Disabling `testsigning` prevents Windows Boot Manager from loading `brcmnvme.sys` and `rp1bus.sys`, which will make the installation unbootable (`0xC0000428` / `INACCESSIBLE_BOOT_DEVICE`) until `testsigning on` is restored from WinPE.

### Optional: How can I hide the cosmetic `Test Mode` corner watermark?
Keeping the `Test Mode` watermark visible is recommended so it is always clear the system trusts custom CA-signed kernel drivers. However, if you want a clean desktop for presentations or screenshots **while keeping `testsigning on` active**:

1. **UI-Only Watermark Disabler (ARM64-compatible):**
   Tools such as **Universal Watermark Disabler** (`uwd.exe`) remove only the desktop string resources rendered by `explorer.exe` (`shell32.dll.mui` / `basebrd.dll.mui`) without altering BCD `testsigning` or kernel integrity policy:
   - Create a System Restore point first (`SystemPropertiesProtection.exe`).
   - Run the ARM64-compatible disabler as Administrator, click **Install**, and allow Windows to sign out and back in.
   - Note that monthly Windows Cumulative Updates (`LCU`) replace `.mui` system files and may restore the watermark text until re-applied.
2. **Verify `testsigning` is still `Yes` afterward:**
   ```powershell
   bcdedit /enum "{current}" | findstr /i testsigning
   ```
   Ensure it still prints `testsigning             Yes` before rebooting.

### How does Dual-HDMI Audio (`HDMI0` + `HDMI1`) work?
- `vc7aud.sys` (`VideoCore VII Dual-HDMI Audio`) exposes independent hardware WaveRT audio endpoints for both micro-HDMI ports (`HDMI0` and `HDMI1`), automatically named after each connected display's EDID (for example, `SONY TV (VideoCore VII Dual-HDMI Audio)`).
- You can switch between `HDMI0`, `HDMI1`, USB headsets/DACs, and Bluetooth speakers/headphones (`bcm2712bth.sys`) directly from the Windows 11 taskbar Sound Output flyout (`Win + Ctrl + V`), including right inside OOBE.

### Why does `netsh wlan show networks` ask for Location permission?
- Starting in Windows 11 `24H2`/`26H2`, Microsoft restricts CLI/API Wi-Fi BSSID queries (`netsh wlan show networks`) unless **Privacy & security -> Location -> Location services** is turned **On** (`ms-settings:privacy-location`). Connecting to Wi-Fi networks from the Windows 11 taskbar Quick Settings flyout (`Win + A`) works regardless of your Location toggle setting.

---

*As an Amazon Associate I earn from qualifying purchases.*
