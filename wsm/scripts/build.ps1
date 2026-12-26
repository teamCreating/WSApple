#requires -Version 7.3
# SPDX-License-Identifier: GPL-3.0-only
[CmdletBinding()]
param(
    [switch]$Test,
    [switch]$Phase3,
    [switch]$Phase2,
    [string]$MacRuntime,
    [ValidateRange(1, 32)][int]$Jobs = 4,
    [string]$RustBin,
    [string]$CargoHome
)

$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
if ($MacRuntime) {
    if (!$Phase2) { throw '-MacRuntime requires -Phase2' }
    $env:WSM_RUNTIME_DIR = (Resolve-Path -LiteralPath $MacRuntime).Path
}
$wsm = Split-Path -Parent $PSScriptRoot
$root = Split-Path -Parent $wsm
$probe = Join-Path $root '.cache/wsm-probe'
. "$root/tools/wsm/dynarmic.ps1"

Initialize-WsmBuildTools
if (!$RustBin -and (Test-Path -LiteralPath "$probe/toolchain/bin/rustc.exe")) {
    $RustBin = "$probe/toolchain/bin"
}
if ($RustBin) { $env:PATH = "$(Resolve-Path -LiteralPath $RustBin);$env:PATH" }
if (!$CargoHome -and !$env:CARGO_HOME -and (Test-Path -LiteralPath "$root/.cache/wsm-phase3/cargo-home")) {
    $CargoHome = "$root/.cache/wsm-phase3/cargo-home"
}
if ($CargoHome) { $env:CARGO_HOME = [IO.Path]::GetFullPath($CargoHome, $PWD.Path) }
if (!(Get-Command cargo.exe -ErrorAction SilentlyContinue) -or
    !((rustc.exe -vV) -contains 'host: x86_64-pc-windows-msvc')) {
    throw 'Install Rust and Cargo for x86_64-pc-windows-msvc or pass -RustBin.'
}

Initialize-WsmDynarmic -SourceDirectory $wsm -CacheDirectory $probe
Push-Location -LiteralPath $wsm
try {
    $env:CARGO_TARGET_DIR = "$wsm/target"
    if ($Phase3) {
        cargo.exe test --locked --release --jobs $Jobs -p wsm --test phase3_ipc --test phase3_abi `
            --test macho_loader_and_mig --test phase3_windows -- --nocapture
        return
    }
    cargo.exe build --locked --release --workspace --bins --jobs $Jobs
    if ($Phase2) {
        cargo.exe test --locked --release --jobs $Jobs -p wsapple-abi -p wsapple-macho
        cargo.exe test --locked --release --jobs $Jobs -p wsm --test execution --test vm_semantics `
            --test vm_and_dynarmic --test macho_loader_and_mig --test loader_semantics
        if ($MacRuntime) {
            cargo.exe test --locked --release --jobs $Jobs -p wsm --test phase2_firmware -- --ignored --nocapture
        }
    }
    if ($Test) {
        & "$wsm/target/release/wsm.exe"
        cargo.exe test --locked --release --workspace --all-targets --no-fail-fast --jobs $Jobs
    }
} finally {
    Pop-Location
}
