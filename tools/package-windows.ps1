#requires -Version 7.3
[CmdletBinding()]
param([string]$OutputDirectory = "$PSScriptRoot/../build/dist")

$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
$output = (New-Item -ItemType Directory -Force -Path $OutputDirectory).FullName
$name = 'hosts.zip'
$stage = [IO.Directory]::CreateTempSubdirectory('wsuap-').FullName

# Keep the launcher layout. Never collect whole build trees or local guest data.
$files = @(
    'wsapple.ps1', 'tools/wsm/host-path.ps1', 'docs/windows-release.md'
    'wsm/target/release/wsapple.exe', 'wsm/target/release/wsapple-window.exe'
    'wsm/target/release/wsm.exe', 'wsm/target/release/wsm-sessiond.exe'
    'wsm/target/release/wsm-fwprep.exe'
    'iNT/build/iuwp-x1.exe', 'iNT/build/iuwp-dynarmic.exe'
    'iNT/build/iuwp_wsm.dll', 'iNT/build/Dynarmic-LICENSE.txt'
    'iNT/build/iuwp.exe', 'iNT/build/hello'
    'iNT/build/iuwp_phase3.dll', 'iNT/build/phase3-sessiond.exe'
    'iNT/build/Runtime/iUWPUIKit.dylib', 'iNT/build/Runtime/iUWPPasteboard.dylib'
    'iNT/build/Runtime/iUWPPasted', 'iNT/build/Runtime/iUWPGPU.bundle/Info.plist'
    'iNT/build/Runtime/iUWPGPU.bundle/iUWPGPU'
    'iNT/tools/session-variables.txt', 'iNT/tools/container.paths'
    'iNT/tools/ipa.py', 'iNT/tools/ipa_icons.py'
    'iNT/tools/ipa_services.py', 'iNT/third_party/idroid/scripts/ipa_preflight.py'
    'wsm/LICENSE', 'core/macho/LICENSE', 'iNT/tools/wsm/phase3/PASTEBOARD-NOTICES.txt'
    'iNT/third_party/idroid/LICENSE', 'iNT/third_party/ioswine/LICENSE'
    'iNT/third_party/x86sim/LICENSE', 'iNT/build/x64/COPYING'
    'iNT/build/x64/COPYING_GLIB', 'iNT/build/x64/COPYING.LGPL2'
)
Push-Location "$PSScriptRoot/.."
try {
    $archive = "$stage/$name"
    & "$env:SystemRoot/System32/tar.exe" -a -cf $archive @files
    Expand-Archive -LiteralPath $archive -DestinationPath "$stage/runtime"
    $runtime = "$stage/runtime"
    $python = './iNT/.venv/Scripts/python.exe'
    & $python -B integration/darwin.py "$runtime/iNT/build/iuwp.exe" `
        "$runtime/wsm/target/release/wsm.exe" --launcher "$runtime/wsapple.ps1"
    & $python -B -c 'import sys; sys.path.insert(0, "iNT/tests"); import ipa; ipa.package(sys.argv[1])' "$stage/test.ipa"
    & $python -B "$runtime/iNT/tools/ipa.py" --library "$stage/library" install "$stage/test.ipa"
    $hash = (Get-FileHash -LiteralPath $archive -Algorithm SHA256).Hash.ToLowerInvariant()
    Copy-Item -LiteralPath $archive -Destination $output -Force
    Set-Content -LiteralPath "$output/$name.sha256" -Value "$hash  $name" -Encoding ascii -NoNewline
} finally {
    Pop-Location
    Remove-Item -LiteralPath $stage -Recurse -Force
}
