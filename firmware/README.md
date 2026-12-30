# RasPutWin Raspberry Pi 5 UEFI & EL3 fTPM Firmware (`firmware/`)

This directory contains the ARM Trusted Firmware (`BL31`), EL3 Firmware TPM 2.0 (`ftpm-el3`),
complete corresponding third-party EL3/fTPM source trees (`third_party/`), and TianoCore EDK2
platform modules (`uefi-src/`) that produce `firmware/out/RPI_EFI.fd` for Raspberry Pi 5
(`BCM2712` C1 & D0 steppings).

## Directory Layout

- `overlays/nospi10.dts`: First-party `BSD-2-Clause-Patent` Devicetree overlay source reserving SPI0 NOR flash for runtime UEFI NVRAM & fTPM NV (compiled to `out/overlays/nospi10.dtbo` by `build_firmware_ci.sh`).
- `out/`: Ready-to-boot first-party firmware artifacts (`RPI_EFI.fd`, `config.txt`, `overlays/nospi10.dtbo`). Upstream BCM2712 Device Tree Blobs (`bcm2712*.dtb` covering Pi 5 `C1`/`D0`, Pi 500, and CM5/CM5 Lite, plus `overlays/overlay_map.dtb` & `overlays/bcm2712d0.dtbo`) are **not** stored in git or redistributed in release bundles; `build_rasputwin_media.ps1` and `Update-Drivers-Live.cmd` dynamically discover, download, and FDT-verify them directly from `raspberrypi/firmware` (`stable`) onto the user's machine.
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

## Reproducible Native ARM64 Build (`ubuntu-24.04-arm` CI or Local Linux)

Official `RPI_EFI.fd` images are built and verified automatically on native ARM64 Linux (`ubuntu-24.04-arm`) in GitHub Actions via [`build_firmware_ci.sh`](build_firmware_ci.sh) (see [`.github/workflows/ci.yml`](../.github/workflows/ci.yml)):

```bash
sudo apt-get update && sudo apt-get install -y \
    build-essential acpica-tools uuid-dev python3 git nasm device-tree-compiler rsync

# Builds libftpm_el3.a + TF-A BL31 + pinned EDK2 RPi5 -> firmware/out/RPI_EFI.fd and verifies invariants
./firmware/build_firmware_ci.sh
```

*(When cross-compiling on an `x86_64` Linux host instead of native `aarch64`, also install `gcc-aarch64-linux-gnu`; both `ftpm-el3/build_ftpm_el3.sh` and `uefi-src/build.sh` auto-detect native `aarch64` vs `aarch64-linux-gnu-`.)*
