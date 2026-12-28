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
$kitInc   = $tc.KitInc
$kitLib   = $tc.KitLib

$outDir = Join-Path $RepoRoot "tools\windows\out\arm64"
$objFile = Join-Path $outDir "vc7_m1_test.obj"
$exeFile = Join-Path $outDir "vc7_m1_test.exe"
New-Item -ItemType Directory -Force -Path $outDir | Out-Null

& $clExe /nologo /c /O2 /MT /W4 /WX /wd4996 /utf-8 /D_ARM64_ /DARM64 /D_WIN64 `
  "/I$msvcRoot\include" "/I$kitInc\um" "/I$kitInc\shared" "/I$kitInc\ucrt" "/I$(Join-Path $RepoRoot 'drivers\vc7km')" `
  "/Fo$objFile" `
  (Join-Path $RepoRoot "tools\windows\vc7_m1_test.c")
if ($LASTEXITCODE -ne 0) { throw "cl failed ($LASTEXITCODE)" }

& $linkExe /nologo /MACHINE:ARM64 /SUBSYSTEM:CONSOLE `
  "/LIBPATH:$msvcRoot\lib\arm64" "/LIBPATH:$kitLib\um\arm64" "/LIBPATH:$kitLib\ucrt\arm64" `
  "/OUT:$exeFile" `
  $objFile `
  kernel32.lib user32.lib gdi32.lib advapi32.lib
if ($LASTEXITCODE -ne 0) { throw "link failed ($LASTEXITCODE)" }

Remove-Item $objFile -Force -ErrorAction SilentlyContinue
Write-ArtifactSummary -LiteralPaths @($exeFile)
