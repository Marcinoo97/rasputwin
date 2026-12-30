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

. (Join-Path $PSScriptRoot "Resolve-BuildToolchain.ps1")
$tc       = Resolve-RasPutWinToolchain
$msvcRoot = $tc.MsvcRoot
$clExe    = $tc.ClExe
$linkExe  = $tc.LinkExe
$kitInc   = $tc.KitInc
$kitLib   = $tc.KitLib
$rcExe    = $tc.RcExe
$signTool = $tc.SignTool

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
    "/PDBALTPATH:%_PDB%", "/BREPRO", "/RELEASE",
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
        Invoke-QuietTool -FilePath $signTool -ToolArgs @("sign", "/q", "/sm", "/s", "My", "/sha1", $cert.Thumbprint, "/fd", "SHA256", $ExePath) -FailureContext "signtool sign rasputwin_config.exe"
    } else {
        Write-Warning "Signing requested but RasPutWin CA cert or signtool not found; leaving unsigned."
    }
}

Write-Host "SUCCESS: Built $ExePath ($((Get-Item $ExePath).Length) bytes)" -ForegroundColor Green

# Also build portable EEPROM / config.txt unit test runner (test_portable_core.exe)
$TestSrc = Join-Path $AppDir "tests\test_portable_core.cpp"
if (Test-Path $TestSrc) {
    $TestObj = Join-Path $ObjDir "tests_test_portable_core.cpp.obj"
    $TestExe = Join-Path $OutDir "test_portable_core.exe"
    & $clExe /nologo /c /std:c++17 /utf-8 /EHsc /MT /O2 /W4 /WX `
        "/I$msvcRoot\include" "/I$kitInc\ucrt" "/I$kitInc\um" "/I$kitInc\shared" `
        "/Fo$TestObj" $TestSrc
    if ($LASTEXITCODE -ne 0) { throw "cl.exe failed on test_portable_core.cpp (exit $LASTEXITCODE)" }
    & $linkExe /nologo /MACHINE:ARM64 /SUBSYSTEM:CONSOLE `
        "/LIBPATH:$msvcRoot\lib\arm64" "/LIBPATH:$kitLib\ucrt\arm64" "/LIBPATH:$kitLib\um\arm64" `
        "/OUT:$TestExe" `
        $TestObj `
        (Join-Path $ObjDir "core_cfg_eeprom_codec.cpp.obj") `
        (Join-Path $ObjDir "core_cfg_configtxt.cpp.obj") `
        kernel32.lib
    if ($LASTEXITCODE -ne 0) { throw "link.exe failed on test_portable_core.exe (exit $LASTEXITCODE)" }
    Write-Host "SUCCESS: Built $TestExe ($((Get-Item $TestExe).Length) bytes)" -ForegroundColor Green
}
