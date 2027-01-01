#requires -Version 7.3
[CmdletBinding()]
param(
    [ValidateSet('iNT', 'WSM', 'All')][string]$Target = 'iNT',
    [switch]$Test,
    [switch]$Arm64,
    [string]$Sysroot,
    [switch]$Library,
    [switch]$Launcher,
    [switch]$Bridge,
    [switch]$SystemGpu,
    [switch]$Npu,
    [ValidateRange(1, 32)][int]$Jobs = 4,
    [string]$RustBin,
    [string]$CargoHome
)
$ErrorActionPreference = 'Stop'
if ($Launcher) {
    if ($Arm64 -or $Target -eq 'WSM') { throw 'The WinUI launcher requires iNT x64.' }
    $Bridge = $true
    $SystemGpu = $true
}
if ($Target -eq 'WSM' -and ($Sysroot -or $Library -or $Bridge -or $SystemGpu -or $Npu)) {
    throw 'The selected iNT build options require -Target iNT or All.'
}
if ($Sysroot) { $Sysroot = [IO.Path]::GetFullPath($Sysroot, $PWD.ProviderPath) }

# Run MSVC setup in child shells so its PATH, compiler and Cargo variables
# do not affect Zig or the caller. Each runtime owns its own output directory.
function Invoke-WorkspaceBuild([string]$Script, [string[]]$Options) {
    & pwsh -NoProfile -File "$PSScriptRoot/$Script" @Options
    if ($LASTEXITCODE) { throw "$Script failed with exit code $LASTEXITCODE" }
}
$nativeArm = [Runtime.InteropServices.RuntimeInformation]::OSArchitecture -eq 'Arm64'
$rust = @()
if ($RustBin) { $rust += @('-RustBin', $RustBin) }
if ($CargoHome) { $rust += @('-CargoHome', $CargoHome) }
if ($Target -in 'All', 'WSM') {
    $options = $rust + @('-Jobs', "$Jobs")
    if ($Arm64 -and $Target -eq 'All' -and !$nativeArm) {
        Invoke-WorkspaceBuild 'wsm/scripts/build.ps1' ($options + '-Arm64')
    } elseif ($Arm64) { $options += '-Arm64' }
    if ($Test -and $Target -eq 'WSM') { $options += '-Test' }
    Invoke-WorkspaceBuild 'wsm/scripts/build.ps1' $options
}
if ($Target -in 'All', 'iNT') {
    if ($Bridge -or ($Target -eq 'All' -and !$nativeArm)) {
        Invoke-WorkspaceBuild 'iNT/tools/wsm/phase3/build.ps1' ($rust + @(
            '-RuntimeOnly', '-OutputDirectory', "$PSScriptRoot/iNT/build"))
    }
    & "$PSScriptRoot/iNT/build.ps1" -Test:$Test -Arm64:$Arm64 -Library:$Library -Launcher:$Launcher -SystemGpu:$SystemGpu -Npu:$Npu -Sysroot $Sysroot
    if ($Launcher) {
        Invoke-WorkspaceBuild 'iNT/tools/build-firmware.ps1' @()
        Invoke-WorkspaceBuild 'launcher/build.ps1' @()
    }
}
if ($Target -eq 'All' -and $Test) {
    # Verify the shared ABI before the larger Cargo instruction suite.
    Invoke-WorkspaceBuild 'test.ps1' @('-Suite', 'Shared')
    Invoke-WorkspaceBuild 'wsm/scripts/build.ps1' ($options + '-Test')
}
