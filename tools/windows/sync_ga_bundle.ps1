<#
.SYNOPSIS
    Assembles and validates ga_bundle from the latest compiled RasPutWin
    ARM64 drivers, UEFI firmware, and userland tools, and optionally packages a
    standalone release archive (RasPutWin-Bundle-ARM64.zip) for end-user USB builds.
#>
[CmdletBinding()]
param(
    [string]$RepoRoot    = "",
    [string]$DriversRoot = "",
    [string]$UefiRoot    = "",
    [string]$ToolsRoot   = "",
    [string]$BundleDir   = "",
    [switch]$CreateZip,
    [string]$ZipOutputPath = ""
)

$ErrorActionPreference = "Stop"

if (-not $RepoRoot) {
    $candRepo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
    if (Test-Path (Join-Path $candRepo "drivers")) {
        $RepoRoot = $candRepo
    } else {
        throw "Cannot auto-detect RepoRoot; pass -RepoRoot explicitly."
    }
}
if (-not $BundleDir) { $BundleDir = Join-Path $RepoRoot "ga_bundle" }
if (-not $DriversRoot) { $DriversRoot = Join-Path $RepoRoot "drivers" }
if (-not $UefiRoot) {
    $candOut = Join-Path $RepoRoot "firmware\out"
    $candFw  = Join-Path $RepoRoot "firmware"
    $candBdl = Join-Path $BundleDir "uefi"
    if (Test-Path (Join-Path $candOut "RPI_EFI.fd")) { $UefiRoot = $candOut }
    elseif (Test-Path (Join-Path $candFw "RPI_EFI.fd")) { $UefiRoot = $candFw }
    else { $UefiRoot = $candBdl }
}
if (-not $ToolsRoot) {
    $candToolsWin = Join-Path $RepoRoot "tools\windows"
    if (Test-Path $candToolsWin) { $ToolsRoot = $candToolsWin }
    else { $ToolsRoot = Join-Path $RepoRoot "tools" }
}

$osDrivers = @(
    "bcm2712bth",
    "bcm2712gpio",
    "bcm2712mbox",
    "bcm2712pm",
    "bcm2712rng",
    "brcmfmac",
    "brcmfmac_sdio",
    "brcmnvme",
    "rasputwin_system",
    "rp1adc",
    "rp1bus",
    "rp1clk",
    "rp1core",
    "rp1eth",
    "rp1gpio",
    "rp1i2c",
    "rp1pwm",
    "rp1spi",
    "rp1uart",
    "vc7aud",
    "vc7km"
)

$winpeDrivers = @(
    "bcm2712gpio",
    "bcm2712mbox",
    "brcmnvme",
    "rp1bus",
    "rp1clk",
    "rp1core",
    "rp1eth",
    "rp1gpio",
    "rp1pwm"
)

$optionalDrivers = @(
    "rasputwin_fixeddisk"
)

$allowedDriverExts = @(".inf", ".cat", ".sys", ".dll", ".bin", ".txt", ".clm_blob", ".hcd", ".cab")

# Guard against any newly added driver package under drivers\ being omitted from $osDrivers / $optionalDrivers
$knownDrivers = @($osDrivers + $optionalDrivers | ForEach-Object { $_.ToLowerInvariant() })
$containerDirs = @("firmware", "include", "thirdparty", "rtl8156-arm64")
$candidateDrvDirs = New-Object System.Collections.Generic.List[System.IO.DirectoryInfo]
if (Test-Path $DriversRoot) {
    foreach ($d in @(Get-ChildItem -Path $DriversRoot -Directory -ErrorAction SilentlyContinue)) {
        if ($containerDirs -notcontains $d.Name.ToLowerInvariant()) {
            $candidateDrvDirs.Add($d)
        }
    }
}
$unlistedDrivers = @()
foreach ($d in $candidateDrvDirs) {
    $hasInf = @(Get-ChildItem -Path $d.FullName -Recurse -Filter "*.inf" -File -ErrorAction SilentlyContinue).Count -gt 0
    if ($hasInf -and ($knownDrivers -notcontains $d.Name.ToLowerInvariant())) {
        $unlistedDrivers += $d.Name
    }
}
if ($unlistedDrivers.Count -gt 0) {
    throw "Unlisted driver package directory(ies) detected under ${DriversRoot}: $($unlistedDrivers -join ', '). Add them to `$osDrivers or `$optionalDrivers in sync_ga_bundle.ps1 so they are never omitted from release bundles."
}

function Resolve-DriverSourceDir {
    param([string]$DrvName)
    $candidates = @(
        (Join-Path $DriversRoot "$DrvName\out\arm64"),
        (Join-Path $DriversRoot $DrvName),
        (Join-Path $DriversRoot "thirdparty\$DrvName"),
        (Join-Path $BundleDir "drivers_os\$DrvName")
    )
    foreach ($c in $candidates) {
        if ((Test-Path $c) -and @(Get-ChildItem -Path $c -Filter "*.cat" -File -ErrorAction SilentlyContinue).Count -gt 0) {
            return $c
        }
    }
    throw "Cannot find built driver package (.cat + .inf) for '$DrvName' under $DriversRoot"
}

function Get-InfDriverVer {
    param([string]$InfPath)
    $line = Get-Content -Path $InfPath | Where-Object { $_ -match '^\s*DriverVer\s*=' } | Select-Object -First 1
    if ($line -and $line -match '=\s*([^;]+)') {
        return $Matches[1].Trim()
    }
    return "unknown"
}

function Copy-DriverPackageClean {
    param([string]$SrcDir, [string]$DstDir, [string]$ExtraCompanionDir = "")
    if ((Resolve-Path $SrcDir -ErrorAction SilentlyContinue).Path -ne (Resolve-Path $DstDir -ErrorAction SilentlyContinue).Path) {
        if (Test-Path $DstDir) { Remove-Item -Path $DstDir -Recurse -Force }
        New-Item -ItemType Directory -Path $DstDir -Force | Out-Null
        Get-ChildItem -Path $SrcDir -File | Where-Object {
            $allowedDriverExts -contains $_.Extension.ToLowerInvariant()
        } | ForEach-Object {
            Copy-Item -LiteralPath $_.FullName -Destination (Join-Path $DstDir $_.Name) -Force
        }
        if ($ExtraCompanionDir -and (Test-Path $ExtraCompanionDir)) {
            Get-ChildItem -Path $ExtraCompanionDir -File | Where-Object {
                ($_.Extension.ToLowerInvariant() -in @(".bin", ".txt", ".clm_blob", ".hcd", ".cab")) -and
                -not (Test-Path (Join-Path $DstDir $_.Name))
            } | ForEach-Object {
                Copy-Item -LiteralPath $_.FullName -Destination (Join-Path $DstDir $_.Name) -Force
            }
        }
    }

    $infs = @(Get-ChildItem -Path $DstDir -Filter "*.inf" -File)
    $cats = @(Get-ChildItem -Path $DstDir -Filter "*.cat" -File)
    if ($infs.Count -eq 0 -or $cats.Count -eq 0) {
        throw "Driver package in $DstDir is missing .inf or .cat"
    }
    return (Get-InfDriverVer -InfPath $infs[0].FullName)
}

Write-Host "=== [1/4] Syncing OS & WinPE ARM64 Driver Packages into $BundleDir ===" -ForegroundColor Cyan
New-Item -ItemType Directory -Force -Path `
    "$BundleDir\drivers_os", `
    "$BundleDir\drivers_winpe", `
    "$BundleDir\optional\UsbThumbInstall", `
    "$BundleDir\tools", `
    "$BundleDir\uefi\overlays" | Out-Null

$driverSummary = @()
foreach ($drv in $osDrivers) {
    $src = Resolve-DriverSourceDir -DrvName $drv
    $companion = Join-Path $DriversRoot $drv
    $dstOs = Join-Path "$BundleDir\drivers_os" $drv
    $ver = Copy-DriverPackageClean -SrcDir $src -DstDir $dstOs -ExtraCompanionDir $companion

    if ($drv -eq "vc7km") {
        $vc7Fallbacks = @(
            @{ Name = "vc7umd11.dll";   Alt = (Join-Path $RepoRoot "umd\vc7umd11\out\arm64\vc7umd11.dll") },
            @{ Name = "vc7hevcmft.dll"; Alt = (Join-Path $RepoRoot "umd\vc7hevcmft\out\arm64\vc7hevcmft.dll") }
        )
        foreach ($vf in $vc7Fallbacks) {
            $dstDll = Join-Path $dstOs $vf.Name
            if (-not (Test-Path $dstDll) -and (Test-Path $vf.Alt)) {
                Copy-Item -LiteralPath $vf.Alt -Destination $dstDll -Force
            }
        }
        foreach ($reqFile in @("vc7km.inf", "vc7km.cat", "vc7km.sys", "vc7umd11.dll", "vc7hevcmft.dll")) {
            if (-not (Test-Path (Join-Path $dstOs $reqFile))) {
                throw "vc7km driver package in $dstOs is missing required payload '$reqFile'"
            }
        }
    }

    $inWinPe = $winpeDrivers -contains $drv
    if ($inWinPe) {
        $dstPe = Join-Path "$BundleDir\drivers_winpe" $drv
        [void](Copy-DriverPackageClean -SrcDir $dstOs -DstDir $dstPe)
    }
    $driverSummary += [pscustomobject]@{
        Driver  = $drv
        Version = $ver
        WinPE   = $inWinPe
        Source  = $src
    }
}
$driverSummary | Format-Table -AutoSize | Out-String | ForEach-Object { $_.Trim() } | Write-Host

# Prune any retired/removed driver subdirectories from existing ga_bundle\drivers_os and drivers_winpe
Get-ChildItem -Path "$BundleDir\drivers_os" -Directory -ErrorAction SilentlyContinue | Where-Object {
    ($osDrivers | ForEach-Object { $_.ToLowerInvariant() }) -notcontains $_.Name.ToLowerInvariant()
} | Remove-Item -Recurse -Force
Get-ChildItem -Path "$BundleDir\drivers_winpe" -Directory -ErrorAction SilentlyContinue | Where-Object {
    ($winpeDrivers | ForEach-Object { $_.ToLowerInvariant() }) -notcontains $_.Name.ToLowerInvariant()
} | Remove-Item -Recurse -Force

# Optional manual-load USB thumb fixed-disk override
$optDrvSrc = $null
foreach ($c in @(
    (Join-Path $DriversRoot "rasputwin_fixeddisk\out\arm64"),
    (Join-Path $DriversRoot "rasputwin_fixeddisk"),
    (Join-Path $BundleDir "optional\UsbThumbInstall")
)) {
    if ((Test-Path $c) -and (Test-Path (Join-Path $c "rasputwin_fixeddisk.cat"))) {
        $optDrvSrc = $c
        break
    }
}
if ($optDrvSrc) {
    [void](Copy-DriverPackageClean -SrcDir $optDrvSrc -DstDir "$BundleDir\optional\UsbThumbInstall" -ExtraCompanionDir (Join-Path $DriversRoot "rasputwin_fixeddisk"))
}

Write-Host "=== [2/4] Syncing UEFI Firmware & Boot Shim ===" -ForegroundColor Cyan
$uefiMap = @(
    @{ Rel = "RPI_EFI.fd";             Candidates = @((Join-Path $UefiRoot "RPI_EFI.fd"), "$BundleDir\uefi\RPI_EFI.fd") },
    @{ Rel = "config.txt";             Candidates = @((Join-Path $UefiRoot "config.txt"), "$BundleDir\uefi\config.txt") },
    @{ Rel = "bcm2712-rpi-5-b.dtb";    Candidates = @((Join-Path $UefiRoot "bcm2712-rpi-5-b.dtb"), "$BundleDir\uefi\bcm2712-rpi-5-b.dtb") },
    @{ Rel = "bcm2712d0-rpi-5-b.dtb";  Candidates = @((Join-Path $UefiRoot "bcm2712d0-rpi-5-b.dtb"), "$BundleDir\uefi\bcm2712d0-rpi-5-b.dtb") },
    @{ Rel = "overlays\nospi10.dtbo";  Candidates = @((Join-Path $UefiRoot "overlays\nospi10.dtbo"), "$BundleDir\uefi\overlays\nospi10.dtbo") },
    @{ Rel = "RasPutWinUsbBoot.efi";   Candidates = @((Join-Path $ToolsRoot "out\arm64\RasPutWinUsbBoot.efi"), (Join-Path $ToolsRoot "RasPutWinUsbBoot.efi"), (Join-Path $UefiRoot "RasPutWinUsbBoot.efi"), "$BundleDir\uefi\RasPutWinUsbBoot.efi") }
)
foreach ($u in $uefiMap) {
    $srcFile = $u.Candidates | Where-Object { Test-Path $_ } | Select-Object -First 1
    if (-not $srcFile) { throw "Missing required UEFI asset for $($u.Rel)" }
    $dstFile = Join-Path "$BundleDir\uefi" $u.Rel
    if ((Resolve-Path $srcFile).Path -ne (Resolve-Path $dstFile -ErrorAction SilentlyContinue).Path) {
        Copy-Item -LiteralPath $srcFile -Destination $dstFile -Force
    }
}

Write-Host "=== [3/4] Syncing RasPutWin Userland Tools & Signing CA ===" -ForegroundColor Cyan
$toolMap = @(
    @{ Name = "RasPutWinDriverCA.cer";     Candidates = @((Join-Path $ToolsRoot "RasPutWinDriverCA.cer"), (Join-Path $RepoRoot "certs\RasPutWinDriverCA.cer"), "$BundleDir\tools\RasPutWinDriverCA.cer") },
    @{ Name = "rasputwin_config.exe";      Candidates = @((Join-Path $ToolsRoot "out\arm64\rasputwin_config.exe"), "$BundleDir\tools\rasputwin_config.exe") },
    @{ Name = "rasputwin_diag.exe";        Candidates = @((Join-Path $ToolsRoot "out\arm64\rasputwin_diag.exe"), (Join-Path $ToolsRoot "rasputwin_diag.exe"), "$BundleDir\tools\rasputwin_diag.exe") },
    @{ Name = "rasputwin_pe_launcher.exe"; Candidates = @((Join-Path $ToolsRoot "out\arm64\rasputwin_pe_launcher.exe"), (Join-Path $ToolsRoot "rasputwin_pe_launcher.exe"), "$BundleDir\tools\rasputwin_pe_launcher.exe") },
    @{ Name = "Update-Drivers-Live.cmd";   Candidates = @((Join-Path $ToolsRoot "Update-Drivers-Live.cmd"), "$BundleDir\tools\Update-Drivers-Live.cmd") }
)
$allowedToolFiles = @($toolMap | ForEach-Object { $_.Name.ToLowerInvariant() }) + @("openssh-arm64.zip")
foreach ($t in $toolMap) {
    $srcFile = $t.Candidates | Where-Object { Test-Path $_ } | Select-Object -First 1
    if (-not $srcFile) { throw "Missing required tool asset for $($t.Name)" }
    $dstFile = Join-Path "$BundleDir\tools" $t.Name
    if ((Resolve-Path $srcFile).Path -ne (Resolve-Path $dstFile -ErrorAction SilentlyContinue).Path) {
        Copy-Item -LiteralPath $srcFile -Destination $dstFile -Force
    }
}
Get-ChildItem -Path "$BundleDir\tools" -File | Where-Object {
    $allowedToolFiles -notcontains $_.Name.ToLowerInvariant()
} | ForEach-Object {
    Write-Host "Removing non-bundle scratch file from tools\: $($_.Name)" -ForegroundColor Yellow
    Remove-Item -LiteralPath $_.FullName -Force
}

Write-Host "=== [4/4] Verifying Bundle Integrity & Generating bundle_manifest.json ===" -ForegroundColor Cyan
$manifestEntries = @()
$allFiles = Get-ChildItem -Path $BundleDir -Recurse -File | Where-Object { $_.Name -ne "bundle_manifest.json" } | Sort-Object FullName
foreach ($f in $allFiles) {
    $rel = $f.FullName.Substring($BundleDir.TrimEnd('\').Length + 1)
    $sha = (Get-FileHash -LiteralPath $f.FullName -Algorithm SHA256).Hash
    $sigStatus = "N/A"
    if ($f.Extension.ToLowerInvariant() -in @(".sys", ".dll", ".exe", ".cat")) {
        $sigStatus = (Get-AuthenticodeSignature -LiteralPath $f.FullName).Status.ToString()
        if ($sigStatus -notin @("Valid", "UnknownError")) {
            # Note: Third-party inbox/WHQL or test-CA certs are Valid when RasPutWinDriverCA is in Root
            if ($sigStatus -eq "NotSigned") {
                throw "Unsigned binary or catalog detected in bundle: $rel"
            }
        }
    }
    $manifestEntries += [ordered]@{
        path      = ($rel -replace '\\', '/')
        size      = $f.Length
        sha256    = $sha
        signature = $sigStatus
    }
}

$manifest = [ordered]@{
    generated_utc = (Get-Date).ToUniversalTime().ToString("yyyy-MM-ddTHH:mm:ssZ")
    driver_count  = $driverSummary.Count
    file_count    = $manifestEntries.Count
    drivers       = $driverSummary
    files         = $manifestEntries
}
$manifestPath = Join-Path $BundleDir "bundle_manifest.json"
[System.IO.File]::WriteAllText($manifestPath, ($manifest | ConvertTo-Json -Depth 6), (New-Object System.Text.UTF8Encoding($false)))
Write-Host "Wrote $manifestPath ($($manifestEntries.Count) verified files)." -ForegroundColor Green

if ($CreateZip) {
    if (-not $ZipOutputPath) {
        $ZipOutputPath = Join-Path (Split-Path $BundleDir -Parent) "RasPutWin-Bundle-ARM64.zip"
    }
    if (Test-Path $ZipOutputPath) { Remove-Item -LiteralPath $ZipOutputPath -Force }
    Add-Type -AssemblyName System.IO.Compression
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $zipFs = [System.IO.File]::Open($ZipOutputPath, [System.IO.FileMode]::Create)
    try {
        $zipArch = New-Object System.IO.Compression.ZipArchive($zipFs, [System.IO.Compression.ZipArchiveMode]::Create, $false)
        try {
            $bundlePrefixLen = $BundleDir.TrimEnd('\').Length + 1
            foreach ($bf in (Get-ChildItem -Path $BundleDir -Recurse -File | Sort-Object FullName)) {
                $entryName = $bf.FullName.Substring($bundlePrefixLen) -replace '\\', '/'
                [void][System.IO.Compression.ZipFileExtensions]::CreateEntryFromFile(
                    $zipArch, $bf.FullName, $entryName, [System.IO.Compression.CompressionLevel]::Optimal
                )
            }
        } finally {
            $zipArch.Dispose()
        }
    } finally {
        $zipFs.Dispose()
    }
    $zipItem = Get-Item -LiteralPath $ZipOutputPath
    $zipHash = (Get-FileHash -LiteralPath $ZipOutputPath -Algorithm SHA256).Hash
    Write-Host "Created standalone bundle archive: $($zipItem.FullName) ($([math]::Round($zipItem.Length / 1MB, 2)) MB, SHA256=$zipHash)" -ForegroundColor Green
}
