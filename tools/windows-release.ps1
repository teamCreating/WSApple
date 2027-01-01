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
    $channel = 'Snapshot from main. This development build may contain regressions.'
    $patterns = @('--match=snapshot-[0-9]*', '--match=v[0-9]*.[0-9]*.[0-9]*')
} else {
    $tag = $env:GITHUB_REF_NAME
    if ($tag -cnotmatch '^v\d+\.\d+\.\d+$') { throw "Unexpected release tag $tag" }
    $version = $tag.Substring(1)
    $channel = 'Stable release'
    $patterns = @('--match=v[0-9]*.[0-9]*.[0-9]*')
}
"tag=$tag", "version=$version" | Add-Content $env:GITHUB_OUTPUT

$url = "$env:GITHUB_SERVER_URL/$env:GITHUB_REPOSITORY"
$sha = $env:GITHUB_SHA
$previous = git describe --tags --always --abbrev=0 @patterns --exclude=$tag --exclude='v*-*' HEAD
$range = 'HEAD'
$link = "$url/commits/$sha"
if ($previous -match '^(snapshot-|v)') {
    $range = "$previous..HEAD"
    $link = "$url/compare/$previous...$tag"
}
$changes = git log --no-merges -n 20 '--format=%H %s' $range
$items = foreach ($change in $changes) {
    $hash, $subject = $change -split ' ', 2
    $subject = [Net.WebUtility]::HtmlEncode($subject) -replace '([\[\]*_`\\])', '\$1'
    "- $subject ([$($hash.Substring(0, 8))]($url/commit/$hash))"
}
if (!$items) { $items = 'See the full commit history below.' }
@"
$channel

**Windows x64** · [$($sha.Substring(0, 8))]($url/commit/$sha) · [Build #$env:GITHUB_RUN_NUMBER]($url/actions/runs/$env:GITHUB_RUN_ID)

## Changes

$($items -join "`n")

[Full commit history]($link)

## Downloads

| File | Purpose |
| --- | --- |
| WSApple-windows-x64.zip | Command-line hosts and runtime |
| WSUAP-Launcher-windows-x64.zip | Desktop launcher update |

Verify each ZIP against its matching SHA-256 file before extracting.
[Installation and verification]($url/blob/$sha/docs/windows-release.md)
"@ | Set-Content "$env:RUNNER_TEMP/notes.md" -Encoding utf8NoBOM
