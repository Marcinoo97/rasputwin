# RasPutWin Raspberry Pi 5 UEFI & EL3 fTPM Firmware (`firmware/`)

This directory contains the ARM Trusted Firmware (`BL31`), EL3 Firmware TPM 2.0 (`ftpm-el3`),
complete corresponding third-party EL3/fTPM source trees (`third_party/`), and TianoCore EDK2
platform modules (`uefi-src/`) that produce `firmware/out/RPI_EFI.fd` for Raspberry Pi 5
(`BCM2712` C1 & D0 steppings).

## Directory Layout

- `out/`: Ready-to-boot firmware artifacts staged onto the FAT32 boot partition (`RPI_EFI.fd`, `config.txt`, `bcm2712-rpi-5-b.dtb`, `overlays/nospi10.dtbo`).
- `ftpm-el3/`: Bare-metal ARMv8-A EL3 Firmware TPM 2.0 (`MSFT0101`) SMC service backed by `ms-tpm-20-ref`, `wolfCrypt`, and encrypted NV persistence over SPI EEPROM / SMC shared memory (`build_ftpm_el3.sh`).
- `third_party/`: Complete corresponding third-party sources & license texts compiled into the standalone EL3 `BL31` Secure Monitor binary:
  - `third_party/wolfssl/`: Bare-metal `wolfCrypt` primitives & headers (`GPL-3.0-or-later`, pinned `wolfSSL/wolfssl` commit `dedb56f87ed907d8a94c340ab3d269d7f8b0acf3`, `COPYING` / `LICENSING` preserved verbatim).
  - `third_party/ms-tpm-20-ref/`: Microsoft TPM 2.0 Reference Implementation (`MIT`, pinned `microsoft/ms-tpm-20-ref` tag `v1.83r1` / `ee21db0a941decd3cac67925ea3310873af60ab3`).
  - `third_party/arm-trusted-firmware/`: ARM Trusted Firmware-A `BL31` build tree for `PLAT=rpi5` (`BSD-3-Clause`, pinned `worproject/arm-trusted-firmware` commit `682607fbd775e37fb5631508434dab9e60220c9a` with RasPutWin RPi5 EL3 SMC/fTPM hooks integrated).
- `uefi-src/`: Custom & modified EDK2 (`edk2-platforms/Platform/RaspberryPi/` & `Silicon/Broadcom/Bcm27xx/`) and TF-A platform modules (`AcpiTables` with `Dsdt.asl`, `Ssdt.asl`, `Pcct.aslc`, `Rp1.asi`, `Tpm2.aslc`; `SpiFlashFvbRuntimeDxe`; `RpiPlatformDxe`; `PlatformSmbiosDxe`; `Tpm2DeviceLibRpi5Smc`), plus `UPSTREAM_COMMITS.env` pinning exact `edk2`, `edk2-platforms`, and `edk2-non-osi` commits.

## Licensing Notice (`BL31` vs `BL33` EDK2)

Inside `firmware/out/RPI_EFI.fd`:
- The **EL3 Secure Monitor (`BL31` + `ftpm-el3`)** links `wolfCrypt` (`GPL-3.0-or-later`) with `BSD-3-Clause` (`TF-A`), `MIT` (`ms-tpm-20-ref`), and `BSD-2-Clause-Patent` (`ftpm-el3` platform glue) and is distributed under **GNU GPLv3** (`firmware/third_party/wolfssl/COPYING`), with 100% of its Complete Corresponding Source included directly in `firmware/ftpm-el3/` and `firmware/third_party/`.
- The **EL2 Non-Secure UEFI payload (`BL33` EDK2 @ `0x44000`)** is a separate standalone executable licensed under **`BSD-2-Clause-Patent`**.
- **Zero** `wolfCrypt` or GPL code is linked into any Windows kernel-mode or user-mode driver (`drivers/*`, `umd/*`) or utility (`tools/*`).

## Reproducible Cross-Build (Linux `aarch64-linux-gnu-gcc`)

1. **Prerequisites (Ubuntu 22.04/24.04 or Debian Bookworm):**
   ```bash
   sudo apt-get install -y build-essential gcc-aarch64-linux-gnu acpica-tools \
       uuid-dev python3 python3-distutils git nasm device-tree-compiler
   ```
2. **Build `libftpm_el3.a` and `bl31.bin` completely offline from `firmware/third_party/`:**
   ```bash
   ./firmware/ftpm-el3/build_ftpm_el3.sh
   make -C firmware/third_party/arm-trusted-firmware \
       CROSS_COMPILE=aarch64-linux-gnu- \
       PLAT=rpi5 PRELOADED_BL33_BASE=0x44000 RPI3_PRELOADED_DTB_BASE=0x1F0000 \
       SUPPORT_VFP=1 SMC_PCI_SUPPORT=1 \
       FTPM_EL3_LIB="$(pwd)/firmware/ftpm-el3/libftpm_el3.a" DEBUG=0 all
   ```
3. **Full `RPI_EFI.fd` Build (with pinned `edk2` + `edk2-platforms` + `edk2-non-osi` from `firmware/uefi-src/UPSTREAM_COMMITS.env`):**
   ```bash
   source firmware/uefi-src/UPSTREAM_COMMITS.env
   mkdir -p /tmp/rpi5-uefi && cd /tmp/rpi5-uefi
   git clone "$EDK2_REPO" edk2 && git -C edk2 checkout "$EDK2_COMMIT" && git -C edk2 submodule update --init
   git clone "$EDK2_PLATFORMS_REPO" edk2-platforms && git -C edk2-platforms checkout "$EDK2_PLATFORMS_COMMIT"
   git clone "$EDK2_NON_OSI_REPO" edk2-non-osi && git -C edk2-non-osi checkout "$EDK2_NON_OSI_COMMIT"
   cp -a /path/to/RasPutWin/firmware/uefi-src/* .
   ./build.sh --model 5
   ```
