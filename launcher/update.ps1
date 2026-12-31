#requires -Version 7.3
param([Parameter(Mandatory)][int]$ParentId, [switch]$Full)
$ErrorActionPreference = 'Stop'
if ((Split-Path -Leaf $PSScriptRoot) -notmatch '^\.update-[0-9a-f]{32}$') { throw 'Invalid staging directory.' }
$root = Split-Path -Parent $PSScriptRoot
$payload = Join-Path $PSScriptRoot 'payload'
$backup = Join-Path $PSScriptRoot 'backup'
$launcher = Join-Path $root 'build/Launcher/WSUAP.Launcher.exe'
$source = if ($Full) { $payload } else { Join-Path $payload 'build/Launcher' }
$parent = Get-Process -Id $ParentId
$lock = [IO.FileStream]::new("$root/.wsuap-update.lock", 'CreateNew', 'Write', 'None', 1, [IO.FileOptions]::DeleteOnClose)
$changes = [Collections.Generic.Stack[object]]::new()
try {
    $files = [IO.Directory]::GetFiles($source, '*', 'AllDirectories')
    if (!$files.Count -or $parent.HasExited) { throw 'Missing payload or launcher.' }
    [Console]::WriteLine('Ready')
    if (!$parent.WaitForExit(30000)) { throw 'Launcher is still running.' }
    try {
        foreach ($file in $files) {
            $relative = [IO.Path]::GetRelativePath($payload, $file)
            $target = Join-Path $root $relative
            $saved = Join-Path $backup $relative
            $directory = [IO.DirectoryInfo]::new([IO.Path]::GetDirectoryName($target))
            while ($directory.FullName -ne $root) {
                if ($directory.Exists -and ($directory.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
                    throw "Linked directory at $directory"
                }
                $directory = $directory.Parent
            }
            [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($target))
            if ([IO.File]::Exists($target)) {
                [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($saved))
                [IO.File]::Move($target, $saved)
            }
            $changes.Push(@($target, $saved))
            [IO.File]::Move($file, $target)
        }
        $start = [Diagnostics.ProcessStartInfo]::new($launcher)
        $start.WorkingDirectory = $root
        $start.UseShellExecute = $true
        $app = [Diagnostics.Process]::Start($start)
        if ($app.WaitForExit(5000) -and $app.ExitCode -ne 0) { throw "Launcher exited with $($app.ExitCode)" }
    } catch {
        $reason = $_.ToString()
        while ($changes.Count) {
            $target, $saved = $changes.Pop()
            [IO.File]::Delete($target)
            if ([IO.File]::Exists($saved)) { [IO.File]::Move($saved, $target) }
        }
        $reason | Set-Content -LiteralPath "$PSScriptRoot/error.log" -ErrorAction SilentlyContinue
        $env:WSUAP_UPDATE_FAILED = $PSScriptRoot
        $restore = [Diagnostics.ProcessStartInfo]::new($launcher)
        $restore.WorkingDirectory = $root
        $restore.UseShellExecute = $true
        [void][Diagnostics.Process]::Start($restore)
        return
    }
    [IO.Directory]::Delete($PSScriptRoot, $true)
} finally {
    $lock.Dispose()
}
