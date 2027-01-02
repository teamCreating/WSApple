#requires -Version 7.3
# Build both optional translators against the same iNT sources as the normal host.
[CmdletBinding()]
param([ValidateRange(1, 32)][int]$Jobs = 4)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path "$PSScriptRoot/..").Path
& "$PSScriptRoot/experiments/region/build.ps1"
& "$PSScriptRoot/wsm/build.ps1" -JitAuth -Jobs $Jobs

$dynarmic = "$root/.cache/wsm-jit-auth"
Copy-Item -LiteralPath "$root/build/x1-region/iuwp.exe" -Destination "$root/build/iuwp-x1.exe" -Force
Copy-Item -LiteralPath "$dynarmic/probe.exe" -Destination "$root/build/iuwp-dynarmic.exe" -Force
Copy-Item -LiteralPath "$dynarmic/iuwp_wsm.dll" -Destination "$root/build/iuwp_wsm.dll" -Force
Copy-Item -LiteralPath "$dynarmic/local/vendor/dynarmic/LICENSE.txt" -Destination "$root/build/Dynarmic-LICENSE.txt" -Force
