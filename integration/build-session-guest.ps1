#requires -Version 7.0
[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidateSet('ios', 'macos')][string]$Platform,
    [Parameter(Mandatory)][string]$Output,
    [string]$ZigPath = "$PSScriptRoot/../iNT/.venv/Lib/site-packages/ziglang/zig.exe",
    [string]$Linker
)

$ErrorActionPreference = 'Stop'
if (!$Linker) {
    $Linker = (Get-Command ld64.lld -ErrorAction SilentlyContinue).Source
    if (!$Linker) {
        $sysroot = & rustc --print sysroot
        $target = & rustc --print host-tuple
        $Linker = Join-Path $sysroot "lib/rustlib/$target/bin/rust-lld.exe"
    }
}
$linkArgs = @()
if ([IO.Path]::GetFileNameWithoutExtension($Linker) -eq 'rust-lld') {
    $linkArgs = @('-flavor', 'darwin')
}
$version = if ($Platform -eq 'ios') { '17.0' } else { '13.0' }
$object = [IO.Path]::GetTempFileName()
try {
    & $ZigPath clang -target "arm64-apple-$Platform$version" -O2 -Wall -Wextra -Werror -ffreestanding -fno-stack-protector -c "$PSScriptRoot/session_guest.c" -o $object
    if ($LASTEXITCODE) { throw "Guest compile failed with code $LASTEXITCODE" }
    & $Linker @linkArgs -arch arm64 -platform_version $Platform $version $version -fixup_chains -e _main -o $Output $object "$PSScriptRoot/session_guest.tbd"
    if ($LASTEXITCODE) { throw "Guest link failed with code $LASTEXITCODE" }
} finally {
    Remove-Item -LiteralPath $object -Force
}
