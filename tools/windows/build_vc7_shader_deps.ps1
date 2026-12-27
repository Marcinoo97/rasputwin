param(
    [switch]$RebuildDxbc,
    [switch]$RebuildMesa,
    [string]$DepsRoot = ""
)
$ErrorActionPreference = "Stop"

if (-not $DepsRoot) {
    if ($env:RASPUTWIN_DEPS) { $DepsRoot = $env:RASPUTWIN_DEPS }
    elseif (Test-Path "C:\RasPutWin_deps") { $DepsRoot = "C:\RasPutWin_deps" }
    else {
        $repoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
        $DepsRoot = Join-Path (Split-Path $repoRoot -Parent) "RasPutWin_deps"
    }
}

$clang     = "C:\Program Files\LLVM\bin\clang.exe"
$clangxx   = "C:\Program Files\LLVM\bin\clang++.exe"
$ninja     = (Get-Command ninja.exe).Source
$python    = (Get-Command python.exe).Source
$msvcRoot  = (Get-ChildItem "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC\*" | Sort-Object Name -Descending | Select-Object -First 1).FullName
$libExe    = "$msvcRoot\bin\Hostx64\arm64\lib.exe"
$kitInc    = "C:\Program Files (x86)\Windows Kits\10\Include\10.0.26100.0"

$outDir    = Join-Path $DepsRoot "out_arm64"
$dxbcSrc   = Join-Path $DepsRoot "dxbc-spirv"
$mesaSrc   = Join-Path $DepsRoot "mesa-26.3.2"
$dxbcBuild = Join-Path $DepsRoot "build_dxbc_arm64"
$mesaBuild = Join-Path $DepsRoot "build_mesa_arm64"
$mesaGen   = Join-Path $mesaBuild "gen"
$winCompat = Join-Path $mesaBuild "win_compat"

New-Item -ItemType Directory -Force -Path $DepsRoot, $outDir, $dxbcBuild, $mesaBuild, $mesaGen, $winCompat | Out-Null

$DxbcCommitSha         = "2ecf5bc90a18faf8ed54d2e54f5bb973fdfc445f"
$SpirvHeadersCommitSha = "c8ad050fcb29e42a2f57d9f59e97488f465c436d"
$MesaSha256            = "A517285DF253E605B5F5CB3ED600C2B2D44540E32CE46AA118D244BEC89B103D"

# 1. Fetch & verify pinned upstream sources (zero unpinned clones / unverified tarballs)
if (-not (Test-Path "$dxbcSrc\meson.build")) {
    Write-Host "=== Cloning dxbc-spirv (pinned $DxbcCommitSha) ===" -ForegroundColor Cyan
    & git clone https://github.com/doitsujin/dxbc-spirv.git $dxbcSrc
    if ($LASTEXITCODE -ne 0) { throw "git clone dxbc-spirv failed" }
}
$curDxbcSha = (& git -C $dxbcSrc rev-parse HEAD).Trim()
if ($LASTEXITCODE -ne 0) { throw "git rev-parse dxbc-spirv failed" }
if ($curDxbcSha -ne $DxbcCommitSha) {
    Write-Host "=== Checking out pinned dxbc-spirv $DxbcCommitSha (was $curDxbcSha) ===" -ForegroundColor Cyan
    & git -C $dxbcSrc fetch origin $DxbcCommitSha
    if ($LASTEXITCODE -ne 0) { throw "git fetch dxbc-spirv $DxbcCommitSha failed" }
    & git -C $dxbcSrc checkout --force $DxbcCommitSha
    if ($LASTEXITCODE -ne 0) { throw "git checkout dxbc-spirv $DxbcCommitSha failed" }
    $curDxbcSha = (& git -C $dxbcSrc rev-parse HEAD).Trim()
    if ($curDxbcSha -ne $DxbcCommitSha) { throw "dxbc-spirv SHA mismatch after checkout: $curDxbcSha" }
}
if (-not (Test-Path "$dxbcSrc\submodules\spirv_headers\include\spirv\unified1\spirv.hpp")) {
    & git -C $dxbcSrc submodule update --init --recursive
    if ($LASTEXITCODE -ne 0) { throw "git submodule update failed" }
}
$curSpvHdrSha = (& git -C "$dxbcSrc\submodules\spirv_headers" rev-parse HEAD).Trim()
if ($LASTEXITCODE -ne 0 -or $curSpvHdrSha -ne $SpirvHeadersCommitSha) {
    Write-Host "=== Syncing pinned SPIRV-Headers submodule ($SpirvHeadersCommitSha) ===" -ForegroundColor Cyan
    & git -C $dxbcSrc submodule update --init --recursive
    if ($LASTEXITCODE -ne 0) { throw "git submodule update failed" }
    $curSpvHdrSha = (& git -C "$dxbcSrc\submodules\spirv_headers" rev-parse HEAD).Trim()
    if ($curSpvHdrSha -ne $SpirvHeadersCommitSha) {
        throw "SPIRV-Headers SHA mismatch: expected $SpirvHeadersCommitSha, got $curSpvHdrSha"
    }
}
Write-Host "Verified pinned dxbc-spirv=$curDxbcSha, SPIRV-Headers=$curSpvHdrSha" -ForegroundColor Green

$tarball = Join-Path $DepsRoot "mesa-26.3.2.tar.xz"
if (-not (Test-Path $tarball)) {
    Write-Host "=== Downloading mesa-26.3.2.tar.xz ===" -ForegroundColor Cyan
    & curl.exe -fL --retry 3 -o $tarball "https://archive.mesa3d.org/mesa-26.3.2.tar.xz"
    if ($LASTEXITCODE -ne 0) { throw "curl mesa failed" }
}
$actualMesaSha = (Get-FileHash -Algorithm SHA256 $tarball).Hash.ToUpperInvariant()
if ($actualMesaSha -ne $MesaSha256) {
    throw "FATAL: mesa-26.3.2.tar.xz SHA-256 mismatch! Expected $MesaSha256, got $actualMesaSha"
}
Write-Host "Verified mesa-26.3.2.tar.xz SHA-256=$actualMesaSha" -ForegroundColor Green

if (-not (Test-Path "$mesaSrc\src\broadcom\compiler\v3d_compiler.h") -or -not (Test-Path "$mesaSrc\src\gallium\auxiliary\util\u_helpers.h")) {
    Write-Host "=== Extracting mesa-26.3.2 compiler, broadcom & gallium util headers ===" -ForegroundColor Cyan
    & C:\Windows\System32\tar.exe -xf $tarball -C $DepsRoot `
        mesa-26.3.2/VERSION mesa-26.3.2/include mesa-26.3.2/bin `
        mesa-26.3.2/src/c11 mesa-26.3.2/src/util mesa-26.3.2/src/compiler `
        mesa-26.3.2/src/broadcom mesa-26.3.2/src/gallium/drivers/v3d `
        mesa-26.3.2/src/gallium/include mesa-26.3.2/src/gallium/auxiliary/util `
        mesa-26.3.2/src/vulkan/util
    if ($LASTEXITCODE -ne 0) { throw "tar extract mesa failed" }
}

function Escape-Ninja([string]$p) {
    return $p.Replace('\', '/').Replace(':', '$:').Replace(' ', '$ ')
}
function Quote-Cmd([string]$p) {
    return "`"$p`""
}

$sysInc = @(
    "-isystem", (Quote-Cmd "$msvcRoot\include"),
    "-isystem", (Quote-Cmd "$kitInc\ucrt"),
    "-isystem", (Quote-Cmd "$kitInc\um"),
    "-isystem", (Quote-Cmd "$kitInc\shared")
) -join " "

# =============================================================================
# PART A: Build libdxbc_spirv_arm64.lib (MIT, C++17, -fno-exceptions, /MT)
# =============================================================================
$dxbcLib = Join-Path $outDir "libdxbc_spirv_arm64.lib"
if ($RebuildDxbc -or -not (Test-Path $dxbcLib)) {
    Write-Host "=== [A] Building libdxbc_spirv_arm64.lib ===" -ForegroundColor Cyan
    $dxbcFiles = @(
        "dxbc/dxbc_api.cpp", "dxbc/dxbc_container.cpp", "dxbc/dxbc_converter.cpp",
        "dxbc/dxbc_disasm.cpp", "dxbc/dxbc_interface.cpp", "dxbc/dxbc_io_map.cpp",
        "dxbc/dxbc_parser.cpp", "dxbc/dxbc_registers.cpp", "dxbc/dxbc_resources.cpp",
        "dxbc/dxbc_signature.cpp", "dxbc/dxbc_types.cpp",
        "spirv/spirv_builder.cpp", "spirv/spirv_mapping.cpp",
        "ir/ir.cpp", "ir/ir_builder.cpp", "ir/ir_disasm.cpp", "ir/ir_divergence.cpp",
        "ir/ir_dominance.cpp", "ir/ir_legalize.cpp", "ir/ir_serialize.cpp", "ir/ir_utils.cpp",
        "ir/passes/ir_pass_arithmetic.cpp", "ir/passes/ir_pass_buffer_indexing.cpp",
        "ir/passes/ir_pass_buffer_kind.cpp", "ir/passes/ir_pass_cfg_cleanup.cpp",
        "ir/passes/ir_pass_cfg_convert.cpp", "ir/passes/ir_pass_conditions.cpp",
        "ir/passes/ir_pass_cse.cpp", "ir/passes/ir_pass_derivative.cpp",
        "ir/passes/ir_pass_descriptor_indexing.cpp", "ir/passes/ir_pass_eval.cpp",
        "ir/passes/ir_pass_function.cpp", "ir/passes/ir_pass_lower_consume.cpp",
        "ir/passes/ir_pass_lower_io.cpp", "ir/passes/ir_pass_lower_min16.cpp",
        "ir/passes/ir_pass_propagate_resource_types.cpp", "ir/passes/ir_pass_propagate_types.cpp",
        "ir/passes/ir_pass_remove_unused.cpp", "ir/passes/ir_pass_scalarize.cpp",
        "ir/passes/ir_pass_scratch.cpp", "ir/passes/ir_pass_ssa.cpp", "ir/passes/ir_pass_sync.cpp",
        "util/util_float16.cpp", "util/util_log.cpp", "util/util_md5.cpp", "util/util_swizzle.cpp"
    )
    $dxbcFlags = "--target=aarch64-pc-windows-msvc -std=c++17 -O2 -DNDEBUG -D_MT -fms-runtime-lib=static -fno-exceptions -DWIN32 -D_WIN32 -DNOMINMAX -DWIN32_LEAN_AND_MEAN -DDXBC_SPV_ENABLE_SM5 -DDXBC_SPV_ENABLE_SPIRV -Wno-unused-parameter -Wno-missing-field-initializers -I`"$dxbcSrc`" -I`"$dxbcSrc\submodules\spirv_headers\include`" $sysInc"

    $nLines = New-Object System.Collections.Generic.List[string]
    $nLines.Add("rule cxx")
    $nLines.Add("  command = `"$clangxx`" $dxbcFlags -c `$in -o `$out")
    $nLines.Add("  description = CXX `$out")
    $nLines.Add("")
    $dxbcObjs = New-Object System.Collections.Generic.List[string]
    foreach ($rel in $dxbcFiles) {
        $src = Join-Path $dxbcSrc $rel.Replace('/', '\')
        $objName = $rel.Replace('/', '_').Replace('.cpp', '.obj')
        $obj = Join-Path $dxbcBuild $objName
        $dxbcObjs.Add($obj)
        $nLines.Add("build $(Escape-Ninja $obj): cxx $(Escape-Ninja $src)")
    }
    $nFile = Join-Path $dxbcBuild "build.ninja"
    [System.IO.File]::WriteAllLines($nFile, $nLines)
    & $ninja -k 20 -f $nFile
    if ($LASTEXITCODE -ne 0) { throw "ninja dxbc-spirv failed ($LASTEXITCODE)" }

    $rsp = Join-Path $dxbcBuild "lib.rsp"
    [System.IO.File]::WriteAllLines($rsp, ($dxbcObjs | ForEach-Object { "`"$_`"" }))
    & $libExe /NOLOGO /MACHINE:ARM64 "/OUT:$dxbcLib" "@$rsp"
    if ($LASTEXITCODE -ne 0) { throw "lib.exe dxbc-spirv failed ($LASTEXITCODE)" }
    Write-Host "Built $dxbcLib" -ForegroundColor Green
}

# =============================================================================
# PART B: Mesa 26.3.2 Codegen + libmesa_v3d71_arm64.lib (MIT, /MT)
# =============================================================================
$mesaLib = Join-Path $outDir "libmesa_v3d71_arm64.lib"
if ($RebuildMesa -or -not (Test-Path $mesaLib)) {
    Write-Host "=== [B1] Running Mesa 26.3.2 Python Codegen ===" -ForegroundColor Cyan
    $genDirs = @(
        "$mesaGen\src\util\format",
        "$mesaGen\src\compiler\nir",
        "$mesaGen\src\compiler\spirv",
        "$mesaGen\src\broadcom\cle",
        "$mesaGen\src\broadcom\compiler"
    )
    foreach ($gd in $genDirs) { New-Item -ItemType Directory -Force -Path $gd | Out-Null }

    function Run-GenCapture([string[]]$PyArgs, [string]$OutFile) {
        if (-not (Test-Path $OutFile) -or $RebuildMesa) {
            Write-Host "  gen -> $OutFile"
            $oldEnc = [Console]::OutputEncoding
            [Console]::OutputEncoding = [System.Text.Encoding]::UTF8
            $txt = & $python @PyArgs
            $rc = $LASTEXITCODE
            [Console]::OutputEncoding = $oldEnc
            if ($rc -ne 0) { throw "Python codegen failed for $OutFile ($rc)" }
            [System.IO.File]::WriteAllText($OutFile, ($txt -join "`n") + "`n", [System.Text.UTF8Encoding]::new($false))
        }
    }
    function Run-GenDirect([string[]]$PyArgs, [string]$OutFile) {
        if (-not (Test-Path $OutFile) -or $RebuildMesa) {
            Write-Host "  gen -> $OutFile"
            & $python @PyArgs
            if ($LASTEXITCODE -ne 0) { throw "Python codegen failed for $OutFile ($LASTEXITCODE)" }
        }
    }

    # Util & Format
    Run-GenCapture @("$mesaSrc\src\util\format\u_format_table.py", "$mesaSrc\src\util\format\u_format.yaml", "--enums")  "$mesaGen\src\util\format\u_format_gen.h"
    Run-GenCapture @("$mesaSrc\src\util\format\u_format_table.py", "$mesaSrc\src\util\format\u_format.yaml", "--header") "$mesaGen\src\util\format\u_format_pack.h"
    Run-GenCapture @("$mesaSrc\src\util\format\u_format_table.py", "$mesaSrc\src\util\format\u_format.yaml")             "$mesaGen\src\util\format\u_format_table.c"
    Run-GenCapture @("$mesaSrc\src\util\format_srgb.py")                                                                 "$mesaGen\src\util\format_srgb.c"
    Run-GenCapture @("$mesaSrc\src\util\process_shader_stats.py", "$mesaSrc\src\util\shader_stats.rnc", "$mesaSrc\src\util\shader_stats.xml") "$mesaGen\src\util\shader_stats.h"
    Run-GenDirect  @("$mesaSrc\src\util\driconf_static.py", "$mesaSrc\src\util\00-mesa-defaults.conf", "$mesaGen\src\util\driconf_static.h")  "$mesaGen\src\util\driconf_static.h"

    # Compiler common
    Run-GenDirect  @("$mesaSrc\src\compiler\builtin_types_h.py", "$mesaGen\src\compiler\builtin_types.h")                "$mesaGen\src\compiler\builtin_types.h"
    Run-GenDirect  @("$mesaSrc\src\compiler\builtin_types_c.py", "$mesaGen\src\compiler\builtin_types.c")                "$mesaGen\src\compiler\builtin_types.c"
    Run-GenCapture @("$mesaSrc\src\compiler\glsl\ir_expression_operation.py", "enum")                                    "$mesaGen\src\compiler\ir_expression_operation.h"

    # NIR
    Run-GenCapture @("$mesaSrc\src\compiler\nir\nir_builder_opcodes_h.py")                                               "$mesaGen\src\compiler\nir\nir_builder_opcodes.h"
    Run-GenCapture @("$mesaSrc\src\compiler\nir\nir_constant_expressions.py")                                            "$mesaGen\src\compiler\nir\nir_constant_expressions.c"
    Run-GenCapture @("$mesaSrc\src\compiler\nir\nir_opcodes_h.py")                                                       "$mesaGen\src\compiler\nir\nir_opcodes.h"
    Run-GenCapture @("$mesaSrc\src\compiler\nir\nir_opcodes_c.py")                                                       "$mesaGen\src\compiler\nir\nir_opcodes.c"
    Run-GenDirect  @("$mesaSrc\src\compiler\nir\nir_opt_algebraic.py", "--out", "$mesaGen\src\compiler\nir\nir_opt_algebraic.c") "$mesaGen\src\compiler\nir\nir_opt_algebraic.c"
    Run-GenDirect  @("$mesaSrc\src\compiler\nir\nir_intrinsics_h.py", "--out", "$mesaGen\src\compiler\nir\nir_intrinsics.h")     "$mesaGen\src\compiler\nir\nir_intrinsics.h"
    Run-GenDirect  @("$mesaSrc\src\compiler\nir\nir_intrinsics_indices_h.py", "--out", "$mesaGen\src\compiler\nir\nir_intrinsics_indices.h") "$mesaGen\src\compiler\nir\nir_intrinsics_indices.h"
    Run-GenDirect  @("$mesaSrc\src\compiler\nir\nir_intrinsics_c.py", "--out", "$mesaGen\src\compiler\nir\nir_intrinsics.c")     "$mesaGen\src\compiler\nir\nir_intrinsics.c"

    # SPIR-V -> NIR
    Run-GenDirect  @("$mesaSrc\src\compiler\spirv\vtn_gather_types_c.py", "$mesaSrc\src\compiler\spirv\spirv.core.grammar.json", "$mesaGen\src\compiler\spirv\vtn_gather_types.c") "$mesaGen\src\compiler\spirv\vtn_gather_types.c"
    Run-GenDirect  @("$mesaSrc\src\compiler\spirv\spirv_info_gen.py", "--json", "$mesaSrc\src\compiler\spirv\spirv.core.grammar.json", "--out-h", "$mesaGen\src\compiler\spirv\spirv_info.h", "--out-c", "$mesaGen\src\compiler\spirv\spirv_info.c") "$mesaGen\src\compiler\spirv\spirv_info.c"
    Run-GenDirect  @("$mesaSrc\src\compiler\spirv\vtn_generator_ids_h.py", "$mesaSrc\src\compiler\spirv\spir-v.xml", "$mesaGen\src\compiler\spirv\vtn_generator_ids.h") "$mesaGen\src\compiler\spirv\vtn_generator_ids.h"

    # Broadcom V3D 42 & 71 CLE + Algebraic
    Run-GenCapture @("$mesaSrc\src\broadcom\cle\gen_pack_header.py", "$mesaSrc\src\broadcom\cle\v3d_packet.xml", "42")   "$mesaGen\src\broadcom\cle\v3d_packet_v42_pack.h"
    Run-GenCapture @("$mesaSrc\src\broadcom\cle\gen_pack_header.py", "$mesaSrc\src\broadcom\cle\v3d_packet.xml", "71")   "$mesaGen\src\broadcom\cle\v3d_packet_v71_pack.h"
    Run-GenCapture @("$mesaSrc\src\broadcom\compiler\v3d_nir_lower_algebraic.py", "-p", "$mesaSrc\src\compiler\nir")     "$mesaGen\src\broadcom\compiler\v3d_nir_lower_algebraic.c"

    # Minimal Win32 compat stubs for POSIX-only includes in broadcom/util
    [System.IO.File]::WriteAllText("$winCompat\unistd.h", "#pragma once`n#include <io.h>`n#include <process.h>`n", [System.Text.UTF8Encoding]::new($false))
    [System.IO.File]::WriteAllText("$winCompat\strings.h", "#pragma once`n#include <string.h>`n#define strcasecmp _stricmp`n#define strncasecmp _strnicmp`n", [System.Text.UTF8Encoding]::new($false))
    [System.IO.File]::WriteAllText("$winCompat\xf86drm.h", "#pragma once`nstatic inline int drmIoctl(int fd, unsigned long request, void *arg) { (void)fd; (void)request; (void)arg; return -1; }`n", [System.Text.UTF8Encoding]::new($false))

    Write-Host "=== [B2] Collecting Mesa 26.3.2 source lists ===" -ForegroundColor Cyan
    $cFiles = New-Object System.Collections.Generic.List[string]
    $cppFiles = New-Object System.Collections.Generic.List[string]

    # c11 Windows threads/time
    $cFiles.Add("$mesaSrc\src\c11\impl\threads_win32.c")
    $cFiles.Add("$mesaSrc\src\c11\impl\threads_win32_tls_callback.cpp") # handled below if .cpp
    $cFiles.Remove("$mesaSrc\src\c11\impl\threads_win32_tls_callback.cpp") | Out-Null
    if (Test-Path "$mesaSrc\src\c11\impl\time.c") { $cFiles.Add("$mesaSrc\src\c11\impl\time.c") }

    # util core (exclude POSIX-only/disk-cache/fossilize/socket/astc-not-needed? keep clean Win32-safe set)
    $utilCore = @(
        "bitscan.c", "blob.c", "cnd_monotonic.c", "crc32.c", "dag.c", "double.c",
        "fast_idiv_by_const.c", "float8.c", "half_float.c", "hash_table.c", "helpers.c",
        "log.c", "lut.c", "memstream.c", "mesa-blake3.c", "os_file.c", "os_misc.c",
        "os_time.c", "pb_slab.c", "ralloc.c", "rand_xor.c", "range_minimum_query.c",
        "rb_tree.c", "register_allocate.c", "rgtc.c", "rwlock.c", "set.c",
        "simple_mtx.c", "slab.c", "softfloat.c", "sparse_array.c", "string_buffer.c",
        "strndup.c", "strtod.c", "u_atomic.c", "u_call_once.c", "u_cpu_detect.c",
        "u_debug.c", "u_debug_stack.c", "u_dynarray.c", "u_hash_table.c", "u_idalloc.c",
        "u_math.c", "u_mm.c", "u_printf.c", "u_process.c", "u_queue.c", "u_range_remap.c",
        "u_string.c", "u_thread.c", "u_vector.c", "u_worklist.c", "mesa-sha1.c",
        "sha1/sha1.c", "cache_ops_null.c", "u_dl.c",
        "blake3/blake3.c", "blake3/blake3_dispatch.c", "blake3/blake3_portable.c",
        "format/u_format.c", "format/u_format_bptc.c", "format/u_format_etc.c",
        "format/u_format_fxt1.c", "format/u_format_latc.c", "format/u_format_other.c",
        "format/u_format_rgtc.c", "format/u_format_s3tc.c", "format/u_format_unpack_neon.c",
        "format/u_format_yuv.c", "format/u_format_zs.c"
    )
    foreach ($u in $utilCore) {
        $fp = Join-Path "$mesaSrc\src\util" $u.Replace('/', '\')
        if (Test-Path $fp) { $cFiles.Add($fp) }
    }
    if (Test-Path "$mesaSrc\src\util\u_qsort.cpp") { $cppFiles.Add("$mesaSrc\src\util\u_qsort.cpp") }
    $cFiles.Add("$mesaGen\src\util\format_srgb.c")
    $cFiles.Add("$mesaGen\src\util\format\u_format_table.c")

    # compiler common
    $cFiles.Add("$mesaSrc\src\compiler\glsl_types.c")
    $cFiles.Add("$mesaSrc\src\compiler\shader_enums.c")
    $cFiles.Add("$mesaGen\src\compiler\builtin_types.c")

    # NIR: all .c in src/compiler/nir except tests/stubs
    Get-ChildItem "$mesaSrc\src\compiler\nir" -File -Filter "*.c" | Where-Object {
        $_.Name -notin @("nir_stub.c", "nir_opt_algebraic_pattern_test.c")
    } | ForEach-Object { $cFiles.Add($_.FullName) }
    $cFiles.Add("$mesaGen\src\compiler\nir\nir_constant_expressions.c")
    $cFiles.Add("$mesaGen\src\compiler\nir\nir_opcodes.c")
    $cFiles.Add("$mesaGen\src\compiler\nir\nir_opt_algebraic.c")
    $cFiles.Add("$mesaGen\src\compiler\nir\nir_intrinsics.c")

    # SPIR-V -> NIR (from src/compiler/spirv/meson.build)
    $spvFiles = @(
        "gl_spirv.c", "spirv_to_nir.c", "vtn_alu.c", "vtn_amd.c", "vtn_cfg.c",
        "vtn_cmat.c", "vtn_constants.c", "vtn_debug.c", "vtn_glsl450.c",
        "vtn_opencl.c", "vtn_structured_cfg.c", "vtn_subgroup.c", "vtn_variables.c"
    )
    foreach ($sf in $spvFiles) {
        $fp = Join-Path "$mesaSrc\src\compiler\spirv" $sf
        if (Test-Path $fp) { $cFiles.Add($fp) }
    }
    $cFiles.Add("$mesaGen\src\compiler\spirv\spirv_info.c")
    $cFiles.Add("$mesaGen\src\compiler\spirv\vtn_gather_types.c")

    # Broadcom QPU + Compiler + Common
    foreach ($bf in @(
        "qpu\qpu_disasm.c", "qpu\qpu_instr.c", "qpu\qpu_pack.c",
        "common\v3d_debug.c", "common\v3d_tiling.c", "common\v3d_util.c",
        "compiler\nir_to_vir.c", "compiler\vir.c", "compiler\vir_dump.c",
        "compiler\vir_live_variables.c", "compiler\vir_opt_alu.c",
        "compiler\vir_opt_constant_alu.c", "compiler\vir_opt_copy_propagate.c",
        "compiler\vir_opt_dead_code.c", "compiler\vir_opt_redundant_flags.c",
        "compiler\vir_opt_redundant_setnnmode.c", "compiler\vir_opt_small_immediates.c",
        "compiler\vir_register_allocate.c", "compiler\vir_to_qpu.c",
        "compiler\qpu_schedule.c", "compiler\qpu_validate.c", "compiler\v3d_tex.c",
        "compiler\v3d_nir_lower_blend.c", "compiler\v3d_nir_lower_io.c",
        "compiler\v3d_nir_lower_image_load_store.c", "compiler\v3d_nir_lower_line_smooth.c",
        "compiler\v3d_nir_lower_load_store_bitsize.c", "compiler\v3d_nir_lower_logic_ops.c",
        "compiler\v3d_nir_lower_null_descriptors.c", "compiler\v3d_nir_lower_scratch.c",
        "compiler\v3d_nir_lower_txf_ms.c", "compiler\v3d_nir_lower_load_output.c",
        "compiler\v3d_packing.c"
    )) {
        $fp = Join-Path "$mesaSrc\src\broadcom" $bf
        if (Test-Path $fp) { $cFiles.Add($fp) }
    }
    $cFiles.Add("$mesaGen\src\broadcom\compiler\v3d_nir_lower_algebraic.c")

    Write-Host ("  Compiling " + $cFiles.Count + " C files + " + $cppFiles.Count + " C++ files via ninja...") -ForegroundColor Cyan

    $mesaInc = @(
        "-I`"$mesaGen\src\util`"",
        "-I`"$mesaGen\src\util\format`"",
        "-I`"$mesaGen\src\compiler`"",
        "-I`"$mesaGen\src\compiler\nir`"",
        "-I`"$mesaGen\src\compiler\spirv`"",
        "-I`"$mesaGen\src\broadcom`"",
        "-I`"$mesaGen\src\broadcom\cle`"",
        "-I`"$mesaGen\src\broadcom\compiler`"",
        "-I`"$mesaGen\src`"",
        "-I`"$mesaSrc\include`"",
        "-I`"$mesaSrc\src`"",
        "-I`"$mesaSrc\src\util`"",
        "-I`"$mesaSrc\src\util\format`"",
        "-I`"$mesaSrc\src\compiler`"",
        "-I`"$mesaSrc\src\compiler\nir`"",
        "-I`"$mesaSrc\src\compiler\spirv`"",
        "-I`"$mesaSrc\src\broadcom`"",
        "-I`"$mesaSrc\src\broadcom\cle`"",
        "-I`"$mesaSrc\src\broadcom\compiler`"",
        "-I`"$mesaSrc\src\gallium\include`"",
        "-I`"$mesaSrc\src\gallium\auxiliary`"",
        "-I`"$winCompat`""
    ) -join " "

    $mesaDefs = @(
        "-O2", "-DNDEBUG", "-D_MT", "-fms-runtime-lib=static", "-DBLAKE3_USE_NEON=0",
        "-DWIN32", "-D_WIN32", "-D_WINDOWS", "-D_CRT_SECURE_NO_WARNINGS", "-D_CRT_NONSTDC_NO_DEPRECATE",
        "-DNOMINMAX", "-DWIN32_LEAN_AND_MEAN",
        "-DPACKAGE_VERSION=\`"26.3.2\`"", "-DPACKAGE_BUGREPORT=\`"rasputwin\`"",
        "-DMESA_DEBUG=0", "-DUSE_V3D_SIMULATOR=0", "-DV3D_BUILD_NEON",
        "-DHAVE_STRUCT_TIMESPEC", "-DHAVE_WINDOWS_PLATFORM", "-DDETECT_OS_WINDOWS=1",
        "-D__STDC_CONSTANT_MACROS", "-D__STDC_FORMAT_MACROS", "-D__STDC_LIMIT_MACROS",
        "-D_USE_MATH_DEFINES", "-DHAVE_ENDIAN_H=0", "-DHAVE_SYS_SYSMACROS_H=0",
        "-DHAVE_QSORT_S", "-DHAVE_TIMESPEC_GET", "-DHAVE_STRTOD_L=0",
        "-Wno-everything"
    ) -join " "

    $nLines = New-Object System.Collections.Generic.List[string]
    $nLines.Add("rule cc")
    $nLines.Add("  command = `"$clang`" --target=aarch64-pc-windows-msvc -std=gnu11 $mesaDefs $mesaInc $sysInc -c `$in -o `$out")
    $nLines.Add("  description = CC `$out")
    $nLines.Add("rule cxx")
    $nLines.Add("  command = `"$clangxx`" --target=aarch64-pc-windows-msvc -std=c++17 -fno-exceptions $mesaDefs $mesaInc $sysInc -c `$in -o `$out")
    $nLines.Add("  description = CXX `$out")
    $nLines.Add("")

    $objDir = Join-Path $mesaBuild "obj"
    New-Item -ItemType Directory -Force -Path $objDir | Out-Null
    $mesaObjs = New-Object System.Collections.Generic.List[string]
    $idx = 0
    foreach ($f in $cFiles) {
        $idx++
        $base = [System.IO.Path]::GetFileNameWithoutExtension($f)
        $obj = Join-Path $objDir ("{0:D3}_{1}.obj" -f $idx, $base)
        $mesaObjs.Add($obj)
        $nLines.Add("build $(Escape-Ninja $obj): cc $(Escape-Ninja $f)")
    }
    foreach ($f in $cppFiles) {
        $idx++
        $base = [System.IO.Path]::GetFileNameWithoutExtension($f)
        $obj = Join-Path $objDir ("{0:D3}_{1}.obj" -f $idx, $base)
        $mesaObjs.Add($obj)
        $nLines.Add("build $(Escape-Ninja $obj): cxx $(Escape-Ninja $f)")
    }

    $nFile = Join-Path $mesaBuild "build.ninja"
    [System.IO.File]::WriteAllLines($nFile, $nLines)
    & $ninja -k 20 -f $nFile
    if ($LASTEXITCODE -ne 0) { throw "ninja mesa v3d71 failed ($LASTEXITCODE)" }

    $rsp = Join-Path $mesaBuild "lib.rsp"
    [System.IO.File]::WriteAllLines($rsp, ($mesaObjs | ForEach-Object { "`"$_`"" }))
    & $libExe /NOLOGO /MACHINE:ARM64 "/OUT:$mesaLib" "@$rsp"
    if ($LASTEXITCODE -ne 0) { throw "lib.exe mesa v3d71 failed ($LASTEXITCODE)" }
    Write-Host "Built $mesaLib" -ForegroundColor Green
}

Get-ChildItem $outDir | Select-Object Name, Length, LastWriteTime | Format-Table -AutoSize
Write-Host "=== SHADER DEPS BUILD SUCCESS ===" -ForegroundColor Green
