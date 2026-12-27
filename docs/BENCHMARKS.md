# Windows 11 Driver Performance Benchmarks

🏠 **[Overview](../README.md)** · 📖 **[Installation & Setup Guide](INSTALL_GUIDE.md)** · 🖼️ **[Image Showcase](SHOWCASE.md)** · 🔀 **[Dual-Boot Guide](DUAL_BOOT_GUIDE.md)** · ❓ **[FAQ](FAQ.md)** · 🛠️ **[Developer Guide](DEVELOPMENT.md)** · 🔬 **[Detailed Tables](BENCHMARKS_DETAILED.md)**

💖 **[Sponsor](https://github.com/sponsors/jay0lee?frequency=one-time&sponsor=jay0lee)** · ☕ **[Ko-fi](https://ko-fi.com/jay0lee)** · 🍓 **[Pi 5 16GB](https://www.amazon.com/RasTech-Raspberry-Pi-16GB-Readers/dp/B0DSP2FVY8?crid=3NII1O2ISZU1B&dib=eyJ2IjoiMSJ9.2HYV3HrA64NwuonC5PSqC0GSiecTK8rO2Rl5g4EO7UobDDGzFWO6Cxua6-WDH9oIvHRLWzAvuPOc22xjMSKwQyM2gHHFFsbjVWvgU82OXn2BPgf1xSsrNE4MKizJMksiVHNLdscVImfQatTAS2xQJwwaJLFPnKRjXqJAYujYcYZIYMPm_67c5AlTv1P1yFAjUpOrgEg4GbVTxkYoRjifcJkYPKaDgbllyAWFkJ7yUc53RVoN_sglNs2kgP3vWFc9_Pgf4NAoJR9bAX4myimUd9v7iIFnWYheZ2pBHAnen_g.g8xTVpa2omX9lBmG71PQQ8u1WL6SUJ9qaXp83M7cywc&dib_tag=se&keywords=raspberry+pi+5+16gb+kit&qid=1798401827&s=electronics&sprefix=raspberry+pi+5+16gb+kit%2Celectronics%2C122&sr=1-1&linkCode=ll2&tag=rasputwin-20&linkId=5a806601b4d7e3373a722f0a4aeb01a2&language=en_US&gaOptInStatus=true&ref_=as_li_ss_tl)** · 🔌 **[NVMe HAT](https://www.amazon.com/Geekworm-X1001-Key-M-Peripheral-Raspberry/dp/B0CPPGGDQT?crid=1H40VKUCBF1BP&dib=eyJ2IjoiMSJ9.jrm5BVV8ox0IQwDBQ8IM4ogI56Smrl3bqgHcznPYIunTZ_zNPQro_R3yzNdAEhnBZujDtQZABPD0ZMlR31rgiZ7CeQjEOEoIhgg_mi6dvxjZJrH1r3LXJ-ZdC7OEvfdEIXJD6bZySiXoZaUDYJlFfGM7atzT0k41nOEPI6zW8MiLEKhFcF6g0UjoCsDpe-sZkoQ7P87DKEK-7ljZeKXAc7fwwBXyVOwcEqaX2OOLGzINQM9EdS5tT1HGzB_hBB5cm-_hy4MsJMv5eOczBkWI_1sDtCeIJtx-1k9DoStRvh8.P5qk-cMY9dXosTK_2j48NMHGu1O4_blmOxI4Cycnwiw&dib_tag=se&keywords=raspberry+pi+nvme+hat&qid=1798401899&s=electronics&sprefix=raspberry+pi+nvme+hat%2Celectronics%2C125&sr=1-1&linkCode=ll2&tag=rasputwin-20&linkId=fdb3a6e10201bf86d227e863321eb738&language=en_US&gaOptInStatus=true&ref_=as_li_ss_tl)** · 💾 **[1TB NVMe](https://www.amazon.com/Samsung-Collectors-Archivists-MZ-V9V1T0B-AM/dp/B0H1NH99GX?crid=3S75EYH1BOIZS&dib=eyJ2IjoiMSJ9.qh6mOaAOZYpLA6RrxzQ_IgXwxrSeB3idX_9L8A9oE-NQHfMNSbCci1oaefTG2mRhuMFx9ZlRPhVZfH2GqvVK61fYr_e7orLNvEvmhcirnEQbstKCw9xEwWxcANKELq32sXGk-I2-HO-kwgJZKINOBXfactfG1Z5oQZiE7Bnoc7D877j0EnJu-SHkSMbrpZEEf8Zv7zfB9Q-MqcUMEuQ_IcP86Th0IRmZpCGjPw2uQGfXxmd0WDIQrYUcbc7VgVv2A5DuI3i9aQcZlDQloqon8z2RoXbOndq5RCDfCDvCHhU.3LSM5ccEt7jeszU25WhqIMrWeY6ccMROBK2z8NceKeY&dib_tag=se&keywords=nvme%2Bssd%2B1tb&qid=1798401936&s=electronics&sprefix=nvme%2Bssd%2B1tb%2Celectronics%2C132&sr=1-3&th=1&linkCode=ll2&tag=rasputwin-20&linkId=cdf7d5091d051403950c823be1e8bcd1&language=en_US&gaOptInStatus=true&ref_=as_li_ss_tl)**

*Measured bare-metal performance of today's RasPutWin Windows 11 ARM64 drivers compared side by side with Official Raspberry Pi OS on the same Raspberry Pi 5.*

### Testbed Summary

- **Hardware:** Raspberry Pi 5 8 GB at 2.40 GHz with Official Active Cooler, Samsung 512 GB M.2 NVMe SSD, RP1 Gigabit Ethernet, SanDisk USB 3.2 Gen 1 flash drive, and dual `1280×720 @ 60 Hz` HDMI displays.
- **Operating Systems:** Dual-booted retail **Windows 11 Pro 26H2 ARM64** and **Official Raspberry Pi OS 64-bit Desktop** on the same NVMe drive.
- **Browser Parity:** Identical **Google Chrome Stable 159 ARM64** with a clean profile, zero extensions, and matching `1224×585` viewport on both OSes.
- **Full Raw Data:** See **[Detailed Engineering Tables](BENCHMARKS_DETAILED.md)** for 3-run medians, min/max ranges, thermals, and stress-test logs.

---

## 1. Hardware Utilization Scorecard

- **93% – 106% of Linux raw throughput** across CPU compute, LPDDR4X-4267 memory, PCIe Gen 2 and Gen 3 NVMe storage, USB 3.0, Gigabit Ethernet, and 2D desktop compositing.
- **1.09× – 1.83× faster than Raspberry Pi OS** on draw-heavy and geometry-heavy WebGL 3D workloads in Chrome 159.

![RasPutWin Hardware Utilization Scorecard](assets/bench_hardware_parity_overview.svg)

| Subsystem | Key Workload | RasPutWin Windows 11 | Raspberry Pi OS 64-bit | Parity | Deep Dive |
| :--- | :--- | ---: | ---: | ---: | :--- |
| **CPU** | 7-Zip 26.06 1-Core / 4-Core Decompress | `4,306` / `18,812 MIPS` | `4,442` / `19,117 MIPS` | **`96.9%` / `98.4%`** | [§2.1 CPU & Thermals](BENCHMARKS_DETAILED.md#21-category-1-cpu-compute-power-plans--thermal-soak) |
| **LPDDR4X-4267 RAM** | PassMark 11 Latency / 4-Core Stream | **`72.0 ns`** / `12.22 GB/s` | `72.7 ns` / `12.45 GB/s` | **`100.9%` / `98.1%`** | [§2.2 Memory & Page Size](BENCHMARKS_DETAILED.md#22-category-2-lpddr4x-4267-memory--4-kb-vs-16-kb-page-isolation) |
| **NVMe @ PCIe Gen 2** | `SEQ1M Q8T1` Read / `QD=512` 4K Read | `426.3 MB/s` / `101.9k IOPS` | `454.3 MB/s` / `106.2k IOPS` | **`93.8%` / `95.9%`** | [§2.3 PCIe NVMe Storage](BENCHMARKS_DETAILED.md#23-category-3-pcie-gen-2--gen-3-nvme-storage) |
| **NVMe @ PCIe Gen 3** | `SEQ1M Q8T1` Read / `SEQ1M Q1T1` Write | `835.9 MB/s` / **`692.5 MB/s`** | `893.8 MB/s` / `652.3 MB/s` | **`93.5%` / `106.2%`** | [§2.3 PCIe NVMe Storage](BENCHMARKS_DETAILED.md#23-category-3-pcie-gen-2--gen-3-nvme-storage) |
| **RP1 USB 3.0** | Blue Port `SEQ1M Q8T1` / `RND4K Q32` Read | `209.3 MB/s` / `1,750 IOPS` | `210.3 MB/s` / `1,773 IOPS` | **`99.5%` / `98.7%`** | [§2.5 USB 3.0 & RP1 Bus](BENCHMARKS_DETAILED.md#25-category-5-rp1-usb-30--southbridge-concurrency) |
| **RP1 Gigabit LAN** | Chrome 159 OpenSpeedTest Down / Up | `968.6` / `961.9 Mbps` | `976.8` / `974.8 Mbps` | **`99.2%` / `98.7%`** | [§2.6 Gigabit Ethernet](BENCHMARKS_DETAILED.md#26-category-6-rp1-gigabit-ethernet) |
| **Onboard Wi-Fi** | 5 GHz VHT80 4S TX / 2.4 GHz WPA3 Down | `216.1 Mbps` / **`37.1 Mbps`** | `260.6 Mbps` / `30.7 Mbps` | **`83.0%` / `120.8%`** | [§2.7 Onboard Wi-Fi](BENCHMARKS_DETAILED.md#27-category-7-onboard-cyw43455-80211ac-wi-fi) |
| **2D Web & Display** | Chrome 159 MotionMark 1.3.1 / 60s VSync | `513.9 @ 60fps` / **`60.00 fps`** | `554.9 @ 60fps` / **`60.00 fps`** | **`92.6%` / `100.0%`** | [§2.8 Chrome 159 2D Suite](BENCHMARKS_DETAILED.md#28-category-8-2d-display--clean-google-chrome-159-benchmarks) |
| **VideoCore VII 3D** | Chrome 159 Aquarium 20k / Geometry / VSBM | **`25.15`** / **`161.3`** / **`4.04 fps`** | `14.97` / `88.3` / `3.96 fps` | **`168.0%` / `182.7%` / `102.0%`** | [§2.9 Chrome 159 3D Suite](BENCHMARKS_DETAILED.md#29-category-9-videocore-vii-3d-graphics-in-clean-google-chrome-159) |

---

## 2. Subsystem Performance

### 2.1 NVMe & USB 3.0 Storage

- **PCIe Gen 2 default:** Hits `426.3 MB/s` sequential read, `402.2 MB/s` sequential write, and `101.9k IOPS` high-depth 4K random read — **93.6% – 95.9%** of Raspberry Pi OS.
- **PCIe Gen 3 mode:** Toggled in RasPutWin Config, reaching `835.9 MB/s` sequential read, `753.0 MB/s` sequential write, `692.5 MB/s` single-queue write, and `111.8k IOPS` 4K random read.
- **Full Windows storage features:** Supports Host Memory Buffer, native `Optimize-Volume -ReTrim` TRIM, SMART health reporting, and kernel crash dumps.
- **RP1 USB 3.0:** Delivers `209.3 MB/s` sequential read and `1,750 IOPS` random read on the blue USB 3.0 ports — **99.5%** of Linux.

![Storage Throughput Comparison](assets/bench_storage_pcie_gen2_gen3.svg)

### 2.2 Gigabit Ethernet

- **Browser wire speed:** Reaches `968.6 Mbps` download with a `986.2 Mbps` peak and `961.9 Mbps` upload in native ARM64 Chrome 159 OpenSpeedTest — **99.2% / 98.7%** of Linux.
- **Sustained `iperf3` throughput:** Delivers `927.9 Mbps` TCP TX with zero retransmits and `890.5 Mbps` TCP RX with zero ring drops using hardware checksum and TCP segmentation offloads.

![Gigabit Ethernet Throughput Comparison](assets/bench_network_gigabit_lan.svg)

### 2.3 Onboard Dual-Band Wi-Fi

Tested wireless-only 10–15 feet from a TP-Link Omada EAP773 Wi-Fi 7 access point across `5 GHz VHT80` and `2.4 GHz HT20` ([full close-range, long-range, and stress tables](BENCHMARKS_DETAILED.md#27-category-7-onboard-cyw43455-80211ac-wi-fi)):

![Close-Range Dual-Band Wi-Fi Comparison](assets/bench_wifi_close_range.svg)

- **2.4 GHz WPA3 & WPA2:** Outperforms Raspberry Pi OS on `2.4 GHz WPA3-SAE` in Chrome OpenSpeedTest at **`37.1 Mbps` Down / `35.6 Mbps` Up** vs `30.7 / 33.1 Mbps`, and edges out Linux on hidden `2.4 GHz WPA2-PSK` 1-stream RX at **`38.69` vs `37.80 Mbps`** with `7.5×` lower ping latency.
- **5 GHz 802.11ac VHT80:** Reaches **`216.1 Mbps`** 4-stream TCP TX, **`213.9 Mbps`** Chrome upload, and **`182.7 Mbps`** 4-stream TCP RX with `1 ms` average LAN ping vs `4.9 ms` on Raspberry Pi OS.
- **Encrypted Enhanced Open:** Connects natively with `CCMP-128 + BIP-CMAC-128` encryption on both `5 GHz` and `2.4 GHz` guest OWE networks where Official Raspberry Pi OS fails association on both bands.

### 2.4 2D Desktop & 3D Graphics in Chrome 159

![Google Chrome 159 2D and 3D Frame Rates](assets/bench_chrome159_2d_3d_gpu.svg)

- **Locked 60 Hz scanout:** Holds `3,600 / 3,600` frames at **`60.00 fps`** with zero dropped frames over 60 seconds and tighter `p99` pacing than Wayland on Raspberry Pi OS: `16.73 ms` vs `17.34 ms`.
- **2D MotionMark 1.3.1:** Achieves **`92.6%` overall parity** at `513.88` vs `554.88`, leading in 4 of 8 subtests including *Multiply*, *Canvas Arcs*, *Images*, and *Suits*.
- **3D WebGL & QPU compute:** Outpaces Mesa on Raspberry Pi OS by **`+68.0%`** in 20,000-fish WebGL Aquarium at `25.15` vs `14.97 fps` and **`+82.7%`** in GPUScore Geometry Stress at `161.3` vs `88.3 fps`, while matching heavy PBR fragment shading at `95.5%` and leading Volume Shader raymarching at `4.04` vs `3.96 fps`.

---

## 3. Windows vs. Linux Architectural Differences

> [!IMPORTANT]
> The differences below reflect Windows NT vs. Linux OS architecture across all ARM64 PCs rather than Raspberry Pi 5 hardware limits.

- **4 KB vs. 16 KB virtual memory pages:** Windows 11 ARM64 mandates `4 KB` pages, while Raspberry Pi OS defaults to a `16 KB`-page kernel with `4×` wider Cortex-A76 TLB reach. Booting Raspberry Pi OS on its `4 KB`-page kernel narrows Linux's 1-core `7-Zip` lead from `3.1%` to **`0.7%`** and lifts large-dictionary 4-core parity to **`98.5%`** ([§2.2 details](BENCHMARKS_DETAILED.md#22-category-2-lpddr4x-4267-memory--4-kb-vs-16-kb-page-isolation)).
- **NTFS metadata & Defender on 86,000 tiny files:** Extracting `linux-6.12.tar` creates 86,000 NTFS security descriptors, journal entries, and real-time antivirus scans, taking `166 s` with Defender excluded vs `9.55 s` on `ext4`, whereas sequential reads and raw NVMe throughput run near parity.
- **ANGLE HLSL shader translation:** On first load, Windows Chrome translates WebGL GLSL into HLSL and runs Microsoft's `d3dcompiler_47.dll` optimizer before the RasPutWin GPU driver receives bytecode. Once compiled, steady-state 3D rendering runs at **95.5% – 182.7%** of Linux speed.
- **x86_64 CLI tools under Prism:** Windows `iperf3.exe` runs as an emulated x86_64 Cygwin binary, using higher CPU than native ARM64 Chrome OpenSpeedTest, which reaches `968.6 Mbps`.

---

## 4. Current Driver Headroom

Three areas still have measurable driver optimization headroom ([engineering details in `BENCHMARKS_DETAILED.md`](BENCHMARKS_DETAILED.md#3-current-driver-architecture--remaining-headroom)):

- **NVMe 4K random writes & single-thread queue depth:** High-depth 4K reads reach `101.9k IOPS` at Gen 2 and `111.8k IOPS` at Gen 3, while 4K random writes currently cap around `40k IOPS` and single-thread `Q32T1` reads around `43.8k – 53.6k IOPS` due to cross-core DPC completion handoff overhead.
- **Simultaneous USB 3.0 + Gigabit Ethernet heavy RX load:** Standalone USB 3.0 (`99.5%`) and Gigabit Ethernet (`99.2%`) each saturate their links, but running heavy USB 3.0 reads and full-rate Gigabit RX simultaneously currently incurs shared RP1 interrupt polling contention on CPU 0.
- **5 GHz Wi-Fi SDIO RX frame batching:** On `5 GHz VHT80`, multi-block SDIO TX reaches `216.1 Mbps`, whereas per-frame SDIO RX transactions without RX superframe glomming currently cap sustained TCP RX at `182.7 – 185.5 Mbps` vs `216.7 – 260.0 Mbps` on Linux.

---

*As an Amazon Associate I earn from qualifying purchases.*
