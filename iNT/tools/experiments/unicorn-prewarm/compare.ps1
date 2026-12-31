#requires -Version 7
param(
    [string]$Zig = "$PSScriptRoot/../../../.venv/Lib/site-packages/ziglang/zig.exe",
    [string]$Library = "$PSScriptRoot/../../../build/x64/unicorn.a",
    [ValidateRange(1, 100)][int]$Pairs = 12
)
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
$lib = Get-Item -LiteralPath $Library
$out = New-Item -ItemType Directory -Force "$PSScriptRoot/../../../build/prewarm"
$probe = Join-Path $out.FullName 'probe.exe'
$history = Join-Path $out.FullName 'history.bin'
& $Zig cc -target x86_64-windows-gnu -O2 -Wall -Wextra "-I$($lib.DirectoryName)/include" "$PSScriptRoot/bench.c" $lib.FullName -lbcrypt -o $probe
$lock = [Threading.Mutex]::new($false, 'Local\WSAppleCpuAB94d840c')
$owned = $false
try {
    try { $owned = $lock.WaitOne() } catch [Threading.AbandonedMutexException] { $owned = $true }
    & $probe train $history | Out-Host
    & $probe verify $history | Out-Host
    'pair,mode,precompiled,compiled_during_run,prepare_ms,execute_ms,total_ms'
    for ($i = 0; $i -lt $Pairs; $i++) {
        $order = if ($i % 2) { 'warm','cold' } else { 'cold','warm' }
        foreach ($mode in $order) {
            $line = & $probe $mode $history
            "$i,$line"
        }
    }
} finally {
    if ($owned) { $lock.ReleaseMutex() }
    $lock.Dispose()
}
