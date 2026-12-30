# WSApple · Windows 上的 Apple 用户态运行环境

一个工作区包含两个可独立构建的宿主。**iNT** 负责 iOS 应用、UIKit 窗口和 iOS 系统服务。**WSM** 负责 macOS 命令行、系统会话和图形栈。两者通过同一个入口启动，共用原生依赖准备工具，并用同一份 ARM64 程序检查 Darwin ABI。

[架构总览](docs/architecture.md) · [模块边界](ARCHITECTURE.md) · [Phase 0–6 路线](docs/phases.md) · [iNT 应用与固件](iNT/README.md) · [WSM 构建与系统会话](wsm/README.md) · [变更记录](walkthrough.md)

WSApple 面向两个目标。完整的 macOS 与 iOS 用户态由各自的系统会话承载，独立应用可以从 Windows 启动。共享会话、按需服务和同一实例切换的验收条件见开发路线。

| 阶段 | 主线包含的工作 |
| --- | --- |
| [Phase 0](docs/phase0/README.md) | 两端共享的无固件 ARM64 样本及原始执行记录 |
| [Phase 1](docs/phase1.md) | 固件准备、缓存校验、默认和隔离数据目录 |
| [Phase 2](docs/phase2.md) | 共用 Mach-O 解析、Darwin ABI、页语义与 arm64e 执行 |
| [Phase 3](docs/phase3.md) | 共用 Mach IPC、服务授权、跨进程消息与资源回收 |
| [Phase 4](docs/phase4.md) | 系统引导、按需服务、跨进程通知与新增依赖故障隔离。两端均有真实固件记录 |
| [Phase 5A](docs/phase5-ios.md) | [iOS 系统引导与渲染](iNT/README.md)和 [macOS 登录与 Aqua](wsm/README.md)的阶段性实现。完整桌面、主屏与注销仍需真实交互验证 |
| [Phase 5B iOS](docs/phase5b-ios.md) | Windows 快捷方式唤回同一窗口、数据环境隔离、中文输入及取消与保存。macOS 独立窗口仍待验证 |
| Phase 6 | 同一实例在系统界面与 Windows 独立窗口间切换、持久性与发布验收 |

## 在 Windows x64 上开始

可从 GitHub Actions 或 Releases 下载预编译包。参见[校验、运行和发布说明](docs/windows-release.md)。

使用 PowerShell 7.3 以上版本和 Git。iNT 需要 uv，由构建脚本准备 Python 和 Zig。WSM 和可选的 iNT 会话桥需要 Rust 1.90 的 MSVC x64 工具链、Visual Studio C++ 工具和 CMake。首次构建会下载固定版本的依赖。下列检查无需 Apple 固件。

```powershell
./build.ps1 -Target All
./test.ps1 -Suite Shared
./wsapple.ps1 ios ./iNT/build/hello "Windows"
./wsapple.ps1 macos
```

`hello` 会打印参数并主动返回 42。最后一条命令运行 WSM 的解释器、基线 JIT 和 Dynarmic 对照。共享测试另行生成一个最小 Mach-O，核对两个宿主的 Mach 任务端口、标准输出和退出码 37，并检查对错误 CPU 类型的拒绝。

| 任务 | 在工作区根目录执行 |
| --- | --- |
| 仅构建 iNT 并跑离线回归 | `./build.ps1 -Test` |
| 增加桌面应用库和 x64 会话桥 | `./build.ps1 -Library -Bridge` |
| 仅构建 WSM | `./build.ps1 -Target WSM` |
| 检查 iNT 模块依赖和启动器 | `./test.ps1 -Suite Quick` |
| 检查 iNT 进程、IPC 与系统启动 | `./test.ps1 -Suite SystemBoot` |
| 验证两端共用的 [Mach IPC 和会话](docs/phase3.md) | `./test.ps1 -Suite Phase3` |
| 检查 [Phase 4 会话与按需服务](docs/phase4.md)的无固件用例 | `./test.ps1 -Suite Phase4` |
| 检查 WSM 工作区 | `./test.ps1 -Suite WSM` |
| 检查固件工具、数据隔离和启动参数 | `./test.ps1 -Suite Phase1` |
| 检查双端选片、VM、ABI 与指令 | `./test.ps1 -Suite Phase2Offline` |
| 加测真实 macOS CLI 和 iOS TapLamp | `./test.ps1 -Suite Phase2 -Sysroot D:/ios/sysroot -MacRuntime D:/mac/runtime-out` |
| 记录双端与执行后端基线，仅复现已知 XPACI 失败时返回 2 | `./test.ps1 -Suite Phase0` |
| 构建并执行两边及共享测试 | `./build.ps1 -Target All -Test` |

Phase 2 沿用固定版本的 Dynarmic，在[取指适配器](engines/dynarmic/arm64e.rs)中处理 Phase 0 记录的 `XPACI` 等指令。完整验收前先运行 `./build.ps1 -Target iNT -Test` 准备 UIKit 桥和 TapLamp。系统引导与图形登录各有独立测试。

## 启动应用和系统

使用可信的本地固件及应用，按两个模块各自的说明准备目录。下面的路径相对调用时所在的目录。iNT 的 `--sysroot` 和 WSM 的 `--runtime` 采用不同格式，可写卷也分开存放。

```powershell
./wsapple.ps1 ipa open ./Example.ipa --sysroot D:/ios/sysroot --trace-services
./wsapple.ps1 ipa --library ./.cache/apps list
./wsapple.ps1 ios --boot --sysroot ./.cache/ios --system-data ./.cache/ios-data
./wsapple.ps1 macos run --runtime ./wsm/runtime-out -- /bin/echo hello
```

[Open an IPA with on-demand iOS services](iNT/docs/APPLICATION_SERVICES.md) covers one-time system setup, service discovery, private data and compatibility limits.

根启动器将参数逐项传递给所选宿主，并返回它的退出码。运行各模块文档中的原生命令前，请先进入对应的 `iNT/` 或 `wsm/`。

### 系统会话和独立窗口

工作区默认构建 WSM。在根目录执行以下命令构建 WSApple 工具，并查看系统会话及独立窗口的参数。

```powershell
cargo build --locked --release -p wsapple
./wsm/target/release/wsapple.exe session --help
./wsm/target/release/wsapple.exe window --help
```

先按 [Phase 1](docs/phase1.md) 准备工作区。`wsapple session` 先启动客体 PID 1，再按应用需求启动服务。[Phase 4 实测](docs/phase4.md)记录了 Windows 11 x64 上 macOS 27.3（26C62）的偏好设置服务与跨进程通知，以及 iOS 27.3（24C69）的 SpringBoard、launchd 和 notifyd 请求应答。两端的测试编辑器在新增依赖超时或崩溃后均保留原连接、未保存文字和撤销记录。

复测时，`-IosSysroot` 需要包含启动文件和静态信任缓存的系统根，`-MacRuntime` 需要完整的 macOS 运行目录。两个参数可独立使用。iOS 还需构建配套的 x64 会话桥。

```powershell
./build.ps1 -Target iNT -Test -Bridge
./test.ps1 -Suite Phase4 -IosSysroot .local/ios-24C69/firmware -MacRuntime .local/mac-26C62/firmware -Evidence .local/phase4
```

从 Windows 快捷方式启动和唤回已安装的 iOS 应用，请按 [Phase 5B iOS](docs/phase5b-ios.md) 准备 IPA 并运行 `Phase5B-iOS` 套件。此路径使用 iNT 应用模式，跨系统界面的同实例切换另行验证。

项目不分发 Apple 固件、应用或用户数据。运行范围见 [iNT 权限边界](iNT/docs/SECURITY_MODEL.md) 和 [WSM 设计](wsm/docs/02-design.md)。
