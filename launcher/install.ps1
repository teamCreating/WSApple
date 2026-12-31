#requires -Version 7.3
param([Parameter(Mandatory)][string]$Ipsw, [Parameter(Mandatory)][string]$Destination)
$ErrorActionPreference = 'Stop'
[Console]::OutputEncoding = [Text.Encoding]::UTF8
$PSNativeCommandUseErrorActionPreference = $true
$int = (Resolve-Path "$PSScriptRoot/../iNT").Path
$extractor = "$int/build/iuwp-firmware.exe"
$tools = "$int/tools/firmware"
$Ipsw = (Resolve-Path -LiteralPath $Ipsw).Path
function Write-InstallProgress([string]$Step, [int]$Completed = 0, [int]$Total = 0) {
    if ($env:WSUAP_INSTALL_PROGRESS -eq '1') { Write-Output "WSUAP_PROGRESS $Step $Completed $Total" }
}
Write-InstallProgress ImageCheck
$checkImage = @'
import plistlib, sys, zipfile
with zipfile.ZipFile(sys.argv[1]) as archive:
    manifest = plistlib.loads(archive.read("BuildManifest.plist"))
if manifest["ProductBuildVersion"] != "24C69" or "iPhone14,7" not in manifest["SupportedProductTypes"]:
    sys.exit("Expected iPhone14,7 24C69 IPSW")
'@
& "$int/.venv/Scripts/python.exe" -B -c $checkImage $Ipsw
if (!(Test-Path -LiteralPath $extractor)) { throw '请先运行 ./iNT/tools/build-firmware.ps1' }
if (!(Test-Path -LiteralPath "$int/build/Runtime/iUWPUIKit.dylib")) { throw '缺少 UIKit 桥，请重新构建 iNT。' }
if (![IO.Path]::IsPathFullyQualified($Destination) -or (Test-Path -LiteralPath $Destination)) {
    throw '需要新的绝对路径作为安装目录。'
}
$parent = [IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($Destination))
for ($dir = $parent; $dir; $dir = $dir.Parent) {
    if ($dir.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw "不支持目录联接或符号链接 $dir" }
}
$stage = Join-Path $parent.FullName ".install-$([guid]::NewGuid().ToString('N'))"
[void][IO.Directory]::CreateDirectory($stage)
try {
    Write-Output '正在提取 UIKit、系统服务和主屏幕资源…'
    $paths = foreach ($list in 'uikit','trust','boot','home','phase5a') {
        Get-Content -LiteralPath "$tools/$list.paths"
    }
    $paths = @($paths | Where-Object { $_ } | Sort-Object -CaseSensitive -Unique)
    $batchSize = 150
    $batches = [int][Math]::Ceiling($paths.Count / $batchSize)
    Write-InstallProgress ImageFiles 0 $batches
    for ($i = 0; $i -lt $paths.Count; $i += $batchSize) {
        $batch = $paths[$i..([Math]::Min($i + $batchSize - 1, $paths.Count - 1))]
        & $extractor -device d27ap -paths -out $stage $Ipsw @batch
        Write-InstallProgress ImageFiles (1 + $i / $batchSize) $batches
    }
    Write-InstallProgress ImageTrust
    & $extractor -device d27ap -static-trust-cache -out "$stage/StaticTrustCache" $Ipsw
    Write-Output '正在提取共享缓存…'
    $volume = @('-device','d27ap','-volume','Cryptex1,SystemOS')
    $trampoline = 'usr/lib/libobjc-trampolines.dylib'
    $cache = 'System/Library/Caches/com.apple.dyld'
    Write-InstallProgress ImageCache 0 3
    & $extractor @volume -out "$stage/$trampoline" $Ipsw $trampoline
    Write-InstallProgress ImageCache 1 3
    & $extractor @volume -cache-set -out "$stage/System/Cryptexes/OS/$cache" $Ipsw $cache
    Write-InstallProgress ImageCache 2 3
    & $extractor @volume -paths -out "$stage/System/Cryptexes/OS" $Ipsw System/Library/PrivateFrameworks/PlugInKitDaemon.framework
    Write-InstallProgress ImageCache 3 3
    Write-InstallProgress ImageServices
    Write-Output '正在补充启动服务与设备资源，这一步可能需要几分钟…'
    & "$int/.venv/Scripts/python.exe" -B "$tools/phase5a_services.py" $Ipsw $stage --device d27ap --extractor $extractor --allow-known-24c69-gaps
    Write-InstallProgress ImageVerify
    Write-Output '正在验证系统目录…'
    foreach ($resource in 'StaticTrustCache', 'SystemTrustCache', 'sbin/launchd',
            'System/Library/CoreServices/SpringBoard.app/SpringBoard', 'System/Library/xpc/launchd.plist') {
        if (![IO.File]::Exists((Join-Path $stage $resource))) { throw "缺少系统资源 $resource" }
    }
    & "$int/build/iuwp.exe" --check-system $stage
    [IO.Directory]::Move($stage, $Destination)
} finally {
    if ([IO.Directory]::Exists($stage)) { [IO.Directory]::Delete($stage, $true) }
}
