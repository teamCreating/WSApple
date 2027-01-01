#requires -Version 7.6
# Run in a fresh pwsh process after building. All replacements use a disposable installation.
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName UIAutomationClient,UIAutomationTypes

function Close-RestartedLauncher([Diagnostics.Process]$Process) {
    $deadline = [DateTime]::UtcNow.AddSeconds(20)
    $condition = [Windows.Automation.PropertyCondition]::new(
        [Windows.Automation.AutomationElement]::AutomationIdProperty, 'CloseButton')
    do {
        $Process.Refresh()
        if ($Process.HasExited) { throw "Unexpected launcher exit: $($Process.ExitCode)" }
        if ($Process.MainWindowHandle -ne [IntPtr]::Zero) {
            # A live release can trigger the startup update prompt during the restart test.
            $window = [Windows.Automation.AutomationElement]::FromHandle($Process.MainWindowHandle)
            $later = $window.FindFirst([Windows.Automation.TreeScope]::Descendants, $condition)
            if ($later -and $later.Current.IsEnabled) {
                $later.GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke()
                Start-Sleep -Milliseconds 400
            }
            if ($Process.CloseMainWindow() -and $Process.WaitForExit(1000)) {
                if ($Process.ExitCode) { throw "Launcher exit code: $($Process.ExitCode)" }
                return
            }
        }
        Start-Sleep -Milliseconds 150
    } while ([DateTime]::UtcNow -lt $deadline)
    throw 'Restarted launcher did not close.'
}
$bin = (Resolve-Path "$PSScriptRoot/../build/Launcher").Path
$assembly = [Reflection.Assembly]::LoadFrom("$bin/WSUAP.Launcher.dll")
$flags = [Reflection.BindingFlags]'NonPublic,Static'
$stagePackage = $assembly.GetType('Launcher.Updater').GetMethod('Stage', $flags)
$parse = $assembly.GetType('Launcher.Support').GetMethod('ParseRelease', $flags)
$version = [version]$assembly.GetName().Version.ToString(3)
$temp = [IO.Directory]::CreateTempSubdirectory('WSUAP update test ')
$root = $temp.FullName
$zip = "$root/test.zip"
$exe = "$root/build/Launcher/WSUAP.Launcher.exe"
$env:INT_MANAGER_PROFILE = "$root/profile"
try {
    $fixture = "$root/fixture/WSUAP"
    [void][IO.Directory]::CreateDirectory("$fixture/build/Launcher")
    [void][IO.Directory]::CreateDirectory("$fixture/iNT/build")
    [void][IO.Directory]::CreateDirectory("$fixture/launcher")
    foreach ($file in 'wsapple.ps1','launcher/install.ps1','iNT/build/iuwp.exe','build/Launcher/check.txt') {
        [IO.File]::WriteAllText("$fixture/$file", 'new')
    }
    foreach ($ext in 'exe','dll','runtimeconfig.json','deps.json') {
        Copy-Item -LiteralPath "$bin/WSUAP.Launcher.$ext" -Destination "$fixture/build/Launcher"
    }
    [IO.Compression.ZipFile]::CreateFromDirectory("$root/fixture", $zip)
    $hash = (Get-FileHash -LiteralPath $zip).Hash
    $metadata = @{ tag_name = "v$version"; assets = @(@{
        name = "WSUAP-v$version-windows-x64.zip"; digest = "sha256:$hash"; size = (Get-Item $zip).Length
    }) } | ConvertTo-Json -Depth 4
    $document = [Text.Json.JsonDocument]::Parse([string]$metadata)
    $release = $parse.Invoke($null, @($document.RootElement))
    if (!$release.Asset -or $release.Version -ne $version) { throw 'Invalid asset selection.' }
    $only = [Text.Json.JsonDocument]::Parse($metadata.Replace("WSUAP-v$version-windows-x64.zip", 'WSUAP-Launcher-windows-x64.zip'))
    $launcherRelease = $parse.Invoke($null, @($only.RootElement))
    if (!$launcherRelease.Asset.LauncherOnly) { throw 'Missing launcher-only update.' }
    [void][IO.Directory]::CreateDirectory("$root/build")
    Copy-Item -LiteralPath $bin -Destination "$root/build/Launcher" -Recurse
    [IO.File]::WriteAllText("$root/wsapple.ps1", 'old')
    [IO.File]::WriteAllText("$root/profile.txt", 'preserve')
    foreach ($mode in 'tampered','launcher','locked','full') {
        $stage = [IO.Directory]::CreateDirectory("$root/.update-$([guid]::NewGuid().ToString('N'))").FullName
        $stream = [IO.MemoryStream]::new([IO.File]::ReadAllBytes($zip))
        if ($mode -eq 'tampered') { $stream.WriteByte(0); $stream.Position = 0 }
        try {
            $asset = if ($mode -eq 'launcher') { $launcherRelease.Asset } else { $release.Asset }
            $task = $stagePackage.Invoke($null, @($stream, $stage, $version, $asset,
                [Progress[int]]::new(), [Threading.CancellationToken]::None))
            [void]$task.GetAwaiter().GetResult()
            if ($mode -eq 'tampered') { throw 'Accepted a damaged archive.' }
        } catch [IO.InvalidDataException] {
            if ($mode -ne 'tampered' -or $_.Exception.Message -notmatch 'SHA-256') { throw }
            Write-Output 'Damaged package rejected'
            continue
        } finally { $stream.Dispose() }
        [IO.File]::WriteAllText("$root/build/Launcher/check.txt", 'old')
        Copy-Item -LiteralPath "$PSScriptRoot/update.ps1" -Destination $stage
        $lock = if ($mode -eq 'locked') { [IO.File]::Open("$root/build/Launcher/zzz.lock", 'Create', 'Write', 'None') }
        if ($lock) { [IO.File]::WriteAllText("$stage/payload/build/Launcher/zzz.lock", 'new') }
        $parent = Start-Process -FilePath pwsh -ArgumentList '-NoProfile','-Command','Start-Sleep 2' -WindowStyle Hidden -PassThru
        try {
            $start = [Diagnostics.ProcessStartInfo]::new('pwsh')
            $start.CreateNoWindow = $true
            $start.RedirectStandardOutput = $true
            foreach ($arg in '-NoProfile','-File',"$stage/update.ps1",'-ParentId',$parent.Id) { $start.ArgumentList.Add($arg) }
            if ($mode -ne 'launcher') { $start.ArgumentList.Add('-Full') }
            $helper = [Diagnostics.Process]::Start($start)
            if ($helper.StandardOutput.ReadLine() -ne 'Ready' -or !$helper.WaitForExit(20000) -or $helper.ExitCode) {
                throw 'Helper failed.'
            }
        } finally { if ($lock) { $lock.Dispose() } }
        Start-Sleep -Milliseconds 1200
        $app = Get-Process WSUAP.Launcher | Where-Object Path -eq ([IO.Path]::GetFullPath($exe))
        if (!$app) { throw "Restart failed ($mode)" }
        Close-RestartedLauncher $app
        $expected = if ($mode -eq 'locked') { 'old' } else { 'new' }
        if ([IO.File]::ReadAllText("$root/build/Launcher/check.txt") -ne $expected) { throw "Launcher mismatch ($mode)" }
        $runtime = if ($mode -eq 'full') { 'new' } else { 'old' }
        if ([IO.File]::ReadAllText("$root/wsapple.ps1") -ne $runtime) { throw "Runtime mismatch ($mode)" }
        if ([IO.File]::ReadAllText("$root/profile.txt") -ne 'preserve') { throw 'Unrelated file changed.' }
        if ((Test-Path -LiteralPath "$stage/error.log") -ne ($mode -eq 'locked')) { throw 'Unexpected rollback status.' }
        Write-Output "Restart and file checks OK ($mode)"
    }
} finally {
    if ($app -and !$app.HasExited -and $app.Path -eq [IO.Path]::GetFullPath($exe)) {
        $app.Kill()
        [void]$app.WaitForExit(5000)
    }
    $temp.Delete($true)
}
