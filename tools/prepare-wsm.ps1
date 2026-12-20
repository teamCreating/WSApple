#requires -Version 7.0
# SPDX-License-Identifier: GPL-3.0-only
[CmdletBinding()]
param()

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
. "$repo/iNT/tools/wsm/dependencies.ps1"

# Publish the adapted dependency only after every archive and patch has passed.
$vendor = Join-Path $repo 'wsm/vendor'
$dest = Join-Path $vendor 'dynarmic'
if (Test-Path -LiteralPath $dest) {
    throw "Already present at $dest. Keep your existing checkout or move it aside to prepare a new one."
}
$cache = (New-Item -ItemType Directory -Force -Path "$repo/.local/wsm-sources").FullName
$stage = (New-Item -ItemType Directory -Path "$cache/$([guid]::NewGuid())").FullName
try {
    Install-WsmSources -Cache $cache -Root $stage -VendorOnly
    New-Item -ItemType Directory -Force -Path $vendor | Out-Null
    [IO.Directory]::Move("$stage/vendor/dynarmic", $dest)
} finally {
    if ((Split-Path -Parent $stage) -eq $cache) {
        Remove-Item -LiteralPath $stage -Recurse -Force
    }
}
