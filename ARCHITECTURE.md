# WSApple 架构

## 启动与进程边界

```mermaid
flowchart TD
    cli["wsapple.ps1"] -->|ipa| pkg["iNT 应用库与 IPA 管理"]
    cli -->|ios| ios["iNT / Windows 宿主"]
    pkg --> ios
    ios --> darwin["Darwin 进程、VFS、Mach IPC"]
    ios --> desktop["UIKit 客体桥与 Win32 合成"]
    darwin -->|按需| service["iNT 专用会话桥与工作进程"]
    cli -->|macos| mac["WSM / Rust CLI"]
    mac --> worker["WSM 会话、工作进程与 Darwin 运行时"]
    worker --> vm["16 KiB VM 与 Dynarmic"]
    worker --> display["IOKit、共享表面与可选 vGPU"]
```

[根入口](wsapple.ps1)选择已构建的宿主，保留调用目录、参数、标准流和退出码。它只在新进程的环境副本中清除私有会话标识、服务授权和阶段开关。各宿主自行建立工作进程和授权。两个宿主都使用 `WSM_SESSION`，凭据、Mach 端口名和共享映射仅对创建它们的会话有效。

| 范围 | 责任与稳定接口 |
| --- | --- |
| [iNT](iNT/docs/ARCHITECTURE.md) | Windows x64 和 ARM64 的 iOS 宿主。应用模式与系统模式共用进程模型、装载器和 Mach IPC。Unicorn 是默认执行器，ARM64 原生执行另有范围限制。 |
| [WSM](wsm/README.md) | Windows x64 的 macOS 宿主。Rust 工作区管理虚拟内存、系统调用、工作进程、固件预处理和显示后端。 |
| [原生依赖](tools/wsm/dynarmic.ps1) | 依据同一份 [版本锁](tools/wsm/sources.lock) 校验源码，应用 Windows x64 与 16 KiB 页适配。iNT 实验执行器和 WSM 分别编译各自的桥及执行预算。 |
| [共享测试](integration/darwin.py) | 在临时目录中构造无固件 Mach-O，检查两个 CLI 直接执行和经根启动器执行的结果。 |

## 共用的 Mach IPC

[wsapple-ipc](core/ipc/Cargo.toml) 将会话、端口、消息、共享映射及工作进程 VM 编成一个 Rust 库。[WSM](wsm/src/lib.rs) 直接引用，iNT x64 通过 [C ABI](iNT/tools/wsm/phase3/bridge.rs) 调用。两端的会话服务共用连接和内核实现，各会话独立持有任务、端口和队列。只有 iOS 协调器显式启用服务目录或重启接管。桥与会话服务应配套更新，详细测试见 [Phase 3](docs/phase3.md)。

iNT 的[实验 CPU 探针](iNT/tools/wsm/README.md)从本仓的原生桥和 VM 构建，与 WSM 共用 Dynarmic 的依赖准备过程。两者独立构建执行预算、寄存器传输和时钟适配，静态库不可互换。

## 开发与验证

1. 修改公共 Darwin 行为时，在 `integration/darwin.py` 增加一个可由两个宿主执行的样例，分别验证返回值、标准输出和失败条件。涉及平台专属 ABI 时把样例放在对应模块的测试目录。
2. 修改 iNT 运行时接口时，运行 `./test.ps1 -Suite Quick` 检查依赖方向，随后用 `./build.ps1 -Test -Bridge` 重建并回归。涉及真实固件时另按 [测试入口](iNT/docs/TESTING.md) 选择用例。
3. 修改 WSM 后运行 `./test.ps1 -Suite WSM`。需要固件的测试显式指定本地目录，使用独立的可写数据卷。共享测试通过只说明覆盖到的指令和 ABI 行为一致。

本次整合基于 [WSApple ab4bb7d](https://github.com/teamCreating/WSApple/tree/ab4bb7d424633ce2716c22c08048eedf0d506222) 与 iNT `3ac86eb`。Git 远端名称属于本机配置。其他克隆可用 `git remote add wsapple https://github.com/teamCreating/WSApple.git` 和 `git fetch wsapple` 获取后续更新。保留上游的 `iNT/`、`wsm/` 路径，便于按模块审查差异。
