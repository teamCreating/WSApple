# WSApple Phase 0–6 实施与验收手册

WSApple 从两个已有实现起步。Phase 0–6 是验收顺序，允许并行开发。合入主线和通过阶段验收分别记录，真实设备与固件结果要注明版本和运行环境。

| 检查 | 在根目录执行 | 记录 |
| --- | --- | --- |
| 双端运行与执行器差分 | `./test.ps1 -Suite Phase0` | [历史基线](phase0/README.md) |
| 固件准备与数据隔离 | `./test.ps1 -Suite Phase1` | [固件与数据](phase1.md) |
| 装载、执行与内存 | `./test.ps1 -Suite Phase2Offline` | [含固件的完整验收](phase2.md) |
| 会话与 IPC 互通 | `./test.ps1 -Suite Phase3` | [共享库与桥接](phase3.md) |
| 系统引导与按需服务 | `./test.ps1 -Suite Phase4`，提供 `-IosSysroot` 或 `-MacRuntime` 加测对应固件 | [会话、服务与故障隔离](phase4.md) |
| iOS 5A / 5B 基础设施 | `./test.ps1 -Suite Phase5Infra` | [共享构建与离线检查](phase5-ios.md) |
| iOS 引导与图形观测 | `./test.ps1 -Suite Phase5A`，用 `-IosSysroot $bootRoot -Evidence $run` 采集启动记录 | [系统证据](phase5-ios.md#collect-system-evidence) |
| macOS 引导与图形 | `./test.ps1 -Suite WSM` | [固件与窗口实测条件](../wsm/README.md) |
| iOS 独立窗口 | `./test.ps1 -Suite Phase5B-iOS -IosSysroot $ios -CalculatorIpa $calculator -FileManagerIpa $editor` | [快捷方式与窗口验收](phase5b-ios.md) |

先按[构建说明](../readme.md)准备宿主。无固件回归不覆盖系统登录、桌面交互或同一应用实例的跨窗口切换。

## 沿用 WSM 的开发方法

[WSM 原路线图](https://github.com/teamCreating/WSApple/blob/ab4bb7d424633ce2716c22c08048eedf0d506222/wsm/docs/07-roadmap.md#L25-L35)把运行时拆成可以独立复测的阶段。[上游记录](https://github.com/teamCreating/WSApple/blob/ab4bb7d424633ce2716c22c08048eedf0d506222/wsm/README.md)中，Phase 0–4 已通过当时的阶段验收，Phase 5 有服务与图形首帧的记录，交互登录仍未验完，Phase 6 是目标。

- **先运行，再收紧验收。** WSM Phase 2 从[初版运行时](https://github.com/teamCreating/wsm/commit/96c22aeba8762a130d89309ddf49d7514894b38a)推进到[真实固件执行](https://github.com/teamCreating/wsm/commit/8f3e37760f1fb0de276ba836779666200a72f59d)、[内存及 ABI 修正](https://github.com/teamCreating/wsm/commit/43a43f6b8f99b0a049233d1cb31cddc95a311216)，最后把[真实命令输出纳入发布检查](https://github.com/teamCreating/wsm/commit/1fc3dce71c261b17380a87c3696f79b76ef1d484)。
- **失败回到责任模块。** WSM [Phase 5 的图形修复](https://github.com/teamCreating/wsm/commit/429c99477066133dc453f884d4fed467cc7fdd5f)涉及端口集接收大消息时的行为，回归用例进入了 [Phase 3 IPC 测试](https://github.com/teamCreating/WSApple/blob/ab4bb7d424633ce2716c22c08048eedf0d506222/wsm/tests/phase3_ipc.rs#L528)。WSApple 同样先用最小用例复现，再修共用模块，最后重跑触发问题的真实应用。
- **分开记录局部和整体验收。** [5 个服务测试](https://github.com/teamCreating/WSApple/blob/ab4bb7d424633ce2716c22c08048eedf0d506222/wsm/docs/phase5-services.md#L1-L4)对应 4 项服务要求。[显示出登录界面](https://github.com/teamCreating/WSApple/blob/ab4bb7d424633ce2716c22c08048eedf0d506222/wsm/README.md#L32)与键鼠登录、进入桌面、注销分别记录。

## 依赖与推进顺序

Phase 0 固定两端基线。Phase 1 的数据准备与 Phase 2 的无固件测试可并行，Phase 2 的真实装载验收依赖 Phase 1。Phase 3 打通多进程通信，Phase 4 建立可扩展会话。Phase 5A 和 5B 分别按平台推进，Phase 6 按平台汇合。

iOS 一旦满足同平台的 5A 和 5B，就能开始 iOS 双向切换测试，无需等待 macOS。最终验收需要两个平台的四项结果。存在固件或硬件缺口时，保留「待验证」并继续推进不依赖该条件的任务。

| 并行开发线 | 可提前开始 | 联调前提 | 后续验收 |
| --- | --- | --- | --- |
| 固件与数据 | Phase 1 准备两端只读根与数据卷 | 与 Phase 2 核对缓存和装载 | Phase 4 挂载、Phase 6 持久性 |
| 执行与内存 | Phase 2 无固件样本、ABI 与页语义 | Phase 1 提供真实系统文件 | Phase 4 系统调用、Phase 6 性能 |
| 进程与通信 | Phase 3 端口、任务与消息生命周期 | Phase 2 提供内存映射接口 | Phase 4 引导、Phase 5 服务 |
| 图形与窗口 | 保留现有 iOS 窗口回归，Phase 3 预研窗口提取 | Phase 4 可扩展会话与输入路由 | Phase 5A、5B 并行，Phase 6 合流 |
| 工程与回归 | Phase 0 建立基线、差异和失败清单 | 每个阶段补充可重放用例 | 持续覆盖两平台和四条使用路径 |

## Phase 0　执行基线与差异清单

**可运行成果**　在同一台 Windows 机器上，保留两个来源的启动入口作为对照。根入口运行同一份无固件 ARM64 程序，输出统一的测试记录。

**模块与依赖**　固定源版本、编译器、CPU 后端和测试输入。以本地提交 `7b3585b` 为对照，将未提交的 `core/` 与工作区实验单列。记录 Windows x64 实测与 ARM64 编译、真机运行的区别。

**通过条件**　`test.ps1 -Suite Shared` 的两端都通过 `task_self`、输出、退出码 37 和错误架构拒绝检查。单独复现并记录基线版 Dynarmic 在 `XPACI` 上的失败。此阶段可以接受已定位的已知失败作为基线，相关执行后端在修复并复测前不能标为通过。

**交付证据**　提交号、输入样本、标准输出、退出码、已知失败和跳过原因。对照 [WSM 执行器差分](https://github.com/teamCreating/WSApple/blob/ab4bb7d424633ce2716c22c08048eedf0d506222/wsm/tests/execution.rs)与本地 `integration/darwin.py`。

## Phase 1　固件与数据准备

**验收记录**　[复现步骤与结果](phase1.md)。Windows 11 x64 上已通过合成回归及 iOS 27.3（24C69）和 macOS 27.3（26C62）完整 IPSW 提取、缓存校验与异常拒绝、三类环境重开和客体写保护测试。macOS 使用静态 ARM64 探针，动态装载在 Phase 2 单独验收。Windows 10 22H2 及 ARM64 宿主仍待验证。

**可运行成果**　同一个工具入口识别用户提供的 iOS 和 macOS 固件，输出各自的只读系统目录、缓存清单和可写数据位置。支持默认、持久隔离、临时三类环境。

**模块与依赖**　复用 iNT 的系统根准备与安装目录逻辑，保留 WSM 的 `wsm-fwprep`。`tools/` 负责准备文件，平台适配器解释格式，`session/` 选择用户环境，`vfs` 接收明确的数据路径。

**通过条件**　同一应用在三个环境写入不同本地标记。更换工作目录再启动，原环境各自可见自己的数据，新临时环境为空。系统文件保持只读。缺少或不匹配的缓存需在启动前报告具体文件。

**交付证据**　两端固件版本、缓存标识、环境与目录对应表以及重开结果。参照 [WSM 固件准备](https://github.com/teamCreating/WSApple/blob/ab4bb7d424633ce2716c22c08048eedf0d506222/wsm/docs/07-roadmap.md#L50-L65)和 [iNT 容器准备](https://github.com/A-BenLi06/iNT/blob/3ac86ebe4804bc9d1e4887d0b0be3816868b08f4/tools/ipa.py#L171-L181)。

## Phase 2　统一 Mach-O 装载、虚拟内存与执行接口

**可运行成果**　同一份 C++ 解析实现接收平台偏好，Rust 和 C++ 宿主都能调用。执行器通过一致的内存和系统调用接口运行真实程序。

**模块与依赖**　从两端提取通用 ABI、Mach-O 选片、16 KiB 客体页、共享缓存和时间基准。保留 iOS 与 macOS 的系统库及选片差异。把执行器状态限制在 `engines/` 和当前进程内。

**通过条件**　用含 arm64、arm64e 的双架构文件核对选片和调用来源。验证越界拒绝、换页、权限变化和执行结果。macOS 通过真实 dyld 运行 `echo`、`pwd`、`ls`，逐项核对输出与退出码。iOS 用原有固件测试启动未修改的 TapLamp 并核对预期界面。执行路径涉及的 Phase 0 阻断项须复测通过。

**交付证据**　两端链接或调用记录、真实程序输出和失败样本。复用 [WSM 固件用例](https://github.com/teamCreating/WSApple/blob/ab4bb7d424633ce2716c22c08048eedf0d506222/wsm/tests/phase2_firmware.rs)、[内存与执行器测试](https://github.com/teamCreating/WSApple/blob/ab4bb7d424633ce2716c22c08048eedf0d506222/wsm/tests/vm_and_dynarmic.rs)、[iNT TapLamp 验证](https://github.com/A-BenLi06/iNT/blob/3ac86ebe4804bc9d1e4887d0b0be3816868b08f4/tests/firmware.py#L63)。

## Phase 3　统一多进程与 Mach IPC

**可运行成果**　两个平台通过同一 Rust 客户端与会话服务通信。C++ 通过版本化 C ABI 调用。每个会话拥有独立的服务目录、端口和队列。

**模块与依赖**　对照 iNT 会话桥的 11 个补丁，逐项记录保留、改写或已覆盖的理由。合入客户端授权、独立撤销和指定服务的重启接管，保留 WSM 的进程模型、消息回滚与映射管理。移除会话桥及实验执行路径对原仓归档的构建依赖。

**通过条件**　两个会话同时注册同名服务。对一个会话做三轮 16 MiB 消息与共享映射测试，覆盖接收中断、授权撤销、失败回滚和最终释放。另一个会话的原连接始终可用。普通服务退出与允许接管队列的服务分别测试。全新检出可在不访问两个原仓的情况下构建两端、会话桥和剪贴板源码包。

**交付证据**　补丁对照表、端口与句柄回收前后记录、两端调用路径。参考 [Phase 3 ABI](https://github.com/teamCreating/WSApple/blob/ab4bb7d424633ce2716c22c08048eedf0d506222/wsm/tests/phase3_abi.rs)、[跨进程回归](https://github.com/teamCreating/WSApple/blob/ab4bb7d424633ce2716c22c08048eedf0d506222/wsm/tests/phase3_ipc.rs)和 [iNT 强退回收](https://github.com/A-BenLi06/iNT/blob/3ac86ebe4804bc9d1e4887d0b0be3816868b08f4/tools/wsm/phase3/verify.rs#L50-L78)。

**提前验证图形风险**　并行尝试识别两个文档窗口、附属对话框和后方其他应用，检查是否有独立画面和输入归属。没有可用桌面时，用受控样本验证接口并将真实窗口识别标为待验证。如果只能得到整屏帧，Phase 5B 必须补齐合成前的窗口信息。

## Phase 4　系统引导与按需服务

**验收记录**　[两端会话实测与复测步骤](phase4.md)记录了 Windows 11 x64 上的 macOS 27.3（26C62）和 iOS 27.3（24C69）结果。macOS 验证了核心作业、跨进程通知和按需启动的 cfprefsd。iOS 验证了 SpringBoard 经 PID 1 查找通知服务、notifyd 应答和只读共享页映射。两端都用动态链接的 ARM64 编辑器核对新增服务成功、超时或崩溃后的原进程、连接、未保存文字及撤销记录。

用 `./test.ps1 -Suite Phase4 -IosSysroot $ios -MacRuntime $mac -Evidence .local/phase4` 保存两端的运行证据。`$ios` 指向带启动文件和静态信任缓存的系统根，`$mac` 指向完整的预处理目录。省略两个固件参数时只运行无固件回归。

**可运行成果**　两个平台分别建立自己的系统会话。轻量应用先打开，另一个应用需要额外服务时可以补齐依赖，原应用继续工作。

**模块与依赖**　先安排 `launchd` 的 PID 1 引导，再接入应用进程。分开管理可用服务和已启动服务。完善 BSD、VFS、线程、事件以及服务查找。验证现有启动配置能否在会话内扩展，不能扩展时应先调整引导和服务注册。

**通过条件**　macOS 真实 `launchd` 启动核心作业，另一个进程通过 XPC 写入、读回状态并收到通知。iOS 跨越已有的早期启动检查点，完成一次由系统管理的服务查找和跨进程应答。新服务启动成功、超时或崩溃时，原应用的进程、未保存文本、撤销记录和原连接均保留。

**交付证据**　PID 与服务启动顺序、通知往返、故障前后状态。参考 [WSM Phase 4 固件回归](https://github.com/teamCreating/WSApple/blob/ab4bb7d424633ce2716c22c08048eedf0d506222/wsm/tests/phase4_firmware.rs)和 [iNT 系统启动记录](https://github.com/A-BenLi06/iNT/blob/3ac86ebe4804bc9d1e4887d0b0be3816868b08f4/walkthrough.md#L2840)。

## Phase 5A　完整用户态与真实交互

**验收进度**　[iOS 部分通过](phase5a-ios-status.md)。原版 SpringBoard 和 backboardd 已有[进程证据](../iNT/docs/TESTING.md#ios-5a-进程证据)。预置主屏下曾触控打开“设置”，精简启动另有 GPU 上屏记录。扩展冷启动仍未上屏，返回主屏和再次激活待验证。[macOS 上游记录](../wsm/README.md#phase-5-系统服务与图形登录开发中)覆盖登录画面、认证和 Aqua 会话创建。WSApple 仍需验证可操作的桌面和注销流程。

**可运行成果**　用户能进入 macOS 桌面和 iOS 主屏，并完成基本操作。每个平台单独记录服务就绪、首帧、输入响应、会话进入及退出。

**macOS 验收**　复测系统作业、服务按需启动、网络配置、目录服务与 `launchctl`。用键鼠完成真实登录，进入桌面并注销至登录画面。只看到登录壁纸或密码框时仍标局部通过。

**iOS 验收**　跟踪真实 `backboardd` 与 SpringBoard 启动，确认主屏可接收输入，从主屏打开应用、切回主屏并再次激活。记录阻塞服务与失败位置。

**交付证据**　每一步对应的系统日志、界面记录和输入结果。参考 [WSM 图形测试](https://github.com/teamCreating/WSApple/blob/ab4bb7d424633ce2716c22c08048eedf0d506222/wsm/tests/phase5_graphics.rs)和 [图形交接记录](https://github.com/teamCreating/WSApple/blob/ab4bb7d424633ce2716c22c08048eedf0d506222/wsm/docs/phase5-handoff.md#L31-L50)。

## Phase 5B　独立应用集成到 Windows

**iOS 验收记录**　[快捷方式与复现步骤](phase5b-ios.md)。宿主为 LENOVO 21RK00A5CD（Windows 11 Pro x64 26300），来宾为 iPhone14,7（d27ap，iOS 27.3 24C69）。已通过 Calculator 原窗口唤回与三类环境隔离、FileManager 中文上屏与取消和保存、交路查询内嵌框架加载与在线 G2 查询。自动化用例发送 Win32 输入法消息。实体键盘选词、任务栏手动切换、Windows 10 22H2 和 Windows ARM64 运行仍待验证。`Phase5B` 与 `Phase5B-iOS` 目前调用同一套 iOS 窗口测试。

**可运行成果**　从 Windows 快捷方式启动应用，后台按需准备服务。用户只看到应用窗口，可使用输入法、任务栏和窗口切换。建立应用、环境、窗口与附属对话框的对应关系。

**macOS 验收**　独立打开一个 AppKit 文本编辑器，输入、保存、关闭并重新打开文件。用第二个窗口和保存面板检查焦点以及画面归属。背景应用和系统桌面不得出现在应用窗口里。

**iOS 验收**　从 Windows 启动 Calculator，完成计算后再次点击快捷方式，核对原窗口和计算状态。再用文本应用验证中文输入及取消保存。不同隔离环境不得错误唤回对方窗口。

**交付证据**　进程与窗口标识、再次启动记录、输入和保存结果。对照 [iNT 的桌面验证](https://github.com/A-BenLi06/iNT/blob/3ac86ebe4804bc9d1e4887d0b0be3816868b08f4/docs/IMPLEMENTATION_STATUS.md#L39-L40)与 [WSM 现有整屏呈现](https://github.com/teamCreating/WSApple/blob/ab4bb7d424633ce2716c22c08048eedf0d506222/wsm/src/ipc/kernel/display.rs#L474-L488)。

## Phase 6　同一实例切换与发布验收

**可运行成果**　每个平台的 5A、5B 均通过后，打通系统界面与 Windows 独立窗口之间的双向切换。该阶段同时验证完整用户态、数据持久性、资源回收和性能。

- **窗口交接。** 在 Apple 系统内打开未保存文档或保留计算状态，切到 Windows 操作，再移回原系统。核对同一应用进程、单一输入焦点、撤销记录和对话框。目标端失败时原端可以继续操作。× 仍按应用规则关闭，取消后保留原窗口。
- **系统重启。** macOS 经 Dock 打开 Finder，用 Terminal 写入文件，完整重启会话后核对内容和哈希。iOS 从主屏打开应用、保存状态，重启后验证恢复。两个平台均重跑三类数据环境的隔离用例。
- **资源回收。** 验证保存中不回收、空闲期重开复用、超时后释放、临时沙盒不复用，以及主动打开的完整系统保持运行。对比进程、句柄和共享映射数量。
- **性能与发布。** 在相同机器、固件和输入下记录冷启动、热启动、切换耗时、内存、帧延迟和 IPC 往返。与 Phase 0 和各功能第一次跑通时的记录比较。按 Windows x64 和 ARM64 分列真实覆盖，编译成功与实际运行分开报告。

**交付证据**　四项验收结果、全新环境构建记录、故障恢复记录和性能报告。沿用 [WSM Phase 6 的真实桌面与重启检验](https://github.com/teamCreating/WSApple/blob/ab4bb7d424633ce2716c22c08048eedf0d506222/wsm/docs/07-roadmap.md#L148-L160)。

## 每个 Phase 如何结束

每项用例记录源版本、宿主架构、执行器、固件版本、输入、复测方法、预期及实际输出。分别标记「通过」「部分通过」「失败」「待验证」。缺固件、缺硬件或被跳过的用例均为待验证。

如果高层故障涉及共用代码，留下一条能稳定复现的最小用例。修复后依次复测责任模块、另一个平台和原始场景。交接记录保留已排除的原因、首个失败点、剩余风险与下一次复测入口。

开发使用 Windows 10 与 PowerShell 7。每次修改后在项目根目录的 `walkthrough.md` 记录带 UTC 偏移的时间、改动思路和验证结果，并随修改提交。
