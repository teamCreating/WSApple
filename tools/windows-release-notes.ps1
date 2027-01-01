#requires -Version 7.3
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
$tag = $env:TAG
$channel = if ($tag.StartsWith('snapshot-')) {
    'Snapshot from main. This development build may contain regressions.'
} else { 'Stable release' }

$url = "$env:GITHUB_SERVER_URL/$env:GITHUB_REPOSITORY"
$sha = $env:GITHUB_SHA
# A Git tag alone does not mean that a build was published.
$releases = gh api --paginate "repos/$env:GITHUB_REPOSITORY/releases?per_page=100" --jq '.[] | select(.draft == false and .published_at != null) | [.published_at, .tag_name] | @tsv'
$previous = $releases | Sort-Object -Descending | ForEach-Object {
    ($_ -split "`t", 2)[1]
} | Where-Object { $_ -cne $tag } | Select-Object -First 1
$range = $sha
$link = "$url/commits/$sha"
if ($previous) {
    $range = "refs/tags/$previous..$sha"
    $link = "$url/compare/$previous...$tag"
}
$changes = git log '--format=%H %s' $range --
$items = foreach ($change in $changes) {
    $hash, $subject = $change -split ' ', 2
    $subject = [Net.WebUtility]::HtmlEncode($subject) -replace '([\[\]*_`\\])', '\$1'
    "- $subject ([$($hash.Substring(0, 8))]($url/commit/$hash))"
}
if (!$items) { $items = 'No new commits since the previous release.' }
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
