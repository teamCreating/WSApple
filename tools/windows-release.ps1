#requires -Version 7.3
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
$snapshot = $env:GITHUB_REF -eq 'refs/heads/main'
$stable = git tag --merged HEAD --sort=-version:refname |
    Where-Object { $_ -cmatch '^v\d+\.\d+\.\d+$' }
if ($snapshot) {
    $base = if ($stable) { @($stable)[0].Substring(1) } else { '0.0.0' }
    $version = "$base.$env:GITHUB_RUN_NUMBER"
    $revision = ([version]$version).Revision
    if ($revision -lt 1 -or $revision -gt 65534) {
        throw 'Snapshot revision outside the assembly version range.'
    }
    $tag = "snapshot-$version"
} else {
    $tag = $env:GITHUB_REF_NAME
    if ($tag -cnotmatch '^v\d+\.\d+\.\d+$') { throw "Unexpected release tag $tag" }
    $version = $tag.Substring(1)
}
"tag=$tag", "version=$version" | Add-Content $env:GITHUB_OUTPUT
