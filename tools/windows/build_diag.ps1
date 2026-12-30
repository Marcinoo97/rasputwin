<#
.SYNOPSIS
    Compiles RasPutWin ARM64 hardware diagnostic & EL3 fTPM verification tools:
      - rasputwin_diag.exe
      - test_rasputwin_drivers.exe
      - test_ftpm_deep.exe
      - test_ftpm_windows_ops.exe
#>
param(
    [string]$RepoRoot = "",
    [switch]$Sign
)
$ErrorActionPreference = "Stop"

if (-not $RepoRoot) {
    $RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
}

. (Join-Path $PSScriptRoot "Resolve-BuildToolchain.ps1")
$tc       = Resolve-RasPutWinToolchain
$msvcRoot = $tc.MsvcRoot
$clExe    = $tc.ClExe
$linkExe  = $tc.LinkExe
$dumpBin  = $tc.DumpBin
$kitInc   = $tc.KitInc
$kitLib   = $tc.KitLib
$signTool = $tc.SignTool

$outDir = Join-Path $RepoRoot "tools\windows\out\arm64"
New-Item -ItemType Directory -Force -Path $outDir | Out-Null

$targets = @(
    @{
        Name = "rasputwin_diag"
        Src  = Join-Path $RepoRoot "tools\windows\rasputwin_diag.c"
        Libs = @("kernel32.lib", "advapi32.lib", "cfgmgr32.lib", "gdi32.lib")
        Sign = $true
    },
    @{
        Name = "test_rasputwin_drivers"
        Src  = Join-Path $RepoRoot "tools\windows\test_rasputwin_drivers.c"
        Libs = @("kernel32.lib", "advapi32.lib", "setupapi.lib", "user32.lib")
        Sign = $false
    },
    @{
        Name = "test_ftpm_deep"
        Src  = Join-Path $RepoRoot "tools\windows\test_ftpm_deep.c"
        Libs = @("kernel32.lib", "advapi32.lib", "bcrypt.lib", "ncrypt.lib", "tbs.lib")
        Sign = $false
    },
    @{
        Name = "test_ftpm_windows_ops"
        Src  = Join-Path $RepoRoot "tools\windows\test_ftpm_windows_ops.c"
        Libs = @("kernel32.lib", "advapi32.lib", "bcrypt.lib", "ncrypt.lib", "tbs.lib")
        Sign = $false
    },
    @{
        Name       = "test_rasputwin_hil"
        Src        = Join-Path $RepoRoot "tools\windows\test_rasputwin_hil.c"
        Libs       = @("kernel32.lib", "advapi32.lib", "cfgmgr32.lib", "setupapi.lib", "windowsapp.lib")
        Cpp20WinRt = $true
        Sign       = $false
    }
)

$cert = Get-ChildItem Cert:\LocalMachine\My -ErrorAction SilentlyContinue |
    Where-Object { $_.Subject -eq "CN=RasPutWin Kernel Driver Signing CA, O=RasPutWin Project" } |
    Select-Object -First 1

$diagVerMeta = Get-Content -LiteralPath (Join-Path $RepoRoot "tools\windows\rasputwin_diag.c") -Raw -Encoding UTF8
$diagVerMatch = [regex]::Match($diagVerMeta, '(?m)^\s*#\s*define\s+RASPUTWIN_DIAG_VERSION\s+"([^"]+)"')
if (-not $diagVerMatch.Success) { throw "Could not parse RASPUTWIN_DIAG_VERSION in rasputwin_diag.c" }
$diagVerStr = $diagVerMatch.Groups[1].Value.Trim()

foreach ($t in $targets) {
    if (-not (Test-Path $t.Src)) { continue }
    if ($t.Cpp20WinRt -and -not (Test-Path "$kitInc\cppwinrt\winrt\Windows.Foundation.h")) {
        Write-Warning "Skipping $($t.Name).exe (C++/WinRT headers not found at $kitInc\cppwinrt)"
        continue
    }
    $obj = Join-Path $outDir "$($t.Name).obj"
    $pdb = Join-Path $outDir "$($t.Name).pdb"
    $exe = Join-Path $outDir "$($t.Name).exe"
    $desc = if ($t.Name -eq "rasputwin_diag") {
        "RasPutWin Live Silicon Hardware, Driver & EL3 fTPM 2.0 Verification CLI"
    } else {
        "RasPutWin Hardware & Firmware Verification Suite ($($t.Name))"
    }
    $verRes = New-RasPutWinVersionResource -Toolchain $tc -OutDir $outDir -BinaryFileName "$($t.Name).exe" `
        -Version $diagVerStr -FileDescription $desc -IncludeExeManifest

    Write-Host "=== Compiling $($t.Name).exe (ARM64 /O2 /MT /W4 /WX) ===" -ForegroundColor Cyan
    if ($t.Cpp20WinRt) {
        & $clExe /nologo /c /TP /std:c++20 /EHsc /bigobj /Zi /O2 /MT /W4 /WX /wd4201 /wd4996 /utf-8 `
            /D_ARM64_ /DARM64 /D_WIN64 /D_UNICODE /DUNICODE /D_CRT_SECURE_NO_WARNINGS `
            /external:anglebrackets /external:W0 `
            "/I$(Join-Path $RepoRoot 'drivers\include')" `
            "/external:I$msvcRoot\include" `
            "/external:I$kitInc\cppwinrt" `
            "/external:I$kitInc\um" `
            "/external:I$kitInc\shared" `
            "/external:I$kitInc\ucrt" `
            "/Fo$obj" "/Fd$pdb" $t.Src
    } else {
        & $clExe /nologo /c /TC /Zi /O2 /MT /W4 /WX /wd4201 /wd4996 /utf-8 `
            /D_ARM64_ /DARM64 /D_WIN64 /D_CRT_SECURE_NO_WARNINGS `
            /external:anglebrackets /external:W0 `
            "/I$(Join-Path $RepoRoot 'drivers\include')" `
            "/I$(Join-Path $RepoRoot 'drivers\vc7km')" `
            "/I$(Join-Path $RepoRoot 'drivers\vc7aud')" `
            "/external:I$msvcRoot\include" `
            "/external:I$kitInc\um" `
            "/external:I$kitInc\shared" `
            "/external:I$kitInc\ucrt" `
            "/Fo$obj" "/Fd$pdb" $t.Src
    }
    if ($LASTEXITCODE -ne 0) {
        Remove-Item -LiteralPath $verRes -Force -ErrorAction SilentlyContinue
        throw "cl.exe failed on $($t.Name) ($LASTEXITCODE)"
    }

    $linkArgs = @(
        "/nologo", "/MACHINE:ARM64", "/SUBSYSTEM:CONSOLE", "/DEBUG",
        "/PDBALTPATH:%_PDB%", "/BREPRO", "/RELEASE",
        "/DYNAMICBASE", "/HIGHENTROPYVA", "/NXCOMPAT",
        "/LIBPATH:$msvcRoot\lib\arm64",
        "/LIBPATH:$kitLib\um\arm64",
        "/LIBPATH:$kitLib\ucrt\arm64",
        "/OUT:$exe", "/PDB:$pdb", $verRes, $obj
    ) + $t.Libs
    try {
        & $linkExe @linkArgs
        if ($LASTEXITCODE -ne 0) { throw "link.exe failed on $($t.Name) ($LASTEXITCODE)" }
    } finally {
        Remove-Item -LiteralPath $verRes -Force -ErrorAction SilentlyContinue
    }

    Remove-Item $obj -Force -ErrorAction SilentlyContinue

    $deps = & $dumpBin /NOLOGO /DEPENDENTS $exe
    $badCrt = $deps | Select-String -Pattern "vcruntime140|msvcp140|ucrtbase"
    if ($badCrt) {
        throw "Dynamic CRT import detected in $($t.Name).exe: $($badCrt -join ', ')"
    }

    if (($Sign -or $t.Sign) -and $cert -and (Test-Path $signTool)) {
        Invoke-QuietTool -FilePath $signTool -ToolArgs @("sign", "/q", "/sm", "/s", "My", "/sha1", $cert.Thumbprint, "/fd", "SHA256", $exe) -FailureContext "signtool sign $($t.Name).exe"
    }

    Write-ArtifactSummary -LiteralPaths @($exe)
}

Write-Host "=== BUILD SUCCESS: RasPutWin Diagnostic & fTPM Tools ===" -ForegroundColor Green
