#requires -Version 7.0
# SPDX-License-Identifier: GPL-3.0-only
[CmdletBinding()]
param()

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
. "$repo/tools/wsm/dynarmic.ps1"
Initialize-WsmDynarmic -SourceDirectory "$repo/wsm" -CacheDirectory "$repo/.cache/wsm-probe"
