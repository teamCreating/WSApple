#requires -Version 7.3
[CmdletBinding()]
param(
    [ValidateSet('Quick', 'Kernel', 'Framework', 'Applications', 'Services', 'Performance', 'SystemBoot', 'Platform', 'Full', 'Shared', 'WSM', 'Phase0', 'Phase1', 'Phase2Offline', 'Phase2', 'Phase3', 'Phase4', 'Phase5Infra', 'Phase5A', 'Phase5A-iOS', 'Phase5B', 'Phase5B-iOS')]
    [string]$Suite = 'Quick',
    [string[]]$Case,
    [string]$Sysroot,
    [string]$MacRuntime,
    [string]$NotifyProbe = "$PSScriptRoot/iNT/build/notify/Bundle/notify",
    [string]$AidokuIpa,
    [string]$UtmIpa,
    [string]$CalculatorIpa,
    [string]$TrustSysroot,
    [string]$TrustChain,
    [string]$BootSysroot,
    [ValidateRange(1, [int]::MaxValue)][int]$BootTimeoutMs,
    [ValidateRange(1, [long]::MaxValue)][long]$BootInstructionLimit,
    [string]$BootDisplay,
    [switch]$BootWindow,
    [string]$PortableZip,
    [ValidateRange(1, 20)][int]$Repeat = 3,
    [ValidateRange(0, 64)][int]$ActivationRepeat = 0,
    [ValidateRange(2, 224)][int]$BootProcessLimit,
    [ValidateSet('full', 'idroid')][string]$ServiceProfile,
    [string]$RuntimeRoot,
    [string]$RustBin,
    [string]$IosSysroot,
    [string]$IosBuild,
    [string]$MacHost,
    [string]$ZigPath,
    [string]$Evidence,
    [string]$FileManagerIpa,
    [string]$RoutingIpa,
    [string]$RoutingTrain,
    [string]$ExperimentGuestModel
)
$ErrorActionPreference = 'Stop'
$phase1Args = 'RustBin', 'IosSysroot', 'IosBuild', 'MacHost', 'ZigPath'
if ($Suite -eq 'Phase5Infra') {
    foreach ($key in $PSBoundParameters.Keys) {
        if ($key -notin 'Suite', 'Case') { throw "Phase5Infra is offline and does not use -$key." }
    }
}
if ($Suite -in 'Phase5A', 'Phase5A-iOS') {
    # Keep SystemBoot's synthetic cases and optional userspace checkpoint separate
    # from a real Phase 5A collection, which owns a new evidence directory.
    if ($PSBoundParameters.ContainsKey('Evidence') -or $PSBoundParameters.ContainsKey('IosSysroot')) {
        & "$PSScriptRoot/integration/guest-apps.ps1" @PSBoundParameters
        exit $LASTEXITCODE
    }
    foreach ($key in $PSBoundParameters.Keys) {
        if ($key -notin 'Suite', 'Case', 'BootSysroot', 'BootProcessLimit') {
            throw "Unexpected option for the Phase5A regression suite: -$key. For collection use -IosSysroot and -Evidence."
        }
    }
    $Suite = 'SystemBoot'
    $PSBoundParameters['Suite'] = $Suite
}
if ($ServiceProfile -or $BootTimeoutMs -or $BootInstructionLimit -or $BootDisplay -or $BootWindow) { throw 'Boot collection options require Phase5A with -IosSysroot and -Evidence.' }
if ($Suite -in 'Phase4', 'Phase5B', 'Phase5B-iOS') {
    & "$PSScriptRoot/integration/guest-apps.ps1" @PSBoundParameters
    exit 0
}
if ($Suite -eq 'Phase1') {
    $options = @{}
    foreach ($key in $PSBoundParameters.Keys) {
        if ($key -eq 'Suite') { continue }
        if ($key -ne 'MacRuntime' -and $key -notin $phase1Args) { throw "Unexpected option for Phase1: -$key" }
        $options[$key] = $PSBoundParameters[$key]
    }
    & "$PSScriptRoot/integration/phase1.ps1" @options
    exit 0
}
if ($PSBoundParameters.Keys | Where-Object { $_ -in $phase1Args -or $_ -in 'Evidence', 'FileManagerIpa', 'RoutingIpa', 'RoutingTrain' }) {
    throw 'The selected arguments require a matching Phase1, Phase4, Phase5A or Phase5B suite.'
}
if ($Suite -in 'Phase2Offline','Phase2') {
    $allowed = if ($Suite -eq 'Phase2') { 'Suite','Sysroot','MacRuntime' } else { 'Suite' }
    if ($PSBoundParameters.Keys | Where-Object { $_ -notin $allowed }) {
        throw "Unexpected options for $Suite. The firmware paths apply only to Phase2."
    }
    $PSNativeCommandUseErrorActionPreference = $true
    $options = @('-Phase2')
    if ($Suite -eq 'Phase2') {
        if (!$MacRuntime) { $MacRuntime = $env:WSM_RUNTIME_DIR }
        if (!$Sysroot -or !$MacRuntime) { throw 'Phase2 requires -Sysroot and -MacRuntime (or WSM_RUNTIME_DIR).' }
        $options += @('-MacRuntime', (Resolve-Path -LiteralPath $MacRuntime).Path)
        $Sysroot = (Resolve-Path -LiteralPath $Sysroot).Path
    }
    & pwsh -NoProfile -File "$PSScriptRoot/wsm/scripts/build.ps1" @options
    $python = "$PSScriptRoot/iNT/.venv/Scripts/python.exe"
    & pwsh -NoProfile -File "$PSScriptRoot/test.ps1" -Suite Shared
    & $python -B "$PSScriptRoot/integration/phase2.py"
    if ($Suite -eq 'Phase2') {
        & $python -B "$PSScriptRoot/iNT/tests/firmware.py" $Sysroot Firmware.test_unmodified_taplamp -v
    }
    exit 0
}
if ($MacRuntime) { throw '-MacRuntime requires -Suite Phase1, Phase2 or Phase4' }
if ($Suite -in 'Shared', 'Phase0') {
    if ($PSBoundParameters.Keys | Where-Object { $_ -notin 'Suite', 'RuntimeRoot' }) {
        throw "$Suite only accepts -RuntimeRoot."
    }
    if (!$RuntimeRoot) { $RuntimeRoot = $PSScriptRoot }
    $root = (Resolve-Path -LiteralPath $RuntimeRoot).Path
    $python = "$root/iNT/.venv/Scripts/python.exe"
    if ($Suite -eq 'Phase0') {
        & $python -B "$PSScriptRoot/integration/phase0.py" $root
    } else {
        $ios = if ([Runtime.InteropServices.RuntimeInformation]::OSArchitecture -eq 'Arm64') {
            'iuwp-arm64.exe'
        } else {
            'iuwp.exe'
        }
        & $python -B "$PSScriptRoot/integration/darwin.py" "$root/iNT/build/$ios" `
            (& "$PSScriptRoot/tools/wsm/host-path.ps1" $root) --launcher "$root/wsapple.ps1"
    }
    exit $LASTEXITCODE
}
if ($PSBoundParameters.ContainsKey('RuntimeRoot')) { throw '-RuntimeRoot requires -Suite Shared or Phase0.' }
if ($Suite -in 'WSM', 'Phase3') {
    if ($PSBoundParameters.Keys | Where-Object { $_ -ne 'Suite' }) {
        throw "The $Suite suite does not use iNT-specific parameters."
    }
    if ($Suite -eq 'Phase3') {
        & pwsh -NoProfile -File "$PSScriptRoot/wsm/scripts/build.ps1" -Phase3
        if ($LASTEXITCODE) { exit $LASTEXITCODE }
        & pwsh -NoProfile -File "$PSScriptRoot/iNT/tools/wsm/phase3/build.ps1" -Interop -OutputDirectory "$PSScriptRoot/iNT/build"
    } else {
        & pwsh -NoProfile -File "$PSScriptRoot/wsm/scripts/build.ps1" -Test
    }
    exit $LASTEXITCODE
}
& "$PSScriptRoot/iNT/test.ps1" @PSBoundParameters
if ($LASTEXITCODE) { exit $LASTEXITCODE }
