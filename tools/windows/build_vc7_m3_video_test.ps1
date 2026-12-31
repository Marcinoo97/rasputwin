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
$fxcExe   = $tc.FxcExe

$objPath = Join-Path $outDir "vc7_m3_video_test.obj"
$exePath = Join-Path $outDir "vc7_m3_video_test.exe"
$pdbPath = Join-Path $outDir "vc7_m3_video_test.pdb"

$w3Hlsl = @"
struct VSW3In {
    float3 pos : POSITION;
    float4 col : COLOR0;
};
struct VSW3Out {
    float4 pos : SV_Position;
    float4 col : COLOR0;
};
VSW3Out VSW3Path(VSW3In i) {
    VSW3Out o;
    o.pos = float4(i.pos, 1.0);
    o.col = i.col;
    return o;
}
float4 PSW3Cover(VSW3Out i) : SV_Target {
    return i.col;
}

RWTexture2D<float4> gDawnOut : register(u0);
[numthreads(8, 8, 1)]
void CSDawnOffscreenRgba(uint3 tid : SV_DispatchThreadID) {
    gDawnOut[tid.xy] = float4(64.0 / 255.0, 192.0 / 255.0, 128.0 / 255.0, 1.0);
}

RWTexture2D<float4> gImgRw : register(u0);
[numthreads(8, 8, 1)]
void CSImgLoadModStore(uint3 tid : SV_DispatchThreadID) {
    float4 v = gImgRw[tid.xy];
    gImgRw[tid.xy] = float4(v.x + 0.25, v.y * 0.5, 1.0 - v.z, 1.0);
}

RWTexture2D<uint>        gAtomImg  : register(u0);
RWTexture2DArray<float4> gArrImg   : register(u1);
RWBuffer<float4>         gTypedBuf : register(u2);
[numthreads(8, 8, 1)]
void CSImgAtomicAndArray(uint3 tid : SV_DispatchThreadID) {
    uint oldVal;
    InterlockedAdd(gAtomImg[uint2(0, 0)], 3u, oldVal);
    uint w, h, elems;
    gArrImg.GetDimensions(w, h, elems);
    if (tid.x < w && tid.y < h) {
        for (uint z = 0u; z < elems; ++z) {
            gArrImg[uint3(tid.xy, z)] = float4((float)(z + 1u) * 0.25, (float)w / 64.0, (float)elems / 8.0, 1.0);
        }
    }
    uint lin = tid.y * 8u + tid.x;
    if (lin < 64u) {
        float4 bv = gTypedBuf[lin];
        gTypedBuf[lin] = float4(bv.x + 0.5, bv.y + 0.25, 0.75, 1.0);
    }
}

RWTexture2D<float4> gPsImgUav : register(u1);
float4 PSUavWrite(VSW3Out i) : SV_Target0 {
    int2 xy = int2(i.pos.xy);
    gPsImgUav[xy] = float4(0.25, 0.75, 0.5, 1.0);
    return i.col;
}
"@
$w3HlslPath = Join-Path $outDir "vc7_m3_wave3.hlsl"
[System.IO.File]::WriteAllText($w3HlslPath, $w3Hlsl, [System.Text.UTF8Encoding]::new($false))
function Compile-W3Shader([string]$Profile, [string]$Entry, [string]$ArrayName) {
    $binPath = Join-Path $outDir "$ArrayName.dxbc"
    & $fxcExe /nologo /T $Profile /E $Entry /O3 /Fo $binPath $w3HlslPath | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "fxc failed for $ArrayName ($LASTEXITCODE)" }
    $bytes = [System.IO.File]::ReadAllBytes($binPath)
    $sb = New-Object System.Text.StringBuilder
    [void]$sb.AppendLine("static const unsigned char $ArrayName[$($bytes.Length)] = {")
    for ($i = 0; $i -lt $bytes.Length; $i += 16) {
        $end = [Math]::Min($i + 16, $bytes.Length)
        $chunk = for ($j = $i; $j -lt $end; $j++) { "0x{0:X2}" -f $bytes[$j] }
        [void]$sb.AppendLine("    " + ($chunk -join ", ") + ",")
    }
    [void]$sb.AppendLine("};")
    return $sb.ToString()
}
$w3Gen = New-Object System.Text.StringBuilder
[void]$w3Gen.AppendLine("/* Auto-generated Wave 3 HLSL DXBC by build_vc7_m3_video_test.ps1 */")
[void]$w3Gen.AppendLine("#pragma once")
[void]$w3Gen.AppendLine((Compile-W3Shader "vs_5_0" "VSW3Path"            "g_W3VsPathDxbc"))
[void]$w3Gen.AppendLine((Compile-W3Shader "ps_5_0" "PSW3Cover"           "g_W3PsCoverDxbc"))
[void]$w3Gen.AppendLine((Compile-W3Shader "cs_5_0" "CSDawnOffscreenRgba" "g_W3CsDawnRgbaDxbc"))
[void]$w3Gen.AppendLine((Compile-W3Shader "cs_5_0" "CSImgLoadModStore"   "g_W3CsImgLoadModDxbc"))
[void]$w3Gen.AppendLine((Compile-W3Shader "cs_5_0" "CSImgAtomicAndArray" "g_W3CsImgAtomArrDxbc"))
[void]$w3Gen.AppendLine((Compile-W3Shader "ps_5_0" "PSUavWrite"          "g_W3PsUavWriteDxbc"))
[System.IO.File]::WriteAllText((Join-Path $outDir "vc7_m3_wave3_shaders_gen.h"), $w3Gen.ToString(), [System.Text.UTF8Encoding]::new($false))

Write-Host "=== Compiling vc7_m3_video_test.exe (ARM64 /MT /W4 /WX) ===" -ForegroundColor Cyan
$clArgs = @(
    "/nologo", "/c", "/TC", "/Zi", "/O2", "/MT", "/W4", "/WX",
    "/wd4201", "/wd4214", "/wd4996",
    "/Gy", "/GF", "/utf-8",
    "/D_ARM64_", "/DARM64", "/D_WIN64", "/D_CRT_SECURE_NO_WARNINGS",
    "/I$outDir",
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

Remove-Item $objPath,"$outDir\vc7_m3_wave3.hlsl","$outDir\*.dxbc","$outDir\vc7_m3_wave3_shaders_gen.h" -Force -ErrorAction SilentlyContinue
Write-ArtifactSummary -LiteralPaths @($exePath, $pdbPath)
Write-Host "=== BUILD SUCCESS: vc7_m3_video_test.exe ===" -ForegroundColor Green
