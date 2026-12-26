#requires -Version 7.0
param([string]$Sysroot)
$ErrorActionPreference = 'Stop'
$os = [Runtime.InteropServices.RuntimeInformation]::OSArchitecture.ToString()
if (!$IsWindows -or $os -ne 'Arm64') { throw 'Windows ARM64 required. This kit has no x64 or translated host.' }
if ($Sysroot) { $Sysroot = (Resolve-Path -LiteralPath $Sysroot).Path }
$out = New-Item -ItemType Directory -Path "$PSScriptRoot/results-$(Get-Date -Format yyyyMMdd-HHmmss-fff)"
$report = [ordered]@{
    time = [DateTimeOffset]::Now.ToString('o')
    os = [Environment]::OSVersion.VersionString
    architecture = $os
    backend = 'native'
    systemBoot = 'not-run'
    firmwareChecks = [bool]$Sysroot
    checks = @()
}

function Test-Case($name, $program, [string[]]$arguments = @(), $expected = 0, $stdout = $null, $stderr = '') {
    $p = [Diagnostics.Process]::new()
    $p.StartInfo.FileName = "$PSScriptRoot/build/$program.exe"
    $p.StartInfo.WorkingDirectory = $PSScriptRoot
    $p.StartInfo.UseShellExecute = $false
    $p.StartInfo.RedirectStandardOutput = $true
    $p.StartInfo.RedirectStandardError = $true
    foreach ($arg in $arguments) { $p.StartInfo.ArgumentList.Add($arg) }
    $check = [ordered]@{ name = $name; passed = $false; expectedExit = $expected }
    try {
        [void]$p.Start()
        $output = $p.StandardOutput.ReadToEndAsync()
        $errors = $p.StandardError.ReadToEndAsync()
        if (!$p.WaitForExit(60000)) {
            $p.Kill($true)
            throw 'Timeout after 60 seconds'
        }
        $check.exitCode = $p.ExitCode
        $check.stdout = $output.GetAwaiter().GetResult().Replace("`r`n", "`n")
        $check.stderr = $errors.GetAwaiter().GetResult().Replace("`r`n", "`n")
        $check.passed = $p.ExitCode -eq $expected -and ($null -eq $stdout -or $check.stdout -ceq $stdout) -and
            ($null -eq $stderr -or $check.stderr -ceq $stderr)
        if ($name -eq 'vectorio' -and $check.passed) {
            $check.passed = [IO.File]::ReadAllText("$out/home/vector.bin") -ceq 'abcdef'
        }
    } catch {
        $check.passed = $false
        $check.error = $_.Exception.Message
    } finally { $p.Dispose() }
    $report.checks += $check
    Write-Host "$(if ($check.passed) { 'PASS' } else { 'FAIL' }) $name"
    $report | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath "$out/report.json" -Encoding utf8
}

foreach ($test in 'native_memory', 'tls', 'scene', 'io_digitizer', 'io_digitizer_event') {
    Test-Case $test $test
}
# The touch test logs panel and HID diagnostics even on success.
Test-Case boot_touch_test boot_touch_test -stderr $null
Test-Case 'boot-statuses' trust_ports @('--boot-statuses')
Test-Case 'service-bootstrap' trust_ports @('--service-bootstrap')
$exe = 'iuwp-native-arm64'
Test-Case hello $exe @('build/hello', 'two words', '123') 42 "Hello from ARM64 iOS!`ntwo words`n123`n"
Test-Case memory $exe @('build/memory') 17 'AB' "ok`n"
Test-Case anonshared $exe @('build/anonshared') 0 "anon shared ok`n"
Test-Case machvm $exe @('build/machvm') 0 'MVM'
Test-Case mementry $exe @('build/mementry') 0 ''
Test-Case ports $exe @('build/ports') 0 "ipc ok`n"
Test-Case notifications $exe @('build/notifications') 0 ''
$homeDir = New-Item -ItemType Directory -Path "$out/home"
Test-Case vectorio $exe @('--home', $homeDir.FullName, 'build/vectorio') 0 "vector ok`n" "vector ok`n"
if ($Sysroot) {
    Test-Case 'dyld-cache' $exe @('--check-system', $Sysroot)
    foreach ($image in 'sbin/launchd', 'System/Library/CoreServices/SpringBoard.app/SpringBoard', 'usr/libexec/backboardd') {
        Test-Case $image codesign @('--static-trust', "$Sysroot/StaticTrustCache", "$Sysroot/$image")
    }
}
Write-Host "Report: $out/report.json"
if ($report.checks.passed -contains $false) { exit 1 }
