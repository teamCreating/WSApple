# iOS 系统模式准备指南

## 当前服务配置

**所有 iOS 系统模式工作默认只用 Lite（iDroid）。Full（完整服务）已搁置。** 日常启动、功能开发、故障复现、性能优化、A/B 对比、回归和验收均按 Lite 执行。只有用户明确要求恢复 Full 时才重新启用。Lite 遇到缺失服务或启动失败时，记录问题并在同一配置下排查。

| 入口 | Lite 选择方式 |
| --- | --- |
| 启动器 | 普通模式固定为 Lite。开发者模式下选择“系统服务 → Lite · 精简服务（iDroid）” |
| `wsapple.ps1 ios --boot` 和 `phase5a.py` | `--service-profile idroid` |
| `test.ps1 -Suite Phase5A-iOS` 整机采集 | `-ServiceProfile idroid` |
| JIT 启动对比脚本 | 显式传入 `--profile idroid`，省略时脚本会选择 Full |

采集后核对 `phase5a.json` 中的 `serviceProfile` 为 `idroid`。GPU 的 `full` 仅表示图形策略。启动方式和服务配置也要分开记录。新卷与复用卷分别比较，旧 Full 卷和报告单独保留，不能用来推断 Lite 的首帧、交互或性能。

[返回项目首页](../readme.md#ios-系统模式) · [iNT 固件工具](../iNT/README.md) · [服务资源清单](phase5-ios.md#populate-phase-5a-services-from-a-matching-ipsw)

下面以第 249 轮使用的 **iPhone14,7 · D27AP · 24C69** 为例。准备可信的本地 IPSW，在仓库根目录用同一个 PowerShell 7.3+ 窗口依次执行。设备型号或构建号不同时，系统作业、资源清单和图形插件的兼容性需要重新确认。

| 目录 | 用途 |
| --- | --- |
| `.local/ios-24C69/firmware` | 同一份 IPSW 提取的系统文件、服务、信任缓存和 dyld 共享缓存。准备完成后，客体以只读方式使用。 |
| `.local/ios-24C69/data-idroid` | 首次启动时初始化的可写卷，保存偏好、应用数据和壁纸快照。日常启动复用此目录。 |
| `iNT/build` | Windows 宿主、会话桥和图形插件。更新宿主时可以单独重建。 |

已有包含 Phase 5A 资源的系统根时，完成第 1 步后直接把 `$bootRoot` 设为现有路径，跳到第 4 步。

## 1. 构建图形宿主

在[快速开始](../readme.md#快速开始)的两套构建依赖之外，安装 Rustup、Windows SDK、Ninja 和支持 Vulkan 的显卡驱动。首次构建图形库需要联网。详细依赖见 [reims-vgpu](../wsm/docs/reims-vgpu.md)。

```powershell
rustup toolchain install 1.98.1-x86_64-pc-windows-msvc --profile minimal
./wsm/scripts/build-vgpu.ps1
./build.ps1 -Target iNT -Bridge -SystemGpu
./iNT/tools/build-firmware.ps1
```

`-Bridge` 构建配套的 x64 会话桥。`-SystemGpu` 打包系统 Metal 插件和上一步生成的 `wsm_reims.dll`。若已设置 `WSM_REIMS_DLL`，宿主优先使用该变量指向的绝对路径。更新 IPC 或图形代码后，请一起重建相关产物。

## 2. 从 IPSW 提取系统文件

将示例路径换成本机文件。使用新的目标目录，避免把不同版本的系统文件混在一起。提取器可能需要联网读取 Apple 公开的恢复元数据。

```powershell
$ipsw = (Resolve-Path -LiteralPath 'D:/Firmware/iPhone14,7_27.3_24C69_Restore.ipsw').Path
$bootRoot = Join-Path $PWD '.local/ios-24C69/firmware'
$extractor = (Resolve-Path ./iNT/build/iuwp-firmware.exe).Path
```

下面按清单分批提取，避免超过 Windows 命令行长度限制。`-available-paths` 会打印该固件缺少的条目。保留清单以便排查，遇到提取错误时先处理错误再继续。

```powershell
& {
    $ErrorActionPreference = 'Stop'
    $PSNativeCommandUseErrorActionPreference = $true
    if (Test-Path -LiteralPath $bootRoot) { throw '请指定新的系统根目录' }
    $files = foreach ($name in 'uikit','trust','boot','home','phase5a') {
        Get-Content -LiteralPath "./iNT/tools/firmware/$name.paths"
    }
    $paths = @($files | Where-Object { $_ } | Sort-Object -CaseSensitive -Unique)
    for ($i = 0; $i -lt $paths.Count; $i += 120) {
        $last = [Math]::Min($i + 119, $paths.Count - 1)
        $batch = $paths[$i..$last]
        & $extractor -device d27ap -paths -available-paths -out $bootRoot $ipsw @batch
    }
    & $extractor -device d27ap -static-trust-cache -out "$bootRoot/StaticTrustCache" $ipsw

    $volume = @('-device', 'd27ap', '-volume', 'Cryptex1,SystemOS')
    $os = "$bootRoot/System/Cryptexes/OS"
    $lib = 'usr/lib/libobjc-trampolines.dylib'
    $cache = 'System/Library/Caches/com.apple.dyld'
    & $extractor @volume -out "$bootRoot/$lib" $ipsw $lib
    & $extractor @volume -cache-set -out "$os/$cache" $ipsw $cache
    & $extractor @volume -paths -out $os $ipsw System/Library/PrivateFrameworks/PlugInKitDaemon.framework
}
```

## 3. 补齐服务与壁纸资源

[基础工作区](phase1.md)覆盖 UIKit 和引导所需的文件。要进入主屏，还需 [Phase 5A 清单](../iNT/tools/firmware/phase5a.paths)中的扩展和以下服务资源。上一步已合并这份清单。请在客体关闭时运行补充工具。

```powershell
./iNT/.venv/Scripts/python.exe -B iNT/tools/firmware/phase5a_services.py $ipsw $bootRoot `
    --extractor $extractor --device d27ap
```

工具先比对 `SystemVersion.plist` 和 `launchd.plist`，再补齐系统服务、扩展、设备配置和 USD 资源。版本不符或提取异常时先停止。若出现 `Absent from firmware`，工具会保留提取结果并以非零状态退出。对照[同版固件的已知缺项](phase5-ios.md#populate-phase-5a-services-from-a-matching-ipsw)和[服务策略](../iNT/docs/TESTING.md#idroid-服务配置)确认影响。`Missing supporting file` 单独列出缺失的辅助文件。

## 4. 启动前检查

```powershell
./wsapple.ps1 ios --check-system $bootRoot
if ($LASTEXITCODE -ne 0) { throw '系统根检查失败' }
$required = @(
    'StaticTrustCache'
    'SystemTrustCache'
    'System/Library/xpc/launchd.plist'
    'System/Library/CoreServices/SpringBoard.app/SpringBoard'
    'System/Library/ExtensionKit/Extensions/MercuryPosterExtension.appex/petals.usdc'
    'usr/lib/usd/usd/plugInfo.json'
)
foreach ($path in $required) {
    if (!(Test-Path -LiteralPath (Join-Path $bootRoot $path) -PathType Leaf)) {
        throw "缺少系统资源 $path"
    }
}
```

这些检查只验证系统根和部分关键文件。返回[首页的启动命令](../readme.md#ios-系统模式)，保留实际的 `$bootRoot`，另设 `$data`。首次进入主屏可能早于壁纸出现，判断显示结果时请同时检查 SpringBoard 图标和背景。

| 现象 | 建议先检查 |
| --- | --- |
| 提示已有数据卷不能使用默认配置 | 选择原有 Lite 卷，或为 Lite 创建新卷。保留旧 Full 卷，不混用。 |
| 窗口有内容但壁纸未出现 | 核对 Mercury 扩展、USD 资源和同版系统插件。按[窗口与 GPU 说明](../iNT/docs/TESTING.md#窗口与-gpu)检查真实送显记录。 |
| 需要确认哪些服务会启动 | 按[iDroid 服务配置](../iNT/docs/TESTING.md#idroid-服务配置)离线生成服务清单，查看保留、按需启动和移除的任务。 |
