param(
    [string]$RepoRoot = ""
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
$signTool = $tc.SignTool

$src    = Join-Path $RepoRoot "tools\windows\flipsd_mbr.c"
$outDir = Join-Path $RepoRoot "tools\windows\out\arm64"
New-Item -ItemType Directory -Force -Path $outDir | Out-Null
$obj    = Join-Path $outDir "flipsd_mbr.obj"
$efi    = Join-Path $outDir "FlipSdMbr.efi"

& $clExe /nologo /c /O2 /W4 /WX /GS- /Zl "/Fo$obj" $src
if ($LASTEXITCODE -ne 0) { throw "cl.exe failed with $LASTEXITCODE" }

& $linkExe /nologo /NODEFAULTLIB /SUBSYSTEM:EFI_APPLICATION /MACHINE:ARM64 /ENTRY:EfiMain "/OUT:$efi" $obj
if ($LASTEXITCODE -ne 0) { throw "link.exe failed with $LASTEXITCODE" }

Remove-Item $obj -Force -ErrorAction SilentlyContinue

$cert = Get-ChildItem Cert:\LocalMachine\My | Where-Object { $_.Subject -eq "CN=RasPutWin Kernel Driver Signing CA, O=RasPutWin Project" } | Select-Object -First 1
if (-not $cert) { throw "RasPutWin Kernel Driver Signing CA not found in LocalMachine\My" }
Invoke-QuietTool -FilePath $signTool -ToolArgs @("sign", "/q", "/sm", "/s", "My", "/sha1", $cert.Thumbprint, "/fd", "SHA256", $efi) -FailureContext "signtool sign FlipSdMbr.efi"

$bytes = [IO.File]::ReadAllBytes($efi)
$peOff = [BitConverter]::ToUInt32($bytes, 0x3C)
$mach  = [BitConverter]::ToUInt16($bytes, $peOff + 4)
$sub   = [BitConverter]::ToUInt16($bytes, $peOff + 24 + 68)
Write-Host ("BUILT_EFI: {0} Length={1} Machine=0x{2:X4} Subsystem={3}" -f $efi, (Get-Item $efi).Length, $mach, $sub)
if ($mach -ne 0xAA64 -or $sub -ne 10) { throw "Unexpected PE headers: Machine=0x$($mach.ToString('X4')) Subsystem=$sub" }
