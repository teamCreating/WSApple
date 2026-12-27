#requires -Version 7.0
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Workspace,
    [Parameter(Mandatory)][string]$App,
    [Parameter(Mandatory)][string]$Output,
    [string]$Isolated,
    [switch]$Temporary,
    [string]$Tool = "$PSScriptRoot/../wsm/target/release/wsapple.exe",
    [string]$Python = (Get-Command python.exe -CommandType Application | Select-Object -First 1).Source,
    [string]$HostPath,
    [ValidatePattern('^\d+(\.\d+)?x\d+(\.\d+)?(@\d+(\.\d+)?)?$')][string]$Display,
    [string]$TraceDirectory,
    [ValidateSet('off', 'loopback', 'client')][string]$Network
)

$ErrorActionPreference = 'Stop'
if ($PSBoundParameters.ContainsKey('Isolated') -and $Temporary) { throw 'Use either -Isolated or -Temporary' }

function ConvertTo-ShortcutArgument([string]$Value) {
    # Escape quotes and trailing backslashes using the Windows argv rules.
    return '"' + (($Value -replace '(\\*)"', '$1$1\"') -replace '(\\+)$', '$1$1') + '"'
}

$destination = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Output)
if ([IO.Path]::GetExtension($destination) -ine '.lnk') { throw 'Output must be a .lnk file' }
if (Test-Path -LiteralPath $destination) { throw "Output already exists at $destination" }
$target = Convert-Path -LiteralPath (Join-Path (Split-Path -Parent (Convert-Path -LiteralPath $Tool)) 'wsapple-window.exe')
$workspace = Convert-Path -LiteralPath $Workspace
$arguments = @("--workspace=$workspace", "--app=$App")
if ($PSBoundParameters.ContainsKey('Isolated')) { $arguments += "--isolated=$Isolated" }
if ($Temporary) { $arguments += '--temporary' }
if ($PSBoundParameters.ContainsKey('Network')) { $arguments += "--network=$($Network.ToLowerInvariant())" }

# Use the same verified selector as a launch. A temporary link has no
# persistent identity, so it must not create or stamp a default container.
# Rust writes UTF-8 JSON even when the shell inherits an OEM console code page.
# Decode the path before passing it to Win32 for the directory's file identity.
$previousEncoding = [Console]::OutputEncoding
try {
    [Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
    $details = & $Tool window @arguments --describe
    if ($LASTEXITCODE) { throw "Cannot resolve $App in $workspace" }
    $session = $details | ConvertFrom-Json
} finally {
    [Console]::OutputEncoding = $previousEncoding
}
$arguments += "--python=$(Convert-Path -LiteralPath $Python)"
if ($HostPath) { $arguments += "--host=$(Convert-Path -LiteralPath $HostPath)" }
if ($Display) { $arguments += "--display=$Display" }
if ($TraceDirectory) { $arguments += "--trace-dir=$(Convert-Path -LiteralPath $TraceDirectory)" }

if (!('Iuwp.Library.ShortcutIdentity' -as [type])) {
    Add-Type -Path "$PSScriptRoot/../iNT/src/library/ShortcutIdentity.cs"
}
$staging = Join-Path ([IO.Path]::GetDirectoryName($destination)) "$([guid]::NewGuid()).lnk"
try {
    $command = ($arguments | ForEach-Object { ConvertTo-ShortcutArgument $_ }) -join ' '
    $icon = [Iuwp.Library.ShortcutIdentity]::IconPath((Join-Path $session.installation 'data'))
    [Iuwp.Library.ShortcutIdentity]::Create($staging, $target, [IO.Path]::GetDirectoryName($target), $command, $icon)
    if (!$Temporary) { [Iuwp.Library.ShortcutIdentity]::Stamp($staging, $session.home) }
    [IO.File]::Move($staging, $destination)
    $session
} finally {
    [IO.File]::Delete($staging)
}
