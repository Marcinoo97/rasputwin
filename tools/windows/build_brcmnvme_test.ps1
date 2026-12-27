param(
    [string]$RepoRoot = ""
)
$ErrorActionPreference = "Stop"

$RootDir = if ($RepoRoot) { $RepoRoot } else { (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path }
$SrcFile = Join-Path $RootDir "tools\windows\brcmnvme_test.c"
$IncDir  = Join-Path $RootDir "drivers\include"
$OutDir  = Join-Path $RootDir "tools\windows\out\arm64"
$OutExe  = Join-Path $OutDir "brcmnvme_test.exe"

New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

$msvcRoot = (Get-ChildItem "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC\*" | Sort-Object Name -Descending | Select-Object -First 1).FullName
$clExe    = "$msvcRoot\bin\Hostx64\arm64\cl.exe"
$linkExe  = "$msvcRoot\bin\Hostx64\arm64\link.exe"
$dumpbin  = "$msvcRoot\bin\Hostx64\arm64\dumpbin.exe"
$kitInc   = "C:\Program Files (x86)\Windows Kits\10\Include\10.0.26100.0"
$kitLib   = "C:\Program Files (x86)\Windows Kits\10\Lib\10.0.26100.0"

$objFile  = Join-Path $OutDir "brcmnvme_test.obj"
$pdbFile  = Join-Path $OutDir "brcmnvme_test.pdb"

Write-Host "=== [1/3] Compiling brcmnvme_test.c (ARM64, /W4 /WX /MT) ===" -ForegroundColor Cyan
$clArgs = @(
    "/nologo", "/c", "/Zi", "/W4", "/WX", "/O2", "/MT", "/utf-8",
    "/D_ARM64_", "/DARM64", "/D_WIN64", "/DWIN32_LEAN_AND_MEAN", "/D_CRT_SECURE_NO_WARNINGS",
    "/external:anglebrackets", "/external:W0",
    "/I`"$IncDir`"",
    "/external:I`"$msvcRoot\include`"",
    "/external:I`"$kitInc\um`"",
    "/external:I`"$kitInc\shared`"",
    "/external:I`"$kitInc\ucrt`"",
    "/Fo`"$objFile`"",
    "/Fd`"$pdbFile`"",
    "`"$SrcFile`""
)
& $clExe $clArgs
if ($LASTEXITCODE -ne 0) { throw "cl.exe failed ($LASTEXITCODE)" }

Write-Host "=== [2/3] Linking brcmnvme_test.exe (/MT static CRT) ===" -ForegroundColor Cyan
$linkArgs = @(
    "/NOLOGO", "/SUBSYSTEM:CONSOLE", "/MACHINE:ARM64", "/DEBUG",
    "/LIBPATH:`"$msvcRoot\lib\arm64`"",
    "/LIBPATH:`"$kitLib\um\arm64`"",
    "/LIBPATH:`"$kitLib\ucrt\arm64`"",
    "kernel32.lib", "advapi32.lib",
    "/OUT:`"$OutExe`"",
    "/PDB:`"$pdbFile`"",
    "`"$objFile`""
)
& $linkExe $linkArgs
if ($LASTEXITCODE -ne 0) { throw "link.exe failed ($LASTEXITCODE)" }

Write-Host "=== [3/3] Checking /MT static CRT dependencies (dumpbin /dependents) ===" -ForegroundColor Cyan
$dumpOut = & $dumpbin /NOLOGO /DEPENDENTS "$OutExe"
if ($LASTEXITCODE -ne 0) { throw "dumpbin /dependents failed ($LASTEXITCODE)" }
$dumpOut | ForEach-Object { Write-Host $_ }

$bad = @()
$inDeps = $false
foreach ($line in $dumpOut) {
    if ($line -match 'Image has the following dependencies:') { $inDeps = $true; continue }
    if ($inDeps) {
        $trim = $line.Trim()
        if ($trim -eq 'Summary') { break }
        if ($trim -match '^(vcruntime|ucrtbase|msvcp|api-ms-win-crt)') {
            $bad += $trim
        }
    }
}
if ($bad.Count -gt 0) {
    throw "Dynamic CRT dependency detected in brcmnvme_test.exe: [$($bad -join ', ')]"
}

Remove-Item $objFile -Force -ErrorAction SilentlyContinue
Get-Item $OutExe | Select-Object Name, Length, LastWriteTime | Format-Table -AutoSize
Write-Host "=== BUILD SUCCESS: brcmnvme_test.exe ===" -ForegroundColor Green
