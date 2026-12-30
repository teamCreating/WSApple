# WSApple 架构

## 启动与进程边界

```mermaid
flowchart TD
    prep["wsapple prepare / verify / run"] --> data["只读系统根与可写数据卷"]
    data --> ios
    data --> mac
    cli["wsapple.ps1"] -->|ipa| pkg["iNT 应用库与 IPA 管理"]
    cli -->|ios| ios["iNT / Windows 宿主"]
    pkg --> ios
    ios --> darwin["Darwin 进程、VFS、Mach IPC"]
    ios --> desktop["UIKit 客体桥与 Win32 合成"]
    darwin -->|应用模式按需依赖| service["iNT 专用会话桥与工作进程"]
    darwin -->|系统模式| init["PID 1 宿主 · 原版 launchd"]
    init -->|按固件作业策略| child["独立 Windows 子进程 · 可经 xpcproxy 换入目标映像"]
    init -->|持有本次引导的内核| ipc
    child -->|私有管道| ipc
    cli -->|macos| mac["WSM / Rust CLI"]
    mac --> worker["WSM 会话、工作进程与 Darwin 运行时"]
    worker --> vm["16 KiB VM 与 Dynarmic"]
    service --> ipc["wsapple-ipc · 各会话独立"]
    worker --> ipc
    ios --> abi["wsapple-abi / wsapple-macho"]
    mac --> abi
    worker --> display["IOKit、共享表面与可选 vGPU"]
```

[根入口](wsapple.ps1)选择已构建的宿主，保留调用目录、参数、标准流和退出码。它只在新进程的环境副本中清除私有会话标识、服务授权和阶段开关。各宿主自行建立工作进程和授权。两个宿主都使用 `WSM_SESSION`，凭据、Mach 端口名和共享映射仅对创建它们的会话有效。

| 范围 | 责任与稳定接口 |
| --- | --- |
| [iNT](iNT/docs/ARCHITECTURE.md) | Windows x64 和 ARM64 的 iOS 宿主。应用模式与系统模式共用进程模型、装载器和 Mach IPC。Windows x64 使用 Unicorn。Windows ARM64 对符合条件的独立程序优先采用原生执行。 |
| [WSM](wsm/README.md) | Windows x64 支持系统会话，ARM64 支持有限的独立 Mach-O。Rust 工作区管理虚拟内存、系统调用、工作进程、固件预处理和显示后端。 |
| [原生依赖](tools/wsm/dynarmic.ps1) | 依据同一份 [版本锁](tools/wsm/sources.lock) 校验源码，应用 Windows x64 与 16 KiB 页适配。iNT 实验执行器和 WSM 分别编译各自的桥及执行预算。 |
| [共享测试](integration/darwin.py) | 在临时目录中构造无固件 Mach-O，检查两个 CLI 直接执行和经根启动器执行的结果。 |

## iOS 系统模式的承载边界

[iOS 总体架构](docs/ios-architecture.md)说明完整系统和独立应用如何复用运行能力，以及哪些资源应由整个系统共享。

**现状**　Windows 上的 `iuwp.exe` 承载原版 `launchd`。[启动树](iNT/src/darwin/system_process.hpp)按作业请求创建独立的 `--system-child`。[代理换入目标映像](iNT/src/main.cpp)在同一个 Windows 进程内完成，保留客体 PID 并推进审计版本。PID 1 宿主内的 [私有引导桥](iNT/tools/wsm/phase3/boot.rs)为子任务建立管道和服务线程，使用会话内同一个 [Mach 内核](core/ipc/src/ipc/kernel/bootstrap.rs)。因而新增服务既增加本地执行成本，也增加其他服务访问共享资源时可能遇到的等待。

**设计提案**　[Phase 5A 用户态运行成本与架构](docs/phase5a-runtime-design.md)按固件、环境、会话、进程、映像和请求划分状态。优先分离采证与执行，量化启动拥塞和空闲扫描，再决定哪些只读工作值得共享、哪些宿主资源可以延迟到第一次使用。完整系统沿用固件的启动条件与顺序。独立窗口按需补依赖的策略仅适用于应用入口。

## Execution by host architecture

```mermaid
flowchart TD
    app["iOS or macOS executable"] --> loader["Shared Mach-O parsing and platform loader"]
    loader --> x64["Windows x64 translation"]
    loader --> arm["Windows ARM64 native execution"]
    x64 --> abi["Darwin ABI and platform services"]
    arm --> abi
    abi --> nt["Windows NT"]
```

The [iNT selector](iNT/src/execution/dispatch.hpp) checks the image and requested services before guest initialization. A trusted freestanding ARM64 program runs on a private NT thread. The native memory adapter records Darwin supervisor calls and the exception handler dispatches them to the same iNT process model as Unicorn. The guest shares the host address space. Use only trusted code built for the supported ABI. Automatic selection keeps dyld, shared caches, ARM64e, windows, network services and execution limits on the translated path. An incompatible forced native request fails. Execution errors never trigger a second run.

WSM uses Dynarmic for the x64 macOS runtime. Its [ARM64 engine](engines/reference/native.rs) loads a freestanding LC_MAIN image with one RX segment and prepares the argument stack through the WSM loader. Eligible integer instructions run directly. Checked operations handle memory, PC-relative addresses, control flow, protected host registers and Darwin traps. The current instruction subset and single-task Darwin implementation cannot run macOS dyld or a desktop session. The platforms share ABI definitions and Mach-O parsing and retain separate process models.

Build from the repository root with PowerShell 7 and the ARM64 MSVC Rust target installed. The ARM64 launcher selects WSM from `wsm/target/aarch64-pc-windows-msvc/release`. Cross-building the WSM tests on x64 only compiles them. Run the shared check on the target to verify both direct and launcher routes.

```powershell
./build.ps1 -Target iNT -Arm64
./build.ps1 -Target WSM -Arm64 -Test
./wsapple.ps1 ios --trace ./iNT/build/hello
./wsapple.ps1 macos
./test.ps1 -Suite Shared
```

## 共享的 Darwin 核心

[固件与数据工具](docs/phase1.md)管理两端的系统根、缓存和独立可写卷。平台适配器在启动前校验输入，用户数据由会话环境选择。

两个宿主共用 [Mach-O 命令解析与选片](core/macho/load.hpp) 和 [Darwin ABI](core/abi/darwin.hpp)。Rust 经版本化 C 接口接收段信息，C++ 用同一解析器的访问器读取 iOS 专有装载命令。两端共用 16 KiB 页范围、权限、缓存映射与系统调用分类检查。各自的 VM 保留分配器、分页、地址上限和缓存重定位策略。执行器的线程上下文留在 [engines](engines/) 对应的进程中。调用路径与验证方法见 [Phase 2](docs/phase2.md)。

[wsapple-ipc](core/ipc/Cargo.toml) 将会话、端口、消息、共享映射及工作进程 VM 编成一个 Rust 库，源码归属 `core/ipc/`。窗口与可选 GPU 后端归属 `graphics/`。两个平台的会话服务共用连接和内核实现，各会话独立持有任务、端口和队列。iOS 协调器可显式启用服务目录或重启接管。平台桥与会话服务应配套更新，详细测试见 [Phase 3](docs/phase3.md)。

[WSM 697e412](https://github.com/teamCreating/wsm/commit/697e412f620551f779b6ca6be27ccbb10743f21b) 的任务终止、端口提取和接收端属性与 iOS 的启动任务、一次性发送权及服务端口共用该实现。Windows 进程和会话服务必须成套构建。iOS 的私有请求只通过会话桥处理。

iNT 的[实验 CPU 探针](iNT/tools/wsm/README.md)从本仓的原生桥和 VM 构建，与 WSM 共用 Dynarmic 的依赖准备过程。两者独立构建执行预算、寄存器传输和时钟适配，静态库不可互换。

## macOS 图形登录与阶段归属

WSM 的 Phase 5 对应此处的 **Phase 5A · 完整用户态与真实交互** 中的 macOS 路径。下表按功能列出此次合入对各阶段的影响。底层能力可单独回归，阶段验收仍按 WSApple 的双平台目标进行。

| WSApple 阶段 | 本次接入的能力 | 验证入口 |
| --- | --- | --- |
| 2 · 执行与内存 | Dynarmic 遇到部分未译码的 FP16 SIMD 指令时由运行时模拟，供桌面渲染使用 | [FP16 单测](wsm/src/runtime/fp16.rs) |
| 3 · Mach IPC | MIG 3215 提取端口权，3218 支持接收端属性，任务终止时中断等待 | [端口测试](wsm/tests/phase5_identity.rs)、[消息队列](core/ipc/src/ipc/kernel/queue.rs) |
| 4 · 引导与服务 | 终止目标进程并交付退出状态、审计、图形服务启动范围，以及从系统模板只读映射 PAM 配置 | [子进程](wsm/tests/phase4_spawn.rs)、[审计](wsm/tests/phase5_audit.rs)、[VFS](wsm/src/vfs.rs) |
| 5A · macOS 图形登录 | 窗口适配 Windows 工作区、光标测量、键鼠输入和 Aqua 会话识别 | [图形测试](wsm/tests/phase5_graphics.rs)、[上游实测边界](wsm/README.md#phase-5-系统服务与图形登录开发中) |

当前仍按整屏呈现。独立 App 窗口提取与归属属于 Phase 5B，同一实例跨桌面切换属于 Phase 6。两者及 iOS 主屏均需各自验证。

## 开发与验证

1. 修改公共 Darwin 行为时，在 `integration/darwin.py` 增加一个可由两个宿主执行的样例，分别验证返回值、标准输出和失败条件。涉及平台专属 ABI 时把样例放在对应模块的测试目录。
2. 修改 iNT 运行时接口时，运行 `./test.ps1 -Suite Quick` 检查依赖方向，随后用 `./build.ps1 -Test -Bridge` 重建并回归。涉及真实固件时另按 [测试入口](iNT/docs/TESTING.md) 选择用例。
3. 修改 WSM 后运行 `./test.ps1 -Suite WSM`。需要固件的测试显式指定本地目录，使用独立的可写数据卷。共享测试通过只说明覆盖到的指令和 ABI 行为一致。

本次整合基于 [WSApple ab4bb7d](https://github.com/teamCreating/WSApple/tree/ab4bb7d424633ce2716c22c08048eedf0d506222) 与 iNT `3ac86eb`。Git 远端名称属于本机配置。其他克隆可用 `git remote add wsapple https://github.com/teamCreating/WSApple.git` 和 `git fetch wsapple` 获取后续更新。源码按职责归入模块，iOS 与 macOS 只在平台 API 和启动适配处保留差异。
