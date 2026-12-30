#!/usr/bin/env python3
"""
Generates rich, authoritative Markdown release notes for RasPutWin GitHub Releases:
  1. High-level categorized changelog since the previous release tag (plus automatic
     detection of bumped driver, app, and firmware component versions).
  2. Quick-start installation & in-place UEFI upgrade instructions.
  3. Complete version manifest tables covering UEFI/EL3/radio firmware, bundled apps &
     boot utilities, and all 22 signed Windows 11 ARM64 kernel driver packages.
  4. Cryptographic SHA-256 checksums (SHA256SUMS.txt).

SPDX-License-Identifier: BSD-2-Clause-Patent
"""

from __future__ import annotations

import argparse
import json
import re
import subprocess
import sys
from pathlib import Path

PRERELEASE_RE = re.compile(r"-(rc|alpha|beta|preview)\b", re.IGNORECASE)

CATEGORIES = [
    "Drivers & Graphics",
    "UEFI & EL3 fTPM Firmware",
    "Apps, Media Builder & Utilities",
    "Build, CI & Verification",
    "Documentation & Community",
]


def run_git(repo_root: Path, args: list[str]) -> tuple[int, str]:
    proc = subprocess.run(
        ["git", "-C", str(repo_root), *args],
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
    )
    return proc.returncode, proc.stdout


def read_repo_text(repo_root: Path, rel_path: str, git_ref: str | None) -> str | None:
    if git_ref:
        rc, out = run_git(repo_root, ["show", f"{git_ref}:{rel_path}"])
        return out if rc == 0 else None
    p = repo_root / rel_path
    return p.read_text(encoding="utf-8", errors="replace") if p.is_file() else None


def read_repo_bytes(repo_root: Path, rel_path: str, git_ref: str | None) -> bytes | None:
    if git_ref:
        proc = subprocess.run(
            ["git", "-C", str(repo_root), "show", f"{git_ref}:{rel_path}"],
            capture_output=True,
        )
        return proc.stdout if proc.returncode == 0 else None
    p = repo_root / rel_path
    return p.read_bytes() if p.is_file() else None


def list_driver_infs(repo_root: Path, git_ref: str | None) -> list[str]:
    if git_ref:
        rc, out = run_git(repo_root, ["ls-tree", "-r", "--name-only", git_ref, "drivers"])
        if rc != 0:
            return []
        return sorted(
            line.strip()
            for line in out.splitlines()
            if re.match(r"^drivers/[^/]+/[^/]+\.inf$", line.strip())
        )
    return sorted(
        p.relative_to(repo_root).as_posix()
        for p in (repo_root / "drivers").glob("*/*.inf")
    )


def parse_inf_metadata(inf_text: str) -> dict[str, str]:
    ver_date = ""
    ver_num = "unknown"
    m_ver = re.search(r"^\s*DriverVer\s*=\s*([^;\r\n]+)", inf_text, re.MULTILINE | re.IGNORECASE)
    if m_ver:
        raw = m_ver.group(1).strip()
        if "," in raw:
            ver_date, ver_num = [part.strip() for part in raw.split(",", 1)]
        else:
            ver_num = raw

    m_cls = re.search(r"^\s*Class\s*=\s*([^;\r\n]+)", inf_text, re.MULTILINE | re.IGNORECASE)
    inf_class = m_cls.group(1).strip() if m_cls else "System"

    smap: dict[str, str] = {}
    m_str = re.search(r"\[Strings\](.*)", inf_text, re.DOTALL | re.IGNORECASE)
    if m_str:
        for k, v in re.findall(r'^\s*([A-Za-z0-9_.]+)\s*=\s*"([^"]+)"', m_str.group(1), re.MULTILINE):
            smap[k.lower()] = v.strip()

    body_no_mfg = re.sub(r"\[Manufacturer\].*?(?=\n\[|\Z)", "", inf_text, flags=re.DOTALL | re.IGNORECASE)
    m_dev = re.search(r"^\s*%([A-Za-z0-9_.]+)%\s*=\s*[A-Za-z0-9_.]+\s*,", body_no_mfg, re.MULTILINE)
    desc = smap.get(m_dev.group(1).lower(), "") if m_dev else ""

    return {
        "version": ver_num,
        "date": ver_date,
        "class": inf_class,
        "description": desc or "RasPutWin ARM64 Driver",
    }


def extract_snapshot_versions(repo_root: Path, git_ref: str | None, tag: str) -> dict:
    # 1. Drivers from INF files
    drivers: dict[str, dict[str, str]] = {}
    for rel_inf in list_driver_infs(repo_root, git_ref):
        drv_name = rel_inf.split("/")[1]
        txt = read_repo_text(repo_root, rel_inf, git_ref)
        if txt:
            drivers[drv_name] = parse_inf_metadata(txt)

    # 2. Firmware upstream pins & versions
    env_map: dict[str, str] = {}
    env_txt = read_repo_text(repo_root, "firmware/uefi-src/UPSTREAM_COMMITS.env", git_ref) or ""
    for k, v in re.findall(r'^([A-Z0-9_]+)="([^"]*)"', env_txt, re.MULTILINE):
        env_map[k] = v

    tfa_txt = read_repo_text(repo_root, "firmware/third_party/arm-trusted-firmware/Makefile", git_ref) or ""
    m_tmaj = re.search(r"^VERSION_MAJOR\s*:=\s*(\d+)", tfa_txt, re.MULTILINE)
    m_tmin = re.search(r"^VERSION_MINOR\s*:=\s*(\d+)", tfa_txt, re.MULTILINE)
    tfa_ver = f"v{m_tmaj.group(1)}.{m_tmin.group(1)}" if (m_tmaj and m_tmin) else "v2.10"

    wolf_txt = read_repo_text(repo_root, "firmware/third_party/wolfssl/wolfssl/version.h", git_ref) or ""
    m_wolf = re.search(r'#define\s+LIBWOLFSSL_VERSION_STRING\s+"([^"]+)"', wolf_txt)
    wolf_ver = m_wolf.group(1) if m_wolf else "5.9.4"

    cyw_ver = "7.45.265"
    cyw_fwid = ""
    cyw_ucode = ""
    cyw_bin = read_repo_bytes(repo_root, "drivers/brcmfmac_sdio/cyfmac43455-sdio-standard.bin", git_ref)
    if cyw_bin:
        m_cyw_line = re.search(rb"Version:\s*([0-9.]+)([^\x00\r\n]*)", cyw_bin)
        if m_cyw_line:
            cyw_ver = m_cyw_line.group(1).decode("ascii", "replace")
            tail = m_cyw_line.group(2).decode("ascii", "replace")
            m_uc = re.search(r"Ucode Ver:\s*([0-9.]+)", tail)
            m_fw = re.search(r"FWID\s*([0-9a-fA-F-]+)", tail)
            if m_uc:
                cyw_ucode = m_uc.group(1)
            if m_fw:
                cyw_fwid = m_fw.group(1)

    # 3. Shader compiler deps (Mesa & dxbc-spirv)
    shader_ps1 = read_repo_text(repo_root, "tools/windows/build_vc7_shader_deps.ps1", git_ref) or ""
    m_mesa = re.search(r"mesa-([0-9]+\.[0-9]+\.[0-9]+)", shader_ps1)
    mesa_ver = m_mesa.group(1) if m_mesa else "26.3.2"
    m_dxbc = re.search(r'\$DxbcCommitSha\s*=\s*"([0-9a-fA-F]+)"', shader_ps1)
    dxbc_sha = m_dxbc.group(1)[:7] if m_dxbc else "unknown"

    # 4. Apps & utilities
    res_h = read_repo_text(repo_root, "tools/windows/rasputwin_config/resource.h", git_ref) or ""
    m_cfg = re.search(r'#define\s+IDM_APP_VERSION_STR\s+"([^"]+)"', res_h)
    cfg_ver = m_cfg.group(1) if m_cfg else "1.0.0.0"

    media_ps1 = read_repo_text(repo_root, "tools/windows/build_rasputwin_media.ps1", git_ref) or ""
    m_med = re.search(r'\$RasPutWinMediaBuilderVersion\s*=\s*"([^"]+)"', media_ps1)
    media_ver = m_med.group(1) if m_med else "1.1.0"

    diag_c = read_repo_text(repo_root, "tools/windows/rasputwin_diag.c", git_ref) or ""
    m_diag = re.search(r'#define\s+RASPUTWIN_DIAG_VERSION\s+"([^"]+)"', diag_c)
    diag_ver = m_diag.group(1) if m_diag else "1.0.0"

    pel_c = read_repo_text(repo_root, "tools/windows/rasputwin_pe_launcher.c", git_ref) or ""
    m_pel = re.search(r'#define\s+RASPUTWIN_PE_LAUNCHER_VERSION\s+"([^"]+)"', pel_c)
    pel_ver = m_pel.group(1) if m_pel else "1.0.0"

    usb_c = read_repo_text(repo_root, "tools/windows/rasputwin_usb_boot.c", git_ref) or ""
    m_usb = re.search(r'#define\s+RASPUTWIN_USB_BOOT_VERSION\s+"([^"]+)"', usb_c)
    usb_ver = m_usb.group(1) if m_usb else "1.0.0"

    upd_cmd = read_repo_text(repo_root, "tools/windows/Update-Drivers-Live.cmd", git_ref) or ""
    m_upd = re.search(r"Version:\s*([0-9]+(?:\.[0-9]+)+)", upd_cmd, re.IGNORECASE)
    upd_ver = m_upd.group(1) if m_upd else "1.0.0"

    vc7_ver = drivers.get("vc7km", {}).get("version", "0.3.8.3")

    return {
        "drivers": drivers,
        "firmware": {
            "uefi_version": f"RasPutWin-{tag}",
            "edk2_sha": env_map.get("EDK2_COMMIT", "")[:7],
            "edk2_platforms_sha": env_map.get("EDK2_PLATFORMS_COMMIT", "")[:7],
            "edk2_non_osi_sha": env_map.get("EDK2_NON_OSI_COMMIT", "")[:7],
            "tfa_ver": tfa_ver,
            "tfa_sha": env_map.get("TFA_COMMIT", "")[:7],
            "tpm_tag": env_map.get("MS_TPM_20_REF_TAG", "v1.83r1"),
            "tpm_sha": env_map.get("MS_TPM_20_REF_COMMIT", "")[:7],
            "wolf_ver": wolf_ver,
            "wolf_sha": env_map.get("WOLFSSL_COMMIT", "")[:7],
            "cyw_ver": cyw_ver,
            "cyw_ucode": cyw_ucode,
            "cyw_fwid": cyw_fwid,
        },
        "apps": {
            "rasputwin_config.exe": cfg_ver,
            "vc7umd11.dll": f"{vc7_ver} (Mesa {mesa_ver}, dxbc-spirv {dxbc_sha})",
            "build_rasputwin_media.ps1": media_ver,
            "rasputwin_diag.exe": diag_ver,
            "rasputwin_pe_launcher.exe": pel_ver,
            "RasPutWinUsbBoot.efi": usb_ver,
            "Update-Drivers-Live.cmd": upd_ver,
        },
        "mesa_ver": mesa_ver,
        "dxbc_sha": dxbc_sha,
    }


def resolve_commit(repo_root: Path, ref: str) -> str | None:
    rc, out = run_git(repo_root, ["rev-parse", f"{ref}^{{commit}}"])
    return out.strip() if rc == 0 and out.strip() else None


def find_previous_tag(repo_root: Path, target_commit: str, current_tag: str, is_prerelease: bool) -> str | None:
    rc, out = run_git(repo_root, ["tag", "--list", "v*", "--sort=-creatordate"])
    if rc != 0:
        return None
    tags = [t.strip() for t in out.splitlines() if t.strip() and t.strip() != current_tag]

    ancestors: list[str] = []
    for cand in tags:
        cand_commit = resolve_commit(repo_root, cand)
        if not cand_commit or cand_commit == target_commit:
            continue
        rc_anc, _ = run_git(repo_root, ["merge-base", "--is-ancestor", cand_commit, target_commit])
        if rc_anc == 0:
            ancestors.append(cand)

    if not ancestors:
        return None

    # Sort chronologically by tag timestamp prefix (vYYYY.MM.DD-HHMM) descending so retagged commits preserve order
    ancestors.sort(reverse=True)

    if not is_prerelease:
        ga_ancestors = [t for t in ancestors if not PRERELEASE_RE.search(t)]
        if ga_ancestors:
            return ga_ancestors[0]
    return ancestors[0]


def classify_commit(files: list[str], subject: str) -> str:
    if any(f.startswith(("drivers/", "umd/")) for f in files):
        return "Drivers & Graphics"
    if any(f.startswith("firmware/") for f in files):
        return "UEFI & EL3 fTPM Firmware"
    if any(
        f.startswith("tools/windows/rasputwin_config/")
        or f in (
            "tools/windows/build_rasputwin_media.ps1",
            "tools/windows/Update-Drivers-Live.cmd",
            "tools/windows/rasputwin_diag.c",
            "tools/windows/rasputwin_pe_launcher.c",
            "tools/windows/rasputwin_usb_boot.c",
            "tools/windows/flipsd_mbr.c",
        )
        for f in files
    ):
        return "Apps, Media Builder & Utilities"
    if any(
        f.startswith("docs/")
        or f.endswith(".md")
        or f in ("LICENSE", "tools/sync_wiki.py", ".github/FUNDING.yml", ".github/workflows/wiki.yml")
        for f in files
    ):
        # Only treat as Build/CI if non-doc/wiki build files were also changed
        non_doc = [
            f for f in files
            if not (
                f.startswith("docs/")
                or f.endswith(".md")
                or f in ("LICENSE", "tools/sync_wiki.py", ".github/FUNDING.yml", ".github/workflows/wiki.yml")
            )
        ]
        if not non_doc:
            return "Documentation & Community"
    if any(
        f.startswith((".github/", "certs/"))
        or (f.startswith("tools/") and not f.endswith(".md"))
        for f in files
    ):
        return "Build, CI & Verification"

    low = subject.lower()
    if low.startswith("docs"):
        return "Documentation & Community"
    if low.startswith(("chore", "ci", "build")):
        return "Build, CI & Verification"
    return "Apps, Media Builder & Utilities"


def escape_inline_angle_brackets(text: str) -> str:
    parts = text.split("`")
    for i in range(0, len(parts), 2):
        parts[i] = re.sub(r"<([A-Za-z!/][^>]*)>", r"`<\1>`", parts[i])
    return "`".join(parts)


def format_commit_subject(subject: str) -> str:
    s = escape_inline_angle_brackets(subject.strip())
    # Conventional commit with scope: feat(scope): msg / chore(build): msg / docs(faq): msg
    m_conv_scope = re.match(
        r"^(?:feat|fix|perf|refactor|chore|docs|ci|build|style|test)\(([^)]+)\):\s*(.+)$",
        s,
        re.IGNORECASE,
    )
    if m_conv_scope:
        scope, rest = m_conv_scope.group(1).strip(), m_conv_scope.group(2).strip()
        rest_cap = rest[0].upper() + rest[1:] if rest else rest
        return f"**{scope}:** {rest_cap}"

    # Conventional commit without scope: docs: msg / chore: msg
    m_conv = re.match(
        r"^(?:feat|fix|perf|refactor|chore|docs|ci|build|style|test):\s*(.+)$",
        s,
        re.IGNORECASE,
    )
    if m_conv:
        rest = m_conv.group(1).strip()
        return rest[0].upper() + rest[1:] if rest else rest

    # Component prefix: brcmfmac: harden ... / rasputwin_config: add ...
    m_comp = re.match(r"^([A-Za-z0-9_.-]+):\s*(.+)$", s)
    if m_comp:
        comp, rest = m_comp.group(1).strip(), m_comp.group(2).strip()
        rest_cap = rest[0].upper() + rest[1:] if rest else rest
        return f"**`{comp}`:** {rest_cap}"

    return s[0].upper() + s[1:] if s else s


def compute_version_bumps(prev_snap: dict, cur_snap: dict) -> list[str]:
    bumps: list[str] = []

    for drv in sorted(cur_snap["drivers"]):
        cur_v = cur_snap["drivers"][drv]["version"]
        prev_v = prev_snap["drivers"].get(drv, {}).get("version")
        if prev_v is None:
            bumps.append(f"**`{drv}`** driver added (`{cur_v}`)")
        elif prev_v != cur_v:
            bumps.append(f"**`{drv}`** driver: `{prev_v}` -> `{cur_v}`")

    for app_key in (
        "rasputwin_config.exe",
        "build_rasputwin_media.ps1",
        "rasputwin_diag.exe",
        "rasputwin_pe_launcher.exe",
        "RasPutWinUsbBoot.efi",
        "Update-Drivers-Live.cmd",
    ):
        cur_v = cur_snap["apps"].get(app_key)
        prev_v = prev_snap["apps"].get(app_key)
        if prev_v and cur_v and prev_v != cur_v:
            bumps.append(f"**`{app_key}`**: `{prev_v}` -> `{cur_v}`")

    fw_pairs = [
        ("edk2_sha", "EDK2 UEFI"),
        ("edk2_platforms_sha", "edk2-platforms (RPi5)"),
        ("tfa_sha", "ARM Trusted Firmware-A (BL31)"),
        ("tpm_sha", "EL3 ms-tpm-20-ref"),
        ("wolf_sha", "EL3 wolfSSL"),
        ("cyw_ver", "CYW43455 Radio Firmware"),
    ]
    for key, label in fw_pairs:
        prev_v = prev_snap["firmware"].get(key)
        cur_v = cur_snap["firmware"].get(key)
        if prev_v and cur_v and prev_v != cur_v:
            bumps.append(f"**{label}**: `{prev_v}` -> `{cur_v}`")

    if prev_snap["mesa_ver"] != cur_snap["mesa_ver"]:
        bumps.append(f"**Mesa V3D 7.1 Shader Compiler**: `{prev_snap['mesa_ver']}` -> `{cur_snap['mesa_ver']}`")
    if prev_snap["dxbc_sha"] != cur_snap["dxbc_sha"]:
        bumps.append(f"**dxbc-spirv**: `{prev_snap['dxbc_sha']}` -> `{cur_snap['dxbc_sha']}`")

    return bumps


def collect_changelog_section(
    repo_root: Path,
    repo_slug: str,
    tag: str,
    target_commit: str,
    prev_tag: str | None,
    cur_snap: dict,
) -> list[str]:
    lines: list[str] = [f"## What's New in `{tag}`", ""]

    if not prev_tag:
        lines.append(
            "Initial public GA release of **RasPutWin** — clean-room Retail Windows 11 26H2 ARM64 "
            "UEFI + bare-metal EL3 fTPM 2.0 firmware, 22 signed ARM64 kernel drivers, VideoCore VII "
            "Direct3D 11 (`FL 10_1`) user-mode driver, hardware configuration GUI, and automated "
            "bootable USB installer builder for Raspberry Pi 5."
        )
        lines.append("")
        return lines

    lines.append(
        f"High-level summary of changes since [`{prev_tag}`](https://github.com/{repo_slug}/releases/tag/{prev_tag})."
    )
    lines.append("")

    prev_snap = extract_snapshot_versions(repo_root, prev_tag, prev_tag)
    prev_vc7 = prev_snap["drivers"].get("vc7km", {}).get("version", "")
    cur_vc7 = cur_snap["drivers"].get("vc7km", {}).get("version", "")

    if cur_vc7 == "0.4.0.0" and prev_vc7 != "0.4.0.0":
        lines.extend([
            "### Highlights",
            "",
            f"- **4K 60 fps HEVC (H.265) Hardware Video Playback (Fixes [#{3}](https://github.com/{repo_slug}/issues/3)):** "
            "Enables the Raspberry Pi 5's built-in hardware HEVC video decoder and hardware display overlays for smooth "
            "**8-bit** and **10-bit** video playback up to **4K at 60 fps**, cutting CPU usage from ~90% (with heavy dropped frames) "
            "down to **~3–12% CPU**.",
            "  - **Works out of the box — no paid codec packs needed:** Built-in Windows **Media Player**, **Google Chrome**, "
            "**VLC** (`3.0.24+` ARM64), and **mpv** automatically use hardware HEVC decoding right away. "
            "*(Note: Microsoft Edge still requires Microsoft's Store `HEVC Video Extensions` app before it will play H.265 video.)*",
            "- **Direct3D 11 Upgraded to Feature Level 11_0:** Expands compatibility for Windows 11 apps, web browsers, and games "
            "with Shader Model 5.0 support (`vc7km` `0.4.0.0`), along with display-scaler fixes for newer `BCM2712 D0` boards.",
            "- **Automatic Device Tree Updates:** The USB media builder and `Update-Drivers-Live.cmd` now automatically download and "
            "verify the latest official `bcm2712*.dtb` files from Raspberry Pi (covering Pi 5 `C1`/`D0`, Pi 500, and Compute Module 5) "
            "instead of bundling static `.dtb` binaries.",
            "",
        ])

    elif cur_vc7 == "0.4.1.0" and prev_vc7 != "0.4.1.0":
        lines.extend([
            "### Highlights",
            "",
            "- **Smooth, Artifact-Free Windows 11 Desktop & Animations (`vc7km` `0.4.1.0`):** Restores fast 1-syscall "
            "windowed swapchain blits for Start Menu, XAML, and Explorer animations, zero-initializes newly resident "
            "primary surfaces, synchronizes deferred display-list (`HVS6`) VSync retirement so front buffers are never "
            "reused early, and eliminates post-fence busy-spin stalls in `dwm.exe`.",
            "- **Rock-Solid Browser & Multi-Stream HEVC Video Playback:** Fixes a cross-process `SAND128` hardware decode "
            "detile authorization gap between Chrome's GPU and MediaFoundation utility processes (which previously froze "
            "the desktop compositor while the hardware cursor still moved) and resolves a mid-render-pass SRV hazard "
            "refresh race during concurrent multi-stream 4K60 playback.",
            "- **Graceful Software Fallback for Unsupported Video Profiles:** Cleanly declines `> 4096px` (`8K`), "
            "odd-dimension, and non-4:2:0 / 12-bit `RExt` HEVC probes without triggering `DXGI_ERROR_DEVICE_REMOVED` "
            "in web browsers or media players.",
            "- **BCM2712 C1 & D0 Display Scaler Refinements:** Validates all attached outputs in Mirror Mode (`MPO3`) and "
            "hardens `HVS6` `BGND0`/`BGND1`, rounded `PI_CMP` color-space coefficients, and full display-list writes on "
            "newer `BCM2712 D0` boards.",
            "",
        ])

    elif cur_vc7 == "0.4.2.0" and prev_vc7 != "0.4.2.0":
        lines.extend([
            "### Highlights",
            "",
            "- **Authoritative PE Binary Version Metadata & Linker Hardening Across All Drivers (`vc7km` `0.4.2.0`):** "
            "Dynamically embeds INF-sourced `VS_VERSION_INFO` resources (`FileVersion`, `ProductVersion`, `CompanyName`, "
            "`FileDescription`, `OriginalFilename`, and `VFT_DRV` class subtypes) plus `/PDBALTPATH:%_PDB%`, `/BREPRO`, "
            "`/RELEASE`, and ASLR/NX flags across all 21 compiled `.sys` kernel drivers, `vc7umd11.dll`, `vc7hevcmft.dll`, "
            "and bundled `.exe` utilities — resolving `DRIVER_VERSION=0.0.0.0` in `chrome://gpu`, `edge://gpu`, ANGLE "
            "shader-cache keys, Device Manager, and `dxdiag`.",
            "",
        ])

    bumps = compute_version_bumps(prev_snap, cur_snap)
    if bumps:
        lines.append("### Component Version Updates")
        for b in bumps:
            lines.append(f"- {b}")
        lines.append("")

    rc, log_out = run_git(
        repo_root,
        ["log", "--no-merges", "--format=%H%x09%s", f"{prev_tag}..{target_commit}"],
    )
    grouped: dict[str, list[str]] = {c: [] for c in CATEGORIES}
    if rc == 0:
        for raw in log_out.splitlines():
            if "\t" not in raw:
                continue
            sha, subj = raw.split("\t", 1)
            subj_low = subj.lower()
            if "[skip ci]" in subj_low or subj_low.startswith("docs(badge):"):
                continue
            _, files_out = run_git(repo_root, ["show", "--name-only", "--format=", sha])
            files = [f.strip() for f in files_out.splitlines() if f.strip()]
            cat = classify_commit(files, subj)
            short_sha = sha[:7]
            bullet = f"- {format_commit_subject(subj)} ([`{short_sha}`](https://github.com/{repo_slug}/commit/{sha}))"
            grouped[cat].append(bullet)

    any_commits = any(grouped[c] for c in CATEGORIES)
    if any_commits:
        for cat in CATEGORIES:
            if grouped[cat]:
                lines.append(f"### {cat}")
                lines.extend(grouped[cat])
                lines.append("")
    elif not bumps:
        lines.append("- Rebuilt and attested release artifacts from current `main` HEAD.")
        lines.append("")

    lines.append(
        f"**Full Changelog:** [`{prev_tag}...{tag}`](https://github.com/{repo_slug}/compare/{prev_tag}...{tag})"
    )
    lines.append("")
    return lines


def generate_release_notes(
    repo_root: Path,
    repo_slug: str,
    tag: str,
    manifest_path: Path | None,
    sha256_path: Path | None,
    kit_sha256: str,
    git_ref: str | None,
    is_prerelease: bool,
) -> str:
    ref_to_resolve = git_ref or "HEAD"
    target_commit = resolve_commit(repo_root, ref_to_resolve)
    if not target_commit:
        raise RuntimeError(f"Cannot resolve git commit for ref '{ref_to_resolve}'")

    cur_snap = extract_snapshot_versions(repo_root, git_ref, tag)
    prev_tag = find_previous_tag(repo_root, target_commit, tag, is_prerelease)

    # Merge WinPE flags and exact DriverVer from bundle_manifest.json when provided
    winpe_map: dict[str, bool] = {}
    if manifest_path and manifest_path.is_file():
        manifest = json.loads(manifest_path.read_text(encoding="utf-8-sig"))
        for d in manifest.get("drivers", []):
            name = d.get("Driver", "")
            winpe_map[name] = bool(d.get("WinPE", False))
            ver_raw = d.get("Version", "")
            if name in cur_snap["drivers"] and ver_raw and "," in ver_raw:
                dt, vn = [x.strip() for x in ver_raw.split(",", 1)]
                cur_snap["drivers"][name]["date"] = dt
                cur_snap["drivers"][name]["version"] = vn
    else:
        default_winpe = {
            "bcm2712gpio", "bcm2712mbox", "brcmnvme", "rp1bus",
            "rp1clk", "rp1core", "rp1eth", "rp1gpio", "rp1pwm",
        }
        for name in cur_snap["drivers"]:
            winpe_map[name] = name in default_winpe

    out: list[str] = []

    # 1. High-Level Changelog
    out.extend(collect_changelog_section(repo_root, repo_slug, tag, target_commit, prev_tag, cur_snap))
    out.append("---")
    out.append("")

    # 2. Quick Start
    out.extend([
        "## Quick Start (Windows 10 / 11 PC + Raspberry Pi 5)",
        "",
        f"1. **New USB Installer Build:** Download and extract **`RasPutWin-Installer-Kit-{tag}.zip`** on any Windows 10 or Windows 11 PC, insert a **16 GB – 128 GB USB 3.x flash drive**, and run from **Administrator PowerShell**:",
        "   ```powershell",
        "   powershell -NoProfile -ExecutionPolicy Bypass -File .\\tools\\windows\\build_rasputwin_media.ps1",
        "   ```",
        f"   See the **[Installation & Setup Guide](https://github.com/{repo_slug}/wiki/Installation-and-Setup-Guide)** for full walkthrough details.",
        f"2. **In-Place Driver & Firmware Update on an Existing Pi 5:** Extract **`RasPutWin-Installer-Kit-{tag}.zip`** directly on your Raspberry Pi 5, run `.\\ga_bundle\\tools\\Update-Drivers-Live.cmd` from an **Administrator Terminal** (suspend BitLocker first if enabled — see the **[FAQ](https://github.com/{repo_slug}/wiki/FAQ)**), and reboot once.",
        "",
        "---",
        "",
    ])

    # 3. Included Component Versions
    fw = cur_snap["firmware"]
    cyw_detail = f"Ucode `{fw['cyw_ucode']}`, FWID `{fw['cyw_fwid']}`" if fw["cyw_ucode"] else "SDIO Wi-Fi + UART Bluetooth"
    vc7_drv_ver = cur_snap["drivers"].get("vc7km", {}).get("version", "0.3.8.3")

    out.extend([
        "## Included Component Versions",
        "",
        "### UEFI, Secure Monitor & Radio Firmware",
        "",
        "| Component | Version / Revision | Details |",
        "| :--- | :--- | :--- |",
        f"| **`RPI_EFI.fd`** | `{fw['uefi_version']}` | EDK2 (`{fw['edk2_sha']}`) + `edk2-platforms` (`{fw['edk2_platforms_sha']}`) + `edk2-non-osi` (`{fw['edk2_non_osi_sha']}`); ACPI CPPC, Secure Boot, SPI NVRAM |",
        f"| **ARM Trusted Firmware-A (`BL31`)** | `{fw['tfa_ver']}` (`{fw['tfa_sha']}`) | Embedded in `RPI_EFI.fd` (`PLAT=rpi5`, PCIe SMC + EL3 fTPM) |",
        f"| **EL3 Firmware TPM 2.0 (`MSFT0101`)** | `ms-tpm-20-ref {fw['tpm_tag']}` (`{fw['tpm_sha']}`) | Bare-metal `wolfCrypt` / `wolfSSL {fw['wolf_ver']}` (`{fw['wolf_sha']}`) |",
        "| **SPI NVRAM Overlay & DTBs** | `nospi10.dtbo` *(bundled)*; `bcm2712*.dtb` *(dynamic)* | First-party `nospi10.dtbo` reserves SPI0 NOR flash; Pi 5 (`C1`/`D0`), Pi 500 & CM5 DTBs + `overlay_map.dtb` fetched dynamically from `raspberrypi/firmware` (`stable`) |",
        f"| **CYW43455 Wi-Fi & BT Firmware** | `{fw['cyw_ver']}` | {cyw_detail}; `cyfmac43455-sdio.clm_blob` & `BCM4345C0.hcd` |",
        "",
        "### Apps, User-Mode Graphics & Boot Utilities",
        "",
        "| Component | Version | Role |",
        "| :--- | :--- | :--- |",
        f"| **`rasputwin_config.exe`** | `{cur_snap['apps']['rasputwin_config.exe']}` | Native ARM64 Win32 GUI for Pi 5 EEPROM, `config.txt`, UEFI, Display & 40-Pin Interfaces |",
        f"| **`vc7umd11.dll`** | `{vc7_drv_ver}` *(with `vc7km`)* | VideoCore VII Direct3D 11 UMD (`WDDM 2.2` / `FL 11_0` + `D3D11VA` HEVC, `Mesa {cur_snap['mesa_ver']}` NIR/V3D 7.1 + `dxbc-spirv` `{cur_snap['dxbc_sha']}`) |",
        f"| **`vc7hevcmft.dll`** | `{vc7_drv_ver}` *(with `vc7km`)* | Hardware-Accelerated 4Kp60 8-bit/10-bit HEVC Media Foundation Transform (`MFT_ENUM_FLAG_HARDWARE`) |",
        f"| **`build_rasputwin_media.ps1`** | `{cur_snap['apps']['build_rasputwin_media.ps1']}` | Automated Retail Windows 11 26H2 ARM64 UUP/ISO Media & Bootable USB Builder |",
        f"| **`rasputwin_diag.exe`** | `{cur_snap['apps']['rasputwin_diag.exe']}` | Live Silicon Hardware, Driver & EL3 fTPM 2.0 Verification CLI |",
        f"| **`rasputwin_pe_launcher.exe`** | `{cur_snap['apps']['rasputwin_pe_launcher.exe']}` | WinPE First-Stage Pi 5 EEPROM Preflight & Windows Setup Launcher |",
        f"| **`RasPutWinUsbBoot.efi`** | `{cur_snap['apps']['RasPutWinUsbBoot.efi']}` | UEFI Smart USB Boot Shim (10-second \"Press any key to boot from USB...\" prompt) |",
        f"| **`Update-Drivers-Live.cmd`** | `{cur_snap['apps']['Update-Drivers-Live.cmd']}` | Live In-Place `pnputil` Driver, Config & ESP Firmware Updater |",
        "",
        f"### Windows 11 ARM64 Kernel Drivers ({len(cur_snap['drivers'])} Signed Packages)",
        "",
        "| Package | Version (`DriverVer`) | Class | Scope / WinPE | Hardware / Function |",
        "| :--- | :--- | :--- | :---: | :--- |",
    ])

    # OS drivers first (alphabetical), then optional manual-load drivers
    os_drv_names = sorted(d for d in cur_snap["drivers"] if d != "rasputwin_fixeddisk")
    opt_drv_names = [d for d in ("rasputwin_fixeddisk",) if d in cur_snap["drivers"]]

    for drv in os_drv_names:
        info = cur_snap["drivers"][drv]
        ver_disp = f"`{info['version']}` ({info['date']})" if info["date"] else f"`{info['version']}`"
        scope = "OS + WinPE" if winpe_map.get(drv, False) else "OS"
        out.append(f"| **`{drv}`** | {ver_disp} | `{info['class']}` | {scope} | {info['description']} |")

    for drv in opt_drv_names:
        info = cur_snap["drivers"][drv]
        ver_disp = f"`{info['version']}` ({info['date']})" if info["date"] else f"`{info['version']}`"
        out.append(f"| **`{drv}`** | {ver_disp} | `{info['class']}` | Optional | {info['description']} |")

    out.append("")

    # 4. SHA-256 Checksum
    if kit_sha256:
        out.extend([
            "---",
            "",
            "### SHA-256 Checksum",
            "```text",
            f"{kit_sha256.lower()}  RasPutWin-Installer-Kit-{tag}.zip",
            "```",
            "",
        ])
    elif sha256_path and sha256_path.is_file():
        sums_txt = sha256_path.read_text(encoding="utf-8").strip()
        out.extend([
            "---",
            "",
            "### SHA-256 Checksums (`SHA256SUMS.txt`)",
            "```text",
            sums_txt,
            "```",
            "",
        ])

    return "\n".join(out)


def main() -> None:
    parser = argparse.ArgumentParser(description="Generate RasPutWin GitHub Release notes.")
    parser.add_argument("--repo-root", default=".", help="Path to git repository root")
    parser.add_argument("--repo", default="jay0lee/rasputwin", help="GitHub owner/repo slug")
    parser.add_argument("--tag", required=True, help="Release tag (e.g. v2026.12.28-0153)")
    parser.add_argument("--manifest", default="", help="Path to bundle_manifest.json")
    parser.add_argument("--sha256sums", default="", help="Optional path to legacy SHA256SUMS.txt")
    parser.add_argument("--kit-sha256", default="", help="SHA-256 hex digest of RasPutWin-Installer-Kit-<tag>.zip")
    parser.add_argument("--ref", default="", help="Optional git ref/tag to inspect instead of working tree")
    parser.add_argument("--is-prerelease", default="auto", help="'true', 'false', or 'auto'")
    parser.add_argument("--out", required=True, help="Output markdown file path")
    args = parser.parse_args()

    repo_root = Path(args.repo_root).resolve()
    manifest_p = Path(args.manifest) if args.manifest else None
    sha256_p = Path(args.sha256sums) if args.sha256sums else None
    git_ref = args.ref.strip() or None
    pre_arg = args.is_prerelease.strip().lower()
    if pre_arg == "true":
        is_pre = True
    elif pre_arg == "false":
        is_pre = False
    else:
        is_pre = bool(PRERELEASE_RE.search(args.tag))

    md = generate_release_notes(
        repo_root=repo_root,
        repo_slug=args.repo.strip(),
        tag=args.tag.strip(),
        manifest_path=manifest_p,
        sha256_path=sha256_p,
        kit_sha256=args.kit_sha256.strip(),
        git_ref=git_ref,
        is_prerelease=is_pre,
    )

    out_path = Path(args.out)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(md, encoding="utf-8")
    print(f"Generated release notes for {args.tag} -> {out_path} ({len(md.splitlines())} lines)")


if __name__ == "__main__":
    main()
