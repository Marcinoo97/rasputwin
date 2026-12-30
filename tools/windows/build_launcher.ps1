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
$kitInc   = $tc.KitInc
$kitLib   = $tc.KitLib
$signTool = $tc.SignTool

$src = Join-Path $RepoRoot "tools\windows\rasputwin_pe_launcher.c"
$outDir = Join-Path $RepoRoot "tools\windows\out\arm64"
New-Item -ItemType Directory -Force -Path $outDir | Out-Null
$obj = Join-Path $outDir "rasputwin_pe_launcher.obj"
$pdb = Join-Path $outDir "rasputwin_pe_launcher.pdb"
$exe = Join-Path $outDir "rasputwin_pe_launcher.exe"
$verRes = New-RasPutWinVersionResource -Toolchain $tc -OutDir $outDir -BinaryFileName "rasputwin_pe_launcher.exe" `
    -SourceHeaderPath $src -VersionMacro "RASPUTWIN_PE_LAUNCHER_VERSION" `
    -FileDescription "RasPutWin WinPE First-Stage Pi 5 EEPROM Preflight & Setup Launcher" `
    -IncludeExeManifest

try {
    & $clExe /nologo /c /Zi /O2 /W4 /WX /MT /DUNICODE /D_UNICODE `
        "/I$msvcRoot\include" "/I$kitInc\ucrt" "/I$kitInc\um" "/I$kitInc\shared" `
        "/Fo$obj" "/Fd$pdb" $src
    if ($LASTEXITCODE -ne 0) { throw "cl.exe failed with $LASTEXITCODE" }

    & $linkExe /nologo /SUBSYSTEM:WINDOWS /MACHINE:ARM64 /DEBUG `
        /PDBALTPATH:%_PDB% /BREPRO /RELEASE /DYNAMICBASE /HIGHENTROPYVA /NXCOMPAT `
        "/LIBPATH:$msvcRoot\lib\arm64" "/LIBPATH:$kitLib\ucrt\arm64" "/LIBPATH:$kitLib\um\arm64" `
        "/OUT:$exe" "/PDB:$pdb" $verRes $obj kernel32.lib user32.lib advapi32.lib gdi32.lib
    if ($LASTEXITCODE -ne 0) { throw "link.exe failed with $LASTEXITCODE" }
} finally {
    Remove-Item -LiteralPath $verRes -Force -ErrorAction SilentlyContinue
}

if ($Sign) {
    $cert = Get-ChildItem Cert:\LocalMachine\My | Where-Object { $_.Subject -eq "CN=RasPutWin Kernel Driver Signing CA, O=RasPutWin Project" } | Select-Object -First 1
    if ($cert -and (Test-Path $signTool)) {
        Invoke-QuietTool -FilePath $signTool -ToolArgs @("sign", "/q", "/sm", "/s", "My", "/sha1", $cert.Thumbprint, "/fd", "SHA256", $exe) -FailureContext "signtool sign rasputwin_pe_launcher.exe"
    }
}

Remove-Item $obj -Force -ErrorAction SilentlyContinue
$bundleTools = Join-Path $RepoRoot "ga_bundle\tools"
if (Test-Path $bundleTools) {
    Copy-Item -LiteralPath $exe -Destination (Join-Path $bundleTools "rasputwin_pe_launcher.exe") -Force
}

$item = Get-Item $exe
if ($item.Length -le 50000) { throw "Unexpected small EXE size: $($item.Length)" }
$bytes = [IO.File]::ReadAllBytes($exe)
$peOff = [BitConverter]::ToUInt32($bytes, 0x3C)
$mach  = [BitConverter]::ToUInt16($bytes, $peOff + 4)
Write-Host ("BUILT: {0} Length={1} Machine=0x{2:X4}" -f $item.FullName, $item.Length, $mach)
if ($mach -ne 0xAA64) { throw "Expected ARM64 machine 0xAA64, got 0x$($mach.ToString('X4'))" }


