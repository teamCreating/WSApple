# Check the archived remote tips against local Git objects without changing refs.
# Run with PowerShell 7. No network, working-tree file scan, or project build is needed.
#requires -Version 7.0
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$root = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '../..')).Path
function Read-SnapshotGit {
    param([string[]]$Arguments)
    $result = & git -C $root -c core.quotepath=false @Arguments
    if ($LASTEXITCODE -ne 0) { throw "Git failed for $($Arguments -join ' ')" }
    $result
}
function Read-SnapshotTree {
    param([string]$Commit)
    $tree = [Collections.Generic.Dictionary[string, string]]::new([StringComparer]::Ordinal)
    foreach ($line in (Read-SnapshotGit -Arguments @('ls-tree', '-rl', $Commit))) {
        $entry = [regex]::Match($line, '^\d+ blob ([0-9a-f]+)\s+(\d+)\t(.+)$')
        if (!$entry.Success) { throw "Unexpected tree entry $line" }
        $tree.Add($entry.Groups[3].Value, $entry.Groups[1].Value + ' ' + $entry.Groups[2].Value)
    }
    return ,$tree
}
$branches = @(Import-Csv -LiteralPath (Join-Path $PSScriptRoot 'branches.csv') -Encoding utf8)
$files = @(Import-Csv -LiteralPath (Join-Path $PSScriptRoot 'files.csv') -Encoding utf8)
$changes = @(Import-Csv -LiteralPath (Join-Path $PSScriptRoot 'changes.csv') -Encoding utf8)
$baseline = @($branches | Where-Object id -CEQ 'B01')
if ($baseline.Count -ne 1) { throw 'Expected one B01 baseline' }
$tip = $baseline[0].commit
$mainTree = Read-SnapshotTree -Commit $tip
$known = [Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
$versions = [Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
$paths = [Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
$blobs = [Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
$representatives = [Collections.Generic.Dictionary[string, string]]::new([StringComparer]::Ordinal)
$index = @{}
$delta = @{}
foreach ($b in $branches) {
    if ($b.id -cnotmatch '^B[0-9]+$' -or !$known.Add($b.id) -or $b.commit -cnotmatch '^[0-9a-f]{40}$') { throw "Invalid branch $($b.id)" }
    $index[$b.id] = [Collections.Generic.Dictionary[string, string]]::new([StringComparer]::Ordinal)
    $delta[$b.id] = [Collections.Generic.Dictionary[string, object]]::new([StringComparer]::Ordinal)
}
foreach ($f in $files) {
    if (!$versions.Add($f.path + ' ' + $f.blob) -or !$f.finding.Trim() -or !$f.review -or !$f.use) { throw "Duplicate or incomplete row for $($f.path)" }
    [void]$paths.Add($f.path)
    [void]$blobs.Add($f.blob)
    if (!$representatives.ContainsKey($f.path)) { $representatives.Add($f.path, $f.representative_blob) }
    if ($representatives[$f.path] -cne $f.representative_blob) { throw "Inconsistent representative $($f.path)" }
    foreach ($id in $f.branches.Split(',')) {
        if (!$known.Contains($id)) { throw "Unknown branch $id" }
        $index[$id].Add($f.path, $f.blob + ' ' + $f.bytes)
    }
}
foreach ($p in $paths) {
    if (!$versions.Contains($p + ' ' + $representatives[$p])) { throw "Missing representative $p" }
    if ($mainTree.ContainsKey($p) -and $mainTree[$p].Split(' ')[0] -cne $representatives[$p]) { throw "Incorrect B01 representative $p" }
}
foreach ($c in $changes) {
    if (!$known.Contains($c.branch) -or !$c.finding.Trim() -or !$c.review) { throw "Invalid change $($c.path)" }
    $delta[$c.branch].Add($c.path, $c)
}
$total = 0
foreach ($b in $branches) {
    $id = $b.id
    $tree = Read-SnapshotTree -Commit $b.commit
    if ($tree.Count -ne $index[$id].Count -or $tree.Count -ne [int]$b.files) { throw "File count mismatch for $id" }
    $total += $tree.Count
    $same = 0
    $added = 0
    foreach ($p in $tree.Keys) {
        if (!$index[$id].ContainsKey($p) -or $tree[$p] -cne $index[$id][$p]) { throw "Mismatched file $id $p" }
        if (!$mainTree.ContainsKey($p)) { $added++ }
        elseif ($tree[$p] -ceq $mainTree[$p]) { $same++ }
    }
    if ($same -ne [int]$b.same -or $added -ne [int]$b.added -or ($tree.Count - $same - $added) -ne [int]$b.changed -or ($mainTree.Count - $tree.Count + $added) -ne [int]$b.absent) { throw "Tree comparison mismatch for $id" }
    $ancestor = Read-SnapshotGit -Arguments @('merge-base', $tip, $b.commit)
    if ($ancestor -cne $b.merge_base) { throw "Merge base mismatch for $id" }
    $diff = @(Read-SnapshotGit -Arguments @('diff', '--no-renames', '--raw', '--no-abbrev', $ancestor, $b.commit, '--'))
    if ($diff.Count -ne $delta[$id].Count -or $diff.Count -ne [int]$b.branch_changes) { throw "Change count mismatch for $id" }
    foreach ($line in $diff) {
        $item = [regex]::Match($line, '^:\d+ \d+ ([0-9a-f]+) ([0-9a-f]+) ([AMD])\t(.+)$')
        if (!$item.Success) { throw "Unexpected change $line" }
        $p = $item.Groups[4].Value
        if (!$delta[$id].ContainsKey($p)) { throw "Unlisted change $id $p" }
        $row = $delta[$id][$p]
        $before = $item.Groups[1].Value -replace '^0+$', ''
        $after = $item.Groups[2].Value -replace '^0+$', ''
        $matchBase = if ($mainTree.ContainsKey($p) -and $mainTree[$p].Split(' ')[0] -ceq $after) { 'yes' } else { 'no' }
        if ($row.status -cne $item.Groups[3].Value -or $row.base_blob -cne $before -or $row.tip_blob -cne $after -or $row.same_as_B01 -cne $matchBase) { throw "Wrong change $id $p" }
    }
}
Write-Output ("Verified {0} branches, {1} entries, {2} paths, {3} path/blob pairs, {4} blobs and {5} changes." -f $branches.Count, $total, $paths.Count, $versions.Count, $blobs.Count, $changes.Count)
