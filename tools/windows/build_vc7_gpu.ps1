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

. (Join-Path $PSScriptRoot "Resolve-BuildToolchain.ps1")
$tc        = Resolve-RasPutWinToolchain -RequireWdk -RequireSpectre
$msvcRoot  = $tc.MsvcRoot
$clExe     = $tc.ClExe
$linkExe   = $tc.LinkExe
$kitInc    = $tc.KitInc
$kitLib    = $tc.KitLib
$inf2Cat   = $tc.Inf2Cat
$infVerif  = $tc.InfVerif
$signTool  = $tc.SignTool
$symStore  = $tc.SymStore
$espDll    = $tc.EspDll

$infMeta = Get-RasPutWinInfMetadata -InfPath (Join-Path $SrcDir "$DriverName.inf")
$cFiles = Get-ChildItem -Path $SrcDir -File | Where-Object { $_.Extension -in @(".c", ".cpp") } | Select-Object -ExpandProperty FullName
if (-not $cFiles) { throw "No .c/.cpp files found in $SrcDir" }

Write-Host "=== [1/4] Compiling $DriverName $($infMeta.Version) (ARM64 WDDM, /W4 /WX) ===" -ForegroundColor Cyan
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
        "/DVC7_DRIVER_BUILD_HEX=$($infMeta.BuildHex)",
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
$verRes = New-RasPutWinVersionResource -Toolchain $tc -OutDir $OutDir -BinaryFileName "$DriverName.sys" -InfPath (Join-Path $SrcDir "$DriverName.inf")
$linkArgs = @(
    "/NOLOGO", "/DRIVER", "/NODEFAULTLIB", "/SUBSYSTEM:NATIVE,10.00",
    "/MACHINE:ARM64", "/DEBUG", "/PDBALTPATH:%_PDB%", "/BREPRO", "/RELEASE",
    "/INTEGRITYCHECK", "/DYNAMICBASE", "/HIGHENTROPYVA", "/NXCOMPAT",
    "/ENTRY:GsDriverEntry",
    "/MERGE:_TEXT=.text;_PAGE=PAGE",
    "/LIBPATH:`"$kitLib\km\arm64`"",
    "/LIBPATH:`"$msvcRoot\lib\spectre\arm64`"",
    "/LIBPATH:`"$msvcRoot\lib\arm64`"",
    "displib.lib", "ntoskrnl.lib", "hal.lib", "wdmsec.lib", "BufferOverflowFastFailK.lib", "libcntpr.lib",
    "/OUT:`"$OutDir\$DriverName.sys`"",
    "/PDB:`"$OutDir\$DriverName.pdb`"",
    "`"$verRes`""
) + $objFiles
try {
    & $linkExe $linkArgs
    if ($LASTEXITCODE -ne 0) { throw "link.exe failed ($LASTEXITCODE)" }
} finally {
    Remove-Item -LiteralPath $verRes -Force -ErrorAction SilentlyContinue
}

Copy-Item -Path (Join-Path $SrcDir "$DriverName.inf") -Destination (Join-Path $OutDir "$DriverName.inf") -Force

$umdDllOut = $null
$umdPdbOut = $null
$mftDllOut = $null
$mftPdbOut = $null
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

    $mftSrcDir = Join-Path $RepoRoot "umd\vc7hevcmft\out\arm64"
    $mftDllSrc = Join-Path $mftSrcDir "vc7hevcmft.dll"
    $mftPdbSrc = Join-Path $mftSrcDir "vc7hevcmft.pdb"
    if (-not (Test-Path $mftDllSrc)) {
        Write-Host "=== Prebuilt vc7hevcmft.dll not found; invoking build_vc7hevcmft.ps1 ===" -ForegroundColor Cyan
        & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot "build_vc7hevcmft.ps1") -RepoRoot $RepoRoot -SymStoreDir $SymStoreDir
        if ($LASTEXITCODE -ne 0) { throw "build_vc7hevcmft.ps1 failed ($LASTEXITCODE)" }
    }
    if (-not (Test-Path $mftDllSrc)) { throw "vc7hevcmft.dll still missing at $mftDllSrc" }
    $mftDllOut = Join-Path $OutDir "vc7hevcmft.dll"
    Copy-Item -Path $mftDllSrc -Destination $mftDllOut -Force
    if (Test-Path $mftPdbSrc) {
        $mftPdbOut = Join-Path $OutDir "vc7hevcmft.pdb"
        Copy-Item -Path $mftPdbSrc -Destination $mftPdbOut -Force
    }
}

Write-Host "=== [3/4] Running InfVerif & Inf2Cat ===" -ForegroundColor Cyan
if (Test-Path $infVerif) {
    $infVerifOut = & $infVerif /v (Join-Path $OutDir "$DriverName.inf") 2>&1
    $infVerifExit = $LASTEXITCODE
    ($infVerifOut -join "`n").Trim() | Write-Host
    if ($infVerifExit -ne 0) {
        throw "InfVerif /v failed on $DriverName.inf (exit $infVerifExit)"
    }
    if (($infVerifOut | Out-String) -match "WARNING|ERROR") {
        throw "InfVerif /v reported warnings/errors on $DriverName.inf"
    }
}
Invoke-Inf2Cat -Inf2CatExe $inf2Cat -DriverDir $OutDir

Write-Host "=== [4/4] Signing & Archiving Symbols ===" -ForegroundColor Cyan
$signFiles = @("$OutDir\$DriverName.sys")
if ($umdDllOut) { $signFiles += $umdDllOut }
if ($mftDllOut) { $signFiles += $mftDllOut }
$signFiles += "$OutDir\$DriverName.cat"
Invoke-QuietTool -FilePath $signTool -ToolArgs (@("sign", "/q", "/sm", "/s", "My", "/sha1", $cert.Thumbprint, "/fd", "SHA256") + $signFiles) -FailureContext "signtool sign $DriverName"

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
    if ($mftDllOut) {
        & $symStore add /f $mftDllOut /s $SymStoreDir /t "RasPutWin" /c "vc7hevcmft" | Out-Null
    }
    if ($mftPdbOut) {
        & $symStore add /f $mftPdbOut /s $SymStoreDir /t "RasPutWin" /c "vc7hevcmft" | Out-Null
    }
    Write-Host "Archived $DriverName + vc7umd11 + vc7hevcmft symbols -> $SymStoreDir" -ForegroundColor DarkGray
}
Write-ArtifactSummary -LiteralPaths @($OutDir)
Write-Host "=== BUILD SUCCESS: $DriverName ===" -ForegroundColor Green
