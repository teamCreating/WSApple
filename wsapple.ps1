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
        $backend = $env:WSUAP_JIT_BACKEND
        if ($backend -and $backend -cne 'unicorn') {
            if ($arch -ne 'X64' -or $backend -cnotin 'dynarmic','x1') {
                throw "Unsupported iOS JIT backend $backend on $arch"
            }
            $hostName = "iuwp-$backend.exe"
            if (!(Test-Path -LiteralPath "$PSScriptRoot/iNT/build/$hostName" -PathType Leaf) -or
                ($backend -eq 'dynarmic' -and !(Test-Path -LiteralPath "$PSScriptRoot/iNT/build/iuwp_wsm.dll" -PathType Leaf))) {
                throw "Missing $backend runtime, run iNT/tools/build-jit.ps1"
            }
        }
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
    'macos' {
        $start.FileName = & "$PSScriptRoot/tools/wsm/host-path.ps1" $PSScriptRoot
    }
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
$profileIndex = -1
$ipcTraceIndex = -1
$policy = $null
$coreMlSession = $null
[void]$start.Environment.Remove('IUWP_BOOT_COREML')
if ($Platform -eq 'ios' -and $args[1] -ceq '--boot') {
    # An explicit request applies only to this boot. Never trust inherited session flags.
    $ipcTraceIndex = [Array]::IndexOf($args, '--trace-boot-ipc')
    if ($ipcTraceIndex -ge 0) {
        if (($args -ceq '--trace-boot-ipc').Count -gt 1) { throw 'Use --trace-boot-ipc only once.' }
        $start.Environment['IUWP_BOOT_IPC_TRACE'] = '1'
    }
    $rootIndex = [Array]::IndexOf($args, '--sysroot')
    $profileIndex = [Array]::IndexOf($args, '--service-profile')
    $dataIndex = [Array]::IndexOf($args, '--system-data')
    $serviceProfile = if ($profileIndex -ge 0) { $args[$profileIndex + 1] } else { 'idroid' }
    if ($serviceProfile -notin 'full', 'idroid' -or ($args -ceq '--service-profile').Count -gt 1 -or
        ($profileIndex -ge 0 -and $args -ccontains '--service-policy')) {
        throw 'Use one --service-profile idroid or --service-profile full.'
    }
    if ($serviceProfile -eq 'idroid' -and $args -cnotcontains '--service-policy') {
        if ($rootIndex -lt 0 -or $dataIndex -lt 0 -or !$args[$rootIndex + 1] -or !$args[$dataIndex + 1] -or
            ($args -ceq '--sysroot').Count -ne 1 -or
            ($args -ceq '--system-data').Count -ne 1) {
            throw 'Use ios --boot --sysroot ROOT --system-data SEPARATE_DATA or explicitly select --service-profile full.'
        }
        $python = "$PSScriptRoot/iNT/.venv/Scripts/python.exe"
        if (!(Test-Path -LiteralPath $python -PathType Leaf)) { $python = 'python' }
        $file = Join-Path ([IO.Path]::GetTempPath()) "wsapple-$([Guid]::NewGuid()).tsv"
        & $python -B "$PSScriptRoot/iNT/tests/idroid_services.py" $args[$rootIndex + 1] --prepare-session $args[$dataIndex + 1] --policy-file $file
        if ($LASTEXITCODE -ne 0) { throw 'Could not prepare iDroid. Existing full volumes require --service-profile full.' }
        $policy = $file
    } elseif ($dataIndex -ge 0 -and $args[$dataIndex + 1] -and
              (Test-Path -LiteralPath (Join-Path $args[$dataIndex + 1] 'iUWP/ios-service-profile'))) {
        throw 'This data volume requires the default iDroid profile.'
    } elseif ($serviceProfile -eq 'full' -and $args -ccontains '--display' -and
              $rootIndex -ge 0 -and $dataIndex -ge 0 -and $args[$rootIndex + 1] -and $args[$dataIndex + 1] -and
              ($args -ceq '--sysroot').Count -eq 1 -and ($args -ceq '--system-data').Count -eq 1 -and
              (Test-Path -LiteralPath (Join-Path $args[$rootIndex + 1] 'System/Library/xpc/launchd.plist') -PathType Leaf)) {
        $python = "$PSScriptRoot/iNT/.venv/Scripts/python.exe"
        if (!(Test-Path -LiteralPath $python -PathType Leaf)) { $python = 'python' }
        & $python -B "$PSScriptRoot/iNT/tests/idroid_services.py" $args[$rootIndex + 1] --prepare-full-display $args[$dataIndex + 1]
        if ($LASTEXITCODE -ne 0) { throw 'Could not prepare the full-service display volume.' }
    }
}
try {
    if ($Platform -eq 'ios' -and $args[1] -ceq '--boot' -and $rootIndex -ge 0 -and
        $args[$rootIndex + 1] -and ($args -ceq '--sysroot').Count -eq 1 -and
        $arch -eq 'X64' -and $env:IUWP_COREML_NPU -ne '0' -and
        (Test-Path -LiteralPath "$PSScriptRoot/iNT/build/npu/iuwp_npu.dll" -PathType Leaf) -and
        (Test-Path -LiteralPath "$PSScriptRoot/iNT/build/Runtime/System/iUWPCoreML.dylib" -PathType Leaf)) {
        try {
            $coreMlSession = [IO.Directory]::CreateTempSubdirectory('wsapple-coreml-')
            $options = @()
            if ($args -ccontains '--trace') { $options += '--verbose' }
            & "$PSScriptRoot/iNT/.venv/Scripts/python.exe" -B "$PSScriptRoot/iNT/tools/system_coreml.py" `
                $args[$rootIndex + 1] $coreMlSession.FullName @options
            if ($LASTEXITCODE -eq 0 -and
                (Test-Path -LiteralPath (Join-Path $coreMlSession.FullName 'arm64e/CoreML.plist') -PathType Leaf)) {
                $start.Environment['IUWP_BOOT_COREML'] = $coreMlSession.FullName
            }
        } catch {
            Write-Warning "System Core ML staging unavailable. $($_.Exception.Message)"
        }
    }
    for ($index = 1; $index -lt $args.Count; ++$index) {
        if ($index -eq $ipcTraceIndex) {
            if ($args -cnotcontains '--trace') { $start.ArgumentList.Add('--trace') }
            continue
        }
        if ($index -eq $profileIndex) { ++$index; continue }
        $start.ArgumentList.Add($args[$index])
        if ($index -eq 1 -and $policy) {
            $start.ArgumentList.Add('--service-policy')
            $start.ArgumentList.Add($policy)
            if ($args -cnotcontains '--idle-exit') { $start.ArgumentList.Add('--idle-exit') }
        }
    }
    $child = [Diagnostics.Process]::Start($start)
    $child.WaitForExit()
    exit $child.ExitCode
} finally {
    if ($child) { $child.Dispose() }
    if ($coreMlSession -and $coreMlSession.Parent.FullName -eq [IO.Path]::TrimEndingDirectorySeparator([IO.Path]::GetTempPath()) -and
        $coreMlSession.Name.StartsWith('wsapple-coreml-') -and !$coreMlSession.LinkTarget) {
        Remove-Item -LiteralPath $coreMlSession.FullName -Recurse -Force -ErrorAction SilentlyContinue
    }
    if ($policy) { Remove-Item -LiteralPath $policy -ErrorAction SilentlyContinue }
}
