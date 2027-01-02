#requires -Version 7.0
# SPDX-License-Identifier: GPL-3.0-only
[CmdletBinding()]
param([string]$Output = "$PSScriptRoot/../../../build/x1-region")
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path "$PSScriptRoot/../../..").Path
$out = [IO.Path]::GetFullPath($Output, $PWD.Path)
$zig = "$root/.venv/Lib/site-packages/ziglang/zig.exe"
if (!(Test-Path "$root/build/Runtime/iUWPUIKit.dylib") -or !(Test-Path "$root/build/iuwp.exe")) {
    throw 'Prepare the iNT x64 host and UIKit runtime first.'
}
if ($out.TrimEnd('\','/') -eq (Join-Path $root 'build')) {
    throw 'Select an output directory separate from the standard host.'
}
New-Item -ItemType Directory -Force -Path $out | Out-Null
$archive = Join-Path $out 'unicorn.a'
& "$root/tools/build-unicorn.ps1" -Output $archive -LookupRegion -ForwardRegisters
& $zig cc -target x86_64-windows-gnu -O2 -Wall -Wextra "-I$out/include" `
    "$PSScriptRoot/check.c" $archive -lcrypt32 -o "$out/check.exe"
if ($LASTEXITCODE) { throw 'Cannot build the region tests.' }
$oldStats = $env:IUWP_REGION_STATS
$oldCache = $env:IUWP_REGION_CACHE
try {
    $env:IUWP_REGION_STATS = '1'
    $env:IUWP_REGION_CACHE = $null
    & "$out/check.exe" 2> "$out/check.log"
    if ($LASTEXITCODE) {
        Get-Content "$out/check.log" -Tail 8
        throw 'X1 verification failed.'
    }
} finally {
    $env:IUWP_REGION_STATS = $oldStats
    $env:IUWP_REGION_CACHE = $oldCache
}
& "$root/.venv/Scripts/python.exe" -B "$PSScriptRoot/cache_check.py" "$out/check.exe"
if ($LASTEXITCODE) { throw 'X1 cache verification failed.' }
& $zig c++ -target x86_64-windows-gnu -std=c++20 -O2 -Wall -Wextra -municode `
    "-I$root/third_party/idroid" "-I$out/include" "-I$root/src" `
    "$root/src/main.cpp" "$root/src/windows/desktop.cpp" "$root/../engines/ios/unicorn.cpp" `
    $archive -luser32 -lgdi32 -lbcrypt -lntdll -lole32 -luuid -limm32 -lws2_32 -liphlpapi `
    -lcrypt32 -lwinmm -o "$out/iuwp.exe"
if ($LASTEXITCODE) { throw 'Cannot link the region host.' }
if (Test-Path "$root/build/iuwp_phase3.dll") {
    Copy-Item -LiteralPath "$root/build/iuwp_phase3.dll" -Destination $out -Force
}
Write-Output "Built $out/iuwp.exe"
