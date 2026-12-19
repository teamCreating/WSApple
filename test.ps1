#requires -Version 7.3
[CmdletBinding()]
param(
    [ValidateSet('Quick', 'Kernel', 'Framework', 'Applications', 'Services', 'Performance', 'SystemBoot', 'Platform', 'Full', 'Shared', 'WSM', 'Phase0', 'Phase3')]
    [string]$Suite = 'Quick',
    [string[]]$Case,
    [string]$Sysroot,
    [string]$NotifyProbe = "$PSScriptRoot/iNT/build/notify/Bundle/notify",
    [string]$AidokuIpa,
    [string]$UtmIpa,
    [string]$CalculatorIpa,
    [string]$TrustSysroot,
    [string]$TrustChain,
    [string]$BootSysroot,
    [string]$PortableZip,
    [ValidateRange(1, 20)][int]$Repeat = 3,
    [ValidateRange(2, 64)][int]$BootProcessLimit,
    [string]$RuntimeRoot
)
$ErrorActionPreference = 'Stop'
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
            "$root/wsm/target/release/wsm.exe" --launcher "$root/wsapple.ps1"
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
