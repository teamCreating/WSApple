#requires -Version 7.0
param([string]$Link, [switch]$Launch, [string]$TimingPath)

$ErrorActionPreference = 'Stop'
if ($Launch) {
    # Run this process on the test desktop. Let Explorer's shell link handler
    # resolve the target, arguments and working directory.
    $start = [Diagnostics.ProcessStartInfo]::new($Link)
    $start.UseShellExecute = $true
    if ($TimingPath) {
        [IO.File]::WriteAllText($TimingPath, [Diagnostics.Stopwatch]::GetTimestamp().ToString([Globalization.CultureInfo]::InvariantCulture))
    }
    $process = [Diagnostics.Process]::Start($start)
    $process.WaitForExit()
    exit $process.ExitCode
}

[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
$details = & "$PSScriptRoot/../tools/ios-shortcut.ps1" -Output $Link @args
$folder = (New-Object -ComObject Shell.Application).NameSpace([IO.Path]::GetDirectoryName($Link))
$identity = $folder.ParseName([IO.Path]::GetFileName($Link)).ExtendedProperty('System.AppUserModel.ID')
@{ home = $details.home; id = $identity } | ConvertTo-Json -Compress
