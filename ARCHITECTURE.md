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

[根入口](wsapple.ps1)选择已构建的宿主，保留调用目录、参数、标准流和退出码。它只在新进程的环境副本中清除私有会话标识、服务授权和阶段开关。各宿主自行建立工作进程和授权。两个协议都使用 `WSM_SESSION`，凭据、Mach 端口名和共享映射仅对创建它们的会话有效。

| 范围 | 责任与稳定接口 |
| --- | --- |
| [iNT](iNT/docs/ARCHITECTURE.md) | Windows x64 和 ARM64 的 iOS 宿主。应用模式与系统模式共用进程模型、装载器和 Mach IPC。Unicorn 是默认执行器，ARM64 原生执行另有范围限制。 |
| [WSM](wsm/README.md) | Windows x64 的 macOS 宿主。Rust 工作区管理虚拟内存、系统调用、工作进程、固件预处理和显示后端。 |
| [原生依赖](tools/wsm/dynarmic.ps1) | 依据同一份 [版本锁](tools/wsm/sources.lock) 校验源码，应用 Windows x64 与 16 KiB 页适配。iNT 实验执行器和 WSM 分别编译各自的桥及执行预算。 |
| [共享测试](integration/darwin.py) | 在临时目录中构造无固件 Mach-O，检查两个 CLI 直接执行和经根启动器执行的结果。 |

## 两种 WSM 用法

工作区的 `wsm/` 在 `429c994` 基础上合入了 [WSM 697e412](https://github.com/teamCreating/wsm/commit/697e412f620551f779b6ca6be27ccbb10743f21b)。Mach IPC 请求和应答已扩展，使用同一次构建的 `wsm.exe` 与 `wsm-sessiond.exe`。iNT 的 [x64 会话桥](iNT/tools/wsm/phase3/README.md)仍基于 `875f781`，在隔离的缓存中应用补丁，提供有版本的 C 接口、按客户端授权的服务、审计身份及撤销。切换宿主时无需复制另一方的 DLL 或服务程序。更新桥时需一起构建 iNT 宿主、DLL 和会话服务。

iNT 的[实验 CPU 探针](iNT/tools/wsm/README.md)使用 `96c22ae` 的接口。它与 WSM 共用 Dynarmic 的依赖准备过程，但使用独立的代码缓存、寄存器传输和时钟适配。Rust 工作区的原生桥按时间片返回调度器。两个构建目录不能交叉复用原生桥的静态库。

## macOS 图形登录与阶段归属

WSM 的 Phase 5 对应此处的 **Phase 5A · 完整用户态与真实交互** 中的 macOS 路径。下表按功能列出此次合入对各阶段的影响。底层能力可单独回归，阶段验收仍按 WSApple 的双平台目标进行。

| WSApple 阶段 | 本次接入的能力 | 验证入口 |
| --- | --- | --- |
| 2 · 执行与内存 | Dynarmic 遇到部分未译码的 FP16 SIMD 指令时由运行时模拟，供桌面渲染使用 | [FP16 单测](wsm/src/runtime/fp16.rs) |
| 3 · Mach IPC | MIG 3215 提取端口权，3218 支持接收端属性，任务终止时中断等待 | [端口测试](wsm/tests/phase5_identity.rs)、[消息队列](wsm/src/ipc/kernel/queue.rs) |
| 4 · 引导与服务 | 终止目标进程并交付退出状态、审计、图形服务启动范围，以及从系统模板只读映射 PAM 配置 | [子进程](wsm/tests/phase4_spawn.rs)、[审计](wsm/tests/phase5_audit.rs)、[VFS](wsm/src/vfs.rs) |
| 5A · macOS 图形登录 | 窗口适配 Windows 工作区、光标测量、键鼠输入和 Aqua 会话识别 | [图形测试](wsm/tests/phase5_graphics.rs)、[上游实测边界](wsm/README.md#phase-5-系统服务与图形登录开发中) |

当前仍按整屏呈现。独立 App 窗口提取与归属属于 Phase 5B，同一实例跨桌面切换属于 Phase 6。两者及 iOS 主屏均需各自验证。

## 开发与验证

1. 修改公共 Darwin 行为时，在 `integration/darwin.py` 增加一个可由两个宿主执行的样例，分别验证返回值、标准输出和失败条件。涉及平台专属 ABI 时把样例放在对应模块的测试目录。
2. 修改 iNT 运行时接口时，运行 `./test.ps1 -Suite Quick` 检查依赖方向，随后用 `./build.ps1 -Test -Bridge` 重建并回归。涉及真实固件时另按 [测试入口](iNT/docs/TESTING.md) 选择用例。
3. 修改 WSM 后运行 `./test.ps1 -Suite WSM`。需要固件的测试显式指定本地目录，使用独立的可写数据卷。共享测试通过只说明覆盖到的指令和 ABI 行为一致。

本次整合基于 [WSApple ab4bb7d](https://github.com/teamCreating/WSApple/tree/ab4bb7d424633ce2716c22c08048eedf0d506222) 与 iNT `3ac86eb`。Git 远端名称属于本机配置。其他克隆可用 `git remote add wsapple https://github.com/teamCreating/WSApple.git` 和 `git fetch wsapple` 获取后续更新。保留上游的 `iNT/`、`wsm/` 路径，便于按模块审查差异。
