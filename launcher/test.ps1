#requires -Version 7.4
# Exercise the real WinUI window with an isolated profile. No downloads or boot.
param([string]$Sysroot, [string]$Ipa, [string]$Identifier)
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path "$PSScriptRoot/..").Path
$exe = "$repo/build/Launcher/WSUAP.Launcher.exe"
if (!(Test-Path -LiteralPath $exe)) { throw 'Run ./launcher/build.ps1 first.' }
if ($Ipa -and (!$Sysroot -or !$Identifier)) { throw 'Specify -Sysroot and -Identifier for the IPA test.' }
Add-Type -AssemblyName UIAutomationClient,UIAutomationTypes
$profile = Join-Path $repo "build/launcher-check-$([guid]::NewGuid().ToString('N'))"
$settings = Join-Path $profile 'Launcher'
[void][IO.Directory]::CreateDirectory($settings)

function Wait-LauncherElement([string]$name) {
    $condition = [Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::NameProperty, $name)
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

function Start-LauncherCheck {
    Start-Process -FilePath $exe -Environment @{ INT_MANAGER_PROFILE = $profile } -PassThru -WindowStyle Hidden
}

function Close-LauncherCheck {
    if ($app -and !$app.HasExited) {
        [void]$app.CloseMainWindow()
        if (!$app.WaitForExit(5000)) { throw 'Test launcher did not close.' }
    }
}

$app = Start-LauncherCheck
try {
    [void](Wait-LauncherElement '下载 IPSW')
    [void](Wait-LauncherElement '使用已有系统目录')
    Write-Output 'First run OK'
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
    [void](Wait-LauncherElement 'WSUAP · 蓝绿立方')
    Invoke-LauncherButton '更换 Logo'
    Invoke-LauncherButton '笑脸窗口'
    [void](Wait-LauncherElement 'WSUAP · 笑脸窗口')
    Write-Output 'Logo selection and persistence OK'
    if ($Sysroot) {
        Close-LauncherCheck
        [IO.File]::WriteAllText("$settings/system.txt", (Resolve-Path -LiteralPath $Sysroot).Path)
        if ($Ipa) {
            $tool = @('-B', "$repo/iNT/tools/ipa.py", '--library', "$profile/Apps")
            $python = "$repo/iNT/.venv/Scripts/python.exe"
            & $python @tool install --new-only $Ipa
            if ($LASTEXITCODE) { throw 'IPA install failed.' }
            $duplicate = & $python @tool install --new-only $Ipa
            if ($LASTEXITCODE -ne 80 -or $duplicate -cne $Identifier) { throw 'Duplicate detection failed.' }
            & $python @tool install "--expected-id=$Identifier" $Ipa
            if ($LASTEXITCODE) { throw 'IPA update failed.' }
        }
        $app = Start-LauncherCheck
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
