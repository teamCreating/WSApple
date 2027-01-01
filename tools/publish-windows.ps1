#requires -Version 7.3
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
$tag = $env:TAG
$repo = $env:GITHUB_REPOSITORY
$sha = $env:GITHUB_SHA
$notes = "$env:RUNNER_TEMP/notes.md"
$assets = @("WSUAP-$tag-windows-x64.zip", "WSUAP-$tag-windows-x64.msix", 'WSUAP-Publisher.cer', 'SHA256SUMS.txt')
if ($env:GITHUB_REF -ne 'refs/heads/main') {
    gh release create $tag --verify-tag --latest=false --title "WSUAP $tag · Windows x64" --notes-file $notes @assets
    return
}
if ($tag -cnotmatch '^snapshot-(\d+\.\d+\.\d+\.\d+)$') { throw "Unexpected snapshot tag $tag" }
$title = "WSUAP Snapshot $($Matches[1]) · Windows x64"
if ((gh api "repos/$repo/commits/main" --jq .sha) -ne $sha) {
    Write-Output "Skipping superseded snapshot for $sha"
    return
}
# Keep the release ID, while giving each build a tag that existing launchers understand.
$snapshots = @(gh api --paginate "repos/$repo/releases?per_page=100" --jq '.[] | select(.draft == false) | .tag_name' |
    Where-Object { $_ -cmatch '^snapshot-\d+\.\d+\.\d+\.\d+$' } |
    Sort-Object { [version]$_.Substring(9) } -Descending)
if (!$snapshots.Count) {
    gh release create $tag --target $sha --latest --title $title --notes-file $notes @assets
} else {
    $old = $snapshots[0]
    # Upload the new binaries before switching the visible version. Keep older
    # Git tags so historical comparisons continue to resolve.
    gh release upload $old @assets --clobber
    gh release edit $old --tag $tag --target $sha --latest --title $title --notes-file $notes
    $names = gh release view $tag --json assets --jq '.assets[].name'
    foreach ($name in $names) {
        if ($name -cmatch '^WSUAP-snapshot-\d+\.\d+\.\d+\.\d+-windows-x64\.(zip|msix)$' -and $name -notin $assets) {
            gh release delete-asset $tag $name --yes
        }
    }
}
if ((gh api "repos/$repo/releases/latest" --jq .tag_name) -cne $tag) { throw 'Snapshot is not Latest' }
if ((gh api "repos/$repo/git/ref/tags/$tag" --jq .object.sha) -ne $sha) { throw 'Snapshot commit mismatch' }
foreach ($duplicate in ($snapshots | Select-Object -Skip 1)) {
    gh release delete $duplicate --yes
}
