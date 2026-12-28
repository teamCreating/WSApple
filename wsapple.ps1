#requires -Version 7.3
# Launch a new session. Worker and service launches stay inside their runtime.
# Keep native flags (including WSM's standalone --) out of parameter binding.
$ErrorActionPreference = 'Stop'
$Platform = $args[0]
if ($Platform -notin 'ios', 'ipa', 'system-ipa', 'macos') {
    throw 'Usage: ./wsapple.ps1 <ios|ipa|system-ipa|macos> [native arguments...]'
}
$start = [Diagnostics.ProcessStartInfo]::new()
$start.UseShellExecute = $false
$start.WorkingDirectory = $PWD.ProviderPath
switch ($Platform) {
    'ios' {
        $arch = [Runtime.InteropServices.RuntimeInformation]::OSArchitecture
        $hostName = if ($arch -eq 'Arm64') { 'iuwp-arm64.exe' } else { 'iuwp.exe' }
        $start.FileName = "$PSScriptRoot/iNT/build/$hostName"
    }
    'ipa' {
        $start.FileName = "$PSScriptRoot/iNT/.venv/Scripts/python.exe"
        $start.ArgumentList.Add("$PSScriptRoot/iNT/tools/ipa.py")
    }
    'system-ipa' {
        $venvPython = "$PSScriptRoot/iNT/.venv/Scripts/python.exe"
        if (Test-Path -LiteralPath $venvPython -PathType Leaf) {
            $start.FileName = $venvPython
        } else {
            $fallbackPython = Get-Command python -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
            $start.FileName = if ($fallbackPython) { $fallbackPython.Source } else { $venvPython }
        }
        $start.ArgumentList.Add("$PSScriptRoot/iNT/tools/system_ipa.py")
    }
    'macos' { $start.FileName = "$PSScriptRoot/wsm/target/release/wsm.exe" }
}
if (!(Test-Path -LiteralPath $start.FileName -PathType Leaf)) {
    $target = if ($Platform -eq 'macos') { 'WSM' } else { 'iNT' }
    throw "Missing $($start.FileName). Run ./build.ps1 -Target $target first."
}

# The two session protocols share an environment variable name, but their
# capabilities cannot be reused across independent launches.
$private = Get-Content -LiteralPath "$PSScriptRoot/iNT/tools/session-variables.txt"
foreach ($key in $private + @('WSM_SESSION_JOB', 'WSM_PHASE5', 'IUWP_PRIVATE_APP_GROUP')) {
    [void]$start.Environment.Remove($key)
}
for ($index = 1; $index -lt $args.Count; ++$index) { $start.ArgumentList.Add($args[$index]) }
$child = [Diagnostics.Process]::Start($start)
try {
    $child.WaitForExit()
    exit $child.ExitCode
} finally {
    $child.Dispose()
}
