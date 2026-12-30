param(
    [string]$RepoRoot = ""
)
$ErrorActionPreference = "Stop"

if (-not $RepoRoot) {
    $RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
}

$srcFile = Join-Path $RepoRoot "tools\windows\vc7_m3_video_test.c"
$outDir  = Join-Path $RepoRoot "tools\windows\out\arm64"
New-Item -ItemType Directory -Force -Path $outDir | Out-Null

. (Join-Path $PSScriptRoot "Resolve-BuildToolchain.ps1")
$tc       = Resolve-RasPutWinToolchain -RequireWdk
$msvcRoot = $tc.MsvcRoot
$clExe    = $tc.ClExe
$linkExe  = $tc.LinkExe
$kitInc   = $tc.KitInc
$kitLib   = $tc.KitLib

$objPath = Join-Path $outDir "vc7_m3_video_test.obj"
$exePath = Join-Path $outDir "vc7_m3_video_test.exe"
$pdbPath = Join-Path $outDir "vc7_m3_video_test.pdb"

Write-Host "=== Compiling vc7_m3_video_test.exe (ARM64 /MT /W4 /WX) ===" -ForegroundColor Cyan
$clArgs = @(
    "/nologo", "/c", "/TC", "/Zi", "/O2", "/MT", "/W4", "/WX",
    "/wd4201", "/wd4214", "/wd4996",
    "/Gy", "/GF", "/utf-8",
    "/D_ARM64_", "/DARM64", "/D_WIN64", "/D_CRT_SECURE_NO_WARNINGS",
    "/external:anglebrackets", "/external:W0",
    "/external:I$msvcRoot\include",
    "/external:I$kitInc\um",
    "/external:I$kitInc\shared",
    "/external:I$kitInc\ucrt",
    "/Fo$objPath",
    "/Fd$pdbPath",
    $srcFile
)
& $clExe $clArgs
if ($LASTEXITCODE -ne 0) { throw "cl.exe failed ($LASTEXITCODE)" }

$linkArgs = @(
    "/NOLOGO", "/SUBSYSTEM:CONSOLE", "/MACHINE:ARM64", "/DEBUG",
    "/DYNAMICBASE", "/HIGHENTROPYVA", "/NXCOMPAT",
    "/OPT:REF", "/OPT:ICF",
    "/NODEFAULTLIB:msvcrt", "/NODEFAULTLIB:vcruntime", "/NODEFAULTLIB:ucrt",
    "/LIBPATH:$msvcRoot\lib\arm64",
    "/LIBPATH:$kitLib\um\arm64",
    "/LIBPATH:$kitLib\ucrt\arm64",
    "/OUT:$exePath",
    "/PDB:$pdbPath",
    $objPath,
    "d3d11.lib", "dxgi.lib", "dxguid.lib",
    "mfplat.lib", "mfreadwrite.lib", "mfuuid.lib", "ole32.lib", "oleaut32.lib",
    "kernel32.lib", "user32.lib", "advapi32.lib",
    "libcmt.lib", "libvcruntime.lib", "libucrt.lib"
)
Invoke-QuietTool -FilePath $linkExe -ToolArgs $linkArgs -FailureContext "link.exe vc7_m3_video_test.exe"

Remove-Item $objPath -Force -ErrorAction SilentlyContinue
Write-ArtifactSummary -LiteralPaths @($exePath, $pdbPath)
Write-Host "=== BUILD SUCCESS: vc7_m3_video_test.exe ===" -ForegroundColor Green
