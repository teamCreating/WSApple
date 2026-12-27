param([Parameter(Mandatory)][string]$Root)
$target = Join-Path $Root 'wsm/target'
if ([Runtime.InteropServices.RuntimeInformation]::OSArchitecture -eq 'Arm64') {
    $target = Join-Path $target 'aarch64-pc-windows-msvc'
}
Join-Path $target 'release/wsm.exe'
