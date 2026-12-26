# SPDX-License-Identifier: GPL-3.0-only
#requires -Version 7.3
param([switch]$RuntimeOnly, [switch]$Interop, [switch]$UpstreamTests, [string]$OutputDirectory,
      [string]$ExportSource, [string]$RustBin, [string]$CargoHome, [switch]$BootArm64)
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
if ($BootArm64) {
    if ($Interop -or $UpstreamTests) { throw 'The interoperability and upstream tests require x64.' }
    $RuntimeOnly = $true
}
$source = $PSScriptRoot
if ($OutputDirectory) { $OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory, $PWD.Path) }
if ($ExportSource) {
    $ExportSource = [IO.Path]::GetFullPath($ExportSource, $PWD.Path)
    $RuntimeOnly = $true
}
$root = (Resolve-Path "$source/../../..").Path
$dir = "$root/.cache/wsm-phase3"
$probe = "$root/.cache/wsm-probe"
$workspace = Split-Path -Parent $root
if (!$RuntimeOnly -and !$Interop -and !(Test-Path "$probe/target/release/iuwp_wsm.dll.lib")) { throw 'Build tools/wsm/build.ps1 first.' }
New-Item -Force -ItemType Directory $dir | Out-Null
if ($BootArm64) {
    $component = 'ARM64'
    $vs = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products '*' -requires "Microsoft.VisualStudio.Component.VC.Tools.$component" -property installationPath
    if (!$vs) { throw "Missing Visual Studio MSVC tools for $component" }
    $arch = 'arm64'
    & "$vs\Common7\Tools\Launch-VsDevShell.ps1" -Arch $arch -HostArch amd64 -SkipAutomaticLocation | Out-Null
} elseif ($env:VSCMD_ARG_TGT_ARCH -notin 'x64','amd64' -or !(Get-Command cl.exe -ErrorAction SilentlyContinue)) {
    $vs = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    & "$vs\Common7\Tools\Launch-VsDevShell.ps1" -Arch amd64 -HostArch amd64 -SkipAutomaticLocation | Out-Null
}
$env:CARGO_HOME = $CargoHome ? [IO.Path]::GetFullPath($CargoHome, $PWD.Path) : ($env:CARGO_HOME ?? "$dir/cargo-home")
if (!$RustBin -and (Test-Path "$probe/toolchain/bin/rustc.exe")) { $RustBin = "$probe/toolchain/bin" }
if ($RustBin) { $env:PATH = "$(Resolve-Path -LiteralPath $RustBin);$env:PATH" }

if ($UpstreamTests) {
    & pwsh -NoProfile -File "$workspace/wsm/scripts/build.ps1" -Phase3
}

if ($ExportSource) {
    # Keep local path dependencies in the same relative layout as the workspace.
    # Only the FFI crate moves, from iNT/tools/wsm/phase3 to phase3.
    New-Item -ItemType Directory -Path $ExportSource, "$ExportSource/phase3", "$ExportSource/origins",
        "$ExportSource/core/ipc", "$ExportSource/core/abi", "$ExportSource/graphics" | Out-Null
    Copy-Item -Path "$source/*.rs", "$source/Cargo.lock" -Destination "$ExportSource/phase3"
    (Get-Content "$source/Cargo.toml" -Raw).Replace('../../../../core/ipc', '../core/ipc') |
        Set-Content "$ExportSource/phase3/Cargo.toml" -NoNewline -Encoding utf8
    Copy-Item -LiteralPath "$workspace/core/ipc/Cargo.toml" -Destination "$ExportSource/core/ipc"
    # The IPC VM and commpage use the same Darwin constants and C++ ABI as WSM.
    foreach ($item in 'Cargo.toml','build.rs','arm64.def','arm64.hpp','darwin.hpp','src') {
        Copy-Item -LiteralPath "$workspace/core/abi/$item" -Destination "$ExportSource/core/abi" -Recurse
    }
    Copy-Item -LiteralPath "$workspace/core/ipc/src" -Destination "$ExportSource/core/ipc" -Recurse
    foreach ($name in 'vgpu','display') {
        $crate = "$workspace/graphics/$name"
        $dest = New-Item -ItemType Directory -Path "$ExportSource/graphics/$name"
        Copy-Item -LiteralPath "$crate/Cargo.toml", "$crate/src" -Recurse -Destination $dest
    }
    Copy-Item -LiteralPath "$workspace/wsm/LICENSE", "$source/README.md", "$source/build.ps1" -Destination "$ExportSource/origins"
    $files = [ordered]@{}
    Get-ChildItem "$ExportSource/core", "$ExportSource/graphics", "$ExportSource/phase3" -Recurse -File |
        Sort-Object FullName | ForEach-Object {
            $name = [IO.Path]::GetRelativePath($ExportSource, $_.FullName).Replace('\', '/')
            $files[$name] = (Get-FileHash -LiteralPath $_.FullName).Hash.ToLowerInvariant()
        }
    [ordered]@{ package = 'wsapple-ipc'; files = $files } |
        ConvertTo-Json -Depth 3 | Set-Content -LiteralPath "$ExportSource/origins/wsm.json" -Encoding utf8
    return
}
$env:CARGO_TARGET_DIR = "$workspace/core/ipc/target"
Set-Location -LiteralPath $source
if ($BootArm64) {
    # System Boot uses a local kernel and inherited pipes, not the x64 session daemon.
    $target = 'aarch64-pc-windows-msvc'
    $oldFlags = $env:CARGO_ENCODED_RUSTFLAGS
    try {
        $env:CARGO_ENCODED_RUSTFLAGS = @('-C', 'target-feature=+crt-static',
            "--remap-path-prefix=$env:CARGO_HOME=wsm-cargo", "--remap-path-prefix=$dir=wsm-phase3") -join [char]31
        cargo build --locked --release --lib --target $target
    } finally {
        $env:CARGO_ENCODED_RUSTFLAGS = $oldFlags
    }
    if ($OutputDirectory) {
        New-Item -Force -ItemType Directory $OutputDirectory | Out-Null
        Copy-Item "$env:CARGO_TARGET_DIR/$target/release/iuwp_phase3.dll" $OutputDirectory
    }
    return
}
cargo test --locked --release --lib --manifest-path "$workspace/core/ipc/Cargo.toml" -p wsapple-ipc
# Run the entire bridge library, including the private boot and send-once tests.
cargo test --locked --release --lib
cargo build --locked --release

# Preserve the standalone verifier directory used by named_session.py.
$out = (New-Item -ItemType Directory -Force "$dir/bin/release").FullName
foreach ($file in 'phase3-sessiond.exe','iuwp_phase3.dll','verify.exe') {
    Copy-Item -LiteralPath "$env:CARGO_TARGET_DIR/release/$file" -Destination $out -Force
}
if ($OutputDirectory) {
    New-Item -Force -ItemType Directory $OutputDirectory | Out-Null
    Copy-Item "$out/iuwp_phase3.dll","$out/phase3-sessiond.exe" $OutputDirectory
}
if ($RuntimeOnly -and !$Interop) { return }
$zig = "$root/.venv/Lib/site-packages/ziglang/zig.exe"
Set-Location $out
& $zig cc -target aarch64-ios -c -O2 -ffreestanding -mno-red-zone -fno-stack-protector "-I$root/tests/guest" "$source/echo.c" -o echo.o
& $zig build-exe echo.o -target aarch64-ios "-L$root/.venv/Lib/site-packages/ziglang/lib/libc/darwin" -fentry=_main -fno-compiler-rt '-femit-bin=echo-arm64'
Copy-Item "$root/build/iuwp.exe" ./uc.exe -Force
if ($Interop) {
    & ./verify.exe "$workspace/wsm/target/release/wsm-sessiond.exe" --interop
    return
}
Copy-Item "$probe/target/release/iuwp_wsm.dll", "$probe/probe.exe" . -Force
& ./verify.exe
