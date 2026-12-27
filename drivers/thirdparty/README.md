# Third-Party Companion Drivers (`drivers/thirdparty/`)

Proprietary third-party Windows Update WHQL driver binaries are **not** stored or redistributed
in this Git repository.

During bootable USB installer creation, [`tools/windows/build_rasputwin_media.ps1`](../../tools/windows/build_rasputwin_media.ps1)
automatically downloads and verifies the official Microsoft WHQL ARM64 Realtek USB GbE / 2.5GbE
driver package (`USB\VID_0BDA&PID_8156` / `PID_8153`, `rtu56cx22arm64`) directly from the
Microsoft Update Catalog CDN (`catalog.s.download.windowsupdate.com`) onto the user's machine
(`media/ThirdPartyDrivers/rtl8156-arm64/`) and injects it alongside RasPutWin's native onboard
RP1 Gigabit Ethernet driver (`rp1eth.sys`) into `boot.wim` and `install.wim`.
