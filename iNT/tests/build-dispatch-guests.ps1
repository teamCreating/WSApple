#requires -Version 7.3
# Build identical x64 console hosts, including a test-only dispatch sink.
param(
    [Parameter(Mandatory)][string]$Baseline,
    [Parameter(Mandatory)][string]$Candidate,
    [Parameter(Mandatory)][string]$Include,
    [string]$Output = "$PSScriptRoot/../build/dispatch-guests",
    [string]$Zig = "$PSScriptRoot/../.venv/Lib/site-packages/ziglang/zig.exe",
    [switch]$ProfileBudget
)
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
$out = (New-Item -Force -ItemType Directory -Path $Output).FullName
$archives = @{ A = (Resolve-Path $Baseline).Path; B = (Resolve-Path $Candidate).Path }
$Include = (Resolve-Path $Include).Path
$Zig = (Resolve-Path $Zig).Path
Push-Location "$PSScriptRoot/.."
try {
    $flags = @('-target', 'x86_64-windows-gnu', '-std=c++20', '-O2', '-municode',
               '-Ithird_party/idroid', "-I$Include", '-Isrc')
    $libs = @('-luser32', '-lgdi32', '-lbcrypt', '-lntdll', '-lole32', '-luuid',
              '-limm32', '-lws2_32', '-liphlpapi', '-lcrypt32', '-lwinmm')
    $engine = '../engines/ios/unicorn.cpp'
    if ($ProfileBudget) {
        # Only patch a private build copy. The production host keeps its original counters.
        $temporary = [IO.Directory]::CreateTempSubdirectory('unicorn-budget-')
        $engine = Join-Path $temporary.FullName 'unicorn.cpp'
        $source = Get-Content -LiteralPath '../engines/ios/unicorn.cpp' -Raw
        [IO.File]::WriteAllText($engine, $source.Replace("`r`n", "`n"))
        (Get-Content -LiteralPath "$PSScriptRoot/guest-budget.patch" -Raw).Replace("`r`n", "`n") |
            git -C $temporary.FullName apply --no-index --whitespace=error -
        $flags += '-I../engines/ios'
    }
    foreach ($file in 'src/main.cpp', 'src/windows/desktop.cpp', $engine) {
        $name = [IO.Path]::GetFileNameWithoutExtension($file)
        & $Zig c++ @flags -Diuwp_dispatch_stats=record_guest_dispatch -c $file -o "$out/$name.o"
    }
    & $Zig c++ @flags -c tests/unicorn_dispatch_guest.cpp -o "$out/report.o"
    foreach ($name in 'A', 'B') {
        & $Zig c++ -target x86_64-windows-gnu -municode "$out/main.o" "$out/desktop.o" "$out/unicorn.o" "$out/report.o" $archives[$name] @libs -o "$out/$name.exe"
    }
} finally {
    if ($ProfileBudget -and $temporary) {
        if (Test-Path -LiteralPath $engine -PathType Leaf) { Remove-Item -LiteralPath $engine }
        $temporary.Delete()
    }
    Pop-Location
}
