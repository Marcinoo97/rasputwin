# RasPutWin Config - Native ARM64 Windows 11 Build Script
# Compiles tools/windows/rasputwin_config into a standalone zero-dependency ARM64 executable.
param(
    [string]$RepoRoot = "",
    [switch]$Sign
)

$ErrorActionPreference = "Stop"

if (-not $RepoRoot) {
    $RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
}

$AppDir  = Join-Path $RepoRoot "tools\windows\rasputwin_config"
$OutDir  = Join-Path $RepoRoot "tools\windows\out\arm64"
$ObjDir  = Join-Path $OutDir "obj"
$ExePath = Join-Path $OutDir "rasputwin_config.exe"

New-Item -ItemType Directory -Force -Path $OutDir, $ObjDir | Out-Null

# Locate VS 2022 Build Tools / Visual Studio MSVC ARM64 cross-compiler & Windows 11 SDK
$vsRoots = @(
    "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC",
    "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Tools\MSVC",
    "C:\Program Files\Microsoft Visual Studio\2022\Professional\VC\Tools\MSVC",
    "C:\Program Files\Microsoft Visual Studio\2022\Enterprise\VC\Tools\MSVC"
)
$msvcRoot = $null
foreach ($r in $vsRoots) {
    if (Test-Path $r) {
        $cand = Get-ChildItem $r | Sort-Object Name -Descending | Select-Object -First 1
        if ($cand) { $msvcRoot = $cand.FullName; break }
    }
}
if (-not $msvcRoot) { throw "Visual Studio 2022 MSVC ARM64 toolchain not found." }

$hostArch = if ($env:PROCESSOR_ARCHITECTURE -eq "ARM64") { "Hostarm64" } else { "Hostx64" }
$clExe   = "$msvcRoot\bin\$hostArch\arm64\cl.exe"
$linkExe = "$msvcRoot\bin\$hostArch\arm64\link.exe"

$kitBase = "C:\Program Files (x86)\Windows Kits\10"
$kitVer  = (Get-ChildItem "$kitBase\Include" | Where-Object { $_.Name -match '^10\.' } | Sort-Object Name -Descending | Select-Object -First 1).Name
$kitInc  = "$kitBase\Include\$kitVer"
$kitLib  = "$kitBase\Lib\$kitVer"
$rcExe   = "$kitBase\bin\$kitVer\x64\rc.exe"
if (-not (Test-Path $rcExe)) { $rcExe = "$kitBase\bin\$kitVer\arm64\rc.exe" }
$signTool = "$kitBase\bin\$kitVer\x64\signtool.exe"

Write-Host "=== [1/3] Compiling resources (app.rc) ===" -ForegroundColor Cyan
$resPath = Join-Path $ObjDir "app.res"
& $rcExe /nologo /i "$AppDir" /i "$kitInc\um" /i "$kitInc\shared" /fo "$resPath" (Join-Path $AppDir "app.rc")
if ($LASTEXITCODE -ne 0) { throw "rc.exe failed with exit code $LASTEXITCODE" }

$cppFiles = @(
    "core\cfg_eeprom_codec.cpp",
    "core\cfg_configtxt.cpp",
    "core\cfg_mbox.cpp",
    "core\cfg_uefi.cpp",
    "core\cfg_esp.cpp",
    "core\cfg_hw.cpp",
    "ui\ui_theme.cpp",
    "ui\page_system.cpp",
    "ui\page_boot.cpp",
    "ui\page_display.cpp",
    "ui\page_interfaces.cpp",
    "ui\main.cpp"
)

Write-Host "=== [2/3] Compiling RasPutWin Config (ARM64 C++17, /W4 /WX /MT) ===" -ForegroundColor Cyan
$objFiles = @()
foreach ($rel in $cppFiles) {
    $src = Join-Path $AppDir $rel
    $objName = ($rel -replace '[\\\/]', '_') + ".obj"
    $obj = Join-Path $ObjDir $objName
    $objFiles += $obj

    $clArgs = @(
        "/nologo", "/c", "/std:c++17", "/utf-8", "/EHsc", "/MT", "/O2", "/W4", "/WX", "/Zi",
        "/D_UNICODE", "/DUNICODE", "/DWIN32_LEAN_AND_MEAN", "/DNOMINMAX",
        "/D_WIN32_WINNT=0x0A00", "/DNTDDI_VERSION=0x0A000010",
        "/I$msvcRoot\include",
        "/I$kitInc\ucrt",
        "/I$kitInc\um",
        "/I$kitInc\shared",
        "/Fo$obj",
        "/Fd$ObjDir\rasputwin_config.pdb",
        $src
    )
    & $clExe @clArgs
    if ($LASTEXITCODE -ne 0) { throw "cl.exe failed on $rel (exit $LASTEXITCODE)" }
}

Write-Host "=== [3/3] Linking $ExePath (ARM64 Win32 GUI) ===" -ForegroundColor Cyan
$linkArgs = @(
    "/nologo", "/MACHINE:ARM64", "/SUBSYSTEM:WINDOWS", "/DEBUG",
    "/OPT:REF", "/OPT:ICF", "/DYNAMICBASE", "/NXCOMPAT", "/HIGHENTROPYVA",
    "/LIBPATH:$msvcRoot\lib\arm64",
    "/LIBPATH:$kitLib\ucrt\arm64",
    "/LIBPATH:$kitLib\um\arm64",
    "/OUT:$ExePath",
    $resPath
) + $objFiles + @(
    "kernel32.lib", "user32.lib", "gdi32.lib", "advapi32.lib",
    "shell32.lib", "comctl32.lib", "dwmapi.lib", "gdiplus.lib", "setupapi.lib", "bcrypt.lib"
)
& $linkExe @linkArgs
if ($LASTEXITCODE -ne 0) { throw "link.exe failed with exit code $LASTEXITCODE" }

if ($Sign) {
    $cert = Get-ChildItem Cert:\LocalMachine\My | Where-Object { $_.Subject -eq "CN=RasPutWin Kernel Driver Signing CA, O=RasPutWin Project" } | Select-Object -First 1
    if ($cert -and (Test-Path $signTool)) {
        & $signTool sign /v /sm /s My /sha1 $cert.Thumbprint /fd SHA256 $ExePath
        if ($LASTEXITCODE -ne 0) { throw "signtool.exe failed with exit code $LASTEXITCODE" }
    } else {
        Write-Warning "Signing requested but RasPutWin CA cert or signtool not found; leaving unsigned."
    }
}

Write-Host "SUCCESS: Built $ExePath ($((Get-Item $ExePath).Length) bytes)" -ForegroundColor Green
