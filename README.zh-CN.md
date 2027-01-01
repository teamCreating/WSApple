# WSUAP 在 Windows 上运行 iOS 应用和 macOS ARM64 程序

[English](readme.md) · [应用兼容性与 Phigros 实测](docs/compatibility.md)

<p align="center"><img src="docs/images/wsuap-logo.png" width="200" alt="WSUAP 标志，黑色显示器中有一个橙色笑脸窗口"></p>

**在 Windows 上运行 iOS 和 macOS 的 ARM64 用户态程序。** WSUAP 让 Apple 程序在 Windows 进程中执行，提供它们所需的 Darwin 系统调用、文件系统和 Mach 消息通信。你可以从命令行运行一个 Mach-O 程序，把 iOS 应用打开为独立窗口，或启动由原版 `launchd` 管理的系统会话。

[运行截图](#运行截图) · [快速开始](#快速开始) · [项目架构](#项目架构) · [iOS 系统模式](#ios-系统模式) · [独立应用](#独立应用) · [macOS 命令行](#macos-命令行) · [开发与测试](#开发与测试)

## 运行截图

<table>
  <tr>
    <th>iNT · iOS 主屏</th>
    <th>WSM · macOS 登录界面</th>
  </tr>
  <tr>
    <td align="center"><a href="docs/images/ios-system-mode-24c69.png"><img src="docs/images/ios-system-mode-24c69.png" width="164" alt="iOS SpringBoard 主屏，显示小组件、五个应用图标和金色 Mercury 壁纸"></a></td>
    <td align="center"><a href="wsm/docs/images/lock-screen.png"><img src="wsm/docs/images/lock-screen.png" width="658" alt="上游 WSM 在 Windows 窗口中显示 macOS 用户登录界面"></a></td>
  </tr>
</table>

**iOS · System Mode v0.1.0**　左图来自第 249 轮冷启动（iPhone14,7 · D27AP · 24C69）。SpringBoard 显示了五个应用图标，Mercury 扩展生成的壁纸快照已交付并上屏。该轮验证到主屏显示，应用交互和重启恢复仍需分别验证。

**macOS**　右图来自[上游 WSM 的图形登录记录](wsm/README.md#phase-5-系统服务与图形登录开发中)。当前工作区仍在验证登录后的桌面操作和注销。点击任一截图可查看原图。

## 快速开始

想从 Windows 窗口完成 iOS 安装和启动，请参阅 [WinUI 3 启动器](launcher/README.md)。按说明准备好依赖后，运行 `./build.ps1 -Launcher`，打开 `build/Launcher/WSUAP.Launcher.exe`。首次使用可从 Apple CDN 下载 IPSW，或选择已有固件和系统目录。安装后可启动系统模式，也可在应用库中安装、搜索、更新、启动和卸载 IPA。

在 **Windows x64** 上安装 Git 和 PowerShell 7.3 或更高版本。打开仓库根目录，按目标选择下面一组命令。两个示例都使用仓库自带的程序，无需 Apple 固件。首次构建需要联网下载依赖。

### 运行第一个 iOS 程序

安装 `uv`。默认构建目标是 iNT，脚本会准备 Python 环境和 Zig。

```powershell
./build.ps1
./wsapple.ps1 ios ./iNT/build/hello Windows
$LASTEXITCODE
```

预期打印 `Hello from ARM64 iOS!` 和传入的 `Windows`。示例主动返回 **42**，可借此检查 Windows 是否收到了客体程序的退出码。

Windows x64 上运行 `./build.ps1 -Npu` 后，使用 `ipa open` 或 `ipa run` 启动独立应用时，iNT 会将支持的 Core ML 模型自动交给 Intel AI Boost。应用无需改代码。支持范围、设备日志与回退方式见 [NPU 推理](iNT/docs/NPU.md)。

### 检查 macOS 执行器

安装 Rust 1.90 的 `x86_64-pc-windows-msvc` 工具链、Visual Studio 的 C++ 桌面开发工具和 CMake。

```powershell
./build.ps1 -Target WSM
./wsapple.ps1 macos
```

WSM 分别用解释器、基线 JIT 和 Dynarmic 执行同一段 ARM64 程序。三者结果一致时，终端会显示 `match interpreter` 和 `Hello from WSM arm64!`。

## 项目架构

```mermaid
flowchart LR
    cli["wsapple.ps1"] -->|ios| ios["iNT · iOS 宿主"]
    cli -->|ipa| apps["独立应用库"]
    apps -->|run| ios
    cli -->|system-ipa| queue["系统卷中的安装队列"]
    cli -->|macos| mac["WSM · macOS 宿主"]
    ios --> app["UIKit 独立窗口"]
    ios --> boot["launchd · PID 1"]
    boot --> workers["SpringBoard、backboardd 等"]
    mac --> cmd["命令行程序"]
    mac --> session["系统会话 · 服务与 WindowServer"]
    ios -.-> core["Mach-O / Darwin ABI / Mach IPC"]
    mac -.-> core
```

| 模块 | 职责 |
| --- | --- |
| [iNT](iNT/README.md) | 装载 iOS 程序，执行 ARM64 指令，提供 UIKit 窗口、输入和系统引导。 |
| [WSM](wsm/README.md) | 在 Rust 运行时中提供 macOS 虚拟内存、动态装载、命令行和多进程会话。 |
| [core](core/) · [engines](engines/) · [graphics](graphics/) | 复用二进制解析、ABI、端口与消息处理、指令适配和图形桥接代码。 |
| [platforms](platforms/) · [session](session/) | 识别和校验固件，管理会话、服务依赖和应用数据环境。 |

在 iOS 系统模式中，PID 1 宿主执行固件里的 `launchd`，并管理本次引导的 Mach 端口和消息。服务各有独立的 Windows 进程和地址空间，通过私有管道访问会话。SpringBoard 负责主屏，backboardd 参与输入与合成。图中虚线表示两个宿主共用的代码，iOS 与 macOS 各自维护系统文件和可写数据。

[架构总览](docs/architecture.md) · [iOS 启动与图形链路](docs/ios-architecture.md) · [模块边界](ARCHITECTURE.md) · [WSM 运行时设计](wsm/docs/02-design.md)

## iOS 系统模式

准备自己有权使用的 iOS IPSW。首次使用请先按[系统模式准备指南](docs/ios-system-mode.md)构建会话桥和图形插件，提取同一版本的系统文件、dyld 缓存和服务资源。以下示例沿用指南中的 D27AP 路径。

```powershell
$bootRoot = Join-Path $PWD '.local/ios-24C69/firmware'
$data = Join-Path $PWD '.local/ios-24C69/data-idroid'
./wsapple.ps1 ios --check-system $bootRoot
```

检查通过后，在同一个 PowerShell 窗口启动系统。

```powershell
./wsapple.ps1 ios --boot --sysroot $bootRoot --system-data $data --service-profile idroid `
    --network off --boot-process-limit 192 --boot-clock-divisor 6 `
    --display 390x844@3 --window
```

- **系统模式只用 [Lite（iDroid）](docs/ios-system-mode.md)**。开发、测试、性能对比和验收统一使用 Lite，Full 已搁置。Lite 默认跳过设置向导并关闭客体锁屏。
- **数据保留**　首次将 `--system-data` 指向新路径或空目录，后续沿用同一目录。历史 Full 数据卷和测试结果单独保留。
- **资源与时钟**　`192` 是本例的进程上限。`--boot-clock-divisor 6` 在断网时放慢客体时钟，适合启动压力较大的机器。使用正常时钟时移除此参数。

## 独立应用

已有包含 UIKit 资源的 iOS 系统根时，可以直接从 Windows 打开应用，无需先启动 SpringBoard。以下示例用 `-Test` 构建 UIKit 桥和仓库自带的 TapLamp 测试包，并执行离线回归。

```powershell
./build.ps1 -Target iNT -Test
$bootRoot = Join-Path $PWD '.local/ios-24C69/firmware'
./wsapple.ps1 ipa --library ./.cache/apps install ./iNT/build/TapLamp.ipa
./wsapple.ps1 ipa --library ./.cache/apps list
./wsapple.ps1 ipa --library ./.cache/apps run --uikit --window --reuse-window `
    --sysroot $bootRoot --display 360x540 org.ioswine.fixture.taplamp
```

再次执行 `run` 会尝试唤回原窗口。要从开始菜单或桌面打开应用，参阅[快捷方式与独立窗口](docs/phase5b-ios.md)。安装 .NET 10 SDK 后也可用 `./build.ps1 -Library` 构建图形应用库，运行 `./iNT/build/Library/iUWP.Library.exe`。

独立应用库和系统主屏各自记录安装状态。要查看系统卷中的安装请求，请使用 `./wsapple.ps1 system-ipa --system-data $data status`。安装、确认和恢复流程见[系统 IPA 队列](docs/system-ipa.md)。

## macOS 命令行

以下以 Apple Silicon 版 macOS 26C62、板型 `j313ap` 为例。构建 WSM 后，将 `$ipsw` 换成本机固件路径，选择新目录执行安装。已有包含 `manifest.json` 的运行目录时，直接从 `verify` 开始。

```powershell
$ipsw = 'D:/Firmware/UniversalMac_27.3_26C62_Restore.ipsw'
./wsm/target/release/wsm-fwprep.exe install --ipsw $ipsw --board j313ap --out ./wsm/runtime-out
./wsm/target/release/wsm-fwprep.exe verify --dir ./wsm/runtime-out
./wsapple.ps1 macos run --runtime ./wsm/runtime-out -- /bin/echo hello
```

`--` 后填写客体内的程序路径和参数，示例预期输出 `hello`。运行系统服务和图形登录需要完整的运行目录，详见 [WSM 固件说明](wsm/README.md)。

## 开发与测试

可从 GitHub Actions 或 Releases 下载预编译包。参见[校验、运行和发布说明](docs/windows-release.md)。

首次联调两个宿主，可用以下命令构建 iNT、WSM 和 x64 会话桥，并用同一份 Mach-O 核对任务端口、标准输出和退出码。

```powershell
./build.ps1 -Target All
./test.ps1 -Suite Shared
```

| 想检查的内容 | 在仓库根目录运行 |
| --- | --- |
| 模块依赖与启动器 | `./test.ps1 -Suite Quick` |
| iNT 进程、消息和引导用例 | `./test.ps1 -Suite SystemBoot` |
| WSM 工作区 | `./test.ps1 -Suite WSM` |
| 两个宿主及共享测试 | `./build.ps1 -Target All -Test` |

<details>
<summary>阶段回归、真实固件测试与原生会话工具</summary>

| 阶段 | 说明与命令 |
| --- | --- |
| [Phase 0](docs/phase0/README.md) | `./test.ps1 -Suite Phase0` 记录执行基线。仅复现历史 `XPACI` 失败时返回 2。 |
| [Phase 1](docs/phase1.md) | `./test.ps1 -Suite Phase1` 检查固件准备、缓存校验和数据隔离。 |
| [Phase 2](docs/phase2.md) | `./test.ps1 -Suite Phase2Offline` 检查 Mach-O 选片、虚拟内存、ABI 与 [arm64e 指令适配](engines/dynarmic/arm64e.rs)。 |
| [Phase 3](docs/phase3.md) | `./test.ps1 -Suite Phase3` 检查 Mach IPC、授权和资源回收。 |
| [Phase 4](docs/phase4.md) | `./test.ps1 -Suite Phase4` 检查按需服务和依赖故障隔离。 |
| [Phase 5A](docs/phase5-ios.md) · [5B](docs/phase5b-ios.md) | [iOS 引导记录](docs/phase5a-ios-status.md)、[图形登录](wsm/docs/phase5-research.md)及 `Phase5B-iOS` 独立窗口套件。 |
| [Phase 6](docs/phases.md) | 计划验证系统界面与独立窗口之间的同实例切换及数据持久性。 |

以下是带固件的回归示例。替换目录后执行，Phase 4 可单独指定一个平台。

```powershell
./build.ps1 -Target iNT -Test -Bridge
./test.ps1 -Suite Phase2 -Sysroot .local/ios-24C69/firmware -MacRuntime .local/mac-26C62/firmware
./test.ps1 -Suite Phase4 -IosSysroot .local/ios-24C69/firmware `
    -MacRuntime .local/mac-26C62/firmware -Evidence .local/phase4
```

### 独立应用和系统会话

```powershell
./wsapple.ps1 ipa open ./Example.ipa --sysroot D:/ios/sysroot --trace-services
./wsapple.ps1 ipa --library ./.cache/apps list
./wsapple.ps1 ios --boot --sysroot ./.cache/ios --system-data ./.cache/ios-data
./wsapple.ps1 macos run --runtime ./wsm/runtime-out -- /bin/echo hello
```

[Open an IPA with on-demand iOS services](iNT/docs/APPLICATION_SERVICES.md) covers one-time system setup, service discovery, private data and compatibility limits.

根启动器将参数逐项传递给所选宿主，并返回它的退出码。运行各模块文档中的原生命令前，请先进入对应的 `iNT/` 或 `wsm/`。

原生 `wsapple.exe` 提供工作区管理、系统会话和独立窗口命令。在 Visual Studio x64 开发者 PowerShell 中构建，再按[工作区准备说明](docs/phase1.md)配置固件。

```powershell
cargo build --locked --release -p wsapple
./wsm/target/release/wsapple.exe session --help
./wsm/target/release/wsapple.exe window --help
```

</details>

项目不分发 Apple 固件、应用或用户数据。请仅运行可信且有权使用的文件。使用前请阅读 [iNT 权限边界](iNT/docs/SECURITY_MODEL.md)。项目使用或参考的组件包括 [iDroid](iNT/third_party/idroid/README.md)、[Dynarmic](tools/wsm/sources.lock) 和 [reims-vgpu](wsm/docs/reims-vgpu.md)。

[开发路线](docs/phases.md) · [iNT 测试手册](iNT/docs/TESTING.md) · [变更记录](walkthrough.md)
