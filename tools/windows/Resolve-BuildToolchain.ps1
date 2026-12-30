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

function ConvertTo-FourPartVersion {
    [CmdletBinding()]
    param([Parameter(Mandatory = $true)][string]$VersionString)

    $clean = ($VersionString.Trim() -split '[^0-9.]')[0]
    $parts = @($clean.Split('.', [System.StringSplitOptions]::RemoveEmptyEntries))
    if ($parts.Count -eq 0 -or $parts.Count -gt 4) {
        throw "Invalid version string '$VersionString' (expected 1..4 numeric parts)"
    }
    while ($parts.Count -lt 4) {
        $parts += "0"
    }
    $nums = @($parts | ForEach-Object { [int]$_ })
    $norm = "$($nums[0]).$($nums[1]).$($nums[2]).$($nums[3])"
    $hex  = ('0x{0:X2}{1:X2}{2:X2}{3:X2}UL' -f ($nums[0] -band 0xFF), ($nums[1] -band 0xFF), ($nums[2] -band 0xFF), ($nums[3] -band 0xFF))
    return [pscustomobject]@{
        Version  = $norm
        Major    = $nums[0]
        Minor    = $nums[1]
        Patch    = $nums[2]
        Build    = $nums[3]
        BuildHex = $hex
    }
}

function Get-RasPutWinInfMetadata {
    [CmdletBinding()]
    param([Parameter(Mandatory = $true)][string]$InfPath)

    if (-not (Test-Path -LiteralPath $InfPath)) {
        throw "INF file not found: $InfPath"
    }
    $txt = Get-Content -LiteralPath $InfPath -Raw -Encoding UTF8

    $mVer = [regex]::Match($txt, '(?im)^\s*DriverVer\s*=\s*([^,\r\n]+),\s*([^\s;\r\n]+)')
    if (-not $mVer.Success) {
        throw "Could not parse DriverVer in $InfPath"
    }
    $verDate = $mVer.Groups[1].Value.Trim()
    $verInfo = ConvertTo-FourPartVersion -VersionString $mVer.Groups[2].Value.Trim()

    $mCls = [regex]::Match($txt, '(?im)^\s*Class\s*=\s*([^\s;\r\n]+)')
    $infClass = if ($mCls.Success) { $mCls.Groups[1].Value.Trim() } else { "System" }

    $smap = @{}
    $mStr = [regex]::Match($txt, '(?is)\[Strings\](.*)$')
    if ($mStr.Success) {
        foreach ($m in [regex]::Matches($mStr.Groups[1].Value, '(?m)^\s*([A-Za-z0-9_.]+)\s*=\s*"([^"]*)"')) {
            $smap[$m.Groups[1].Value.ToLowerInvariant()] = $m.Groups[2].Value.Trim()
        }
    }

    $mPrv = [regex]::Match($txt, '(?im)^\s*Provider\s*=\s*([^\r\n;]+)')
    $provider = "RasPutWin Project"
    if ($mPrv.Success) {
        $rawPrv = $mPrv.Groups[1].Value.Trim()
        if ($rawPrv.StartsWith("%") -and $rawPrv.EndsWith("%") -and $rawPrv.Length -gt 2) {
            $tok = $rawPrv.Substring(1, $rawPrv.Length - 2).ToLowerInvariant()
            if ($smap.ContainsKey($tok)) { $provider = $smap[$tok] }
        } else {
            $provider = $rawPrv.Trim('"')
        }
    }

    $bodyNoMfg = [regex]::Replace($txt, '(?is)\[Manufacturer\].*?(?=\r?\n\[|\z)', '')
    $mDev = [regex]::Match($bodyNoMfg, '(?m)^\s*%([A-Za-z0-9_.]+)%\s*=\s*[A-Za-z0-9_.]+\s*,')
    $desc = ""
    if ($mDev.Success) {
        $devTok = $mDev.Groups[1].Value.ToLowerInvariant()
        if ($smap.ContainsKey($devTok)) { $desc = $smap[$devTok] }
    }
    if (-not $desc) {
        $desc = "RasPutWin ARM64 Driver ($([System.IO.Path]::GetFileNameWithoutExtension($InfPath)))"
    }

    return [pscustomobject]@{
        InfPath     = $InfPath
        Date        = $verDate
        Version     = $verInfo.Version
        Major       = $verInfo.Major
        Minor       = $verInfo.Minor
        Patch       = $verInfo.Patch
        Build       = $verInfo.Build
        BuildHex    = $verInfo.BuildHex
        Class       = $infClass
        Provider    = $provider
        Description = $desc
        Strings     = $smap
    }
}

function New-RasPutWinVersionResource {
    [CmdletBinding()]
    param(
        [Parameter(Mandatory = $true)]$Toolchain,
        [Parameter(Mandatory = $true)][string]$OutDir,
        [Parameter(Mandatory = $true)][string]$BinaryFileName,
        [string]$InfPath = "",
        [string]$SourceHeaderPath = "",
        [string]$VersionMacro = "",
        [string]$Version = "",
        [string]$FileDescription = "",
        [string]$CompanyName = "",
        [string]$ProductName = "RasPutWin - Windows 11 ARM64 for Raspberry Pi 5",
        [string]$LegalCopyright = "Copyright (c) 2026 RasPutWin Project (SPDX: BSD-2-Clause-Patent)",
        [switch]$IncludeExeManifest
    )

    if (-not $Toolchain.RcExe -or -not (Test-Path -LiteralPath $Toolchain.RcExe)) {
        throw "Windows SDK rc.exe not found in resolved toolchain."
    }

    $infMeta = $null
    if ($InfPath) {
        $infMeta = Get-RasPutWinInfMetadata -InfPath $InfPath
    }

    $rawVer = $Version
    if (-not $rawVer -and $infMeta) {
        $rawVer = $infMeta.Version
    }
    if (-not $rawVer -and $SourceHeaderPath -and $VersionMacro) {
        if (-not (Test-Path -LiteralPath $SourceHeaderPath)) {
            throw "Source file for version macro '$VersionMacro' not found: $SourceHeaderPath"
        }
        $srcTxt = Get-Content -LiteralPath $SourceHeaderPath -Raw -Encoding UTF8
        $mMac = [regex]::Match($srcTxt, "(?m)^\s*#\s*define\s+$([regex]::Escape($VersionMacro))\s+`"([^`"]+)`"")
        if (-not $mMac.Success) {
            throw "Could not find '#define $VersionMacro `"...`"' in $SourceHeaderPath"
        }
        $rawVer = $mMac.Groups[1].Value.Trim()
    }
    if (-not $rawVer) {
        throw "No version source provided for $BinaryFileName"
    }

    $vInfo = ConvertTo-FourPartVersion -VersionString $rawVer
    $desc  = if ($FileDescription) { $FileDescription } elseif ($infMeta) { $infMeta.Description } else { $BinaryFileName }
    $comp  = if ($CompanyName) { $CompanyName } elseif ($infMeta) { $infMeta.Provider } else { "RasPutWin Project" }

    $ext = [System.IO.Path]::GetExtension($BinaryFileName).ToLowerInvariant()
    $fileType = "VFT_UNKNOWN"
    $fileSubType = "0x0L"
    switch ($ext) {
        ".sys" {
            $fileType = "VFT_DRV"
            $cls = if ($infMeta) { $infMeta.Class.ToLowerInvariant() } else { "" }
            switch ($cls) {
                "display" { $fileSubType = "VFT2_DRV_DISPLAY" }
                "net"     { $fileSubType = "VFT2_DRV_NETWORK" }
                "media"   { $fileSubType = "VFT2_DRV_SOUND" }
                default   { $fileSubType = "VFT2_DRV_SYSTEM" }
            }
        }
        ".dll" { $fileType = "VFT_DLL"; $fileSubType = "0x0L" }
        ".exe" { $fileType = "VFT_APP"; $fileSubType = "0x0L" }
    }

    function Escape-RcString([string]$s) {
        return ($s -replace '\\', '\\' -replace '"', '\"')
    }

    $stem = [System.IO.Path]::GetFileNameWithoutExtension($BinaryFileName)
    $rcPath = Join-Path $OutDir "_rpw_ver_$stem.rc"
    $resPath = Join-Path $OutDir "_rpw_ver_$stem.res"
    $manifestPath = Join-Path $OutDir "_rpw_ver_$stem.manifest"

    $manifestLine = ""
    if ($IncludeExeManifest -and $ext -eq ".exe") {
        $manifestXml = @"
<?xml version="1.0" encoding="UTF-8" standalone="yes"?>
<assembly xmlns="urn:schemas-microsoft-com:asm.v1" manifestVersion="1.0">
  <assemblyIdentity version="$($vInfo.Version)" processorArchitecture="arm64" name="RasPutWin.$stem" type="win32"/>
  <description>$([System.Security.SecurityElement]::Escape($desc))</description>
  <trustInfo xmlns="urn:schemas-microsoft-com:asm.v3">
    <security>
      <requestedPrivileges>
        <requestedExecutionLevel level="asInvoker" uiAccess="false"/>
      </requestedPrivileges>
    </security>
  </trustInfo>
  <application xmlns="urn:schemas-microsoft-com:asm.v3">
    <windowsSettings>
      <dpiAware xmlns="http://schemas.microsoft.com/SMI/2005/WindowsSettings">true/pm</dpiAware>
      <dpiAwareness xmlns="http://schemas.microsoft.com/SMI/2016/WindowsSettings">PerMonitorV2</dpiAwareness>
    </windowsSettings>
  </application>
  <compatibility xmlns="urn:schemas-microsoft-com:compatibility.v1">
    <application>
      <supportedOS Id="{8e0f7a12-bfb3-4fe8-b9a5-48fd50a15a9a}"/>
    </application>
  </compatibility>
</assembly>
"@
        [System.IO.File]::WriteAllText($manifestPath, $manifestXml, [System.Text.UTF8Encoding]::new($false))
        $manifestLine = "1 24 `"$(Escape-RcString $manifestPath)`""
    }

    $rcContent = @"
#include <winver.h>

$manifestLine

VS_VERSION_INFO VERSIONINFO
 FILEVERSION    $($vInfo.Major),$($vInfo.Minor),$($vInfo.Patch),$($vInfo.Build)
 PRODUCTVERSION $($vInfo.Major),$($vInfo.Minor),$($vInfo.Patch),$($vInfo.Build)
 FILEFLAGSMASK  VS_FFI_FILEFLAGSMASK
 FILEFLAGS      0x0L
 FILEOS         VOS_NT_WINDOWS32
 FILETYPE       $fileType
 FILESUBTYPE    $fileSubType
BEGIN
    BLOCK "StringFileInfo"
    BEGIN
        BLOCK "040904B0"
        BEGIN
            VALUE "CompanyName",      "$(Escape-RcString $comp)"
            VALUE "FileDescription",  "$(Escape-RcString $desc)"
            VALUE "FileVersion",      "$(Escape-RcString $vInfo.Version)"
            VALUE "InternalName",     "$(Escape-RcString $BinaryFileName)"
            VALUE "LegalCopyright",   "$(Escape-RcString $LegalCopyright)"
            VALUE "OriginalFilename", "$(Escape-RcString $BinaryFileName)"
            VALUE "ProductName",      "$(Escape-RcString $ProductName)"
            VALUE "ProductVersion",   "$(Escape-RcString $vInfo.Version)"
        END
    END
    BLOCK "VarFileInfo"
    BEGIN
        VALUE "Translation", 0x0409, 1200
    END
END
"@

    [System.IO.File]::WriteAllText($rcPath, $rcContent, [System.Text.UTF8Encoding]::new($false))
    try {
        Invoke-QuietTool -FilePath $Toolchain.RcExe -ToolArgs @(
            "/nologo", "/c65001",
            "/i", "$($Toolchain.KitInc)\um",
            "/i", "$($Toolchain.KitInc)\shared",
            "/fo", $resPath,
            $rcPath
        ) -FailureContext "rc.exe $BinaryFileName"
    } finally {
        Remove-Item -LiteralPath $rcPath, $manifestPath -Force -ErrorAction SilentlyContinue
    }

    return $resPath
}
