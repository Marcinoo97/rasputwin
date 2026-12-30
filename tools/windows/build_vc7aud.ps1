param(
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
$SrcDir  = Join-Path $RootDir "vc7aud"
$IncDir  = Join-Path $RootDir "include"
$OutDir  = Join-Path $SrcDir "out\arm64"

$SysInfSrcDir = Join-Path $RootDir "rasputwin_system"
$SysInfOutDir = Join-Path $SysInfSrcDir "out\arm64"

if (Test-Path $OutDir) { Remove-Item $OutDir -Recurse -Force }
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

if (Test-Path $SysInfOutDir) { Remove-Item $SysInfOutDir -Recurse -Force }
New-Item -ItemType Directory -Force -Path $SysInfOutDir | Out-Null

$cert = Get-ChildItem Cert:\LocalMachine\My | Where-Object { $_.Subject -eq "CN=RasPutWin Kernel Driver Signing CA, O=RasPutWin Project" } | Select-Object -First 1
if (-not $cert) { throw "RasPutWin Kernel Driver Signing CA not found in LocalMachine\My" }

. (Join-Path $PSScriptRoot "Resolve-BuildToolchain.ps1")
$tc       = Resolve-RasPutWinToolchain -RequireWdk -RequireSpectre
$msvcRoot = $tc.MsvcRoot
$clExe    = $tc.ClExe
$linkExe  = $tc.LinkExe
$dumpBin  = $tc.DumpBin
$kitInc   = $tc.KitInc
$kitLib   = $tc.KitLib
$inf2Cat  = $tc.Inf2Cat
$infVerif = $tc.InfVerif
$signTool = $tc.SignTool
$symStore = $tc.SymStore

$cppFiles = Get-ChildItem -Path $SrcDir -File -Filter "*.cpp" | Sort-Object Name | Select-Object -ExpandProperty FullName
if (-not $cppFiles) { throw "No .cpp files found in $SrcDir" }

Write-Host "=== [1/5] Compiling vc7aud (ARM64 PortCls WaveRT, /W4 /WX /kernel /Qspectre) ===" -ForegroundColor Cyan
$objFiles = @()
foreach ($cf in $cppFiles) {
    $base = [System.IO.Path]::GetFileNameWithoutExtension($cf)
    $obj  = Join-Path $OutDir "$base.obj"
    $objFiles += "`"$obj`""
    $clArgs = @(
        "/nologo", "/c", "/Zi", "/W4", "/WX", "/wd4201", "/wd4214", "/wd4324", "/Qspectre",
        "/O2", "/Oi", "/Gy", "/GF", "/Gs4096", "/kernel", "/Zl", "/utf-8",
        "/TP", "/EHs-c-", "/GR-", "/Zc:sizedDealloc-",
        "/D_ARM64_", "/DARM64", "/D_WIN64", "/D_UNICODE", "/DUNICODE",
        "/DRASPUTWIN_PURE_WDM", "/DNTDDI_VERSION=0x0A000010",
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
    }
    $clArgs += @(
        "/Fo`"$obj`"",
        "/Fd`"$OutDir\vc7aud.pdb`"",
        "`"$cf`""
    )
    & $clExe $clArgs
    if ($LASTEXITCODE -ne 0) { throw "cl.exe failed on $cf ($LASTEXITCODE)" }
}

Write-Host "=== [2/5] Linking vc7aud.sys (portcls.lib + ntoskrnl.lib) ===" -ForegroundColor Cyan
$verRes = New-RasPutWinVersionResource -Toolchain $tc -OutDir $OutDir -BinaryFileName "vc7aud.sys" -InfPath (Join-Path $SrcDir "vc7aud.inf")
$linkArgs = @(
    "/NOLOGO", "/DRIVER", "/NODEFAULTLIB", "/SUBSYSTEM:NATIVE,10.00",
    "/MACHINE:ARM64", "/DEBUG", "/PDBALTPATH:%_PDB%", "/BREPRO", "/RELEASE",
    "/INTEGRITYCHECK", "/DYNAMICBASE", "/HIGHENTROPYVA", "/NXCOMPAT",
    "/ENTRY:GsDriverEntry",
    "/MERGE:_TEXT=.text;_PAGE=PAGE",
    "/LIBPATH:`"$kitLib\km\arm64`"",
    "/LIBPATH:`"$msvcRoot\lib\spectre\arm64`"",
    "/LIBPATH:`"$msvcRoot\lib\arm64`"",
    "portcls.lib", "ntoskrnl.lib", "hal.lib", "BufferOverflowFastFailK.lib", "libcntpr.lib",
    "/OUT:`"$OutDir\vc7aud.sys`"",
    "/PDB:`"$OutDir\vc7aud.pdb`"",
    "`"$verRes`""
) + $objFiles
try {
    & $linkExe $linkArgs
    if ($LASTEXITCODE -ne 0) { throw "link.exe failed ($LASTEXITCODE)" }
} finally {
    Remove-Item -LiteralPath $verRes -Force -ErrorAction SilentlyContinue
}

Write-Host "=== [3/5] Auditing Imports & Validating Pure-ASCII Universal INFs ===" -ForegroundColor Cyan
$depOut = & $dumpBin /NOLOGO /DEPENDENTS "$OutDir\vc7aud.sys"
if ($LASTEXITCODE -ne 0) { throw "dumpbin /dependents failed on vc7aud.sys ($LASTEXITCODE)" }
($depOut -join "`n").Trim() | Write-Host
$dlls = @($depOut | ForEach-Object {
    if ($_ -match '^\s+(\S+\.(?:dll|sys|exe))\s*$') { $Matches[1].ToLowerInvariant() }
})
$allowed = @("ntoskrnl.exe", "hal.dll", "portcls.sys")
foreach ($d in $dlls) {
    if ($d -notin $allowed) {
        throw "Forbidden kernel import in vc7aud.sys: $d"
    }
}
if ("portcls.sys" -notin $dlls -or "ntoskrnl.exe" -notin $dlls) {
    throw "Expected portcls.sys + ntoskrnl.exe imports missing: $($dlls -join ', ')"
}
Write-Host "PortCls import check PASSED: [$($dlls -join ', ')]" -ForegroundColor Green

$infSrc = Join-Path $SrcDir "vc7aud.inf"
$infBytes = [System.IO.File]::ReadAllBytes($infSrc)
if ($infBytes.Length -ge 3 -and $infBytes[0] -eq 0xEF -and $infBytes[1] -eq 0xBB -and $infBytes[2] -eq 0xBF) {
    throw "vc7aud.inf contains a UTF-8 BOM! Must be 7-bit ASCII."
}
foreach ($b in $infBytes) {
    if ($b -ge 0x80) { throw "vc7aud.inf contains non-ASCII byte 0x$('{0:X2}' -f $b)!" }
}
Copy-Item -Path $infSrc -Destination (Join-Path $OutDir "vc7aud.inf") -Force

Invoke-QuietTool -FilePath $infVerif -ToolArgs @("/v", (Join-Path $OutDir "vc7aud.inf")) -FailureContext "InfVerif /v on vc7aud.inf"
Invoke-QuietTool -FilePath $infVerif -ToolArgs @("/u", (Join-Path $OutDir "vc7aud.inf")) -FailureContext "InfVerif /u on vc7aud.inf"
Invoke-Inf2Cat -Inf2CatExe $inf2Cat -DriverDir $OutDir

Write-Host "=== [4/5] Building & Verifying rasputwin_system (1.0.2.0) ===" -ForegroundColor Cyan
Copy-Item -Path (Join-Path $SysInfSrcDir "rasputwin_system.inf") -Destination (Join-Path $SysInfOutDir "rasputwin_system.inf") -Force
Invoke-QuietTool -FilePath $infVerif -ToolArgs @("/v", (Join-Path $SysInfOutDir "rasputwin_system.inf")) -FailureContext "InfVerif /v on rasputwin_system.inf"
Invoke-Inf2Cat -Inf2CatExe $inf2Cat -DriverDir $SysInfOutDir

Write-Host "=== [5/5] Signing Artifacts & Archiving Symbols ===" -ForegroundColor Cyan
Invoke-QuietTool -FilePath $signTool -ToolArgs @(
    "sign", "/q", "/sm", "/s", "My", "/sha1", $cert.Thumbprint, "/fd", "SHA256",
    "$OutDir\vc7aud.sys", "$OutDir\vc7aud.cat", "$SysInfOutDir\rasputwin_system.cat"
) -FailureContext "signtool sign vc7aud + rasputwin_system"

Invoke-QuietTool -FilePath $signTool -ToolArgs @("verify", "/pa", "/q", "$OutDir\vc7aud.sys") -FailureContext "signtool verify vc7aud.sys"
Invoke-QuietTool -FilePath $signTool -ToolArgs @("verify", "/pa", "/q", "$OutDir\vc7aud.cat") -FailureContext "signtool verify vc7aud.cat"
Invoke-QuietTool -FilePath $signTool -ToolArgs @("verify", "/pa", "/q", "$SysInfOutDir\rasputwin_system.cat") -FailureContext "signtool verify rasputwin_system.cat"

Remove-Item "$OutDir\*.obj" -Force -ErrorAction SilentlyContinue
Remove-Item "$OutDir\*.nativecodeanalysis.xml" -Force -ErrorAction SilentlyContinue

if ($SymStoreDir -and (Test-Path $symStore)) {
    New-Item -ItemType Directory -Force -Path $SymStoreDir | Out-Null
    & $symStore add /f "$OutDir\vc7aud.sys" /s $SymStoreDir /t "RasPutWin" /c "vc7aud" | Out-Null
    & $symStore add /f "$OutDir\vc7aud.pdb" /s $SymStoreDir /t "RasPutWin" /c "vc7aud" | Out-Null
    Write-Host "Archived vc7aud symbols -> $SymStoreDir" -ForegroundColor DarkGray
}

Write-ArtifactSummary -LiteralPaths @($OutDir)
Write-ArtifactSummary -LiteralPaths @($SysInfOutDir)
Write-Host "=== BUILD SUCCESS: vc7aud 1.0.0.0 + rasputwin_system 1.0.2.0 ===" -ForegroundColor Green
