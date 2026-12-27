# RasPutWin vs. Official Raspberry Pi OS: Detailed Engineering Analysis

*Companion technical deep-dive to **[Performance Benchmarks](BENCHMARKS.md)**.*

**[Overview](../README.md)** · **[Benchmark Summary](BENCHMARKS.md)** · **[Installation & Setup Guide](INSTALL_GUIDE.md)** · **[Image Showcase](SHOWCASE.md)** · **[Dual-Boot Guide](DUAL_BOOT_GUIDE.md)** · **[FAQ](FAQ.md)** · **[Developer Guide](DEVELOPMENT.md)** · **[Sponsor](SPONSOR.md)**

---

## 1. Testbed Configuration & Methodology

All tests were executed back-to-back on the **exact same physical Raspberry Pi 5 hardware** using a non-destructive NVMe dual-boot layout:

| Component | Specification & Configuration |
| :--- | :--- |
| **Board & SoC** | Raspberry Pi 5 Model B (`8 GB` LPDDR4X-4267), Broadcom `BCM2712` C1 (`4× Arm Cortex-A76 @ 2.40 GHz`) + `RP1` Southbridge |
| **Cooling** | Official Raspberry Pi 5 Active Cooler (`PWM1` + tachometer closed-loop control) |
| **Bootloader EEPROM** | Official SPI EEPROM `2026-12-02` (`RPI_EFI.fd` UEFI + EL3 SMC fTPM 2.0 for Windows 11; native `config.txt -> armstub8-2712.bin -> kernel_2712.img` boot chain for Raspberry Pi OS; `0` OTP fuses burned) |
| **NVMe Storage** | Samsung `MZALQ512HALU-000L2` `512 GB` M.2 NVMe SSD on Raspberry Pi M.2 HAT+ (`PCIe x1`, tested at both stock **Gen 2 `5.0 GT/s`** and **Gen 3 `8.0 GT/s`**) |
| **RasPutWin OS** | Retail GA **Windows 11 Pro `26H2` ARM64** (Build `26300.10253`), `PAGE_SIZE = 4,096 B`, stock `Balanced` power plan, all 21 RasPutWin drivers loaded, `Driver Verifier = OFF` |
| **Raspberry Pi OS** | Official **Raspberry Pi OS `64-bit Desktop`** (`2026-12-24-raspios-trixie-arm64`, Debian 13 Trixie), Kernel `6.18.65+rpt-rpi-2712` (`PAGE_SIZE = 16,384 B`, plus controlled `kernel8.img` `4,096 B` isolation runs), Mesa `26.2.8-1~bpo13+0~rpt1`, `labwc` Wayland compositor |
| **Web Browser (1:1)** | Official **Google Chrome Stable `159` ARM64** — `159.0.8154.113` (`PE 0xAA64`) on Windows 11 vs. `159.0.8154.112-1` (`ELF aarch64`) on Raspberry Pi OS, fresh `--user-data-dir`, `--disable-extensions`, identical **`1224×585` (`dpr = 1`)** viewport |
| **Displays** | Dual HDMI `1280×720 @ 60.00 Hz` (`HDMI0` + `HDMI1` active on both OSes) |
| **USB 3.0 & LAN Peer** | SanDisk USB 3.2 Gen 1 drive on blue RP1 USB 3.0 port; direct Cat6 `1000BASE-T` link to dedicated wired peer (`iperf3` + `nginx` `OpenSpeedTest`) |
| **Run Discipline** | **3 measured runs** per benchmark (`Median` primary, `Min–Max` range reported), preceded by SoC thermal cooldown (`<= 50.5 °C`, `ThrottledFlags = 0x0`) and idle CPU verification (`< 2%`) |

---

## 2. Complete Category Results

### 2.1 Category 1: CPU Compute, Power Plans & Thermal Soak

| Workload (3-Run Median & Range) | RasPutWin (`Win11 26H2`, `4 KB` Page) | Raspberry Pi OS (`6.18.65`, `16 KB` Page) | `RasPutWin / Pi OS` | Engineering Notes |
| :--- | ---: | ---: | ---: | :--- |
| **Geekbench 6 Single-Core** | **`829`** (`817 – 830`) | **`894`** (`894 – 895`) | **`92.7%`** | Win11 `6.4.0` vs Linux `6.7.3` |
| **Geekbench 6 Multi-Core** | **`1,734`** (`1,697 – 1,740`) | **`2,131`** (`2,131 – 2,133`) | **`81.4%`** | `95.1–96.5%` on pure compute (*Ray Tracer*, *Asset Comp*, *Bg Blur*); `~70%` on VM/file-heavy subtests |
| **7-Zip `26.06` 1-Core (`-mmt1`, Stock Plan)** | **`4,306 MIPS`** (`Comp 3,559` / `Decomp 5,052`) | **`4,442 MIPS`** (`Comp 3,786` / `Decomp 5,098`) | **`96.9%`** (`99.1%` Decomp) | **`99.3%` parity** (`4,306 vs 4,336 MIPS`) when Linux boots `4 KB`-page `kernel8.img` |
| **7-Zip `26.06` 1-Core (`High Perf` / `performance`)** | **`4,309 MIPS`** (`Comp 3,554` / `Decomp 5,064`) | **`4,448 MIPS`** (`Comp 3,794` / `Decomp 5,102`) | **`96.9%`** (`99.3%` Decomp) | `< 0.15%` DVFS ramp overhead on ACPI `CPPC` |
| **7-Zip `26.06` 10-Pass 4-Core Soak (`-mmt4`)** | **`14,510 MIPS`** (`Comp 10,209` / `Decomp 18,812`) | **`15,866 MIPS`** (`Comp 12,615` / `Decomp 19,117`) | **`91.5%`** (`98.4%` Decomp) | Pass 1->10 drift: `-0.09%` (`67.5 °C`, `0` throttling) on Win11 vs `0%` (`70.8 °C`) on Pi OS |
| **PassMark `11` CPU Mark** | **`3,413.8`** (`1T = 1,548.4`) | **`2,374.4`** (`1T = 1,066.2`) | **`143.8%`** | Win11 `v11.1` utilizes ARMv8 Crypto/Compression (`2,695 vs 540 MB/s`); Linux GCC leads `Int` (`15.2k vs 14.3k`) |

- **Thermal Headroom (`rp1pwm.sys`):** Across the entire multi-hour benchmark campaign, [`rp1pwm.sys`](../drivers/rp1pwm/rp1pwm.c) (`50%` baseline -> `88%` / `3,769 RPM` ramp) capped peak BCM2712 die temperature at **`69.70 °C`** (`ThrottledFlags = 0x00000000`), whereas Raspberry Pi OS's quieter default fan curve briefly touched the `80.0 °C` soft-limit flag (`0x80000`) during PassMark's 4-core NEON/FPU burst.

---

### 2.2 Category 2: LPDDR4X-4267 Memory & 4 KB vs. 16 KB Page Isolation

Because Raspberry Pi OS defaults to a `16 KB`-page kernel (`kernel_2712.img`) while Windows 11 ARM64 mandates `4 KB` pages, we ran a controlled isolation pass on Raspberry Pi OS using its official `4 KB`-page kernel (`kernel=kernel8.img`):

| Memory Metric | RasPutWin Win11 (`4 KB` Page) | RPi OS Default (`16 KB` Page) | RPi OS Isolation (`4 KB` Page) | `Win11 / Pi OS (16K)` | `Win11 / Pi OS (4K)` |
| :--- | ---: | ---: | ---: | ---: | ---: |
| **PassMark Overall Memory Mark** | **`1,410.5`** | `1,294.3` | `1,358.6` | **`109.0%`** | **`103.8%`** |
| **DRAM Random Latency (`ns`, lower = better)** | **`72.0 ns`** | `72.65 ns` | `75.94 ns` | **`100.9%`** | **`105.5%`** |
| **4-Core Threaded Stream Bandwidth** | `12,220.3 MB/s` | **`12,452.2 MB/s`** | `12,246.1 MB/s` | **`98.1%`** | **`99.8%`** |
| **Memory Read Cached / Uncached** | **`11,991 / 11,669 MB/s`** | `9,081 / 8,726 MB/s` | `8,987 / 8,600 MB/s` | **`132.0% / 133.7%`** | **`133.4% / 135.7%`** |
| **Memory Write** | `8,725.9 MB/s` | `8,298.3 MB/s` | **`11,869.2 MB/s`** | **`105.2%`** | `73.5%` |
| **Database Operations (`KOps/s`)** | `1,570.4 KOps/s` | **`1,989.5 KOps/s`** | `1,958.1 KOps/s` | `78.9%` | `80.2%` |
| **7-Zip `64 MB` Dict (`1.63 GB` Working Set)** | `13,817 MIPS` (`9,428 / 18,172`) | **`14,897 MIPS`** (`11,374 / 18,455`) | `14,021 MIPS` (`10,123 / 17,919`) | **`92.8%`** | **`98.5%`** (`101.4%` Decomp) |

- **Conclusion:** Switching Linux from `16 KB` to `4 KB` pages reduced large-dictionary LZMA compression by `-11.0%` due to Cortex-A76 dTLB miss overhead, confirming RasPutWin's UEFI/ACPI DRAM configuration achieves **`98.5% – 99.8%`** parity at equal `4 KB` page granularity.

---

### 2.3 Category 3: PCIe Gen 2 & Gen 3 NVMe Storage

All storage tests used a `4 GiB` random-filled file with Direct I/O (`diskspd -S -n` on Windows 11; `fio --direct=1 --ioengine=libaio` on Raspberry Pi OS) across 3 runs (decimal `MB/s = 10^6 B/s`, CrystalDiskMark convention):

| Preset (`4 GiB` Direct I/O) | RasPutWin Gen 2 | RPi OS Gen 2 | `Gen 2 Parity` | RasPutWin Gen 3 | RPi OS Gen 3 | `Gen 3 Parity` |
| :--- | ---: | ---: | ---: | ---: | ---: | ---: |
| **`SEQ1M Q8T1` Read** | `426.31 MB/s` (`17.2%` CPU) | `454.26 MB/s` | **`93.8%`** | **`835.94 MB/s`** (`32.3%` CPU) | **`893.84 MB/s`** | **`93.5%`** |
| **`SEQ1M Q8T1` Write** | `402.23 MB/s` (`9.4%` CPU) | `429.67 MB/s` | **`93.6%`** | **`753.01 MB/s`** (`10.7%` CPU) | **`795.75 MB/s`** | **`94.6%`** |
| **`SEQ1M Q1T1` Read** | `377.86 MB/s` | `437.59 MB/s` | **`86.3%`** | **`698.91 MB/s`** | `831.98 MB/s` | **`84.0%`** |
| **`SEQ1M Q1T1` Write** | `375.15 MB/s` | `384.04 MB/s` | **`97.7%`** | **`692.53 MB/s`** (`8.8%` CPU) | `652.29 MB/s` | **`106.2%`** |
| **`RND4K Q512` Read (`-t16 -o32`)** | **`101,894.9 IOPS`** (`417.4 MB/s`) | `106,230.2 IOPS` | **`95.9%`** | **`111,761.4 IOPS`** (`457.8 MB/s`) | `190,790.0 IOPS` | **`58.6%`** |
| **`RND4K Q32T16` Read (`QD=32`)** | `85,586.2 IOPS` | `106,230.2 IOPS` | **`80.6%`** | `88,158.7 IOPS` | `190,790.0 IOPS` | `46.2%` |
| **`RND4K Q32T16` Write (`QD=32`)** | `39,955.0 IOPS` | `92,147.2 IOPS` | `43.4%` | `38,602.2 IOPS` | `153,966.0 IOPS` | `25.1%` |
| **`RND4K Q32T1` Read (`QD=32`, 1T)** | `43,764.9 IOPS` | `106,211.6 IOPS` | `41.2%` | `53,646.6 IOPS` | `187,395.7 IOPS` | `28.6%` |
| **`RND4K Q32T1` Write (`QD=32`, 1T)** | `39,190.8 IOPS` | `91,419.5 IOPS` | `42.9%` | `39,935.7 IOPS` | `114,304.9 IOPS` | `34.9%` |
| **`RND4K Q1T1` Read (`QD=1`)** | `5,960.1 IOPS` | `13,561.5 IOPS` | `43.9%` | `5,748.3 IOPS` (`p99 0.19 ms`) | `14,402.9 IOPS` | `39.9%` |
| **`RND4K Q1T1` Write (`QD=1`)** | `17,708.4 IOPS` | `36,401.7 IOPS` | `48.6%` | `21,229.9 IOPS` | `46,483.7 IOPS` | `45.7%` |
| **`60s` `RND4K Q32T4` 70/30 Mix** | **`69,108.5 IOPS`** (`p99 2.33/1.05 ms`) | `135,438 IOPS` | **`51.0%`** | **`70,055.5 IOPS`** (`p99 2.18 ms`) | `183,804 IOPS` | **`38.1%`** |

- **Storage Driver Architecture (`brcmnvme.sys`):** Uses explicit ARM64 `DC CVAC / IVAC` cache maintenance over `MmCached` buffers on BCM2712's non-coherent (`_CCA = 0`) PCIe RC, a `64 MiB` NVMe Host Memory Buffer (`FID 0x0D`), `SCSIOP_UNMAP` / `Optimize-Volume -ReTrim`, 4-queue StorPort `PerfOpts`, and watchdog-safe DPC completion handoff. Single-threaded `RND4K Q32T1` (`43.8k – 53.6k IOPS`) and 4K random writes (`~40k IOPS`) reflect cross-core 4-queue passive DPC completion wake latency.

---

### 2.4 Category 4: OS Filesystem Metadata (`linux-6.12.tar`, ~86,000 Files) & Synchronous Flush

| Workload (3-Run Median) | RasPutWin Win11 (Defender ON / Excluded) | Raspberry Pi OS (`ext4`) | Architectural Driver |
| :--- | ---: | ---: | :--- |
| **4A. Extract `linux-6.12.tar` (`1.55 GB`, ~86k files)** | `412.72 s` / `165.89 s` (`138.7 – 171.5 s`) | **`9.55 s`** | NTFS transactional `$LogFile` + Win32 DACL/handle creation (`2.5×` higher with Defender ON) |
| **4B. Archive Tree (`tar -mx0`)** | `18.17 s` (`15.3 – 19.0 s`) | **`10.49 s`** (`drop_caches=3`) | Sequential file reads approach Linux `ext4` (`1.73×`) |
| **4C. Recursive Delete (`~86k` files)** | `30.78 s` (`27.5 – 35.7 s`) | **`1.12 s`** | Per-file Win32 open/disposition/close unlink protocol |
| **4.2 `30s` Synchronous `4 KB` Flush** | `19,303.3 IOPS` (`-Sh`) | `1,103.0 IOPS` (`O_DSYNC`) | Different OS flush semantics (Windows FUA write-through vs Linux full NVMe cache `FLUSH` + `jbd2` commit) |

---

### 2.5 Category 5: RP1 USB 3.0 & Southbridge Concurrency

| Workload (`1 GiB` Direct I/O on Blue RP1 USB 3.0 Port) | RasPutWin (`rp1core` + `USBXHCI.SYS`) | Raspberry Pi OS (`rp1` + `xhci-plat`) | `RasPutWin / Pi OS` |
| :--- | ---: | ---: | ---: |
| **`SEQ1M Q8T1` Read** | **`209.29 MB/s`** | **`210.34 MB/s`** | **`99.5%`** |
| **`SEQ1M Q1T1` Read** | **`204.94 MB/s`** | **`207.41 MB/s`** | **`98.8%`** |
| **`RND4K Q32T1` Read / Write** | **`1,749.8`** / **`288.0 IOPS`** | **`1,772.7`** / **`299.6 IOPS`** | **`98.7%` / `96.1%`** |
| **`RND4K Q1T1` Read / Write** | **`1,203.7`** / **`283.6 IOPS`** | **`1,247.2`** / **`300.4 IOPS`** | **`96.5%` / `94.4%`** |
| **Simultaneous `30s` `USB3` Read + `1GbE` RX** | `13.58 – 23.16 MB/s` + `16.77 – 104.01 Mbps` | `156.88 MB/s` + `941.45 Mbps` | Shared `GSIV 261` RX budget contention (see note) |

- **Shared-IRQ Concurrency Note:** Standalone RP1 USB 3.0 (`99.5%`) and RP1 Gigabit Ethernet (`99.2%`) each reach full wire speed. Under simultaneous heavy USB 3.0 + full-rate 1GbE RX stress, capping `Rp1EthEvtRxQueueAdvance` at `RP1_ETH_RX_BUDGET = 128` inside a `1,024`-slot `NetAdapterCx` ring causes immediate DPC re-notification churn on CPU 0 (`GSIV 261`), contending with `USBXHCI.SYS` DPCs; draining the full available `NET_RING` range per callback eliminates this bottleneck.

---

### 2.6 Category 6: RP1 Gigabit Ethernet

| Test (`30s` × 3 Runs, `1000BASE-T` to Wired Peer) | RasPutWin (`rp1eth.sys`) | Raspberry Pi OS (`macb`) | `RasPutWin / Pi OS` | Notes |
| :--- | ---: | ---: | ---: | :--- |
| **Clean Chrome `159` `OpenSpeedTest` Download** | **`968.6 Mbps`** (`986.2` peak, `1 ms` ping) | **`976.8 Mbps`** (`977.0` peak, `1 ms` ping) | **`99.2%` (`100.9%` pk)** | Native ARM64 browser saturates `1000BASE-T` |
| **Clean Chrome `159` `OpenSpeedTest` Upload** | **`961.9 Mbps`** (`967.0` peak, `0.5 ms` jitter) | **`974.8 Mbps`** (`977.2` peak, `0.1 ms` jitter) | **`98.7%`** | Hardware LSOv2/TSO + checksum offload |
| **`6A` `iperf3` 1-Stream TCP TX** | **`927.86 Mbps`** (`18.8%` CPU, `0` retrans) | **`936.44 Mbps`** (`1.34%` CPU) | **`99.1%`** | Zero TCP retransmits |
| **`6B` `iperf3` 1-Stream TCP RX** | **`890.53 Mbps`** (`910.4` pk, `35.8%` CPU, `RxFull=0`) | **`941.45 Mbps`** (`2.58%` CPU) | **`94.6%`** | Zero `RxFull` ring drops |
| **`6C` `iperf3` 4-Stream TCP TX** | **`927.66 Mbps`** (`18.0%` CPU, `0` retrans) | **`936.36 Mbps`** (`1.47%` CPU) | **`99.1%`** | Hardware `DCFG6_PBUF_LSO` |
| **`6C` `iperf3` 4-Stream TCP RX** | **`863.65 Mbps`** (`883.5` pk, `36.9%` CPU, `RxFull=0`) | **`941.38 Mbps`** (`3.82%` CPU) | **`91.7%`** | `1,024`-entry cached DMA rings |
| **`6D` `iperf3` Full-Duplex Bidir TCP** | **`856.6 TX + 142.0 RX` (`998.7 Mbps` comb., `19.5%` CPU)** | `935.8 TX + 936.6 RX` (`1,872.4` comb.) | **`53.3%`** | Shared-IRQ + x86_64 Prism `iperf3.exe` |
| **`6E` `iperf3` UDP `1472 B @ 1G` RX / TX** | **`957.12 Mbps` RX** / `639.30 Mbps` TX (`0.01%` loss) | **`956.75 Mbps` RX** / `957.06 Mbps` TX | **`100.0%` RX** / `66.8%` TX | Prism `iperf3.exe` UDP TX syscall cap |
| **`6E` `iperf3` UDP `128 B @ 300M` PPS** | `58.95 Mbps` (`57.6k PPS`, `0.02%` loss, `33.3%` CPU) | `223.59 Mbps` (`218.3k PPS`, `28.2%` CPU) | `26.4%` | Prism `iperf3.exe` 1-thread `sendto` bound |

---

### 2.7 Category 7: Onboard CYW43455 802.11ac Wi-Fi

To evaluate both **maximum close-range `5 GHz` `802.11ac` `VHT80` (`433.3 Mbps` PHY) & `2.4 GHz` `802.11n` `HT20` (`72.2 Mbps` PHY) silicon throughput** and **challenging long-range RF resilience**, **RasPutWin (`Windows 11 Pro 26H2`)** and **Official Raspberry Pi OS (`64-bit Desktop`, Kernel `6.18.65+rpt-rpi-2712`)** were tested back-to-back on the exact same `CYW43455` radio (`FW 7.45.265`, SDIO `50 MHz` `4-bit` `DDR50`) across two physical test locations:

#### 2.7.1 Close-Range Max-Performance Suite (~10–15 ft from TP-Link Omada EAP773 Wi-Fi 7 AP, Wireless-Only)

With Ethernet physically unplugged (`0` wired interfaces connected), the Pi 5 was placed ~10–15 feet line-of-sight from a **TP-Link Omada EAP773 Wi-Fi 7 AP** broadcasting three dedicated test VAPs (`WPA3-SAE`, hidden `WPA2-PSK`, and encrypted guest `OWE`) across `5 GHz` (`Ch 161`, `5805 MHz`, `80 MHz` `VHT80`) and `2.4 GHz` (`Ch 11`, `2462 MHz`, `20 MHz` `HT20`):

| Close-Range Metric (`3`-Run Median & Range) | `5 GHz VHT80` Win11 (`WPA3-SAE`) | `5 GHz VHT80` RPi OS (`WPA3-SAE`) | `5G Parity` | `2.4 GHz` Win11 (Hidden `WPA2`) | `2.4 GHz` RPi OS (Hidden `WPA2`) | `WPA2 Parity` | `2.4 GHz` Win11 (`WPA3-SAE`) | `2.4 GHz` RPi OS (`WPA3-SAE`) | `2.4G WPA3 Parity` |
| :--- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| **Channel & RSSI** | Ch 161 `-39 dBm` (`H2E`) | Ch 161 `-41 dBm` (`HnP`) | `0` drops | Ch 11 `-36 dBm` (`2.41s`) | Ch 11 `-38 dBm` (`9.28s`) | **`3.8×` faster** | Ch 11 `-36 dBm` (`H2E`) | Ch 11 `-38 dBm` (`HnP`) | `0` drops |
| **`7C` Chrome `159` `OpenSpeedTest` Down** | **`162.8 Mbps`** (`162.1–165.7`) | **`254.6 Mbps`** (`249.7–259.1`) | `63.9%` | **`39.2 Mbps`** (`33.7–39.7`) | **`44.1 Mbps`** (`15.7–44.7`) | **`88.9%`** | **`37.1 Mbps`** (`26.5–37.3`) | `30.7 Mbps` (`30.0–42.7`) | **`120.8%` (Win11!)** |
| **`7C` Chrome `159` `OpenSpeedTest` Up** | **`213.9 Mbps`** (`197.9–216.4`) | **`268.2 Mbps`** (`264.8–269.8`) | **`79.8%`** | **`45.9 Mbps`** (`23.6–48.0`) | **`49.8 Mbps`** (`39.8–55.0`) | **`92.2%`** | **`35.6 Mbps`** (`17.1–44.5`) | `33.1 Mbps` (`29.2–51.4`) | **`107.6%` (Win11!)** |
| **`7A` `100` ICMP Pings (Wired LAN Peer)** | **`1 ms` avg** (`1–6 ms`, **`0%` loss**) | `4.92 ms` avg (`1.4–8.7`, `0%`) | **`4.9×` lower** | **`6 ms` avg** (`2–56 ms`, **`0%` loss**) | `45.16 ms` avg (`1.9–213.8`) | **`7.5×` lower** | `49 ms` avg (`2–1050`, `0%`) | `44.39 ms` avg (`1.7–917.8`) | **`0%` loss** |
| **`7B` `iperf3` `1S` TCP TX (`20s × 3`)** | **`195.22 Mbps`** (`186.3–196.2`, `0` ret) | **`235.49 Mbps`** (`231.2–242.4`) | **`82.9%`** | **`38.58 Mbps`** (`35.6–39.8`, `0` ret) | **`41.94 Mbps`** (`39.7–44.8`) | **`92.0%`** | **`33.12 Mbps`** (`32.9–36.2`, `0` ret) | **`35.96 Mbps`** (`35.7–36.3`) | **`92.1%`** |
| **`7B` `iperf3` `1S` TCP RX (`20s × 3`)** | **`174.43 Mbps`** (`166.3–185.5` pk) | **`260.03 Mbps`** (`258.1–260.5`) | `67.1%` (`71%` pk) | **`38.69 Mbps`** (`35.6–39.2`) | `37.80 Mbps` (`35.9–41.6`) | **`102.4%` (Win11!)** | **`31.40 Mbps`** (`31.1–32.4`) | **`33.40 Mbps`** (`31.7–34.6`) | **`94.0%`** |
| **`7B` `iperf3` `4S` TCP TX (`20s × 3`)** | **`216.09 Mbps`** (`214.5–221.0`, `14.2%` CPU) | **`260.55 Mbps`** (`254.2–261.7`) | **`82.9%`** | **`42.97 Mbps`** (`38.9–43.7`, `0` ret) | **`45.56 Mbps`** (`44.6–47.3`) | **`94.3%`** | **`34.81 Mbps`** (`29.0–36.1`, `0` ret) | **`35.75 Mbps`** (`32.9–43.4`) | **`97.4%`** |
| **`7B` `iperf3` `4S` TCP RX (`20s × 3`)** | **`182.69 Mbps`** (`176.6–183.6`, `19.6%` CPU) | **`216.68 Mbps`** (`211.7–217.2`) | **`84.3%`** | **`36.54 Mbps`** (`36.0–37.1`) | **`36.86 Mbps`** (`26.0–42.3`) | **`99.1%`** | **`29.14 Mbps`** (`25.0–34.0`) | **`35.70 Mbps`** (`32.0–38.3`) | `81.6%` |
| **`7B` `iperf3` `--bidir` TCP (`20s × 3`)** | **`180.30 Mbps`** (`70.2 TX + 110.9 RX`) | **`229.67 Mbps`** (`75.2 + 154.5`) | **`78.5%`** | **`40.80 Mbps`** (`16.3 + 24.2`) | **`42.70 Mbps`** (`15.0 + 27.7`) | **`95.6%`** | **`35.92 Mbps`** (`14.5 + 21.5`) | **`39.50 Mbps`** (`13.6 + 25.9`) | **`90.9%`** |

- **Close-Range Guest Pure Encrypted `OWE` (`Wi-Fi Certified Enhanced Open`, Guest Isolation + Per-Band Rate Limiters):**

| Guest Encrypted `OWE` Metric (WAN Peers) | Guest `OWE` `5 GHz VHT80` Win11 | Guest `OWE` `5 GHz` RPi OS | Guest `OWE` `2.4 GHz` Win11 | Guest `OWE` `2.4 GHz` RPi OS |
| :--- | ---: | ---: | ---: | ---: |
| **Association & Encryption** | **PASS** (Ch 161 `-39 dBm`, `11.5s`, `OWE CCMP+BIP`) | **FAIL (`OWE_FAILED`, `0 Mbps`)** | **PASS** (Ch 11 `-35 dBm`, `12.4–16.0s`, `OWE CCMP+BIP`) | **FAIL (`OWE_FAILED`, `0 Mbps`)** |
| **`7C` Chrome `159` Cloudflare HTTPS Down / Up** | **`34.16 Mbps`** (`29.3–34.7`) / **`26.61 Mbps`** (`28.4` pk) | *Cannot associate* | **`8.52 Mbps`** (`5.1–11.7`) / **`3.25 Mbps`** (`1.8–4.5`) | *Cannot associate* |
| **`7A` `100` ICMP Pings (`1.1.1.1`)** | **`73 ms` avg** (`6–117 ms`, **`0%` loss**) | *Cannot associate* | **`110 ms` avg** (`7–714 ms`, **`0%` loss**) | *Cannot associate* |
| **`7B` `iperf3` WAN `1S` TX / `1S` RX** | **`32.92`** (`0` ret) / **`35.54 Mbps`** (`35.7` pk) | *Cannot associate* | **`12.26`** (`0` ret) / **`13.42 Mbps`** (`14.5` pk) | *Cannot associate* |
| **`7B` `iperf3` WAN `4S` TX / `4S` RX** | **`30.65`** (`0` ret) / **`35.54 Mbps`** (`35.7` pk) | *Cannot associate* | **`12.37`** (`0` ret) / **`13.63 Mbps`** (`14.2` pk) | *Cannot associate* |
| **`7B` `iperf3` WAN `--bidir` TCP** | **`37.43 Mbps`** (`15.56 TX + 21.19 RX`) | *Cannot associate* | **`12.86 Mbps`** (`7.02 TX + 5.80 RX`) | *Cannot associate* |

- **Why `5 GHz` `VHT80` RX Caps at `~185 Mbps` on Windows vs. `260 Mbps` on Linux (`bus:rxglom = 0`):**
  Across `2.4 GHz` (`35–46 Mbps`), SDIO bus capacity is never the bottleneck, so RasPutWin matches or beats Linux (`92% – 120.8%`). On `5 GHz` `VHT80` (`433.3 Mbps` PHY), `brcmfmac.sys` issues a single multi-block `CMD53` write per TX frame (`216.1 Mbps` `4S` TX, `221.0 Mbps` peak, `83.0%` of Linux), whereas `CYW43455` `7.45.265` on Windows `sdbus.sys` (`50 MHz` `4-bit` SDIO) runs with `bus:rxglom = 0`: every `1,534 B` RX frame requires two synchronous `SdrpSubmitRequest` `CMD53` IRPs, capping single-frame SDIO RX throughput at `~183–185.5 Mbps` (`84.3%` of Linux's `4S` RX with `0` `RxRingDrops` and `19.6%` CPU).

#### 2.7.2 Long-Range Dual-OS RF Resilience (Distant Spot Under M.2 NVMe HAT+)

At a distant location with the M.2 NVMe HAT+ and Active Cooler mounted over the PCB antenna, both OSes were tested back-to-back (`Ethernet 2` / `eth0` verified `<= 0.04 MiB` on all measured transfers):

| Long-Range Metric (`2.4 GHz` `20 MHz`, 3-Run Median) | Hidden `WPA2` Win11 | Hidden `WPA2` RPi OS | `WPA3-SAE` Win11 | `WPA3-SAE` RPi OS (`wpa_cli` Manual*) | Guest `OWE` Win11 (**Encrypted `OWE`**) | Guest `OWE` RPi OS (**Unenc. `Open`***) |
| :--- | ---: | ---: | ---: | ---: | ---: | ---: |
| **Channel, RSSI & Cipher** | Ch 11 `-54 dBm` (`CCMP-128`) | Ch 11 `-56 dBm` (`CCMP-128`) | Ch 6 `-64 dBm` (`CCMP+BIP` Trans.) | Ch 11 `-56 dBm` (`SAE` `pmf=1`*) | Ch 6 `-59 dBm` (**`OWE` `CCMP+BIP`**) | Ch 11 `-54 dBm` (*`OWE` Failed -> `NONE`*) |
| **`7C` Chrome `159` Browser Down** | **`4.1 Mbps`** (`1.8–4.4`) | **`4.5 Mbps`** (`4.3–8.3`) | **`3.1 Mbps`** (`2.8–3.1`) | **`4.0 Mbps`** (`3.2–8.7`) | **`1.70 Mbps`** (`0.95–2.44` CF) | `0.98 Mbps` (`0.82–1.84` CF) |
| **`7C` Chrome `159` Browser Up** | **`23.4 Mbps`** (`12.0–23.7`, **`1.48×`**) | `15.8 Mbps` (`14.2–16.7`) | **`4.7 Mbps`** (`3.4–7.0`) | **`13.0 Mbps`** (`12.4–14.6`) | **`1.79 Mbps`** (`1.16–2.59` CF, **`2.13×`**) | `0.84 Mbps` (`0.48–1.73` CF) |
| **`7A` `100` ICMP Pings** | **`12 ms` avg** (**`0%` loss**) | `32.3 ms` avg (`1.0%` loss) | `46 ms` avg (`7%` loss) | **`16.2 ms` avg** (`0.0%` loss) | `109 ms` avg (`12%` loss, WAN) | **`33.8 ms` avg** (`0.0%` loss, WAN) |
| **`7B` `iperf3` `1S` TCP TX** | **`22.21 Mbps`** (`13.6–23.2`, **`1.72×`**) | `12.95 Mbps` (`8.8–14.6`) | `6.97 Mbps` (`5.4–7.8`) | **`15.73 Mbps`** (`14.0–16.0`) | `0.63 Mbps` (`0.58–0.79`, Ch 6) | **`13.89 Mbps`** (Ch 11 Open) |
| **`7B` `iperf3` `1S` TCP RX** | `3.41 Mbps` (`2.5–3.8`) | **`4.04 Mbps`** (`3.6–4.2`) | **`4.56 Mbps`** (`4.5–5.0`, **`1.11×`**) | `4.09 Mbps` (`4.0–4.3`) | `0.52 Mbps` (`0.47–0.58`, Ch 6) | **`3.93 Mbps`** (Ch 11 Open) |
| **`7B` `iperf3` `4S` TCP TX** | **`21.96 Mbps`** (`21.5–23.3`, **`1.25×`**) | `17.61 Mbps` (`16.2–19.1`) | `6.92 Mbps` (`6.6–8.1`) | **`15.41 Mbps`** (`14.5–16.2`) | `1.05 Mbps` (`1.00–1.05`, Ch 6) | **`13.79 Mbps`** (Ch 11 Open) |
| **`7B` `iperf3` `4S` TCP RX** | `2.88 Mbps` (`2.2–3.7`) | **`3.88 Mbps`** (`3.0–4.0`) | `3.04 Mbps` (`2.4–3.2`) | **`3.72 Mbps`** (`2.9–4.0`) | `0.42 Mbps` (`0.26–0.47`, Ch 6) | **`4.09 Mbps`** (Ch 11 Open) |
| **`7B` `iperf3` `--bidir` TCP** | `5.34 Mbps` (`2.15 TX + 3.19 RX`) | **`7.73 Mbps`** (`5.1–9.7`) | **`5.44 Mbps`** (`3.93+1.46`, **`1.92×`**) | `2.83 Mbps` (`2.2–5.0`) | `0.73 Mbps` (`0.68+0.10`, Ch 6) | **`5.23 Mbps`** (Ch 11 Open) |

*\*Cross-OS Protocol & Link-Budget Notes:*
- **Guest `OWE` Firmware State Machine:** Official Raspberry Pi OS fails `OWE` association (`invalid akm suite 1027090` / `Association request to the driver failed`) at both close and long range — and leaves `mfp = 2` wedged in `CYW43455` firmware until `wlan0` is cycled — whereas RasPutWin (`brcmfmac.sys` `1.0.54.0`) completes full encrypted `OWE` (`CCMP-128 + BIP-CMAC-128`) out of the box on both `2.4 GHz` and `5 GHz`. On `WPA3-SAE` at long range, stock Raspberry Pi OS `nmcli` required a manual `wpa_supplicant` override (`key_mgmt=SAE WPA-PSK`, `ieee80211w=1`).
- **Long-Range `5 GHz` (`Ch 36`) Physical Uplink Ceiling on Both OSes:** At the distant test spot (`-66` to `-70 dBm` `5 GHz` beacon RSSI under the overhead M.2 NVMe HAT+ copper groundplane), both RasPutWin (`BandPreference = 5 GHz Only`) and Official Raspberry Pi OS (`txpower = 31.0 dBm`, `iw retry short 15 long 15`, narrowband `20 MHz`, and minimal-IE legacy `802.11a`) discover 11–13 `5 GHz` BSSes and occasionally receive ACKs on short `30 B` `802.11 Auth` frames, yet **both OSes record `0%` `5 GHz` association** (`100%` `NO_ACK` / `status_code=16` timeout on ~200 B `AssocReq` / `SAE` handshakes) due to asymmetric PCB-antenna uplink attenuation, cleanly selecting `2.4 GHz` (`HT20`) in dual-band Auto mode.

#### 2.7.3 Bare-Metal Stress, Chaos & Reliability Validation

`brcmfmac.sys` was also validated across an automated multi-phase bare-metal torture suite (`~3.9M` packets, `994` WDI commands, `78` scans, `SoC <= 54.87 °C`, `0` `BCDC` timeouts, `0` `SDPCM` framing errors):

| Stress / Chaos Scenario | Bare-Metal Workload | Measured Result |
| :--- | :--- | :--- |
| **S1. Multi-Network / Multi-Cipher Hopping** | `27` consecutive rapid transitions across `5 GHz OWE`, `5 GHz WPA3-SAE`, and `2.4 GHz` Hidden `WPA2-PSK` | **`27 / 27` (`100%`) PASS** — connect + DHCP + ping in **`3.16 – 3.95 s`** across all 3 ciphers |
| **S2. Chaos Preemption, Mid-Handshake Abort & Bad Auth** | `5×` mid-scan connect preemptions, `4×` mid-handshake aborts, and `2×` wrong-passphrase attempts -> valid reconnect | **`11 / 11` (`100%`) PASS** — invalid passphrases rejected; valid `WPA3-SAE` recovered in **`3.72 – 3.82 s`** |
| **S3. Live Off-Channel Scans Under `5 GHz VHT80` Saturation** | `75–90 s` `iperf3 -P 4 --bidir` load while opening Windows 11 Wi-Fi flyout every `10 s` (`105` live firmware `escan` events) | **`100%` PASS** — **`124.9 – 152.9 Mbps`** sustained concurrent bidir TCP, `0` disconnects, **`0%` ping loss** |
| **S4. Extreme UDP Overload & `64 B` PPS Storm** | `300 Mbps` RX UDP (`402k` pkts), `250 Mbps` TX UDP (`335k` pkts), and `64 B` TX/RX PPS storm (`1.52M` pkts, `~98k PPS` RX) | **`100%` PASS** — `0` crashes, `0` `SDPCM` errors, `0` EAPOL drops, immediate **`3 ms` (`0%` loss)** recovery |
| **S5. `32 KB` IP Fragmentation, `32`-Stream TCP & Socket Churn** | `20×` ICMP at `1,472 B`..`32 KB` (`23` `CCMP` fragments/echo) + `iperf3 -P 32` TX/RX + `200` rapid TCP connect/close cycles | **`100%` PASS** — **`0%` loss** across all sizes (`2–6 ms`), **`210.8 Mbps` `32S` TX / `139.2 Mbps` `32S` RX** |
| **S6. Steady-State Kernel `NonPagedPool` Leak Audit** | Compare Windows `\Memory\Pool Nonpaged Bytes` across back-to-back torture passes (`160.17 MB` -> `159.76 MB`, settled `156.85 MB`) | **`0` Kernel Pool Leaks** (`-0.41 MB` delta; `-3.32 MB` settled) |
| **S7. Consecutive Cold Power-On Reset (`Cold-POR`) Cycles** | `5` back-to-back clean OS shutdowns + `10 s` AC power cuts (`WL_ON = 0`) -> cold boot -> auto-connect hidden `WPA2-PSK` | **`5 / 5` (`100%`) PASS** — online & pinging (`0%` loss) in **`78.9 – 97.3 s`** across every cold boot |

To verify stability in **degraded, high-interference airspace**, the multi-cipher chaos, scan-under-load, UDP storm, fragmentation, and socket-churn suite was also executed head-to-head across both OSes at the distant M.2-HAT-attenuated location (`-61` to `-67 dBm` congested `2.4 GHz` with `300 TU` enterprise beacon intervals):

| Long-Range Unreliable-Airspace Test | RasPutWin (`Win11 26H2`, `brcmfmac 1.0.54.0`) | Official Raspberry Pi OS (`6.18.65`, `NetworkManager` + `wpa_supplicant`) | Head-to-Head Outcome |
| :--- | :--- | :--- | :--- |
| **S1. `15×` Multi-Cipher Hopping (Auto Band)** | **`13 / 15` (`86.7%`)** — `5/5` **encrypted `OWE`**, `5/5` hidden `WPA2`, `3/5` `WPA3-SAE` (**`8.95 s` median**) | **`13 / 15` (`86.7%`)** — **`0/5` `OWE`** (unenc. `Open` fallback), `5/5` hidden `WPA2`, `3/5` `WPA3-SAE` (`21.80 s` median) | **`2.4×` faster median connect** + **`100%` encrypted `OWE`** |
| **S2. Chaos Preempt, Abort & Bad Passphrase** | **`5 / 6` (`83.3%`)** — `2/3` mid-scan preempt (`4.7–13.2 s`), **`2/2` abort recovery (`9.9–21.8 s`)**, `1/1` bad-auth recovery | `4 / 6` (`66.7%`) — `1/3` mid-scan preempt (`2/2` `WPA3` timeouts at `52.4–52.7 s`), `2/2` abort (`30.4–40.0 s`), `1/1` bad-auth (`40.2 s`) | **Higher chaos survival** & **`2–3×` faster abort recovery** |
| **S3. `60 s` Bidir Load + `6` Off-Channel Scans** | **Stayed `Connected = 1` (`0` drops)** across live flyout scans; **`0%` post-scan ping loss** | Stayed associated (`3/6` `iw scan` calls returned `-EBUSY`); `5.0%` post-scan ping loss (`208` `tx_failed` drops) | **`0%` post-scan loss** & non-blocking `WDI_TASK_SCAN` |
| **S4. `25 Mbps` UDP Overload + `64 B` PPS Storm** | **`0` crashes, `0` `SDPCM` errors, `RadioUp = YES`**, immediate ICMP recovery (`26 ms` avg) | `0` kernel crashes (`711` cumulative `tx_failed` MSDU drops), ICMP recovery (`13.4 ms` avg) | **Zero driver/firmware hangs** under heavy airtime saturation |
| **S5. Jumbo Fragmented ICMP & `200`-Socket Churn** | **`200 / 200` (`100%`)** sockets in **`6.08 s`**; `10%` loss at `1.47 KB` & `4 KB` (`0` crashes up to `32 KB` `23`-frag bursts) | `192 / 200` (`96.0%`) sockets in `13.11 s`; `0%` / `15%` / `10%` / `20%` loss at `1.47 / 4 / 16 / 32 KB` | **`100%` socket completion (`2.16×` faster)** |
| **S6. Post-Stress Driver & Silicon Audit** | **`ALL DRIVERS PASS (0 failures)`** (`SoC = 48.8 °C`, `0` `BCDC` timeouts, `0` `SDPCM` errors) | `0` `brcmfmac` kernel warnings/oopses in `dmesg` | **100% post-torture stability on both OSes** |

---

### 2.8 Category 8: 2D Display & Clean Google Chrome 159 Benchmarks

- **Windows 11 Browser:** Official native ARM64 **Google Chrome Stable `159.0.8154.113`** (`ANGLE VideoCore VII Direct3D11 vs_4_1 ps_4_1`, `V8 15.9.128`, `Skia/159`), clean `--user-data-dir`, `--disable-extensions`, `1224×585 @ dpr=1`.
- **Raspberry Pi OS Browser:** Official native ARM64 **Google Chrome Stable `159.0.8154.112`** (`ANGLE Broadcom V3D 7.1.7.0 OpenGL ES 3.1 Mesa 26.2.8`, Wayland Ozone, `V8 15.9.128`, `Skia/159`), clean `--user-data-dir`, `--disable-extensions`, `1224×585 @ dpr=1`.

| Benchmark (3-Run Median & Range) | RasPutWin Win11 (`Chrome 159.0.8154.113`) | Raspberry Pi OS (`Chrome 159.0.8154.112`) | `RasPutWin / Pi OS` | Notes |
| :--- | ---: | ---: | ---: | :--- |
| **8C. `60s` HDMI VSync & Scanout Pacing** | **`60.00 fps`** (`3,600/3,600`, `0` drops `>25ms`, `p50 16.67ms`, **`p99 16.73ms`**) | **`60.00 fps`** (`3,601/3,601`, `0` drops `>25ms`, `p50 16.67ms`, `p99 17.34ms`) | **`100.0%`** | Tighter `p99` VSync jitter on RasPutWin WDDM 2.7 |
| **8A. `MotionMark 1.3.1` Composite** | **`513.88 @ 60fps`** (`474.29 – 515.01`) | **`554.88 @ 60fps`** (`544.51 – 567.26`) | **`92.6%`** | Clean Chrome 159 on both OSes |
| — *Multiply* | **`951.67`** | `772.37` | **`123.2%`** | RasPutWin D3D11 compositor lead |
| — *Canvas Arcs* | **`695.82`** | `363.83` | **`191.2%`** | RasPutWin D2D/D3D11 Canvas lead |
| — *Leaves* | `414.19` | **`689.91`** | `60.0%` | Wayland/Skia layer batching |
| — *Paths* | `606.60` | **`7,668.17`** | `7.9%` | Mesa GLES stencil/path fast-path |
| — *Canvas Lines* | `11,574.73` | **`12,231.72`** | **`94.6%`** | Near-identical hardware line throughput |
| — *Images* | **`109.94`** | `61.68` | **`178.2%`** | RasPutWin TFU/texture upload lead |
| — *Design* | `99.37` | **`111.93`** | **`88.8%`** | DOM text/layout rasterization |
| — *Suits* | **`231.16`** | `71.58` | **`322.9%`** | RasPutWin `3.23×` SVG/clip compositing lead |
| **8B. `Speedometer 3.0` (Runs/min)** | **`6.69`** (`6.68 – 7.02`) *(Edge 159: `9.20`)* | **`9.00`** (`8.85 – 9.02`) *(Chromium 156: `5.68`)* | **`74.3%`** | CPU/DOM/GC bound (`4 KB` Win11 pages + Windows CFG/CET vs `16 KB` Linux pages) |

---

### 2.9 Category 9: VideoCore VII 3D Graphics in Clean Google Chrome 159

Both OSes ran VideoCore VII V3D at its **`960 MHz`** boost clock (`910 MHz` VPU core clock), with `0` V3D MMU faults and `0` GPU hangs/TDRs across the entire test run:

| 3D Workload (`1224×585 @ dpr=1`, Clean Chrome `159`) | RasPutWin Win11 (`960 MHz` Chrome `159`) | Raspberry Pi OS (`960 MHz` Chrome `159`) | `RasPutWin / Pi OS` | Notes |
| :--- | ---: | ---: | ---: | :--- |
| **9A. `WebGL Aquarium` — `500` Fish (`60s`)** | **`60.00 fps`** (`min 59.99, max 60.01`) | **`60.00 fps`** | **`100.0%`** | VSync-locked |
| **9A. `WebGL Aquarium` — `1,000` Fish (`60s`)** | **`60.00 fps`** (`min 59.99, max 60.00`) | **`60.00 fps`** | **`100.0%`** | VSync-locked |
| **9A. `WebGL Aquarium` — `5,000` Fish (`60s`)** | **`46.05 fps`** (`p50 46.23, max 48.0`) | `42.43 fps` | **`108.5%`** | **`+8.5%` over Pi OS** |
| **9A. `WebGL Aquarium` — `10,000` Fish (`60s`)** | **`32.47 fps`** (`p50 32.46, max 34.4`) | `27.19 fps` | **`119.4%`** | **`+19.4%` over Pi OS** |
| **9A. `WebGL Aquarium` — `20,000` Fish (`60s`)** | **`25.15 fps`** (`p50 25.57, max 27.5`) | `14.97 fps` | **`168.0%`** | **`1.68×` Pi OS** |
| **9B. `GPUScore Web 4.0` — WebGL 2.0 Test** | **`23.55`** (`7.3 fps`, `145.5 s`) | **`24.65`** (`7.6 fps`, `139.0 s`) | **`95.5%`** | Fragment-bound PBR parity |
| **9B. `GPUScore Web 4.0` — Geometry Stress** | **`106.01`** (`161.3 fps`) | `58.02` (`88.3 fps`) | **`182.7%`** | **`1.83×` Pi OS** |
| **9B. `GPUScore Web 4.0` — Draw-Call Stress** | **`582.52`** (`167.6 fps`) | **`649.87`** (`172.1 fps`) | **`89.6%` (`97.4%` FPS)** | Identical `~170 fps` ceiling |
| **9B. `GPUScore Web 4.0` — Canvas Test** | **`359.17`** (`299,949` ops) | `344.18` (`287,419` ops) | **`104.4%`** | **`+4.4%` over Pi OS** |
| **9B. `GPUScore Web 4.0` — SVG Test** | **`1,148.83`** (`14,280 ms`) | `1,134.58` (`14,460 ms`) | **`101.3%`** | **`+1.3%` over Pi OS** |
| **9B. `GPUScore Web 4.0` — Shader Pipeline** | `70.10` (`4,484 ms`, `446.1 fps`) | **`793.73`** (`396 ms`, `5,050.5 fps`) | `8.8%` | Gated by upstream Microsoft `d3dcompiler_47.dll` (`ANGLE` GLSL -> HLSL -> DXBC) |
| **9C. `Volume Shader BM` (`256×256` Raymarch)** | **`4.04 fps`** (`3.92 – 4.08`, `0` lost) | `3.96 fps` (`3.95 – 4.00`, `0` lost) | **`102.0%`** | Pure QPU compute/ALU parity |

---

## 3. Current Driver Architecture & Remaining Headroom

| Driver | Key Architecture | Current Performance & Remaining Headroom |
| :--- | :--- | :--- |
| **`vc7km` + `vc7umd11` + `bcm2712mbox`** | WDDM 2.7 Direct3D 11 (`V3D 7.1.6` + `HVS6`), dynamic `500–960 MHz` V3D / `910 MHz` VPU boost clocks, BLAKE3 shader cache | Locked `60.00 fps` VSync (`p99 = 16.73 ms`), `95.5% – 182.7%` of Linux steady-state WebGL 3D speed; cold WebGL shader compile time is dominated upstream by Microsoft `d3dcompiler_47.dll`. |
| **`brcmnvme`** | 4-queue StorPort NVMe miniport, `MmCached` + ARM64 `DC CVAC / IVAC`, `64 MiB` HMB, `ReTrim` UNMAP, watchdog-safe DPC handoff | `93.5% – 106.2%` of Linux sequential throughput (`835.9 MB/s` Gen 3 Read) and `95.9%` of Gen 2 `QD=512` 4K Read (`101.9k IOPS`); headroom remains on single-thread `Q32T1` (`43.8k – 53.6k IOPS`) and 4K random writes (`~40k IOPS`). |
| **`rp1eth`** | `NetAdapterCx 2.1` Cadence GEM, hardware `TXCOEN`/`RXCOEN` checksum + `LSOv2`/TSO offloads, `1,024`-entry cached DMA rings | `98.7% – 99.2%` of Linux wire speed (`968.6 / 961.9 Mbps` Chrome, `927.9 Mbps` TCP TX); lifting `RP1_ETH_RX_BUDGET = 128` in `Rp1EthEvtRxQueueAdvance` remains to eliminate shared `GSIV 261` contention during simultaneous heavy USB 3.0 + 1GbE RX stress. |
| **`brcmfmac`** | `WifiCx 1.1` `CYW43455` FullMAC (`1.0.54.0`), `1,024`-frag RX ring, stack `MDL`s + `SDPCM` block pre-reads, `BSS Load`/noise-aware BSSID scoring, `WPA2-PSK` / `WPA3-SAE` / encrypted `OWE` + `WDI_TASK_ROAM` | `92% – 120.8%` parity on `2.4 GHz`, full encrypted `2.4 / 5 GHz` `OWE`, `2.4×` faster weak-RF multi-cipher hopping (`8.95 s` vs `21.80 s`), and `216.1 Mbps` `5 GHz` `4S` TX (`1 ms` ping); `5 GHz` `VHT80` TCP RX (`182.7 – 185.5 Mbps`) remains bounded by single-frame SDIO `CMD53` transfers (`bus:rxglom = 0`). |
