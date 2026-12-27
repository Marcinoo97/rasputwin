<#
.SYNOPSIS
    Generates (or exports if already installed) the local self-signed SHA-256
    code-signing certificate used by RasPutWin ARM64 kernel/user-mode driver builds:
    "CN=RasPutWin Kernel Driver Signing CA, O=RasPutWin Project".
#>
[CmdletBinding()]
param(
    [string]$RepoRoot = "",
    [switch]$InstallLocalTrust
)
$ErrorActionPreference = "Stop"

if (-not $RepoRoot) {
    $RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
}

$subject = "CN=RasPutWin Kernel Driver Signing CA, O=RasPutWin Project"
$cerPath = Join-Path $RepoRoot "tools\windows\RasPutWinDriverCA.cer"

$cert = Get-ChildItem Cert:\LocalMachine\My | Where-Object { $_.Subject -eq $subject } | Select-Object -First 1
if (-not $cert) {
    Write-Host "Creating self-signed SHA-256 driver signing CA: $subject" -ForegroundColor Cyan
    $cert = New-SelfSignedCertificate `
        -Type Custom `
        -Subject $subject `
        -KeyUsage DigitalSignature `
        -FriendlyName "RasPutWin Kernel Driver Signing CA" `
        -CertStoreLocation "Cert:\LocalMachine\My" `
        -TextExtension @("2.5.29.37={text}1.3.6.1.5.5.7.3.3", "2.5.29.19={text}") `
        -HashAlgorithm SHA256 `
        -KeyLength 2048 `
        -NotAfter (Get-Date).AddYears(10)
} else {
    Write-Host "Found existing RasPutWin signing certificate in LocalMachine\My ($($cert.Thumbprint))" -ForegroundColor Green
}

Export-Certificate -Cert $cert -FilePath $cerPath -Force | Out-Null
Write-Host "Exported public CA certificate -> $cerPath" -ForegroundColor Green

if ($InstallLocalTrust) {
    Import-Certificate -FilePath $cerPath -CertStoreLocation "Cert:\LocalMachine\Root" | Out-Null
    Import-Certificate -FilePath $cerPath -CertStoreLocation "Cert:\LocalMachine\TrustedPublisher" | Out-Null
    Write-Host "Installed CA certificate into LocalMachine\Root and LocalMachine\TrustedPublisher" -ForegroundColor Green
}
