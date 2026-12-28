# WSApple Phase 3 多进程与 Mach IPC

iNT x64 与 WSM 现在依赖同一个 [wsapple-ipc](../core/ipc/Cargo.toml)。[库入口](../core/ipc/src/lib.rs)只编译通信、工作进程 VM、共享映射、时钟及相关表面接口。构建会话桥不需要 CPU 翻译器或 Apple 固件。

## 调用路径

- macOS 的 [DarwinProcess](../wsm/src/runtime.rs) 使用 [WSM 重导出的 Client](../wsm/src/lib.rs) 向 `wsm-sessiond.exe` 发送请求。每个会话有自己的进程作业、内核、服务目录和端口空间。工作进程仍负责自己的页表和 CPU。
- iOS 的 [C++ 客户端](../iNT/src/ipc/session_ipc.hpp) 通过 `phase3_v2_control`、`phase3_v3_message` 及映射租约调用 [Rust 桥](../iNT/tools/wsm/phase3/bridge.rs)。桥也使用上述 Client。独立的 `phase3-sessiond.exe` 入口允许协调器显式选择单服务或目录模式。常规 iNT 本地端口仍走进程内实现。
- 两个守护程序都进入 [session.rs](../core/ipc/src/session.rs)。连接建立时分配任务，按服务端授予的角色处理请求。普通服务随接收任务退出而销毁，受管服务和指定重启的服务允许接管。会话凭据不跨实例复用。运行时组件需配套更新。
- [队列](../core/ipc/src/ipc/kernel/queue.rs)在接收时暂存映射和新授予的权利。客户端写完客体内存才确认接收。写入失败或任务中途退出会回收临时权利。普通 OOL 是发送时快照，实时共享通过具名内存项显式映射。接收方已取得的独立映射可以保留到最后一次解除映射。
- iNT 在[发送端](../iNT/src/ipc/ports_session.inc)先清掉普通客体 OOL 描述符中的标记。桥接层只对已经建立的共享项保留实时映射，分别处理只读共享项 `0x41`、命名内存 `0x43` 和 IOSurface `0x45`。普通虚拟复制保留快照语义。

## iOS 系统引导扩展

模块分支后续的 5 项扩展已迁入公共 IPC 实现。与原来的 11 项一样，不再运行外部补丁。私有启动任务通过[私有管道](../core/ipc/src/private.rs)传递启动身份、签名映像、服务端口、队列状态和一次性发送权。[映像快照](../core/ipc/src/ipc/kernel/boot_image.rs)和[端口交付](../core/ipc/src/ipc/kernel/boot_port.rs)由服务端处理。进程退出、替换映像、端口转交和接收失败分别测试。

## 旧桥的 11 项补丁

下面的名称对应基线 `7b3585b` 中 `iNT/tools/wsm/phase3/*.patch`。实现已纳入仓内代码，构建不再下载 WSM 源码或应用这些补丁。

| 补丁 | 处理方式与原因 |
| --- | --- |
| sender | 扩展 WSM 的 Sender 快照。同时保留传输任务号和 Darwin PID，避免用客体消息字段辨认来客。确认成功后才更新最后发送者。 |
| restart | 在[服务目录](../core/ipc/src/ipc/kernel/catalog.rs)中保留原子 CheckIn。仅指定服务暂存接收权及队列，最后一个任务离开时清空。 |
| managed | 保留[按需启动与失败预算](../core/ipc/src/session/managed.rs)。鉴权后的监听端和客户端使用独立入口，查询只预留目的端口。 |
| vectors | 在现有 Packet 上增设可选辅助向量，独立校验长度、首部和保留字段。保留当前 OOL 端口数组与虚拟复制快照语义。 |
| generation | 保留每项服务的代数和在线检查，服务退出、接管与显式撤销不能沿用旧实例授权。 |
| private | [私有管道](../core/ipc/src/private.rs)复用有长度限制的会话帧。私有任务不绑定协调器的进程句柄，断开后不重放请求。 |
| catalog | 将查询白名单、独占登记及受管端口的转交限制并入现有权利检查。普通会话继续支持原有 Publish。 |
| boot | 在[引导内核](../core/ipc/src/ipc/kernel/bootstrap.rs)同一把锁下验证两个发送权，全部有效才创建子任务，沿用 WSM 任务分配。 |
| boot-audit | 将监督器指定的 PID、UID、GID 存入私有任务快照，保留 WSM 原有审计尾部。 |
| boot-audit-version | 在专属管道上推进已绑定任务的 exec 代数，拒绝重复、倒退和普通 TCP 请求。已入队的消息保留原身份。 |
| catalog-grant | 单独跟踪每个入口的活动任务。目录连接断开时清除自己的待处理请求，撤销授权时再关闭该授权的所有连接并释放在途权利。其他授权继续使用原服务。 |

## 在 Windows x64 复测

用 PowerShell 7，在新检出根目录执行。需要 Rust 1.90 MSVC、Visual Studio C++ 与 CMake、Git、uv。首次准备仍需第三方库和工具链。剪贴板组件使用的 Darwin 链接器可经 iNT 测试准备。

```powershell
./build.ps1 -Target All
./test.ps1 -Suite Phase3
./test.ps1 -Suite Shared
Push-Location iNT
./build.ps1 -Test
../test.ps1 -Suite SystemBoot
pwsh -NoProfile -File ./tools/wsm/build.ps1
pwsh -NoProfile -File ./tools/wsm/phase3/build.ps1
./.venv/Scripts/python.exe -B -c "import sys; sys.path.insert(0, 'tests'); import ld64; ld64.linker()"
pwsh -NoProfile -File ./tools/build-isolated-pasteboard.ps1
Pop-Location
```

- `Phase3` 跑 [ABI](../wsm/tests/phase3_abi.rs)、[MIG](../wsm/tests/macho_loader_and_mig.rs)、[双会话](../wsm/tests/phase3_ipc.rs)、[受控窗口](../wsm/tests/phase3_windows.rs)和 Rust 单元测试。随后 Rust 客户端通过 WSM 守护程序与运行 ARM64 echo 的 iNT 宿主交换内联消息、16 MiB 快照及部分页回复。
- [双后端验证器](../iNT/tools/wsm/phase3/verify.rs)另跑 iOS 入口，交换 Unicorn 和 Dynarmic 的客户端与服务端角色，分别验证正常退出和强退。受管服务测试覆盖独立撤销与接管，普通服务测试覆盖死亡通知及同名会话隔离。
- [源码包](../iNT/tools/build-isolated-pasteboard.ps1)保存本地构建输入的逐文件 SHA-256、Cargo.lock、离线依赖、Rust 标准库源码、许可证和客体源文件。打包过程在临时目录用 `cargo build --locked --offline` 生成实际分发的 DLL 与守护程序。保留旧版便携包的来源校验。

## Windows x64 实测记录

2026-12-20 UTC+08:00 在 Windows 10 x64 验收。根入口 `-Suite Phase3` 通过 60 项，其中 MIG 与加载器 8 项、Mach ABI 4 项、IPC 14 项、受控窗口 1 项、共享库 28 项和 C 桥 5 项。附加跨端测试由 Rust 通过 `wsm-sessiond.exe` 调用 iNT 中的 ARM64 服务，完成 RPC、16 MiB 快照和非整页回复。再用 `phase3-sessiond.exe` 交换 Unicorn 与 Dynarmic 的角色，两次强退前后句柄都为 116，端口都回到 6 个。根入口 Shared 通过。WSM 的会话、通知、审计、内存项、表面专项共 20 项通过。iNT 的缓存及启动测试通过 55 项，SystemBoot 五组通过。

同一台主机上的两份 `wsm-sessiond.exe` 同时登记 `inbox`。下表记录一次完整运行，句柄是进程的实际采样值，测试按每轮是否回到本次基线判定。每轮保留 B 的连接、服务和待回复请求，在 A 内交换 16 MiB 快照与可写内存项，触发客体写入失败，再终止等待接收的工作进程。

| 轮次 | A 排队时的任务 / 端口 / 消息 / 映射 / 等待者 | A 回收后 | A 句柄（开始 / 排队 / 回收） | B 原连接回复 |
| --- | --- | --- | --- | --- |
| 1 | 2 / 18 / 1 / 2 / 1 | 1 / 9 / 0 / 0 / 0 | 120 / 130 / 120 | 103 |
| 2 | 2 / 18 / 1 / 2 / 0 | 1 / 9 / 0 / 0 / 0 | 120 / 130 / 120 | 105 |
| 3 | 2 / 18 / 1 / 2 / 0 | 1 / 9 / 0 / 0 / 0 | 120 / 130 / 120 | 107 |

A 释放回调、回复和通知端口后，两边均回到各自的初始状态，剩余 1 个观察任务、6 个内建端口和 120 个宿主句柄。第二、三轮通过远程映射确认工作进程已进入接收。另一个[受管服务测试](../core/ipc/src/ipc/kernel/restart_tests.rs)连续三轮撤销一方授权、接管并按原顺序收取其余请求。每轮回到 2 个任务、13 个端口，消息、映射和等待者均为零。全部任务退出后各项为零。

另用本机已有的固件和 ioswine 测试 [Foundation 代理](../iNT/tests/named_session.py)。`--keep-service` 保持客户端任务 101，在任务 100 被终止后收到一次连接中断，由任务 102 恢复应答。`--catalog` 验证受限客户端查询第二项失败、两客户端共用第一项、关闭第一项后复用第二个工作进程，以及最后一份授权撤销后的清理。上述固件与测试数据不随仓库分发。

本地源码包校验覆盖 36 份仓内构建输入和 29 个 Windows 目标依赖。对照源码包与检出的文件，除导出时调整桥的相对依赖路径，所有本地输入逐字节一致。生成的 `pasteboard-source.zip` 位于 `iNT/build/isolated-pasteboard/`，其摘要记录在同目录的 `pasteboard-distribution.json` 中。未将固件、编译工具链或分发产物加入 Git。

## 窗口预研范围

受控样本提供两个文档、一个附属对话框以及后方其他应用的层级、边界和输入端口。用会话中的独立 IOSurface 和实际 Mach 消息校验画面、生产者及点击投递。真实桌面识别和物理输入待验证。Phase 5B 仍需从合成前获得窗口标识、所属进程、父子关系、几何及焦点信息。整屏输出无法提供全部信息。
