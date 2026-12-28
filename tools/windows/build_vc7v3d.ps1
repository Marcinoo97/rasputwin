param(
    [string]$RepoRoot = "",
    [string]$DepsRoot = ""
)
$ErrorActionPreference = "Stop"

if (-not $RepoRoot) {
    $RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
}
if (-not $DepsRoot) {
    if ($env:RASPUTWIN_DEPS) { $DepsRoot = $env:RASPUTWIN_DEPS }
    elseif (Test-Path "C:\RasPutWin_deps") { $DepsRoot = "C:\RasPutWin_deps" }
    else { $DepsRoot = Join-Path (Split-Path $RepoRoot -Parent) "RasPutWin_deps" }
}
if (-not (Test-Path (Join-Path $DepsRoot "out_arm64\libmesa_v3d71_arm64.lib"))) {
    Write-Host "=== Shader dependencies missing; invoking build_vc7_shader_deps.ps1 ===" -ForegroundColor Cyan
    & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot "build_vc7_shader_deps.ps1") -DepsRoot $DepsRoot
    if ($LASTEXITCODE -ne 0) { throw "build_vc7_shader_deps.ps1 failed ($LASTEXITCODE)" }
}

. (Join-Path $PSScriptRoot "Resolve-BuildToolchain.ps1")
$tc        = Resolve-RasPutWinToolchain -RequireClang
$clang     = $tc.ClangExe
$clangxx   = $tc.ClangxxExe
$msvcRoot  = $tc.MsvcRoot
$libExe    = $tc.LibExe
$dumpbin   = $tc.DumpBin
$kitInc    = $tc.KitInc

$srcDir    = Join-Path $RepoRoot "umd\vc7v3d"
$outDir    = Join-Path $srcDir "out\arm64"
$dxbcSrc   = Join-Path $DepsRoot "dxbc-spirv"
$mesaSrc   = Join-Path $DepsRoot "mesa-26.3.2"
$mesaGen   = Join-Path $DepsRoot "build_mesa_arm64\gen"
$winCompat = Join-Path $DepsRoot "build_mesa_arm64\win_compat"

New-Item -ItemType Directory -Force -Path $outDir | Out-Null

$commonFlags = @(
    "--target=aarch64-pc-windows-msvc",
    "-O2", "-DNDEBUG", "-D_MT", "-fms-runtime-lib=static",
    "-DWIN32", "-D_WIN32", "-D_WINDOWS", "-DNOMINMAX", "-DWIN32_LEAN_AND_MEAN",
    "-D_CRT_SECURE_NO_WARNINGS", "-DDXBC_SPV_ENABLE_SM5", "-DDXBC_SPV_ENABLE_SPIRV",
    "-DHAVE_STRUCT_TIMESPEC", "-DHAVE_WINDOWS_PLATFORM", "-DDETECT_OS_WINDOWS=1",
    "-DHAVE_FUNC_ATTRIBUTE_UNUSED=1",
    "-DUSE_V3D_SIMULATOR=0", "-DV3D_BUILD_NEON", "-D_USE_MATH_DEFINES",
    "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter", "-Wno-missing-field-initializers", "-Wno-gnu-anonymous-struct", "-Wno-nested-anon-types",
    "-I$srcDir",
    "-I$(Join-Path $RepoRoot 'drivers\vc7km')",
    "-isystem", "$dxbcSrc",
    "-isystem", "$dxbcSrc\submodules\spirv_headers\include",
    "-isystem", "$mesaGen\src",
    "-isystem", "$mesaGen\src\util",
    "-isystem", "$mesaGen\src\util\format",
    "-isystem", "$mesaGen\src\compiler",
    "-isystem", "$mesaGen\src\compiler\nir",
    "-isystem", "$mesaGen\src\compiler\spirv",
    "-isystem", "$mesaGen\src\broadcom",
    "-isystem", "$mesaGen\src\broadcom\cle",
    "-isystem", "$mesaGen\src\broadcom\compiler",
    "-isystem", "$mesaSrc\include",
    "-isystem", "$mesaSrc\src",
    "-isystem", "$mesaSrc\src\util",
    "-isystem", "$mesaSrc\src\util\format",
    "-isystem", "$mesaSrc\src\compiler",
    "-isystem", "$mesaSrc\src\compiler\nir",
    "-isystem", "$mesaSrc\src\compiler\spirv",
    "-isystem", "$mesaSrc\src\broadcom",
    "-isystem", "$mesaSrc\src\broadcom\cle",
    "-isystem", "$mesaSrc\src\broadcom\compiler",
    "-isystem", "$mesaSrc\src\gallium\include",
    "-isystem", "$mesaSrc\src\gallium\auxiliary",
    "-isystem", "$winCompat",
    "-isystem", "$msvcRoot\include",
    "-isystem", "$kitInc\ucrt",
    "-isystem", "$kitInc\um",
    "-isystem", "$kitInc\shared"
)

Write-Host "=== Compiling vc7v3d_shader.cpp (ARM64 /MT, -Wall -Wextra -Werror) ===" -ForegroundColor Cyan
& $clangxx @commonFlags -std=c++17 -fno-exceptions -c "$srcDir\vc7v3d_shader.cpp" -o "$outDir\vc7v3d_shader.obj"
if ($LASTEXITCODE -ne 0) { throw "vc7v3d_shader.cpp compile failed ($LASTEXITCODE)" }

Write-Host "=== Compiling vc7v3d_draw.c (ARM64 /MT, -Wall -Wextra -Werror) ===" -ForegroundColor Cyan
& $clang @commonFlags -std=gnu11 -c "$srcDir\vc7v3d_draw.c" -o "$outDir\vc7v3d_draw.obj"
if ($LASTEXITCODE -ne 0) { throw "vc7v3d_draw.c compile failed ($LASTEXITCODE)" }

Write-Host "=== Archiving vc7v3d.lib ===" -ForegroundColor Cyan
& $libExe /NOLOGO /MACHINE:ARM64 "/OUT:$outDir\vc7v3d.lib" "$outDir\vc7v3d_shader.obj" "$outDir\vc7v3d_draw.obj"
if ($LASTEXITCODE -ne 0) { throw "lib.exe vc7v3d.lib failed ($LASTEXITCODE)" }

Write-Host "=== Auditing vc7v3d.lib for CIG/AppContainer cleanliness ===" -ForegroundColor Cyan
$badSyms = & $dumpbin /NOLOGO /SYMBOLS "$outDir\vc7v3d.lib" | Select-String -Pattern "UNDEF.*\|\s*(fopen|CreateFile|VirtualAlloc|VirtualProtect|WSA|socket|MessageBox|GetDC|CreateWindow)"
if ($badSyms) {
    $badSyms | Write-Host -ForegroundColor Red
    throw "FATAL: vc7v3d.lib references forbidden symbols!"
}
Write-Host "vc7v3d.lib symbol audit clean (0 fopen/CreateFile/VirtualAlloc/Winsock/User32)" -ForegroundColor Green

Remove-Item "$outDir\*.obj" -Force -ErrorAction SilentlyContinue
Write-ArtifactSummary -LiteralPaths @("$outDir\vc7v3d.lib")
Write-Host "=== BUILD SUCCESS: vc7v3d.lib ===" -ForegroundColor Green
