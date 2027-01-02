#requires -Version 7
[CmdletBinding()]
param(
    [int[]]$Cores,
    [ValidateRange(1, 1000)][int]$Groups = 12,
    [string]$Output = "$PSScriptRoot/../../../build/p2"
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path "$PSScriptRoot/../../..").Path
$zig = "$root/.venv/Lib/site-packages/ziglang/zig.exe"
$folder = (New-Item -ItemType Directory -Force -Path $Output).FullName
foreach ($name in 'baseline', 'candidate') {
    $forward = $name -eq 'candidate'
    $lib = "$folder/$name/unicorn.a"
    & "$root/tools/build-unicorn.ps1" -Output $lib -ForwardRegisters:$forward
    $options = @()
    if ($forward) { $options += '-DFORWARD_REGISTERS' }
    & $zig cc -target x86_64-windows-gnu -O2 -Wall -Wextra @options "-I$folder/$name/include" `
        "$PSScriptRoot/probe.c" $lib -o "$folder/$name.exe"
    if ($LASTEXITCODE) { throw "Cannot compile $name" }
    & "$folder/$name.exe"
    if ($LASTEXITCODE) { throw "$name failed" }
    & $zig cc -target x86_64-windows-gnu -O2 -Wall -Wextra "-I$folder/$name/include" `
        "$PSScriptRoot/shared.c" $lib -o "$folder/$name-shared.exe"
    if ($LASTEXITCODE) { throw "Cannot compile $name shared tests" }
    & "$folder/$name-shared.exe"
    if ($LASTEXITCODE) { throw "$name shared tests failed" }
}
if ($Cores) {
    if ($Cores.Count -ne 2) { throw 'Specify exactly two logical CPUs.' }
    & "$root/.venv/Scripts/python.exe" "$PSScriptRoot/compare.py" $folder --cores @Cores --groups $Groups
    if ($LASTEXITCODE) { throw 'Measurement failed' }
}
