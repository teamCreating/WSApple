#requires -Version 7.4
# Exercise the real WinUI window with an isolated profile. No downloads or boot.
param([string]$Sysroot, [string]$Ipa, [string]$Identifier, [switch]$ExpectUpdate, [string]$WsmDirectory)
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path "$PSScriptRoot/..").Path
$exe = "$repo/build/Launcher/WSUAP.Launcher.exe"
if (!(Test-Path -LiteralPath $exe)) { throw 'Run ./launcher/build.ps1 first.' }
if ($Ipa -and (!$Sysroot -or !$Identifier)) { throw 'Specify -Sysroot and -Identifier for the IPA test.' }
Add-Type -AssemblyName UIAutomationClient,UIAutomationTypes
$profile = Join-Path $repo "build/launcher-check-$([guid]::NewGuid().ToString('N'))"
$settings = Join-Path $profile 'Launcher'
[void][IO.Directory]::CreateDirectory($settings)

function Wait-LauncherElement([string]$name, [switch]$ById) {
    $property = if ($ById) { [Windows.Automation.AutomationElement]::AutomationIdProperty }
                else { [Windows.Automation.AutomationElement]::NameProperty }
    $condition = [Windows.Automation.PropertyCondition]::new($property, $name)
    $deadline = [DateTime]::UtcNow.AddSeconds(30)
    do {
        if ($app.HasExited) { throw "Launcher exited with $($app.ExitCode)" }
        $app.Refresh()
        if ($app.MainWindowHandle -ne [IntPtr]::Zero) {
            $window = [Windows.Automation.AutomationElement]::FromHandle($app.MainWindowHandle)
            $element = $window.FindFirst([Windows.Automation.TreeScope]::Descendants, $condition)
            if ($element -and $element.Current.IsEnabled) { return $element }
        }
        Start-Sleep -Milliseconds 150
    } while ([DateTime]::UtcNow -lt $deadline)
    throw "Missing launcher element: $name"
}

function Invoke-LauncherButton([string]$name) {
    $element = Wait-LauncherElement $name
    $element.GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke()
}

function Test-StartupPrompt {
    if (!$ExpectUpdate) { return }
    $primary = Wait-LauncherElement 'PrimaryButton' -ById
    $dialog = [Windows.Automation.TreeWalker]::ControlViewWalker.GetParent($primary)
    $condition = [Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::AutomationIdProperty, 'CloseButton')
    while ($dialog -and !($later = $dialog.FindFirst([Windows.Automation.TreeScope]::Descendants, $condition))) {
        $dialog = [Windows.Automation.TreeWalker]::ControlViewWalker.GetParent($dialog)
    }
    if (!$later) { throw 'Missing update dismissal button.' }
    $later.GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke()
    Start-Sleep -Milliseconds 500
    [void](Wait-LauncherElement 'InstallUpdate' -ById)
    Write-Output 'Startup update prompt and deferred installation OK'
}

function Test-WsmActivation($instance) {
    if (Get-Process -Name Wsm.Launcher -ErrorAction SilentlyContinue) {
        throw 'Close the existing WSM launcher before running the isolated activation test.'
    }
    $button = Wait-LauncherElement "MacShow-$($instance.id)" -ById
    $button.GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke()
    $deadline = [DateTime]::UtcNow.AddSeconds(30)
    $native = $null
    try {
        do {
            if (!$native) {
                $child = Get-CimInstance Win32_Process -Filter "ParentProcessId=$($app.Id) AND Name='Wsm.Launcher.exe'"
                if ($child) { $native = Get-Process -Id $child.ProcessId }
            }
            if ($native) {
                $native.Refresh()
                if ($native.HasExited) { throw 'WSM closed before selecting the instance.' }
                if ($native.MainWindowHandle -ne [IntPtr]::Zero) {
                    $window = [Windows.Automation.AutomationElement]::FromHandle($native.MainWindowHandle)
                    $condition = [Windows.Automation.PropertyCondition]::new(
                        [Windows.Automation.AutomationElement]::AutomationIdProperty, 'Heading')
                    $heading = $window.FindFirst([Windows.Automation.TreeScope]::Descendants, $condition)
                    if ($heading -and $heading.Current.Name -eq $instance.name) {
                        Write-Output 'Native WSM opened the selected instance OK'
                        return
                    }
                }
            }
            Start-Sleep -Milliseconds 200
        } while ([DateTime]::UtcNow -lt $deadline)
        throw 'WSM did not display the expected instance.'
    } finally {
        if ($native -and !$native.HasExited) {
            [void]$native.CloseMainWindow()
            if (!$native.WaitForExit(5000)) { $native.Kill() }
        }
    }
}

function Test-LauncherPlatforms {
    function Select-Platform([string]$id) {
        $tab = Wait-LauncherElement $id -ById
        $tab.GetCurrentPattern([Windows.Automation.SelectionItemPattern]::Pattern).Select()
    }
    Select-Platform 'MacTab'
    [void](Wait-LauncherElement 'MacConnect' -ById)
    if ($WsmDirectory) {
        [void](Wait-LauncherElement 'MacEmpty' -ById)
        $storage = Join-Path $profile 'WSM/Instances'
        $id = [guid]::NewGuid().ToString('N')
        $instance = @{
            id=$id; name='WSM 测试'; revision=1; version='27.3'; build='26C62'; runtimeId=('a' * 64)
            runtime=(Join-Path $profile 'offline'); data=(Join-Path $storage "$id/Data"); dataKey='offline'
            displayPolicy='follow'; guestScale='auto'; view='fit'; width=1920; height=1080
        }
        $fixture = @{ schemaVersion=1; storage=$storage; selected=$id; instances=@($instance) }
        [IO.File]::WriteAllText("$profile/WSM/library.json", ($fixture | ConvertTo-Json -Depth 6))
        (Wait-LauncherElement 'MacRefresh' -ById).GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke()
        [void](Wait-LauncherElement $instance.name)
        [void](Wait-LauncherElement 'MacOpen' -ById)
        [void](Wait-LauncherElement "MacEdit-$id" -ById)
        Write-Output 'WSM store, empty library and refreshed instance OK'
        Test-WsmActivation $instance
    }
    Select-Platform 'IosTab'
    [void](Wait-LauncherElement '下载 IPSW')
    Write-Output 'Platform switching without iOS firmware OK'
}

function Test-LauncherStorage {
    $log = Join-Path $settings 'app-20260101-120000000Z.log'
    $keep = Join-Path $settings 'other.log'
    [IO.File]::WriteAllText($log, 'fixture')
    [IO.File]::WriteAllText($keep, 'keep')
    function Invoke-StorageControl([string]$id) {
        (Wait-LauncherElement $id -ById).GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke()
    }
    Invoke-StorageControl 'ManageStorage'
    foreach ($button in 'CloseButton','PrimaryButton') {
        (Wait-LauncherElement 'SpaceLogs' -ById).GetCurrentPattern([Windows.Automation.TogglePattern]::Pattern).Toggle()
        Invoke-StorageControl 'PrimaryButton'
        [void](Wait-LauncherElement 'app-20260101-120000000Z.log')
        if (!(Test-Path -LiteralPath $log)) { throw 'Cleanup ran before confirmation' }
        Invoke-StorageControl $button
    }
    [void](Wait-LauncherElement 'SecondaryButton' -ById)
    if ((Test-Path -LiteralPath $log) -or !(Test-Path -LiteralPath $keep)) { throw 'Unexpected cleanup result' }
    Invoke-StorageControl 'CloseButton'
    Start-Sleep -Milliseconds 500
    Write-Output 'Storage preview, cancellation, selected cleanup and rescan OK'
}

function Test-LauncherProfiles {
    function Invoke-ProfileControl([string]$id) {
        (Wait-LauncherElement $id -ById).GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke()
    }
    $summary = Wait-LauncherElement 'BootSummary' -ById
    if ($summary.Current.Name -notlike 'Lite*') { throw 'Normal mode should select Lite' }
    Invoke-ProfileControl 'Support'
    Invoke-ProfileControl 'DeveloperItem'
    (Wait-LauncherElement 'EnableDeveloper' -ById).GetCurrentPattern([Windows.Automation.TogglePattern]::Pattern).Toggle()
    $combo = Wait-LauncherElement 'BootProfile' -ById
    $combo.GetCurrentPattern([Windows.Automation.ExpandCollapsePattern]::Pattern).Expand()
    $item = Wait-LauncherElement 'Profile_full' -ById
    $item.GetCurrentPattern([Windows.Automation.SelectionItemPattern]::Pattern).Select()
    [void](Wait-LauncherElement 'Idle' -ById)
    Invoke-ProfileControl 'PrimaryButton'
    [void](Wait-LauncherElement 'DeveloperBadge' -ById)
    if ((Wait-LauncherElement 'BootSummary' -ById).Current.Name -notlike 'Full*') { throw 'Full not applied' }
    Invoke-ProfileControl 'DeveloperBadge'
    (Wait-LauncherElement 'EnableDeveloper' -ById).GetCurrentPattern([Windows.Automation.TogglePattern]::Pattern).Toggle()
    Invoke-ProfileControl 'PrimaryButton'
    [void](Wait-LauncherElement '使用兼容时钟')
    if ((Wait-LauncherElement 'BootSummary' -ById).Current.Name -notlike 'Lite*') { throw 'Full leaked outside developer mode' }
    $saved = Get-Content "$settings/developer.json" -Raw | ConvertFrom-Json
    if ($saved.Enabled -or $saved.ServiceProfile -ne 'full') { throw 'Lost saved Full selection' }
    Write-Output 'Lite default, developer-only Full, persistence and restore OK'
}

function Test-LauncherCapabilities {
    $control = Wait-LauncherElement 'Capabilities' -ById
    $expander = $control.GetCurrentPattern([Windows.Automation.ExpandCollapsePattern]::Pattern)
    $expander.Expand()
    try {
        foreach ($pass in 1, 2) {
            $rescan = Wait-LauncherElement 'Rescan' -ById
            foreach ($id in 'DeviceSummary','CpuName','ModeDetails','GpuName','GpuDetails','NpuName','NpuDetails') {
                $value = (Wait-LauncherElement $id -ById).Current.Name
                if ([string]::IsNullOrWhiteSpace($value)) { throw "Missing capability detail $id" }
            }
            if ($pass -eq 1) {
                $rescan.GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke()
                Start-Sleep -Milliseconds 200
            }
        }
        Write-Output 'Capability detection and rescan OK'
    } finally { $expander.Collapse() }
}

function Start-LauncherCheck {
    $variables = @{ INT_MANAGER_PROFILE = $profile; LOCALAPPDATA = $profile }
    if ($WsmDirectory) {
        [IO.File]::WriteAllText("$settings/wsm-launcher.txt", (Resolve-Path -LiteralPath $WsmDirectory).Path)
    }
    Start-Process -FilePath $exe -Environment $variables -PassThru -WindowStyle Hidden
}

function Close-LauncherCheck {
    if ($app -and !$app.HasExited) {
        [void]$app.CloseMainWindow()
        if (!$app.WaitForExit(5000)) { throw 'Test launcher did not close.' }
    }
}

$app = Start-LauncherCheck
try {
    Test-StartupPrompt
    [void](Wait-LauncherElement '下载 IPSW')
    [void](Wait-LauncherElement '使用已有系统目录')
    Write-Output 'First run OK'
    Test-LauncherPlatforms
    Test-LauncherStorage
    [void](Wait-LauncherElement 'WSUAP · 笑脸窗口')
    foreach ($name in '复古电脑','活力手机','蓝绿立方') {
        # Allow the previous flyout close animation to finish before reopening.
        Start-Sleep -Milliseconds 450
        Invoke-LauncherButton '更换 Logo'
        Invoke-LauncherButton $name
        [void](Wait-LauncherElement "WSUAP · $name")
    }
    Close-LauncherCheck
    $app = Start-LauncherCheck
    Test-StartupPrompt
    [void](Wait-LauncherElement 'WSUAP · 蓝绿立方')
    Invoke-LauncherButton '更换 Logo'
    Invoke-LauncherButton '笑脸窗口'
    [void](Wait-LauncherElement 'WSUAP · 笑脸窗口')
    Write-Output 'Logo selection and persistence OK'
    Test-LauncherCapabilities
    if ($Sysroot) {
        Close-LauncherCheck
        [IO.File]::WriteAllText("$settings/system.txt", (Resolve-Path -LiteralPath $Sysroot).Path)
        if ($Ipa) {
            $tool = @('-B', "$repo/iNT/tools/ipa.py", '--library', "$profile/Apps")
            $python = "$repo/iNT/.venv/Scripts/python.exe"
            $previous = $env:WSUAP_INSTALL_PROGRESS
            try {
                $env:WSUAP_INSTALL_PROGRESS = '1'
                $result = & $python @tool install --new-only $Ipa 2> "$profile/install.log"
                if ($LASTEXITCODE -or $result -cne $Identifier) { throw 'IPA install failed.' }
                $events = Get-Content -LiteralPath "$profile/install.log"
                foreach ($stage in 'IpaCheck','IpaHash','IpaFiles','IpaPublish') {
                    if (!($events -match "^WSUAP_PROGRESS $stage ")) { throw "Missing IPA progress for $stage" }
                }
                foreach ($stage in 'IpaHash','IpaFiles') {
                    $last = $events -match "^WSUAP_PROGRESS $stage " | Select-Object -Last 1
                    if ($last -notmatch "^WSUAP_PROGRESS $stage ([1-9]\d*) \1$") { throw "Incomplete progress for $stage" }
                }
                Write-Output 'IPA install progress OK'
            } finally { $env:WSUAP_INSTALL_PROGRESS = $previous }
            $duplicate = & $python @tool install --new-only $Ipa
            if ($LASTEXITCODE -ne 80 -or $duplicate -cne $Identifier) { throw 'Duplicate detection failed.' }
            & $python @tool install "--expected-id=$Identifier" $Ipa
            if ($LASTEXITCODE) { throw 'IPA update failed.' }
        }
        $app = Start-LauncherCheck
        Test-StartupPrompt
        Test-LauncherProfiles
        $clock = (Wait-LauncherElement '使用兼容时钟').GetCurrentPattern([Windows.Automation.TogglePattern]::Pattern)
        if ($clock.Current.ToggleState -ne 'Off') { throw 'Unexpected default system clock' }
        $clock.Toggle()
        if ($clock.Current.ToggleState -ne 'On') { throw 'Cannot enable the compatibility clock' }
        $clock.Toggle()
        Invoke-LauncherButton '打开应用库'
        if ($Ipa) {
            [void](Wait-LauncherElement '卸载')
            $search = (Wait-LauncherElement '搜索应用').GetCurrentPattern([Windows.Automation.ValuePattern]::Pattern)
            $search.SetValue([guid]::NewGuid().ToString())
            [void](Wait-LauncherElement '没有匹配的应用。')
            $search.SetValue($Identifier)
            [void](Wait-LauncherElement '启动')
            Invoke-LauncherButton '卸载'
            [void](Wait-LauncherElement '取消')
            Invoke-LauncherButton '卸载'
            [void](Wait-LauncherElement '还没有应用。选择可信的 IPA 开始安装。')
            if (!(Get-ChildItem -LiteralPath "$profile/Apps" -Directory -Filter '.removed-*')) {
                throw 'No recoverable archive.'
            }
        } else {
            [void](Wait-LauncherElement '还没有应用。选择可信的 IPA 开始安装。')
        }
        # The list can render before the library refresh finishes. Wait
        # for Work to re-enable settings before requesting window close.
        [void](Wait-LauncherElement '系统设置')
        Write-Output 'Application library OK'
    }
} finally {
    Close-LauncherCheck
    Write-Output "Test profile: $profile"
}
