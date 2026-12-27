# RasPutWin vs. Official Raspberry Pi OS: Hardware Performance Benchmarks

*How close do RasPutWin's clean-room Windows 11 ARM64 drivers get to optimal Raspberry Pi 5 silicon utilization?*

🏠 **[Overview (`README.md`)](../README.md)** · 📖 **[Installation & Setup Guide](INSTALL_GUIDE.md)** · 🖼️ **[Screenshots & GIF Showcase](SHOWCASE.md)** · 🔀 **[Dual-Boot Guide](DUAL_BOOT_GUIDE.md)** · ❓ **[FAQ](FAQ.md)** · 🔬 **[Detailed Analysis (`BENCHMARKS_DETAILED.md`)](BENCHMARKS_DETAILED.md)**

To measure real hardware efficiency rather than synthetic guesswork, we dual-booted **RasPutWin (`Windows 11 Pro 26H2 ARM64`, Build `26300.10253`)** and **Official Raspberry Pi OS (`64-bit Desktop`, Debian 13 Trixie, Kernel `6.18.65+rpt-rpi-2712`)** on the **exact same physical Raspberry Pi 5 (`8 GB`, BCM2712 C1 @ `2.40 GHz`)**, **Samsung `MZALQ512HALU-000L2` `512 GB` NVMe SSD**, **RP1 Gigabit Ethernet & USB 3.0 peripherals**, **dual `1280×720 @ 60 Hz` HDMI displays**, and **clean Google Chrome Stable `159` ARM64 (`159.0.8154`, no extensions, identical `1224×585` viewport)**.

👉 **Want the raw 3-run tables, min/max ranges, thermal logs, and per-driver engineering telemetry?** Jump straight to the **[Detailed Engineering Analysis (`BENCHMARKS_DETAILED.md`)](BENCHMARKS_DETAILED.md)**.

---

## 1. At-a-Glance Hardware Utilization Scorecard

Across CPU compute, LPDDR4X-4267 memory, PCIe Gen 2 & Gen 3 NVMe, RP1 USB 3.0, RP1 Gigabit Ethernet, 2D browser compositing, and VideoCore VII 3D graphics, RasPutWin's native ARM64 drivers consistently deliver **`93% – 106%` of Official Raspberry Pi OS's raw hardware throughput** — and **outperform Raspberry Pi OS by `1.09×` to `1.83×`** on draw-heavy and geometry-heavy Direct3D 11 / WebGL workloads in identical Google Chrome `159`.

![RasPutWin Hardware Utilization Scorecard](assets/bench_hardware_parity_overview.svg)

| Subsystem | Key Workload | RasPutWin (`Win11 26H2`) | Raspberry Pi OS (`64-bit`) | Hardware Parity | Deep Dive |
| :--- | :--- | ---: | ---: | ---: | :--- |
| **CPU (1-Core / 4-Core)** | `7-Zip 26.06` (`1T` Comp+Decomp / `4T` Decomp) | `4,306` / `18,812 MIPS` | `4,442` / `19,117 MIPS` | **`96.9%` (`99.3%` @ 4K) / `98.4%`** | [§2.1 CPU & Thermals](BENCHMARKS_DETAILED.md#21-category-1-cpu-compute-power-plans--thermal-soak) |
| **LPDDR4X-4267 RAM** | `PassMark 11` Latency / 4-Core Stream | **`72.0 ns`** / `12.22 GB/s` | `72.7 ns` / `12.45 GB/s` | **`100.9%` / `98.1%`** | [§2.2 Memory & Page Size](BENCHMARKS_DETAILED.md#22-category-2-lpddr4x-4267-memory--4-kb-vs-16-kb-page-isolation) |
| **NVMe @ PCIe Gen 2** | `SEQ1M Q8T1` Read / `QD=512` `4K` Read | `426.3 MB/s` / `101.9k IOPS` | `454.3 MB/s` / `106.2k IOPS` | **`93.8%` / `95.9%`** | [§2.3 PCIe NVMe Storage](BENCHMARKS_DETAILED.md#23-category-3-pcie-gen-2--gen-3-nvme-storage-brcmnvme-1600) |
| **NVMe @ PCIe Gen 3** | `SEQ1M Q8T1` Read / `SEQ1M Q1T1` Write | `835.9 MB/s` / **`692.5 MB/s`** | `893.8 MB/s` / `652.3 MB/s` | **`93.5%` / `106.2%`** | [§2.3 PCIe NVMe Storage](BENCHMARKS_DETAILED.md#23-category-3-pcie-gen-2--gen-3-nvme-storage-brcmnvme-1600) |
| **RP1 USB 3.0** | Blue Port `SEQ1M Q8T1` / `RND4K Q32` Read | `209.3 MB/s` / `1,750 IOPS` | `210.3 MB/s` / `1,773 IOPS` | **`99.5%` / `98.7%`** | [§2.5 USB 3.0 & RP1 Bus](BENCHMARKS_DETAILED.md#25-category-5-rp1-usb-30--southbridge-contention) |
| **RP1 Gigabit LAN** | Chrome `159` `OpenSpeedTest` Down / Up | `968.6` / `961.9 Mbps` | `976.8` / `974.8 Mbps` | **`99.2%` / `98.7%`** | [§2.6 Gigabit Ethernet](BENCHMARKS_DETAILED.md#26-category-6-rp1-gigabit-ethernet-rp1eth-1120) |
| **CYW43455 Wi-Fi (`5G` / `2.4G`)** | `5 GHz VHT80` `4S` TX / `2.4 GHz` `WPA3-SAE` Down | `216.1 Mbps` / **`37.1 Mbps`** (`1 ms` ping) | `260.6 Mbps` / `30.7 Mbps` (`4.9 ms` ping) | **`83.0%` (`5G`) / `120.8%` (`2.4G`) + `OWE`** | [§2.7 Onboard Wi-Fi](BENCHMARKS_DETAILED.md#27-category-7-onboard-cyw43455-80211ac-wi-fi-brcmfmac-10480) |
| **2D Web & Display** | Chrome `159` `MotionMark 1.3.1` / `60s` VSync | `513.9 @ 60fps` / **`60.00 fps`** | `554.9 @ 60fps` / **`60.00 fps`** | **`92.6%` / `100.0%`** | [§2.8 Chrome 159 2D Suite](BENCHMARKS_DETAILED.md#28-category-8-2d-display--clean-google-chrome-159-benchmarks) |
| **VideoCore VII 3D** | Chrome `159` `Aquarium 20k` / `Geometry` / `VSBM` | **`25.15 fps`** / **`161.3 fps`** / **`4.04 fps`** | `14.97 fps` / `88.3 fps` / `3.96 fps` | **`168.0%` / `182.7%` / `102.0%`** | [§2.9 Chrome 159 3D Suite](BENCHMARKS_DETAILED.md#29-category-9-videocore-vii-3d-graphics-in-clean-google-chrome-159) |

---

## 2. Recent RasPutWin Driver Optimization Gains (`v1 -> v2`)

Benchmarking directly guided a series of clean-room driver optimizations across **`rp1eth 1.1.2.0`** (hardware TCP segmentation & checksum offloads + 1,024-entry cached DMA rings), **`brcmnvme 1.6.0.0`** (4-queue StorPort `PerfOpts`, Host Memory Buffer, watchdog-safe DPC completion handoff, and `ReTrim` UNMAP), **`vc7km 0.3.8.3` + `bcm2712mbox 1.0.5.0`** (dynamic `500 -> 960 MHz` V3D / `910 MHz` VPU boost clock scaling, fullscreen browser primary exclusion, and `DisplaySwitch` VSync continuity), and **`brcmfmac 1.0.48.0`** (`1,024`-element `NetAdapterCx` RX fragment ring, zero-alloc stack `MDL`s + `SDPCM` block pre-reads, `2.4 / 5 GHz` `WPA3-SAE` `H2E` & Hunt-and-Peck, `2.4 / 5 GHz` encrypted `OWE`, and live `WDI_TASK_ROAM` re-keying):

![RasPutWin Driver Optimization Impact](assets/bench_driver_v1_vs_v2_gains.svg)

- **Gigabit Ethernet (`rp1eth 1.1.2.0`)**: `iperf3` TCP TX jumped **`4.85×`** (`191.4 -> 927.9 Mbps`, `99.1%` of Linux), 1-stream TCP RX jumped **`6.28×`** (`141.9 -> 890.5 Mbps` with `0` `RxFull` ring drops), 4-stream RX CPU utilization was **cut in half** (`74.7% -> 36.9%`), and Chrome `159` `OpenSpeedTest` Upload climbed **`+193.7 Mbps`** (`768.2 -> 961.9 Mbps`, `967.0 Mbps` peak).
- **VideoCore VII 3D (`vc7km 0.3.8.3`)**: Dynamic `960 MHz` V3D clock scaling lifted pure QPU raymarching (`Volume Shader BM 256×256`) by **`+28.3%`** (`3.15 -> 4.04 fps`, overtaking Raspberry Pi OS's `3.96 fps`), `GPUScore WebGL 2.0` by **`+24.8%`** (`18.87 -> 23.55`, `95.5%` parity), and `GPUScore Geometry Stress` by **`+17.6%`** (`90.18 -> 106.01`, **`1.83×`** Raspberry Pi OS).
- **PCIe NVMe (`brcmnvme 1.6.0.0`)**: Eliminated the `QD = 512` DPC watchdog crash (`0x133`) to deliver **`101,895 IOPS`** at Gen 2 (`95.9%` of Linux) and **`111,761 IOPS`** at Gen 3 (`457.8 MB/s`), pushed Gen 3 sequential reads to **`835.9 MB/s`** (`32.3%` CPU), and enabled native Windows `Optimize-Volume -ReTrim`.
- **Onboard CYW43455 Wi-Fi (`brcmfmac 1.0.48.0`)**: Expanding `FragmentRingNumberOfElementsHint` to `1,024` (`0` `RxRingDrops`), replacing per-transfer heap `IoAllocateMdl` with stack `MDL`s (`~38k` allocs/s saved), and pre-reading `SDPCM` `nextLen` blocks lifted close-range `5 GHz` `VHT80` `4S` RX by **`+27.5%`** (`143.3 -> 182.7 Mbps` at `-35%` lower CPU, alongside **`216.1 Mbps`** `4S` TX, **`213.9 Mbps`** Chrome Upload, and **`1 ms` vs `4.9 ms`** ping). Protocol fixes unlocked `2.4 GHz` `WPA3-SAE` (`H2E` & Hunt-and-Peck — beating Raspberry Pi OS in Chrome `159` at **`37.1 / 35.6 Mbps` vs `30.7 / 33.1 Mbps`**, `120.8% / 107.6%`), `92% – 102.4%` parity on hidden `2.4 GHz` `WPA2-PSK` (`38.69 vs 37.80 Mbps` `1S` RX, **`6 ms` vs `45.2 ms`** ping), and Attempt-1 encrypted **Wi-Fi Certified Enhanced Open (`OWE`)** across both `5 GHz` (`35.5 Mbps` `iperf3` / `34.2 Mbps` Chrome) and `2.4 GHz` (`13.6 Mbps` `iperf3` / `8.5 Mbps` Chrome, saturating AP guest caps) where Official Raspberry Pi OS fails `OWE` `100%` on both bands.

---

## 3. Subsystem Highlights

### 3.1 PCIe Gen 2 vs. Gen 3 NVMe & RP1 USB 3.0 Storage

RasPutWin boots at **PCIe Gen 2 (`5.0 GT/s x1`)** by default to match Raspberry Pi's official electrical specification, and offers a one-click **PCIe Gen 3 (`8.0 GT/s x1`)** toggle in `RasPutWin Config`. Because BCM2712's PCIe RC (`_CCA = 0`) is non-coherent with ARM Cortex-A76 caches, [`brcmnvme.sys`](../drivers/brcmnvme) uses explicit ARM64 `DC CVAC / IVAC` cache maintenance over `MmCached` buffers rather than uncached MMIO copies — reaching **`93.5% – 106.2%`** of Linux sequential throughput and **`95.9%`** of Linux's PCIe Gen 2 `4K` random read ceiling:

![Storage Throughput Comparison](assets/bench_storage_pcie_gen2_gen3.svg)

### 3.2 RP1 Gigabit Ethernet (`1000BASE-T`)

With Cadence GEM hardware checksum offload (`TXCOEN`/`RXCOEN`), hardware Large Send Offload v2 (`DCFG6_PBUF_LSO`), and 1,024-entry cached DMA rings enabled in [`rp1eth.sys`](../drivers/rp1eth), RasPutWin saturates the physical `1000BASE-T` RGMII wire in both native ARM64 Chrome (`968.6 Mbps` Down / `961.9 Mbps` Up, `986.2 Mbps` peak) and `iperf3` (`927.9 Mbps` TX / `890.5 Mbps` RX):

![Gigabit Ethernet Throughput Comparison](assets/bench_network_gigabit_lan.svg)

### 3.3 Onboard `CYW43455` Dual-Band Wi-Fi (`802.11ac` `VHT80` & `2.4 GHz`)

Positioned wireless-only (`0` Ethernet) ~10–15 feet from a **TP-Link Omada EAP773 Wi-Fi 7 AP**, [`brcmfmac.sys 1.0.48.0`](../drivers/brcmfmac/brcmfmac.cpp) was benchmarked head-to-head against Official Raspberry Pi OS across `5 GHz` (`Ch 161`, `80 MHz` `VHT80`) and `2.4 GHz` (`Ch 11`, `20 MHz` `HT20`) over hidden `WPA2-PSK`, `WPA3-SAE`, and pure encrypted `OWE` ([full 5-target + long-range + torture-test tables in §2.7 of `BENCHMARKS_DETAILED.md`](BENCHMARKS_DETAILED.md#27-category-7-onboard-cyw43455-80211ac-wi-fi-brcmfmac-10480)):

![Close-Range Dual-Band Wi-Fi Comparison](assets/bench_wifi_close_range.svg)

- **`2.4 GHz` Hardware Parity & Latency Lead (`92% – 121%`)**: On `2.4 GHz` `WPA3-SAE`, RasPutWin **outperformed Raspberry Pi OS** in Chrome `159` `OpenSpeedTest` (**`37.1` vs `30.7 Mbps` Down [`120.8%`]** and **`35.6` vs `33.1 Mbps` Up [`107.6%`]**) and matched `iperf3` `4S` TX (`34.81` vs `35.75 Mbps`, `97.4%`). On hidden `2.4 GHz` `WPA2-PSK`, RasPutWin edged out Linux on `1S` TCP RX (**`38.69` vs `37.80 Mbps`, `102.4%`**) with **`7.5×` lower ICMP latency** (`6 ms` vs `45.2 ms`, `0%` loss).
- **`5 GHz` `802.11ac` `VHT80` Throughput & Latency**: RasPutWin reached **`216.1 Mbps`** `iperf3` `4S` TX (`221.0` peak, `83.0%` of Linux), **`213.9 Mbps`** Chrome `159` Upload (`216.4` peak), and **`182.7 Mbps`** `4S` RX (`185.5` `1S` RX peak, **`84.3%`** of Linux, `0` ring drops) while delivering **`4.9×` lower ping latency** (`1 ms` avg vs `4.92 ms` on Raspberry Pi OS, `0%` loss).
- **Encrypted `OWE` (`Wi-Fi Certified Enhanced Open`) & Torture-Tested Reliability**: On the dedicated guest `OWE` WLAN, Official Raspberry Pi OS failed `OWE` association `100%` on **both** `5 GHz` and `2.4 GHz`, whereas RasPutWin connected with full `CCMP-128 + BIP-CMAC-128` encryption on both bands and saturated the AP's guest rate limiters (`35.5 Mbps` `5 GHz` / `13.6 Mbps` `2.4 GHz` `iperf3`; `34.2 Mbps` `5 GHz` / `8.5 Mbps` `2.4 GHz` Chrome HTTPS) — and passed a full bare-metal stress/chaos campaign (`27/27` rapid multi-cipher network hops in `3.2–4.0 s`, mid-handshake aborts, live off-channel scans under `5 GHz` saturation, `2.26M`-packet UDP overload, `32 KB` fragmented payloads, `0` steady-state pool leaks, and `5/5` consecutive cold-POR boots).

### 3.4 Clean Google Chrome `159` (`ARM64`): 2D Desktop & VideoCore VII 3D Graphics

To keep browser testing 100% apples-to-apples, both OSes ran official **Google Chrome Stable `159.0.8154` (`ARM64`)** with a fresh profile, zero extensions, dual `1280×720 @ 60 Hz` displays, an identical **`1224×585` (`dpr = 1`)** viewport, and **`960 MHz`** VideoCore VII V3D boost clocks:

![Google Chrome 159 2D and 3D Frame Rates](assets/bench_chrome159_2d_3d_gpu.svg)

- **Zero-Drop 60 Hz Desktop Scanout**: Both OSes locked **`3,600 / 3,600` frames (`60.00 fps`, `0` drops)** over 60 seconds, with RasPutWin's WDDM 2.7 HVS flip queue holding tighter `p99` frame pacing (`16.73 ms` vs `17.34 ms`).
- **2D Compositing (`MotionMark 1.3.1`)**: RasPutWin achieved **`92.6%` parity** (`513.88` vs `554.88 @ 60fps`), winning 4 of 8 subtests (*Multiply* `+23%`, *Canvas Arcs* `+91%`, *Images* `+78%`, *Suits* `3.23×`).
- **3D Draw & Geometry Scaling**: RasPutWin's WDDM 2.7 Direct3D 11 user-mode driver ([`vc7umd11.dll`](../umd/vc7umd11)) outpaced Mesa `26.2.8` by **`+68.0%`** in `WebGL Aquarium` at `20,000` fish (`25.15` vs `14.97 fps`) and **`+82.7%`** in `GPUScore Geometry Stress` (`161.3` vs `88.3 fps`), while matching heavy fragment-bound PBR (`WebGL 2.0`: `7.3` vs `7.6 fps`, `95.5%`) and leading pure QPU raymarching (`Volume Shader BM`: `4.04` vs `3.96 fps`, `102.0%`).

---

## 4. Apples-to-Apples vs. Apples-to-Oranges: Where Windows Simply Isn't Linux

A major goal of this benchmark suite is separating **RasPutWin hardware driver efficiency** from **fundamental OS architectural differences** between Windows NT and Linux:

> [!IMPORTANT]
> **These gaps reflect Windows 11 vs. Linux OS architecture — not Pi 5 hardware under-utilization:**

1. **`4 KB` (Windows ARM64) vs. `16 KB` (Raspberry Pi OS) Kernel Page Size (`TLB` Reach):**
   - Raspberry Pi OS boots `kernel_2712.img` with **`16 KB` virtual memory pages**, giving Cortex-A76's hardware TLB `4×` wider address reach per entry than Windows 11 ARM64's mandatory **`4 KB` page size**.
   - **Controlled Proof ([§2.2](BENCHMARKS_DETAILED.md#22-category-2-lpddr4x-4267-memory--4-kb-vs-16-kb-page-isolation)):** When we rebooted Raspberry Pi OS onto its official `4 KB`-page kernel (`kernel8.img`), Linux's `7-Zip` 1-core advantage shrank from `3.1%` to **`0.7%`** (`99.3%` parity) and `64 MB`-dictionary 4-core parity rose from `92.8%` to **`98.5%`** (`101.4%` on decompression). This `4 KB` page granularity + Windows Control Flow Guard (`CFG`) also explains much of Linux Chrome `159`'s lead in DOM/GC-intensive `Speedometer 3.0` (`9.00` vs `6.69`).
2. **NTFS Transactional Metadata + Microsoft Defender vs. `ext4` on `86,000` Tiny Files:**
   - Unpacking `linux-6.12.tar` (`~86,000` small source files) takes `9.55 s` on Linux `ext4` vs `120–166 s` on Windows NTFS (`412.7 s` with real-time Microsoft Defender scanning active). Creating `86,000` Win32 security descriptors, `$LogFile` journal records, and USN entries is a well-known Windows NT vs. POSIX VFS tradeoff across x86_64 and ARM64 PCs alike — whereas cold-cache directory reading (`13.4–18.2 s` vs `10.5 s`) and raw NVMe sequential I/O (`835.9` vs `893.8 MB/s`) run near parity.
3. **WebGL Shader Compilation (`ANGLE` `GLSL -> HLSL -> d3dcompiler_47.dll` vs. Native `GLSL ES`):**
   - In `GPUScore Shader Pipeline Test`, Linux Chrome passes WebGL GLSL ES source straight to Mesa (`396 ms`), whereas Windows Chrome translates GLSL into HLSL C source and invokes Microsoft's general-purpose `d3dcompiler_47.dll` optimizer (`4,484 ms`) before RasPutWin's `vc7umd11.dll` ever receives the DXBC bytecode. Once compiled, steady-state 3D rendering runs at **`95.5% – 182.7%`** of Linux speed.
4. **Emulated x86_64 CLI Tools vs. Native ARM64 Applications:**
   - Windows `iperf3.exe` runs as a Cygwin POSIX binary under x86_64 Prism translation (`18–37%` CPU at `~928 Mbps`), whereas native ARM64 Chrome `159` `OpenSpeedTest` reaches **`968.6 Mbps` Down / `961.9 Mbps` Up** (`986.2 Mbps` peak).

---

## 5. Honest Remaining Driver Optimization Targets

Our latest benchmark pass also flagged three specific areas where RasPutWin's drivers still have measurable headroom ([full details in §3 of `BENCHMARKS_DETAILED.md`](BENCHMARKS_DETAILED.md#3-driver-optimization-scorecard--next-engineering-targets)):

1. **PCIe Gen 3 Multi-Thread `4K` Random Write & Single-Thread `Q32T1` Latency (`brcmnvme 1.6.0.0`):** While `QD = 512` `4K` reads now scale to `111.8k IOPS` at Gen 3 (`101.9k` at Gen 2), passive DPC completion handoff introduced extra cross-core wake latency on single-thread `RND4K Q32T1` (`73.1k -> 43.8k IOPS` @ Gen 2, `53.6k` @ Gen 3), and `4K` random writes remain bounded at `~40k IOPS` vs Linux's `154k IOPS`.
2. **Simultaneous RP1 `USB 3.0 + 1GbE` Shared-IRQ Contention (`rp1eth 1.1.2.0`):** Capping `Rp1EthEvtRxQueueAdvance` at `RP1_ETH_RX_BUDGET = 128` packets inside a 1,024-packet `NetAdapterCx` ring caused CPU 0 `GSIV 261` polling contention during simultaneous heavy USB 3.0 + 1GbE RX stress (`13–22 MB/s` USB + `17–104 Mbps` LAN vs `1.0.11.0`'s `154.5 MB/s` + `948.6 Mbps`). Draining up to the full available `NET_RING` capacity per `Advance` callback will restore full `2.18 Gbps` aggregate RP1 concurrency.
3. **`CYW43455` `5 GHz` `VHT80` SDIO RX Superframe Glomming (`brcmfmac 1.0.48.0`):** While `brcmfmac 1.0.48.0` matches or beats Raspberry Pi OS across `2.4 GHz` (`92% – 121%`), encrypted `2.4 / 5 GHz` `OWE`, `WPA3-SAE` (`H2E` & Hunt-and-Peck), live `WDI_TASK_ROAM`, and `5 GHz` ping latency (`1 ms` vs `4.9 ms`), `5 GHz` `VHT80` TCP RX caps at **`182.7 Mbps` `4S` / `185.5 Mbps` `1S` peak** vs Linux's `216.7 – 260.0 Mbps` (`84.3%` on `4S` RX). On Windows `sdbus.sys` (`50 MHz` 4-bit SDIO), `CYW43455` firmware `7.45.265` currently runs with `bus:rxglom = 0` (`bus:txglom` multi-block `CMD53` TX already reaches `216.1 – 221.0 Mbps`), requiring two synchronous `SdrpSubmitRequest` `CMD53` IRPs per `1,534 B` RX frame unless descriptor-chained `SDPCM` RX glom parsing (`SDPCM_GLOMDESC_CHANNEL = 12`) is implemented cleanly without wedging F2 framing.

---

*For complete hardware specifications, dual-boot partition layout, all 9 category data tables, and methodology, see **[docs/BENCHMARKS_DETAILED.md](BENCHMARKS_DETAILED.md)**.*
