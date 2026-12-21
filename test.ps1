#requires -Version 7.0
[CmdletBinding()]
param(
    [ValidateSet('Phase1', 'Phase4', 'Phase5B', 'Phase5B-iOS')][string]$Suite = 'Phase1',
    [string]$RustBin,
    [string]$IosSysroot,
    [string]$IosBuild = "$PSScriptRoot/iNT/build",
    [string]$CalculatorIpa,
    [string]$FileManagerIpa,
    [string]$Evidence,
    [string]$MacRuntime,
    [string]$MacHost = "$PSScriptRoot/wsm/target/release/wsm.exe",
    [string]$ZigPath = "$PSScriptRoot/iNT/.venv/Lib/site-packages/ziglang/zig.exe",
    [string]$RoutingIpa
)

$ErrorActionPreference = 'Stop'
function Invoke-PhaseCheck {
    # Keep native switches such as Cargo's -p out of PowerShell parameter binding.
    $program, $arguments = $args
    & $program @arguments
    if ($LASTEXITCODE -ne 0) { throw "$program exited with code $LASTEXITCODE" }
}

function Invoke-SystemSessionChecks {
    $wsmArgs = @('--locked', '--release', '--manifest-path', 'wsm/Cargo.toml', '-p', 'wsm')
    Invoke-PhaseCheck python -B -m unittest discover -s iNT/tests -p test_userspace.py
    $saved = $env:WSM_RUNTIME_DIR, $env:WSM_DATA_DIR, $env:WSM_SESSION, $env:WSM_PHASE5
    try {
        $env:WSM_RUNTIME_DIR = $runtime
        $env:WSM_DATA_DIR = $env:WSM_SESSION = $env:WSM_PHASE5 = $null
        Invoke-PhaseCheck cargo test @wsmArgs --lib --test phase4_events --test phase4_threads --test phase4_files --test phase4_spawn --test phase4_session --test phase4_notifications --test phase4_mktimer --test vm_and_dynarmic
        if ($MacRuntime) {
            Invoke-PhaseCheck cargo build @wsmArgs --bins
            Invoke-PhaseCheck cargo test @wsmArgs --test phase2_firmware --test phase4_firmware '--' --ignored --nocapture
        } else {
            Write-Host 'Real macOS boot and service checks pending. Supply -MacRuntime.'
        }
    } finally {
        $env:WSM_RUNTIME_DIR, $env:WSM_DATA_DIR, $env:WSM_SESSION, $env:WSM_PHASE5 = $saved
    }
    if (!$IosSysroot) {
        Write-Host 'Real iOS boot and service checks pending. Supply -IosSysroot and a matching -IosBuild.'
    }
    if (!$IosSysroot -and !$MacRuntime) { return }
    Invoke-PhaseCheck cargo build --locked --release
    $metadata = cargo metadata --format-version 1 --no-deps --locked | ConvertFrom-Json
    if ($LASTEXITCODE -ne 0) { throw 'Cannot locate the Cargo target directory' }
    $tool = Join-Path $metadata.target_directory 'release/wsapple.exe'
    $targets = @()
    if ($IosSysroot) { $targets += @{ Platform = 'ios'; Source = $system; Runner = "$build/iuwp.exe" } }
    if ($MacRuntime) { $targets += @{ Platform = 'macos'; Source = $runtime; Runner = $wsm } }
    foreach ($target in $targets) {
        $guest = [IO.Path]::GetTempFileName()
        try {
            & ./integration/build-session-guest.ps1 -Platform $target.Platform -Output $guest -ZigPath $zig
            Invoke-PhaseCheck python -X utf8 -B -u integration/phase4.py --tool $tool --host $target.Runner --guest $guest --source $target.Source @evidenceArgs
        } finally {
            Remove-Item -LiteralPath $guest -Force
        }
    }
}

$oldPath = $env:PATH
try {
    if ($RustBin) {
        $env:PATH = "$(Convert-Path -LiteralPath $RustBin);$env:PATH"
    }
    $build = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($IosBuild)
    if ($IosSysroot) { $system = Convert-Path -LiteralPath $IosSysroot }
    if ($Suite -eq 'Phase4') {
        $evidenceArgs = @()
        if ($Evidence) {
            $evidenceArgs += '--evidence', $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Evidence)
        }
        if ($IosSysroot -or $MacRuntime) { $zig = Convert-Path -LiteralPath $ZigPath }
    } elseif ($Suite -ne 'Phase1') {
        if (!$IosSysroot -or (!$CalculatorIpa -and !$RoutingIpa) -or
            ([bool]$CalculatorIpa -ne [bool]$FileManagerIpa)) {
            throw 'Supply -IosSysroot and either the -CalculatorIpa / -FileManagerIpa pair, -RoutingIpa, or both.'
        }
        $windowArgs = @()
        if ($CalculatorIpa) {
            $windowArgs += '--calculator', (Convert-Path -LiteralPath $CalculatorIpa),
                           '--filemanager', (Convert-Path -LiteralPath $FileManagerIpa)
        }
        if ($RoutingIpa) {
            $windowArgs += '--routing', (Convert-Path -LiteralPath $RoutingIpa)
        }
        if ($Evidence) {
            $windowArgs += '--evidence', $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Evidence)
        }
    }
    if ($MacRuntime) {
        $runtime = Convert-Path -LiteralPath $MacRuntime
        $wsm = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($MacHost)
        $zig = Convert-Path -LiteralPath $ZigPath
    }
    Push-Location -LiteralPath $PSScriptRoot
    try {
        Invoke-PhaseCheck cargo test --locked --release
        if ($Suite -eq 'Phase4') {
            Invoke-SystemSessionChecks
            return
        }
        if ($Suite -eq 'Phase1') {
            Invoke-PhaseCheck cargo test --locked --manifest-path wsm/Cargo.toml -p wsm-fwprep --all-targets
        }
        Invoke-PhaseCheck python -B -m unittest discover -s iNT/tests -p ipa.py -k Launcher
        if ($IosSysroot) {
            Invoke-PhaseCheck cargo build --locked --release
            $metadata = cargo metadata --format-version 1 --no-deps --locked | ConvertFrom-Json
            if ($LASTEXITCODE -ne 0) { throw 'Cannot locate the Cargo target directory' }
            $tool = Join-Path $metadata.target_directory 'release/wsapple.exe'
            if ($Suite -ne 'Phase1') {
                Invoke-PhaseCheck python -X utf8 -B -u integration/ios_windows.py --tool $tool --sysroot $system --host "$build/iuwp.exe" @windowArgs
                return
            }
            Invoke-PhaseCheck python -B integration/ios_data.py --tool $tool --sysroot $system --host "$build/iuwp.exe" --defaults "$build/defaults" --sysroot-probe "$build/sysroot"
        } else {
            Write-Host 'Real iOS Foundation checks pending. Supply -IosSysroot and the iNT test build to run them.'
        }
        if ($MacRuntime) {
            $temp = [IO.Path]::GetTempPath()
            $probe = (New-Item -ItemType Directory -Path (Join-Path $temp "wsapple-probe-$([guid]::NewGuid())")).FullName
            $saved = $env:WSAPPLE_MAC_RUNTIME, $env:WSAPPLE_MAC_HOST, $env:WSAPPLE_MAC_PROBE
            try {
                $env:WSAPPLE_MAC_RUNTIME = $runtime
                $env:WSAPPLE_MAC_HOST = $wsm
                $env:WSAPPLE_MAC_PROBE = Join-Path $probe 'mac_data'
                Invoke-PhaseCheck $zig clang -target aarch64-none-elf -c -O2 -ffreestanding -fno-stack-protector integration/mac_data.c -o "$probe/mac_data.o"
                Invoke-PhaseCheck $zig ld.lld --oformat=binary -T integration/mac_data.ld "$probe/mac_data.o" -o $env:WSAPPLE_MAC_PROBE
                Invoke-PhaseCheck cargo test --locked --release --test mac_data '--' --ignored --nocapture
            } finally {
                $env:WSAPPLE_MAC_RUNTIME, $env:WSAPPLE_MAC_HOST, $env:WSAPPLE_MAC_PROBE = $saved
                if ((Split-Path -Parent $probe) -eq [IO.Path]::TrimEndingDirectorySeparator($temp)) {
                    Remove-Item -LiteralPath $probe -Recurse -Force
                }
            }
        } else {
            Write-Host 'Real macOS guest checks pending. Supply -MacRuntime with a WSM host and Zig to run them.'
        }
    } finally {
        Pop-Location
    }
} finally {
    $env:PATH = $oldPath
}
