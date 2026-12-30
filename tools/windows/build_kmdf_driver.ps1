param(
    [Parameter(Mandatory = $true)][string]$DriverName,
    [string[]]$ExtraIncludes = @(),
    [string[]]$ExtraDefines = @(),
    [string[]]$ExtraLibs = @(),
    [string[]]$ExtraLibPaths = @(),
    [string]$EntryPoint = "FxDriverEntry",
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
if (-not $cert) { throw "RasPutWin Kernel Driver Signing CA not found in LocalMachine\My (run tools\windows\New-DriverSigningCert.ps1 first)" }

. (Join-Path $PSScriptRoot "Resolve-BuildToolchain.ps1")
$tc       = Resolve-RasPutWinToolchain -RequireWdk -RequireSpectre
$msvcRoot = $tc.MsvcRoot
$clExe    = $tc.ClExe
$linkExe  = $tc.LinkExe
$kitInc   = $tc.KitInc
$kitLib   = $tc.KitLib
$wdfInc   = $tc.WdfInc
$wdfLib   = $tc.WdfLib
$inf2Cat  = $tc.Inf2Cat
$infVerif = $tc.InfVerif
$signTool = $tc.SignTool
$symStore = $tc.SymStore
$espDll   = $tc.EspDll

$cFiles = Get-ChildItem -Path $SrcDir -File | Where-Object { $_.Extension -in @(".c", ".cpp") } | Select-Object -ExpandProperty FullName
if (-not $cFiles) { throw "No .c/.cpp files found in $SrcDir" }

# Auto-attach WDK Class Extension headers/stubs when building GpioClx, SpbCx, SerCx2, or SDIO drivers
switch ($DriverName.ToLowerInvariant()) {
    "rp1gpio" {
        if ($ExtraLibs -notcontains "msgpioclxstub.lib") { $ExtraLibs += "msgpioclxstub.lib" }
    }
    { $_ -in @("rp1i2c", "rp1spi") } {
        $spbInc = "$kitInc\km\spb\1.1"
        $spbLib = "$kitLib\km\arm64\spb\1.1"
        if ((Test-Path $spbInc) -and ($ExtraIncludes -notcontains $spbInc)) { $ExtraIncludes += $spbInc }
        if ((Test-Path $spbLib) -and ($ExtraLibPaths -notcontains $spbLib)) { $ExtraLibPaths += $spbLib }
        if ($ExtraLibs -notcontains "spbcxstubs.lib") { $ExtraLibs += "spbcxstubs.lib" }
    }
    "rp1uart" {
        $serInc = "$kitInc\km\sercx\2.0"
        $serLib = "$kitLib\km\arm64\sercx\2.0"
        if ((Test-Path $serInc) -and ($ExtraIncludes -notcontains $serInc)) { $ExtraIncludes += $serInc }
        if ((Test-Path $serLib) -and ($ExtraLibPaths -notcontains $serLib)) { $ExtraLibPaths += $serLib }
        if ($ExtraLibs -notcontains "sercxstubs.lib") { $ExtraLibs += "sercxstubs.lib" }
    }
    "brcmfmac_sdio" {
        if ($ExtraLibs -notcontains "sdbus.lib") { $ExtraLibs += "sdbus.lib" }
    }
}

Write-Host "=== [1/3] Compiling $DriverName (ARM64 KMDF 1.33, /W4 /WX) ===" -ForegroundColor Cyan
$objFiles = @()
foreach ($cf in $cFiles) {
    $base = [System.IO.Path]::GetFileNameWithoutExtension($cf)
    $obj  = Join-Path $OutDir "$base.obj"
    $objFiles += "`"$obj`""
    $clArgs = @(
        "/nologo", "/c", "/Zi", "/W4", "/WX", "/wd4201", "/wd4214", "/wd4324", "/Qspectre",
        "/O2", "/Oi", "/Gy", "/GF", "/Gs4096", "/kernel", "/Zl",
        "/D_ARM64_", "/DARM64", "/D_WIN64", "/D_UNICODE", "/DUNICODE",
        "/DKMDF_VERSION_MAJOR=1", "/DKMDF_VERSION_MINOR=33",
        "/DNTDDI_VERSION=0x0A000010",
        "/external:anglebrackets",
        "/external:W0",
        "/I`"$IncDir`"",
        "/external:I`"$msvcRoot\include`"",
        "/external:I`"$kitInc\km`"",
        "/external:I`"$kitInc\shared`"",
        "/external:I`"$kitInc\ucrt`"",
        "/external:I`"$kitInc\km\crt`"",
        "/external:I`"$wdfInc`""
    )
    foreach ($inc in $ExtraIncludes) {
        if ($inc) { $clArgs += "/external:I`"$inc`"" }
    }
    if ($Analyze) {
        $clArgs += @("/analyze", "/analyze:external-")
        if ($espDll -and ([System.IO.Path]::GetExtension($cf) -ieq ".c")) {
            $clArgs += "/analyze:plugin`"$espDll`""
        }
    }
    foreach ($def in $ExtraDefines) {
        if ($def) { $clArgs += "/D$def" }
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

Write-Host "=== [2/3] Linking $DriverName.sys ===" -ForegroundColor Cyan
$verRes = New-RasPutWinVersionResource -Toolchain $tc -OutDir $OutDir -BinaryFileName "$DriverName.sys" -InfPath (Join-Path $SrcDir "$DriverName.inf")
$linkArgs = @(
    "/NOLOGO", "/DRIVER", "/NODEFAULTLIB", "/SUBSYSTEM:NATIVE,10.00",
    "/MACHINE:ARM64", "/DEBUG", "/PDBALTPATH:%_PDB%", "/BREPRO", "/RELEASE",
    "/INTEGRITYCHECK", "/DYNAMICBASE", "/HIGHENTROPYVA", "/NXCOMPAT",
    "/ENTRY:$EntryPoint",
    "/MERGE:_TEXT=.text;_PAGE=PAGE",
    "/LIBPATH:`"$kitLib\km\arm64`"",
    "/LIBPATH:`"$wdfLib`"",
    "/LIBPATH:`"$msvcRoot\lib\spectre\arm64`"",
    "/LIBPATH:`"$msvcRoot\lib\arm64`""
)
foreach ($lp in $ExtraLibPaths) {
    if ($lp) { $linkArgs += "/LIBPATH:`"$lp`"" }
}
$linkArgs += @(
    "ntoskrnl.lib", "hal.lib", "wmilib.lib", "wdmsec.lib", "BufferOverflowFastFailK.lib", "libcntpr.lib"
)
if ($EntryPoint -eq "FxDriverEntry") {
    $linkArgs += @("WdfLdr.lib", "WdfDriverEntry.lib")
}
foreach ($lb in $ExtraLibs) {
    if ($lb) { $linkArgs += $lb }
}
$linkArgs += @(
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
Get-ChildItem -Path $SrcDir -File | Where-Object { $_.Extension -notin @(".c", ".cpp", ".h", ".hpp", ".inf", ".obj", ".pdb", ".sys", ".cat") } | ForEach-Object {
    Copy-Item -Path $_.FullName -Destination (Join-Path $OutDir $_.Name) -Force
}

Write-Host "=== [3/3] Verifying INF, Generating Catalog & Signing $DriverName.sys + $DriverName.cat ===" -ForegroundColor Cyan
if (Test-Path $infVerif) {
    Invoke-QuietTool -FilePath $infVerif -ToolArgs @("/v", (Join-Path $OutDir "$DriverName.inf")) -FailureContext "InfVerif /v on $DriverName.inf"
}
Invoke-Inf2Cat -Inf2CatExe $inf2Cat -DriverDir $OutDir -AllowVbFallback

Invoke-QuietTool -FilePath $signTool -ToolArgs @("sign", "/q", "/sm", "/s", "My", "/sha1", $cert.Thumbprint, "/fd", "SHA256", "$OutDir\$DriverName.sys", "$OutDir\$DriverName.cat") -FailureContext "signtool sign $DriverName"

Remove-Item "$OutDir\*.obj" -Force -ErrorAction SilentlyContinue
Remove-Item "$OutDir\*.nativecodeanalysis.xml" -Force -ErrorAction SilentlyContinue
if ($SymStoreDir -and (Test-Path $symStore)) {
    New-Item -ItemType Directory -Force -Path $SymStoreDir | Out-Null
    & $symStore add /f "$OutDir\$DriverName.sys" /s $SymStoreDir /t "RasPutWin" /c "$DriverName" | Out-Null
    & $symStore add /f "$OutDir\$DriverName.pdb" /s $SymStoreDir /t "RasPutWin" /c "$DriverName" | Out-Null
    Write-Host "Archived $DriverName.sys + $DriverName.pdb -> $SymStoreDir" -ForegroundColor DarkGray
}
Write-ArtifactSummary -LiteralPaths @($OutDir)
Write-Host "=== BUILD SUCCESS: $DriverName ===" -ForegroundColor Green
