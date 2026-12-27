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
$clExe    = "$msvcRoot\bin\$hostArch\arm64\cl.exe"
$linkExe  = "$msvcRoot\bin\$hostArch\arm64\link.exe"
$dumpBin  = "$msvcRoot\bin\$hostArch\arm64\dumpbin.exe"
$kitBase  = "C:\Program Files (x86)\Windows Kits\10"
$kitVer   = (Get-ChildItem "$kitBase\Include" | Where-Object { $_.Name -match '^10\.' } | Sort-Object Name -Descending | Select-Object -First 1).Name
$kitInc   = "$kitBase\Include\$kitVer"
$kitLib   = "$kitBase\Lib\$kitVer"
$signTool = "$kitBase\bin\$kitVer\x64\signtool.exe"
if (-not (Test-Path $signTool)) { $signTool = "$kitBase\bin\$kitVer\arm64\signtool.exe" }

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
    }
)

$cert = Get-ChildItem Cert:\LocalMachine\My -ErrorAction SilentlyContinue |
    Where-Object { $_.Subject -eq "CN=RasPutWin Kernel Driver Signing CA, O=RasPutWin Project" } |
    Select-Object -First 1

foreach ($t in $targets) {
    if (-not (Test-Path $t.Src)) { continue }
    $obj = Join-Path $outDir "$($t.Name).obj"
    $pdb = Join-Path $outDir "$($t.Name).pdb"
    $exe = Join-Path $outDir "$($t.Name).exe"

    Write-Host "=== Compiling $($t.Name).exe (ARM64 /O2 /MT /W4 /WX) ===" -ForegroundColor Cyan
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
    if ($LASTEXITCODE -ne 0) { throw "cl.exe failed on $($t.Name) ($LASTEXITCODE)" }

    $linkArgs = @(
        "/nologo", "/MACHINE:ARM64", "/SUBSYSTEM:CONSOLE", "/DEBUG",
        "/DYNAMICBASE", "/HIGHENTROPYVA", "/NXCOMPAT",
        "/LIBPATH:$msvcRoot\lib\arm64",
        "/LIBPATH:$kitLib\um\arm64",
        "/LIBPATH:$kitLib\ucrt\arm64",
        "/OUT:$exe", "/PDB:$pdb", $obj
    ) + $t.Libs
    & $linkExe @linkArgs
    if ($LASTEXITCODE -ne 0) { throw "link.exe failed on $($t.Name) ($LASTEXITCODE)" }

    Remove-Item $obj -Force -ErrorAction SilentlyContinue

    $deps = & $dumpBin /NOLOGO /DEPENDENTS $exe
    $badCrt = $deps | Select-String -Pattern "vcruntime140|msvcp140|ucrtbase"
    if ($badCrt) {
        throw "Dynamic CRT import detected in $($t.Name).exe: $($badCrt -join ', ')"
    }

    if (($Sign -or $t.Sign) -and $cert -and (Test-Path $signTool)) {
        & $signTool sign /q /sm /s My /sha1 $cert.Thumbprint /fd SHA256 $exe
        if ($LASTEXITCODE -ne 0) { throw "signtool failed on $exe ($LASTEXITCODE)" }
    }

    Get-Item $exe | Select-Object Name, Length, LastWriteTime | Format-Table -AutoSize
}

Write-Host "=== BUILD SUCCESS: RasPutWin Diagnostic & fTPM Tools ===" -ForegroundColor Green
