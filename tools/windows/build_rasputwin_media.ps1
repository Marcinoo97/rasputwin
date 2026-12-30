<#
.SYNOPSIS
    Downloads the latest stable Retail GA Windows 11 ARM64 build (26H2 / 26300.xxxx),
    injects RasPutWin drivers via native DISM into boot.wim and install.wim,
    and builds a bootable Raspberry Pi 5 USB installer.
#>
[CmdletBinding()]
param(
    [string]$BundleDir = "",
    [string]$BundleZip = "",
    [string]$IsoPath   = "",
    [string]$MediaDir  = "",
    [string]$WorkDir   = "",
    [string]$UupUpdateId = "",
    [ValidateSet("", "Home", "Pro", "Home+Pro", "All")]
    [string]$Edition = "",
    [switch]$RefreshBaseMedia,
    [switch]$IncludeUpdates,
    [switch]$SkipUsbFlash,
    [switch]$ResumeFromWorkDir,
    [switch]$UsbOnly,
    [switch]$UpdateCachedWims,
    [switch]$UpdateBootShimOnly,
    [switch]$EnableLabRemoteAccess,
    [string]$SshPublicKey = ""
)

$ErrorActionPreference = "Stop"
$RasPutWinMediaBuilderVersion = "1.3.0"

$ScriptBaseDir = if ((Test-Path (Join-Path $PSScriptRoot "..\..\drivers")) -or (Test-Path (Join-Path $PSScriptRoot "..\..\ga_bundle"))) {
    (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
} else {
    $PSScriptRoot
}
if (-not $BundleDir) { $BundleDir = Join-Path $ScriptBaseDir "ga_bundle" }
if (-not $MediaDir)  { $MediaDir  = Join-Path $ScriptBaseDir "media" }
if (-not $WorkDir)   { $WorkDir   = Join-Path $ScriptBaseDir "ga_work" }

function Get-FreeDriveLetter {
    $used = (Get-PSDrive -PSProvider FileSystem).Name
    foreach ($c in [char[]]('T','U','V','W','X','Y','Z','M','N','O','P','Q','R','S')) {
        if ($used -notcontains [string]$c) { return [string]$c }
    }
    throw "No free drive letters available"
}

function Invoke-Checked {
    param([string]$Exe, [string[]]$ArgList)
    Write-Host ">> $Exe $($ArgList -join ' ')"
    & $Exe @ArgList | Out-Host
    if ($LASTEXITCODE -ne 0) {
        throw "$Exe failed with exit code $LASTEXITCODE"
    }
}

function Import-OfflineDriverCa {
    param([string]$MountPath, [string]$CerPath)
    Import-Certificate -FilePath $CerPath -CertStoreLocation 'Cert:\LocalMachine\Root' -ErrorAction SilentlyContinue | Out-Null
    Import-Certificate -FilePath $CerPath -CertStoreLocation 'Cert:\LocalMachine\TrustedPublisher' -ErrorAction SilentlyContinue | Out-Null
    $certObj = New-Object System.Security.Cryptography.X509Certificates.X509Certificate2($CerPath)
    $tp = $certObj.Thumbprint
    $blob = (Get-ItemProperty "HKLM:\SOFTWARE\Microsoft\SystemCertificates\Root\Certificates\$tp" -Name Blob).Blob
    $softHive = Join-Path $MountPath "Windows\System32\Config\SOFTWARE"
    & cmd.exe /c "reg.exe unload HKLM\TempOffSoft >nul 2>&1" | Out-Null
    Invoke-Checked "reg.exe" @("load", "HKLM\TempOffSoft", $softHive)
    try {
        foreach ($store in @("Root", "TrustedPublisher")) {
            $k = "HKLM:\TempOffSoft\Microsoft\SystemCertificates\$store\Certificates\$tp"
            New-Item -Path $k -Force | Out-Null
            New-ItemProperty -Path $k -Name "Blob" -PropertyType Binary -Value $blob -Force | Out-Null
        }
    } finally {
        [GC]::Collect()
        [GC]::WaitForPendingFinalizers()
        Start-Sleep -Milliseconds 300
        Invoke-Checked "reg.exe" @("unload", "HKLM\TempOffSoft")
    }
}

function Sync-OfflineDriversFromDir {
    param([string]$MountPath, [string]$DriverRoot)
    $targetInfNames = @(Get-ChildItem -Path $DriverRoot -Recurse -Filter "*.inf" | ForEach-Object { $_.Name.ToLowerInvariant() })
    if ($targetInfNames.Count -gt 0) {
        $drvOut = (& dism.exe "/Image:$MountPath" "/Get-Drivers") -join "`n"
        $blocks = $drvOut -split '(?=Published Name\s*:)'
        $oemToRemove = @()
        foreach ($blk in $blocks) {
            if ($blk -match 'Published Name\s*:\s*(oem\d+\.inf)') {
                $pub = $Matches[1].Trim()
                if ($blk -match 'Original File Name\s*:\s*([^\r\n]+)') {
                    $orig = [System.IO.Path]::GetFileName($Matches[1].Trim()).ToLowerInvariant()
                    if ($targetInfNames -contains $orig) {
                        $oemToRemove += "/Driver:$pub"
                    }
                }
            }
        }
        if ($oemToRemove.Count -gt 0) {
            Invoke-Checked "dism.exe" (@("/Image:$MountPath", "/Remove-Driver") + $oemToRemove)
        }
    }
    foreach ($legacyLeaf in @("brcmfmac_sdio.sys", "cyfmac43455-sdio-standard.bin", "brcmfmac43455-sdio.txt")) {
        $legacyPath = Join-Path $MountPath "Windows\System32\drivers\$legacyLeaf"
        if (Test-Path $legacyPath) {
            Remove-Item -Path $legacyPath -Force -ErrorAction SilentlyContinue
        }
    }
    Invoke-Checked "dism.exe" @("/Image:$MountPath", "/Add-Driver", "/Driver:$DriverRoot", "/Recurse", "/ForceUnsigned")
}

if (-not ("RasPutWin.RegPrivilege" -as [type])) {
    Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;

namespace RasPutWin {
    public static class RegPrivilege {
        [DllImport("advapi32.dll", SetLastError = true)]
        private static extern bool OpenProcessToken(IntPtr ProcessHandle, uint DesiredAccess, out IntPtr TokenHandle);
        [DllImport("advapi32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        private static extern bool LookupPrivilegeValue(string lpSystemName, string lpName, out long lpLuid);
        [DllImport("advapi32.dll", SetLastError = true)]
        private static extern bool AdjustTokenPrivileges(IntPtr TokenHandle, bool DisableAll, ref TOKEN_PRIVILEGES NewState, int BufferLength, IntPtr PreviousState, IntPtr ReturnLength);
        [DllImport("kernel32.dll")]
        private static extern IntPtr GetCurrentProcess();
        [DllImport("kernel32.dll")]
        private static extern bool CloseHandle(IntPtr hObject);

        [DllImport("advapi32.dll", CharSet = CharSet.Unicode)]
        private static extern int RegOpenKeyExW(UIntPtr hKey, string lpSubKey, int ulOptions, int samDesired, out IntPtr phkResult);
        [DllImport("advapi32.dll", CharSet = CharSet.Unicode)]
        private static extern int RegSetValueExW(IntPtr hKey, string lpValueName, int Reserved, int dwType, ref uint lpData, int cbData);
        [DllImport("advapi32.dll", CharSet = CharSet.Unicode)]
        private static extern int RegDeleteValueW(IntPtr hKey, string lpValueName);
        [DllImport("advapi32.dll")]
        private static extern int RegCloseKey(IntPtr hKey);

        [StructLayout(LayoutKind.Sequential)]
        private struct TOKEN_PRIVILEGES {
            public int PrivilegeCount;
            public long Luid;
            public int Attributes;
        }

        private static readonly UIntPtr HKEY_LOCAL_MACHINE = new UIntPtr(0x80000002u);
        private const int REG_OPTION_BACKUP_RESTORE = 0x00000004;
        private const int KEY_WRITE = 0x00020006;
        private const int REG_DWORD = 4;

        public static void EnableBackupRestore() {
            IntPtr hTok;
            if (!OpenProcessToken(GetCurrentProcess(), 0x28u, out hTok)) return;
            try {
                foreach (string priv in new[] { "SeBackupPrivilege", "SeRestorePrivilege" }) {
                    long luid;
                    if (LookupPrivilegeValue(null, priv, out luid)) {
                        TOKEN_PRIVILEGES tp = new TOKEN_PRIVILEGES { PrivilegeCount = 1, Luid = luid, Attributes = 2 };
                        AdjustTokenPrivileges(hTok, false, ref tp, 0, IntPtr.Zero, IntPtr.Zero);
                    }
                }
            } finally {
                CloseHandle(hTok);
            }
        }

        public static void SetDwordBackup(string subKey, string valueName, uint data) {
            EnableBackupRestore();
            IntPtr hk;
            int rc = RegOpenKeyExW(HKEY_LOCAL_MACHINE, subKey, REG_OPTION_BACKUP_RESTORE, KEY_WRITE, out hk);
            if (rc != 0) throw new InvalidOperationException("RegOpenKeyExW failed (" + rc + ") on " + subKey);
            try {
                rc = RegSetValueExW(hk, valueName, 0, REG_DWORD, ref data, 4);
                if (rc != 0) throw new InvalidOperationException("RegSetValueExW failed (" + rc + ") on " + valueName);
            } finally {
                RegCloseKey(hk);
            }
        }

        public static void DeleteValueBackup(string subKey, string valueName) {
            EnableBackupRestore();
            IntPtr hk;
            int rc = RegOpenKeyExW(HKEY_LOCAL_MACHINE, subKey, REG_OPTION_BACKUP_RESTORE, KEY_WRITE, out hk);
            if (rc != 0) return;
            try {
                RegDeleteValueW(hk, valueName);
            } finally {
                RegCloseKey(hk);
            }
        }
    }
}
"@
}

function Set-OfflineBrcmNvmePriority {
    param([string]$LoadedSysKey)
    $drvPkgs = "HKLM:\$LoadedSysKey\DriverDatabase\DriverPackages"
    if (Test-Path $drvPkgs) {
        Get-ChildItem $drvPkgs -ErrorAction SilentlyContinue |
            Where-Object { $_.PSChildName -like "brcmnvme.inf_arm64_*" } |
            ForEach-Object {
                $subKey = "$LoadedSysKey\DriverDatabase\DriverPackages\$($_.PSChildName)"
                [RasPutWin.RegPrivilege]::SetDwordBackup($subKey, "SignerScore", [uint32]0x0d000003)
            }
    }
    [RasPutWin.RegPrivilege]::DeleteValueBackup("$LoadedSysKey\DriverDatabase\DeviceIds\PCI\CC_010802", "stornvme.inf")
}

function Ensure-Rtl8156Arm64WhqlDriver {
    param([Parameter(Mandatory = $true)][string]$CacheRootDir)

    $rtlDir  = Join-Path $CacheRootDir "ThirdPartyDrivers\rtl8156-arm64"
    $sysPath = Join-Path $rtlDir "rtu56cx22arm64.sys"
    $catPath = Join-Path $rtlDir "rtu56cx22arm64.cat"
    $infPath = Join-Path $rtlDir "rtu56cx22arm64.INF"

    $pinnedCabUrl    = "https://catalog.s.download.windowsupdate.com/c/msdownload/update/driver/drvs/2026/08/39b51778-b5a5-4f99-b816-904f86bb6bd8_0e00ad636cb6c7f4c55bfc7a776a129dbaf36629.cab"
    $pinnedCabSha256 = "54CAD252CD897EFB6C84CFCB1441839763FE5B062D07E76BAD6C4C95DE4C27A1"
    $pinnedSysSha256 = "B6F88A3F5443DB59A633C401AB90DF5EBB9D1F180B53935C37767C885AAD2B9B"
    $pinnedCatSha256 = "CB4BEF2D3196EF6BEDD76D00BD600150C0A98C03A84F31624F8DA0D32426C587"
    $pinnedInfSha256 = "4D69AD5C1DCE503ACD2E0AA18BD5FF338D59B1EA93C3902EDE2148A53C552F24"

    if ((Test-Path $sysPath) -and (Test-Path $catPath) -and (Test-Path $infPath)) {
        $curSysSha = (Get-FileHash -LiteralPath $sysPath -Algorithm SHA256).Hash.ToUpperInvariant()
        $curCatSha = (Get-FileHash -LiteralPath $catPath -Algorithm SHA256).Hash.ToUpperInvariant()
        if ($curSysSha -eq $pinnedSysSha256 -and $curCatSha -eq $pinnedCatSha256) {
            Write-Host "Using cached WHQL Realtek RTL8156 ARM64 USB Ethernet driver: $rtlDir" -ForegroundColor Cyan
            return $rtlDir
        }
    }

    Write-Host "Downloading official Microsoft WHQL Realtek RTL8156 ARM64 USB Ethernet driver from Microsoft Update Catalog..." -ForegroundColor Cyan
    Ensure-DirectoryClean $rtlDir
    $tmpCab = Join-Path $env:TEMP "rtl8156_whql_arm64.cab"
    Remove-Item -LiteralPath $tmpCab -Force -ErrorAction SilentlyContinue

    $downloadedPinned = $false
    try {
        Invoke-Checked "C:\Windows\System32\curl.exe" @("-sL", "--fail", "--retry", "3", "-o", $tmpCab, $pinnedCabUrl)
        $cabSha = (Get-FileHash -LiteralPath $tmpCab -Algorithm SHA256).Hash.ToUpperInvariant()
        if ($cabSha -eq $pinnedCabSha256) {
            $downloadedPinned = $true
        } else {
            Write-Host "Pinned CAB SHA-256 changed ($cabSha); falling back to live Microsoft Update Catalog query..." -ForegroundColor Yellow
        }
    } catch {
        Write-Host "Pinned CAB download failed ($($_.Exception.Message)); querying Microsoft Update Catalog..." -ForegroundColor Yellow
    }

    if ($downloadedPinned) {
        Invoke-Checked "C:\Windows\System32\expand.exe" @($tmpCab, "-F:*", $rtlDir) | Out-Null
        Remove-Item -LiteralPath $tmpCab -Force -ErrorAction SilentlyContinue
        if (-not (Test-Path $sysPath) -or -not (Test-Path $catPath) -or -not (Test-Path $infPath)) {
            throw "Expanded Realtek RTL8156 CAB is missing rtu56cx22arm64.{sys,cat,INF}"
        }
        if ((Get-FileHash -LiteralPath $sysPath -Algorithm SHA256).Hash.ToUpperInvariant() -ne $pinnedSysSha256 -or
            (Get-FileHash -LiteralPath $catPath -Algorithm SHA256).Hash.ToUpperInvariant() -ne $pinnedCatSha256 -or
            (Get-FileHash -LiteralPath $infPath -Algorithm SHA256).Hash.ToUpperInvariant() -ne $pinnedInfSha256) {
            throw "Expanded Realtek RTL8156 ARM64 driver SHA-256 verification failed"
        }
    } else {
        # Live Microsoft Update Catalog fallback for USB\VID_0BDA&PID_8156 ARM64
        $searchHtml = (Invoke-WebRequest -UseBasicParsing -Uri "https://www.catalog.update.microsoft.com/Search.aspx?q=USB%5CVID_0BDA%26PID_8156").Content
        $guids = @([regex]::Matches($searchHtml, '[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}') | ForEach-Object { $_.Value } | Select-Object -Unique)
        $resolved = $false
        foreach ($uid in $guids) {
            $postBody = @{ updateIDs = "[{`"size`":0,`"languages`":`"`",`"uidInfo`":`"$uid`",`"updateID`":`"$uid`"}]" }
            $dlHtml = (Invoke-WebRequest -UseBasicParsing -Method Post -Uri "https://www.catalog.update.microsoft.com/DownloadDialog.aspx" -Body $postBody).Content
            $cabMatch = [regex]::Match($dlHtml, 'https://catalog\.s\.download\.windowsupdate\.com/[^''"\s]+\.cab')
            if (-not $cabMatch.Success) { continue }
            Remove-Item -LiteralPath $tmpCab -Force -ErrorAction SilentlyContinue
            Ensure-DirectoryClean $rtlDir
            & C:\Windows\System32\curl.exe -sL --fail --retry 2 -o $tmpCab $cabMatch.Value
            if ($LASTEXITCODE -ne 0 -or -not (Test-Path $tmpCab)) { continue }
            & C:\Windows\System32\expand.exe $tmpCab -F:* $rtlDir | Out-Null
            if ((Test-Path $sysPath) -and (Test-Path $catPath) -and (Test-Path $infPath)) {
                $resolved = $true
                break
            }
        }
        Remove-Item -LiteralPath $tmpCab -Force -ErrorAction SilentlyContinue
        if (-not $resolved) {
            throw "Failed to download ARM64 Realtek RTL8156 WHQL driver from Microsoft Update Catalog"
        }
    }

    $sysSig = Get-AuthenticodeSignature -LiteralPath $sysPath
    $catSig = Get-AuthenticodeSignature -LiteralPath $catPath
    if ($sysSig.Status -ne "Valid" -or $catSig.Status -ne "Valid") {
        throw "Realtek RTL8156 Authenticode WHQL signature check failed (sys=$($sysSig.Status), cat=$($catSig.Status))"
    }
    Write-Host "Verified WHQL Realtek RTL8156 ARM64 USB Ethernet driver in $rtlDir" -ForegroundColor Green
    return $rtlDir
}

function Test-ValidFdtBlob {
    param(
        [Parameter(Mandatory = $true)][string]$Path,
        [int]$MinBytes = 256,
        [int]$MaxBytes = 126976,
        [string[]]$RequiredMarkers = @()
    )
    if (-not (Test-Path -LiteralPath $Path)) { return $false }
    $bytes = [System.IO.File]::ReadAllBytes($Path)
    if ($bytes.Length -lt $MinBytes -or $bytes.Length -gt $MaxBytes) { return $false }
    if ($bytes[0] -ne 0xD0 -or $bytes[1] -ne 0x0D -or $bytes[2] -ne 0xFE -or $bytes[3] -ne 0xED) { return $false }
    $fdtLen = ([int]$bytes[4] -shl 24) -bor ([int]$bytes[5] -shl 16) -bor ([int]$bytes[6] -shl 8) -bor [int]$bytes[7]
    if ($fdtLen -ne $bytes.Length) { return $false }
    if ($RequiredMarkers.Count -gt 0) {
        $rawLatin1 = [System.Text.Encoding]::GetEncoding(28591).GetString($bytes)
        foreach ($marker in $RequiredMarkers) {
            if ($rawLatin1.IndexOf($marker, [System.StringComparison]::Ordinal) -lt 0) { return $false }
        }
    }
    return $true
}

function Test-ValidRpi5Dtb {
    param([Parameter(Mandatory = $true)][string]$Path)
    # Must fit safely inside config.txt 128 KB window [0x1f0000..0x210000) with overlay headroom
    # and expose brcm,bcm2712 + spi10 (target of first-party nospi10.dtbo).
    return (Test-ValidFdtBlob -Path $Path -MinBytes 32768 -MaxBytes 126976 -RequiredMarkers @("brcm,bcm2712", "spi10`0"))
}

function Get-UpstreamBcm2712DtbNames {
    param([string]$CacheDir = "")

    $fallbackNames = @(
        "bcm2712-d-rpi-5-b.dtb",
        "bcm2712-rpi-5-b.dtb",
        "bcm2712-rpi-500.dtb",
        "bcm2712-rpi-cm5-cm4io.dtb",
        "bcm2712-rpi-cm5-cm5io.dtb",
        "bcm2712-rpi-cm5l-cm4io.dtb",
        "bcm2712-rpi-cm5l-cm5io.dtb",
        "bcm2712d0-rpi-5-b.dtb"
    )

    $apiUrls = @(
        "https://api.github.com/repos/raspberrypi/firmware/contents/boot?ref=stable",
        "https://api.github.com/repos/raspberrypi/firmware/contents/boot?ref=master"
    )
    foreach ($apiUrl in $apiUrls) {
        $tmpJson = Join-Path $env:TEMP ("rasputwin_fw_tree_{0}.json" -f [Guid]::NewGuid().ToString("N"))
        try {
            & C:\Windows\System32\curl.exe -sL --fail --max-time 15 `
                -H "Accept: application/vnd.github+json" `
                -H "User-Agent: RasPutWin-MediaBuilder" `
                -o $tmpJson $apiUrl
            if ($LASTEXITCODE -eq 0 -and (Test-Path -LiteralPath $tmpJson)) {
                $entries = Get-Content -LiteralPath $tmpJson -Raw -Encoding UTF8 | ConvertFrom-Json
                $discovered = @(
                    $entries |
                        Where-Object { $_.type -eq "file" -and $_.name -match '^bcm2712[a-z0-9_-]*\.dtb$' } |
                        ForEach-Object { [string]$_.name } |
                        Sort-Object -Unique
                )
                if ($discovered.Count -ge 2) {
                    Write-Host ("Discovered {0} BCM2712 Device Trees dynamically from raspberrypi/firmware: {1}" -f $discovered.Count, ($discovered -join ", ")) -ForegroundColor Cyan
                    return $discovered
                }
            }
        } catch {
            # Fall through to next mirror or rate-limit fallback list
        } finally {
            Remove-Item -LiteralPath $tmpJson -Force -ErrorAction SilentlyContinue
        }
    }

    $merged = [System.Collections.Generic.HashSet[string]]::new([System.StringComparer]::OrdinalIgnoreCase)
    foreach ($n in $fallbackNames) { [void]$merged.Add($n) }
    if ($CacheDir -and (Test-Path -LiteralPath $CacheDir)) {
        Get-ChildItem -LiteralPath $CacheDir -Filter "bcm2712*.dtb" -File -ErrorAction SilentlyContinue | ForEach-Object {
            if (Test-ValidRpi5Dtb -Path $_.FullName) { [void]$merged.Add($_.Name) }
        }
    }
    $result = @($merged | Sort-Object)
    Write-Host ("Using fallback BCM2712 Device Tree list ({0} files): {1}" -f $result.Count, ($result -join ", ")) -ForegroundColor Yellow
    return $result
}

function Ensure-Rpi5DeviceTrees {
    param([Parameter(Mandatory = $true)][string]$CacheRootDir)

    $dtbDir = Join-Path $CacheRootDir "ThirdPartyFirmware"
    $ovDir  = Join-Path $dtbDir "overlays"
    New-Item -ItemType Directory -Path $dtbDir, $ovDir -Force | Out-Null

    $dtbNames = Get-UpstreamBcm2712DtbNames -CacheDir $dtbDir
    $baseUrls = @(
        "https://raw.githubusercontent.com/raspberrypi/firmware/stable/boot",
        "https://raw.githubusercontent.com/raspberrypi/firmware/master/boot"
    )

    Write-Host "Downloading & FDT-validating BCM2712 Device Trees (Pi 5 / Pi 500 / CM5) from raspberrypi/firmware..." -ForegroundColor Cyan
    foreach ($name in $dtbNames) {
        $dstPath = Join-Path $dtbDir $name
        $tmpPath = Join-Path $env:TEMP "rasputwin_${name}"
        Remove-Item -LiteralPath $tmpPath -Force -ErrorAction SilentlyContinue

        $fetched = $false
        foreach ($baseUrl in $baseUrls) {
            $url = "$baseUrl/$name"
            & C:\Windows\System32\curl.exe -sL --fail --retry 3 -o $tmpPath $url
            if ($LASTEXITCODE -eq 0 -and (Test-ValidRpi5Dtb -Path $tmpPath)) {
                Move-Item -LiteralPath $tmpPath -Destination $dstPath -Force
                $fetched = $true
                break
            }
            Remove-Item -LiteralPath $tmpPath -Force -ErrorAction SilentlyContinue
        }

        if (-not $fetched) {
            if (Test-ValidRpi5Dtb -Path $dstPath) {
                Write-Host "  Using valid cached $name ($((Get-Item -LiteralPath $dstPath).Length) bytes)" -ForegroundColor Yellow
            } else {
                throw "Failed to download or validate BCM2712 Device Tree '$name' from github.com/raspberrypi/firmware"
            }
        } else {
            Write-Host "  Verified $name ($((Get-Item -LiteralPath $dstPath).Length) bytes, FDT 0xD00DFEED)" -ForegroundColor Green
        }
    }

    $overlaySpecs = @(
        @{ Rel = "overlays/overlay_map.dtb"; Leaf = "overlay_map.dtb"; Min = 512; Max = 65536; Markers = @("bcm2712") },
        @{ Rel = "overlays/bcm2712d0.dtbo";  Leaf = "bcm2712d0.dtbo";  Min = 256; Max = 65536; Markers = @("brcm,bcm2712") }
    )
    foreach ($spec in $overlaySpecs) {
        $dstOv = Join-Path $ovDir $spec.Leaf
        $tmpOv = Join-Path $env:TEMP "rasputwin_$($spec.Leaf)"
        Remove-Item -LiteralPath $tmpOv -Force -ErrorAction SilentlyContinue
        $fetchedOv = $false
        foreach ($baseUrl in $baseUrls) {
            & C:\Windows\System32\curl.exe -sL --fail --retry 3 -o $tmpOv "$baseUrl/$($spec.Rel)"
            if ($LASTEXITCODE -eq 0 -and (Test-ValidFdtBlob -Path $tmpOv -MinBytes $spec.Min -MaxBytes $spec.Max -RequiredMarkers $spec.Markers)) {
                Move-Item -LiteralPath $tmpOv -Destination $dstOv -Force
                $fetchedOv = $true
                break
            }
            Remove-Item -LiteralPath $tmpOv -Force -ErrorAction SilentlyContinue
        }
        if (-not $fetchedOv) {
            if (Test-ValidFdtBlob -Path $dstOv -MinBytes $spec.Min -MaxBytes $spec.Max -RequiredMarkers $spec.Markers) {
                Write-Host "  Using valid cached overlays/$($spec.Leaf)" -ForegroundColor Yellow
            } else {
                throw "Failed to download or validate '$($spec.Rel)' from github.com/raspberrypi/firmware"
            }
        } else {
            Write-Host "  Verified overlays/$($spec.Leaf) ($((Get-Item -LiteralPath $dstOv).Length) bytes, FDT 0xD00DFEED)" -ForegroundColor Green
        }
    }

    $dstLic = Join-Path $dtbDir "COPYING.linux"
    $tmpLic = Join-Path $env:TEMP "rasputwin_COPYING.linux"
    Remove-Item -LiteralPath $tmpLic -Force -ErrorAction SilentlyContinue
    foreach ($baseUrl in $baseUrls) {
        & C:\Windows\System32\curl.exe -sL --fail --retry 2 -o $tmpLic "$baseUrl/COPYING.linux"
        if ($LASTEXITCODE -eq 0 -and (Test-Path -LiteralPath $tmpLic)) {
            $licItem = Get-Item -LiteralPath $tmpLic
            if ($licItem.Length -ge 1024 -and $licItem.Length -le 131072) {
                $licTxt = Get-Content -LiteralPath $tmpLic -Raw -Encoding UTF8
                if ($licTxt -match "GNU GENERAL PUBLIC LICENSE") {
                    Move-Item -LiteralPath $tmpLic -Destination $dstLic -Force
                    break
                }
            }
        }
        Remove-Item -LiteralPath $tmpLic -Force -ErrorAction SilentlyContinue
    }

    return $dtbDir
}

function Copy-StagedRpi5Firmware {
    param(
        [Parameter(Mandatory = $true)][string]$BundleUefiDir,
        [Parameter(Mandatory = $true)][string]$DtbCacheDir,
        [Parameter(Mandatory = $true)][string]$DestDir
    )
    $destOv = Join-Path $DestDir "overlays"
    New-Item -ItemType Directory -Path $DestDir, $destOv -Force | Out-Null

    Copy-Item -LiteralPath (Join-Path $BundleUefiDir "RPI_EFI.fd") -Destination (Join-Path $DestDir "RPI_EFI.fd") -Force
    Copy-Item -LiteralPath (Join-Path $BundleUefiDir "config.txt") -Destination (Join-Path $DestDir "config.txt") -Force

    $dtbs = @(Get-ChildItem -LiteralPath $DtbCacheDir -Filter "bcm2712*.dtb" -File)
    if ($dtbs.Count -eq 0) {
        throw "No staged bcm2712*.dtb files found in $DtbCacheDir"
    }
    foreach ($dtb in $dtbs) {
        Copy-Item -LiteralPath $dtb.FullName -Destination (Join-Path $DestDir $dtb.Name) -Force
    }

    $licPath = Join-Path $DtbCacheDir "COPYING.linux"
    if (Test-Path -LiteralPath $licPath) {
        Copy-Item -LiteralPath $licPath -Destination (Join-Path $DestDir "COPYING.linux") -Force
    }

    $srcOvDir = Join-Path $DtbCacheDir "overlays"
    if (Test-Path -LiteralPath $srcOvDir) {
        Get-ChildItem -LiteralPath $srcOvDir -File | ForEach-Object {
            Copy-Item -LiteralPath $_.FullName -Destination (Join-Path $destOv $_.Name) -Force
        }
    }

    # Always write first-party nospi10.dtbo last so it remains authoritative
    Copy-Item -LiteralPath (Join-Path $BundleUefiDir "overlays\nospi10.dtbo") -Destination (Join-Path $destOv "nospi10.dtbo") -Force
}

function Ensure-DirectoryClean {
    param([string]$Path)
    if (Test-Path $Path) {
        Remove-Item -Path $Path -Recurse -Force
    }
    New-Item -ItemType Directory -Path $Path -Force | Out-Null
}

function Copy-FileWithProgress {
    param(
        [Parameter(Mandatory = $true)][string]$SourcePath,
        [Parameter(Mandatory = $true)][string]$DestinationPath,
        [string]$Activity = "Copying file"
    )
    $srcInfo = Get-Item -LiteralPath $SourcePath
    $totalBytes = [int64]$srcInfo.Length
    $totalMb = [math]::Round($totalBytes / 1MB, 1)
    $bufSize = 4 * 1024 * 1024
    $buffer = New-Object byte[] $bufSize
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    $copied = [int64]0
    $lastPctMilestone = -10
    $lastUiTick = [int64]0

    $inStream = [System.IO.File]::Open($SourcePath, [System.IO.FileMode]::Open, [System.IO.FileAccess]::Read, [System.IO.FileShare]::Read)
    try {
        $outStream = [System.IO.File]::Open($DestinationPath, [System.IO.FileMode]::Create, [System.IO.FileAccess]::Write, [System.IO.FileShare]::None)
        try {
            while (($read = $inStream.Read($buffer, 0, $buffer.Length)) -gt 0) {
                $outStream.Write($buffer, 0, $read)
                $copied += $read
                $pct = if ($totalBytes -gt 0) { [int][math]::Floor(($copied * 100.0) / $totalBytes) } else { 100 }
                $elapsedSec = [math]::Max(0.1, $sw.Elapsed.TotalSeconds)
                $mbPerSec = ($copied / 1MB) / $elapsedSec
                $remBytes = [math]::Max([int64]0, $totalBytes - $copied)
                $etaSec = if ($mbPerSec -gt 0.1) { [int][math]::Ceiling(($remBytes / 1MB) / $mbPerSec) } else { 0 }

                if (($sw.ElapsedMilliseconds - $lastUiTick) -ge 500 -or $copied -eq $totalBytes) {
                    $lastUiTick = $sw.ElapsedMilliseconds
                    $status = ("{0}% ({1:N0} / {2:N0} MB @ {3:N1} MB/s, ETA {4}s)" -f $pct, ($copied / 1MB), $totalMb, $mbPerSec, $etaSec)
                    Write-Progress -Activity $Activity -Status $status -PercentComplete ([math]::Min(100, $pct))
                }
                if ($pct -ge ($lastPctMilestone + 10) -or $copied -eq $totalBytes) {
                    $lastPctMilestone = [int]([math]::Floor($pct / 10) * 10)
                    Write-Host ("  [{0,3}%] {1:N0} / {2:N0} MB ({3:N1} MB/s, ETA {4}s)" -f $pct, ($copied / 1MB), $totalMb, $mbPerSec, $etaSec)
                }
            }
            $outStream.Flush()
        } finally {
            $outStream.Dispose()
        }
    } finally {
        $inStream.Dispose()
        Write-Progress -Activity $Activity -Completed
    }
}

# Auto-extract standalone RasPutWin-Bundle-ARM64.zip if provided or present alongside script
if (-not $BundleZip -and -not (Test-Path "$BundleDir\uefi\RPI_EFI.fd")) {
    foreach ($candZip in @(
        (Join-Path $PSScriptRoot "RasPutWin-Bundle-ARM64.zip"),
        (Join-Path (Split-Path $BundleDir -Parent) "RasPutWin-Bundle-ARM64.zip"),
        (Join-Path $MediaDir "RasPutWin-Bundle-ARM64.zip")
    )) {
        if (Test-Path $candZip) {
            $BundleZip = $candZip
            break
        }
    }
}
if ($BundleZip) {
    if (-not (Test-Path $BundleZip)) { throw "Specified -BundleZip not found: $BundleZip" }
    Write-Host "Extracting RasPutWin driver & UEFI bundle archive: $BundleZip -> $BundleDir" -ForegroundColor Cyan
    Ensure-DirectoryClean $BundleDir
    Expand-Archive -Path $BundleZip -DestinationPath $BundleDir -Force
}

# Validate bundle assets upfront
$requiredAssets = @(
    "$BundleDir\drivers_winpe",
    "$BundleDir\drivers_os",
    "$BundleDir\uefi\RPI_EFI.fd",
    "$BundleDir\uefi\config.txt",
    "$BundleDir\uefi\overlays\nospi10.dtbo",
    "$BundleDir\uefi\RasPutWinUsbBoot.efi",
    "$BundleDir\tools\RasPutWinDriverCA.cer",
    "$BundleDir\tools\rasputwin_config.exe",
    "$BundleDir\tools\rasputwin_diag.exe",
    "$BundleDir\tools\rasputwin_pe_launcher.exe"
)
if ($EnableLabRemoteAccess) {
    $requiredAssets += "$BundleDir\tools\OpenSSH-ARM64.zip"
}
foreach ($req in $requiredAssets) {
    if (-not (Test-Path $req)) { throw "Missing required bundle asset: $req" }
}

# Safety check target USB disk before doing work (when flashing USB)
$targetUsb = $null
if (-not $SkipUsbFlash) {
    $cands = @(Get-Disk | Where-Object {
        $_.BusType -eq 'USB' -and
        -not $_.IsBoot -and
        -not $_.IsSystem -and
        $_.Number -ne 0 -and
        $_.Size -gt 16GB -and
        $_.Size -lt 128GB
    })
    if ($cands.Count -eq 0) {
        throw "No eligible 16GB-128GB non-system USB disk found for installer creation."
    }
    if ($cands.Count -gt 1) {
        $sandisk = @($cands | Where-Object { $_.FriendlyName -like '*SanDisk*' })
        if ($sandisk.Count -ne 1) {
            throw "Multiple eligible USB disks found; connect only the target USB installer drive."
        }
        $targetUsb = $sandisk[0]
    } else {
        $targetUsb = $cands[0]
    }
    if ($targetUsb.Number -eq 0 -or $targetUsb.IsBoot -or $targetUsb.IsSystem) {
        throw "SAFETY ABORT: Refusing to touch system/boot disk $($targetUsb.Number)"
    }
    Write-Host "Target USB Installer Disk: Disk $($targetUsb.Number) '$($targetUsb.FriendlyName)' ($([math]::Round($targetUsb.Size / 1GB, 2)) GB)"

    if ($UpdateBootShimOnly) {
        Write-Host "=== Updating Smart UEFI Boot Shim on Disk $($targetUsb.Number) Partition 1 ==="
        $dpQ = [IO.Path]::GetTempFileName()
        [IO.File]::WriteAllText($dpQ, "select disk $($targetUsb.Number)`r`nselect partition 1`r`ndetail partition`r`nexit`r`n", [Text.Encoding]::ASCII)
        $detOut = (& diskpart.exe /s $dpQ) -join "`n"
        Remove-Item $dpQ -Force -ErrorAction SilentlyContinue
        if ($detOut -notmatch '\*\s*Volume\s+(\d+)\s+(?:([A-Z])\s+)?.*Removable') {
            throw "Could not resolve Partition 1 Removable volume on Disk $($targetUsb.Number):`n$detOut"
        }
        $volNum = [int]$Matches[1]
        if ($volNum -le 2) { throw "SAFETY ABORT: Unexpected volume number $volNum" }
        $drv = $Matches[2]
        $assignedHere = $false
        if (-not $drv) {
            $drv = Get-FreeDriveLetter
            $dpA = [IO.Path]::GetTempFileName()
            [IO.File]::WriteAllText($dpA, "select volume $volNum`r`nassign letter=$drv`r`nexit`r`n", [Text.Encoding]::ASCII)
            Invoke-Checked "diskpart.exe" @("/s", $dpA)
            Remove-Item $dpA -Force -ErrorAction SilentlyContinue
            Start-Sleep -Seconds 1
            $assignedHere = $true
        }
        try {
            $esp = "${drv}:"
            if (-not (Test-Path "$esp\RPI_EFI.fd") -or -not (Test-Path "$esp\EFI\Boot\bootaa64.efi")) {
                throw "Expected RasPutWin USB boot files missing on $esp"
            }
            $winpeBoot = "$esp\EFI\Boot\winpe_bootaa64.efi"
            $shimDst   = "$esp\EFI\Boot\bootaa64.efi"
            if (-not (Test-Path $winpeBoot)) {
                Copy-Item $shimDst $winpeBoot -Force
            }
            Copy-Item "$BundleDir\uefi\RasPutWinUsbBoot.efi" $shimDst -Force
            Get-Item $shimDst, $winpeBoot | Select-Object FullName, Length | Format-Table -AutoSize | Out-String | Write-Host
            Write-Host "SUCCESS! Updated smart USB boot shim on Disk $($targetUsb.Number) ($esp)."
        } finally {
            if ($assignedHere) {
                $dpR = [IO.Path]::GetTempFileName()
                [IO.File]::WriteAllText($dpR, "select volume $volNum`r`nremove letter=$drv noerr`r`nexit`r`n", [Text.Encoding]::ASCII)
                & diskpart.exe /s $dpR | Out-Null
                Remove-Item $dpR -Force -ErrorAction SilentlyContinue
            }
        }
        return
    }
}

$rpi5DtbDir = Ensure-Rpi5DeviceTrees -CacheRootDir $MediaDir

function Resolve-SelectedEdition {
    param([string]$RequestedEdition = "")

    $choice = $RequestedEdition
    if (-not $choice) {
        if (-not [Environment]::UserInteractive) {
            throw "No -Edition specified in non-interactive mode. Pass -Edition Home, Pro, Home+Pro, or All."
        }
        Write-Host ""
        Write-Host "Select Windows 11 ARM64 Edition for this install media:" -ForegroundColor Cyan
        Write-Host "  [1] Windows 11 Home        (~6 min DISM driver servicing)"
        Write-Host "  [2] Windows 11 Pro         (~6 min DISM driver servicing)"
        Write-Host "  [3] Windows 11 Home + Pro  (~15 min DISM driver servicing - choose during Windows Setup)"
        Write-Host "  [4] All Retail Editions    (~35 min DISM driver servicing - Home, Pro, Education, Enterprise, Workstation)"
        while (-not $choice) {
            $ans = (Read-Host "Enter choice [1-4]").Trim()
            switch ($ans) {
                "1" { $choice = "Home" }
                "2" { $choice = "Pro" }
                "3" { $choice = "Home+Pro" }
                "4" { $choice = "All" }
                default { Write-Host "Please enter 1, 2, 3, or 4." -ForegroundColor Yellow }
            }
        }
    }

    switch ($choice) {
        "Home" {
            return [pscustomobject]@{
                Name         = "Home"
                CacheTag     = "Home"
                UupEdition   = "core"
                StartVirtual = 0
                VirtEditions = ""
            }
        }
        "Pro" {
            return [pscustomobject]@{
                Name         = "Pro"
                CacheTag     = "Pro"
                UupEdition   = "professional"
                StartVirtual = 0
                VirtEditions = ""
            }
        }
        "Home+Pro" {
            return [pscustomobject]@{
                Name         = "Home+Pro"
                CacheTag     = "HomePro"
                UupEdition   = "core;professional"
                StartVirtual = 0
                VirtEditions = ""
            }
        }
        "All" {
            return [pscustomobject]@{
                Name         = "All"
                CacheTag     = "All"
                UupEdition   = "core;professional"
                StartVirtual = 1
                VirtEditions = "Education,Enterprise,ProWorkstations"
            }
        }
        default { throw "Unsupported edition: $choice" }
    }
}

$script:LastUupApiCallUtc = [datetime]::MinValue

function Invoke-UupRestWithRetry {
    param([string]$Uri)
    for ($attempt = 1; $attempt -le 5; $attempt++) {
        $sinceLast = ([datetime]::UtcNow - $script:LastUupApiCallUtc).TotalSeconds
        if ($sinceLast -lt 8.0) {
            $padMs = [int][math]::Ceiling((8.0 - $sinceLast) * 1000.0)
            if ($padMs -gt 0) { Start-Sleep -Milliseconds $padMs }
        }
        try {
            $script:LastUupApiCallUtc = [datetime]::UtcNow
            $resp = Invoke-RestMethod -Uri $Uri
            if ($resp -and $resp.response -and $resp.response.error) {
                $uupErr = [string]$resp.response.error
                if ($uupErr -eq "UNSUPPORTED_COMBINATION") {
                    throw "UUP Dump REST error UNSUPPORTED_COMBINATION for $Uri"
                }
                if ($uupErr -match "RATE_LIMIT") {
                    if ($attempt -eq 5) { throw "UUP Dump rate limit persisted ($uupErr) for $Uri" }
                    $waitSec = 12 * $attempt
                    Write-Host "UUP API rate-limited ($uupErr); waiting ${waitSec}s before retry $attempt/4..." -ForegroundColor Yellow
                    Start-Sleep -Seconds $waitSec
                    continue
                }
                throw "UUP Dump REST error '$uupErr' for $Uri"
            }
            return $resp
        } catch {
            $script:LastUupApiCallUtc = [datetime]::UtcNow
            $errMsg = $_.Exception.Message
            if ($errMsg -match "UNSUPPORTED_COMBINATION") { throw }
            if ($attempt -eq 5) { throw }
            $waitSec = if ($errMsg -match "429|Too Many Requests|RATE_LIMIT") { 12 * $attempt } else { 5 * $attempt }
            Write-Host "UUP API retry $attempt/4 in ${waitSec}s ($Uri)..." -ForegroundColor Yellow
            Start-Sleep -Seconds $waitSec
        }
    }
}

function Resolve-LatestRetailGaArm64Build {
    param([string]$RequestedUpdateId = "")

    if ($RequestedUpdateId) {
        $meta = Invoke-UupRestWithRetry "https://api.uupdump.net/get.php?id=$RequestedUpdateId&lang=en-us&edition=professional"
        $title = $meta.response.updateTitle
        $build = $meta.response.build
        if (-not $build -and $title -match '\((\d+\.\d+)\)') { $build = $Matches[1] }
        if (-not $build -or ([version]$build -lt [version]"26300.1")) {
            throw "Requested UUP updateId $RequestedUpdateId resolved to build '$build' (< 26300.1 / 26H2)."
        }
        return [pscustomobject]@{
            UpdateId = $RequestedUpdateId
            Title    = $title
            Build    = $build
        }
    }

    $resp = Invoke-UupRestWithRetry "https://api.uupdump.net/fetchupd.php?arch=arm64&ring=Retail&build=26300.1"
    $cand = $resp.response.updateArray |
        Where-Object {
            $_.arch -eq 'arm64' -and
            $_.foundBuild -match '^26300\.' -and
            $_.updateTitle -match 'Windows 11, version 26H2' -and
            $_.updateTitle -notmatch 'Insider|Canary|Dev|Beta|Preview|OOBE|\.NET Framework'
        } |
        Sort-Object { [version]$_.foundBuild } -Descending |
        Select-Object -First 1

    if (-not $cand) {
        Start-Sleep -Seconds 2
        $list = Invoke-UupRestWithRetry "https://api.uupdump.net/listid.php?search=Windows+11,+version+26H2+arm64"
        $cand = $list.response.builds.PSObject.Properties |
            ForEach-Object { $_.Value } |
            Where-Object {
                $_.arch -eq 'arm64' -and
                $_.build -match '^26300\.' -and
                $_.title -match '^Windows 11, version 26H2' -and
                $_.title -notmatch 'Insider|Canary|Dev|Beta|Preview'
            } |
            Sort-Object { [version]$_.build } -Descending |
            Select-Object -First 1
        if ($cand) {
            return [pscustomobject]@{
                UpdateId = $cand.uuid
                Title    = $cand.title
                Build    = $cand.build
            }
        }
    } else {
        return [pscustomobject]@{
            UpdateId = $cand.updateId
            Title    = $cand.updateTitle
            Build    = $cand.foundBuild
        }
    }

    throw "Failed to resolve latest stable Retail GA Windows 11 26H2 ARM64 build (>= 26300.1)."
}

function Resolve-Aria2Exe {
    $cmd = Get-Command "aria2c.exe" -ErrorAction SilentlyContinue
    if ($cmd -and (Test-Path $cmd.Source)) {
        return $cmd.Source
    }

    $localAriaDir = Join-Path $ScriptBaseDir "tools\aria2"
    $localAriaExe = Join-Path $localAriaDir "aria2c.exe"
    $candidates = @(
        $localAriaExe,
        "$env:LOCALAPPDATA\Microsoft\WinGet\Links\aria2c.exe",
        "$env:USERPROFILE\scoop\shims\aria2c.exe",
        "C:\Program Files\aria2\aria2c.exe"
    )
    foreach ($cand in $candidates) {
        if ($cand -and (Test-Path $cand)) {
            return $cand
        }
    }

    Write-Host "Bootstrapping standalone official aria2c.exe (v1.37.0) from GitHub Releases..." -ForegroundColor Cyan
    New-Item -ItemType Directory -Path $localAriaDir -Force | Out-Null
    $zipPath = Join-Path $env:TEMP "aria2-1.37.0-win-64bit.zip"
    $extDir  = Join-Path $env:TEMP "aria2_extract"
    $ariaUrl = "https://github.com/aria2/aria2/releases/download/release-1.37.0/aria2-1.37.0-win-64bit-build1.zip"
    $expectedSha256 = "67D015301EEF0B612191212D564C5BB0A14B5B9C4796B76454276A4D28D9B288"
    Invoke-Checked "C:\Windows\System32\curl.exe" @("-sL", "--fail", "--retry", "3", "-o", $zipPath, $ariaUrl)
    $actualSha256 = (Get-FileHash -LiteralPath $zipPath -Algorithm SHA256).Hash
    if ($actualSha256 -ne $expectedSha256) {
        Remove-Item -LiteralPath $zipPath -Force -ErrorAction SilentlyContinue
        throw "Downloaded aria2 zip SHA-256 mismatch (got $actualSha256, expected $expectedSha256)"
    }
    Ensure-DirectoryClean $extDir
    Expand-Archive -Path $zipPath -DestinationPath $extDir -Force
    $foundExe = Get-ChildItem -Path $extDir -Recurse -Filter "aria2c.exe" -File | Select-Object -First 1
    if (-not $foundExe) {
        throw "Failed to locate aria2c.exe inside downloaded archive $zipPath"
    }
    Copy-Item -LiteralPath $foundExe.FullName -Destination $localAriaExe -Force
    Remove-Item -LiteralPath $zipPath -Force -ErrorAction SilentlyContinue
    Remove-Item -LiteralPath $extDir -Recurse -Force -ErrorAction SilentlyContinue
    return $localAriaExe
}

function Ensure-UupConverter {
    param([string]$UpdateId)
    $convDir = Join-Path $ScriptBaseDir "tools\uup_converter"
    $convCmd = Join-Path $convDir "convert-UUP.cmd"
    if (Test-Path $convCmd) {
        return $convDir
    }
    Ensure-DirectoryClean $convDir
    $pkgZip = Join-Path $env:TEMP "uup_conv_bootstrap.zip"
    $pkgDir = Join-Path $env:TEMP "uup_conv_bootstrap"
    $pkgUrl = "https://uupdump.net/get.php?id=$UpdateId&pack=en-us&edition=professional&autodl=2"
    $downloaded = $false
    for ($attempt = 1; $attempt -le 5; $attempt++) {
        if ($attempt -gt 1) {
            $waitSec = 6 * $attempt
            Write-Host "UUP converter bootstrap retry $attempt/5 in ${waitSec}s ($pkgUrl)..."
            Start-Sleep -Seconds $waitSec
        }
        & "C:\Windows\System32\curl.exe" -sL --fail -o $pkgZip $pkgUrl | Out-Host
        if ($LASTEXITCODE -eq 0 -and (Test-Path $pkgZip) -and ((Get-Item $pkgZip).Length -gt 0)) {
            $downloaded = $true
            break
        }
    }
    if (-not $downloaded) {
        throw "Failed to download UUP converter bootstrap from $pkgUrl after 5 attempts (last curl exit code $LASTEXITCODE)"
    }
    Ensure-DirectoryClean $pkgDir
    Expand-Archive -Path $pkgZip -DestinationPath $pkgDir -Force
    $aria2 = Resolve-Aria2Exe
    Invoke-Checked $aria2 @("--no-conf", "--console-log-level=warn", "-x8", "-s8", "-j2", "-c", "-d", $convDir, "-i", "$pkgDir\files\converter_windows")
    Invoke-Checked (Join-Path $convDir "7zr.exe") @("x", (Join-Path $convDir "uup-converter-wimlib.7z"), "-o$convDir", "-y")
    if (-not (Test-Path $convCmd)) {
        throw "Failed to unpack convert-UUP.cmd into $convDir"
    }
    return $convDir
}

function Import-RetailGaBaseMediaFromIso {
    param(
        [Parameter(Mandatory = $true)][string]$IsoFile,
        [Parameter(Mandatory = $true)][pscustomobject]$EditionSpec,
        [Parameter(Mandatory = $true)][string]$MediaRootDir,
        [switch]$ForceRefresh,
        [switch]$AllowPartialFallback
    )

    if (-not (Test-Path -LiteralPath $IsoFile)) {
        throw "Specified -IsoPath not found: $IsoFile"
    }
    $resolvedIso = (Resolve-Path -LiteralPath $IsoFile).Path
    Write-Host "Inspecting local Windows 11 ARM64 ISO: $resolvedIso" -ForegroundColor Cyan

    $mntIso = Mount-DiskImage -ImagePath $resolvedIso -PassThru
    try {
        $isoVol = $mntIso | Get-Volume
        if (-not $isoVol -or -not $isoVol.DriveLetter) {
            throw "Failed to obtain mounted volume drive letter for ISO: $resolvedIso"
        }
        $isoRoot = "$($isoVol.DriveLetter):"
        $isoBootWim = "$isoRoot\sources\boot.wim"
        $isoInstallImg = if (Test-Path "$isoRoot\sources\install.wim") {
            "$isoRoot\sources\install.wim"
        } elseif (Test-Path "$isoRoot\sources\install.esd") {
            "$isoRoot\sources\install.esd"
        } else {
            $null
        }
        if (-not (Test-Path $isoBootWim) -or -not $isoInstallImg) {
            if ($AllowPartialFallback) { return $null }
            throw "ISO $resolvedIso does not contain sources\boot.wim and sources\install.(wim|esd)."
        }

        $wimInfo1 = (& dism.exe /Get-WimInfo "/WimFile:$isoInstallImg" /Index:1) -join "`n"
        if ($wimInfo1 -notmatch 'Architecture\s*:\s*ARM64') {
            if ($AllowPartialFallback) { return $null }
            throw "ISO $resolvedIso is not an ARM64 Windows image:`n$wimInfo1"
        }
        if ($wimInfo1 -notmatch 'Version\s*:\s*10\.0\.(263\d\d)') {
            if ($AllowPartialFallback) { return $null }
            throw "ISO $resolvedIso is not Retail GA Windows 11 26H2 (10.0.263xx):`n$wimInfo1"
        }
        $majorBuild = $Matches[1]
        $ubr = "0"
        if ($wimInfo1 -match 'ServicePack Build\s*:\s*(\d+)') {
            $ubr = $Matches[1]
        }
        $isoBuild = "$majorBuild.$ubr"

        $wantedNames = switch ($EditionSpec.Name) {
            "Home"     { @("Windows 11 Home") }
            "Pro"      { @("Windows 11 Pro") }
            "Home+Pro" { @("Windows 11 Home", "Windows 11 Pro") }
            "All"      { @("Windows 11 Home", "Windows 11 Pro", "Windows 11 Education", "Windows 11 Enterprise", "Windows 11 Pro for Workstations") }
        }

        $isoImgs = @(Get-WindowsImage -ImagePath $isoInstallImg)
        $matchedIndexes = New-Object System.Collections.Generic.List[int]
        foreach ($wn in $wantedNames) {
            $hit = $isoImgs | Where-Object { $_.ImageName -eq $wn } | Select-Object -First 1
            if ($hit) {
                $matchedIndexes.Add([int]$hit.ImageIndex)
            } elseif ($EditionSpec.Name -ne "All") {
                if ($AllowPartialFallback) { return $null }
                $avail = ($isoImgs | ForEach-Object { $_.ImageName }) -join ", "
                throw "Requested edition '$wn' not found in $resolvedIso (available: $avail)."
            }
        }
        if ($EditionSpec.Name -eq "All" -and $matchedIndexes.Count -lt $wantedNames.Count) {
            if ($AllowPartialFallback) { return $null }
            $avail = ($isoImgs | ForEach-Object { $_.ImageName }) -join ", "
            throw "Official consumer ISOs contain ($avail); -Edition All requires virtual edition synthesis via UUP (omit -IsoPath or pass -Edition Home+Pro)."
        }

        $baseDir        = Join-Path $MediaRootDir "Win11_GA_${isoBuild}_$($EditionSpec.CacheTag)_Arm64"
        $uupDir         = Join-Path $baseDir "uup"
        $baseMediaRoot  = Join-Path $baseDir "base_media_root"
        $baseBootWim    = Join-Path $baseDir "base_boot.wim"
        $baseInstallWim = Join-Path $baseDir "base_install.wim"

        $haveCached = (-not $ForceRefresh) -and
                      (Test-Path "$baseMediaRoot\sources") -and
                      (Test-Path $baseBootWim) -and
                      (Test-Path $baseInstallWim)
        if ($haveCached) {
            Write-Host "=== [1/6] Using cached Retail GA $isoBuild ($($EditionSpec.Name)) base media: $baseDir ==="
        } else {
            Write-Host "=== [1/6] Seeding Retail GA $isoBuild ($($EditionSpec.Name)) offline from ISO: $resolvedIso ===" -ForegroundColor Cyan
            New-Item -ItemType Directory -Path $baseDir -Force | Out-Null
            Ensure-DirectoryClean $baseMediaRoot
            & robocopy.exe $isoRoot $baseMediaRoot /E /XF "install.wim" "install.esd" "boot.wim" /NFL /NDL /NJH /NJS /NP | Out-Null
            if ($LASTEXITCODE -gt 7) { throw "robocopy ISO -> base_media_root failed ($LASTEXITCODE)" }

            Copy-FileWithProgress -SourcePath $isoBootWim -DestinationPath $baseBootWim -Activity "Seeding base_boot.wim from ISO"
            if (Test-Path $baseInstallWim) { Remove-Item -LiteralPath $baseInstallWim -Force }

            $exactWimMatch = ($isoInstallImg.EndsWith(".wim", [System.StringComparison]::OrdinalIgnoreCase)) -and
                             ($isoImgs.Count -eq $matchedIndexes.Count)
            if ($exactWimMatch) {
                Copy-FileWithProgress -SourcePath $isoInstallImg -DestinationPath $baseInstallWim -Activity "Seeding base_install.wim from ISO"
            } else {
                foreach ($srcIdx in $matchedIndexes) {
                    $edTitle = ($isoImgs | Where-Object { $_.ImageIndex -eq $srcIdx } | Select-Object -First 1).ImageName
                    Write-Host "Exporting '$edTitle' (Index $srcIdx) from ISO -> $baseInstallWim..."
                    Invoke-Checked "dism.exe" @(
                        "/Export-Image",
                        "/SourceImageFile:$isoInstallImg",
                        "/SourceIndex:$srcIdx",
                        "/DestinationImageFile:$baseInstallWim",
                        "/Compress:max",
                        "/CheckIntegrity"
                    )
                }
            }

            foreach ($p in @($baseBootWim, $baseInstallWim)) {
                $fi = Get-Item -LiteralPath $p
                $fi.IsReadOnly = $false
            }
            Get-ChildItem -Path $baseMediaRoot -Recurse -File | ForEach-Object { $_.IsReadOnly = $false }
        }

        return [pscustomobject]@{
            GaBuild = [pscustomobject]@{
                UpdateId = "local-iso"
                Title    = "Windows 11, version 26H2 ($isoBuild) [Official ARM64 ISO]"
                Build    = $isoBuild
            }
            BaseMedia = [pscustomobject]@{
                BaseDir        = $baseDir
                UupDir         = $uupDir
                BaseMediaRoot  = $baseMediaRoot
                BaseBootWim    = $baseBootWim
                BaseInstallWim = $baseInstallWim
            }
        }
    } finally {
        Dismount-DiskImage -ImagePath $resolvedIso -ErrorAction SilentlyContinue | Out-Null
    }
}

function Find-Local26H2Arm64Iso {
    param([string]$MediaRootDir)
    $searchDirs = @($MediaRootDir, $PSScriptRoot)
    if ($env:USERPROFILE -and (Test-Path (Join-Path $env:USERPROFILE "Downloads"))) {
        $searchDirs += (Join-Path $env:USERPROFILE "Downloads")
    }
    foreach ($dir in ($searchDirs | Select-Object -Unique)) {
        if (-not $dir -or -not (Test-Path $dir)) { continue }
        $cand = Get-ChildItem -Path $dir -Filter "*.iso" -File -ErrorAction SilentlyContinue |
            Where-Object {
                ($_.Name -match '263\d\d' -or $_.Name -match '26H2') -and
                ($_.Name -match 'arm64|a64fre' -or $dir -eq $MediaRootDir)
            } |
            Sort-Object LastWriteTime -Descending |
            Select-Object -First 1
        if ($cand) {
            return $cand.FullName
        }
    }
    return $null
}

function Ensure-RetailGaBaseMedia {
    param(
        [pscustomobject]$GaBuild,
        [pscustomobject]$EditionSpec,
        [string]$MediaRootDir,
        [switch]$ForceRefresh,
        [switch]$IncludeUpdates
    )

    $cacheSuffix = if ($IncludeUpdates) { "Arm64" } else { "Arm64_Base" }
    $baseDir = Join-Path $MediaRootDir "Win11_GA_$($GaBuild.Build)_$($EditionSpec.CacheTag)_$cacheSuffix"
    # Reuse legacy Pro cache path if present when building Pro with -IncludeUpdates
    if ($IncludeUpdates -and $EditionSpec.Name -eq "Pro" -and -not (Test-Path $baseDir)) {
        $legacyProDir = Join-Path $MediaRootDir "Win11_GA_$($GaBuild.Build)_Arm64"
        if (Test-Path "$legacyProDir\base_install.wim") {
            $baseDir = $legacyProDir
        }
    }
    $uupDir         = Join-Path $baseDir "uup"
    $baseMediaRoot  = Join-Path $baseDir "base_media_root"
    $baseBootWim    = Join-Path $baseDir "base_boot.wim"
    $baseInstallWim = Join-Path $baseDir "base_install.wim"

    $haveCached = (-not $ForceRefresh) -and
                  (Test-Path "$baseMediaRoot\sources") -and
                  (Test-Path $baseBootWim) -and
                  (Test-Path $baseInstallWim)
    if ($haveCached) {
        Write-Host "=== [1/6] Using cached Retail GA $($GaBuild.Build) ($($EditionSpec.Name)) base media: $baseDir ==="
        return [pscustomobject]@{
            BaseDir        = $baseDir
            UupDir         = $uupDir
            BaseMediaRoot  = $baseMediaRoot
            BaseBootWim    = $baseBootWim
            BaseInstallWim = $baseInstallWim
        }
    }

    # Check if an official local 26H2 ARM64 ISO matching Home+Pro is already present in MediaRootDir
    if (-not $ForceRefresh -and $EditionSpec.Name -eq "Home+Pro") {
        $localIso = Get-ChildItem -Path $MediaRootDir -Filter "*.iso" -File -ErrorAction SilentlyContinue |
            Where-Object { $_.Name -match '263\d\d' } |
            Sort-Object LastWriteTime -Descending |
            Select-Object -First 1
        if ($localIso) {
            Write-Host "=== [1/6] Seeding $($EditionSpec.Name) base media from local 26H2 ISO: $($localIso.FullName) ==="
            New-Item -ItemType Directory -Path $baseDir -Force | Out-Null
            $mntIso = Mount-DiskImage -ImagePath $localIso.FullName -PassThru
            try {
                $isoVol = $mntIso | Get-Volume
                $isoRoot = "$($isoVol.DriveLetter):"
                if ((Test-Path "$isoRoot\sources\boot.wim") -and (Test-Path "$isoRoot\sources\install.wim")) {
                    $isoImgs = @(Get-WindowsImage -ImagePath "$isoRoot\sources\install.wim")
                    $names = $isoImgs | ForEach-Object { $_.ImageName }
                    if (($names -contains "Windows 11 Home") -and ($names -contains "Windows 11 Pro")) {
                        Ensure-DirectoryClean $baseMediaRoot
                        & robocopy.exe $isoRoot $baseMediaRoot /E /XF "install.wim" "boot.wim" /NFL /NDL /NJH /NJS /NP | Out-Null
                        if ($LASTEXITCODE -gt 7) { throw "robocopy ISO -> base_media_root failed ($LASTEXITCODE)" }
                        Copy-Item "$isoRoot\sources\boot.wim" $baseBootWim -Force
                        Copy-Item "$isoRoot\sources\install.wim" $baseInstallWim -Force
                        foreach ($p in @($baseBootWim, $baseInstallWim)) {
                            $fi = Get-Item $p
                            $fi.IsReadOnly = $false
                        }
                        Get-ChildItem $baseMediaRoot -Recurse -File | ForEach-Object { $_.IsReadOnly = $false }
                        return [pscustomobject]@{
                            BaseDir        = $baseDir
                            UupDir         = $uupDir
                            BaseMediaRoot  = $baseMediaRoot
                            BaseBootWim    = $baseBootWim
                            BaseInstallWim = $baseInstallWim
                        }
                    }
                }
            } finally {
                Dismount-DiskImage -ImagePath $localIso.FullName -ErrorAction SilentlyContinue | Out-Null
            }
        }
    }

    Write-Host "=== [1/6] Acquiring Official Retail GA $($GaBuild.Title) [$($EditionSpec.Name)] ($($GaBuild.UpdateId)) ==="
    New-Item -ItemType Directory -Path $baseDir, $uupDir -Force | Out-Null

    $convDir = Ensure-UupConverter -UpdateId $GaBuild.UpdateId
    $aria2   = Resolve-Aria2Exe

    $outDistDir = $null
    if (-not $ForceRefresh) {
        $existingOut = Get-ChildItem -Path $convDir -Directory -ErrorAction SilentlyContinue |
            Where-Object {
                ($_.Name -eq "ISOFOLDER" -or $_.Name -match '^26[123]\d\d\.') -and
                (Test-Path (Join-Path $_.FullName "sources\install.wim")) -and
                (Test-Path (Join-Path $_.FullName "sources\boot.wim"))
            } |
            Sort-Object LastWriteTime -Descending |
            Select-Object -First 1
        if ($existingOut) {
            $outDistDir = $existingOut.FullName
            Write-Host "Reusing already-converted distribution folder: $outDistDir"
        }
    }

    if (-not $outDistDir) {
        $uupEditions = @($EditionSpec.UupEdition -split ';' | Where-Object { $_ })
        $mergedFiles = [ordered]@{}
        for ($edIdx = 0; $edIdx -lt $uupEditions.Count; $edIdx++) {
            $singleEd = $uupEditions[$edIdx].Trim()
            if ($edIdx -gt 0) {
                Write-Host "Pausing 11s between UUP Dump edition queries to avoid HTTP 429 rate limits..."
                Start-Sleep -Seconds 11
            }
            Write-Host "Querying UUP Dump file manifest for edition '$singleEd' ($($edIdx + 1)/$($uupEditions.Count))..."
            $filesResp = Invoke-UupRestWithRetry "https://api.uupdump.net/get.php?id=$($GaBuild.UpdateId)&lang=en-us&edition=$singleEd"
            foreach ($prop in @($filesResp.response.files.PSObject.Properties)) {
                if (-not $mergedFiles.Contains($prop.Name)) {
                    $mergedFiles[$prop.Name] = $prop.Value
                }
            }
        }
        $skippedUpdates = 0
        $ariaLines = New-Object System.Collections.Generic.List[string]
        foreach ($entry in $mergedFiles.GetEnumerator()) {
            $fName = $entry.Key
            $fInfo = $entry.Value
            if (-not $IncludeUpdates -and $fName -match '^Windows11\.0-KB.*\.(msu|cab)$') {
                $skippedUpdates++
                continue
            }
            $ariaLines.Add($fInfo.url)
            $ariaLines.Add("  out=$fName")
            if ($fInfo.sha1) {
                $ariaLines.Add("  checksum=sha-1=$($fInfo.sha1)")
            }
        }
        if ($skippedUpdates -gt 0) {
            Write-Host "Fast base-media mode (default): skipping $skippedUpdates optional cumulative update packages (Windows Update will install them after setup). Pass -IncludeUpdates to slipstream them offline."
        }
        $ariaInput = Join-Path $baseDir "aria2_uup.txt"
        [System.IO.File]::WriteAllLines($ariaInput, $ariaLines, (New-Object System.Text.UTF8Encoding($false)))

        $dlCount = $mergedFiles.Count - $skippedUpdates
        Write-Host "Downloading $dlCount official Microsoft UUP files via aria2c..."
        Invoke-Checked $aria2 @(
            "--no-conf", "--console-log-level=warn", "--summary-interval=30",
            "-x16", "-s16", "-j8", "--continue=true", "--check-integrity=true",
            "--auto-file-renaming=false", "--allow-overwrite=true",
            "-d", $uupDir, "-i", $ariaInput
        )

        Get-ChildItem -Path $convDir -Directory -ErrorAction SilentlyContinue |
            Where-Object { $_.Name -eq "ISOFOLDER" -or $_.Name -match '^26[123]\d\d\.' } |
            ForEach-Object { Remove-Item $_.FullName -Recurse -Force }
        if (Test-Path "$convDir\UUPs") { Remove-Item "$convDir\UUPs\*" -Recurse -Force -ErrorAction SilentlyContinue }

        $addUpdatesVal = if ($IncludeUpdates) { "1" } else { "0" }
        $convCfg = @"
[convert-UUP]
AutoStart    =1
AddUpdates   =$addUpdatesVal
Cleanup      =0
ResetBase    =0
NetFx3       =0
StartVirtual =$($EditionSpec.StartVirtual)
wim2esd      =0
wim2swm      =0
SkipISO      =1
SkipWinRE    =0
LCUwinre     =0
LCUmsuExpand =0
UpdtBootFiles=0
ForceDism    =0
RefESD       =0
SkipLCUmsu   =0
SkipEdge     =0
AutoExit     =1
DisableUpdatingUpgrade=0
AddDrivers   =0
Drv_Source   =\Drivers

[Store_Apps]
SkipApps     =1
AppsLevel    =0
StubAppsFull =0
CustomList   =0

[create_virtual_editions]
vUseDism     =0
vAutoStart   =$($EditionSpec.StartVirtual)
vDeleteSource=0
vPreserve    =0
vwim2esd     =0
vwim2swm     =0
vSkipISO     =1
vAutoEditions=$($EditionSpec.VirtEditions)
vSortEditions=
"@
        [System.IO.File]::WriteAllText((Join-Path $convDir "ConvertConfig.ini"), $convCfg, [System.Text.Encoding]::ASCII)

        Write-Host "Running convert-UUP.cmd non-interactively to build clean $($GaBuild.Build) Retail WIMs..."
        Push-Location $convDir
        try {
            & cmd.exe /c "convert-UUP.cmd -qedit -elevated `"$uupDir`"" | Out-Host
            if ($LASTEXITCODE -ne 0) {
                throw "convert-UUP.cmd failed with exit code $LASTEXITCODE"
            }
        } finally {
            Pop-Location
        }

        $outCand = Get-ChildItem -Path $convDir -Directory -ErrorAction SilentlyContinue |
            Where-Object {
                ($_.Name -eq "ISOFOLDER" -or $_.Name -match '^26[123]\d\d\.') -and
                (Test-Path (Join-Path $_.FullName "sources\install.wim")) -and
                (Test-Path (Join-Path $_.FullName "sources\boot.wim"))
            } |
            Sort-Object LastWriteTime -Descending |
            Select-Object -First 1
        if (-not $outCand) {
            throw "convert-UUP.cmd did not produce a distribution folder containing boot.wim and install.wim under $convDir"
        }
        $outDistDir = $outCand.FullName
    }

    $convBootWim    = Join-Path $outDistDir "sources\boot.wim"
    $convInstallWim = Join-Path $outDistDir "sources\install.wim"
    if (-not (Test-Path $convBootWim) -or -not (Test-Path $convInstallWim)) {
        throw "Expected boot.wim / install.wim missing under $outDistDir"
    }

    $imgs = @(Get-WindowsImage -ImagePath $convInstallWim)
    if ($imgs.Count -eq 0) { throw "No images found inside $convInstallWim" }
    $expectedVerRegex = if ($IncludeUpdates) { 'Version\s*:\s*10\.0\.263\d\d' } else { 'Version\s*:\s*10\.0\.26[123]\d\d' }
    $expectedVerLabel = if ($IncludeUpdates) { 'Windows 11 26H2 (10.0.263xx)' } else { 'Windows 11 24H2/25H2/26H2 Germanium (10.0.26xxx)' }
    foreach ($img in $imgs) {
        $wimInfo = (& dism.exe /Get-WimInfo /WimFile:$convInstallWim /Index:$($img.ImageIndex)) -join "`n"
        Write-Host "Verified index $($img.ImageIndex): $($img.ImageName)"
        if ($wimInfo -notmatch $expectedVerRegex) {
            throw "Converted install.wim index $($img.ImageIndex) is NOT $expectedVerLabel! Output:`n$wimInfo"
        }
    }

    Ensure-DirectoryClean $baseMediaRoot
    & robocopy.exe $outDistDir $baseMediaRoot /E /XF "install.wim" "boot.wim" /NFL /NDL /NJH /NJS /NP | Out-Null
    if ($LASTEXITCODE -gt 7) { throw "robocopy $outDistDir -> base_media_root failed ($LASTEXITCODE)" }

    Move-Item $convBootWim $baseBootWim -Force
    Move-Item $convInstallWim $baseInstallWim -Force

    if (Test-Path $outDistDir) { Remove-Item $outDistDir -Recurse -Force }
    if (Test-Path "C:\W10UIuup") { Remove-Item "C:\W10UIuup" -Recurse -Force -ErrorAction SilentlyContinue }

    return [pscustomobject]@{
        BaseDir        = $baseDir
        UupDir         = $uupDir
        BaseMediaRoot  = $baseMediaRoot
        BaseBootWim    = $baseBootWim
        BaseInstallWim = $baseInstallWim
    }
}

# Clean any stale DISM mounts first
$mntBoot = Join-Path $ScriptBaseDir "mnt_boot"
$mntOs   = Join-Path $ScriptBaseDir "mnt_os"
foreach ($m in @($mntBoot, $mntOs)) {
    if (Test-Path $m) {
        & cmd.exe /c "dism.exe /Unmount-Image /MountDir:`"$m`" /Discard >nul 2>&1" | Out-Null
    }
}

$mediaRoot     = Join-Path $WorkDir "media_root"
$bootWim       = Join-Path $WorkDir "boot.wim"
$installWim    = Join-Path $WorkDir "install.wim"
$usbCmdWork    = Join-Path $WorkDir "Install-ToUsbSsd.cmd"
$canResume     = ($ResumeFromWorkDir -or $UsbOnly -or $UpdateCachedWims) -and (Test-Path "$mediaRoot\sources") -and (Test-Path $bootWim) -and (Test-Path $installWim)
$canUsbOnly    = $UsbOnly -and $canResume -and (Test-Path $usbCmdWork)
$canUpdateWims = $UpdateCachedWims -and $canResume
if ($UsbOnly -and -not $canUsbOnly) {
    throw "-UsbOnly requires existing media_root, boot.wim, install.wim, and Install-ToUsbSsd.cmd in $WorkDir"
}
if ($UpdateCachedWims -and -not $canUpdateWims) {
    throw "-UpdateCachedWims requires existing media_root, boot.wim, and install.wim in $WorkDir"
}

# Step 2A: Resolve base media from -IsoPath, local 26H2 ARM64 ISO, or UUP Dump API (skipped when resuming/flashing offline WorkDir)
$editionSpec = $null
$gaBuild     = $null
$baseMedia   = $null
if (-not $canResume) {
    $editionSpec = Resolve-SelectedEdition -RequestedEdition $Edition
    New-Item -ItemType Directory -Path $MediaDir -Force | Out-Null

    $isoSeed = $null
    if ($IsoPath) {
        $isoSeed = Import-RetailGaBaseMediaFromIso -IsoFile $IsoPath -EditionSpec $editionSpec -MediaRootDir $MediaDir -ForceRefresh:$RefreshBaseMedia
    } elseif (-not $UupUpdateId -and -not $RefreshBaseMedia) {
        $autoIso = Find-Local26H2Arm64Iso -MediaRootDir $MediaDir
        if ($autoIso) {
            $isoSeed = Import-RetailGaBaseMediaFromIso -IsoFile $autoIso -EditionSpec $editionSpec -MediaRootDir $MediaDir -AllowPartialFallback
        }
    }

    if ($isoSeed) {
        $gaBuild   = $isoSeed.GaBuild
        $baseMedia = $isoSeed.BaseMedia
        Write-Host "Resolved Retail GA Windows 11 ARM64 target from ISO: $($gaBuild.Title) [Build $($gaBuild.Build), Edition $($editionSpec.Name)]"
    } else {
        $gaBuild = Resolve-LatestRetailGaArm64Build -RequestedUpdateId $UupUpdateId
        Write-Host "Resolved Retail GA Windows 11 ARM64 target: $($gaBuild.Title) [Build $($gaBuild.Build), Edition $($editionSpec.Name), UpdateId $($gaBuild.UpdateId)]"
        if ([version]$gaBuild.Build -lt [version]"26300.1") {
            throw "Refusing to build legacy release $($gaBuild.Build); require >= 26300.1 (26H2)"
        }
        $baseMedia = Ensure-RetailGaBaseMedia -GaBuild $gaBuild -EditionSpec $editionSpec -MediaRootDir $MediaDir -ForceRefresh:$RefreshBaseMedia -IncludeUpdates:$IncludeUpdates
    }
}

if (-not $canResume) {
    Ensure-DirectoryClean $WorkDir
}
Ensure-DirectoryClean $mntBoot
Ensure-DirectoryClean $mntOs

try {
    if (-not $canResume) {
    # Step 2B: Copy cached 26H2 Retail base media_root, boot.wim, and install.wim into WorkDir
    Write-Host "=== [2/6] Staging cached $($gaBuild.Build) SetupMedia, boot.wim, and install.wim into $WorkDir ==="
    New-Item -ItemType Directory -Path $mediaRoot -Force | Out-Null
    & robocopy.exe $baseMedia.BaseMediaRoot $mediaRoot /E /NFL /NDL /NJH /NJS /NP | Out-Null
    if ($LASTEXITCODE -gt 7) { throw "robocopy base_media_root -> media_root failed ($LASTEXITCODE)" }
    Copy-Item $baseMedia.BaseBootWim $bootWim -Force
    Copy-Item $baseMedia.BaseInstallWim $installWim -Force
    } else {
        Write-Host "=== [2/6] Reusing cached media_root, boot.wim, and install.wim in $WorkDir ==="
    }

    $rtl8156DriverDir = $null
    if ((-not $canUsbOnly) -and ((-not $canResume) -or $canUpdateWims)) {
        New-Item -ItemType Directory -Path $MediaDir -Force | Out-Null
        $rtl8156DriverDir = Ensure-Rtl8156Arm64WhqlDriver -CacheRootDir $MediaDir
    }

    # Step 2C: Service boot.wim (Index 2 - Setup)
    if ((-not $canResume) -or $canUpdateWims) {
    Write-Host "=== [3/6] Updating WinPE Setup boot.wim (Index 2) ==="
    Invoke-Checked "dism.exe" @("/Mount-Image", "/ImageFile:$bootWim", "/Index:2", "/MountDir:$mntBoot")
    try {
        Import-OfflineDriverCa -MountPath $mntBoot -CerPath "$BundleDir\tools\RasPutWinDriverCA.cer"
        if (-not $canUpdateWims) {
            Invoke-Checked "dism.exe" @("/Image:$mntBoot", "/Add-Driver", "/Driver:$BundleDir\drivers_winpe", "/Recurse", "/ForceUnsigned")
            if ($rtl8156DriverDir) {
                Invoke-Checked "dism.exe" @("/Image:$mntBoot", "/Add-Driver", "/Driver:$rtl8156DriverDir", "/Recurse")
            }
        } else {
            Sync-OfflineDriversFromDir -MountPath $mntBoot -DriverRoot "$BundleDir\drivers_winpe"
            if ($rtl8156DriverDir) {
                Sync-OfflineDriversFromDir -MountPath $mntBoot -DriverRoot $rtl8156DriverDir
            }
        }

        # Unlock external USB disk targets natively inside GUI Setup + prioritize brcmnvme over inbox stornvme
        $peSysHive = "$mntBoot\Windows\System32\Config\SYSTEM"
        & cmd.exe /c "reg.exe unload HKLM\TempPeSys >nul 2>&1" | Out-Null
        Invoke-Checked "reg.exe" @("load", "HKLM\TempPeSys", $peSysHive)
        try {
            New-Item -Path "HKLM:\TempPeSys\Setup\AllowExternalUSBDeployment" -Force | Out-Null
            Set-OfflineBrcmNvmePriority -LoadedSysKey "TempPeSys"
        } finally {
            [GC]::Collect()
            [GC]::WaitForPendingFinalizers()
            Start-Sleep -Milliseconds 500
            Invoke-Checked "reg.exe" @("unload", "HKLM\TempPeSys")
        }

        Copy-StagedRpi5Firmware -BundleUefiDir "$BundleDir\uefi" -DtbCacheDir $rpi5DtbDir -DestDir "$mntBoot\RasPutWin\Firmware"

        Copy-Item "$BundleDir\tools\rasputwin_pe_launcher.exe" "$mntBoot\Windows\System32\rasputwin_pe_launcher.exe" -Force
        $winpeshlIni = "[LaunchApps]`r`n%SYSTEMROOT%\System32\rasputwin_pe_launcher.exe`r`n"
        [System.IO.File]::WriteAllText("$mntBoot\Windows\System32\winpeshl.ini", $winpeshlIni, [System.Text.Encoding]::ASCII)

        $usbInstallCmd = @'
@echo off
setlocal enabledelayedexpansion
echo ================================================================
echo  RasPutWin Clean Windows 11 GA Installer (USB SSD Helper)
echo ================================================================
echo.
if "%~1"=="" (
    echo list disk | diskpart
    echo.
    set /p TARGET_DISK="Enter Target SSD Disk Number (e.g. 1): "
) else (
    set TARGET_DISK=%~1
)
if "%TARGET_DISK%"=="" (
    echo Aborted.
    exit /b 1
)
set SRC_WIM=
for %%D in (D E F G H I J K L M N O P Q R S T U V W Y Z C) do (
    if exist "%%D:\sources\install.wim" (
        set SRC_WIM=%%D:\sources\install.wim
        goto :found_wim
    )
)
echo ERROR: Could not locate \sources\install.wim on any drive!
exit /b 1
:found_wim
echo Found Windows image: %SRC_WIM%
echo WARNING: All data on Disk %TARGET_DISK% will be wiped!
if "%~1"=="" (
    set CONFIRM=
    set /p CONFIRM="Type Y to wipe Disk %TARGET_DISK% and install Windows 11 GA: "
    if /I not "!CONFIRM!"=="Y" (
        echo Aborted.
        exit /b 1
    )
)
set DP_SCRIPT=%TEMP%\rasputwin_dp.txt
(
    echo select disk %TARGET_DISK%
    echo clean
    echo convert mbr noerr
    echo convert gpt noerr
    echo create partition efi size=512
    echo format quick fs=fat32 label="RPI5_ESP"
    echo assign letter=S
    echo create partition msr size=16
    echo create partition primary
    echo format quick fs=ntfs label="Windows"
    echo assign letter=W
    echo exit
) > "%DP_SCRIPT%"
diskpart /s "%DP_SCRIPT%"
if errorlevel 1 (
    echo ERROR: diskpart failed!
    exit /b 1
)
echo Applying Windows 11 GA Pro to W:\...
dism /Apply-Image /ImageFile:"%SRC_WIM%" /Index:1 /ApplyDir:W:\
if errorlevel 1 (
    echo ERROR: DISM Apply-Image failed!
    exit /b 1
)
echo Configuring UEFI boot partition S:\...
if exist "X:\RasPutWin\Firmware\RPI_EFI.fd" (
    copy /Y "X:\RasPutWin\Firmware\RPI_EFI.fd" "S:\RPI_EFI.fd" >nul
    copy /Y "X:\RasPutWin\Firmware\config.txt" "S:\config.txt" >nul
    for %%F in ("X:\RasPutWin\Firmware\bcm2712*.dtb") do copy /Y "%%~fF" "S:\%%~nxF" >nul
    if exist "X:\RasPutWin\Firmware\COPYING.linux" copy /Y "X:\RasPutWin\Firmware\COPYING.linux" "S:\COPYING.linux" >nul
    if not exist "S:\overlays" mkdir "S:\overlays"
    for %%O in ("X:\RasPutWin\Firmware\overlays\*") do copy /Y "%%~fO" "S:\overlays\%%~nxO" >nul
)
W:\Windows\System32\bcdboot.exe W:\Windows /s S: /f UEFI
if errorlevel 1 (
    echo ERROR: bcdboot failed!
    exit /b 1
)
if not exist "S:\EFI\Boot" mkdir "S:\EFI\Boot"
if exist "W:\Windows\Boot\EFI\bootmgfw.efi" copy /Y "W:\Windows\Boot\EFI\bootmgfw.efi" "S:\EFI\Boot\bootaa64.efi" >nul
bcdedit /store S:\EFI\Microsoft\Boot\BCD /set {default} testsigning on >nul
bcdedit /store S:\EFI\Microsoft\Boot\BCD /set {default} nointegritychecks on >nul
bcdedit /store S:\EFI\Microsoft\Boot\BCD /set {default} bootstatuspolicy IgnoreAllFailures >nul
bcdedit /store S:\EFI\Microsoft\Boot\BCD /set {default} recoveryenabled No >nul
echo.
echo SUCCESS! Run "wpeutil reboot" (or close Setup) to enter interactive Windows 11 OOBE.
exit /b 0
'@
        [System.IO.File]::WriteAllText("$mntBoot\Windows\System32\Install-ToUsbSsd.cmd", $usbInstallCmd, (New-Object System.Text.UTF8Encoding($false)))
        Copy-Item "$mntBoot\Windows\System32\Install-ToUsbSsd.cmd" (Join-Path $WorkDir "Install-ToUsbSsd.cmd") -Force

        Invoke-Checked "dism.exe" @("/Unmount-Image", "/MountDir:$mntBoot", "/Commit")
    } catch {
        & cmd.exe /c "dism.exe /Unmount-Image /MountDir:`"$mntBoot`" /Discard >nul 2>&1" | Out-Null
        throw
    }
    } else {
        Write-Host "=== [3/6] Skipping boot.wim servicing (-UsbOnly) ==="
    }

    # Step 2D: Service all edition indexes in install.wim
    if (-not $canUsbOnly) {
    if (-not $rtl8156DriverDir) {
        New-Item -ItemType Directory -Path $MediaDir -Force | Out-Null
        $rtl8156DriverDir = Ensure-Rtl8156Arm64WhqlDriver -CacheRootDir $MediaDir
    }
    $wimIndexes = @(Get-WindowsImage -ImagePath $installWim)
    Write-Host "=== [4/6] Updating install.wim ($($wimIndexes.Count) edition index(es)): Drivers, USB Flags & Provisioning Scripts ==="
    foreach ($wimImg in $wimIndexes) {
    Write-Host "--- Servicing install.wim Index $($wimImg.ImageIndex): $($wimImg.ImageName) ---"
    Invoke-Checked "dism.exe" @("/Mount-Image", "/ImageFile:$installWim", "/Index:$($wimImg.ImageIndex)", "/MountDir:$mntOs")
    try {
        Import-OfflineDriverCa -MountPath $mntOs -CerPath "$BundleDir\tools\RasPutWinDriverCA.cer"
        if (-not $canUpdateWims) {
            Invoke-Checked "dism.exe" @("/Image:$mntOs", "/Add-Driver", "/Driver:$BundleDir\drivers_os", "/Recurse", "/ForceUnsigned")
            if ($rtl8156DriverDir) {
                Invoke-Checked "dism.exe" @("/Image:$mntOs", "/Add-Driver", "/Driver:$rtl8156DriverDir", "/Recurse")
            }
        } else {
            Sync-OfflineDriversFromDir -MountPath $mntOs -DriverRoot "$BundleDir\drivers_os"
            if ($rtl8156DriverDir) {
                Sync-OfflineDriversFromDir -MountPath $mntOs -DriverRoot $rtl8156DriverDir
            }
        }

        # Patch SYSTEM hive for native USB SSD boot compatibility + brcmnvme non-coherent NVMe priority
        $sysHive = "$mntOs\Windows\System32\Config\SYSTEM"
        & cmd.exe /c "reg.exe unload HKLM\TempGaSys >nul 2>&1" | Out-Null
        Invoke-Checked "reg.exe" @("load", "HKLM\TempGaSys", $sysHive)
        try {
            $cur = (Get-ItemProperty -Path "HKLM:\TempGaSys\Select").Default
            $cs  = "ControlSet{0:D3}" -f $cur
            New-ItemProperty -Path "HKLM:\TempGaSys\$cs\Control" -Name "BootDriverFlags" -PropertyType DWord -Value 0x14 -Force | Out-Null
            if (-not (Test-Path "HKLM:\TempGaSys\$cs\Control\PnP")) {
                New-Item -Path "HKLM:\TempGaSys\$cs\Control\PnP" -Force | Out-Null
            }
            New-ItemProperty -Path "HKLM:\TempGaSys\$cs\Control\PnP" -Name "PollBootPartitionTimeout" -PropertyType DWord -Value 30000 -Force | Out-Null
            foreach ($svc in @("USBXHCI", "USBHUB3", "USBSTOR", "UASPSTOR")) {
                $svcPath = "HKLM:\TempGaSys\$cs\Services\$svc"
                if (Test-Path $svcPath) {
                    Set-ItemProperty -Path $svcPath -Name "Start" -Value 0 -Type DWord
                }
            }
            New-Item -Path "HKLM:\TempGaSys\Setup\AllowExternalUSBDeployment" -Force | Out-Null
            Set-OfflineBrcmNvmePriority -LoadedSysKey "TempGaSys"
        } finally {
            [GC]::Collect()
            [GC]::WaitForPendingFinalizers()
            Start-Sleep -Milliseconds 500
            Invoke-Checked "reg.exe" @("unload", "HKLM\TempGaSys")
        }

        # Stage C:\Windows\RasPutWin + C:\Program Files\RasPutWin + FirstBoot SetupComplete.cmd (interactive OOBE preserved; zero user manipulation)
        $osRas = "$mntOs\Windows\RasPutWin"
        $osProgRas = "$mntOs\Program Files\RasPutWin"
        $osScripts = "$mntOs\Windows\Setup\Scripts"
        New-Item -ItemType Directory -Path "$osRas\Certs", "$osRas\Firmware\overlays", $osProgRas, $osScripts -Force | Out-Null
        Remove-Item -Path "$osRas\EnsureWifiSdio.ps1" -Force -ErrorAction SilentlyContinue
        Remove-Item -Path "$osRas\OpenSSH-ARM64" -Recurse -Force -ErrorAction SilentlyContinue

        Copy-Item "$BundleDir\tools\RasPutWinDriverCA.cer" "$osRas\Certs\RasPutWinDriverCA.cer" -Force
        Copy-Item "$BundleDir\tools\rasputwin_config.exe" "$osProgRas\rasputwin_config.exe" -Force
        Copy-Item "$BundleDir\tools\rasputwin_config.exe" "$osRas\rasputwin_config.exe" -Force
        Copy-Item "$BundleDir\tools\rasputwin_diag.exe" "$osRas\rasputwin_diag.exe" -Force
        Copy-StagedRpi5Firmware -BundleUefiDir "$BundleDir\uefi" -DtbCacheDir $rpi5DtbDir -DestDir "$osRas\Firmware"
        if ($EnableLabRemoteAccess) {
            New-Item -ItemType Directory -Path "$osRas\OpenSSH-ARM64" -Force | Out-Null
            Expand-Archive -Path "$BundleDir\tools\OpenSSH-ARM64.zip" -DestinationPath "$osRas\OpenSSH-ARM64" -Force
            if (Test-Path "$osRas\OpenSSH-ARM64\OpenSSH-ARM64\sshd.exe") {
                Copy-Item -Path "$osRas\OpenSSH-ARM64\OpenSSH-ARM64\*" -Destination "$osRas\OpenSSH-ARM64\" -Recurse -Force
                Remove-Item "$osRas\OpenSSH-ARM64\OpenSSH-ARM64" -Recurse -Force
            }
            if ($SshPublicKey) {
                $utf8NoBomKey = New-Object System.Text.UTF8Encoding($false)
                [System.IO.File]::WriteAllText("$osRas\OpenSSH-ARM64\authorized_keys.pub", $SshPublicKey.Trim() + "`n", $utf8NoBomKey)
            }
        }

        $firstBootPs1 = @'
$ErrorActionPreference = 'Continue'
$rasRoot = 'C:\Windows\RasPutWin'
$logPath = Join-Path $rasRoot 'firstboot.log'
function Write-FbLog([string]$msg) {
    $line = "[$(Get-Date -Format 'yyyy-MM-dd HH:mm:ss')] $msg"
    Add-Content -Path $logPath -Value $line -Encoding UTF8 -ErrorAction SilentlyContinue
}
Write-FbLog "=== FirstBootProvision.ps1 Started ==="

# 1. Trust RasPutWin Test-Signing CA
$caCert = Join-Path $rasRoot 'Certs\RasPutWinDriverCA.cer'
if (Test-Path $caCert) {
    Import-Certificate -FilePath $caCert -CertStoreLocation 'Cert:\LocalMachine\Root' -ErrorAction SilentlyContinue | Out-Null
    Import-Certificate -FilePath $caCert -CertStoreLocation 'Cert:\LocalMachine\TrustedPublisher' -ErrorAction SilentlyContinue | Out-Null
    Write-FbLog "Imported RasPutWinDriverCA.cer"
}

# 2. Boot Status Settings (preserve stock Microsoft Windows 11 balanced power defaults on end-user installs)
& bcdedit.exe /set "{default}" testsigning on 2>$null | Out-Null
& bcdedit.exe /set "{current}" testsigning on 2>$null | Out-Null
& bcdedit.exe /set "{default}" nointegritychecks on 2>$null | Out-Null
& bcdedit.exe /set "{current}" nointegritychecks on 2>$null | Out-Null
& bcdedit.exe /set "{default}" bootstatuspolicy IgnoreAllFailures 2>$null | Out-Null
& bcdedit.exe /set "{current}" bootstatuspolicy IgnoreAllFailures 2>$null | Out-Null
& bcdedit.exe /set "{default}" recoveryenabled No 2>$null | Out-Null
& bcdedit.exe /set "{current}" recoveryenabled No 2>$null | Out-Null

# 3. Provision RasPutWin Config (PoC v0) Start Menu & Public Desktop shortcuts
try {
    & schtasks.exe /delete /tn "RasPutWin-EnsureWifiSdio" /f 2>$null | Out-Null
    $cfgExe = 'C:\Program Files\RasPutWin\rasputwin_config.exe'
    if (Test-Path $cfgExe) {
        $wsh = New-Object -ComObject WScript.Shell
        foreach ($lnkPath in @(
            'C:\ProgramData\Microsoft\Windows\Start Menu\Programs\RasPutWin Config.lnk',
            'C:\Users\Public\Desktop\RasPutWin Config.lnk'
        )) {
            $lnkDir = Split-Path -Parent $lnkPath
            if (-not (Test-Path $lnkDir)) {
                New-Item -ItemType Directory -Path $lnkDir -Force | Out-Null
            }
            $sc = $wsh.CreateShortcut($lnkPath)
            $sc.TargetPath = $cfgExe
            $sc.WorkingDirectory = 'C:\Program Files\RasPutWin'
            $sc.Description = 'RasPutWin Raspberry Pi 5 Hardware & Firmware Configuration'
            $sc.IconLocation = "$cfgExe,0"
            $sc.Save()
        }
        Write-FbLog "Created Start Menu and Public Desktop shortcuts for RasPutWin Config"
    }
} catch {
    Write-FbLog "RasPutWin Config shortcut warning: $_"
}

# 4. Optional Lab Remote Access (OpenSSH-ARM64 + RDP + AC Stay-Awake) - only runs when staged via -EnableLabRemoteAccess
$sshSrc = Join-Path $rasRoot 'OpenSSH-ARM64'
if (Test-Path $sshSrc) {
    & powercfg.exe /change standby-timeout-ac 0 2>$null | Out-Null
    & powercfg.exe /change monitor-timeout-ac 0 2>$null | Out-Null
    & powercfg.exe /hibernate off 2>$null | Out-Null
    try {
        $sshDst = 'C:\Program Files\OpenSSH'
        $sshSrcActual = $null
        if (Test-Path (Join-Path $sshSrc 'sshd.exe')) {
            $sshSrcActual = $sshSrc
        } else {
            $sub = Get-ChildItem -Path $sshSrc -Directory -ErrorAction SilentlyContinue |
                Where-Object { Test-Path (Join-Path $_.FullName 'sshd.exe') } |
                Select-Object -First 1
            if ($sub) { $sshSrcActual = $sub.FullName }
        }
        if ((-not (Test-Path (Join-Path $sshDst 'sshd.exe'))) -and $sshSrcActual) {
            New-Item -ItemType Directory -Path $sshDst -Force | Out-Null
            Copy-Item -Path (Join-Path $sshSrcActual '*') -Destination $sshDst -Recurse -Force
        }
        $instSshd = Join-Path $sshDst 'install-sshd.ps1'
        if ((-not (Get-Service -Name 'sshd' -ErrorAction SilentlyContinue)) -and (Test-Path $instSshd)) {
            & $instSshd -Confirm:$false | Out-Null
        }
        Set-Service -Name 'ssh-agent' -StartupType Automatic -ErrorAction SilentlyContinue
        Set-Service -Name 'sshd' -StartupType Automatic -ErrorAction SilentlyContinue
        Start-Service -Name 'ssh-agent' -ErrorAction SilentlyContinue
        Start-Service -Name 'sshd' -ErrorAction SilentlyContinue

        $sshData = 'C:\ProgramData\ssh'
        New-Item -ItemType Directory -Path $sshData -Force | Out-Null
        $utf8NoBom = New-Object System.Text.UTF8Encoding($false)
        $sshdCfg = @"
Port 22
AddressFamily any
ListenAddress 0.0.0.0
ListenAddress ::
PubkeyAuthentication yes
AuthorizedKeysFile .ssh/authorized_keys
PasswordAuthentication yes
PermitEmptyPasswords no
Subsystem sftp sftp-server.exe

Match Group administrators
       AuthorizedKeysFile __PROGRAMDATA__/ssh/administrators_authorized_keys
"@
        [System.IO.File]::WriteAllText((Join-Path $sshData 'sshd_config'), $sshdCfg, $utf8NoBom)
        $stagedPub = Join-Path $sshSrc 'authorized_keys.pub'
        if (Test-Path $stagedPub) {
            $adminKeys = Join-Path $sshData 'administrators_authorized_keys'
            Copy-Item -Path $stagedPub -Destination $adminKeys -Force
            & icacls.exe $adminKeys /inheritance:r /grant "SYSTEM:(F)" /grant "*S-1-5-32-544:(F)" | Out-Null
        }
        New-Item -Path 'HKLM:\SOFTWARE\OpenSSH' -Force | Out-Null
        New-ItemProperty -Path 'HKLM:\SOFTWARE\OpenSSH' -Name 'DefaultShell' -Value 'C:\Windows\System32\WindowsPowerShell\v1.0\powershell.exe' -PropertyType String -Force | Out-Null
        & netsh.exe advfirewall firewall add rule name="RasPutWin-OpenSSH-In" dir=in action=allow protocol=TCP localport=22 profile=any | Out-Null
        & netsh.exe advfirewall firewall add rule name="RasPutWin-ICMPv4-In" dir=in action=allow protocol=icmpv4:8,any profile=any | Out-Null
        Restart-Service -Name 'sshd' -Force -ErrorAction SilentlyContinue
        Write-FbLog "Configured optional OpenSSH-ARM64"
    } catch {
        Write-FbLog "OpenSSH warning: $_"
    }

    & reg.exe add "HKLM\SYSTEM\CurrentControlSet\Control\Terminal Server" /v fDenyTSConnections /t REG_DWORD /d 0 /f | Out-Null
    & reg.exe add "HKLM\SOFTWARE\Policies\Microsoft\Windows NT\Terminal Services" /v fEnableWddmDriver /t REG_DWORD /d 0 /f | Out-Null
    & reg.exe add "HKLM\SYSTEM\CurrentControlSet\Control\Terminal Server\WinStations\RDP-Tcp" /v fEnableWddmDriver /t REG_DWORD /d 0 /f | Out-Null
    & reg.exe add "HKLM\SYSTEM\CurrentControlSet\Control\Terminal Server\WinStations\RDP-Tcp" /v SecurityLayer /t REG_DWORD /d 1 /f | Out-Null
    & reg.exe add "HKLM\SYSTEM\CurrentControlSet\Control\Terminal Server\WinStations\RDP-Tcp" /v UserAuthentication /t REG_DWORD /d 0 /f | Out-Null
    & reg.exe add "HKLM\SYSTEM\CurrentControlSet\Control\Terminal Server\WinStations\RDP-Tcp" /v SelectTransport /t REG_DWORD /d 1 /f | Out-Null
    & sc.exe config TermService start= auto | Out-Null
    & netsh.exe advfirewall firewall add rule name="RasPutWin-RDP-TCP-3389" dir=in action=allow protocol=TCP localport=3389 profile=any | Out-Null
    & netsh.exe advfirewall firewall add rule name="RasPutWin-RDP-UDP-3389" dir=in action=allow protocol=UDP localport=3389 profile=any | Out-Null
    Write-FbLog "Configured optional RDP"
}

# 6. Always sync latest RPI_EFI.fd + config.txt + DTB onto system ESP (enables standalone NVMe/USB boot)
try {
    $espLetter = $null
    foreach ($c in [char[]]('Z','Y','X','W','V','U','T','M','N')) {
        if (-not (Test-Path "${c}:\")) { $espLetter = "${c}:"; break }
    }
    if ($espLetter) {
        & mountvol.exe $espLetter /S 2>$null | Out-Null
        if (Test-Path "$espLetter\EFI") {
            Copy-Item "$rasRoot\Firmware\RPI_EFI.fd" "$espLetter\RPI_EFI.fd" -Force
            Copy-Item "$rasRoot\Firmware\config.txt" "$espLetter\config.txt" -Force
            Get-ChildItem -Path "$rasRoot\Firmware" -Filter "bcm2712*.dtb" -File -ErrorAction SilentlyContinue | ForEach-Object {
                Copy-Item -LiteralPath $_.FullName -Destination (Join-Path $espLetter $_.Name) -Force
            }
            if (Test-Path "$rasRoot\Firmware\COPYING.linux") {
                Copy-Item "$rasRoot\Firmware\COPYING.linux" "$espLetter\COPYING.linux" -Force
            }
            if (Test-Path "$rasRoot\Firmware\overlays") {
                New-Item -ItemType Directory -Path "$espLetter\overlays" -Force | Out-Null
                Get-ChildItem -Path "$rasRoot\Firmware\overlays" -File -ErrorAction SilentlyContinue | ForEach-Object {
                    Copy-Item -LiteralPath $_.FullName -Destination (Join-Path "$espLetter\overlays" $_.Name) -Force
                }
            }
            Write-FbLog "Synced RPI_EFI.fd + config.txt + bcm2712*.dtb + overlays onto ESP ($espLetter)"
        }
        & mountvol.exe $espLetter /D 2>$null | Out-Null
    }
} catch {
    Write-FbLog "ESP copy warning: $_"
}

# 7. Ensure current boot has testsigning active so all 12 RasPutWin drivers load for OOBE
$flag = Join-Path $rasRoot 'testsigning_reboot_done.flag'
$bcdOut = (& bcdedit.exe /enum "{current}" 2>$null) -join "`n"
if (($bcdOut -notmatch 'testsigning\s+Yes') -and (-not (Test-Path $flag))) {
    Set-Content -Path $flag -Value (Get-Date -Format 'o')
    Write-FbLog "testsigning not yet Yes in {current}; triggering single pre-OOBE reboot..."
    & shutdown.exe /r /t 2
} else {
    Write-FbLog "=== FirstBootProvision.ps1 Completed Cleanly ==="
}
'@
        $utf8NoBom = New-Object System.Text.UTF8Encoding($false)
        [System.IO.File]::WriteAllText("$osRas\FirstBootProvision.ps1", $firstBootPs1, $utf8NoBom)

        $setupComplete = "@echo off`r`npowershell.exe -NoProfile -ExecutionPolicy Bypass -File C:\Windows\RasPutWin\FirstBootProvision.ps1 >> C:\Windows\RasPutWin\setupcomplete.log 2>&1`r`nexit /b 0`r`n"
        [System.IO.File]::WriteAllText("$osScripts\SetupComplete.cmd", $setupComplete, [System.Text.Encoding]::ASCII)

        Invoke-Checked "dism.exe" @("/Unmount-Image", "/MountDir:$mntOs", "/Commit")
    } catch {
        & cmd.exe /c "dism.exe /Unmount-Image /MountDir:`"$mntOs`" /Discard >nul 2>&1" | Out-Null
        throw
    }
    }
    } else {
        Write-Host "=== [4/6] Skipping install.wim servicing (-UsbOnly) ==="
    }

    if ($SkipUsbFlash) {
        Write-Host "SkipUsbFlash set; staged WIMs remain in $WorkDir"
        return
    }

    # Step 2E: Partition & Populate Target USB Installer Drive
    Write-Host "=== [5/6] Formatting Disk $($targetUsb.Number) ('$($targetUsb.FriendlyName)') as Dual-Partition UEFI Installer ==="
    if ($targetUsb.Number -eq 0 -or $targetUsb.IsBoot -or $targetUsb.IsSystem -or $targetUsb.BusType -ne "USB") {
        throw "SAFETY ABORT before diskpart"
    }
    $dpCreate = Join-Path $WorkDir "create_usb_parts.dp"
    $dpCreateLines = @(
        "select disk $($targetUsb.Number)",
        "clean",
        "rescan",
        "select disk $($targetUsb.Number)",
        "convert mbr noerr",
        "convert gpt noerr",
        "create partition primary size=1536",
        "create partition primary",
        "rescan",
        "exit"
    )
    [System.IO.File]::WriteAllText($dpCreate, ($dpCreateLines -join "`r`n") + "`r`n", [System.Text.Encoding]::ASCII)
    Invoke-Checked "diskpart.exe" @("/s", $dpCreate)
    Start-Sleep -Seconds 3

    function Get-UsbPartitionVolumeNumber([int]$DiskNum, [int]$PartNum) {
        $dpQuery = Join-Path $WorkDir "query_p${PartNum}.dp"
        [System.IO.File]::WriteAllText($dpQuery, "select disk $DiskNum`r`nselect partition $PartNum`r`ndetail partition`r`nexit`r`n", [System.Text.Encoding]::ASCII)
        $out = (& diskpart.exe /s $dpQuery) -join "`n"
        if ($out -match '\*\s*Volume\s+(\d+)\s+.*Removable') {
            return [int]$Matches[1]
        }
        throw "Could not resolve Removable Volume number for Disk $DiskNum Partition ${PartNum}:`n$out"
    }

    $volBoot  = Get-UsbPartitionVolumeNumber -DiskNum $targetUsb.Number -PartNum 1
    $volSetup = Get-UsbPartitionVolumeNumber -DiskNum $targetUsb.Number -PartNum 2
    if ($volBoot -le 2 -or $volSetup -le 2 -or $volBoot -eq $volSetup) {
        throw "SAFETY ABORT: Unexpected volume numbers volBoot=$volBoot volSetup=$volSetup"
    }

    $bLetter = Get-FreeDriveLetter
    $sLetter = ([char[]]('Z','Y','X','W','V','U','T','S','R','Q','P','O','N','M','L','K') | Where-Object { $_ -ne $bLetter -and -not (Test-Path "${_}:") } | Select-Object -First 1)
    if (-not $bLetter -or -not $sLetter) { throw "Could not allocate two free drive letters" }

    $dpFmt = Join-Path $WorkDir "format_usb_vols.dp"
    $dpFmtLines = @(
        "select volume $volBoot",
        "format fs=fat32 label=`"RPI5_BOOT`" quick override",
        "assign letter=$bLetter",
        "select volume $volSetup",
        "format fs=ntfs label=`"WIN11_SETUP`" quick override",
        "assign letter=$sLetter",
        "exit"
    )
    [System.IO.File]::WriteAllText($dpFmt, ($dpFmtLines -join "`r`n") + "`r`n", [System.Text.Encoding]::ASCII)
    Invoke-Checked "diskpart.exe" @("/s", $dpFmt)
    Start-Sleep -Seconds 2

    $bootRoot  = "${bLetter}:"
    $setupRoot = "${sLetter}:"
    Write-Host "Mounted USB partitions: Boot=$bootRoot (FAT32), Setup=$setupRoot (NTFS)"

    Write-Host "=== [6/6] Populating FAT32 Boot & NTFS Setup Partitions ==="
    foreach ($dirName in @("boot", "efi")) {
        if (Test-Path "$mediaRoot\$dirName") {
            Copy-Item "$mediaRoot\$dirName" -Destination "$bootRoot\$dirName" -Recurse -Force
        }
    }
    foreach ($fileName in @("bootmgr", "bootmgr.efi")) {
        if (Test-Path "$mediaRoot\$fileName") {
            Copy-Item "$mediaRoot\$fileName" -Destination "$bootRoot\$fileName" -Force
        }
    }
    Copy-StagedRpi5Firmware -BundleUefiDir "$BundleDir\uefi" -DtbCacheDir $rpi5DtbDir -DestDir $bootRoot
    Copy-Item "$WorkDir\Install-ToUsbSsd.cmd" "$bootRoot\Install-ToUsbSsd.cmd" -Force

    New-Item -ItemType Directory -Path "$bootRoot\sources" -Force | Out-Null
    Write-Host "Copying WinPE boot.wim ($([math]::Round((Get-Item $bootWim).Length / 1MB, 1)) MB) to $bootRoot\sources\boot.wim..."
    Copy-FileWithProgress -SourcePath $bootWim -DestinationPath "$bootRoot\sources\boot.wim" -Activity "Copying WinPE boot.wim to FAT32 boot partition ($bootRoot)"

    # Preserve Microsoft Setup Boot Manager at \EFI\Boot\winpe_bootaa64.efi and install smart RasPutWinUsbBoot.efi shim at \EFI\Boot\bootaa64.efi
    New-Item -ItemType Directory -Path "$bootRoot\EFI\Boot" -Force | Out-Null
    $srcBootEfi = if (Test-Path "$mediaRoot\efi\boot\bootaa64.efi") { "$mediaRoot\efi\boot\bootaa64.efi" } else { "$mediaRoot\efi\microsoft\boot\bootmgfw.efi" }
    Copy-Item $srcBootEfi "$bootRoot\EFI\Boot\winpe_bootaa64.efi" -Force
    Copy-Item "$BundleDir\uefi\RasPutWinUsbBoot.efi" "$bootRoot\EFI\Boot\bootaa64.efi" -Force
    foreach ($bcdRel in @("efi\microsoft\boot\bcd", "boot\bcd")) {
        $bcdPath = "$bootRoot\$bcdRel"
        if (Test-Path $bcdPath) {
            & bcdedit.exe /store $bcdPath /set "{default}" testsigning on | Out-Null
            & bcdedit.exe /store $bcdPath /set "{default}" nointegritychecks on | Out-Null
            & bcdedit.exe /store $bcdPath /set "{default}" bootstatuspolicy IgnoreAllFailures | Out-Null
            & bcdedit.exe /store $bcdPath /ems "{default}" on | Out-Null
            & bcdedit.exe /store $bcdPath /emssettings EMSPORT:1 EMSBAUDRATE:115200 | Out-Null
            Write-Host "Configured BCD flags on $bcdPath"
        }
    }

    # Copy media_root -> NTFS setup partition and install serviced WIMs + ei.cfg + extra assets
    Write-Host "Copying media_root and serviced WIMs to $setupRoot..."
    & robocopy.exe $mediaRoot "$setupRoot\" /E /NFL /NDL /NJH /NJS /NP | Out-Null
    if ($LASTEXITCODE -gt 7) { throw "robocopy failed with exit code $LASTEXITCODE" }
    New-Item -ItemType Directory -Path "$setupRoot\sources" -Force | Out-Null
    Write-Host "Copying WinPE boot.wim ($([math]::Round((Get-Item $bootWim).Length / 1MB, 1)) MB) to $setupRoot\sources\boot.wim..."
    Copy-FileWithProgress -SourcePath $bootWim -DestinationPath "$setupRoot\sources\boot.wim" -Activity "Copying WinPE boot.wim to NTFS setup partition ($setupRoot)"
    Write-Host "Copying install.wim ($([math]::Round((Get-Item $installWim).Length / 1GB, 2)) GB) to $setupRoot\sources\install.wim..."
    Copy-FileWithProgress -SourcePath $installWim -DestinationPath "$setupRoot\sources\install.wim" -Activity "Copying Windows 11 install.wim to NTFS setup partition ($setupRoot)"
    Write-Host "Finished copying install.wim."

    $eiCfg = "[Channel]`r`nRetail`r`n[VL]`r`n0`r`n"
    [System.IO.File]::WriteAllText("$setupRoot\sources\ei.cfg", $eiCfg, [System.Text.Encoding]::ASCII)

    New-Item -ItemType Directory -Path "$setupRoot\RasPutWin\Drivers", "$setupRoot\RasPutWin\Firmware\overlays", "$setupRoot\RasPutWin\Tools" -Force | Out-Null
    Copy-Item "$BundleDir\drivers_os\*" "$setupRoot\RasPutWin\Drivers\" -Recurse -Force
    $cachedRtlDir = Join-Path $MediaDir "ThirdPartyDrivers\rtl8156-arm64"
    if (Test-Path "$cachedRtlDir\rtu56cx22arm64.sys") {
        New-Item -ItemType Directory -Path "$setupRoot\RasPutWin\Drivers\rtl8156-arm64" -Force | Out-Null
        Copy-Item "$cachedRtlDir\*" "$setupRoot\RasPutWin\Drivers\rtl8156-arm64\" -Recurse -Force
    }
    Copy-StagedRpi5Firmware -BundleUefiDir "$BundleDir\uefi" -DtbCacheDir $rpi5DtbDir -DestDir "$setupRoot\RasPutWin\Firmware"
    Copy-Item "$BundleDir\tools\rasputwin_config.exe" "$setupRoot\RasPutWin\Tools\rasputwin_config.exe" -Force
    Copy-Item "$BundleDir\tools\rasputwin_diag.exe" "$setupRoot\RasPutWin\Tools\rasputwin_diag.exe" -Force
    if (Test-Path "$BundleDir\tools\Update-Drivers-Live.cmd") {
        Copy-Item "$BundleDir\tools\Update-Drivers-Live.cmd" "$setupRoot\RasPutWin\Update-Drivers-Live.cmd" -Force
    }
    if (Test-Path "$BundleDir\optional\UsbThumbInstall") {
        New-Item -ItemType Directory -Path "$setupRoot\RasPutWin\Optional\UsbThumbInstall" -Force | Out-Null
        Copy-Item "$BundleDir\optional\UsbThumbInstall\*" "$setupRoot\RasPutWin\Optional\UsbThumbInstall\" -Recurse -Force
    }
    Copy-Item "$WorkDir\Install-ToUsbSsd.cmd" "$setupRoot\Install-ToUsbSsd.cmd" -Force

    Start-Sleep -Seconds 2

    Write-Host "=== USB Verification ==="
    $verifyItems = @(
        Get-Item "$bootRoot\RPI_EFI.fd", "$bootRoot\config.txt"
        Get-ChildItem "$bootRoot" -Filter "bcm2712*.dtb" -File
        Get-ChildItem "$bootRoot\overlays" -File
        Get-Item "$bootRoot\EFI\Boot\bootaa64.efi", "$bootRoot\EFI\Boot\winpe_bootaa64.efi", "$bootRoot\sources\boot.wim", "$setupRoot\sources\install.wim", "$setupRoot\sources\ei.cfg"
    )
    $verifyItems | Select-Object FullName, Length | Format-Table -AutoSize | Out-String | Write-Host
    Write-Host "=== BCD ($bootRoot\efi\microsoft\boot\bcd) ==="
    & bcdedit.exe /store "$bootRoot\efi\microsoft\boot\bcd" /enum all | Out-String | Write-Host
    Write-Host "SUCCESS! Bootable Windows 11 GA ARM64 USB Installer is ready on Disk $($targetUsb.Number)."
} finally {
    Write-Host "Build script cleanup complete."
}
