#requires -Version 7.0
[CmdletBinding()]
param(
    [ValidateSet('Phase1')][string]$Suite = 'Phase1',
    [string]$RustBin,
    [string]$IosSysroot,
    [string]$IosBuild = "$PSScriptRoot/iNT/build"
)

$ErrorActionPreference = 'Stop'
function Invoke-PhaseCheck {
    # Keep native switches such as Cargo's -p out of PowerShell parameter binding.
    $program, $arguments = $args
    & $program @arguments
    if ($LASTEXITCODE -ne 0) { throw "$program exited with code $LASTEXITCODE" }
}

$oldPath = $env:PATH
try {
    if ($RustBin) {
        $env:PATH = "$(Convert-Path -LiteralPath $RustBin);$env:PATH"
    }
    $build = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($IosBuild)
    if ($IosSysroot) { $system = Convert-Path -LiteralPath $IosSysroot }
    Push-Location -LiteralPath $PSScriptRoot
    try {
        Invoke-PhaseCheck cargo test --locked --release
        Invoke-PhaseCheck cargo test --locked --manifest-path wsm/Cargo.toml -p wsm-fwprep --all-targets
        Invoke-PhaseCheck python -B -m unittest discover -s iNT/tests -p ipa.py -k Launcher
        if ($IosSysroot) {
            Invoke-PhaseCheck cargo build --locked --release
            $metadata = cargo metadata --format-version 1 --no-deps --locked | ConvertFrom-Json
            if ($LASTEXITCODE -ne 0) { throw 'Cannot locate the Cargo target directory' }
            $tool = Join-Path $metadata.target_directory 'release/wsapple.exe'
            Invoke-PhaseCheck python -B integration/ios_data.py --tool $tool --sysroot $system --host "$build/iuwp.exe" --defaults "$build/defaults" --sysroot-probe "$build/sysroot"
        } else {
            Write-Host 'Real iOS Foundation checks pending. Supply -IosSysroot and the iNT test build to run them.'
        }
        Write-Host 'The macOS regression uses a synthetic IPSW and WSM GuestVfs. Official firmware remains a separate check.'
    } finally {
        Pop-Location
    }
} finally {
    $env:PATH = $oldPath
}
