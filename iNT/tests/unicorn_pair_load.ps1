#requires -Version 7.3
param(
    [string]$Zig = "$PSScriptRoot/../.venv/Lib/site-packages/ziglang/zig.exe",
    [Parameter(Mandatory)][string]$Baseline,
    [Parameter(Mandatory)][string]$Candidate,
    [switch]$Stores,
    [ValidateRange(1,100)][int]$Pairs = 12
)
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
$out = New-Item -ItemType Directory -Force "$PSScriptRoot/../build/cpu6"
$inputs = @{ A = $Baseline; B = $Candidate }
$suite = if ($Stores) { 'unicorn_pair_store' } else { 'unicorn_pair_load' }
$samples = if ($Stores) { 20 } else { 15 }
$prefix = if ($Stores) { 'Store' } else { '' }
foreach ($name in 'A','B') {
    $lib = Get-Item -LiteralPath $inputs[$name]
    $exe = Join-Path $out.FullName "$prefix$name.exe"
    & $Zig cc -target x86_64-windows-gnu -O2 -Wall -Wextra "-I$($lib.DirectoryName)/include" "$PSScriptRoot/$suite.c" $lib.FullName -o $exe
    & $exe | Out-Host
}
$lock = [Threading.Mutex]::new($false, 'Local\WSAppleCpuAB94d840c')
$owned = $false
try {
    try { $owned = $lock.WaitOne() } catch [Threading.AbandonedMutexException] { $owned = $true }
    'pair,build,case,sample,thread_cycles_per_pair'
    for ($i = 0; $i -lt $Pairs; $i++) {
        $order = if ($i % 2) { 'B','A' } else { 'A','B' }
        foreach ($name in $order) {
            $lines = & (Join-Path $out.FullName "$prefix$name.exe") --bench
            if ($lines.Count -ne $samples) { throw "Incomplete benchmark for $name" }
            foreach ($line in $lines) { "$i,$name,$line" }
        }
    }
} finally {
    if ($owned) { $lock.ReleaseMutex() }
    $lock.Dispose()
}
