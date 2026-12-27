param(
    [string]$RepoRoot = ""
)
$ErrorActionPreference = "Stop"

if (-not $RepoRoot) {
    $RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
}

$msvcRoot = (Get-ChildItem "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC\*" | Sort-Object Name -Descending | Select-Object -First 1).FullName
$clExe    = "$msvcRoot\bin\Hostx64\arm64\cl.exe"
$linkExe  = "$msvcRoot\bin\Hostx64\arm64\link.exe"
$dumpBin  = "$msvcRoot\bin\Hostx64\x64\dumpbin.exe"
if (-not (Test-Path $dumpBin)) {
    $dumpBin = "$msvcRoot\bin\Hostx64\arm64\dumpbin.exe"
}
$kitInc   = "C:\Program Files (x86)\Windows Kits\10\Include\10.0.26100.0"
$kitLib   = "C:\Program Files (x86)\Windows Kits\10\Lib\10.0.26100.0"

$srcFile  = Join-Path $RepoRoot "tools\windows\test_vc7_audio.c"
$outDir   = Join-Path $RepoRoot "tools\windows\out\arm64"
$objFile  = Join-Path $outDir "test_vc7_audio.obj"
$exeFile  = Join-Path $outDir "test_vc7_audio.exe"
$pdbFile  = Join-Path $outDir "test_vc7_audio.pdb"

New-Item -ItemType Directory -Force -Path $outDir | Out-Null
Remove-Item -Path $objFile, $exeFile, $pdbFile -Force -ErrorAction SilentlyContinue

Write-Host "=== [1/3] Compiling test_vc7_audio.c (ARM64 /O2 /MT /W4 /WX) ===" -ForegroundColor Cyan
& $clExe /nologo /c /TC /Zi /O2 /MT /W4 /WX /wd4201 /utf-8 `
    /D_ARM64_ /DARM64 /D_WIN64 /DUNICODE /D_UNICODE `
    /external:anglebrackets /external:W0 `
    "/I$(Join-Path $RepoRoot 'drivers\include')" `
    "/I$(Join-Path $RepoRoot 'drivers\vc7aud')" `
    "/I$(Join-Path $RepoRoot 'drivers\vc7km')" `
    "/external:I$msvcRoot\include" `
    "/external:I$kitInc\um" `
    "/external:I$kitInc\shared" `
    "/external:I$kitInc\ucrt" `
    "/Fo$objFile" `
    "/Fd$pdbFile" `
    "$srcFile"
if ($LASTEXITCODE -ne 0) {
    throw "cl.exe failed on test_vc7_audio.c ($LASTEXITCODE)"
}

Write-Host "=== [2/3] Linking test_vc7_audio.exe (Static /MT CRT) ===" -ForegroundColor Cyan
& $linkExe /nologo /MACHINE:ARM64 /SUBSYSTEM:CONSOLE /DEBUG `
    /NODEFAULTLIB:msvcrt /NODEFAULTLIB:msvcprt /NODEFAULTLIB:vcruntime /NODEFAULTLIB:ucrt `
    "/LIBPATH:$msvcRoot\lib\arm64" `
    "/LIBPATH:$kitLib\um\arm64" `
    "/LIBPATH:$kitLib\ucrt\arm64" `
    "/OUT:$exeFile" `
    "/PDB:$pdbFile" `
    "$objFile" `
    libcmt.lib libcpmt.lib libvcruntime.lib libucrt.lib `
    kernel32.lib ole32.lib avrt.lib user32.lib gdi32.lib advapi32.lib
if ($LASTEXITCODE -ne 0) {
    throw "link.exe failed on test_vc7_audio.exe ($LASTEXITCODE)"
}

Remove-Item -Path $objFile -Force -ErrorAction SilentlyContinue

Write-Host "=== [3/3] Auditing DLL Imports (dumpbin /dependents Allowlist) ===" -ForegroundColor Cyan
$depOut = & $dumpBin /NOLOGO /DEPENDENTS $exeFile
$depOut | Write-Host

$dlls = @($depOut | ForEach-Object {
    if ($_ -match '^\s+(\S+\.(?:dll|sys|exe))\s*$') { $Matches[1].ToLowerInvariant() }
})

$allowed = @(
    "kernel32.dll",
    "ole32.dll",
    "avrt.dll",
    "user32.dll",
    "gdi32.dll",
    "advapi32.dll"
)

foreach ($d in $dlls) {
    if ($d -match 'msvcp|vcruntime|ucrtbase') {
        throw "FATAL: Dynamic CRT dependency detected in test_vc7_audio.exe: $d"
    }
    if ($d -notin $allowed) {
        throw "FATAL: Forbidden DLL import in test_vc7_audio.exe: $d (allowed: $($allowed -join ', '))"
    }
}

Get-Item $exeFile | Select-Object Name, Length, LastWriteTime | Format-Table -AutoSize
$hash = (Get-FileHash -Path $exeFile -Algorithm SHA256).Hash
Write-Host "SHA256(test_vc7_audio.exe) = $hash" -ForegroundColor DarkGray
Write-Host "=== BUILD SUCCESS: test_vc7_audio.exe (ARM64 /O2 /MT /W4 /WX clean) ===" -ForegroundColor Green
