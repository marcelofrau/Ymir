<#
.SYNOPSIS
    Compiles and runs host-side C++ unit tests for Ymir's Xbox/UWP port code (no UWP/WinRT or full desktop build required).
.PARAMETER Coverage
    Enables LLVM source-based coverage instrumentation and prints an llvm-cov report.
#>
[CmdletBinding()]
param(
    [switch]$Coverage
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$srcRoot  = Join-Path $repoRoot 'apps\ymir-sdl3\src'
$testRoot = Join-Path $repoRoot 'tests\ymir-sdl3-tests'
$shimDir  = Join-Path $testRoot 'standalone_catch2'
$outDir   = Join-Path $repoRoot 'out\host-tests'
New-Item -ItemType Directory -Force -Path $outDir | Out-Null
Remove-Item "$outDir\*.profraw", "$outDir\*.profdata" -ErrorAction SilentlyContinue

function Find-LlvmDir {
    $candidates = @(
        "$env:ProgramFiles\Microsoft Visual Studio\18\Enterprise\VC\Tools\Llvm\x64\bin",
        "$env:ProgramFiles\Microsoft Visual Studio\18\Community\VC\Tools\Llvm\x64\bin",
        "$env:ProgramFiles\Microsoft Visual Studio\18\BuildTools\VC\Tools\Llvm\x64\bin",
        "$env:ProgramFiles\LLVM\bin",
        "$env:ProgramFiles\Microsoft Visual Studio\2022\Enterprise\VC\Tools\Llvm\x64\bin",
        "$env:ProgramFiles\Microsoft Visual Studio\2022\Community\VC\Tools\Llvm\x64\bin",
        "$env:ProgramFiles\Microsoft Visual Studio\2022\BuildTools\VC\Tools\Llvm\x64\bin"
    )
    $cmd = Get-Command 'clang++' -ErrorAction SilentlyContinue
    if ($cmd) { $candidates += (Split-Path -Parent $cmd.Source) }
    foreach ($dir in $candidates) {
        if ($dir -and (Test-Path (Join-Path $dir 'clang++.exe')) -and
            (-not $Coverage -or ((Test-Path (Join-Path $dir 'llvm-profdata.exe')) -and (Test-Path (Join-Path $dir 'llvm-cov.exe'))))) {
            return $dir
        }
    }
    throw 'Matching LLVM toolchain (clang++, llvm-profdata, llvm-cov) not found'
}

function Find-TomlInclude {
    $globs = @(
        (Join-Path $repoRoot 'vcpkg\packages\tomlplusplus_*\include'),
        (Join-Path $repoRoot 'build\*\vcpkg_installed\*\include')
    )
    foreach ($g in $globs) {
        $match = Get-ChildItem -Path $g -Directory -ErrorAction SilentlyContinue | Where-Object {
            Test-Path (Join-Path $_.FullName 'toml++\toml.hpp')
        } | Select-Object -First 1
        if ($match) { return $match.FullName }
    }
    return $null
}

$llvmDir = Find-LlvmDir
$clang   = Join-Path $llvmDir 'clang++.exe'
$clangC  = Join-Path $llvmDir 'clang.exe'

# Pre-compile stb_vorbis.c once (C translation unit) for audio_decoders_tests
$stbDir   = Join-Path $repoRoot 'vendor\stb\stb'
$drInc    = Join-Path $repoRoot 'vendor\dr_libs\include'
$vorbisObj = Join-Path $outDir 'stb_vorbis.obj'
& $clangC -O1 -Wno-everything -c (Join-Path $stbDir 'stb_vorbis.c') -o $vorbisObj
if ($LASTEXITCODE -ne 0) { throw 'Failed to compile stb_vorbis.c' }

$codecsObj = Join-Path $outDir 'audio_codecs_impl.obj'
& $clang -std=c++20 -O1 -D_ALLOW_COMPILER_AND_STL_VERSION_MISMATCH -Wno-everything "-I$drInc" -c (Join-Path $shimDir 'audio_codecs_impl.cpp') -o $codecsObj
if ($LASTEXITCODE -ne 0) { throw 'Failed to compile audio_codecs_impl.cpp' }

$suites = @(
    @{ Name = 'protocol_parse';      Sources = @('tests\ymir-sdl3-tests\src\platform\uwp\protocol_parse_tests.cpp'); Extra = @(); Objs = @() },
    @{ Name = 'rest_probe_helpers';  Sources = @('tests\ymir-sdl3-tests\src\platform\uwp\rest_probe_helpers_tests.cpp'); Extra = @(); Objs = @() },
    @{ Name = 'cover_cache_helpers'; Sources = @('tests\ymir-sdl3-tests\src\platform\uwp\shell\cover_cache_helpers_tests.cpp'); Extra = @(); Objs = @() },
    @{ Name = 'audio_cube';          Sources = @('tests\ymir-sdl3-tests\src\platform\uwp\shell\audio_cube_tests.cpp', 'apps\ymir-sdl3\src\platform\uwp\shell\audio_cube.cpp', 'apps\ymir-sdl3\src\platform\uwp\shell\quad_mesh.cpp'); Extra = @(); Objs = @() },
    @{ Name = 'dot_matrix';          Sources = @('tests\ymir-sdl3-tests\src\platform\uwp\shell\dot_matrix_tests.cpp', 'apps\ymir-sdl3\src\platform\uwp\shell\dot_matrix.cpp'); Extra = @(); Objs = @() },
    @{ Name = 'layout';              Sources = @('tests\ymir-sdl3-tests\src\platform\uwp\shell\layout_tests.cpp', 'apps\ymir-sdl3\src\platform\uwp\shell\layout.cpp'); Extra = @(); Objs = @() },
    @{ Name = 'marquee';             Sources = @('tests\ymir-sdl3-tests\src\platform\uwp\shell\marquee_tests.cpp', 'apps\ymir-sdl3\src\platform\uwp\shell\marquee.cpp'); Extra = @(); Objs = @() },
    @{ Name = 'quad_mesh';           Sources = @('tests\ymir-sdl3-tests\src\platform\uwp\shell\quad_mesh_tests.cpp', 'apps\ymir-sdl3\src\platform\uwp\shell\quad_mesh.cpp'); Extra = @(); Objs = @() },
    @{ Name = 'starfield';           Sources = @('tests\ymir-sdl3-tests\src\platform\uwp\shell\starfield_tests.cpp', 'apps\ymir-sdl3\src\platform\uwp\shell\starfield.cpp'); Extra = @(); Objs = @() },
    @{ Name = 'audio_decoders';      Sources = @('tests\ymir-sdl3-tests\src\platform\uwp\shell\audio_decoders_tests.cpp', 'apps\ymir-sdl3\src\platform\uwp\shell\audio_decoders.cpp'); Extra = @("-I$drInc", "-I$stbDir", '-DSTB_VORBIS_HEADER_ONLY'); Objs = @($vorbisObj, $codecsObj) }
)

$tomlInc = Find-TomlInclude
if ($tomlInc) {
    $suites += @{
        Name    = 'shell_config'
        Sources = @('tests\ymir-sdl3-tests\src\platform\uwp\shell\shell_config_tests.cpp', 'apps\ymir-sdl3\src\platform\uwp\shell\shell_config.cpp')
        Extra   = @("-I$tomlInc", '-DTOML_EXCEPTIONS=0')
        Objs    = @()
    }
} else {
    Write-Host 'Note: toml++ headers not found locally; skipping shell_config standalone suite (runs in CMake/vcpkg builds).' -ForegroundColor Yellow
}

$exes = @()
$profraws = @()
foreach ($s in $suites) {
    $exe = Join-Path $outDir "$($s.Name).exe"
    $args = @(
        '-std=c++20', '-UNDEBUG', '-DCATCH_SHIM_DEFINE_MAIN',
        '-D_ALLOW_COMPILER_AND_STL_VERSION_MISMATCH',
        '-Wno-everything',
        "-I$shimDir",
        "-I$srcRoot"
    )
    if ($Coverage) { $args += @('-fprofile-instr-generate', '-fcoverage-mapping') }
    $args += $s.Extra
    foreach ($rel in $s.Sources) { $args += (Join-Path $repoRoot $rel) }
    $args += $s.Objs
    $args += @('-o', $exe)

    Write-Host "==> Compiling $($s.Name)" -ForegroundColor Cyan
    & $clang @args
    if ($LASTEXITCODE -ne 0) { throw "Compilation failed for $($s.Name)" }
    $exes += $exe

    $profraw = Join-Path $outDir "$($s.Name).profraw"
    if ($Coverage) { $env:LLVM_PROFILE_FILE = $profraw; $profraws += $profraw }
    & $exe
    if ($LASTEXITCODE -ne 0) { throw "Test failed: $($s.Name)" }
}

if ($Coverage -and $profraws.Count -gt 0) {
    Remove-Item Env:\LLVM_PROFILE_FILE -ErrorAction SilentlyContinue
    $profdata = Join-Path $outDir 'ymir-uwp-tests.profdata'
    & (Join-Path $llvmDir 'llvm-profdata.exe') merge -sparse @profraws -o $profdata
    if ($LASTEXITCODE -ne 0) { throw 'llvm-profdata merge failed' }

    $objArgs = @()
    for ($i = 0; $i -lt $exes.Count; $i++) {
        if ($i -gt 0) { $objArgs += '-object' }
        $objArgs += $exes[$i]
    }
    Write-Host "`n=== Ymir UWP Port Unit Test Coverage ===" -ForegroundColor Green
    & (Join-Path $llvmDir 'llvm-cov.exe') report @objArgs "-instr-profile=$profdata" `
        --ignore-filename-regex='tests\\|vendor\\|vcpkg\\|Program Files|Windows Kits'
    if ($LASTEXITCODE -ne 0) { throw 'llvm-cov report failed' }
}

Write-Host "`nAll $($suites.Count) Ymir UWP unit test suites PASSED." -ForegroundColor Green
