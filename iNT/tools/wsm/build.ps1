#requires -Version 7.0
# SPDX-License-Identifier: GPL-3.0-only
[CmdletBinding()]
param(
    [ValidateRange(1, 32)][int]$Jobs = 2,
    [string]$RustBin,
    [string]$CargoHome,
    [switch]$WsmFork,
    [switch]$JitAuth,
    [switch]$PhaseTiming
)
$ErrorActionPreference = 'Stop'
$root = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
if ($PhaseTiming) { $JitAuth = $true }
if ($JitAuth) { $WsmFork = $true }
$cacheName = if ($JitAuth) { 'wsm-jit-auth' } elseif ($WsmFork) { 'wsm-fork' } else { 'wsm-probe' }
if ($PhaseTiming) { $cacheName = 'wsm-phases' }
$cache = Join-Path $root ".cache/$cacheName"
$zig = Join-Path $root '.venv/Lib/site-packages/ziglang/zig.exe'
if (!(Test-Path $zig) -or !(Test-Path "$root/build/hello") -or !(Test-Path "$root/build/x64/unicorn.a")) {
    throw 'Build the normal x64 iUWP host and guest fixtures with ./build.ps1 -Test first.'
}

. "$root/../tools/wsm/dynarmic.ps1"
$wsm = Join-Path $root '../wsm'
if ($RustBin) { $RustBin = (Resolve-Path -LiteralPath $RustBin).Path }
if ($CargoHome) { $CargoHome = [IO.Path]::GetFullPath($CargoHome, $PWD.Path) }
New-Item -ItemType Directory -Force -Path $cache | Out-Null
Push-Location $cache
try {
    # Keep the probe's patched emitter out of the production WSM source and
    # object trees. Refresh the in-tree wrapper and Rust modules on each run.
    if ($WsmFork) {
        . "$PSScriptRoot/fork.ps1"
        Initialize-WsmFork -SourceDirectory "$cache/local" -CacheDirectory "$root/.cache/wsm-probe"
    } else {
        Initialize-WsmDynarmic -SourceDirectory "$cache/local" -CacheDirectory $cache
    }
    New-Item -ItemType Directory -Force -Path local/crates | Out-Null
    Copy-Item -LiteralPath "$wsm/crates/wsm-dynarmic-sys" -Destination local/crates -Recurse -Force
    $wrapper = 'local/crates/wsm-dynarmic-sys/cpp/wsm_dynarmic.cpp'
    . "$PSScriptRoot/ticks.ps1"
    Enable-WsmTicks $wrapper -WsmFork:$WsmFork
    # Use adapted copies, preserving the original modules for repeat builds.
    Copy-Item "$root/../engines/dynarmic/mod.rs" cpu.rs
    # Windows reserves this range and commits it in small steps. With
    # WSM's 64 MiB limit the JIT evicts all translations during UIKit startup.
    Update-Dependency cpu.rs 'code_cache_size: 64 * 1024 * 1024,' 'code_cache_size: 512 * 1024 * 1024,'
    # Keep the iOS instruction policy in the probe while sharing the CPU engine.
    Update-Dependency cpu.rs 'mod arm64e;' 'use crate::arm64e;'
    . "$PSScriptRoot/vectors.ps1"
    Enable-WsmVectorTransfer $wrapper 'cpu.rs'
    $features = @()
    $defines = @()
    if ($JitAuth) {
        Enable-WsmJitAuth $wrapper 'cpu.rs'
        $features = @('--features', 'jit-auth')
        $defines = @('-DIUWP_WSM_AUTH')
    }
    foreach ($file in 'Cargo.lock','Cargo.toml','build.rs','bridge.rs') {
        Copy-Item (Join-Path $PSScriptRoot $file) -Destination $cache
    }
    if ($PhaseTiming) {
        # Keep changes to the pinned fork and the wide page table private.
        $backend = 'local/vendor/dynarmic/src/dynarmic/backend/x64'
        Copy-Item "$PSScriptRoot/phase_clock.hpp" $backend -Force
        $interface = "$backend/a64_interface.cpp"
        $source = Get-Content $interface -Raw
        if (!$source.Contains('IuwpCompileInterval iuwpInterval;')) {
            $anchor = 'const auto get_code = [this](u64 vaddr) { return conf.callbacks->MemoryReadCode(vaddr); };'
            if (($source.Split($anchor, [StringSplitOptions]::None)).Length -ne 2) {
                throw 'Unexpected Dynarmic cache miss path.'
            }
            $source = '#include "phase_clock.hpp"' + "`n" +
                $source.Replace($anchor, "IuwpCompileInterval iuwpInterval;`n            $anchor")
            Set-Content -LiteralPath $interface -Value $source -Encoding utf8NoBOM -NoNewline
        }
        New-Item -ItemType Directory -Force 'ipc' | Out-Null
        Copy-Item "$root/../core/ipc/src" 'ipc' -Recurse -Force
        Copy-Item "$root/../core/ipc/Cargo.toml" 'ipc' -Force
        Update-Dependency 'Cargo.toml' '../../../core/ipc' 'ipc'
        Update-Dependency 'ipc/Cargo.toml' '../abi' '../../../../core/abi'
        Update-Dependency 'ipc/Cargo.toml' '../../graphics/' '../../../../graphics/'
        Update-Dependency 'ipc/src/vm.rs' 'PAGE_TABLE_ADDR_BITS: usize = 35; // 32 GiB fast path' 'PAGE_TABLE_ADDR_BITS: usize = 37;'
        $features = @('--features', 'phase-timing')
        $defines += '-DIUWP_WSM_PHASES'
    }

    Initialize-WsmBuildTools
    if ($CargoHome) { $env:CARGO_HOME = $CargoHome }
    elseif (!$env:CARGO_HOME) { $env:CARGO_HOME = "$cache/cargo-home" }
    if (!$RustBin -and (Test-Path toolchain/bin/rustc.exe)) { $RustBin = "$cache/toolchain/bin" }
    if ($RustBin) { $env:PATH = "$RustBin;$env:PATH" }
    $env:CARGO_TARGET_DIR = "$cache/target"
    Invoke-ProbeTool cmake -S local/crates/wsm-dynarmic-sys -B local-x64 -G Ninja -DARCHITECTURE=x86_64 -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=out
    Invoke-ProbeTool cmake --build local-x64 --target install --parallel $Jobs
    Invoke-ProbeTool cargo test --lib --locked --release @features
    Invoke-ProbeTool cargo build --locked --release @features
    Copy-Item target/release/iuwp_wsm.dll -Destination $cache
    Invoke-ProbeTool $zig cc -target aarch64-ios -c -O2 -ffreestanding -mno-red-zone -fno-stack-protector `
        "$PSScriptRoot/cow.c" -o cow.o
    Invoke-ProbeTool $zig build-exe cow.o -target aarch64-ios "-L$root/.venv/Lib/site-packages/ziglang/lib/libc/darwin" `
        -fentry=_main -fno-compiler-rt '-femit-bin=cow'
    Invoke-ProbeTool $zig c++ @defines -std=c++20 -municode -target x86_64-windows-gnu -O2 -Wall -Wextra "-I$root/third_party/idroid" `
        "-I$root/src" "-I$root/build/x64/include" "$root/src/main.cpp" "$root/src/windows/desktop.cpp" "$PSScriptRoot/probe.cpp" `
        target/release/iuwp_wsm.dll.lib "$root/build/x64/unicorn.a" -luser32 -lgdi32 -lole32 -luuid -lwinmm `
        -lbcrypt -lntdll -lws2_32 -liphlpapi -lcrypt32 -limm32 -o probe.exe
    Invoke-ProbeTool "$root/.venv/Scripts/python.exe" "$PSScriptRoot/compare.py" --probe "$cache/probe.exe"
} finally {
    Pop-Location
}
