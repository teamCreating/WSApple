#requires -Version 7.3
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
$tag = $env:TAG
$channel = if ($tag.StartsWith('snapshot-')) {
    'Snapshot from main. This development build may contain regressions.'
} else { 'Stable release' }

$url = "$env:GITHUB_SERVER_URL/$env:GITHUB_REPOSITORY"
$sha = $env:GITHUB_SHA
# GitHub keeps published_at when editing a rolling release. Use the current
# snapshot ZIP upload time to order that build against stable publications.
$releases = gh api --paginate "repos/$env:GITHUB_REPOSITORY/releases?per_page=100" --jq '.[] | select(.draft == false and .published_at != null) | .tag_name as $tag | [(if ($tag | startswith("snapshot-")) then ([.assets[] | select(.name == ("WSUAP-" + $tag + "-windows-x64.zip")) | .created_at] | first) else null end) // .published_at, $tag] | @tsv'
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
$certificate = (Get-FileHash 'WSUAP-Publisher.cer').Hash
$download = "$url/releases/download/$tag"
@"
$channel

**Windows x64** · [$($sha.Substring(0, 8))]($url/commit/$sha) · [Build #$env:GITHUB_RUN_NUMBER]($url/actions/runs/$env:GITHUB_RUN_ID)

## Changes

$($items -join "`n")

[Full commit history]($link)

## Downloads

| File | Purpose |
| --- | --- |
| [WSUAP portable ZIP]($download/WSUAP-$tag-windows-x64.zip) | Launcher and runtime |
| [WSUAP MSIX]($download/WSUAP-$tag-windows-x64.msix) | Windows installer |
| [Publisher certificate]($download/WSUAP-Publisher.cer) | Public certificate for MSIX |
| [SHA256SUMS.txt]($download/SHA256SUMS.txt) | Verify downloads |

MSIX is self-signed. Verify the CER SHA-256 before trusting the publisher in Local Machine → Trusted People.
Use the portable ZIP if you prefer to leave certificate trust unchanged.

**CER SHA-256** · $certificate

[Installation and verification]($url/blob/$sha/docs/windows-release.md)
"@ | Set-Content "$env:RUNNER_TEMP/notes.md" -Encoding utf8NoBOM
