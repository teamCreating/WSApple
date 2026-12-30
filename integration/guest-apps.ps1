#requires -Version 7.3
[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidateSet('Phase4', 'Phase5A', 'Phase5A-iOS', 'Phase5B', 'Phase5B-iOS')][string]$Suite,
    [string]$RustBin,
    [string]$IosSysroot,
    [string]$IosBuild = "$PSScriptRoot/../iNT/build",
    [ValidateRange(2, 224)][int]$BootProcessLimit,
    [ValidateSet('full', 'idroid')][string]$ServiceProfile,
    [ValidateRange(1, [int]::MaxValue)][int]$BootTimeoutMs,
    [ValidateRange(1, [long]::MaxValue)][long]$BootInstructionLimit,
    [string]$BootDisplay,
    [switch]$BootWindow,
    [string]$CalculatorIpa,
    [string]$FileManagerIpa,
    [string]$RoutingIpa,
    [string]$Evidence,
    [string]$MacRuntime,
    [string]$MacHost = "$PSScriptRoot/../wsm/target/release/wsm.exe",
    [string]$ZigPath = "$PSScriptRoot/../iNT/.venv/Lib/site-packages/ziglang/zig.exe",
    [string]$RoutingTrain,
    [ValidateRange(0, 64)][int]$ActivationRepeat = 0,
    [string]$ExperimentGuestModel
)

$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true

function Invoke-SystemSessionChecks {
    & $python -B -m unittest discover -s iNT/tests -p test_userspace.py
    $saved = $env:WSM_RUNTIME_DIR, $env:WSM_DATA_DIR, $env:WSM_SESSION, $env:WSM_PHASE5
    try {
        $env:WSM_RUNTIME_DIR = $runtime
        $env:WSM_DATA_DIR = $env:WSM_SESSION = $env:WSM_PHASE5 = $null
        cargo test --locked --release -p wsapple-ipc --lib
        cargo test --locked --release -p wsm --lib --test phase4_events --test phase4_threads `
            --test phase4_files --test phase4_spawn --test phase4_session --test phase4_notifications `
            --test phase4_mktimer --test vm_and_dynarmic
        if ($MacRuntime) {
            cargo build --locked --release -p wsm --bins
            cargo test --locked --release -p wsm --test phase2_firmware --test phase4_firmware -- --ignored --nocapture
        } else {
            Write-Host 'Real macOS boot and service checks pending. Supply -MacRuntime.'
        }
    } finally {
        $env:WSM_RUNTIME_DIR, $env:WSM_DATA_DIR, $env:WSM_SESSION, $env:WSM_PHASE5 = $saved
    }
    if (!$IosSysroot) {
        Write-Host 'Real iOS boot and service checks pending. Supply -IosSysroot and a matching -IosBuild.'
    }
}

$python = "$PSScriptRoot/../iNT/.venv/Scripts/python.exe"
if (!(Test-Path -LiteralPath $python)) { $python = 'python' }
$targets = @()
if ($IosSysroot) {
    $system = Convert-Path -LiteralPath $IosSysroot
    $architecture = [Runtime.InteropServices.RuntimeInformation]::OSArchitecture
    $hostImage = switch ($architecture) {
        X64 { 'iuwp.exe' }
        Arm64 {
            if ($Suite -in 'Phase5B', 'Phase5B-iOS') { 'iuwp-native-arm64.exe' }
            else { 'iuwp-arm64.exe' }
        }
        default { throw "Unsupported Windows host architecture $architecture" }
    }
    $hostPath = Convert-Path -LiteralPath (Join-Path $IosBuild $hostImage)
    $targets += @{ Platform = 'ios'; Source = $system; Runner = $hostPath }
}
if ($Suite -in 'Phase5A', 'Phase5A-iOS') {
    $allowed = 'Suite', 'IosSysroot', 'IosBuild', 'Evidence', 'ExperimentGuestModel',
               'BootProcessLimit', 'BootTimeoutMs', 'BootInstructionLimit', 'BootDisplay', 'BootWindow', 'ServiceProfile'
    foreach ($key in $PSBoundParameters.Keys) {
        if ($key -notin $allowed) { throw "Unexpected option for Phase5A: -$key" }
    }
    if (!$IosSysroot -or !$Evidence) { throw 'Phase5A collection requires both -IosSysroot and -Evidence.' }
    if ($BootWindow -and !$BootDisplay) { throw '-BootWindow requires -BootDisplay.' }
    $options = @($system, '--host', $hostPath, '--evidence-dir', $Evidence)
    if ($BootProcessLimit) { $options += '--boot-process-limit', "$BootProcessLimit" }
    if ($ServiceProfile) { $options += '--service-profile', $ServiceProfile.ToLowerInvariant() }
    if ($BootTimeoutMs) { $options += '--timeout-ms', "$BootTimeoutMs" }
    if ($BootInstructionLimit) { $options += '--instruction-limit', "$BootInstructionLimit" }
    if ($BootDisplay) { $options += '--display', $BootDisplay }
    if ($BootWindow) { $options += '--window' }
    if ($ExperimentGuestModel) { $options += '--guest-model', $ExperimentGuestModel }
    # Phase 5A writes a report even on a rejected run. Preserve its exit status.
    $PSNativeCommandUseErrorActionPreference = $false
    & $python -X utf8 -B "$PSScriptRoot/../iNT/tests/phase5a.py" @options
    exit $LASTEXITCODE
}
if ($ServiceProfile -or $BootProcessLimit -or $BootTimeoutMs -or $BootInstructionLimit -or $BootDisplay -or $BootWindow) { throw 'Boot options require Phase5A.' }
$options = @()
if ($PSBoundParameters.ContainsKey('RoutingTrain')) {
    if ($Suite -eq 'Phase4' -or !$RoutingIpa -or !$RoutingTrain) {
        throw 'An online train query requires a Phase5B suite, -RoutingIpa and a train number.'
    }
    $options += '--routing-train', $RoutingTrain
}
if ($ActivationRepeat) {
    if ($Suite -eq 'Phase4' -or !$RoutingIpa -or !$Evidence) {
        throw 'Activation measurements require a Phase5B suite, -RoutingIpa and -Evidence.'
    }
    $options += '--activation-repeat', $ActivationRepeat
}
if ($Suite -ne 'Phase4' -and $Evidence -and [string]::IsNullOrWhiteSpace($ExperimentGuestModel)) {
    throw 'Phase 5B evidence requires -ExperimentGuestModel with the actual guest model.'
}
if ($ExperimentGuestModel) {
    $options += '--guest-model', $ExperimentGuestModel
}
if ($Evidence) {
    $options += '--evidence', $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Evidence)
}
if ($Suite -eq 'Phase4') {
    if ($CalculatorIpa -or $FileManagerIpa -or $RoutingIpa) { throw 'IPA arguments require a Phase5B suite.' }
    if ($MacRuntime) {
        $runtime = Convert-Path -LiteralPath $MacRuntime
        $wsm = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($MacHost)
        $targets += @{ Platform = 'macos'; Source = $runtime; Runner = $wsm }
    }
    if ($targets.Count) { $zig = Convert-Path -LiteralPath $ZigPath }
} else {
    if ($MacRuntime -or $PSBoundParameters.ContainsKey('MacHost') -or $PSBoundParameters.ContainsKey('ZigPath')) {
        throw 'The iOS window suite does not use a macOS host or Zig.'
    }
    if (!$IosSysroot -or (!$CalculatorIpa -and !$RoutingIpa) -or
        ([bool]$CalculatorIpa -ne [bool]$FileManagerIpa)) {
        throw 'Supply -IosSysroot and either the -CalculatorIpa / -FileManagerIpa pair, -RoutingIpa, or both.'
    }
    if ($architecture -eq "Arm64") { $options += "--require-native" }
    if ($CalculatorIpa) {
        $options += '--calculator', (Convert-Path -LiteralPath $CalculatorIpa),
                    '--filemanager', (Convert-Path -LiteralPath $FileManagerIpa)
    }
    if ($RoutingIpa) { $options += '--routing', (Convert-Path -LiteralPath $RoutingIpa) }
}

$oldPath = $env:PATH
if ($RustBin) { $env:PATH = "$(Convert-Path -LiteralPath $RustBin);$env:PATH" }
Push-Location -LiteralPath (Split-Path -Parent $PSScriptRoot)
try {
    cargo test --locked --release -p wsapple
    if ($Suite -eq 'Phase4') {
        Invoke-SystemSessionChecks
        if (!$targets.Count) { return }
    } else {
        & $python -B -m unittest discover -s iNT/tests -p ipa.py -k Launcher
    }
    cargo build --locked --release -p wsapple
    $metadata = cargo metadata --format-version 1 --no-deps --locked | ConvertFrom-Json
    $tool = Join-Path $metadata.target_directory 'release/wsapple.exe'
    if ($Suite -ne 'Phase4') {
        & $python -X utf8 -B -u integration/ios_windows.py --tool $tool --sysroot $system --host $hostPath @options
        return
    }
    foreach ($target in $targets) {
        $guest = [IO.Path]::GetTempFileName()
        try {
            & ./integration/build-session-guest.ps1 -Platform $target.Platform -Output $guest -ZigPath $zig
            & $python -X utf8 -B -u integration/phase4.py --tool $tool --host $target.Runner --guest $guest --source $target.Source @options
        } finally {
            Remove-Item -LiteralPath $guest -Force
        }
    }
} finally {
    Pop-Location
    $env:PATH = $oldPath
}
