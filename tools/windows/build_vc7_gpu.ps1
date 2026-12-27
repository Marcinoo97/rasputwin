param(
    [string]$DriverName = "vc7km",
    [switch]$Analyze,
    [string]$RepoRoot = "",
    [string]$SymStoreDir = ""
)
$ErrorActionPreference = "Stop"

if (-not $RepoRoot) {
    $RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
}
if (-not $SymStoreDir) {
    $SymStoreDir = Join-Path $RepoRoot "SymStore"
}

$RootDir = Join-Path $RepoRoot "drivers"
$SrcDir  = Join-Path $RootDir $DriverName
$IncDir  = Join-Path $RootDir "include"
$OutDir  = Join-Path $SrcDir "out\arm64"

if (Test-Path $OutDir) { Remove-Item $OutDir -Recurse -Force }
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

$cert = Get-ChildItem Cert:\LocalMachine\My | Where-Object { $_.Subject -eq "CN=RasPutWin Kernel Driver Signing CA, O=RasPutWin Project" } | Select-Object -First 1
if (-not $cert) { throw "RasPutWin Kernel Driver Signing CA not found in LocalMachine\My" }

$msvcRoot  = (Get-ChildItem "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC\*" | Sort-Object Name -Descending | Select-Object -First 1).FullName
$clExe     = "$msvcRoot\bin\Hostx64\arm64\cl.exe"
$linkExe   = "$msvcRoot\bin\Hostx64\arm64\link.exe"
$kitInc    = "C:\Program Files (x86)\Windows Kits\10\Include\10.0.26100.0"
$kitLib    = "C:\Program Files (x86)\Windows Kits\10\Lib\10.0.26100.0"
$inf2Cat   = "C:\Program Files (x86)\Windows Kits\10\bin\10.0.26100.0\x86\Inf2Cat.exe"
$infVerif  = "C:\Program Files (x86)\Windows Kits\10\Tools\10.0.26100.0\x64\infverif.exe"
$signTool  = "C:\Program Files (x86)\Windows Kits\10\bin\10.0.26100.0\x64\signtool.exe"
$symStore  = "C:\Program Files (x86)\Windows Kits\10\Debuggers\x64\symstore.exe"
$espDll    = Get-ChildItem "$msvcRoot\bin\Hostx64\arm64" -Filter "*EspXEngine.dll" -Recurse -ErrorAction SilentlyContinue | Select-Object -First 1 -ExpandProperty FullName

$cFiles = Get-ChildItem -Path $SrcDir -File | Where-Object { $_.Extension -in @(".c", ".cpp") } | Select-Object -ExpandProperty FullName
if (-not $cFiles) { throw "No .c/.cpp files found in $SrcDir" }

Write-Host "=== [1/4] Compiling $DriverName (ARM64 WDDM, /W4 /WX) ===" -ForegroundColor Cyan
$objFiles = @()
foreach ($cf in $cFiles) {
    $base = [System.IO.Path]::GetFileNameWithoutExtension($cf)
    $obj  = Join-Path $OutDir "$base.obj"
    $objFiles += "`"$obj`""
    $clArgs = @(
        "/nologo", "/c", "/Zi", "/W4", "/WX", "/wd4201", "/wd4214", "/wd4324", "/Qspectre",
        "/O2", "/Oi", "/Gy", "/GF", "/Gs4096", "/kernel", "/Zl", "/utf-8",
        "/D_ARM64_", "/DARM64", "/D_WIN64", "/D_UNICODE", "/DUNICODE", "/DRASPUTWIN_PURE_WDM",
        "/DNTDDI_VERSION=0x0A000010",
        "/DDXGKDDI_INTERFACE_VERSION=0xC004",
        "/external:anglebrackets",
        "/external:W0",
        "/I`"$SrcDir`"",
        "/I`"$IncDir`"",
        "/external:I`"$msvcRoot\include`"",
        "/external:I`"$kitInc\km`"",
        "/external:I`"$kitInc\shared`"",
        "/external:I`"$kitInc\ucrt`"",
        "/external:I`"$kitInc\km\crt`""
    )
    if ($Analyze) {
        $clArgs += @("/analyze", "/analyze:external-")
        if ($espDll) { $clArgs += "/analyze:plugin`"$espDll`"" }
    }
    if ([System.IO.Path]::GetExtension($cf) -ieq ".cpp") {
        $clArgs += @("/TP", "/EHs-c-", "/GR-", "/Zc:sizedDealloc-")
    }
    $clArgs += @(
        "/Fo`"$obj`"",
        "/Fd`"$OutDir\$DriverName.pdb`"",
        "`"$cf`""
    )
    & $clExe $clArgs
    if ($LASTEXITCODE -ne 0) { throw "cl.exe failed on $cf ($LASTEXITCODE)" }
}

Write-Host "=== [2/4] Linking $DriverName.sys (displib.lib + ntoskrnl.lib) ===" -ForegroundColor Cyan
$linkArgs = @(
    "/NOLOGO", "/DRIVER", "/NODEFAULTLIB", "/SUBSYSTEM:NATIVE,10.00",
    "/MACHINE:ARM64", "/DEBUG", "/INTEGRITYCHECK",
    "/ENTRY:GsDriverEntry",
    "/MERGE:_TEXT=.text;_PAGE=PAGE",
    "/LIBPATH:`"$kitLib\km\arm64`"",
    "/LIBPATH:`"$msvcRoot\lib\spectre\arm64`"",
    "/LIBPATH:`"$msvcRoot\lib\arm64`"",
    "displib.lib", "ntoskrnl.lib", "hal.lib", "wdmsec.lib", "BufferOverflowFastFailK.lib", "libcntpr.lib",
    "/OUT:`"$OutDir\$DriverName.sys`"",
    "/PDB:`"$OutDir\$DriverName.pdb`""
) + $objFiles
& $linkExe $linkArgs
if ($LASTEXITCODE -ne 0) { throw "link.exe failed ($LASTEXITCODE)" }

Copy-Item -Path (Join-Path $SrcDir "$DriverName.inf") -Destination (Join-Path $OutDir "$DriverName.inf") -Force

$umdDllOut = $null
$umdPdbOut = $null
if ($DriverName -ieq "vc7km") {
    $umdSrcDir = Join-Path $RepoRoot "umd\vc7umd11\out\arm64"
    $umdDllSrc = Join-Path $umdSrcDir "vc7umd11.dll"
    $umdPdbSrc = Join-Path $umdSrcDir "vc7umd11.pdb"
    if (-not (Test-Path $umdDllSrc)) {
        Write-Host "=== Prebuilt vc7umd11.dll not found; invoking build_vc7umd11.ps1 ===" -ForegroundColor Cyan
        & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot "build_vc7umd11.ps1") -RepoRoot $RepoRoot -SymStoreDir $SymStoreDir
        if ($LASTEXITCODE -ne 0) { throw "build_vc7umd11.ps1 failed ($LASTEXITCODE)" }
    }
    if (-not (Test-Path $umdDllSrc)) { throw "vc7umd11.dll still missing at $umdDllSrc" }
    $umdDllOut = Join-Path $OutDir "vc7umd11.dll"
    Copy-Item -Path $umdDllSrc -Destination $umdDllOut -Force
    if (Test-Path $umdPdbSrc) {
        $umdPdbOut = Join-Path $OutDir "vc7umd11.pdb"
        Copy-Item -Path $umdPdbSrc -Destination $umdPdbOut -Force
    }
}

Write-Host "=== [3/4] Running InfVerif & Inf2Cat ===" -ForegroundColor Cyan
if (Test-Path $infVerif) {
    & $infVerif /v (Join-Path $OutDir "$DriverName.inf")
    if ($LASTEXITCODE -ne 0) { throw "InfVerif failed ($LASTEXITCODE)" }
}
& $inf2Cat "/driver:$OutDir" "/os:10_GE_ARM64" /uselocaltime
if ($LASTEXITCODE -ne 0) { throw "Inf2Cat failed ($LASTEXITCODE)" }

Write-Host "=== [4/4] Signing & Archiving Symbols ===" -ForegroundColor Cyan
$signFiles = @("$OutDir\$DriverName.sys")
if ($umdDllOut) { $signFiles += $umdDllOut }
$signFiles += "$OutDir\$DriverName.cat"
& $signTool sign /q /sm /s My /sha1 $($cert.Thumbprint) /fd SHA256 @signFiles
if ($LASTEXITCODE -ne 0) { throw "signtool failed ($LASTEXITCODE)" }

Remove-Item "$OutDir\*.obj" -Force -ErrorAction SilentlyContinue
Remove-Item "$OutDir\*.nativecodeanalysis.xml" -Force -ErrorAction SilentlyContinue
if ($SymStoreDir -and (Test-Path $symStore)) {
    New-Item -ItemType Directory -Force -Path $SymStoreDir | Out-Null
    & $symStore add /f "$OutDir\$DriverName.sys" /s $SymStoreDir /t "RasPutWin" /c "$DriverName" | Out-Null
    & $symStore add /f "$OutDir\$DriverName.pdb" /s $SymStoreDir /t "RasPutWin" /c "$DriverName" | Out-Null
    if ($umdDllOut) {
        & $symStore add /f $umdDllOut /s $SymStoreDir /t "RasPutWin" /c "vc7umd11" | Out-Null
    }
    if ($umdPdbOut) {
        & $symStore add /f $umdPdbOut /s $SymStoreDir /t "RasPutWin" /c "vc7umd11" | Out-Null
    }
    Write-Host "Archived $DriverName + vc7umd11 symbols -> $SymStoreDir" -ForegroundColor DarkGray
}
Get-ChildItem $OutDir | Select-Object Name, Length, LastWriteTime | Format-Table -AutoSize
Write-Host "=== BUILD SUCCESS: $DriverName ===" -ForegroundColor Green
