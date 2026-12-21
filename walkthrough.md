# Walkthrough

## 2026-12-19T17:23:50+08:00 Import iNT under /iNT

Import A-BenLi06/iNT at f1da472727e4a0c861e0e11670fee032a949e8e9 from codex/ios27-userspace. Keep the original Git tree intact under iNT and retain the source commit as the second parent so its history remains available. The existing root readme.md stays unchanged.

## 2026-12-20T01:06:12+08:00 Import WSM under /wsm

Import teamCreating/wsm main at 429c99477066133dc453f884d4fed467cc7fdd5f as a subtree. Retain the upstream commit as a second parent and verify that iNT and the root readme remain unchanged.

[iNT 过往开发记录](iNT/walkthrough.md)

## 2026-12-20 01:26:29 UTC+08:00 · 合并 WSApple 的 iNT 系统分支和 WSM 历史

将 https://github.com/teamCreating/WSApple.git 接为 wsapple，保留 origin 指向 iNT，集成分支跟踪 wsapple/main。以本地 3ac86eb 和 WSApple ab4bb7d 为两个父提交。远端 iNT/ 等同于 f1da472，先用 Git 三方合并还原到同一目录，逐项协调启动、端口和测试冲突。原样纳入 wsm/ 的 429c994 源码和许可。上游两份导入记录可用 git show ab4bb7d:walkthrough.md 和 git show ab4bb7d:iNT/walkthrough.md 查看。

保留桌面 IPA、独立服务授权、审计版本和跨 exec 签名校验。接入受信服务代理的映像替换、独立 bootstrap 与注册端口、启动树内 POSIX 共享内存、只读可清除内存条目、子进程身份快照、显示尺寸和进程资源限制。两条分支对凭据及进程活跃标记的模型不同，沿用主线受控派生和 dirty 语义，未启用旧分支的任意运行时 UID/GID 改写。拒绝未知 exec 约束的测试使用单独数据卷，确保命中预期检查。

本机 Windows x64 上，WSM 兼容桥 Rust 测试 9 项、iNT runtime 39 项、IPA 42 项、cache 55 项通过。原版固件显示回归验证 393×852@3 和 360×780。新增 integration/darwin.py，用相同无固件 ARM64 Mach-O 验证两个宿主的 task_self、write、退出码 37 和拒绝异构映像。WSM 宿主使用开发中的原生依赖适配构建，完整工作区验证单独记录。

## 2026-12-20 01:38:45 UTC+08:00 · 对齐 WSApple 目录并验证两端构建

将 iNT 的源码、构建入口和历史记录移到 iNT/。把平铺的 C++ 宿主拆成 runtime、execution、loader、darwin、ipc、vfs、network、security、services、windows，抽出 Memory、Mounts、执行入口和信任服务声明。增加跨模块循环检查。WSM 和 iNT 共用带版本锁的 Dynarmic 准备过程，独立编译原生桥。根入口负责构建、测试、启动和会话隔离。修正子目录下 Git 应用补丁时跳过带 diff 头的文件。

实测确认挂载检查会拒绝经过目录连接的映像，已移除临时连接，改用实体构建目录和独立虚拟环境。Quick、SystemBoot 五组、共享 ABI、三后端示例、实验桥及两种 ARM64 交叉链接通过。WSM 的 243 项测试成功，1 项在 XPACI 报 UndefinedInsn，17 项忽略。上游缺少定制 vendor，保留原始断言。Windows ARM64 未真机执行。后续主项目使用以 teamCreating/WSApple 为 origin 的独立检出。

## 2026-12-20 01:39:34 UTC+08:00 · 确立 WSApple 主仓库与两个来源

在独立的 WSApple 仓库，以 teamCreating/WSApple 的 ab4bb7d 作为第一父提交，A-BenLi06/iNT 的 3ac86eb 作为第二父提交。teamCreating/wsm 的 429c994 已在第一父提交中完整保留。将之前验证的双端整合结果带入工作区，保留两个上游目录、原始许可、共享构建入口和跨端测试。现有 iNT 目录下的历史和 WSApple 根记录分别保留。实体构建目录下 iNT 离线回归已完成，包含 55 项系统与缓存测试。

## 2026-12-20 02:42:49 UTC+08:00 · WSApple 架构总览与 Phase 0–6 实施路线

将已确认的双目标架构、Rust 与 C++ 模块分工、会话管理和窗口迁移规则整理到 docs/architecture.md。参照 WSM 的阶段验收流程，在 docs/phases.md 记录并行开发线、依赖、通过条件及回归证据。区分上游已有记录与 WSApple 待复测项目，避免以首帧代替实际交互验收。

已检查文档相对链接、两张 Mermaid 图的代码块和各阶段标题。仅更新文档，未运行项目构建或改变开发中的源码。

## 2026-12-20 03:06:03 UTC+08:00 · Phase 0 双端执行基线与已知失败

以独立工作树中的 7b3585b 为对照，避免将根 Cargo 工作区、core/ 和配套的未提交实验混入基线。保留 iNT 和 WSM 直启及根启动器，用同一份无固件 ARM64 Mach-O 检查任务端口、写入长度、退出码 37，并核对两种加载器拒绝错误架构的具体原因。增加 -RuntimeRoot 和 Phase0 测试入口，将输入、脚本、宿主指纹、输出和逐项结果写入独立报告。复测说明与实测记录见 [Phase 0](docs/phase0/README.md)。

Windows 10 x64 实测共享路径 8/8、判定逻辑 7/7、三后端示例通过。Rust 执行与 VM 专项 15/16，通过单项复现确认 Dynarmic 在 XPACI 处返回 UndefinedInsn，PC 为 0x100040008。保留原断言，只有此项失败时套件返回 2，其他异常返回 1。空端口与失效端口两组反向验证均在两个宿主返回 99。

iNT 离线构建和回归完成，另建 x64 IPC 桥后选取的 9 项桥接测试全部通过。缓存与启动组从 51 项通过、4 项跳过，变为 54 项通过、1 项失败。4 项跳过均已补验，关键子进程测试出现执行预算超限，按原限制单独复测仍有超时。同一宿主复制到无桥临时目录后独立复测通过，根因待查。缺少固件的 8 项网络测试及窗口站创建失败的剪贴板检查跳过。两种 Windows ARM64 宿主均已交叉链接并核对 PE 机器类型，未做真机执行。

## 2026-12-20 03:06:50 UTC+08:00 · 修复 Phase 5 图形桥的首次构建检查

在固定的 reims-vgpu 85d71eb 上首次运行 wsm/scripts/build-vgpu.ps1，复现 Unexpected reims-vgpu Cargo.toml。原脚本只写了 37 位对象 ID，原始清单无法进入本地依赖替换分支。用上游文件和本机 git rev-parse HEAD:Cargo.toml 交叉核对，补齐缺少的 ce6。保留锁定提交、补丁后清单及客体资源校验。

用 git hash-object 复算，原始清单为 9d5c63eb330b1509c0022ad7a9a6ce6fe3a1028b，替换两项 metal2vulkan 依赖后为 a829f7afe32f56e49f48f9af9bf33a3577c8d32e。重跑脚本已进入 Cargo 构建。图形测试与指令兼容性结果在后续预研记录中单列。

## 2026-12-20 03:35:00 UTC+08:00 · WSM Phase 5 预研与本机验证

新增 [Phase 5 预研](wsm/docs/phase5-research.md)，从 WSM README 链入。依照路线图分开核对系统服务、网络配置、目录认证、launchctl 和图形登录。对照旧交接记录与当前 OOL 发送快照、跨页内存条目和输入队列实现。给出从稳定画面、双向光标反馈到 UID 501 用户图形作业和正常注销返回的验证顺序。

Windows x64 上执行 ./test.ps1 -Suite WSM，按顶层程序汇总，排除重复的子进程结果后为 237 通过、1 失败、17 忽略。原始组合用例仍在 XPACI 失败。使用 integration/darwin.py 的最小 Mach-O 单独运行 13 条样例，7 条对照正常退出，XPACI、PACGA、LDRAA、FJCVTZS、BLRAA、RETAA 各自在目标 PC 报异常。复跑报告中的脚本得到相同结果。未改运行时或放宽断言。

以项目缓存中的 Rust 1.98.1 和显式 MSVC、SDK 路径构建图形桥，首次及重复构建均成功，生成 DLL 与图形插件。Rust 1.90.0 构建的测试程序另启用 5 项 GPU 测试，全部通过，包含 /bin/testprog 的 321×240 DXGI 首帧。合计 242 通过、1 失败、12 项未运行。Phase 5 文件内 42 通过、8 项未运行。本机未配置 macOS 运行目录，真实固件、键鼠登录与注销待验。已核对 Markdown 本地链接及 PowerShell 语法。

仓库现有 post-commit 钩子在上一次提交时将 origin 的 codex/wsapple-modules 从 643c3dd 推进至 e41a00a。报告仅提交到本地，本次提交单独指定空钩子目录，不更改仓库配置。

## 2026-12-20 03:35:27 UTC+08:00 · Phase 3 统一多进程与 Mach IPC

在 WSApple 独立工作树中接续 Phase 0 的 feb9fc2。以仓内 WSM 的进程模型、消息事务和映射管理为基础，抽出 [wsapple-ipc](core/ipc/Cargo.toml)。WSM 直接使用同一 Rust 客户端，iNT x64 经版本化 C ABI 调用。保留两端各自的启动器，移除会话桥和实验 CPU 探针对两个原仓归档的依赖。[Phase 3 手册](docs/phase3.md)记录 11 项补丁的去向、调用路径、复测命令和逐轮资源计数。

把服务目录、客户端授权、独立撤销、指定服务的排队接管、启动审计和私有管道纳入共享实现。额外覆盖了同一授权下一个连接先退出、其余连接再撤销的顺序。iNT 启动回归暴露出只读共享内存项被快照化的问题。只允许桥在宿主暂存区显式选择既有共享段，普通 OOL 和带有相同保留字节的客体描述符继续在发送时复制。剪贴板源码包按文件记录本仓输入和依赖，保留旧版包校验。

Windows 10 x64 验收通过 Phase3 的 60 项及 Rust 到 iNT 的跨进程调用、Shared、Quick、SystemBoot 五组、iNT 缓存及系统测试 55 项、WSM 专项 20 项和实验后端 Rust 测试 12 项。三个 16 MiB 强退轮次中 A 的句柄均为 120 → 130 → 120，B 原连接分别收到 103、105、107。双后端互换角色后两次强退均为 116 → 116。使用本机固件另验 Foundation 重启和目录撤销，客户端保持原连接。剪贴板离线重建后核对 36 个本地输入和 29 个目标依赖。干净索引导出可离线解析三个 Cargo 工程，PowerShell 入口语法检查通过。

高负载并发构建期间，mktimer 和部分启动等待曾超时，保留原断言与限额，独立复测通过。iNT 常规测试中 8 项网络用例和一个窗口站相关剪贴板检查跳过。图形预研仅用受控样本验证两个文档、附属对话框和后方应用的画面及输入归属。真实桌面识别、物理输入和 Windows ARM64 真机尚未验证。

## 2026-12-20 03:46:40 UTC+08:00 · Phase 2 共用 Mach-O 装载、16 KiB 虚拟内存与执行器

在独立工作树中对齐 Phase 0 的 feb9fc2，沿用已有的 ABI 和选片原型。将 Cargo 工作区与锁文件移到根目录。core/macho 的 C++ 解析器供 iNT 直接调用，WSM 通过版本化 C 接口读取同一结果。iOS 优先 arm64，macOS 优先 arm64e。映射前检查切片、段、入口、权限及共享缓存范围。core/abi 统一 16 KiB 页、commpage、24 MHz 时钟、时间换算和 Darwin 陷入分类。跨页写入时间基准前先查完整目标范围，避免后一页只读时写坏前一页。

把 Unicorn、原生后端、Dynarmic、解释器和基线 JIT 放到 engines/，保留各进程独立的寄存器、地址空间和代码缓存。固定版 Dynarmic 在取指时转换未覆盖的指令，不改写固件。原 XPACI 失败已通过。实测 echo 还暴露了 XPACD 丢失数据顶字节标记的问题，按数据指针语义保留该字节并补充回归。PACGA 使用确定性软件标签，未模拟硬件密钥。

新增 Phase2Offline、Phase2 套件和可选的 wsm-fwprep --phase2-cli 提取模式。保留完整安装的默认行为，在清单区分命令行子集，防止当成完整安装继续复用。验收输入、失败样本和真实输出见 [Phase 2 记录](docs/phase2.md)。官方 IPSW、运行目录和应用截图均未纳入仓库。

Windows 10 x64 完整套件通过。共用库 15 项、WSM 专项 44 项、共享路径 8 项和双宿主 10 次调用全部通过。macOS 27.3 26C62 经真实 dyld 执行 echo、pwd、ls 均返回 0，ls 的 37 项名称一致。iOS 27.3 24C69 启动未修改的 TapLamp，320×480 的蓝色 OFF 和黄色 ON 两帧通过断言。

Phase 0 执行专项 19/19 和三后端示例通过。Rust 工作区 261 项通过、17 项默认忽略，其中真实 CLI 用例已由完整套件单独启用。iNT Quick、带固件的网络组 23/23、带 IPC 桥的缓存与启动组 55/55 通过。按原预算未复现早先的子进程超时。Win32 剪贴板的窗口站检查因错误 183 跳过。两个 Windows ARM64 宿主完成交叉链接及 PE 检查，未在 ARM64 真机上执行。

## 2026-12-20T04:01:21+08:00 Phase 1 firmware preparation and isolated data

Built the root Rust CLI on the plan in `08e6b91`. It registers prepared iNT and WSM directories in place or stages a local IPSW with the existing extractors. The platform adapters check the firmware identity, follow the host's cache selection order and record each file's UUID, length and SHA-256. Repeating these checks before launch catches missing files and same-size replacements before a guest can write data. The WSM CLI and library share the default board.

Kept guest system roots separate from the default, named and temporary data volumes. Absolute paths survive a working-directory change. Windows path checks reject junctions while allowing case variants of the same workspace. Shared the iOS container layout with the installer and its two packaging paths. Each macOS volume is initialized once so reopening preserves user preferences. Only the child receives its data mapping. Distinct temporary directories prevent one cleanup from touching a concurrent session.

Added a PowerShell 7 suite, CLI tests with synthetic iOS and macOS inputs, a reusable APFS fixture for WSM and a real iOS Foundation probe. Updated the roadmap and [Phase 1 guide](docs/phase1.md) with the commands, environment mapping, cache identities and validation limits. Local firmware, toolchains and build products are excluded from Git.

On Windows 11 Pro x64 build 26300, the 13 root unit tests, both CLI scenarios, 15 WSM firmware tests and 25 iNT launcher tests passed. One upstream diagnostic requires an external IPSW and was ignored. Formatting, Clippy and relative documentation links passed. The real iOS 27.3 (24C69) sysroot had 87 cache files. An existing iNT host reopened the same application from another directory with A, B and an empty temporary domain. The guest observed EROFS for the loader. A separate temporary run printed `dyld_v1`, exited 0 and left no session data.

The incomplete iOS restore image failed authentication during UIKit extraction and produced no workspace. Complete iOS extraction, real macOS firmware and guest write protection, Windows 10 22H2 and ARM64 remain pending. The synthetic macOS check exercised WSM preparation and GuestVfs. Phase 0's separate execution baseline remains unverified.

## 2026-12-20 14:13:17 UTC+08:00 · 将本地集成分支的默认远端切换到 WSApple

原配置跟踪 wsapple/main，提交钩子固定推送到指向 iNT 的 origin。将原 origin 重命名为 int，原 wsapple 重命名为 origin，保留已有远端跟踪引用。当前 codex/wsapple-modules 在 teamCreating/WSApple 上使用同名分支，避免直接推送到 main。

本地多个工作树共用提交钩子。备份并调整该钩子，让原先跟踪 iNT 的 89 个分支继续推送到 int，集成分支推送到 origin。逐项比对了远端重命名前后的分支跟踪关系。本次配置仅作用于这份本地仓库，保留 iNT 远端既有历史。

## 2026-12-20 14:32:45 UTC+08:00 · 合入 WSM 697e412，推进 Phase 5A 的 macOS 图形登录

将 [WSM 429c994 至 697e412](https://github.com/teamCreating/wsm/compare/429c994...697e412) 的 27 个文件按 wsm/ 子目录合入，保留上游提交关系及 WSApple 的原生构建适配和测试边界。两个启动程序成套重建，iNT 的独立 IPC 桥与执行器探针继续使用原版本。主工作区的 Cargo 与 core/ 实验不纳入本次提交。

按[架构分工](ARCHITECTURE.md#macos-图形登录与阶段归属)，主目标为 Phase 5A 的锁屏输入、PAM 认证与 Aqua 会话。Phase 2 补充 FP16 SIMD 软件执行，Phase 3 增加端口权提取和接收端属性，Phase 4 补齐进程终止、审计、VFS 配置投影和桌面服务。上游登录后曾出现黑屏，后续修复尚待桌面与注销实测。图形会话存活不能作为 5A 验收依据，独立窗口与同一实例切换仍分别属于 5B 和 6。

Windows 10 x64 在独立工作树中离线构建，通过三后端示例，并用指纹匹配的 Phase 0 iNT 宿主通过 Shared 的 8 项检查。[无固件专项](wsm/README.md#phase-5-系统服务与图形登录开发中) 107 项通过，3 项按原设置跳过，包含本次新增的 18 项且全部通过。根入口 test.ps1 -Suite WSM 共 261 项通过、1 项失败、17 项忽略。唯一失败与 [Phase 0](docs/phase0/README.md) 一致，Dynarmic 在 PC 0x100040008 处执行 XPACI 返回 UndefinedInsn。没有启用真实固件登录、Vulkan 图形或交互式桌面用例。

## 2026-12-20 15:08:31 UTC+08:00 · iOS 5A 真实服务镜像启动与取证

基于 af5c16b，在 Windows 10 x64 用 Unicorn 和 24C69 arm64e 系统根启动。原先的进程表会被没有可执行文件的任务占满。另用空数据卷按路径停用 724 个缺失任务，保留未筛选组做对照，未改动固件。原始日志中 backboardd 的代理在 setgid(501) 返回 ENOSYS，notifyd 在 setexec 时因两个任务槽指向同一发送权而中断。

为受信 PID 1 启动的原版 xpcproxy 增加受限的 mobile 和 _logd 降权。验证补充组，私有桥与父进程同步身份，排队消息保留发送时快照。复用同一任务发送权时分别计数两个槽。新增独立采证脚本和负例，关联 launchd 生成记录、镜像身份、审计版本和 dyld 注册，避免把代理当成目标服务。

本地 build/phase5a-groups-150343/phase5a.json 与 workers 日志记录了 SpringBoard PID 13 第 2、31 行，backboardd PID 12 第 560、589 行，notifyd PID 15 第 358、387 行和 logd PID 14 第 635、664 行。SpringBoard 收到了通知中心的答复。backboardd 在注册 logd 时遇到 0x10000004，logd_helper 访问未映射内存，launchd 随后断言退出，宿主返回 125。仅双镜像进入成立，首帧、输入和应用切换均未通过。

私有桥 16 项测试、采证 7 项单测、端口双引用与 Hybrid 回归、SystemBoot 既有 5 组、Quick 3 组及 Shared 均通过。固件和原始运行日志仅留在本机。构建及采证方法见 iNT/docs/TESTING.md。

## 2026-12-20 15:14:17 UTC+08:00 · iOS 5A 服务活动跟踪和 logd_helper

7ed5318 的未筛选 24C69 固件回放保留全部 launchd 任务，进程预算 64，时间 200000 ms。build/phase5a-alljobs-150701/phase5a.json 确认 SpringBoard PID 14 和 backboardd PID 45 的镜像和 dyld，宿主最终 125。logd_helper 在初始化时请求跟踪标志 7，旧宿主返回 ENOTSUP，libxpc 在初始化失败的日志路径中读取地址 0x1c。

对照 [XNU 活动跟踪校验](https://github.com/apple-oss-distributions/xnu/blob/main/bsd/kern/kern_memorystatus.c) 分开处理请求位和公开状态位，保留延迟策略，拒绝缺少前置位及同时选中两种延迟的组合。GET 读到 3，置脏后读到 7，父进程查询和 Jetsam 列表都可见空闲退出资格。保留原有不启用空闲退出的子进程对照。仅模拟标志和查询，未实现内存压力下的实际回收。

单独编译本次活动跟踪修复及 bootipc 后，SystemBoot 6 组均通过。build/phase5a-dirty-151219/workers/16.stderr.log 中真实 logd_helper 已接受请求并处理 IPC。logd 的下一处故障是 /private/var/db/diagnostics/logd.0.log 打开失败和 0x10001ee38 断点。仍未验证图形会话。

## 2026-12-20 15:17:05 UTC+08:00 · iOS 5A 共享 Mach 发送等待

真实 backboardd 通过 0x2d50 注册 logd 时没有要求发送超时。原桥用零时限探测队列，队满返回 0x10000004，导致 libdispatch 断言。现在仅在 System Mode 的普通共享发送中挂起当前客体线程，保留消息快照与待转移权利，在调度器中轮询重试。接收阶段只在发送成功后启动。保留显式超时和本地发送语义，带来源释放的 OOL 和 send-once 暂不挂起，防止重试误释放已重映射的页。待发上限按进程为 64 条、16 MiB 外置数据、64 个映射和 256 个临时端口。

SystemBoot、Quick、Shared 及端口、Hybrid 测试通过。单槽队列回归验证改写原缓冲区后的 OOL 快照、组合收发、接收权一次转移和目标消失，另重复 8 次通过。build/phase5a-shared-151345/workers/12.stderr.log 已将原断言位置转为发送等待，宿主仍在预算结束时退出 125。

更正上一条的故障因果。新建日志目录后 logd.0.log 成功写入，仍在同一位置中断。日志给出 Connection interrupted，worker 16 第 814 行显示真实 logd_helper 对 3240 号 MIG 请求返回 match=0，跨任务传递中还需保留服务端口与连接的身份关联。

## 2026-12-20 15:22:07 UTC+08:00 · iOS 5A 跨进程服务端口校验

由受信 launchd 在导出服务端口前声明属性，客户端在持有服务发送权时为连接记录底层端口对象。MIG 3240 在服务进程根据两个实际接收权检查关联，端口名复用和仅有相同握手 ID 都不能通过。加入 24C69 补充路径清单，采证器可选建立日志目录并记录桥摘要。固件清单仅代表本次实际补入的资源。

将已提取的 870 个文件加入独立系统根，在新数据卷禁用 714 个缺失任务。build/phase5a-bind-151912/workers/19.stderr.log 第 1041 行首次得到 match=1，1047 行收到来自 logd PID 16 的实际请求。1048 行 csops_audittoken 因两者同为 PID 1 子进程而返回 ESRCH。仍不能判定 logd、主屏或输入就绪。usermanagerd 另报缺少 persona 数据。

私有桥 19 项单测、C++ 端口和 Hybrid 测试、SystemBoot 6 组、Quick 3 组与 Shared 通过。新增负例验证普通端口和不匹配的服务不能通过相同握手。

## 2026-12-20 15:27:13 UTC+08:00 · iOS 5A 系统服务间签名查询

真实 logd_helper 要核对 logd 发来的审计令牌。将受信启动来源沿 worker 和受限 setexec 传递，只为签名通过的系统服务发布私有快照。WSM 在接收成功后记录同一父任务下的对端身份，宿主仅在消息交付给客体后接受完全相符的令牌。双方 exec、退出、过期版本和未交付的消息均不能取得旧数据。继续由原 csops_audittoken 路径检查平台签名并复制真实权限数据。

私有桥 21 项测试通过，C++ 代码签名测试通过，涵盖不可信镜像、代理、错版本和截断快照。build/phase5a-peer-152431/workers/19.stderr.log 第 1051 行验证 logd PID 16 版本 23 并取得 1013 字节 DER，连接阶段已通过。worker 16 第 1963 行只读打开 timesync 目录收到 EISDIR，logd 显式退出 1。预研结果仍不代表主屏可用。

## 2026-12-20 15:29:31 UTC+08:00 · iOS 5A 只读打开目录

logd 先用 O_DIRECTORY 成功打开 timesync，随后对同一路径执行普通只读 openat 得到 EISDIR。改为让现有只读对象由已核验的最终句柄决定类型，保留写入、创建、显式目录和重解析点检查。boot.c 回归检查 openat 以目录为基准打开 launchd，以及直接读取目录收到 EISDIR。

SystemBoot 6 组、Quick、Shared、端口和 Hybrid 回归全部通过。24C69 扩充根的 build/phase5a-dir-152751/workers/16.stderr.log 已创建 0000000000000002.timesync，紧随其后 kern.bootsessionuuid 查询返回 ENOENT 并在 libsystem_trace.dylib+0x109f4 中断。

## 2026-12-20 15:35:16 UTC+08:00 · iOS 5A 启动会话、真实图形服务查询与等待方唤醒

把每次启动的 UUID 和盐保存在父子进程共享的宿主状态中。kern.bootsessionuuid 为只读值，exec 与 worker 使用同一会话生成可执行文件启动哈希。--boot 携带显示参数时仍让 launchd 分发 backboard.display.services 和 CARenderServer 查询。同步请求无人应答时，WSM 私有桥根据被放弃的 send-once 权利投递一次 MACH_NOTIFY_SEND_ONCE，补上 Mach 释放入口。

私有桥 25 项通过，新增 4 项重复五轮通过。C++ 端口、签名、SystemBoot 六组、Quick、Shared 和 24C69 上的 frontboard、render_displays、display 三项回归通过，后三项只验证单应用模式。build/phase5a-uuid-153145 中真实 logd 首次不再中断于 bootsessionuuid，开始打开 /dev/oslog，因 EROFS 中断。runningboardd 查询 lsd.mapdb，SpringBoard 查询两个偏好服务后因日志连接失效而中断。两项目标镜像均经验证，175 秒结束码 125，未见主屏首帧。

## 2026-12-20 15:39:29 UTC+08:00 · iOS 5A 让 logd 建立共享日志通道

系统模式的 /dev 由已实现的设备组成，查询不存在的节点返回 ENOENT，拒绝在其中创建文件。这样真实 logd 能使用自身的无内核日志设备分支。按 [XNU 的 mmap 检查](https://github.com/apple-oss-distributions/xnu/blob/main/bsd/kern/kern_mman.c) 支持 timesync 使用的私有只读 MAP_RESILIENT_CODESIGN 数据快照，保留普通 EOF 和签名校验，禁止写入、执行和提权。fchmodat 沿用已有目录相对解析，仅接受当前权限与请求相符的操作。

SystemBoot、Quick、Shared 及三项显示回归通过。build/phase5a-dev-153826/workers/16.stderr.log 第 1742–1748 行四次设置 0755 成功，第 2074 行 /dev/oslog 返回 ENOENT，第 2237–2238 行 logd 接收并映射真实 256 KiB 日志缓冲区，第 2545 行起回复 0x2db7。接收侧仍拒绝描述符，PID 1 在 libdispatch.dylib+0x3cefc 中断，退出码 125。

## 2026-12-20 15:44:57 UTC+08:00 · iOS 5A 通过日志回复与 LaunchServices 启动

Mach 本地和跨 worker 通路统一把空端口与死名转换为接收端权利类型，不导入额外权利。仿照 [XNU 的 workloop 更新](https://github.com/apple-oss-distributions/xnu/blob/main/bsd/kern/kern_event.c) 先检查同步 IPC 的队列值，过期可按标志忽略。宿主没有 Mach 优先级继承链，遵循 [ipc_pset.c 的无链分支](https://github.com/apple-oss-distributions/xnu/blob/main/osfmk/ipc/ipc_pset.c) 返回 ENOENT，不创建工作线程或删除已有等待。对 Jetsam 两个正值的限额采用现有 memorystatus 活动态选择，保留已有用量，在下次收费时应用切换。

验收用 build/phase5a-sync-154320。workers/15.stderr.log 第 1025 行和 13.stderr.log 第 1740 行中 SpringBoard 与 backboardd 收到 logd 的 0x2db7 并恢复。两者继续查询 RunningBoard。PID 22 lsd 带 16/12 MiB 限额成功替换 xpcproxy，但访问 containermanagerd 后在 libsystem_c.dylib+0x79a54 终止。未确认 UI 服务就绪。C++ 端口及 Hybrid、独立 native_memory 单双限额探针、Runtime.test_workqueue、SystemBoot、Quick、Shared 与三个固件显示回归通过。

## 2026-12-20T15:50:50+08:00 Build the native WSM host for Phase 1

The imported WSM checkout expects a local Dynarmic source tree. The current x86sim branch includes Linux-only memory APIs, so the Windows build now shares the archive checksums and Win64 adaptations already used by the iNT experiment. Run `./tools/prepare-wsm.ps1` once to stage only those dependencies into the ignored WSM vendor directory. The build uses Ninja from the developer shell when available. The C++ bridge keeps interpreter threshold support for newer versions and rejects a nonzero threshold when the pinned version only offers a JIT.

Verified a fresh vendor install against the complete iNT source preparation, including recursive file comparison. The two Dynarmic trees matched. Built WSM release binaries with MSVC x64, CMake 4.3.1 and Rust 1.100.1. The demo, all three loader tests and seven of eight VM tests passed. The remaining test stopped at XPACI with UndefinedInsn at 0x100040008. Phase 1 can check guest file operations with a static Mach-O. Dynamic startup and the full Phase 0 baseline remain separate.

## 2026-12-20 15:52:21 UTC+08:00 · iOS 5A 让原版 usermanagerd 初始化隔离数据卷

对照 build/phase5a-root-154539，仅准备 root 和 mobile 的目录不能修复缺失的 persona 清单。新增 --prepare-user-dirs，在每次新建的诊断卷中仅创建空家目录和 keybags 目录，不导入任何真实设备数据。--prepare-log-dirs 补充 logs，证据收集覆盖用户管理、容器管理及 LaunchServices。参考 [Apple 的保护类说明](https://support.apple.com/en-by/guide/security/secb010e978a/web) 和 [XNU 的文件系统接口](https://github.com/apple-oss-distributions/xnu/blob/main/bsd/vfs/vfs_syscalls.c)，仅支持 Class D、无原始访问选项、0644、写入创建的系统数据文件。虚拟卷沿用宿主存储，未实现 iOS 硬件加密或锁屏保护。交换文件名时先检查目标是否存在，缺失返回 ENOENT，已有两个不同文件仍不支持原子交换。

build/phase5a-swap-155100 中，PID 6 在第 929、1547 行自行把新会话和 persona 清单重命名成功，第 1650 行的再次交换仍返回 ENOTSUP。PID 18 读到 persona.kb 并越过此前的 abort。SpringBoard 与 backboardd 均进入 RunningBoard 交互，lsd 仍未取得 primary-persona 容器。测试覆盖错误类别、非零 dpflags、系统卷、重复创建及缺失交换目标。目录变更、证据 7 项、SystemBoot、Quick、Shared、三个固件显示回归全部通过。

## 2026-12-20 15:58:46 UTC+08:00 · iOS 5A 共享缓冲区重注册与不筛选作业的启动对照

服务断开后，调用方可能释放原先的内存入口，再次传递同一组实时页面。改为保留 WSM 出站映射的任务、长度和起点信息，重新捕获时核对所有页面的所有权、地址连续性和可清理对象，禁止借用外来映射或截取半段发送。双页回归在入口释放后两次注册并映射，校验两份别名都能看到最后一次写入，前后两半单独传递均返回 MACH_SEND_INVALID_MEMORY。

SystemBoot 含原版早期检查点共 7 组通过，详见 iNT/build/test-results/8bb5f923-ba00-4850-8926-4e63ac7ea8d4/results.json。原版早期检查点仍在预算内停止，仅判定早期事件。Quick、Shared、三项显示回归通过。build/phase5a-all-reader-155323 未设置 --disable-missing-jobs，只准备空日志和用户目录。225 秒、64 进程、网络关闭，宿主 SHA-256 c42f5961b37a37732589f0154777b3a394a35272cd4acf61785aeef302254137，桥 1ae0058fac7571043751fb700a9a0246e65d40a62ac9d7f889752527a52960a8。PID 15 的 SpringBoard 和 PID 47 的 backboardd 均通过镜像校验，分别查询 RunningBoard 62 次。启动早期出现 19 次进程表已满，lsd 尝试 16 次。最后等待超过预算，退出 125，尚未取得主屏帧或触摸结果。

只在忽略的构建目录中额外编译了诊断副本，限定解析容器管理回复的错误字段。build/phase5a-xcode-155732/workers/23.stderr.log 第 1918 行的 ReplyErrorExtended 给出 ErrorType 149，ErrorCategory 和 ErrorPOSIXErrno 均为 0。签名查询针对已构造的错误回复，空审计令牌是后续诊断，不作为放宽检查的理由。

## 2026-12-20 16:07:22 UTC+08:00 · iOS 5A 容器配置与 ARM64 认证加载指令

将四个容器框架目录加入补充清单。从 24C69 原 IPSW 提取 31 个文件，与原 1750 个文件组成 build/phase5a-mcm-24C69。修改 TESTING.md，列出空数据目录、未筛选启动命令和容器故障判读。build/phase5a-mcm-160030 的容器服务读到 User.plist 后在 ICU 的 C++ 类型检查中中断，PC 0x2cf405ad8。对照 [A64 LDRAA/LDRAB](https://www.scs.stanford.edu/~zyedidia/arm64/ldra.html) 和 [QEMU 的 trans_LDRA](https://github.com/qemu/qemu/blob/master/target/arm/tcg/translate-a64.c)，为固定版本 Unicorn 修正指令的寄存器操作数，保持两把数据密钥各自的既有认证路径和异常行为。补丁随构建签名更新，仅施加在临时构建索引。

同一份 cache.c 探针经 ld64 链接，旧宿主复现 UC_ERR_READ_UNMAPPED，新宿主通过正负偏移和基址回写检查。Cache 14 项、SystemBoot、Quick、Shared 和三个固件显示回归通过。build/phase5a-isa-160406 使用 3ec88b1a40cc0496d8f5a4154dac0316456825dde01a4c1629ea6b9147077c46，PID 14 已到 /private/var/mobile/Containers 初始化并退出 0，主屏仍未就绪，结束码 125。另用构建目录内的诊断副本定位到 build/phase5a-cmcode-160602/workers/23.stderr.log 第 5613 行，容器服务的错误从 149 变成 91。

## 2026-12-20T16:14:39+08:00 Verify both real Phase 1 restore images

Downloaded the full iPhone14,7 24C69 and UniversalMac 26C62 restore images from Apple and matched their catalog SHA-256 and SHA-1 digests. Prepared separate iOS and macOS 27.3 workspaces for d27ap and j313ap. Checked BuildManifest and the extracted system versions. All 87 iOS and 82 macOS cache files matched the saved inventories before and after testing. Removing a cache member or changing one byte in disposable copies stopped both launchers before session allocation and identified the file.

Added an opt-in static ARM64 Mach-O probe and Rust integration test to the PowerShell Phase 1 suite. The probe runs inside WSM to check the mapped cache and guest filesystem without requiring the Phase 2 dynamic loader. Disposable workspaces keep the original volumes clean. Both platforms wrote A, B and C in default, isolated and temporary sessions, then reopened from another working directory with A, B and no temporary marker. Both guests received EROFS when opening the loader for writing. Its hash remained unchanged on each platform.

The combined suite passed on Windows 11 Pro x64 build 26300 with PowerShell 7.7, Rust 1.100.1 MSVC and Python 3.14. It covered 13 unit tests, two CLI scenarios, 15 WSM preparation tests, 25 iNT launcher tests, the iOS Foundation and sysroot probes and six WSM guest launches. The separate TapLamp test passed using the existing IPA and UIKit bridge. WSM verified 542,284 filesystem entries, 355 registry nodes and 18,577 trust cache entries with zero instruction patches. A separate rootfs metadata and length check found zero errors.

Recorded commands, hashes, volume mappings and remaining limits in [Phase 1](docs/phase1.md). Firmware and generated files stay local. The separate Dynarmic XPACI failure remains open. Dynamic macOS startup, the full Phase 0 baseline, Windows 10 22H2 and Windows on ARM64 remain unverified.

## 2026-12-20 16:14:58 UTC+08:00 · Phase 5A iOS · 允许 RunningBoard 查询已交付消息的对端身份

原版 runningboardd 会对自己的受限 task name 查询 TASK_AUDIT_TOKEN，然后核验发起请求的服务。复用现有 WSM 交付记录、映像校验和实时版本检查，仅向有已验证映像的 PID 1 直属 root 服务提供已观察到的在世对端的名字。名字上只实现审计身份与 PID 查询，最后一个发送权释放后回收，拒绝任务控制和其他信息。补上同一准入条件下的 mach-task-name 自查。

trust_ports 三组及 Runtime 的 test_task_dyld_info、test_workqueue 通过。build/phase5a-taskname-161005 中原版 runningboardd 成功核验 PID 13、15，SpringBoard 首次向 com.apple.backboard.display.services 请求显示信息。backboardd 注册 HID 通知失败后连续退出，launchd 随后走关机路径，宿主退出 125。尚无首帧或输入证据。

## 2026-12-20 16:17:37 UTC+08:00 · Phase 5A iOS · 同一次系统启动内共享数据卷文件属主

为原版容器服务实现数据卷 fchown。用卷序列号、128 位文件 ID 与创建时间定位文件，在每次启动的共享内存中存放最多 1024 项，重命名保留，重启清空。仅客体 root 可创建记录，非 root 仅能在已有属主和组权限内更新。stat、getattrlist、access 及重复 chmod 使用同一视图。未登记对象延续原有身份，宿主 ACL 和系统卷不变。

test_boot_system_data、test_boot_identity、test_boot_drops_spawn_credentials、SystemBoot、Quick、Shared、固件显示三项、Cache 14 项和 Runtime 两项通过。build/phase5a-owner-161631 中 PID 14 的 16 次 fchown 成功，随后 exit(0)，按需又启动 PID 23。backboardd 仍中止，未完成主屏验收。

## 2026-12-20T16:20:49+08:00 Enable automatic pushes in the local WSApple checkout

Pushed the two Phase 1 verification commits to origin/codex/phase1. Installed a local `post-commit` hook under `.git/hooks` so a successful commit pushes the current branch to the same name on origin. The hook sets the upstream on first push, skips detached HEAD and branches tracking other destinations, and reports push failures without forcing an update. The hook belongs to this clone and does not change settings for other checkouts.

## 2026-12-20 16:23:44 UTC+08:00 · Phase 5A iOS · IOKit 二进制匹配与通知迭代器

为 io_main 增加 2881、2883、2884 的字典、引用数组和唤醒端口校验。解析小端 0xd3 嵌套属性和已完成对象的引用，限制深度和总量。仅返回注册表中能实际匹配的服务，空 HID 集合返回有效的空迭代器。注册持有 MAKE_SEND，最后一次释放或丢弃排队回复都归还引用。覆盖畸形长度、错误类型、非接收权、迭代和 no-senders。

trust_ports 三组通过。build/phase5a-iter-161954 中 PID 13 的 244 与 204 字节注册均成功（3198、3354 行），未再触发 Cancel failed。后续向同进程 IOHID 服务发送 MIG 70000 的描述符被拒，主线程等待 ulock。SpringBoard 等待真实显示回复，探针预算到期，退出 125。

## 2026-12-20 16:23:54 UTC+08:00 · Phase 5A iOS · 支持隔离数据卷查询和确认已有的 Class D

容器管理服务在 fchown 成功后对刚打开的目录发起 fcntl(64, 4)，此前会收到 EINVAL。将 F_GETPROTECTIONCLASS 与 F_SETPROTECTIONCLASS 限定为与既有 open_dprotected_np 一致的隔离卷 Class D 模型。只支持查询和重复确认，拒绝更改类别、越界参数、系统卷和非文件对象，不提供硬件文件加密。

已重建 AArch64 boot 客体与 Windows x64 宿主，test_boot_system_data、test_boot_identity、test_boot_drops_spawn_credentials 通过。

## 2026-12-20 16:27:02 UTC+08:00 · Phase 5A iOS · 保持进程内 HID 消息中的受限任务名称

原版 backboardd 对本进程已接收的 HID 端口发起 70000，首描述符为自己受限 task name 的 COPY_SEND。现在同进程 transfer 预检、排队、取回和丢弃均独立跟踪该权利。显式排除控制端口及 MAKE_SEND，未扩展跨进程能力。增加排队持有、无可见引用、最后释放和销毁未读队列的测试。

trust_ports 三组通过。build/phase5a-hidopen-162542 的 PID 13 在第 3601 行成功发送，第 3644 行真实处理程序返回 70100，3648 行主线程恢复，随后成功向新连接发送 70003。这仅证实 HID 连接打开。另一次诊断 build/phase5a-waitstack-162413 的调用栈将后续主线程等待定位到 AttentionAwareness 经 WirelessPerception 发起的 dispatch group。

## 2026-12-20 16:35:20 UTC+08:00 · Phase 5A iOS · 补齐无线感知服务并记录目标进程的消息证据

对照 build/phase5a-hidopen-162542，加入同版本 wirelessperceptiond 及两个框架的目录顶层文件。build/phase5a-wireless-162702 中 PID 25 收到 PID 13 实际请求，PID 13 第 3823 行收到回复、3832 行唤醒此前停住的 dispatch group，随后进入窗口服务器创建流程。BaseBoard 在系统容器路径返回空值后抛出异常。PID 28 在调用方身份查询时遇到未实现的 persona(10)，与 lsd 的错误序列相同。

证据收集器关联 wirelessperceptiond 受信映像，按已核验的目标 PID 和 dyld 注册边界记录 2884、70000、70100、显示 0x5b9175 及异常栈的原始位置。九项离线测试通过。回放该轮日志能够定位 PID 13 的两次 HID 回复和 PID 15 的显示等待，仍未证明首帧、输入或应用切换。

## 2026-12-20 16:41:37 UTC+08:00 · Phase 5A iOS · 注册并传递原版用户管理服务创建的启动身份

按 [XNU persona 数据结构](https://github.com/apple-oss-distributions/xnu/blob/main/bsd/sys/persona.h) 与 [系统调用](https://github.com/apple-oss-distributions/xnu/blob/main/bsd/kern/sys_persona.c) 建立每次启动最多 64 个记录的共享表。支持受信且具授权的服务注册 V2、按类型枚举、查询及已观测在世对端的启动身份。24C69 的 op10 要求完整匹配已交付的审计令牌。验证 launchd 的第 3 号扩展、目标平台身份及显式凭据，若同时携带 POSIX 凭据则要求 UID/GID 一致。代理替换映像时保留绑定。只为通过审核的 csops_audittoken 提供已验证映像的 [固定 20 字节 CDHash](https://github.com/apple-oss-distributions/xnu/blob/main/bsd/kern/kern_proc.c)，未实现动态销毁或任意切换 persona。

build/phase5a-persona-163540 中原版 usermanagerd 创建 99、199、1000、100、200，launchd 选中 200。首次因 SpringBoard 同传两个扩展被拒，调整后 build/phase5a-dual-163826 的 PID 15 与 13 均成功进入目标。系统容器服务 PID 28 通过 persona 与签名查询后已创建 Staging 目录，写入 0600 默认类别文件仍返回 ENOTSUP，backboardd 的 BaseBoard 路径查询随后失败。未进入主屏。

新增合成父子进程覆盖权限、重复注册、凭据冲突、受信映像、错误版本和摘要长度及内容。原生 codesign、5 项定向 SystemRoot、SystemBoot、Quick、Shared、3 项固件显示、Cache 14 项和 Runtime 两项均通过。

## 2026-12-20 16:45:50 UTC+08:00 · Phase 5A iOS · 为系统容器元数据保留客体私有读写权限

原版系统容器服务以 open_dprotected_np(0x701, 默认类别, 0, 0600) 写 Staging 下的元数据。仅在已有隔离数据卷上将默认类别解析为合成 Class D。通过 NtCreateFile 返回状态区分实际创建和重开，以文件 ID 记录 0600 和属主，在截断旧文件前检查访问资格。身份随代理降权更新，目录重命名不改变文件归属。这些元数据只在本次启动共享，不提供宿主 ACL 或持久加密。

测试包含跨进程拒绝读取、打开截断和重新创建，验证原内容保留，父进程重开不重置权限。文件变更测试、5 项启动凭据测试、SystemBoot、Quick、Shared、固件显示三项、Cache 14 项、Runtime 两项均通过。build/phase5a-private-164311 中 PID 29 首次创建系统容器，PID 13 通过 BaseBoard 缓存路径查询后访问设备树并查找 CARenderServer，随后在 SystemWake+0x77ac 因未建立系统电源连接中止。lsd 用户容器尚未可用。

## 2026-12-20 16:52:26 UTC+08:00 · 让系统电源连接持有真实的通知权利

- 24C69 的 SystemWake 在注册睡眠通知时因没有 IOPMrootDomain 连接中止。按 IOKit 的路径、连接和通知对象分别处理 2809、2862、2869。校验自任务、连接类型、字符串及引用计数，关闭、丢弃未送达回复、释放最后引用时清理资源。本次会话保持唤醒，不向宿主发电源命令，也不伪造睡眠。
- trust_ports 三组测试通过，覆盖非法请求、重复关闭及最后一个引用释放触发 no-senders。build/phase5a-power-164736 中 backboardd PID 13 成功打开连接、注册通知，继续到 BackBoardHIDEventFoundation 读取配置时中止。SpringBoard 仍未拿到显示服务回复。

## 2026-12-20 16:53:41 UTC+08:00 · 从原版 BackBoard 配置走到真实的主屏信息往返

- 加入 System/Library/BackBoard 提取路径。24C69 在这里提供一个 EventProcessorConfiguration.plist，原始文件只留在本机的隔离固件目录。没有可选 override 仍由原框架正常回退。
- 在 build/phase5a-hid-165155 的 48 进程诊断中，PID 13 第 22031 行成功打开配置，第 26685–26686 行收取 PID 15 的 0x5b9175 并发送 60 字节 0x5b91d9。PID 15 第 3325 行发出请求，第 6593 行从 PID 13 版本 23 收到回复。随后分别在 AMFI 匹配断言和 FrontBoardServices 停止，不能算主屏、首帧或输入通过。
- 单独记录回复发出、线程恢复时的投递与审计来源。离线 10 项测试通过，重新解析两份工人日志与上述行号相符。

## 2026-12-20 16:59:13 UTC+08:00 · 让原生 IOMobileFramebuffer 能枚举内屏并读取像素尺寸

- 在已经启用系统 IOKit 且显示尺寸可用时，提供单内屏的 IODeviceTree:/arm-io 子节点和 IOMobileFramebuffer 匹配、连接。disp0 的 name、compatible、device_type 取自本地 D27AP 设备树。只接受可满足的 class-only 查询，未支持的选择器返回 Unsupported。真实 backboardd 与 CARenderServer 仍由启动服务管理。
- 按 [XNU device.defs](https://raw.githubusercontent.com/apple-oss-distributions/xnu/main/osfmk/device/device.defs) 处理对齐、计数以及缓冲区不足时的 OOL 属性，沿用 [IOReturn.h](https://raw.githubusercontent.com/apple-oss-distributions/xnu/main/iokit/IOKit/IOReturn.h) 的错误码。尺寸由显示配置换算到像素，不产生帧或输入。
- trust_ports 三组通过，覆盖无屏、枚举耗尽、直接及 OOL 复制、越界、未知属性、打开及关闭连接，393×852 @3x 得 1179×2556。build/phase5a-panel-165629 中 PID 13 第 24244、24246–24247、29184、29543 行依次枚举、读取并匹配、打开，2865 selector 8 实际返回 0。此轮 115 秒超时，未见显示服务完成回复。

## 2026-12-20 17:02:33 UTC+08:00 · 在隔离启动数据卷内原子交换同目录文件

- 原生 usermanagerd 在目标文件已经存在时使用 renameatx_np(RENAME_SWAP)。只在共享启动数据卷的同一 NTFS 目录中处理单链接常规文件，用同一个 TxF 事务执行三次不覆盖改名，确认两个句柄已加入未提交的事务，并在提交前恢复和校验创建时间。这样 ID 与创建时间组成的访问控制键不会随文件名迁移。保留线程已有事务、路径与 ownerOnly 限制，不支持事务时拒绝交换。
- 仅允许一个可临时释放的独占写描述，持有原文件的属性句柄恢复写入位置。多写者、重复描述、受保护及使用过 OFD 锁的写描述保持拒绝。若事务提交后外部共享冲突使恢复失败，保留属性句柄、禁止读写并返回 EIO，不能撤销已提交的交换。
- 独立合成 NTFS 用例验证交换、回滚、创建时间、错误分支与跨 UID 拒绝。更新 ARM64 客体夹具验证位置、路径、内容和反向交换，允许不支持事务的平台保持原名。mutations 和四项 SystemRoot 测试通过。真实用户态能否继续加载 persona 还需检查。

## 2026-12-20 17:06:54 UTC+08:00 · 按验证过的镜像和完整审计令牌处理 XPC 权限存在性要求

- build/phase5a-lwcr-headless-170059 中 libxpc 构造 [entitlement exists](https://developer.apple.com/documentation/xpc/xpc_peer_requirement_create_entitlement_exists?language=objc) 要求时，未实现的 AMFI 0x66 让布尔结果与清零的结果码矛盾。仅支持已确认的 CE DER v1 单一查询，要求完全消费结构。本进程校验完整 token，对端只用已投递且仍有效的版本化镜像。只认签名验证已通过的 DER 槽内唯一、规范的真布尔授权。缺失返回不匹配，未支持的值、约束及未知身份返回无效，不能授予权限。
- 代码签名测试通过，包括截断、错误命令、版本、额外键、重复授权及拒绝假布尔值。build/phase5a-peer-170540 未传显示配置作为对照，PID 13 第 21705 行返回 supported=1 result=1，未再次出现 matched 断言，PID 15 仍因显示列表为空停止。第 6 号进程第 1965 行的文件交换也成功。

## 2026-12-20 17:13:14 UTC+08:00 · 让 QuartzCore 通过 IOCoreSurfaceRoot 取得缓冲区限制

- build/phase5a-keys-170722 第 89994 行确认 2881 按 IONameMatch 查找 IOCoreSurfaceRoot。新增名称匹配并与 IOProviderClass 分开，仅在已配置的启动显示中接受这一组单键查询。类型 0 连接的 2865 selector 13 按现有 WSM 虚拟设备上限返回 40 字节，包括 64 字节对齐、行长上限 262144、宽高各 16384 和 ABI 版本 1。尚未提供表面分配、锁定或扫描输出。
- trust_ports 三组通过，覆盖错误名称、连接类型分流、短输出缓冲、版本字段及关闭。build/phase5a-surface-170907 中 backboardd PID 13 第 88639 行 selector 13 成功，88678 行原生 QuartzCore 发出 0x9db9。SpringBoard PID 15 第 15030 和 15048 行先收到主屏回复再收到 543 字节的显示列表，已越过空列表断言。PID 15、41、46 后续均自行 exit(0)，不能当作成功的用户会话。

## 2026-12-20 17:21:00 UTC+08:00 · 为客体的私有单平面 IOSurface 提供实际像素页和状态页

- 在进程内实现 IOSurface 创建和按已持有 ID 查找。只接受明确指定 BGRA 且布局可校验的独立单平面，检查引用、行幅、偏移、容量、越界与未知属性。拒绝父表面、外部地址、全局公开和未实现的跨进程操作。每任务上限 256 项、包含状态和页对齐的 256 MiB，分配与映射引用分开记账。
- 通过已有共享映射接口导入独立像素区与状态区，0x120 字节回包只含客体地址。MIG 回复送达前引用不可用，接收端销毁、丢弃、关闭或映射中途失败均清理，取消映射时核对所有权和原地址偏移，避免删除复用后的页。补齐进程内 use count、锁、seed、解锁和释放操作。
- 通过 x64 宿主编译、独立布局及生命周期测试与 trust_ports 三组。新增用例实测 17×3、128 字节行幅，覆盖读写、查找和保持引用、错误指针、配额、未送达及关闭时旧回复失效。尚无原版服务提交可扫描帧的证据。

## 2026-12-20 17:23:12 UTC+08:00 · 把匿名 XPC 连接的第一次接收权移交绑定到真实服务

- build/phase5a-exit-171407 的 15 号进程退出栈回到 DataMigrationCheckIn 的 XPC 错误回调；build/phase5a-conn-171836 第 3158–3159 行确认 libxpc 使用 MPO_ANONYMOUS_SERVICE。参照 [XNU mach_port.c](https://raw.githubusercontent.com/apple-oss-distributions/xnu/main/osfmk/ipc/mach_port.c) 区分匿名和具名构造，不把 -2 当成服务名。
- 兼容实现只在一对原始、同上下文、受保护的匿名端点首次 wINt 移交时尝试绑定可移动的接收端。WSM 仍验证实际目标发送权和 PID 1 声明的服务对象，失败不获得连接身份，不能借消息 ID 通过 3240。原有具名端口检查不变。
- trust_ports 三组及真实 WSM 连接测试通过。覆盖两种回调发送方式、普通端口、可移动回调、上下文不一致、错误 ID、非服务目标、错误服务和转交后再绑定。build/phase5a-handoff-172209 中 PID 15 向 3b03 移交，PID 13 第 3712 行对 2e03 取到 match=1、kr=0。

## 2026-12-20 17:27:39 UTC+08:00 · 区分内屏开关状态与帧交换完成

- 通过 build/phase5a-exit-171407 记录的真实参数确认 #6(0, 0x80000003, 0) 为查询开屏完成；此前一轮反复等待。单内屏用 #18 表示主屏，#25 表示已连接，#12 接受开关状态，#6 的零 token 模式 3/4 只在电源状态一致时完成，否则返回 Busy。非零交换 token 不走这条路径，未向宿主发电源命令。
- trust_ports 三组通过，包括面板关机时仍连接、反向等待、无效请求及拒绝用电源状态满足交换。build/phase5a-on-check-172607 的 13 号进程第 5828、11534、11542、11561 行实际调用 #18、25、12、6 均成功。该次诊断另加载了本机原始 mobileactivationd 供后续排查。

## 2026-12-20 17:33:03 UTC+08:00 · 补全同一进程内匿名服务连接的交接

复用跨任务交接的严格消息检查，确认监听端及两个匿名权利属于本任务后才将本地接收端绑定到新建的 WSM 连接。失败时撤销临时引用。加入同时持有两端的自连接与无效消息用例。trust_ports 三组均通过。24C69 隔离启动 phase5a-local-172912 中 SpringBoard 的两次 3240 都成功，本地 listener=3603 的连接记录 bound=1，后续仍在等待 mobileactivationd。

## 2026-12-20 17:36:20 UTC+08:00 · 提取并跟踪 SpringBoard 所依赖的服务映像

把 mobileactivationd 和 MobileActivation.framework 加入 Phase 5A 固件路径。采集器按 launchd 真实标签单独核对 com.apple.mobileactivationd 与 com.apple.mobile.installd 的代理、目标路径、平台位和 dyld 登记。10 项离线测试通过。重读 phase5a-local-172912，9 次 mobileactivationd 启动都切换到目标映像，15 次 installd 启动都停在代理阶段。映像通过并不证明服务已响应。

## 2026-12-20 17:36:53 UTC+08:00 · 为隔离数据卷实现备份属性的读写和删除

客体 getxattr、setxattr、removexattr 通过现有路径解析固定对象，用启动树共享的文件 ID、卷号和创建时间保存两个备份元数据键。每个值上限 64 字节，限定 root 或登记过的所有者，拒绝只读卷变更、未知键和不支持的选项。属性只在本次启动内有效，不写宿主扩展属性。ARM64 boot_volumes 验证原始 22 字节值、别名、重命名、短缓冲、冲突标记、删除和只读保护。重新编译宿主和客体后，SystemRoot 的数据卷、身份、persona、降权 4 项均通过。

## 2026-12-20 17:40:08 UTC+08:00 · 支持本任务查询 Mach 端口引用数

backboardd 加载的 libEDR 循环查询服务端口的 DEAD_NAME 引用数，旧实现对 MIG 3207 一律报告未知方法。现按当前任务权利表返回发送、接收、一次性发送、端口集及死名称的用户引用数，区分有效名称上没有该权利与无效名称。排队的消息和其它任务的持有数不计入。独立构建 trust_ports 的默认、service-bootstrap、hybrid-notify 三组通过，覆盖转移前后、错误长度、跨任务拒绝和特殊名称。

## 2026-12-20 17:43:06 UTC+08:00 · 限制并验证 installd 服务代理的降权和目标

24C69 的系统作业由原版 xpcproxy 切换到 _installd。同步扩展 C++ 和 Phase 3 会话层的单次降权，只允许主组与 UID 33、可选附属组 299。切换映像还需 PID 1 父进程、系统服务启动、代理与目标路径、两端标识符、平台签名及原有固件启动策略同时通过。C++ 签名测试、4 项 SystemRoot、Rust Release 26 项通过。phase5a-refsids-174125 中 PID 29 已真实走完 setgid、initgroups 和 setuid，随后在解析含零长度 __RESTRICT 段的 installd 时返回 ENOEXEC。backboardd 此轮查询 libEDR 服务的死名称、发送及接收引用均返回成功。

## 2026-12-20 17:44:51 UTC+08:00 · 对照采集原版迁移所需的系统服务

phase5a-xattr-173553 中 mobileactivationd 成功写入容器属性，重启进程读回 22 字节。后续日志出现 securityd 与 timed.xpc 查找失败，迁移中止在 0x10034c914。依据 24C69 的 launchd.plist 补充 securityd、timed 和 trustd 原始路径及映像核对。隔离根目录现有 1791 个文件，原始固件和提取内容留在本机构建目录。10 项采集器测试通过。该对照保留原版服务的授权判断，不推定激活或迁移成功。

## 2026-12-20 17:46:44 UTC+08:00 · 保留原版 dyld 的空策略标记并启动 installd

动态主程序加载时识别 24C69 的精确零长度 __RESTRICT,__restrict 标记。按原序号保留空槽，映像头原封不动交给 dyld，紧随的 __LINKEDIT 正常映射。仍拒绝含有文件数据、非空节、伪造节名或直接执行模式的空段。合成 Mach-O 测试、签名验证、Runtime.test_loader 及两项启动回归通过。phase5a-marker-174505 的 PID 36 经平台检查后以 UID/GID 33 完成 installd 的 setexec 和 dyld 登记。

## 2026-12-20 17:51:17 UTC+08:00 · 按固件配置核对 timed 与 securityd 的代理身份

24C69 隔离启动 phase5a-marker-174505 实际请求降权到 _timed 266 和 _securityd 64。将这两个身份与 _installd 纳入同一张配置表，校验等号 UID/GID、附属组子集且无重复、固定路径、签名标识和原有平台策略。保持固件自行选择账户，禁止混用其它角色。同步更新 WSM 代理和运行文档。独立 Release 会话测试 28 项、签名与三组端口测试均通过。

## 2026-12-20 17:53:02 UTC+08:00 · 实现单层 IOSurface 的面板交换

参考仓库 WSM 交换逻辑并核对 24C69 客户端的 0x830 字节请求，支持 IOMobileFramebuffer 的 SwapBegin、SwapEnd、SwapCancel 和对已提交令牌的等待。回复成功交付后令牌才对当前连接有效。只接受解锁、全屏、单层 BGRA、无待处理事件或禁用标记的表面，按偏移与步长逐行复制到独立快照。独立面板回调未设置或提交失败时不完成交换。三组 trust_ports 测试通过，包含错误连接、短接收、事件、非全屏、行填充及失败重试。合成交换不计作系统首帧。

## 2026-12-20 17:56:22 UTC+08:00 · 接通系统面板输出与独立证据校验

为 --boot 的 --frame 或 --window 建立一次启动独占的有界 BGRA 共享区。宿主校验 backboardd 的身份、父进程、平台、签名标识和系统服务上下文，面板与应用呈现接口分离。父进程支持创建全新 BMP 或将画面交给现有 Windows 渲染器。采集器对照 worker 与父进程同一帧的身份、令牌、表面和序号，检查像素布局、RGB 差异并记录摘要。无帧时不生成占位图。共享区正反例、5 项 SystemRoot 和 12 项离线采集测试通过，尚无真实主屏或触摸证据。

## 2026-12-20 18:06:14 UTC+08:00 · 按 APFS 原始链接映射隔离数据卷并保留创建权限

调用现有固件读取器的目录查询与 Readlink 确认 24C69 上 /Library/Keychains → ../private/var/Keychains、/Library/Preferences → ../private/var/preferences 和 /tmp → private/var/tmp。只在挂载隔离数据卷后按完整路径分量改写，其他系统目录仍只读。为非 root 和非 _securityd 账户拒绝私有目录的大小写及短名变体。Class D 创建支持 O_RDWR，按当前模型的 0022 掩码保留 0200 或 0600，重开和截断不改原始权限。

重编译 ARM64 探针后 SystemRoot 与 Cache 合计 46 项通过。phase5a-dirlink-180150 中 securityd 已能在数据卷建目录，mobileactivationd 本轮未在迁移断点中止。SpringBoard PID 16 与 43 均在 SBApplicationController.m 第 233 行因 FBSApplicationLibrary 取不到系统应用信息而中止，调用栈 0x22a645784。原始启动对照 phase5a-unfiltered-175459 和本轮都未观测到面板提交，运行时达到执行预算后退出 125。

## 2026-12-20 18:09:36 UTC+08:00 · 允许 LaunchServices 创建同组只读的缓存文件

lsd 请求以 0660 创建 Class D 文件。按当前系统创建掩码 0022 将其记录为 0640。运行时分别检查所有者、有效组或附属组以及其他用户的权限，先检查再截断。保留私有目录的短名保护，并把范围收窄到带数字尾缀的短名。ARM64 凭据探针覆盖同组可读、禁止写入和截断、非成员拒绝及 exec 前后一致，5 项 SystemRoot 通过。phase5a-lsmode-180818 的 PID 24 先后创建并改名两份真实 csstore，主库大小 229376 字节。仅凭文件存在和传输成功不能证明 SpringBoard 的记录有效。

## 2026-12-20 18:13:08 UTC+08:00 · 使系统安装框架能够核对真实应用路径

MIFileManager 扫描应用包时会使用 readlink 探测链接。普通文件和不存在项原先统一收到 ENOSYS，无法继续 realpath。现在 readlink 和 readlinkat 共用 VFS 的别名表，只读出已建模的相对目标；普通节点返回 EINVAL，缺失路径保留 ENOENT，宿主重解析点仍拒绝。ARM64 探针覆盖短缓冲不补零、相对目录描述符、坏地址以及两种失败语义。5 项启动回归通过。

## 2026-12-20 18:18:14 UTC+08:00 · 为 backboardd 提供进程内可清空的命名内存对象

应对 24C69 实际出现的 0x60003 请求，用匿名 Windows 节为同一命名对象的映射共享页面和清空状态。只接受无来源、无父对象的只读或读写请求，在最后一个别名释放前持续计入 256 个对象、64 MiB 的独立配额，未开放跨进程可写导出。补充 ARM64 用例验证初始清零、子区间双向可见、映射权限、清空和限额。

x64 主机与 mementry 已重建，内存对象、重映射、可执行重映射、Mach 端口、加载器共 5 项通过，trust_ports 默认、service-bootstrap 和 hybrid-notify 三组通过。build/phase5a-namedhid-181437 的真实 backboardd 进程 13 五次 0xc000 队列申请均由 46 变为成功，随后 4811 映射成功。尚未证明设备输入送达或主屏显示。

## 2026-12-20 18:23:12 UTC+08:00 · 让 Foundation 在真实卷根结束父目录遍历

24C69 的 NSFileManager 在检查应用与目录关系时，从目录属性取得 NSURLIsVolumeKey。之前把整个目录组略去，根目录被当成普通目录，随后对空的父目录 URL 做强制转换，在 0x180d80480 中止。现在按已打开对象的归一化挂载路径返回 DIR_MNTSTATUS_MNTPOINT，按目录和文件分别返回真实链接数，保留 PACK_INVAL 的固定槽位与独立有效掩码。

ARM64 boot 用例覆盖根卷、数据卷别名、普通目录及 launchd。重建 x64 主机后，5 项 SystemRoot、Runtime.test_data_operations 和 Installation.test_guest_directory_entries 均通过。build/phase5a-mount-182118 的 lsd 进程 24 已依次扫描 Preferences 与 SpringBoard 的可执行文件，越过旧断点。此轮仍见 iconservicesagent 在 setgid(276) 被拒，应用注册结果另行验证。

## 2026-12-20 18:26:13 UTC+08:00 · 按 Darwin 有效掩码返回系统卷属性

为 CoreServicesInternal 的 0x80000200/0xc0062000 查询实现精确的固定字段和属性引用布局，卷与路径都经过现有 VFS 校验。仅声明支持属性列表接口和已实现的字段。无法从投影取得的卷名、创建时间及 UUID 在 PACK_INVAL 模式保留空位并清除有效位，未向客体传递宿主卷标识。目录和文件属性分别列出，普通对象的 BSD 标记与 stat64 一致。

x64 主机及 ARM64 boot 重建通过。5 项 SystemRoot、数据操作及应用目录枚举共 7 项通过，覆盖根卷、数据卷、卷内文件、短缓冲区、错误地址、未挂载路径和无有效掩码请求。挂载点修复已单独实测，卷能力的真实启动效果留待下一轮核实。

## 2026-12-20 18:29:28 UTC+08:00 · 按固件身份启动图标和分析服务

从 24C69 的 LaunchDaemon、公开账户组和原始可执行文件的 CodeDirectory 交叉核对两个服务。允许受信 xpcproxy 降到 276 或 263 后只执行其对应的固定路径与签名标识，特别区分图标服务的任务名与签名名。保留先 GID 后同号 UID、附属组白名单、执行后撤销及 Hybrid 隔离，未启用 282。更新对应 Rust 约束、反例以及服务表。

C++ codesign 回归通过，重建的 WSM 库 30 项测试全部通过。仅在本机测试根补入原版 analyticsd。build/phase5a-icons-182715 中，图标服务 PID 35 以 276 进入，analyticsd PID 21 以 263 进入，后者因 /var/tmp 缺失退出。lsd PID 24 的卷查询已成功，写出 237192 和 245760 字节两份 csstore，都含 SpringBoard 和 Preferences.app。仍需单独核实应用库实际返回值、首帧及交互。

## 2026-12-20 18:30:13 UTC+08:00 · 在隔离数据卷准备服务临时目录并记录会话服务版本

24C69 的 analyticsd 尝试在 /var/tmp 下创建自己的子目录，父目录缺失时会直接退出。在显式 --prepare-user-dirs 下只创建空的 tmp 并记录，默认运行不改变目录。为排查此前宿主与旧会话服务混用的问题，报告同时记录同目录的 phase3-sessiond.exe 与桥接 DLL 摘要，不将文件存在作为服务就绪证据。

更新 TESTING.md 和选项开关、目录为空、独立摘要及缺文件的回归。test_phase5a.py 的 12 项测试全部通过。

## 2026-12-20 18:34:04 UTC+08:00 · 识别 24C69 HID 服务的两种精确属性查询

从真实 backboardd 的 2884 请求和原版插件的 2882 查询确认两种不同字典。只在 IOProviderClass 为 IOService 且唯一属性 HIDServiceSupport 为布尔真时识别嵌套匹配，直接属性表另外标记。保留额外谓词、错误类型的明确不匹配和受损数据拒绝，尚未对外发布设备。

覆盖键顺序、布尔假、空字符串、损坏结尾、重复符号引用及额外条件。trust_ports 的默认、service-bootstrap、hybrid-notify 三组通过。另用 3950011 宿主跑过 SystemRoot 和 Cache 共 46 项，全部通过。

## 2026-12-20 18:36:48 UTC+08:00 · 为启动窗口建立按显示进程隔离的指针队列

在 BootPanel 的共享区域增加显式窗口开关和 64 个单触点事件槽位。只有发布当前画面的 PID 与审计版本所对应的订阅可取走事件。订阅换代时丢弃旧事件，拒绝重复时间戳、非法坐标、越序手势与旧画面重用。队列满时停止读取上一层，保留抬起与取消事件。截帧模式默认关闭，队列不含文本和主机地址。

重新编译 codesign.exe 并通过 signed-probe 测试。用重复映射验证先订阅后出帧、错误视图、满队列回压、手势顺序、关闭和换代。当前仅为窗口与工作进程间的传输层，尚无真实 HID 订阅或窗口输入验收。

## 2026-12-20 18:41:38 UTC+08:00 · 实现窗口触点的设备属性、二进制事件与环形队列

根据 24C69 原版 IOHID 插件所用的 OSSerializeBinary 和 IODataQueueMemory 布局，为 WSApple 虚拟窗口定义触摸屏用途 0x0d/4、属性字典及可配置队列容量。用独立的 28 字节头分别封装手形集合和单指节点，沿用项目对抬起和取消事件的处理。16 KiB 页面仅在容量与游标合法时写入，回绕和空队列唤醒分别验证。未声明苹果设备序列号或硬件厂商。

将两个独立单元接入构建，Zig C++20 优化与严格警告编译运行通过，覆盖四种手势阶段、无效时间及坐标、376 字节格式、属性字典、队列回绕和篡改游标。仅验证本机序列化和队列行为，尚未得到客体消费或真机采样证据。

## 2026-12-20 18:44:49 UTC+08:00 · 识别受信 launchd 为服务显式重述的原有身份

补入同版原始 systemstatusd 后，build/phase5a-status-183610 的 launchd 反复发出 flags=0xf0000、UID/GID 0、无附属组、无目录服务成员查找的启动请求，被原来的零值检查拒绝。现在仅当调用方为原本以 0 身份运行的已验证 PID 1、创建新的系统服务会话且附带 persona 时接受这组等价参数。保留对登录名、persona 存在性和同号身份的检查，采用既有继承表示，工作进程仍拒绝显式授予 UID 0，镜像继续走原有平台约束。

补充精确身份形状和逐字段反例。codesign 的 signed-probe 以及五项 SystemRoot 测试通过，包括普通子进程降权、persona、面板限制与启动数据。真实服务是否接收请求仍待本轮启动核对。

## 2026-12-20 18:48:18 UTC+08:00 · 保持同一系统服务 persona 的主组

build/phase5a-sameid-184403 中 systemstatusd 通过了前一层凭据检查，紧接着的 persona 200 同样显式携带空附属组，原先会覆盖主组并导致 EINVAL。只对已经通过前置校验的受信继承请求接受配套的 0x70000、0/0、零附属组以及禁用外部成员查询组合，保留主组 0。其余分支照常校验数量、首组、身份一致性和存活 persona。

重新构建并运行 signed-probe，通过配套 persona 的正确形状和逐项反例。之前五项 SystemRoot 已在前一层改动上通过，新版主机另做启动验证。

## 2026-12-20 18:54:11 UTC+08:00 · 从前台启动窗口向已验证的 backboardd 提供触摸屏通道

仅 --boot --window 开启。在已有映像、UID/GID 和显示能力检查内注册虚拟触摸屏，为原版插件提供精确属性匹配、设备标识、esuc 连接、2863 映射、2867 通知、通用兴趣注册和释放路径。窗口绘制对应版本后才接纳前台主触点和鼠标左键，拒绝后台、旧版本与文字输入。只向已有订阅的环形队列写入，空转非空时发 24 字节通知；不在日志记录坐标。取消后拒绝复用旧映射，最终发送权释放时只解除原有页面。截帧路径保持只读观察。

Win32 指针单测、signed-probe 与 trust_ports 默认、service-bootstrap、hybrid-notify 均通过。新增设备 RPC 回归验证从 2884 枚举到二进制手势、通知合并、失效请求、两种关闭顺序、旧映射重绑拒绝和最后发送权清理。已编译宿主验证基础接线，收尾改动正在重建。回归中使用受控事件验证协议，实际窗口、客体插件订阅和主屏交互需另验。

## 2026-12-20 18:55:56 UTC+08:00 · 支持初次启动系统服务时指定相同的活跃与非活跃内存限制

build/phase5a-persona-184933 已见 systemstatusd 的 inherited-service-ids，之后 0x8008 的 Jetsam 标记仍因原先只接受替换镜像而被拒。对初次启动的系统服务只接纳两项相同且均大于零的上限，交给原有私有内存计费路径，保留标记组合、混合限制和默认值拒绝逻辑，不取消预算。

签名与启动策略测试重建通过。回归覆盖真实 5 MiB 参数、不同上限、默认值、缺失和额外标记。首次断言误把相等限制视为两个存储字段，核实现有 Membership 通过 0 表示无额外非活跃限制，已修正测试。

## 2026-12-20 18:56:20 UTC+08:00 · 分开采集启动窗口的通知与离线截帧证据

采集脚本新增显式 --window，必须提供 --display；默认显示探针仍走独立的 --frame。只有核验原始 backboardd 映像及 dyld 注册后，窗口模式才提取至多 16 条完整设备唤醒记录的行号。窗口报告不产生 BMP 判定，不将通知推断为客体消费、首帧、主屏或交互。更新 TESTING.md 与无固件回归。

15 项离线测试全部通过，包括未认证进程、错误模式、退出后日志和新选项的参数检查。build/phase5a-jetui-185548 已进入窗口启动测试，运行结果另行核实。

## 2026-12-20 18:59:27 UTC+08:00 · 在设置逻辑显示器后注册触摸屏

build/phase5a-jetui-185548 首轮窗口实测的 backboardd 收到 HIDServiceSupport 匹配请求却返回空迭代器。此前在确定受信合成器时提前注册设备，Ports 仍未安装显示参数。现在复用已授权的 scanout 检查，在 setDisplay 之后向该窗口的工作进程登记设备，记录进程、版本、设备名及结果，不记录输入内容。

回归改用真实的 setDisplay 入口并先检查无显示参数时的拒绝行为。trust_ports 三组通过，配套的 x64 宿主 bindui 已重建成功，实际插件能否完成连接需下轮固件启动确认。

## 2026-12-20 18:59:30 UTC+08:00 · 固定应用服务的原始镜像清单与启动证据

将本机已从同版 24C69 提取并实跑过的 analyticsd、systemstatusd 两项路径加入 phase5a.paths，为这两项服务及 iconservicesagent 记录各自 launchd、代理和受信镜像证据。辅助进程不能替代两个主目标的镜像验证。build/phase5a-jetui-185548 原始启动日志中，systemstatusd 以优先级 120 和 5 MiB 限制成功启动，PID 31、审计版本 51，并进入原始镜像。

16 项采集单测全部通过，新增路径清单一致性和直接启动、代理启动的组合反例。实际服务响应、图形输出和主屏仍需各自验证。

## 2026-12-20 19:06:09 UTC+08:00 · 支持 QuartzCore 的只读数据地址内存条目

原版 backboardd 收到 0x9d5b 后，为页首 7 字节的 CADisplayStateControl 创建 permission=0x500001 的条目，之前 MIG 4817 返回 46，导致 SpringBoard 得到空端口并在 BLSHOSDisplayInterface.m 第 92 行停下。对齐的只读 VM_SHARE 与 USE_DATA_ADDR 组合现在按完整 16 KiB 页共享，接收端允许 RETURN_DATA_ADDR。复用原有会话租约和整段验证，未修改任何资格检查。VM_COPY 仍保留末页补零行为。

ARM64 bootipc 在两个普通匿名页别名上检查重复注册、释放端口、发送方退出后写入仍可见、上调最大权限失败，并拒绝未对齐地址与普通短共享。3 项跨进程和 5 项 Runtime 回归通过。真机固件主屏和交互另行验证。

## 2026-12-20 19:07:42 UTC+08:00 · 让 IOKit 客户端通过 Ports 映射实际进程的队列和表面

24C69 窗口日志 bindui-190147 中 backboardd 已从第二个匹配迭代器取到 0x1403，打开 0x4603 后 MIG 2863 返回 0xe00002c7。真实 Process 的私有方法对 IOKit 模板不可见，requires 因而误选不支持的分支。用已有友元 Ports 内部的窄接口转发映射、按所有者解除映射和写回，供触控及 IOSurface 的请求与资源回收共用。前台焦点、签名、连接及通知检查不变。

将测试 Guest 的映射方法设为私有后可复现问题，增加了错误任务、重复映射和订阅前不可取输入的检查。修复后 trust_ports 三组运行通过。

## 2026-12-20 19:09:08 UTC+08:00 · 支持 IODeviceTree 注册表迭代并核实触控队列注册

从 24C69 MobileGestalt 的 createTreeIterator 调用确认 MIG 2806 需要 IODeviceTree 平面和递归选项 1。对已存在的 arm-io → disp0 支持平级与递归迭代、节点名和类型，复用直接路径端口，不创建额外设备。无显示时返回空迭代器。未知平面、未知选项及畸形请求有单独错误路径。trust_ports 三组通过，覆盖独立游标、重置和错误请求。

上一提交构建在 build/phase5a-digread-190810 的原版 backboardd PID 13、版本 22 上实测，日志第 3476 和 3963 行的 0x4603 连接分别完成触控队列映射与通知注册。此时未确认首帧、触摸送达或主屏交互。

## 2026-12-20 19:12:23 UTC+08:00 · 关联窗口触控设备的四次 IOKit 调用

采集器按已经核验的 backboardd 映像、进程版本、设备、连接和消息格式记录 2884、2862、2863、2867 的连续证据，只导出行号。退订、错连接、失效和错序不能补齐记录。窗口队列唤醒仍单独统计。17 项离线测试通过，旧 bindui 日志仅到打开，新 digread 日志关联到 3330、3473、3476 和 3963 行。

在 build/phase5a-digread-190810 中，原版 backboardd 第 21427 至 21429 行接收 0x9d5b、创建 7 字节共享数据条目并发送 0x9dbf。SpringBoard 第 20876 至 20878 行接收并映射成功，已继续初始化背光和通知。此版本 SystemRoot 与 Cache 合计 46 项通过，未判定可交互。

## 2026-12-20 19:16:13 UTC+08:00 · 细分显示提交与跨进程描述符错误

digread 的 PID 13 第 22133 至 22135 行首次出现 SwapBegin 成功、SwapEnd 返回 0xe00002c2 后取消。PID 16 第 32918 行向 QuartzCore 发送 0x9d0a，5 个描述符的消息在跨进程转交时遇到 0x1000000a，UIKit 在 _UIContextBinder.m 第 499 行报告创建远程上下文失败。

在已有 trace 开关下记录面板通知类型、方法输入长度和输出容量、提交令牌、表面编号与尺寸、等待模式及电源动作。被拒的非普通端口仅记录分类与转移方式。未复制消息正文、回调地址或图像。三组 trust_ports 和 x64 主程序构建通过，panmeta 日志已确认原版请求的两种面板通知分别为 7 和 9。

## 2026-12-20 19:22:16 UTC+08:00 · 按发送者审计身份交付 QuartzCore 所需的受限任务名

24C69 远程上下文请求 0x9d0a 的首个描述符是调用方通过 task_name_for_pid 取得的自身受限名，backboardd 接收后查询 TASK_AUDIT_TOKEN。沿用 WSM 已签名兄弟进程和真实投递审计机制，内部零长度标记不带 PID。客体普通 OOL 填充字节始终清零。只允许当前任务明确转移自己的受限名，在接收端实际取出消息时建立本地别名。保留重试、发送权计数、丢弃、版本和退出检查，非 root 不能主动按 PID 查询、转送对方名称或取得控制权。

加入两个非 root 兄弟进程的组合回归，覆盖 MOVE_SEND、COPY_SEND、拒绝双重移动、错误转送、短接收、填充字节、混合 OOL、回调、审计信息和退出失效。trust_ports 三组与 SystemRoot、Cache 合计 46 项通过。原版 UI 尚待复测。

## 2026-12-20 19:24:36 UTC+08:00 · 区分首次熄屏清层与真实显示提交

在 panmeta-191444 第 22418 行观测到 token 与 pending 一致，表面及尺寸均为零。由原版 QuartzCore 熄屏调用和 IOMFB 写入位置确认 0x18c、0x190 是更新、清空掩码。仅对持有 scanout 的同一合成器连接，在已加锁的共享面板序号仍为零时，接受严格匹配三层清空、黑色背景、有效令牌且其它字段为零的 0x830 请求。允许同一连接在紧随的 [0,2,0] 等待中确认同步完成，取消或电源变化不能复用。没有向窗口发布像素或触控资格。诊断输出改为两个掩码和背景字段。

trust_ports 三组与 codesign、BootPanel 测试通过，覆盖错误掩码、非空面板、其它连接和重复提交。在受限任务名测试里等待异步子管道清理，仍严格检查失效。真实固件是否精确符合这套清层条件待复测。

## 2026-12-20 19:26:16 UTC+08:00 · 补齐触控和远程上下文的验收定位方法

在 TESTING.md 列出 windowHidSetup 的五个阶段字段、触控队列唤醒和用户态消费的区别，以及显示状态、远程上下文、清层和真实首帧的核对顺序。panmeta 的 backboardd 第 570、3402、3545、3548、4073 行可与报告一一对应。说明延长冷启动采集时应使用新目录。

当前 x64 运行时通过 SystemBoot、Quick、Shared、独立固件 FrontBoard、渲染显示及显示查询三项、Cache 14 项、Runtime 2 项和采集器 17 项。以上验证没有代替完整主屏操作。

## 2026-12-20 19:33:10 UTC+08:00 · 跨 System Mode 进程共享 IOHID 具名事件队列

在 casclear-192509 中，原版 SpringBoard 已收到 70100，随后 backboardd 第 18057 至 18061 行成功建立 32 KiB 的 0x60003 条目，但发送 0x111e3 时因本地存储没有共享后端失败。双方原始映射都要求读写并分别更新游标。现在为可传输的完整读写具名对象使用私有 WSM 共享段和独立的清理状态前缀页。客体不能映射前缀，普通 OOL 无法指定内部标记。保留原对象上限与传输限额，未开放导入对象再转发、局部别名导出或 Hybrid 共享。

ARM64 bootipc 实测跨进程读写首尾、COPY_SEND 后发送端保有地址、权限释放后页面继续同步、接收端变更易失状态及对端退出后显式清空。SystemRoot 和 Cache 46 项、Runtime 5 项通过。上一构建还确认了空屏更新与清除掩码均为 0x80000007，黑底提交和等待返回零，两个真实远程上下文请求都收到 120 字节回复。

## 2026-12-20 19:35:34 UTC+08:00 · 采集 QuartzCore 远程上下文往返并补入完整核心字体

在已核验进程之间，按版本、同一端的端口、消息尺寸、顺序及等待线程核对 0x9d0a 与 0x9d6e。没有跨进程事务 ID 时只关联完整、唯一、无交错的往返。回放 panmeta 准确定位三次无效发送权，回放 casclear 关联 SpringBoard PID 15 的第 33346 和 36555 行两个请求与 PID 13 的两次回复。19 项离线测试通过。

casclear 第 43816 行显示指令额度用尽，最后一次路径查询缺失 ADTNumeric.ttc。补充提取清单加入 Fonts/Core，24C69 本机测试根从 3 个顶层文件增至 75 个。更新文档说明 65 亿指令、830 秒的分离配置，仅在独立测试根复测，未提交固件或日志。

## 2026-12-20 19:40:37 UTC+08:00 · 支持签名服务之间显式传递只读 bank 查询端口

securityd 在向 usermanagerd 发送带 0x603 描述符的 XPC 消息时收到无效发送权。沿用 WSM 的已发布镜像和审计版本，仅为发送方自己的 bank 凭据传递只读别名。接收端按实际复制结果登记引用，限定为原有的两项只读查询。拒绝用别名创建凭据、在消息头接管身份、再次转发或取得任务控制权。发送重试检查引用代次，退出、重新执行与失效别名不提供查询结果。

trust_ports 的服务启动、Hybrid 通知和默认测试三组通过，覆盖重复移动、普通 OOL 填充、短接收、失败映射、引用释放、exec 和退出。原版服务启动效果留给下一次独立冷启动验证。

## 2026-12-20 19:46:18 UTC+08:00 · 区分触控服务设置属性的 MIG 和设备返回值

原版 backboardd 在 namedrw 第 3577 行等位置向触控连接发送 56 字节的 2821 请求，旧实现于消息头阶段返回 0x10000010。根据本机 24C69 的 IOConnectSetCFProperties，限定单个物理复制 OOL、匹配的长度、NDR 和最多 16 KiB 的客体字典。沿用 OSSerializeBinary 解析，跟踪只打印单一简短属性标识符、长度和类型，不记录值。已解析、未实现的写入由 2921 回复返回驱动不支持，订阅和输入队列保持原状。

三组 trust_ports 通过，覆盖错误字典、不可读地址、长度冲突和非物理复制标志。真实运行已越过 ADTNumeric.ttc 并完成五次远程上下文往返，随后 SpringBoardHome 在调用 UIKit 本地化索引时异常退出，下一步核对原始资源。

## 2026-12-20 19:47:40 UTC+08:00 · 补入 SpringBoardHome 加载的原版 UIKit 英文索引

namedrw-193424 的 SpringBoard 首次运行在第 46852 行查询 UIKitCore.framework/en.lproj 失败，48003 行停止。按 24C69 调用栈核对 SpringBoardHome 进入 UILocalizedIndexedCollation.m 第 61 行，断言字典中存在 UICollationKey。补充系统根提取清单和排查记录，不修改客体。

本机从同版固件提取该目录，新增 635 字节原始 UITableViewLocalizedSectionIndex.plist。用 plistlib 确认 UICollationKey 为 en@collation=dictionary、分区标题数为 27。19 项采集回归通过。实际初始化效果待独立窗口运行。

## 2026-12-20 19:50:25 UTC+08:00 · 分别关联 SpringBoard 初次启动和重启后的 HID 队列

按两端的进程、镜像版本及各端本地端口配对请求 0x1117f、32 KiB 读写条目、0x111e3 回复及线程恢复，启动和停止消息必须双端可见且顺序正确。排除并发请求、重复身份和非目标设备队列，识别同一行另一端口上的 launchd 回复。记录的是控制消息，不把队列建立当作输入消费。

20 项离线采集测试通过。重放 namedrw-193424 后，两次启动分别记录 PID 16 第 12828 至 12844 行、PID 37 第 15177 至 15189 行，backboardd 在 18308 和 59296 行收到启动请求。未合并 PID 17 的 48 KiB 队列。旧版 casclear 中传输失败，没有生成此项。

## 2026-12-20 19:56:26 UTC+08:00 · 把合成器提交与第一次有内容的窗口绘制关联

此前窗口路径只传递审计版本，绘制日志也先于 CPU 后备绘制结果。现在由 BootPanel 读取端传递原始 Stamp，Win32 在绘制成功、可见、非最小化且更新区域覆盖显示区域后，才记录首次包含不同 RGB 像素的 system-paint。没有保存桌面截图或原始输入。窗口报告通过唯一的已核验 backboardd、同一尺寸和完整交换信息匹配 system-scanout，单列 windowPaint，保留主屏和实际交互的独立验收。

x64 构建、BootPanel 和 codesign、21 项采集测试以及 46 项 SystemRoot、Cache 回归通过。实际窗口测试仍在使用上一版，未实测原版主屏的有色帧。

## 2026-12-20 19:57:38 UTC+08:00 · 在两个 ARM64 客体进程中验证事件队列的通知与消费

沿用已有 bootipc 可读写具名条目回归，用 70015 形状的请求携带单槽通知端口、70115 形状的回复携带 32 KiB 条目，之后发出 70016 控制消息。生产端发布测试字并发送 24 字节通知，消费端在确认身份和游标后推进读位置。用独立消息协调两轮，确保队列满时零超时发送失败、读完后无额外通知、销毁端口后发送失败。保留生产端退出及回收后的共享页清空检查。

重新编译和链接 ARM64 bootipc，bootstrap、registered 两条启动路径连续五轮通过，SystemRoot 和 Cache 46 项通过。数据是独立测试字，尚未验证实际手指事件对原版主屏的影响。

## 2026-12-20 19:59:34 UTC+08:00 · 分别显示触控属性设置的传输结果和设备状态

collate-194820 的 backboardd 已确认四项请求名称。通用 MIG 日志将 2821 外部描述符的地址和标志误解为 NDR 和参数，并只显示传输成功。现在仅为这类触控调用分列 kr 与 driver-kr，四个已观察的属性以外只记录 other 和类型，不打印值、未识别的名称或描述符地址片段。

三组端口测试通过。实测普通未知键只显示 other，合法字典写入为 kr=0、driver-kr=e00002c7，坏字典为 e00002c2，长度、标志与地址错误不含设备成功记录。原版 SpringBoard 在第 47623 行成功打开此前缺失的本地化索引文件。

## 2026-12-20 20:04:03 UTC+08:00 · 为首次主屏布局提供 Spotlight 原版应用及搜索资源

collate-194820 已成功读取 UIKit 英文索引，随后第 49179 行在 FrontBoardServices 终止。对照本机 24C69 的 SBApplicationSceneHandleRequest、applicationWithBundleIdentifier: 和 FBSSceneClientIdentity，缺失的是 com.apple.Spotlight 的进程身份。此轮 lsd 只在 5618 和 5778 行读到“设置”的清单和程序，两份 csstore 均没有 Spotlight 路径。补入原始 Spotlight.app、英文资源、相关搜索框架与实际查询过的 CoreMaterial 材质资源，未更改应用身份或框架断言。

新根核对 Spotlight 可执行文件 129504 字节、标识 com.apple.Spotlight。采集器在已核验 lsd 的启动记录中单列这两个应用成功打开的文件，忽略代理、错误身份、文件名不匹配、失败打开及停止后的记录。22 项离线回归通过，当前尚未实测新根的场景创建。

## 2026-12-20 20:08:57 UTC+08:00 · 更新 iNT 的系统启动状态与首次主屏布局实测

移除 README 和实施状态中已过时的启动限制，标明九进程默认值、显式预算、backboardd 代理和 SpringBoard 直接启动实测，区分筛选后的冷启动、空屏清层、共享队列与真正的主屏操作。

新根 spotlight-200646 的 lsd 在第 6114、6718 行打开原版 Spotlight 清单和程序。系统与用户两份 LaunchServices 缓存均包含 Spotlight 和 Preferences 的程序包路径。核对文档链接、标题和 git diff --check。尚待验证原版场景是否继续建立。

## 2026-12-20 20:22:23 UTC+08:00 · 支持隔离数据卷内目录描述符相对的 Class D 临时文件

spotlight-200646 中 SpringBoard 已越过原 Spotlight 场景断言，第 49684 行创建 DesiredIconState.plist，但第 49695 行尝试在临时目录 fd 8 内保存时遇到未实现的 openat_dprotected_np。沿用现有 Class D 和默认类建档逻辑，将目录描述符交给原有路径和数据卷检查，保留创建掩码、访问模式和只读挂载限制，拒绝其它保护类别、附加选项和未支持的末参。没有实现设备加密或访问受保护的系统数据。

ARM64 回归在旧构建复现失败。新构建覆盖 0666 经掩码得到 0644、0600、独占创建、错误目录、越界路径、只读卷、实际写入及更名，宿主复查文件内容。定向五项及 SystemRoot、Cache 共 46 项通过。尚待原版冷启动确认布局文件持久化。

## 2026-12-20 20:25:38 UTC+08:00 · 核对图标布局之后的 QuartzCore 向量消息并补齐界面资源

spotlight-200646 已越过 Spotlight 场景检查，SpringBoard 开始读取控制中心资源、制作设置图标文字缓存。前 16 次 0x9d0a 中有 7 次使用 vector=108+40/152+128，backboardd 对应请求带有 40 字节辅助数据。核对向量头、描述符计数、普通与向量两端的顺序，识别已经出现的 75、87、124 字节外部参数和工作线程接收格式。保留原有严格失败条件。单进程上下文记录上限增至 64。

回放本轮采集到的前 16 次请求全部有双端回复，旧版 collate 两次启动分别核对到 5 和 2 次。22 项离线回归通过。另根据本轮缺失查询补入 CoverSheet、ControlCenterUI、ControlCenterUIKit、BaseBoardUI 和 ScreenshotServices，隔离根新增原版资源 22 个。当前尚未出现带内容的显示提交。

## 2026-12-20 20:34:07 UTC+08:00 · 追踪 IOSurfaceRoot 创建请求的参数

spotlight-200646 中 SpringBoard 第 67496 行的 320 字节创建请求返回参数错误。为已打开的表面连接记录选择器、容量和是否传入父表面。复用 IOKit 字典解码器，调用方提供定长字段表。日志只保留受限的 IOSurface 键名、类型以及尺寸、布局和格式的数值，不记录名称值、地址或缓冲区。属性太多时不取部分字段。

重新构建宿主，三组 trust_ports 和属性日志检查、5 项启动专项、46 项 SystemRoot 与 Cache 均通过。独立应用路径没有启动专用的 IOKit 主端口，保持原权限边界。该路径的空返回未计入启动验收。

## 2026-12-20 20:38:47 UTC+08:00 · 支持固件在 IOSurfaceCreate 中自动附加的名称

24C69 的 IOSurface 客户端在缺省情况下加入调用程序的文件名。私有 BGRA 解析器接受最长 256 字节的单一 IOSurfaceName 字符串或符号，校验长度和终止符后丢弃内容。该字段不改变像素布局、对象索引或分享范围。其余未知字段仍拒绝。

真实 MIG 请求形状的端口回归确认两种名称均能创建、释放，拒绝缺少终止符、截断、过长、嵌入空字节、数据和对象引用。日志包含维度及类型但未包含标签内容。三组端口、SystemBoot、Quick、Shared、3 项 SystemRoot、3 项 24C69 固件显示测试、14 项 Cache 和 2 项 Runtime 均通过。真实 SpringBoard 的字典还要在新宿主里复核。

## 2026-12-20 20:46:22 UTC+08:00 · 批量读取启动任务的端口队列状态

端口轮询对每个接收端分别发起管道请求，每次又在内核锁下检查所有任务的发送权。增加只读批量查询，一次限定同一系统任务的 256 个名称，保留顺序与重名。每轮单独采样，真正接收仍逐端口进行。对目标任务之外的授权保持原校验，普通客户端、混合通知、旧桥接库及批量失败不依赖新通道。未改动客体时间、指令额度和唤醒间隔。

配套 DLL 通过固定版本源码重建，构建脚本选中 29 项 Rust 测试通过，独立全量 32 项均通过。旧库的三组端口回归和新库的四组均通过，另通过 5 项启动专项及 46 项 SystemRoot 与 Cache。使用各 256 个端口的本地和私有管道任务做单独计时，32 个名称的管道查询平均从 1537.5 微秒降至 78.2 微秒，4 个名称的本地查询从 6.6 增至 9.1 微秒。数据仅表示这次微基准，冷启动用时另测。

## 2026-12-20 20:48:34 UTC+08:00 · 分开记录主屏预期布局与实际保存的图标文件

cover-202701 中，SpringBoard PID 15 第 50326 行打开目标目录，第 50340 至 50345 行依次建立临时目录、创建临时文件、写满、同步并替换 DesiredIconState.plist。最终 2582 字节的二进制 plist 里，设置标识是第 0 页第 17 项，索引从零开始。记录首份保存的行号与最后匹配的长度，独立解析最终文件。限制路径、文件类型、大小和列表结构，不导出其他项目或推断屏幕坐标。

根据 cover 和 spotlight 两轮记录，补充带 40 字节辅助数据和 75 字节外部参数的 QuartzCore 请求。回放两次均确认 21 次上下文往返。旧轮未产生有效图标文件，新轮只有 DesiredIconState，均无可验证窗口绘制。25 项采集回归与 git diff --check 通过。

## 2026-12-20 20:58:58 UTC+08:00 · 为 QuartzCore 的跨任务栅栏传递端口数组

cover-202701 的 SpringBoard 第 66012、68213、75555、91792 行发出 84 字节 0x9d11 请求。首个描述符是物理复制的 COPY_SEND 端口数组，跟随独立的虚拟复制数据。原传输返回 0x1000000f。系统任务间现在可在私有桥上展开至多 63 个普通发送权，分别由 WSM 转换，接收侧恢复描述符并在复制到客体时分配独立的地址。保留重复和空项，拒绝其余处置、特殊对象和超限数组。队列释放或映射失败时退还在途引用。

两个隔离任务的端口测试经过配套 WSM，覆盖短接收、快照、数据与端口混排、重复名、空数组、读回和引用释放。四组端口、5 项启动专项、46 项 SystemRoot 与 Cache 测试通过。实际 cover 末尾 backboardd 在 CAContextInternal.mm 的 scheduled 断言处停止，紧邻返回 -303 的 mach_port_extract_right，待单独补齐。

## 2026-12-20 21:02:30 UTC+08:00 · 支持 QuartzCore 在本任务中创建和传递一次性发送权

cover-202701 第 120831 行，backboardd 在分配本地接收端后调用 mach_port_extract_right(3215)，请求 MAKE_SEND_ONCE，得到 MIG_BAD_ID。原版框架在 CAContextInternal.mm 第 4066 行触发 scheduled 断言。现只在当前任务的有效接收端接受该处置，等待复制到客体时分配独立名称。支持本地消息携带 MOVE_SEND_ONCE，整条消息校验后再移动，未送达则产生一次性通知。目标销毁后已发出的名称转为死名。其他处置和跨任务转发仍不支持。

端口回归覆盖错误 NDR、错误目标、保留重收、重复移动、单次回复、短接收、队列销毁与死名。新宿主编译成功，四组端口、5 项启动专项及 46 项 SystemRoot 与 Cache 通过。使用 batch-210146 隔离卷联合复测新的队列、栅栏、表面和回复实现。

## 2026-12-20 21:07:40 UTC+08:00 · 允许系统任务以一次性发送权请求事务完成通知

cover-202701 中 SpringBoard 第 66427 行和多次后续同类请求在图层提交前调用 3215。将发送端的本地一次性权利转换成 WSM 在入队时创建的单个发送权。消息整体验证失败时保留原名称，等待队列重试时复核相同接收目标与原名称。接收端在实际交付后分配互不合并的新名，短接收和放弃权利会释放私有端点。仍要求已持有相应权利，不可借此转交只读任务名。

两任务回归检查同一目标的两个独立名称、重复描述符回滚、一次回复与重复使用被拒、释放和短接收的编号 71 通知。四组端口、5 项启动专项与 46 项 SystemRoot 和 Cache 通过。batch-210146 正在验证此前的本地回复版本，新的跨任务代码编译到 crossonce 目录供下一次启动。

## 2026-12-20 21:15:02 UTC+08:00 · 核对向量接收与多线程调度下的 QuartzCore 上下文回包

24C69 的 backboardd 既可直接从向量陷阱收取带辅助数据的请求，也会在单行内从两个端口收取同一发送者的两种消息。采集器按收件端口、审计身份和辅助数据长度逐一核对。客户端若同时唤起不同线程，要求该线程在发送前已有独立接收等待，之后重新进入相同等待，且原线程成功恢复。拒绝同一行多个上下文、身份混用和缺失恢复。

26 项采集测试通过。回放 cover-202701 的 22 次、batch-210146 的 21 次上下文请求均完成配对。后者中 SpringBoard 第 63486 行首次创建 184 × 124 BGRA 表面，第 63793 行请求栅栏，backboardd 第 28143 行接收，第 28206 行回包，SpringBoard 第 63810 行收到回复。第 64136 行 3215 成功，下一行提交 0x9c44 因旧版不支持跨任务一次性发送权失败。两轮均无可核实的窗口绘制。同步实施状态。

## 2026-12-20 21:21:59 UTC+08:00 · 处理 QuartzCore 全屏缓冲区的内存池和缓存提示

crossonce-210910 中 SpringBoard 发送的 82 个 0x9c44、4 个 0x9c45 和 5 对栅栏消息均可在 backboardd 日志核对。自第 34600 行起，后者 84 次申请 1179 × 2556 BGRA、行距 4864、分配 12435456 字节的显示表面，均因字典额外字段失败。第 34643 行开始以空表面提交，未产生窗口首帧。SpringBoard 第 94631 行背光看门狗之后异常退出，launchd 重启了它。手动关闭无显示的测试窗口并保留报告。

限定接受原版 QuartzCore 的两个图形内存池名称，解析 32 位缓存提示、布尔像素转换权限，仍要求当前实际布局为线性 BGRA。补充单主层同时清空另外两层和黑底的掩码组合测试，以及交换尺寸、额外图层和等待事件诊断。用 436 字节字典核对行距、总长度和非法字段，四组端口、5 项启动专项和 46 项 SystemRoot 与 Cache 通过。fullpanel-212040 继续核对实际交换，掩码组合尚待客体实测。

## 2026-12-20 21:27:38 UTC+08:00 · 跨任务传递 IOSurface 的发送权并保留共享像素

crossonce-210910 的 SpringBoard 第 64240、64492 行在图层提交前调用 IOCoreSurfaceRoot 方法 35，被返回不支持。按原版 IOSurfaceClientCreateMachPortWithOptions 与 LookupFromMachPort 实现方法 35 的选项 0 和方法 34。只为已发布映像的系统任务分配私有传输共享页。首个宿主页保留布局、创建者标识和互斥锁，客体仅能映射状态和像素。区分普通 VM 对象和表面发送权，拒绝跨任务转发表面、用普通 VM 接口映射及未交付的编号。限制单块含元数据最多 16 MiB。锁随正常关闭清理，持锁进程被外部强制终止后的恢复未实现。

初测发现 WSM 在接收非空映射时会主动设置释放位，已按实际格式核对。两个独立任务的端口回归验证双向像素读写、互斥、查找复用、输入越界、短收、释放和转发拒绝。通过四组端口、5 项启动专项及 46 项 SystemRoot 与 Cache 测试。更新私有传输说明。fullpanel-212040 仍在测试前一版全屏布局，实际跨任务使用另测。

## 2026-12-20 21:40:35 UTC+08:00 · 将窗口首帧的像素文件与真实绘制记录配对

fullpanel-212040 第 37982 行起，backboardd 创建了全屏线性表面，实测缓存模式 1024、映射属性 0。第 38916、38917 行提交交换 2、表面 1、序列 1，父进程 startup.stderr.log 第 51744 行给出了相同标记的窗口绘制。采集器回放验证版本 22、UID 501、PID 13 的原版进程及该 1179 × 2556 帧。第 40339 行交换 3 又提交了表面 2。SpringBoard PID 16 进入背光看门狗流程后第 76799 行停止，随后以 PID 36 重启。当前窗口工具初始化失败，既有这轮日志只能证明曾显示有颜色差异的帧，缺少可查看的主屏图像。

为下一次窗口启动增加显式 --capture-window-frame 选项，保存首个非均匀的面板帧，不中断后续显示或指针传递。保留不覆盖已有文件的限制。采集器要求原始位图、同次窗口绘制、已验证合成器的唯一送显和尺寸全部符合才认定首帧。普通窗口模式仍不落图，主屏与交互另验。27 项采集回归、宿主构建、5 项启动专项通过。

## 2026-12-20 21:44:16 UTC+08:00 · 让系统任务的带时限发送只挂起调用线程

fullpanel-212040 中 backboardd 在第 12348 行查找自身登记的 com.apple.libEDR.Notification。第 37047、39190 行带 5000 毫秒时限的发送等待队列空位，各使整个进程停止调度约 5 秒。现在对具备可安全重试条件的私有系统发送先非阻塞入队，满队列时保留原有快照、名称和独立截止时间。到期后不再尝试入队，未移动的权利由原任务继续持有。显式零超时保持立即返回，包含待解映射范围和发送目标为一次性权利的消息仍沿用原行为。

端口回归覆盖超时前放行、超时后才腾出空位、保留搬移权利及原有的回复和撤销。四组端口及 5 项启动专项通过。完整 SystemRoot 和 Cache 在 CPU 饱和时出现 bootstrap 继承、嵌套创建及映像身份等失败，需等隔离重跑确认。本次不调整测试的时间上限。

## 2026-12-20 21:49:24 UTC+08:00 · 允许合成器撤下黑底上的主图层并停止旧画面的触控

fullpanel-212040 中，backboardd 首轮以掩码 80000007/80000006 设定黑底并显示表面，随后 1/0 更换主图层。第 40626 行起的 1/1 撤层被拒绝，发生在 SpringBoard 首次异常之后。原版 IOMobileFramebuffer 的 SwapSetLayer 在传入空表面时会同时设置对应位，背景变更另设第 31 位。只对同一连接提交过的黑底和最新令牌执行主层撤销，核对无其他图层、几何及事件，保留全层清空检查。

在宿主面板正式撤销原显示、丢弃旧触控并等待新一轮实际绘制。撤层的表面号为 0，不能用于截图或首帧验证。窗口合并两次更新时仍按撤层后的新序号隔离输入。通过真实私有桥的四组端口、签名和共享面板回归以及独立指针测试。原版固件的清层与后续重绘待下一轮检查。

## 2026-12-20 22:01:44 UTC+08:00 · 汇合 WSApple 各阶段到 main

从原主线 `ab4bb7d` 接入 Phase 0 和 WSM 登录修复 `f549577`、Phase 1 `0ade546`（含规划 `08e6b91`）、Phase 2 `c443890`、Phase 3 `4491d44` 和系统模块 `6f39cda`。在独立工作树处理分支间的目录移动、构建脚本与 IPC 冲突，保留各源分支提交和已有开发记录。其他工作树的未提交实验内容未纳入。

- 完整用户态和 Windows 独立应用复用同一组固件、数据目录与底层能力。整理 `core/abi`、`core/macho`、`core/ipc` 和分平台执行引擎，合并 Cargo 工作区及锁文件，保留 iNT 的原生构建和 C ABI 桥接。统一入口与验收方式见根目录说明和 `docs/phases.md`。
- 将 iNT 旧补丁中的私有启动端口、任务身份与消息队列逻辑移到共享 IPC 源码，兼容 WSM 进程终止及 IOSurface 映射。合入限时发送、首帧记录、主动撤层及触控清理。保留两端既有 arm64e 处理与 Mach-O 输入校验。
- Windows x64 上执行 `cargo test --locked --release --workspace --all-targets --no-fail-fast -j4 -- --test-threads=1`，307 项通过、18 项按配置忽略。根目录 `./test.ps1 -Suite Phase0` 的 Rust 检查 19 项通过（含 XPACI），共享矩阵 8/8，三引擎演示通过。保留原始 Phase 0 基线报告。
- Phase 1 两平台模拟固件的数据持久化、临时环境清理及失败恢复通过。Phase2Offline 的 59 项 Rust 检查和双端样本通过，另以 macOS 26C62 真实运行目录验证 `echo`、`pwd`、`ls`。Phase 3 的 81 项测试及 Rust 与 iNT 跨进程 RPC、16 MiB 快照和部分页回复通过。
- `./build.ps1 -Target iNT -Test` 通过，含 57 项系统根目录与缓存回归。更新模块后重编宿主与端口测试，复测 Quick、双端 Phase 2 样本、运行时、网络、指针输入、四组端口及 27 项 Phase 5A 证据检查。`./test.ps1 -Suite SystemBoot` 的六组离线检查全部通过。
- 本轮没有提供真实 iOS 系统根，网络测试跳过 8 项。Win32 剪贴板测试因窗口站创建失败（183）跳过。真实 macOS 图形登录、iOS 主屏和同一实例在系统及 Windows 窗口之间切换仍待交互验收。Phase 4、5A 只合入已有进展，Phase 5B 和 6 继续按路线推进。

## 2026-12-20T23:43:52+08:00 Phase 5B iOS windows and Windows shortcuts

Added `wsapple window`, a console-free shortcut target and a PowerShell 7 link creator. Both entry points verify the Phase 1 workspace and select the same environment as `run`. A workspace installs a versioned bundle once in `Apps`. The launcher and native host hold the installation open while the app and approved helpers use the selected environment's data. This keeps updates, the installer icon and helper approvals separate from window identity. iNT chooses the presenter and stages UIKit on demand. Networking is off.

The native presenter uses the selected home directory's Windows file ID for taskbar grouping and reactivation. Persistent links carry that ID. A temporary link allocates a fresh volume on each open and the launcher holds it through host exit. Used the Unicode Shell link interface for WSApple and the two iNT writers after reproducing missing paths with WScript on Chinese names. The tests read the full arguments from the Shell property store because the automation object's Arguments property truncated them to 259 characters.

Rebuilt the x64 host with Zig 0.14.1 and the cached Unicorn 2.1.4 library. FileManager initially failed to create a remote render context with a stale local bridge. Rebuilding the UIKit bridge from this checkout fixed startup without changing the guest. The build used cached Zig and Darwin linker tools. This was a targeted build, with individual iNT regressions.

Added `./test.ps1 -Suite Phase5B-iOS` and [the setup and acceptance record](docs/phase5b-ios.md). On Windows 11 Pro x64 build 26300 and iOS 27.3 (24C69), actual Shell links restored Calculator and FileManager with the same process and window handles. The two Calculator captures matched byte for byte after 2 + 3. The named environment retained an empty history and the two temporary instances released their own data. FileManager preserved the edit sheet and unsaved Chinese text through reactivation. Cancel preserved the original bytes, and Save persisted `Start中文测试` as UTF-8. Four local shortcuts also opened and closed with tracing disabled. Forced startup errors twice to verify the test job removed hidden dialogs and the temporary data was released.

Passed the real iOS and macOS Phase 1 volume and write protection checks, 14 root unit tests, both synthetic CLI scenarios, 15 WSM preparation tests, 26 iNT launcher tests, the ARM64 guest helper regression, iNT PowerShell shortcut checks and WPF library tests. One external WSM diagnostic remained ignored. Formatting and strict Clippy for the library and binaries passed. Strict all-target Clippy still reports pre-existing `err_expect` in `platforms/macos/tests.rs` and `too_many_arguments` in `wsm/src/vm.rs`.

The private desktop tests use committed Win32 IME messages and taskbar property readback. Physical candidate selection, taskbar clicks, Windows 10 22H2 and Windows on ARM64 remain unverified. This covers the standalone iOS path. System session expansion, SpringBoard and window handoff remain separate. Firmware, IPAs, generated links, build products and captures stay local.

## 2026-12-21T01:21:34+08:00 Phase 5B iOS embedded framework verification

Reproduced the 交路查询 2.5.3 (130) failure with the previous x64 host. System dyld found the embedded framework, but F_ADDFILESIGS_RETURN returned EACCES. Its unencrypted ARM64 library matched all 85 SHA-256 pre-encryption slots in the v0x20500 CodeDirectory. Of the ordinary slots, 53 differed. The host now selects the complete plaintext table for read-only app dylibs with a valid encryption range and zero cryptid when the table is present. It bounds the table between metadata and special slots and verifies every page before registration. The system, runtime and detached verification paths retain ordinary page hashes. No guest files are rewritten.

Added signature tests for partial pages, changed bytes, mixed hashes, invalid offsets, unterminated metadata, wrong image types and encrypted or malformed commands. Rebuilt the x64 host and signature test with Zig 0.14.1. The signed probe, UIKit bridge, rpath library and firmware trampoline passed signature and corruption checks. All four system dyld framework tests passed. The new host rejected a disposable copy of the real framework with the last covered byte changed.

Added the optional `-RoutingIpa` check and [acceptance instructions](docs/phase5b-ios.md#embedded-framework-regression). The test checks the IPA digest, signed byte count, executable mapping, Query to Favorites navigation, reactivation and unchanged installed files. Both the standalone case and combined Calculator, FileManager and routing suite passed on Windows 11 Pro x64 build 26300 with iOS 27.3 (24C69). The combined run retained PID 38200 and HWND 2626908. Favorites and restored PNGs had identical SHA-256. All 14 root tests, both synthetic CLI cases and 26 launcher tests passed. The separate headless capture needed an explicit instruction budget. Networking stayed off, so online queries remain untested. The app, firmware, logs and images remain local.

Fetched origin before integration. The 5B branch matched its upstream at dfd8d66. Neither main at 5350f56 nor wsapple-modules at a8f65c5 contained this signing change. Kept the fix on 5B and left the unrelated main integration separate.

## 2026-12-21T10:27:06+08:00 Phase 4 system boot and on-demand services

Added [wsapple session](session/system/mod.rs) and [the acceptance record](docs/phase4.md). A running app must keep its process and IPC rights when a second app adds a dependency. The coordinator now verifies and locks one volume, starts guest PID 1 before admitting apps and distinguishes catalog entries from live workers. Each worker starts suspended and joins a separate Windows Job before it can spawn children. Startup failures retire the affected tree. Shutdown also waits for descendants before releasing temporary Data, with a bounded wait for Job accounting.

On iOS, combined the UIKit, boot and Home extraction manifests and added the IPSW static trust cache. Fixed the nested checkout's bridge patch application. PID 1 creates the shared Mach kernel and hands the parent a separate endpoint per listener and client, including clients with empty grants. System workers keep private bootstrap pipes. Supervised workers follow the coordinator lifetime and honor explicit limits. The trace checker now matches guest delivery, sender task, transferred rights, reply IDs and the read-only mapping across three independent logs.

On macOS, adapted Dynarmic instruction fetch to WSM's canonical-address ABI, covering XPACI, tagged data pointers, counter reads, extended loads, FJCVTZS and atomic CASP without rewriting guest bytes. Made the spawned worker path explicit for Cargo's current test layout. The core boot barrier observes the bootstrap right and final service images without consuming the first task. Prepared root's temporary directories for deferred preference writes. The coordinator checks launchctl before registering a requested system job and leaves activation to demand.

Built the x64 iNT host with Zig 0.14.1 and cached Unicorn 2.1.4, rebuilt its bridge and ran the suite with a separate build and again with the default build paths. On Windows 11 Pro x64 build 26300, iOS 27.3 (24C69) SpringBoard obtained a live notification port through launchd and received MIG 1123 from notifyd for request 1023. macOS 27.3 (26C62) launched configd, opendirectoryd and notifyd, passed notifyutil state and notification checks, then activated cfprefsd through Mach IPC. Independent defaults and plist reads matched. The standalone firmware regression found the original core PIDs alive after 25 seconds.

The ARM64 editor retained its PID, connection, unsaved UTF-8 draft and two undo levels across successful service expansion, reuse, timeout and a guest breakpoint on both platforms. The iOS editor completed 16 exchanges after one lookup. An ungranted client failed lookup. The suite checked worker exit by Windows handle. Additional live checks covered a second coordinator on a locked volume, invalid input, EOF, trace-free iOS boot, empty grants with no services, temporary volume cleanup and the documented macOS example.

Passed both firmware and firmware-free `./test.ps1 -Suite Phase4` runs, including 15 root unit tests, two synthetic CLI scenarios, 70 WSM library tests, 52 Phase 4 integration tests, 12 VM tests and two iOS trace tests with 12 negative cases. Also passed the two macOS firmware tests, nine bridge tests, 25 iNT SystemRoot tests, 26 WSM loader and IPC tests, the macOS firmware trust check and both real Phase 1 data regressions. Root formatting and strict library and binary Clippy passed. Local firmware, builds and detailed logs remain ignored.

The sessions use the in-tree macOS transport and iNT's pinned IPC bridge. Hardware pointer authentication, full guest shutdown, graphical interaction and window handoff remain outside these checks. iOS still reports missing Jetsam high-watermark and event recording calls. The macOS core profile omits additional services. Windows 10 22H2 and Windows ARM64 remain untested.

## 2026-12-21T11:39:50+08:00 Merge system sessions and iOS windows into main

Merged the three commits through `e0d5b9b` from `codex/phase5b-ios` into `main` at `5350f56`. Retained the workspace, existing suite entry points, the split iNT runtime, the shared IPC crate and the Dynarmic engine location. Moved the boot grant and empty-client restrictions into the shared implementation so the iNT bridge and WSM session daemon use the same kernel. WSM supplies its own core job list to the boot barrier. The shared crate stays independent of the runtime. Added checks for inherited boot and probe settings, retained the IPC-backed Phase 1 test and removed the redundant direct test dependencies.

Kept Quick as the default and routed Phase 4 and Phase 5B through [the guest test runner](integration/guest-apps.ps1). Updated the shortcut, CLI paths and [reproduction steps](docs/phase4.md) for the workspace target directory. The first macOS integration run lost its test executable during boot. A separate probe confirmed both files in the fresh guest's `/private/tmp` disappeared before the boot reply. The test now installs its transient guest after boot, preserving macOS startup behavior.

On Windows 11 Pro x64 build 26300, rebuilt the native iNT host, the IPC bridge and WSM. Verified the local Dynarmic sources byte for byte against all 1,460 files from a fresh preparation using the locked archives. The first full Rust run timed out once in `cross_process_ool_and_forced_exit`. The isolated rerun, Phase 3 suite and two subsequent full workspace runs passed without changing the timeout. The final workspace run passed 308 top-level Rust tests with 18 ignored, plus the two synthetic CLI scenarios. Phase 3 passed 84 tests and the Rust to iNT C ABI RPC, 16 MiB snapshot and partial-page reply. Shared, both live Phase 1 data checks, the firmware-free Phase 4 suite, root formatting and strict WSApple library and binary Clippy passed.

The full Phase 4 suite passed with iOS 27.3 (24C69) and macOS 27.3 (26C62). The iOS editor kept its connection for 16 exchanges. The macOS preferences service started on demand and its saved value agreed with the independent read. Both editors survived a delayed service and a guest breakpoint. The [iOS window suite](docs/phase5b-ios.md) restored Calculator and FileManager, isolated temporary and named environments, and verified Chinese text cancellation and saving. This merge run used the two locally available IPAs. The optional routing IPA, Windows 10 22H2 and ARM64 were not retested. All firmware, binaries, traces and screenshots remain local.

## 2026-12-21T22:40:31+08:00 Network access for standalone iOS windows

Passed an explicit window network mode from both WSApple launchers and the shortcut writer to iNT. The default is off. Loopback permits local services and client enables outbound LAN and internet access with Windows DNS. Reactivating an existing window keeps the running host's original permissions. Updated the local 交路查询 link in place, preserving the container and taskbar identity. Opened that link without tracing on a private desktop and checked the client mode and query form.

Added iNT's trust resource list to iOS IPSW preparation. Updated the local app sysroot from the matching iPhone14,7 24C69 image. Verified the original trustd and launch job, 389 bundle files, 329 certificates and 152 system anchors. A fresh preparation passed the same checks and verified all 87 cache files. No Windows trust settings changed.

Added a [TapLamp regression](integration/ios_window_network.py) for the three modes, invalid input and reactivation in both directions. Added an opt-in [online routing test](docs/phase5b-ios.md#network-checks). Windows 11 x64 and iOS 27.3 returned multiple dated G2 trainsets from a fresh temporary container. Checked the results and trustd replies on both sysroots. The combined Calculator, FileManager and routing suite passed along with 16 WSApple unit tests, two synthetic CLI cases, 26 launcher tests, formatting and strict Clippy for WSApple library and binaries. The station-pair search, widget, Windows 10 and ARM64 remain untested. Local links, firmware, captures and diagnostics stay outside Git.
