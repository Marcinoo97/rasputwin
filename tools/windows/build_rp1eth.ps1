param(
    [switch]$Analyze,
    [string]$RepoRoot = ""
)
$ErrorActionPreference = "Stop"

. (Join-Path $PSScriptRoot "Resolve-BuildToolchain.ps1")
$tc      = Resolve-RasPutWinToolchain -RequireWdk -RequireSpectre
$kitRoot = $tc.KitBase
$netIncFile = Get-ChildItem "$kitRoot\Include" -Filter "netadaptercx.h" -Recurse |
    Sort-Object { if ($_.FullName -match '\\2\.1\\') { 0 } else { 1 } }, FullName |
    Select-Object -First 1
if (-not $netIncFile) { throw "Could not find netadaptercx.h under $kitRoot\Include" }
$netInc = $netIncFile.DirectoryName

$netExtFile = Get-ChildItem "$kitRoot\Include" -Filter "extension.h" -Recurse |
    Where-Object { $_.Directory.Name -eq "net" } |
    Sort-Object FullName -Descending |
    Select-Object -First 1
$incList = @($netInc)
if ($netExtFile) {
    $incList += $netExtFile.Directory.Parent.FullName
}

$netLibFile = Get-ChildItem "$kitRoot\Lib" -Filter "NetAdapterCx*.lib" -Recurse |
    Where-Object { $_.FullName -match 'arm64' } |
    Sort-Object { if ($_.FullName -match '\\2\.1\\') { 0 } else { 1 } }, FullName |
    Select-Object -First 1
if (-not $netLibFile) { throw "Could not find ARM64 NetAdapterCx*.lib under $kitRoot\Lib" }
$netLibDir = $netLibFile.DirectoryName
$netLibs = @(Get-ChildItem $netLibDir -Filter "*.lib" | Select-Object -ExpandProperty Name)
$netLibs += "ndis.lib"

Write-Host "Using ExtraIncludes=$($incList -join ';')"
Write-Host "Using netLibDir=$netLibDir Libs=$($netLibs -join ',')"

& (Join-Path $PSScriptRoot "build_kmdf_driver.ps1") `
    -DriverName "rp1eth" `
    -RepoRoot $RepoRoot `
    -ExtraIncludes $incList `
    -ExtraLibPaths @($netLibDir) `
    -ExtraLibs $netLibs `
    -Analyze:$Analyze
