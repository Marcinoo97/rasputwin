<#
.SYNOPSIS
    Resolves native ARM64 (preferred on windows-11-arm) or cross x64->ARM64
    MSVC, Windows SDK/WDK, LLVM Clang, Ninja, and Python toolchains across
    Visual Studio 2022/2026 (Enterprise, Professional, Community, BuildTools).

    SPDX-License-Identifier: BSD-2-Clause-Patent
#>
function Resolve-RasPutWinToolchain {
    [CmdletBinding()]
    param(
        [switch]$RequireWdk,
        [switch]$RequireSpectre,
        [switch]$RequireClang,
        [switch]$RequireNinja
    )

    $vsInstallDirs = New-Object System.Collections.Generic.List[string]
    $vsWhereCandidates = @(
        "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe",
        "$env:ProgramFiles\Microsoft Visual Studio\Installer\vswhere.exe"
    )
    foreach ($vw in $vsWhereCandidates) {
        if (Test-Path $vw) {
            $found = & $vw -products * -property installationPath 2>$null
            foreach ($p in @($found)) {
                if ($p -and (Test-Path $p) -and -not $vsInstallDirs.Contains($p)) {
                    $vsInstallDirs.Add($p)
                }
            }
        }
    }
    foreach ($base in @("$env:ProgramFiles\Microsoft Visual Studio", "${env:ProgramFiles(x86)}\Microsoft Visual Studio")) {
        if (Test-Path $base) {
            foreach ($verDir in @(Get-ChildItem $base -Directory -ErrorAction SilentlyContinue | Sort-Object Name -Descending)) {
                foreach ($edDir in @(Get-ChildItem $verDir.FullName -Directory -ErrorAction SilentlyContinue)) {
                    if ((Test-Path (Join-Path $edDir.FullName "VC\Tools\MSVC")) -and -not $vsInstallDirs.Contains($edDir.FullName)) {
                        $vsInstallDirs.Add($edDir.FullName)
                    }
                }
            }
        }
    }

    $msvcCandidates = New-Object System.Collections.Generic.List[string]
    foreach ($vsDir in $vsInstallDirs) {
        $vcMsvc = Join-Path $vsDir "VC\Tools\MSVC"
        if (Test-Path $vcMsvc) {
            foreach ($ver in @(Get-ChildItem $vcMsvc -Directory -ErrorAction SilentlyContinue | Sort-Object Name -Descending)) {
                $msvcCandidates.Add($ver.FullName)
            }
        }
    }

    $isArm64Host = ($env:PROCESSOR_ARCHITECTURE -eq "ARM64") -or ($env:PROCESSOR_ARCHITEW6432 -eq "ARM64")
    $hostSearchOrder = if ($isArm64Host) { @("Hostarm64", "Hostx64") } else { @("Hostx64", "Hostarm64") }

    $msvcRoot = $null
    $hostArch = $null
    foreach ($cand in $msvcCandidates) {
        if (-not (Test-Path (Join-Path $cand "lib\arm64"))) { continue }
        if ($RequireSpectre -and -not (Test-Path (Join-Path $cand "lib\spectre\arm64"))) { continue }
        foreach ($ha in $hostSearchOrder) {
            if (Test-Path (Join-Path $cand "bin\$ha\arm64\cl.exe")) {
                $msvcRoot = $cand
                $hostArch = $ha
                break
            }
        }
        if ($msvcRoot) { break }
    }
    if (-not $msvcRoot) {
        $specMsg = if ($RequireSpectre) { " (with ARM64 Spectre-mitigated libraries)" } else { "" }
        throw "MSVC ARM64 toolchain$specMsg not found. Searched: $($vsInstallDirs -join '; ')"
    }

    $clExe   = Join-Path $msvcRoot "bin\$hostArch\arm64\cl.exe"
    $linkExe = Join-Path $msvcRoot "bin\$hostArch\arm64\link.exe"
    $libExe  = Join-Path $msvcRoot "bin\$hostArch\arm64\lib.exe"
    $dumpBin = Join-Path $msvcRoot "bin\$hostArch\arm64\dumpbin.exe"
    if (-not (Test-Path $dumpBin)) {
        $altBin = if ($hostArch -eq "Hostarm64") { "arm64" } else { "x64" }
        $candDump = Join-Path $msvcRoot "bin\$hostArch\$altBin\dumpbin.exe"
        if (Test-Path $candDump) { $dumpBin = $candDump }
    }
    $espDll = Get-ChildItem (Join-Path $msvcRoot "bin\$hostArch\arm64") -Filter "*EspXEngine.dll" -Recurse -ErrorAction SilentlyContinue |
        Select-Object -First 1 -ExpandProperty FullName

    $kitRoots = @(
        "${env:ProgramFiles(x86)}\Windows Kits\10",
        "$env:ProgramFiles\Windows Kits\10"
    )
    $kitBase = $kitRoots | Where-Object { Test-Path (Join-Path $_ "Include") } | Select-Object -First 1
    if (-not $kitBase) { throw "Windows Kits\10\Include not found." }

    $kitVersions = @(Get-ChildItem (Join-Path $kitBase "Include") -Directory -ErrorAction SilentlyContinue |
        Where-Object { $_.Name -match '^10\.' } |
        Sort-Object {
            # Prefer 10.0.26100.0 when present for reproducible WDK 24H2/26H2 parity, else highest installed 10.0.*
            if ($_.Name -eq "10.0.26100.0") { "99.999999.9" } else { $_.Name }
        } -Descending)

    $kitVer = $null
    foreach ($kv in $kitVersions) {
        $hasUm = Test-Path (Join-Path $kv.FullName "um\Windows.h")
        $hasKm = Test-Path (Join-Path $kv.FullName "km\ntddk.h")
        if ($RequireWdk) {
            if ($hasKm -and (Test-Path (Join-Path $kitBase "Lib\$($kv.Name)\km\arm64\ntoskrnl.lib"))) {
                $kitVer = $kv.Name
                break
            }
        } elseif ($hasUm) {
            $kitVer = $kv.Name
            break
        }
    }
    if (-not $kitVer) {
        $reqType = if ($RequireWdk) { "WDK (km\ntddk.h + Lib\*\km\arm64)" } else { "Windows SDK (um\Windows.h)" }
        throw "$reqType not found under $kitBase"
    }

    $kitInc = Join-Path $kitBase "Include\$kitVer"
    $kitLib = Join-Path $kitBase "Lib\$kitVer"
    $wdfInc = Join-Path $kitBase "Include\wdf\kmdf\1.33"
    $wdfLib = Join-Path $kitBase "Lib\wdf\kmdf\arm64\1.33"

    $binArchOrder = if ($isArm64Host) { @("arm64", "x64", "x86") } else { @("x64", "arm64", "x86") }

    function Find-KitTool([string]$SubTree, [string]$ExeName) {
        foreach ($verTry in @($kitVer) + @($kitVersions | Select-Object -ExpandProperty Name)) {
            foreach ($a in $binArchOrder) {
                $p = Join-Path $kitBase "$SubTree\$verTry\$a\$ExeName"
                if (Test-Path $p) { return $p }
            }
        }
        foreach ($a in $binArchOrder) {
            $p = Join-Path $kitBase "$SubTree\$a\$ExeName"
            if (Test-Path $p) { return $p }
        }
        return ""
    }

    $signTool = Find-KitTool "bin" "signtool.exe"
    $fxcExe   = Find-KitTool "bin" "fxc.exe"
    $rcExe    = Find-KitTool "bin" "rc.exe"
    $inf2Cat  = Find-KitTool "bin" "Inf2Cat.exe"
    $infVerif = Find-KitTool "Tools" "infverif.exe"
    $symStore = Find-KitTool "Debuggers" "symstore.exe"

    # Resolve LLVM clang / clang++ (native ARM64 LLVM preferred on windows-11-arm)
    $clangExe   = ""
    $clangxxExe = ""
    $llvmBins = New-Object System.Collections.Generic.List[string]
    if (Test-Path "C:\Program Files\LLVM\bin\clang.exe") {
        $llvmBins.Add("C:\Program Files\LLVM\bin")
    }
    foreach ($vsDir in $vsInstallDirs) {
        foreach ($sub in @("VC\Tools\Llvm\ARM64\bin", "VC\Tools\Llvm\x64\bin", "VC\Tools\Llvm\bin")) {
            $lb = Join-Path $vsDir $sub
            if (Test-Path (Join-Path $lb "clang.exe")) { $llvmBins.Add($lb) }
        }
    }
    $cmdClang = Get-Command clang.exe -ErrorAction SilentlyContinue
    if ($cmdClang) {
        $llvmBins.Add((Split-Path $cmdClang.Source -Parent))
    }
    if ($llvmBins.Count -gt 0) {
        $clangExe   = Join-Path $llvmBins[0] "clang.exe"
        $clangxxExe = Join-Path $llvmBins[0] "clang++.exe"
    }
    if ($RequireClang -and (-not $clangExe -or -not (Test-Path $clangExe))) {
        throw "LLVM clang.exe / clang++.exe not found."
    }

    # Resolve ninja.exe
    $ninjaExe = ""
    $cmdNinja = Get-Command ninja.exe -ErrorAction SilentlyContinue
    if ($cmdNinja) {
        $ninjaExe = $cmdNinja.Source
    } else {
        foreach ($vsDir in $vsInstallDirs) {
            $vsNinja = Join-Path $vsDir "Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe"
            if (Test-Path $vsNinja) { $ninjaExe = $vsNinja; break }
        }
    }
    if ($RequireNinja -and (-not $ninjaExe -or -not (Test-Path $ninjaExe))) {
        throw "ninja.exe not found in PATH or Visual Studio CMake tools."
    }

    $cmdPy = Get-Command python.exe -ErrorAction SilentlyContinue
    if (-not $cmdPy) { $cmdPy = Get-Command python3.exe -ErrorAction SilentlyContinue }
    $pythonExe = if ($cmdPy) { $cmdPy.Source } else { "" }

    return [pscustomobject]@{
        IsArm64Host = $isArm64Host
        HostArch    = $hostArch
        MsvcRoot    = $msvcRoot
        ClExe       = $clExe
        LinkExe     = $linkExe
        LibExe      = $libExe
        DumpBin     = $dumpBin
        EspDll      = $espDll
        KitBase     = $kitBase
        KitVer      = $kitVer
        KitInc      = $kitInc
        KitLib      = $kitLib
        WdfInc      = $wdfInc
        WdfLib      = $wdfLib
        SignTool    = $signTool
        FxcExe      = $fxcExe
        RcExe       = $rcExe
        Inf2Cat     = $inf2Cat
        InfVerif    = $infVerif
        SymStore    = $symStore
        ClangExe    = $clangExe
        ClangxxExe  = $clangxxExe
        NinjaExe    = $ninjaExe
        PythonExe   = $pythonExe
    }
}

function Invoke-QuietTool {
    [CmdletBinding()]
    param(
        [Parameter(Mandatory = $true)][string]$FilePath,
        [string[]]$ToolArgs = @(),
        [string]$FailureContext = ""
    )
    $prevEap = $ErrorActionPreference
    $ErrorActionPreference = "Continue"
    try {
        $output = & $FilePath @ToolArgs 2>&1
        $rc = $LASTEXITCODE
    } finally {
        $ErrorActionPreference = $prevEap
    }
    if ($rc -ne 0) {
        foreach ($line in @($output)) {
            if ($null -ne $line) {
                Write-Host ($line.ToString()) -ForegroundColor Red
            }
        }
        $ctx = if ($FailureContext) { $FailureContext } else { [System.IO.Path]::GetFileName($FilePath) }
        throw "$ctx failed ($rc)"
    }
}

function Invoke-Inf2Cat {
    [CmdletBinding()]
    param(
        [Parameter(Mandatory = $true)][string]$Inf2CatExe,
        [Parameter(Mandatory = $true)][string]$DriverDir,
        [switch]$AllowVbFallback
    )
    $prevEap = $ErrorActionPreference
    $ErrorActionPreference = "Continue"
    try {
        $output = & $Inf2CatExe "/driver:$DriverDir" "/os:10_GE_ARM64" "/uselocaltime" 2>&1
        $rc = $LASTEXITCODE
        if ($rc -ne 0 -and $AllowVbFallback) {
            $output = & $Inf2CatExe "/driver:$DriverDir" "/os:10_VB_ARM64" "/uselocaltime" 2>&1
            $rc = $LASTEXITCODE
        }
    } finally {
        $ErrorActionPreference = $prevEap
    }
    if ($rc -ne 0) {
        foreach ($line in @($output)) {
            if ($null -ne $line) {
                Write-Host ($line.ToString()) -ForegroundColor Red
            }
        }
        throw "Inf2Cat failed on $DriverDir ($rc)"
    }
}

function Write-ArtifactSummary {
    [CmdletBinding()]
    param(
        [Parameter(Mandatory = $true)][string[]]$LiteralPaths
    )
    $items = @(Get-ChildItem -LiteralPath $LiteralPaths -File -ErrorAction SilentlyContinue | Sort-Object Name)
    if ($items.Count -gt 0) {
        $summary = ($items | ForEach-Object { "$($_.Name) ($($_.Length) B)" }) -join ", "
        Write-Host "  Artifacts: $summary" -ForegroundColor Gray
    }
}
