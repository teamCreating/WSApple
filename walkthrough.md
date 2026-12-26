# Walkthrough

## 2026-12-26 00:03:49 UTC+08:00 · WSApple Phase 5B GPU 边界审计

复核 `wsm/src/ipc/kernel/display.rs`、`wsm/crates/wsm-vgpu/bridge/lib.rs`、`wsm/crates/wsm-display/src/gpu.rs` 与固定版本的 `target/reims-vgpu`。当前帧仍从共享 IOSurface 复制到宿主 `Vec`，经 `wsm_reims_bgra_v1` 做 CPU upload → Vulkan 私有纹理 blit → CPU readback，再复制进 DXGI upload heap；bridge 和 Direct3D 呈现都是同步等待。该结果确认 Phase 5B 不是 Metal 端到端执行或零 CPU 回读呈现。

新增 `wsm/docs/reims-vgpu.md` 的 Windows 外部纹理能力审计：固定上游版本提供 `GpuDevice::import_d3d11_surface` 与 `GpuDevice::new_exported_surface`，涉及 D3D11 NT 共享句柄及外部队列交接；WSM bridge 尚未暴露这些接口，也未建立 IOSurface 资源生命周期、Direct3D 消费及 Vulkan/Direct3D fence 协议。构建脚本把 pinned 上游取到了 `wsm/target`，但构建在环境缺少 `cargo` 命令时停止，故本次结论来自源码而非新编译或 GPU 运行测试。

工作树另有 `iNT/src/darwin/process.hpp`、`iNT/src/ipc/ports.hpp`、`iNT/src/ipc/ports_session.inc`、`iNT/src/vfs/files.hpp`、`iNT/tests/guest/bootipc.c` 的既存未提交改动，本次未触碰。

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

## 2026-12-20 03:06:50 UTC+08:00 · 修复 Phase 5 图形桥的首次构建检查

在固定的 reims-vgpu 85d71eb 上首次运行 wsm/scripts/build-vgpu.ps1，复现 Unexpected reims-vgpu Cargo.toml。原脚本只写了 37 位对象 ID，原始清单无法进入本地依赖替换分支。用上游文件和本机 git rev-parse HEAD:Cargo.toml 交叉核对，补齐缺少的 ce6。保留锁定提交、补丁后清单及客体资源校验。

用 git hash-object 复算，原始清单为 9d5c63eb330b1509c0022ad7a9a6ce6fe3a1028b，替换两项 metal2vulkan 依赖后为 a829f7afe32f56e49f48f9af9bf33a3577c8d32e。重跑脚本已进入 Cargo 构建。图形测试与指令兼容性结果在后续预研记录中单列。

## 2026-12-20 03:35:00 UTC+08:00 · WSM Phase 5 预研与本机验证

新增 [Phase 5 预研](wsm/docs/phase5-research.md)，从 WSM README 链入。依照路线图分开核对系统服务、网络配置、目录认证、launchctl 和图形登录。对照旧交接记录与当前 OOL 发送快照、跨页内存条目和输入队列实现。给出从稳定画面、双向光标反馈到 UID 501 用户图形作业和正常注销返回的验证顺序。

Windows x64 上执行 ./test.ps1 -Suite WSM，按顶层程序汇总，排除重复的子进程结果后为 237 通过、1 失败、17 忽略。原始组合用例仍在 XPACI 失败。使用 integration/darwin.py 的最小 Mach-O 单独运行 13 条样例，7 条对照正常退出，XPACI、PACGA、LDRAA、FJCVTZS、BLRAA、RETAA 各自在目标 PC 报异常。复跑报告中的脚本得到相同结果。未改运行时或放宽断言。

以项目缓存中的 Rust 1.98.1 和显式 MSVC、SDK 路径构建图形桥，首次及重复构建均成功，生成 DLL 与图形插件。Rust 1.90.0 构建的测试程序另启用 5 项 GPU 测试，全部通过，包含 /bin/testprog 的 321×240 DXGI 首帧。合计 242 通过、1 失败、12 项未运行。Phase 5 文件内 42 通过、8 项未运行。本机未配置 macOS 运行目录，真实固件、键鼠登录与注销待验。已核对 Markdown 本地链接及 PowerShell 语法。

仓库现有 post-commit 钩子在上一次提交时将 origin 的 codex/wsapple-modules 从 643c3dd 推进至 e41a00a。报告仅提交到本地，本次提交单独指定空钩子目录，不更改仓库配置。

## 2026-12-20 14:13:17 UTC+08:00 · 将本地集成分支的默认远端切换到 WSApple

原配置跟踪 wsapple/main，提交钩子固定推送到指向 iNT 的 origin。将原 origin 重命名为 int，原 wsapple 重命名为 origin，保留已有远端跟踪引用。当前 codex/wsapple-modules 在 teamCreating/WSApple 上使用同名分支，避免直接推送到 main。

本地多个工作树共用提交钩子。备份并调整该钩子，让原先跟踪 iNT 的 89 个分支继续推送到 int，集成分支推送到 origin。逐项比对了远端重命名前后的分支跟踪关系。本次配置仅作用于这份本地仓库，保留 iNT 远端既有历史。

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

## 2026-12-20 16:14:58 UTC+08:00 · Phase 5A iOS · 允许 RunningBoard 查询已交付消息的对端身份

原版 runningboardd 会对自己的受限 task name 查询 TASK_AUDIT_TOKEN，然后核验发起请求的服务。复用现有 WSM 交付记录、映像校验和实时版本检查，仅向有已验证映像的 PID 1 直属 root 服务提供已观察到的在世对端的名字。名字上只实现审计身份与 PID 查询，最后一个发送权释放后回收，拒绝任务控制和其他信息。补上同一准入条件下的 mach-task-name 自查。

trust_ports 三组及 Runtime 的 test_task_dyld_info、test_workqueue 通过。build/phase5a-taskname-161005 中原版 runningboardd 成功核验 PID 13、15，SpringBoard 首次向 com.apple.backboard.display.services 请求显示信息。backboardd 注册 HID 通知失败后连续退出，launchd 随后走关机路径，宿主退出 125。尚无首帧或输入证据。

## 2026-12-20 16:17:37 UTC+08:00 · Phase 5A iOS · 同一次系统启动内共享数据卷文件属主

为原版容器服务实现数据卷 fchown。用卷序列号、128 位文件 ID 与创建时间定位文件，在每次启动的共享内存中存放最多 1024 项，重命名保留，重启清空。仅客体 root 可创建记录，非 root 仅能在已有属主和组权限内更新。stat、getattrlist、access 及重复 chmod 使用同一视图。未登记对象延续原有身份，宿主 ACL 和系统卷不变。

test_boot_system_data、test_boot_identity、test_boot_drops_spawn_credentials、SystemBoot、Quick、Shared、固件显示三项、Cache 14 项和 Runtime 两项通过。build/phase5a-owner-161631 中 PID 14 的 16 次 fchown 成功，随后 exit(0)，按需又启动 PID 23。backboardd 仍中止，未完成主屏验收。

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

## 2026-12-20 22:02:32 UTC+08:00 · 跟踪 backboardd 读取数字化器队列的进度

窗口事件唤醒后，仅在同一有效队列的消费位置确实追上写入位置时记录一次 queue-drained。采集器按端口把读取行关联到对应的唤醒，停机或异常后的日志不作证，也不据此宣称 SpringBoard 已处理触摸。没有记录坐标或原始事件。

27 项采集测试、四组端口测试和优化构建通过，跟踪测试看到同端口 wake → drained → wake。上一版串行运行 SystemRoot 和 Cache 46 项原时限测试均通过（147.105 秒）。fullpanel 冷启动在预算结束前累计 7 次真实送显，未观察到 HID 唤醒，SpringBoard 16、36、37 在背光看门狗路径退出。新一轮 withdraw 首个进程的 21 次附带一次性权利的提交失败，正在单独定位。

## 2026-12-20 23:11:23 UTC+08:00 · 保留已经失效的 QuartzCore 栅栏值与同一消息中的完成通知

接续已有宿主改动，在私有 WSM 入队锁内处理远端已经释放、发送方尚未观察到的 COPY_SEND 死名。已知死名由宿主转换。接收端只拿到 MACH_PORT_DEAD，发送方的死名计数不减少，其他描述符照常校验和转移。跟踪失败时记录描述符序号、处置和原因，不转储消息内容。增加混合端口数组、释放后再次发送和一次性回包测试。

旧桥在 trust_ports 第 1932 行复现失败。新桥的 33 项 Rust 测试及新编译的四组端口回归通过。24C69 隔离卷 fencecopy-230615 中，SpringBoard PID 16 第 64049 行开始的前 38 次 0x9c44 均返回成功，backboardd PID 13 收到对应数量的请求。旧日志缺少拒绝原因，无法将上一轮的所有失败都归于死名。主屏、触控和应用切换仍待验收。

## 2026-12-20 23:23:18 UTC+08:00 · 为已验证的 24C69 系统任务提供机型查询

原版 MobileGestalt 请求 hw.target 和 hw.product 时得到 ENOENT。此前 SpringBoard 的背光故障报告还遇到 HWModelStr 为空。根据原版 Restore.plist 与现有静态信任缓存对应的启动配置，为该系统模式的平台镜像提供 D27AP 和 iPhone14,7，同时支持 hw.model 与 hw.machine。常规应用和未知配置保留原来的 arm64，不根据单个 Jetsam 文件猜测硬件。

新编译的 native-memory 测试通过，涵盖名称、数字 OID、结尾空字节、写入拒绝，以及系统模式和机型标志的四种组合。light-232027 采用接线前的宿主单独核查背光，实际机型查询另测。

## 2026-12-20 23:29:45 UTC+08:00 · 为原版 CoreBrightness 建立虚拟背光服务，处理重复撤层

fencecopy-230615 核实 1179 × 2556 的首帧位图、送显和绘制，图像只有顶部锁头和电池。窗口轻触后，backboardd 第 93065 和 93865 行在同一端口唤醒和读空队列。第 48271 行撤下主层后，第 51354 行再次请求撤层被拒。现在只允许相同黑底所属连接以最新令牌提交严格的空层请求。不同连接、额外数据、没有已知黑底或无效的令牌仍拒绝，清空内容不激活输入。此轮两次 SpringBoard 均进入背光看门狗路径，预算到期后宿主返回 125。

原版 CoreBrightness 按单独的 backlight-control 布尔属性枚举设备，然后检查 AppleARMBacklight 类型。仅向获得系统面板送显权限的进程提供虚拟背光和只读亮度参数。light-232027 在读完 IODisplayParameters 后缺少校准表，两次在 0x2308e5a20 访问空表。增加 16.16 定点的标称和面板校准值及单调的五点亮度曲线，以原版缺省的 5、140、400 为虚拟 SDR 面板的锚点。没有操作 Windows 亮度或修改原版框架。

四组端口回归、普通应用 Runtime.test_sysctl、SystemRoot 和 Cache 共 46 项及 27 项采集测试通过。重建 x64 宿主并同步本机默认构建目录。calib-232639 的 backboardd 第 4465、5552、6551 行机型查询成功，第 11223、11224、11235 行完成三种背光属性读取，已越过空指针位置。亮屏完成和主屏操作仍需另行确认。

## 2026-12-20 23:40:16 UTC+08:00 · iOS 5A 记录原版背光初始化与首帧证据

把 backboardd 对同一服务的三次有序读取加入 phase5a 报告，核对 2889 请求布局、返回码、审计身份和生命周期，保留部分完成的行号，避免把无关属性或其他进程拼成一次成功初始化。28 项回归通过。重放 Windows 10 x64 原版 24C69，fencecopy 无读数，light 仅第一项，calib-232639 依次命中工作进程 13 的 11223、11224、11235 行。

calib 中 SpringBoard PID 16 完成启动看门狗，系统日志记录 CoverSheet 显示与空闲熄屏。第一个 1179 × 2556 帧从 scanout 到面板、绘制和 BMP 一致，画面只有锁和电池图标，关闭窗口退出码 0。此前 fencecopy-230615 已观察到真实触摸通知及队列读空，两次测试都不能证明主屏交互或设置生命周期。未将固件、运行日志、数据卷或截图加入版本库。

## 2026-12-20 23:49:11 UTC+08:00 · iOS 5A 用前台 F9 短按驱动独立侧边键 HID 设备

24C69 锁屏空闲后由 SpringBoard 关闭 digitizer，继续向空屏转发触摸会混淆撤层与唤醒。仅在已验证的 backboardd 系统窗口提供独立的内置 Consumer Power 设备。焦点窗口单按 F9 才产生短按。按下和释放以真实时间戳、相同设备 ID 写入两条 Keyboard 记录，在一处发布队尾。切换订阅、焦点、显示代际或关闭窗口时取消未完成按键。清层后须同一连接确认关屏、窗口已绘制对应的空帧，方能接收新的侧键。此改动不改变 Windows 电源，未转发通用键盘事件。

x64 主机构建通过。codesign、pointer、io_digitizer、io_digitizer_event、trust_ports 的默认、service-bootstrap、hybrid-notify 和 boot-statuses 均通过，覆盖双设备并发、环回、只剩一个槽、按键释放、失焦与显示接管。原版 24C69 独立诊断目录 button-234736 中 backboardd PID 13 分别映射触屏和侧边键并完成通知注册，见 3491、3494、3798、3803、4144、4225 行。注册成功尚不能证明唤醒。

## 2026-12-20 23:52:20 UTC+08:00 · iOS 5A 追踪首次设置程序、budd 和 LaunchServices 缓存

新的数据卷必须保留真实的首次设置流程。补上原版 Setup、InputUI、SetupAssistant 与欢迎页资源提取路径。采集器单独核验 budd，按受信 lsd 的成功打开及原子替换记录检查最终文件中的长度前缀路径和应用标识。限定缓存容器、大小、链接与边界，避免把路径文本当作运行结果。

29 项离线回归通过。24C69 button-234736 中，PID 24 的两份库均见 Setup、InputUI、Spotlight 和 Preferences，PID 35 的 budd 镜像/注册见 549、578 行。该轮含 Setup 和 budd，尚未装入新提取的欢迎页字体与动画。SpringBoard PID 15 首次在创建 PassKitUIFoundation 图层时收到 CALayerInvalidGeometry，待核对缺失界面资源。

## 2026-12-20 23:58:49 UTC+08:00 · iOS 5A 分开核对双进程间队列、侧边键和面板电源

原版 SpringBoard 会依次申请 32 KiB 与 144 KiB 共享事件队列。原先将第二次请求当作冲突，导致首次成功也被丢弃。现在按两个进程身份、队列大小序列、独立控制端口与等待线程分别对照。重叠或无法区分的同尺寸交换仍拒绝关联。虚拟侧边键的设备、打开、映射、通知和队列消费单独记录，面板开关只记录实际返回成功的请求。

30 项离线验证通过。重放 24C69 button-234736，PID 15 和 36 均建立两条队列，backboardd PID 13 的启动通知分别在 24186、85135、259449、294629 行。触屏和侧键分别在 4144、4225 行完成通知注册。旧的 fencecopy 样本只有 32 KiB，不补不存在的事件。进程间队列的创建和启动不能证明触摸被 SpringBoard 处理。

## 2026-12-21 00:08:13 UTC+08:00 · iOS 5A 补齐锁屏图形、原版键盘和应用生命周期资源路径

button-234736 中 PKGlyphView 缺少设备图形，设置图层位置时坐标无效。补入 24C69 的 PassKitUIFoundation、LocalAuthenticationPrivateUI、SpringBoardUIServices 及锁屏资源后，glyph-235317 的 PID 16 在 65405、65442 行已打开 Payment_glyph 和 Payment_glyph_phone 两个归档，继续到密码提示界面。此轮在键盘预热的回车键标题字典初始化时异常，未提交新画面。原版 runningboardd 另报缺少 com.apple.frontboard 域的生命周期属性。

按同版固件补充 TextInput、TextInputUI、UIKitCore 键盘文件、英语和多语种包以及 LifecyclePolicy 顶层和 DomainAttributes。两组新增文件分别有 230 和 440 个，与新测试根逐字节核对一致，两份默认键盘字典包含 UI-Cancel。31 项离线回归通过。版本库只记录资源路径、说明和测试，不含固件资产、身份数据或启动日志。

## 2026-12-21 00:12:08 UTC+08:00 · iOS 5A 按原始 D27AP 设备树提供按键类型

从本地 24C69 恢复固件核对 DeviceTree.d27ap.im4p 的 /buttons。MobileGestalt 查询 IODeviceTree:/buttons 的 home-button-type。按原版四字节小端 OSData 返回 2，名称、compatible 和 device_type 均为带终止符的 buttons。这个只读设备树节点独立于显示附加和电源键事件设备。沿用已核验启动映像与静态信任配置的硬件判断，与 hw.model 范围一致。保持 SpringBoard、键盘与锁屏决策由客体处理。

x64 构建通过，默认测试宿主及独立验证宿主已更新。trust_ports 四组通过，覆盖默认关闭、无屏幕、树遍历及重置、缓冲和 OOL 返回、错误平面、同名属性与节点隔离。SystemRoot 与 Cache 共 46 项及 Runtime.test_sysctl 通过。新冷启动 lifecycle-000915 的 runningboardd PID 10 在 1529 和 2102 行成功打开域清单及 com.apple.frontboard.plist。仍需验证原版应用激活和交互。

## 2026-12-21 00:23:51 UTC+08:00 · iOS 5A 同步导出接收权之后新取得的本地发送权

lifecycle-000915 的原版 SpringBoard PID 16、backboardd PID 13 都已读到 home-button-type。InputUI PID 31 经 RunningBoard 启动并建立键盘连接，但保存 XPC 端点时在 5711 行返回 0x1000000a。SpringBoard 74077 行也出现传输层拒绝。两条原日志均未暴露描述符名称，不能仅凭错误码断定来源。

用旧版端口夹具复现。先导出只有接收权的端口，再通过 insert_right 或本地消息取得发送权，后续跨进程复制被 WSM 拒绝。现在仅对系统任务已核对的本地发送权，在 WSM 仍持同一接收权时临时同步一次。超时、失败和排队均释放，重试重新核对快照。接收权移交后根据剩余发送引用保留或关闭别名。未放宽服务授权或无效名称校验。x64 主机构建成功，四组端口回归通过。镜像验证使用独立的 mirror-002329 目录。

## 2026-12-21 00:30:40 UTC+08:00 · WSApple Phase 5A · 本地队列持有接收权时的发送引用

- 本地消息排队期间 MOVE_RECEIVE 暂时移走了接收权，原任务保有的发送引用仍有效。共享发送仅在能核实本地队列和已有引用时临时建立 WSM 发送引用，继续排除远端接收方和失效队列。
- 新回归先复现原有拒绝，再确认 COPY_SEND 可到达相同远端别名，且无法提前取回接收权。四组 trust_ports 和 x64 宿主编译通过。
- 独立核对上一版 15ab5e4 的 24C69 启动记录。InputUI 的 500、536、1728 字节消息已送达，runningboardd 向 SpringBoard 回复时涉及的只读任务名仍被拒绝。此轮未验证新加的本地排队分支在固件中触发。

## 2026-12-21 00:37:09 UTC+08:00 · iOS 5A · RunningBoard 向已见同一进程的服务复制只读任务名

- 在 System Mode 下只对经引导信任验证、由 PID 1 启动、具有对应平台签名、路径和 root 身份的 runningboardd 开启复制。只接受已有引用的 COPY_SEND。受限任务名仍然只能做 PID 和审计查询。
- 发送方和接收方必须分别完整接收过同一目标的消息。WSM 传递 20 字节宿主快照，恢复描述符时保持原始发送方的审计尾部，目标未见、已退出或更换镜像时留下失效名称。复制完成前不安装引用。保存原始任务号，防止重复 PID 和相同审计字段复活旧名。阻塞重试时重新核对引用与身份。
- 三进程回归覆盖未授权服务、MOVE 拒绝、短接收、附带内存映射失败、一次性回复、去引用、exec 和重用完全相同的身份。四组 trust_ports 通过，x64 宿主编译通过，仍有既有的 Frame 初始化警告。
- 转发初版实跑 24C69 的 broker-003402。PID 10 第 7476 行成功发出 332 字节回复，PID 16 第 13055 行确认 PID 31、版本 51 有效。该次实跑未含后来补上的任务号复用防护，后者由独立回归验证。

## 2026-12-21 00:47:34 UTC+08:00 · iOS 5A · 支持图标服务的只读共享内存请求

- 在 broker-003402 中，iconservicesagent 为 Setup 图标构造 XPC 回复时，申请从页边界开始的 0xc70 字节只读共享内存，权限 0x400041。原实现以长度没有按页对齐为由返回 KERN_INVALID_ARGUMENT，随后原版进程停止。
- 对 VM_SHARE、VM_PROT_IS_MASK 和 READ 的这一组合，按实际页粒度复用现有实时只读映射。逐页检查原始权限，保留写保护、源地址对齐和映射范围限制。同页剩余字节与现有只读共享方式一致，对接收方可见。
- 重新构建 arm64 bootipc，旧宿主复现失败。新 x64 宿主通过 bootstrap 与 registered 两个跨进程用例，涵盖页尾写入可见、拒绝写权限升级和拒绝跨越下一页。

## 2026-12-21 00:48:18 UTC+08:00 · iOS 5A · 识别应用启动类型并验证 Sandbox 参数布局

- broker-003402 的 launchd 由 RunningBoard 请求启动原版 Setup，多次遇到 spawn-launch=3、spawn-type=0x100，首个请求在启动日志 57156 行。依照 Apple 公开 XNU 的 cs_blobs.h、spawn_internal.h 和 24C69 libsystem_sandbox 的 setter 布局，分别处理应用和系统服务的参数，不把两种签名约束混在一起。
- 仅解析 APP_DEFAULT、非替换、无附加安全和崩溃标志的应用请求。识别 MacHeader、144 字节策略项和 0x450 字节 Sandbox 结构。检查边界、长度、字符串和终止符，忽略未初始化尾部。记录可打印策略名、配置名和容器类别及长度，不记录容器值和原始策略数据。应用实际生成仍返回 ENOTSUP，待核对与签名一致的启动条件。
- 新的布局与拒绝测试通过，codesign 检查 13 个签名页及损坏副本。x64 编译、sysctl 和 46 项 SystemRoot / Cache 回归通过。

## 2026-12-21 01:02:15 UTC+08:00 · iOS 5A · 核对前台应用的启动约束、签名与原版数据容器

- 在 apptrace-004619 中，原版 launchd 第 106532 行给 Setup 提交 APP_DEFAULT、前台角色、移动用户 persona、两个 MAC 策略和应用数据容器。按 24C69 libsystem_kernel 的 setter 核对默认 CPU 监控、按需文件及遥测字段。虚拟卷只有本地文件，不向 Windows 发送遥测。图标服务的三次 0xc70 只读请求均已成功。SpringBoard 当时仍在 Setup 启动失败后退出，未形成有效首帧。
- 只允许受信 launchd 直接以 501 用户、有效 persona 和原有引导端口发起此类请求。核对用户组，逐层解析 AMFI 的单项 signing-identifier 约束。拒绝额外谓词和不识别的 Sandbox 配置。容器路径须为规范 UUID，并通过客体文件系统读取 MCM 元数据，核对顶层应用标识和数据容器类别；若提供 HOME，必须指向同一容器。
- 只在现有 D27AP 24C69 启动信任配置下接受已核对的两份原版应用。对照固定路径、CodeDirectory 标识、页签名、CDHash、静态信任类别和受验证的签名槽，两次验证映像。未将类别 14 泛化到其他程序。工作进程能发布受验证的同级身份，普通 exec 清除应用标记，未授予服务代理、启动器或显示发布权。
- x64 编译、签名及损坏样例、sysctl、46 项 SystemRoot / Cache、31 项证据回归均通过。四份 24C69 实际容器元数据逐一验证自身标识并拒绝错误标识。新启动路径的固件结果待单独核对。

## 2026-12-21 01:15:07 UTC+08:00 · iOS 5A · 在工作循环的 ESTALE 回执中返回最新状态

- application-010031 的 backboardd 第 25125 行开始在同一工作循环的删除操作上重复收到错误 70，SpringBoard 正等待原版 QuartzCore 回复。对照 [XNU 的 EV_EXTIDX_WL_VALUE](https://github.com/apple-oss-distributions/xnu/blob/main/bsd/sys/event_private.h#L256-L261) 和 [工作循环处理](https://github.com/apple-oss-distributions/xnu/blob/main/bsd/kern/kern_event.c#L1999-L2003)，原先只在宿主比较了状态，客体回执始终包含旧值。
- 仍按原掩码判定过期，读取成功才向回执写入完整 64 位状态。保留 ESTALE 和 IGNORE_ESTALE、EFAULT 以及未成功删除时的注册项。处理工作循环线程请求、同步等待和同步 IPC，其他过滤器仍只修改局部副本。
- ARM64 客体在删除操作前改变状态，并要求同一工作线程以回执中的完整字重试。旧宿主以 50 退出，新宿主连续两次通过 Runtime.test_workqueue 的 7 个探针。application-010446 是前一个宿主的独立重试，不作为该修复的固件验收。

## 2026-12-21 01:25:46 UTC+08:00 · iOS 5A · 核对 UIKit 应用启动和 Wi-Fi 页面资源

启动报告新增 applications，联合核对 launchd 动态作业、应用标识、PID、移动用户、受信任原版镜像和 dyld 记录，区分创建失败与已经启动。application-010446 原日志回放核实 Setup PID 38 和 40，未把启动当成进入主屏。RunningBoard 首次查询任务名失败并要求移除作业。PID 40 在 Wi-Fi 表格单元路径异常，固件清单补入 WiFiKitUI.framework，已在本地对照 D27AP 24C69 核验 12 个资源文件（含两个 nib），不提交固件。33 项离线测试通过。本轮窗口返回 0 并核实 1179×2556 非纯色扫描帧，两次 F9 的事件队列都被读取，第一次之后熄屏，尚未核实再次亮屏、主屏及设置切换。

## 2026-12-21 01:36:15 UTC+08:00 · iOS 5A · 在应用首次发消息前提供受限的任务名

原版 runningboardd 在应用首次发消息前会查询任务名。现在通过 24C69 路径、应用签名、容器与移动账户校验后，由 launchd 成功创建挂起工作进程并向 WSM 标记其完整身份，再按客体要求放行。查询者须是经核对固件、路径、CDHash 和身份的已发布 root runningboardd，私有桥额外检查 xpcproxy 首次换入的服务。限同一父任务、初始应用及当前审计代数，只给本地 PID 和审计查询。签名、凭证、转发仍以收到真实消息为前提。部分 OOL 映射失败不会取消已有的独立查询权；任一端换入新镜像、退出或 PID 复用拒绝旧授权。

私有桥 35 项完整 Rust 测试、trust_ports 四组（含消息部分投递失败）、Runtime 的 sysctl 和工作队列、SystemRoot 与 Cache 共 46 项均通过。x64 编译保留既有的 imeCaret 聚合初始化和 WinSock 头文件顺序警告。foreground-013145 冷启动已核实原版 PID 10 启用查询，当前仍需核对实际应用、合成和输入。该轮宿主编译在部分投递边界补丁之前，该边界已用重新构建的 C++ 端口回归覆盖。

## 2026-12-21 01:43:46 UTC+08:00 · iOS 5A · 在有效的一次性回信中返回前台任务名

foreground-013145 的原版 Setup 只启动一个实例（37/60），首次前台查询两次成功。原版 runningboardd（10/22）向 SpringBoard 回复 332 字节时因尚未直接收过应用消息而拒绝 COPY_SEND，导致 libxpc 异常，重启后的服务（39/64）才完成转交。Setup 已打开 Wi-Fi 表格布局、提交 CA 消息且没有再次触发上次异常，关闭窗口时尚无可采集帧，宿主按预期报 125。观察到服务查找重试，原因继续排查。

对完整收件成功、消息头自带的一次性回复权记录发件人的真实 WSM 任务号和审计身份。只允许已获授权的 RunningBoard 在回信时使用仍有效的前台授权，重新核对请求者，接收端仍须独立看到应用发出的消息。未观察、普通发送、描述符回调权、部分投递、重复使用、请求者换镜像均有独立回归。trust_ports 四组、Runtime 的 sysctl 和工作队列、SystemRoot 与 Cache 共 46 项通过。

## 2026-12-21 01:46:44 UTC+08:00 · iOS 5A · 核对首次启动所需的按需服务

foreground-013145 中 Setup 与 SpringBoard 分别持续查询 com.apple.dmd 和 com.apple.sleepd.sleepserver，两个作业的可执行文件都不在测试根。按合并 launchd 原始作业补充 usr/libexec/dmd、SleepDaemon.framework 的路径和证据检查。仅在本地从同版 24C69 D27AP IPSW 提取并逐项比对 5 个文件，沿用原有签名、凭据、禁网和独立新卷。once-014326 启动后确认原版 sleepd PID 17 从 xpcproxy 换入，审计代数 18 到 27，移动账户和 dyld 登记通过；仍须核查实际消息和界面。更新离线回归，33 项通过。为避免耗尽系统盘，本轮起证据保存在 D:/WSApple-iUWP-5A 下。

## 2026-12-21 02:01:24 UTC+08:00 · iOS 5A · 补全原版 dmd 的 CoreData 模型资源清单

once-014326 已证实初始 runningboardd 发往 SpringBoard 的 332 字节回信在首次应用消息前成功，接收方此时尚无直接应用观察，首次拿到失效名称。sleepd 17/27 正常回送消息。dmd 41/67 等重复在 CoreData 初始化模型时收到空 URL；对应原版代码从 DeviceManagement.framework 取 DMDEffectivePolicies.momd，另一个静态引用为 DMDConfigurationDatabaseModel.momd。补全三个目录清单，从本地 D27AP IPSW 分别提取并比对 10 个文件。两份 VersionInfo 均按 VersionHashes 和 VersionChecksums 的唯一模型名匹配原版 .mom，核实为可解析的 NSKeyedArchiver。未写管理配置或模拟返回值。33 项离线测试通过。关窗前仍在等待首帧，宿主返回 125。

## 2026-12-21 02:05:14 UTC+08:00 · iOS 5A · 核验 SpringBoard 收到的首次前台应用任务名

once-014326 的 SpringBoard L77584 接到原版 RunningBoard 的一次性回信时，首条应用消息要到 L78171 才送达。新增 24C69 SpringBoard 只读接收角色，限定签名 CDHash、标识、路径、移动账户、当前镜像和已发布的直接系统服务。由 WSM 在实际投递时验证请求方、服务与前台应用三者的任务号、审计版本、同父关系、双向通信和现行授权，完整写回后才授予局部只读名称。使用前重新核验。普通进程仍需独立收件。未获应用自身消息时不能查询签名、枚举 PID 或继续转交。更换镜像或进程退出后对应的初始授权失效。

36 项 Rust 完整测试、四组 C++ 端口回归、sysctl 和工作队列、46 项 SystemRoot 与 Cache 均通过。已在 receiver-020341 核实 PID 16 与 PID 10 两端启用，首次应用回信和实际可见画面待核对。本轮过往诊断构建的 34 个 PDB 已移至 D:/WSApple-iUWP-5A/symbols-20261221-0202 并逐项核对哈希，保留原始工作进程日志。

## 2026-12-21 02:20:42 UTC+08:00 · iOS 5A · 关联应用首次任务名回复与真实直接通信

采集器复用进程日志扫描，在已验证 SpringBoard、runningboardd 和前台应用的镜像及代数内匹配任务号、发送和接收、应用首条审计消息。仅在证据一致时写入 firstTaskNameReply。两处行号都来自 SpringBoard 日志，后续成功不能覆盖首次失败。对 once-014326 和 receiver-020341 独立回放，分别得到 77584/false/78171 和 75749/true/76342。后者确证 dmd 在 2381、4429 行打开两份原版 CoreData 模型并与 Setup 通信，未再反复崩溃。应用仍注销了远端渲染客户端，该轮无可验证首帧，关窗后返回 125。已记录到实施状态。Quick、Shared 和 SystemBoot 六组（含离线取证正反例）通过。

## 2026-12-21 02:33:09 UTC+08:00 · iOS 5A · 补充首次窗口和场景框架资源

scene-021511 的禁网独立卷中，Setup 反复查找 SetupAssistantUI.framework，SpringBoard 也多次访问 MaterialKit.framework、ShellSceneKit.framework。补到按路径提取的固件清单。用原版 24C69 D27AP 恢复包提取并逐一比对 8 个文件，含 SetupAssistantUI 的 Localizable、Pearl 字符串表和 MaterialKit 的材质资源。98 项清单无重复，测试根已有此次新增三项。既有的 Spotlight、Preferences 与 SpringBoardHome 的 en.lproj 在该测试根中仍无单独目录。

本地只读调用跟踪核对了 Setup 第 13445 行 makeKeyAndVisible 建立的远程上下文和第 17896 行 UIKit 收到场景销毁回调后的释放路径。窗口有真实电池图标，第 771265 行与主机第 65215 行确认 1179×2556 的首帧，关窗返回 0。尚未见到可交互的设置助理或主屏。诊断代码、固件和日志保留在本地。

## 2026-12-21 02:40:38 UTC+08:00 · iOS 5A · 将原版应用的图形提交和注销与 backboardd 收件对应

仅在应用和 backboardd 镜像与审计身份明确、两侧各自端口一致、完整消息序列和字节数匹配时，保存 9c42 提交的收发行号及可选的 9d0b 记录。遇到混杂、超限或不一致时省略，保持图形通讯与界面可用性分开。34 项离线单测通过。once、receiver 日志各有 5 笔可配对提交，scene-021511 有 6 笔，最后的销毁消息在 38 第 17897 行和 13 第 732199 行。

利用本地临时 ARM64 测试程序调用同版客体 libcompression 的 compression_decode_buffer，读取该次新卷的诊断记录。FrontBoard 明确记录 PID 38 的 scene-create watchdog transgression，实际墙钟限额为 9.38 秒。其后的 process-launch 超时单独发生。此前仅凭图形日志和进程仍存活未能识别这个原因。所有原始固件及运行数据保留在本机。

## 2026-12-21 02:56:26 UTC+08:00 · iOS 5A · 支持禁网冷启动时的统一客体时钟

invalidate-023328 确实读取了新增的 SetupAssistantUI、MaterialKit 和 ShellSceneKit 清单。Setup 第 13496 行进入连接失效清理，第 17148 行撤销远程上下文。诊断卷记录原版 scene-create 看门狗耗尽剩余 6.87 秒，关窗无首帧，宿主 125。另一实时基线剩余 9.38 秒。选择提供显式 --boot-clock-divisor 1 到 64，以便在不同翻译开销下验证整棵启动树。默认 1，超过 1 限禁网。只在启动时采样日历锚点，通过启动结构传给各工作进程，客体程序、看门狗和系统设定保持原样。

统一换算 Mach 时钟、日历、进程创建时刻、HID 时间戳、工作队列和客体等待。保持原有主机事件轮询、文件元数据、运行与关窗预算。同步发送最长等待受执行截止时间限制，锁冲突重试同样检查截止时间。测试覆盖超长等待饱和、定时器到期、无效参数，以及原生 ARM64 测试程序在父子进程采样的时间连续性。子进程的标准输出可能先刷新，按显式样本编号复核。

本机 x64 运行 4 组端口、文件锁、3 组运行时、48 项 SystemRoot 与 Cache、36 项采集器、6 组 SystemBoot、3 组 Quick 和双宿主 Shared 全通过。四倍慢速冷启动 clock4-024734 使用加上同步等待预算保护前的同一时钟实现，待核对实际场景及画面。

## 2026-12-21 03:08:45 UTC+08:00 · iOS 5A · 核对阻塞后重发的 QuartzCore 提交

clock4-024734 首次收到有效任务名在 SpringBoard 第 72806 行，早于应用首条审计消息 73518。Setup 的 70 条相关日志中包含两条等待记录。识别 60 字节的普通提交，跟踪 72 字节等候消息、同端口重发及原线程恢复，接收端对照已登记的互斥锁和同源的相邻收件。单端口限额调整为 128，不能核对的记录仍然省略。36 项离线单测通过，整份日志回放核实 68 次发送和接收。客户端 24199 行请求注销，但服务端先释放了端口，没有收到对应 9d0b，故报告不记双端注销。

这轮 24C69 独立诊断卷使用四倍慢速时钟并停用缺文件的作业。已解出的原版日志记录 PID 38 从前台转到后台、随后挂起，未再见此前的场景创建超时。面板 209164 行及启动日志 62280/62283 行验证首帧，F9 两次按键在 233457/242165 行先关电再上电，251264 行至至少 280398 行恢复送显。只有电池图标或黑屏，未证实主屏。关窗返回 0。

## 2026-12-21 03:10:50 UTC+08:00 · iOS 5A · 为已绘制且有焦点的系统窗口提供底边上滑快捷键

实机 NVIDIA 覆盖层拦截鼠标拖动。增加仅对系统窗口生效的 F8 短按，复用 PointerQueue 的完整 350 毫秒轨迹和原有 HID 投递通道，不改变宿主桌面的其他应用或覆盖层设置。仅在已绘制的有效表面和同一触摸订阅内发布，不接受修饰键、自动重复、已关闭面板、已有触点或积压消息。焦点丢失及画面代际变化取消未完成的操作，不直接修改锁屏、激活状态或应用状态。

本机新宿主已放入本地 iNT/build。运行指针、触屏设备和事件布局测试、三组运行时、时钟与真实面板三项定向测试以及 36 项采集器单测通过。已分别记录默认时间和慢速时间的画面边界。swipe-030747 正在用新构建验证原版工作进程对实际输入的反应。

## 2026-12-21 03:28:14 UTC+08:00 · iOS 5A · 保存 SplashBoard 默认场景的快照目录

clock4-024734 的 SpringBoard 在第 94761 行已建好 Snapshots，随后创建 sceneID:com.apple.purplebuddy-default 及打开 PNG 均得到 EACCES。系统数据卷按分量识别含点的默认场景标识，在 UTF-16 宿主名中将限定位置的冒号换成 U+F03A。按分量处理使父目录改名后仍能反向枚举。保留目录描述符和 F_GETPATH 中的客体拼写，拒绝直接提交保留字符、场景短名及其他含冒号的路径。普通应用、固件和 NT 最终分量检查保持原有规则。

新增 ARM64 boot.c 在原宿主上重现返回 128，在 049AAC2A 的 x64 构建上通过 SystemRoot.test_boot_system_data，确认重命名、相对打开、两种目录枚举和宿主实存内容。独立 mutations 回归通过，包含应用卷拒绝、附加数据流拒绝和场景目录删除。这里验证的是文件操作，尚需用真实 SpringBoard 检查合成结果。

## 2026-12-21 03:28:55 UTC+08:00 · iOS 5A · 统一一次性回复目的端在发送前死亡的错误

swipe-030747 的进程路径复核为旧 clock 宿主。这轮有两次送显、窗口首帧及关窗退出 0，但不用于判断 F8。Setup 第 23696 行向 11b03 回复 XPC 时收到 0x1000000a，随即在 libxpc 断点退出。SpringBoard 第 95392 行已销毁对应接收端。对照 clock4-024734 第 94811 和 94824 行，成功顺序是先收件再销毁。

WSM 在发送时发现目的端已消失会返回 MACH_SEND_INVALID_DEST。iNT 若先处理死亡通知，会从一次性权限表删除该名字，随后被当成权限错误。仅对 MOVE_SEND_ONCE 目的端已转为 dead name 的情形与 WSM 对齐，保留引用计数，未知名、已消费名和错误描述符仍拒绝。增加本地、跨进程传递描述符后销毁接收端的回归。四种 trust_ports 模式和文件锁测试通过。e4d8ab0 的 SystemRoot 与 Cache 48 项及采集器 36 项全部通过。

## 2026-12-21 03:35:24 UTC+08:00 · iOS 5A · 补齐锁屏和场景托管框架的资源

gesture-031733 在 phase5a-swipe 宿主上验证 1179 × 2556 首帧与窗口绘制。SpringBoard 第 8249、8945、9008 和 9080 行分别查找 SceneHosting、CoverSheetKit、BacklightServicesHost 和 SystemStatus 失败。补入这四个原版目录的顶层文件。用本地 D27AP 24C69 包提取并逐个比对 8 个文件，含锁屏资源表、背光配置和包清单。固件和运行数据留在本机。

这一轮的 F8 见启动日志 62961，backboardd 294699 唤醒、296267 读空。SpringBoard 96533 至 96974 同源审计来自 13/v24，两端口 7303 与 13d03 均有通知。Setup 在手势前已于 23432 行向失效接收端回复失败，仍是修复前的构建。第五次送显后撤层，未看到主屏，关窗退出 0。重复撤层还有 345 次拒绝。cover-033443 已显式选用含快照和端口修复的 31C521E3 宿主与新增资源。

## 2026-12-21 03:40:50 UTC+08:00 · iOS 5A · 识别撤下主图层时的时间戳与有限标志

gesture-031733 的像素提交 1 至 5 均成功，token 6 撤层后又有 345 次 1/1 掩码的空表面请求遭拒。复核同版 IOMobileFramebuffer 的 SwapBegin、SwapSetLayer 和 SwapSetTimestamps。即使图层为空，仍可填入七个 64 位时间戳、0x19c 的 0 到 7 模式及七处单字节布尔标志。只在重复撤下主图层的原模板内接纳这些字段，不将它们解释为指针、事件或权限。保留相同黑底、连接、令牌、空几何和全层清空的检查。跟踪仅显示时间戳是否存在和至多十二个非零字段的偏移，供复核实际负载。

四组真实私有桥端口测试及文件锁回归通过，覆盖各标志越界、时间戳之后的首个字节、未知字段、其他连接、错误令牌和空帧不恢复输入。待原版回放确认具体触发字段。前一构建 31C521E3 的 3 组运行时、48 项 SystemRoot 与 Cache、36 项采集器、6 组 SystemBoot、3 组 Quick 和 Shared 均通过。本轮另将 17 份本地调试符号移至 D 盘独立证据目录，逐一核对摘要。

## 2026-12-21 03:55:07 UTC+08:00 · iOS 5A · 让 UIKit 读取 D27 的触摸时间配置

cover-033443 核实 Setup 第 23788 行向已失效接收方回复得到 0x10000003，进程继续至 24139 行发送 9d0b。F8 后 backboardd 213951 行唤醒、215296 行读空。SpringBoard 在第 97209 行查询 hw.targettype 失败并在 97235 行中止。前一轮 gesture-031733 第 96941 行有同样错误。复核 24C69 UIKitCore 的触摸输入调用链，查询失败会中止，成功时按机型族和输入类型读取 EventTimingProfiles。该轮窗口虽正常退出，未验证交互或快照。

仅在 D27AP 系统模式提供只读 hw.targettype=D27，保留 hw.target=D27AP。用本地固件核实并加入 D27.Touch.plist 与 D27.Default.plist 所在目录。测试首次误将动态 OID 视作两个字，现按实际一个字核对，Windows 原生内存测试通过，包含名称转编号、两种读取、拒绝写入，以及通用设备、应用模式不提供该键。已使用 2F4E91E8 宿主启动 touch-035137，等待真实触摸。

## 2026-12-21 03:55:21 UTC+08:00 · iOS 5A · 从 D27AP 设备树提供原版素材选择信息

gesture-031733 的 CoreUI 参数含 ArtworkDeviceScaleFactor = 0。复核本地 DeviceTree.d27ap.im4p 和 MobileGestalt 读取路径，在 D27AP 的只读 IODeviceTree:/product 上提供机型类别、素材子类型 2532、倍率 3、动态显示模式、P3 色域和 APPLE8 图形特性集。只提供明确核对过的 OSData，不添加身份信息。保留面板像素尺寸，实际点倍率需在客体另行核对。

直接和递归迭代、无屏设备、重置、按路径取名与类、缓冲区及带外数据均已回归，包含普通设备隔离和错误平面拒绝。四组 trust_ports 及文件锁测试通过。该节点未进入已运行的 touch-035137 构建。

## 2026-12-21 03:58:19 UTC+08:00 · iOS 5A · 向 MobileGestalt 报告已选面板的倍率和点密度

gesture-031733 的 MobileGestaltHelper 在第 3326 行读取尺寸，下一行的 IOMobileFramebufferGetDotPitch 返回不支持。原版 FBS currentMode 报告 589.5×1278 点。24C69 以 IODeviceTree:/chosen 的四字节 display-scale 和 framebuffer 选择器 28 的标量输出参与屏幕分类。核实 1170×2532 与 1179×2556 的纵向三倍模式都在表中采用 460。仅 D27AP 以及对应的两档明确配置提供这两个字段，保持原有的面板像素来源。只有有效选择才提供运行时倍率，不把设备树中的启动前零占位作为固定倍率。

设备树迭代列表改为首项加后续项，兼容 HID 列表与树的递归顺序。四种 trust_ports 和文件锁回归通过，覆盖已知尺寸、不匹配尺寸和倍率、通用模式、错误标量容量和属性的 OSData 布局。现有 touch-035137 启动未包含该更改，需要另行观察 MobileGestalt 和 FBS。

## 2026-12-21 04:09:43 UTC+08:00 · iOS 5A · 核对上滑、读空、撤层和唤醒后的实际输入

touch-035137 的宿主为 2F4E91E8。首次和第二次 F8 在启动日志 64520 和 64979 行，backboardd 分别在 180361 至 181981 和 194031 至 195086 行唤醒并读空。SpringBoard 97955 行成功读取 hw.targettype，97957 行打开 D27.Touch.plist。客体锁屏日志出现位置 295.0、1271.5 及 bottom inset。98188 和 98189 行建立快照场景目录和 PNG，随后要求保护类别 2 被拒，98689 行客体删除该文件。不能声称已保存快照。

F9 在 211851 和 221225 行关电再上电，231369 行恢复送显。第三次 F8 在启动日志 68638 行，backboardd 233887 至 235048 行读队列，235483 和 235649 行继续送显。SpringBoard、Setup 和 backboardd 保持运行直至关窗，报告证实首帧，退出码 0。仍仅见顶部电池或黑屏，未进入主屏。

211186 行真实首次撤层除了时间戳还在 0x48 偏移有数据。核对原版 SwapDebugInfo 的第二个 64 位字，QuartzCore 拆下空图层时可能设置位 0x20、8、4 和 2。相同连接重复撤层时只准这四位，保留其他字段检查。日志不能推断该次具体取值。四组端口和文件锁回归通过，覆盖高位、邻接字和未知掩码。另将本次生成的 10 个符号文件移至 D 盘独立目录并复核哈希。

## 2026-12-21 04:24:18 UTC+08:00 · iOS 5A · 记录 D27 真机配置和窗口复测方法

- 补齐 24C69 独立新卷的诊断命令、点尺寸与像素尺寸的分开核对方法、首次触摸读取配置的检查步骤。保留 4 倍时间与缺失作业筛选的限制。
- touch-035137 完成三次触摸队列排空、实际边缘触点、关屏再点亮和关窗。d27-040553 中原版 FrontBoard 已报 390 × 844 点、3 倍，backboardd 进程 13 首帧和宿主绘制均为 1170 × 2532。Setup 进程 38 继续发送 9d0b，首帧仍然黑屏。
- 把 SpringBoard 进程 15 第 85980 行起连续失败的全屏 IOSurface 创建单列为待查问题。实际收到触点、提交帧和用户能看到并操作设置助理要分开判定。

## 2026-12-21 04:31:23 UTC+08:00 · iOS 5A · 允许原版 QuartzCore 的 w30r 中间表面

- d27-040553 中 PID 15 六次申请 1170 × 2532、行距 4864、分配 12320768 字节的全屏表面均被拒绝，PID 13 自己创建的送显表面则是 BGRA。原版 24C69 CoreVideo 把 0x77333072 注册为 kCVPixelFormatType_30RGBLEPackedWideGamut。
- 在线性私有单平面布局中允许这一个四字节格式，跨任务传输保留原始格式和数据。保留分配、跨度、共享大小、引用、独占锁和未知键检查。窗口只接收 BGRA，避免误读十位分量。
- 用记录到的 392 字节请求形状核对布局。通过真实 2865 入口验证等尺寸 w30r 拒绝直接送显、原 BGRA 事务仍可完成。两种格式均走创建、跨进程 WSM 导入、读写、互斥和释放。四组 trust_ports 和文件锁测试通过，x64 构建 SHA-256 以 2E8B236B 开头。此前 D27 对照组关窗返回 0，仅确认电池图标、送显和上滑事件，不能据此判定设置或主屏可用。

## 2026-12-21 04:39:36 UTC+08:00 · iOS 5A · 支持图形客户端直接创建一次性完成端口

- d27-040553 的 Setup 第 23309 行向 QuartzCore 发送 68 字节 0x9d09 时，端口描述符 21 被 iNT 拒绝。WSM 传输层已有 MAKE_SEND_ONCE 语义，之前 iNT 只在处理已有本地一次性别名时使用这条路径。
- 限定为系统传输，复用 exportPort 对接收权和挂起发送的检查。成功排队时由 WSM 构造独立的一次性权利，不消耗本地已有别名，不授予普通发送权或额外任务身份。
- 使用两端启动服务实测原请求形状、重复回复、释放通知、短收处置、同包同接收端的两份独立权利和后续描述符无效时整包回滚。四组 trust_ports 均通过，原版 Setup 实测待冷启动核对。

## 2026-12-21 04:41:05 UTC+08:00 · iOS 5A · 收集原版配置服务和系统自带的默认限制

- d27-040553 中 SpringBoard 查询 com.apple.managedconfiguration.profiled.public 18 次，Setup 查询 12 次。SpringBoard 读取 ManagedConfiguration.framework/defaultRestrictions.plist 也返回路径不存在。核对 24C69 合并作业，其受管配置服务由 mobile 账户按需启动。
- 诊断提取清单增加 usr/libexec/profiled 和 ManagedConfiguration.framework 的直属文件。记录该服务真实镜像和代理的验证结果，保留原版限制配置及客体本身的决定。未修改服务启动策略、默认配置、激活状态或用户选择。另查到 PosterBoard 声明应用沙盒，不套用 Setup 的启动策略。
- 同版 D27 固件暂存 18 个文件，包含默认配置和可执行文件，未纳入 Git。36 项离线 5A 测试通过，包括服务标签到镜像的对应及资源目录检查。为保留系统盘余量，对本次较早启动中 44 份超过 2 MiB 的诊断日志启用 NTFS 文件压缩，前后哈希一致且路径不变。

## 2026-12-21 04:59:09 UTC+08:00 · iOS 5A · 复核新面板上的图层提交证据

- wide-043108 中进程 16 在第 86144、86292、90097 行创建全屏 w30r 成功。进程 13 在 313921、315054 等行接收 12353536 字节的共享表面。宿主第 55777 行收到 1170 × 2532 首帧，触摸两次入队并读空，正常关窗退出 0。实际画面仍只有电池，未通过主屏或交互验收。
- 收件记录会和另一线程从锁等待恢复的结果写在同一行。对 92 字节的提交核对 ulock_wait2 操作、当前未完成等待、线程号及返回值。对 psynch_mutexwait 按线程编号解析持有者，仍要求等待者和票号逐项一致。保留 Mach 返回码、独立端口、完整审计身份及整组按序字节数检查。
- 加入对无等待、已恢复、错误线程与状态码的反例。36 项离线测试通过。原始日志回放已逐笔配对 68 次提交，含 Setup 第 15383 行到 backboardd 第 297607 行。新宿主 5F8C1886 已通过 3 项 Runtime、48 项 SystemRoot/Cache、6 项 SystemBoot、Shared 和 3 项 Quick。另在 managed-044932 确认 profiled 进程 36 经 xpcproxy 换入并打开原版默认限制文件，SpringBoard 收到了两条回复。

## 2026-12-21 05:14:22 UTC+08:00 · iOS 5A · 慢速时钟下保持原有上滑时长

- 之前 F8 只留出 350 毫秒宿主时间，输入设备换算成客体时间后，4 倍时仅 87.5 毫秒，12 倍时约 29 毫秒。启动窗口现按共享时钟倍率预留完整的 350 毫秒客体轨迹。画面、订阅和上一触点都必须留出足够的实际时间，不使用将来时间戳。F8 按键本身仍按宿主时间限制一秒。
- 保持默认倍率、应用模式、物理指针和侧键路径。指针测试覆盖默认值以及 4、12、64 倍时过早释放、稳定时间边界、递增样本和首尾时长，均通过。更新复测等待时间。
- managed-044932 核实 profiled 可用，但 Setup 进程 40 的 scene-create 只剩 0.94 秒，原版看门狗触发 0x8BADF00D。未捕获有效帧，退出 125。正在运行的 clock12-050705 仍为修改前版本，不能作为这次按键改动的实测。

## 2026-12-21 05:34:53 UTC+08:00 · iOS 5A · 核对 Setup 与 backboardd 的 QuartzCore 同步

- 在应用启动诊断的 attempts[].backboardd.quartzCoreSync 中记录 0x9d09 请求、定时等待、服务端收件、0x73796e63 回信和应用端恢复的行号。两端分别验证本地端口，按已核实的任务、PID、版本和移动用户身份关联。重叠请求、复用一次性端口、等待线程不符和顺序冲突均省略同步证据。
- 保留原有 9c42 提交和 9d0b 结束消息的判定。单独核对同步可以容纳未识别的其他提交格式。同步成功只表明回信到达等待线程，画面显示和交互仍需独立验证，Phase 5A 验收条件未变。
- 37 项 phase5a 测试通过。只读重放 clock12-050705，Setup 进程 41 的 22944–22946、23154–23156 行分别对应 backboardd 进程 13 的 94625、94732 行和 99806、99807 行。除新增的两次同步记录外，应用诊断与原报告一致。

## 2026-12-21 05:43:32 UTC+08:00 · iOS 5A · 保留 QuartzCore 一次性回复中的空端口类型

- clock12-050705 的 SpringBoard 第 118304 行发出 92 字节 0x9c42，第 118320 行线程 36 等待回复，直至关窗未恢复。backboardd 第 143027 行收件，第 143031 行以一次性目的权利回送 28 字节时被 iNT 拒绝，返回 MACH_SEND_INVALID_HEADER。wide-043108 和 touch-035137 中也出现过同样的收发组合。
- 参照 [XNU 消息头校验](https://github.com/apple-oss-distributions/xnu/blob/main/osfmk/ipc/ipc_kmsg.c#L1538-L1549)，在 iNT 与随附的 WSM 桥保留空回复端口的 MOVE_SEND 类型。限系统引导下的非复合 0x1112，须持有真实 MOVE_SEND_ONCE 目的权利。收件端得到 0x1211 和空的远端名，不创建新别名。原有凭证和非空端口检查保持不变。桥补丁通过固定版本和哈希校验后按序应用。
- 完整桥库 37 项测试及 trust_ports 四组均通过。覆盖普通模式、错类型、非空端口、非法目的、权利复用、负载与身份，按原版 92/28 字节长度双端收发。需要同时更新宿主、桥库和会话进程。scaled-053220 用的还是上一版桥与宿主，不能当作新修复实测。

## 2026-12-21 05:53:04 UTC+08:00 · iOS 5A · 按原等待线程核对交错的图形回复

- scaled-053220 的 Setup 第 22163 行阻塞，线程 34 在此期间执行了 25 行其他工作，直到第 22189 行线程 1 才收到 sync。原先要求回复紧跟等待会漏掉这次往返。现在校验原等待行号一直有效，出现同端口冲突、提前恢复、等待替换或错审计时拒绝关联。发送和等待仍需紧邻，整组应用提交的独立判据保持不变。
- 37 项离线回归通过。重放 clock12-050705 和 scaled-053220 各取得两次原版往返，wide-043108 保留全部 68 次提交且没有错误的同步记录。补充配置服务、w30r、同步回信和 IOAcceleratorES 重试时长的复测说明。
- scaled 关窗退出 0，触摸通知 147148/156456，读空 148657/157346。显示停在序号 17，仍为电池图标。第 168242 行复现旧桥拒绝 28 字节回信。新宿主 4D90E83E 配套桥通过 3 项运行时、48 项 SystemRoot/Cache、37 项 5A、6 项 SystemBoot、Shared 及 3 项 Quick，真实新卷仍在启动。

## 2026-12-21 05:55:42 UTC+08:00 · iOS 5A · 在空白诊断卷预备 mobile 缓存父目录

- typed-054832 中，首个 containermanagerd 第 3597、3876、4731 行创建 mobile/Library/Caches/com.apple.containermanagerd 都因缺少父目录返回 ENOENT，SpringBoard 第 1649 行才创建父目录。lsd 25 在首个服务退出前查不到用户容器并终止。第 28 号进程重启后打开了“设置”和 Setup。clock12-050705 有相同现象，scaled-053220 则由后启动的服务响应首次查询。
- 仅给新卷的 --prepare-user-dirs 补充空的 mobile/Library/Caches。未预建服务自己的缓存、容器、应用索引或任何用户状态，保留原有身份核验和无参数行为。报告逐项列出新建目录，离线测试核验内容为空和默认路径不存在。
- 37 项 5A 测试通过，git diff --check 通过。首次启动是否无需重试，另待新卷验证。

## 2026-12-21 06:28:25 UTC+08:00 · iOS 5A · 新桥和缓存父目录的两次冷启动核验

- Windows 10 x64，24C69 D27AP，390 × 844 点、3 倍缩放，进程预算 64，禁网、独立新卷，停用缺失可执行文件的作业。两次均由宿主 4D90E83E、桥库 0CB99DF1、会话服务 1F58AB13 启动。均核对首次窗口绘制、1170 × 2532 面板和正常关窗退出 0。
- typed-054832 使用 8 倍慢速时钟。SpringBoard 第 123453、123539、123783、124073 行各发出一笔 92 字节的 0x9c42。backboardd 第 211310、211550、211828、212114 行均以 0x1112 成功回信。核对了每笔请求的本地回复端口、对端审计身份和线程 36 的恢复，未把同一物理行里其他线程的恢复当成结果。4 次触摸通知、2 次侧键通知各有读空记录，面板开关和恢复送显可见。原版日志两次记录底边触点 (195.0, 839.7)。
- cacheparent-061141 使用 4 倍慢速时钟。首代 containermanagerd 15 在第 3649、3722 行创建缓存及 Dead 子目录，通过 PID 25 的审计检查。lsd 第 1765 行收到 32768 字节容器查询数据，第 12394、12632 行替换两份应用索引，均含 InputUI、Preferences、Setup、Spotlight。原版 Setup 39 取得两次同步回信。SpringBoard 17 笔同步提交中 16 笔匹配了 28 字节回信。最后一笔第 106792 行发出，backboardd 第 313922 行收到，双方日志结束前没有找到回信，第 106805 行的等待保留为未验证。未复现旧的回信头部拒绝。
- 测试实际指针拖动及连续两次底边上滑，队列读空，画面仍只有电池图标。原版日志包含 BuddyLanguageController 及场景转到后台的记录。Spotlight 的 13 笔私有应用沙盒启动请求返回 45，未放宽启动限制，尚无证据表明这导致画面缺失。37 项离线 5A 回归及差异检查通过。当前只验证了应用索引、启动、通信和面板路径，尚无主屏和“设置”往返证据。

## 2026-12-21 06:38:33 UTC+08:00 · iOS 5A · 共享 QuartzCore 可写数据页

在 24C69 的 typed-054832 记录中，SpringBoard 和设置助理分别有 15、12 次 0x500003 申请返回 46。原版程序使用对齐的起点和精确的字节长度，既有传输只实现了数据地址的只读形式。现在允许显式 MAP_MEM_VM_SHARE、MAP_MEM_USE_DATA_ADDR 与读写权限的组合。按客体页向上取整后逐页核验读写能力，保持原有的可执行页、可清除对象、非对齐源和部分重导出限制。WSM 私有描述符区分可写活页、只读活页、带清除状态的命名对象和副本。导入方保留原视图的租约，不把该视图当成发送方可再次导出的原始映射。

重新编译 x64 宿主与 ARM64 bootipc。测试先把第二页降为只读，确认申请返回保护错误。恢复权限后，两个进程两次共享同一段 16388 字节的数据，验证两边互写、释放端口后重取和子进程退出后的内容。cache.py 的引导权继承、注册权、跨 exec 引导、凭据、端口上限、前台策略共 6 项通过。另用构建目录中的独立计数版观察原版 UI 路径，不向正式程序加入固件地址或客体代码。以上测试未验证真实 Home。

## 2026-12-21 06:47:17 UTC+08:00 · iOS 5A · 让原版图层共享匿名可清除缓冲区

对照 typed-054832 中 16 号进程的分配与传输，首个 0x135140 字节的图层条目前有 0x138000 字节、flags=0x33000003 的匿名可清除分配。补齐上一项实现没有覆盖的分配类型。只允许数据地址形式的显式读写条目在同一匿名对象内共享已授权的像素页。拒绝混合来源、带控制头的命名对象和普通重映射。接收方不获得源对象的清除控制，所有别名都能观察到源进程执行的清零。

两次导出回归由第一个子进程覆盖普通内存，第二个子进程改用 24C69 的分配标志，在重导出前清空对象并恢复为常驻。接收方验证旧别名和新别名同步归零、无法控制源对象，仍可双向读写。重新编译 x64 宿主和 ARM64 测试，6 项启动回归通过。

## 2026-12-21 06:48:05 UTC+08:00 · iOS 5A · 接受图标表面的显式默认选项

uihits-063341 的 24C69 原版启动中，图标服务有 56 次表面创建被拒，局部计数版确认 IOSurfaceAllocateFromSuperbuffer 与 IOSurfaceProtectionOptions 都是数值 0。解析器允许这两个字段明确指定默认行为。数值引用解析后再做零值检查。非零值、全局可见性、未知选项和非法布局仍然拒绝，未增加受保护或特殊存储的模拟。

trust_ports.exe 回归通过，新增 192×192 BGRA 图标、两个不同非零选项，以及引用字典中非零宽度与零缓存选项的反例和正例。此前的 3 次附加表面导入失败已核实均为空名称，首个有效导入均成功，保留原有端口校验。计数版原系统冷启动退出 0，首帧 1170×2532，只有电池；控制器出现和动画轮播均有命中，两次 F8 入队并排空，未见底边手势基类的 began/moved/ended 命中。真实图标、问候内容和主屏仍需检查。

## 2026-12-21 06:51:22 UTC+08:00 · iOS 5A · 均匀采样系统上滑轨迹

在 uihits-063341 中，F8 的触摸会成组进入已订阅的原版输入队列。原实现插入 9 个移动点，和物理鼠标共用的合并规则仅留前二、后二，客体时间序列为 0、35、70、280、315、350 毫秒。现在按队列实际保留的点数直接均匀插值，消除中间 210 毫秒的缺口，事件总数、总时长和首尾位置不变。保持整组原子入队、时间戳缩放、同一显示代际与订阅校验，物理指针合并策略未变。

pointer、io_digitizer、io_digitizer_event 三项本机构建和回归通过。覆盖普通时钟及 4、12、64 倍时钟下每段的时间差和位移。这里检验的是输入事件构造，尚不能确认原版界面识别手势。

## 2026-12-21 06:53:00 UTC+08:00 · iOS 5A · 响应原版 QuartzCore 的本任务区域查询

在 24C69 的两次对照中，SpringBoard 每轮 13 次、backboardd 每轮 1 次 mach_vm_region 都得到 MIG_BAD_ID。核对 QuartzCore 实际读取的是 VM_REGION_BASIC_INFO_64 的最大保护字段。仅处理本任务、正确 NDR、flavor 9 与容量 9 或 10 的请求。成功回复包含空对象名和 9 个自然字，不转交端口。记录普通分配和别名的区域边界，依据当前与最大权限、共享状态、空洞及覆盖页分段。冷缓存从已有地图和保护覆盖查询，不为此调入数据。当前模型没有各映射历史继承参数，继承值采用 VM_INHERIT_COPY；共享位按已建视图返回，非缓存偏移相对于本次映射计算。

重新编译 x64 宿主与不依赖 libSystem 的 ARM64 cacheprotect。稀疏缓存文件偏移高于 4 GiB 的范围、权限分裂、删除中页后跳过空洞、固定地址补洞、永久覆盖、无效容量及错误任务均通过。cache.py 中上述 2 项缓存测试及 6 项引导测试共 8 项通过。正式冷启动另行核对 RPC 结果和画面。

## 2026-12-21 07:16:36 UTC+08:00 · iOS 5A · 保留图层只读内存的页内数据起点

touchflow-065701 使用 c10face 的独立计数版。SpringBoard 和 Setup 的 24 个 0x500003 均成功，已采集的区域查询错误归零，iconservicesagent 的 80 次 BGRA 创建也成功。QuartzCore 仍报告 5 个 KERN_INVALID_ARGUMENT，均是 0x500001 且数据起点偏移 32 字节。参照 WSM runtime/mach.rs，在只读 MAP_MEM_USE_DATA_ADDR 路径把条目区间扩展至包含首尾数据的完整页，按完整大小检查权限及配额，回报扣除前部偏移的长度。跨进程用客体不可见的前缀传递偏移，接收方仅在 VM_FLAGS_RETURN_DATA_ADDR 下返回数据地址。登记的映射所有者、范围与偏移必须全匹配，拒绝截取更小视图或套用旧偏移，启动注册槽不能表达偏移时拒绝导出。

ARM64 跨进程回归加入 1 和 32 字节起点、跨页尾、页基址和数据地址、只读保护、超界、重复导出及禁止复用其他偏移。前一版宿主复现失败（162），新 x64 宿主 20 项缓存及启动测试、trust_ports 通过，已刷新 iNT/build/iuwp.exe。该轮计数版退出 0。新数据卷上尝试的 backboardd 显示偏好没有改变 P3 和三次 w30r 快照，未加入默认配置。两次 F8 在原版锁屏都走到按下、移动和抬起，但未出现 Home 或有效设置页面。

## 2026-12-21 07:41:55 UTC+08:00 · iOS 5A · 传递只读文件映射中的图层数据

edgeflow-072026 的 12 个 SpringBoard 只读条目均创建成功，已采集日志中区域查询、创建条目、缺失子图层和序列化错误均为零，但发送 0x9c45、0x9c42、0x9c42 仍返回 MACH_SEND_INVALID_MEMORY。独立计数版确认 64、288、64 KiB 三段数据只有普通文件映射，缺少跨进程视图。原版锁屏收到了三次完整触摸，额外边缘标记未使系统手势窗口命中，本次不合入实验标志。

仅为系统数据卷的常规只读共享映射保留读取句柄。在页对齐、零偏移、同一文件且连续的 0x500001 路径中，以明确长度创建 PAGE_READONLY 节，允许导出较大文件的起始部分。通过 WSM 的专用描述符传递，收发均限系统启动任务和 16 MiB。接收视图的当前及最大权限均为只读，禁止转发、截取或降级为普通 OOL 副本。发送失败、短接收、解映射及端口释放沿用各自引用的生命周期。

用旧宿主跑新增 ARM64 双子进程测试复现返回 178，新宿主通过 21 项缓存与启动回归、trust_ports、35 项 WSM 测试及 37 项采集器测试。验证关闭原描述符、撤销原映射之后仍能共享实时更新，检查越界、权限、转发及子进程退出后的读取。已核对哈希并同步本地 iNT/build 的 x64 宿主、DLL 和 sessiond。另用全新数据卷复测原始图层发送与屏幕内容。

## 2026-12-21 07:57:08 UTC+08:00 · iOS 5A · 记录原版上滑提示的首次绘制和文件传递验证

用 832a521 的 x64 宿主、DLL 和 sessiond 在 24C69、390×844@3、8 倍时钟、全新数据卷上复测 fileflow-074045，沿用缺失任务诊断选项。原先三笔失败的事务均在双方日志找到成功记录，接收方包含对应的 64、288、64 KiB 内存项。已解压样本中 QuartzCore 发送及提交错误均从 3 次降至 0，仍有 3 次批处理超时、3 次 w30r 快照目标不受支持。补充桥接限制、构建配套和逐项核对方法。

窗口首次看到了原版 “Swipe up to open”、手势条与信息按钮，截帧 SHA-256 为 74f9c2b10f9d7253ce7b613dbc996c5ca4da823a0f59b89232d91ce2ea3828ae。F8 在序号 3、5 后上滑，触摸通知和读空分别在 backboardd 第 128954/130095、139576/140729 行。提示收起，未确认语言页、主屏或“设置”往返。独立鼠标拖动受 NVIDIA 悬浮层拦截，未改动桌面设置。关窗正常退出 0。49 项 Cache 和 SystemRoot 回归以及 trust_ports 的默认、启动状态、引导服务、混合通知四组测试通过。

## 2026-12-21 08:21:56 UTC+08:00 · iOS 5A · 让系统手势流监听已验证的同级进程退出

dispatchflow-075450 的原版欢迎页再次显示上滑提示。两次 F8 的 12 个触点在 backboardd 分流时均无可用的系统手势流，SpringBoard 解析出的窗口不是注册的手势窗口。已解压的 24C69 样本在客体时间 120247.551415 创建客户端，backboardd 第 127151 行向运行中的 SpringBoard 16 注册 EVFILT_PROC/NOTE_EXIT 返回 ESRCH，120247.557637 即以 process-exit 移除。原实现只认调用者的直接子进程。诊断窗口正常退出 0。

只允许已发布镜像的同 UID/GID 系统同级进程注册纯 NOTE_EXIT。由 WSM 验证真实收件记录、审计版本和目标存活，不凭 PID 或转交的任务名授予。launchd 在启动工作线程前发布本次启动的 PID 绑定，在回收并关闭进程句柄前清理。监听者仅以 SYNCHRONIZE 打开对应工作进程并复核绑定。换镜像、端口消失和消息中断不会触发退出。收到 Windows 的进程终止信号才交付一次无状态通知，不扩展子进程表、wait4、退出码或控制权限。

测试用独立挂起子进程验证双监听、不能查询退出码、退出后拒绝新监听、回收和槽位复用。补充伪造正文 PID、转交、排队未收、短收、不同用户或组、未发布镜像、换镜像和退出后的注册边界。49 项 Cache/SystemRoot、trust_ports 四组及 codesign 原版 backboardd 静态信任检查通过。x64 宿主 8E307F9D 已更新到 iNT/build，另用只加观察点的构建复测 24C69。

## 2026-12-21 08:48:18 UTC+08:00 · iOS 5A · 验证上滑转场，分别记录首次初始化与用户服务

watchflow-081915 为 d7a79b2 的独立计数构建，8 倍时钟。原先报 ESRCH 的同级退出监听在 backboardd 第 16921、44568、50325 行均为 0。首次上滑六个采样点均有系统手势流、目标及有效触点。SpringBoard 第 106149 行命中注册窗口，107121、108367、108504 行的退出手势状态依次 1、2、3，第 125395 行确认欢迎层消失。未加入实验边缘掩码。实际显示原版重启密码页，没有输入或修改认证状态。侧键短按后面板开启并提交第 86 帧，紧接着再次清层熄屏，未目视核实唤醒内容。正常关窗退出 0。

原测试根缺少 keybagd、applekeystored 及两套框架资源。将原版路径补入 phase5a.paths，分别记录服务作业和无标签直接启动的 keybagd。后者只保留身份、行号和显式退出码，不输出初始化内容或将其算作服务成功。用本地 24C69 固件提取 4 个文件并核对哈希，两个程序通过同版信任缓存和签名检查。stockflow-084347 的第 6439 行启动 PID 6，镜像与 dyld 在第 3、32 行，因新卷未初始化在第 909 行退出 71。用户域 PID 12 完成换镜像和登记，复核两项记录互相独立。38 项离线测试通过。未复制设备数据、构造密钥包或更改认证策略。

## 2026-12-21 09:16:02 UTC+08:00 · iOS 5A · 分开核对上滑前的画面和触摸队列读空后的送显

stockflow-084347 使用常规 x64 宿主、补齐首次启动服务的 24C69 测试根及新数据卷。背板 PID 15 第 149658 行与宿主第 55687、55690 行对应同一 1170 × 2532 第 3 帧。Setup 41 有两次同步回复，窗口可见原版欢迎提示。三次上滑后仍见提示动画，未确认进入下一页。关窗退出 0。按 bef2160 重放核对了早期与用户域服务，两种报告的应用、首帧及窗口结果一致。

原报告只记录了队列，容易将第 5、19 帧当成输入结果。现在按首帧确认的背板身份、尺寸和递增序号核对 F8 所在帧，另外记录已注册触摸队列读空后首次提交。新通知、撤层、开关屏和重新注册会结束等待。没有共同批次号，两者不作因果配对，不改变交互或主屏验收状态。重放三次按键序号 4、18、67 及读空后序号 6、20、68，剔除新增字段后其余报告逐项一致。39 项离线测试通过。

## 2026-12-21 10:53:04 UTC+08:00 · iOS 5A · 让窗口上滑按客体时钟分次送达

在 stockwatch-090547 中四次上滑的 24 个触点均进入原版手势路径，但首次移动回调已合并多个样本。把短按 F8 改为跨面板轮询按客体时间依次发送按下、四次移动、抬起。延迟轮询不补发突发队列。超时或失焦会放弃未开始的手势，已按下的触点会在原订阅取消。面板锁忙保留状态，明确退订或更换订阅则清除旧计划，避免长期占用 F9。保持原版手势判断和首次设置流程不变。

pointer 回归覆盖多种时钟倍率、焦点、超时、输入互斥和订阅变化，codesign 真实面板锁竞争及 24C69 backboardd 静态信任核验通过。scheduled-103725 候选宿主在新卷第 28 帧收到 F8，背板 15 报告触摸队列唤醒、读空及第 29 帧。这组日志本身不能证明进入设置或主屏。

## 2026-12-21 10:55:56 UTC+08:00 · iOS 5A · 支持首次打开目录和普通文件时的 O_UNIQUE

全新卷上 runningboardd 打开临时目录和 MobileGestalt 查询缓存时，所带的 O_UNIQUE 触发了不支持标志的错误。现在只在打开阶段消费这个标志，按最终句柄校验链接数，在截断前对多硬链接文件返回 ENOTCAPABLE。原有拒绝符号链接和非唯一文件的限制保留，标志不随描述符继承。

新增目录用例在修改前复现失败，修改后 inbox 与 mutations 编译运行通过。覆盖不存在及新建缓存、目录、读回、模式、继承和链接保护。该改动修正打开语义，是否影响原版首次设置还需要用新的数据卷验证。

## 2026-12-21 12:18:08 UTC+08:00 · iOS 5A · 补齐原版分布式通知服务

在 scheduled-103725 中，backboardd、SpringBoard 与 Setup 查询 com.apple.distributed_notifications@1v3 时均失败。按 24C69 的 launchd.plist 把 com.apple.distnoted.xpc.daemon 对应的 /usr/sbin/distnoted 计入服务清单和报告，并固定提取路径的测试。由 launchd 按原作业配置启动，服务是否实际运行以新卷日志为准。

从同版 IPSW 单独提取并经 codesign.exe --static-trust 核对特殊槽 7 和固件信任缓存（类别 1），确认 SHA-256 一致后补入本地测试系统根，未提交固件。test_phase5a.py 全部 39 项通过。补入之前 fresh-115625 在第 182 帧上滑后回到上滑提示，关闭窗口退出码 0，仅确认面板和目标镜像。

## 2026-12-21 12:28:09 UTC+08:00 · iOS 5A · 让 SpringBoard 能读取系统卷与数据卷的快速属性

全新卷 fresh-115625 中，SpringBoard 发出的 getattrlist 80000004/8078d001、选项 0x201 多次返回 ENOTSUP。按照 XNU getvolattrlist 的字段顺序，从已验证句柄的 statfs64 数据打包文件系统 ID、类型、挂载点、挂载设备、标志、子类型和属主。FSOPT_RETURN_REALDEV 只在卷分支接受，末级虚拟链接按 NOFOLLOW 区分链接所在卷和目标卷，返回的名称限于客体挂载点。保留缺失名称、UUID 和创建时间的有效位语义。

新增 arm64 测试覆盖原始组合、别名、尾斜杠、短缓冲区、相对字符串偏移和 PACK_INVAL。旧宿主复现退出码 134，phase5a-fresh2 构建完成后 Cache 与 SystemRoot 49 项通过。加严短缓冲区写入哨兵后复测 test_boot_system_data 通过。尚待全新卷复验界面。

## 2026-12-21 12:31:35 UTC+08:00 · iOS 5A · 在全新数据卷上按路径设置文件归属

fresh-115625 的启动日志第 6319–6345 行显示，创建 /private/var/mobile/tmp 后 chown(501,501) 返回 ENOSYS。将 chown 与 fchown 接到同一份卷内归属表和权限检查，按路径查找时在成功、失败后都释放临时描述符。保留只读卷、非所有者和非成员组限制，未支持的 sticky 位和特殊保护打开选项仍报错。

旧主机上两个 arm64 用例分别以 137、97 失败。重新构建 phase5a-fresh3 后 Cache、SystemRoot 共 49 项回归通过，覆盖路径别名、已有描述符、缺失路径、只读系统文件、普通用户权限与跨 exec 组归属。

## 2026-12-21 12:32:08 UTC+08:00 · iOS 5A · 补齐首次设置查询的原版 CoreFollowUp 服务

fresh-115625 中 budd 和 Setup 共五次查询 com.apple.corefollowup.agent 失败，Setup 的目录查询也报告缺少 CoreFollowUp.framework。按已有 launchd 作业在导出清单中加入框架顶层，并将 com.apple.followupd 作为辅助服务独立核对，保持主验收条件不变。

从同一 24C69 IPSW 单独取出的 followupd 经签名和静态信任缓存检查通过（类别 3）。复制至本地测试根后对 followupd 和 Info.plist 分别比对 SHA-256 一致。test_phase5a.py 共 39 项通过。是否已经响应查询还需要新卷启动验证。

## 2026-12-21 12:37:28 UTC+08:00 · iOS 5A · 限定分布式通知服务身份

全新诊断卷 fresh3-123218 的启动日志第 24535、27088 行显示 distnoted 作业经 xpcproxy 启动后退出 78。工作进程 21 第 470 行切换组 241 返回 EPERM。24C69 的作业、passwd 及 group 指向 _distnote 241/241，CodeDirectory 标识为 com.apple.distnoted。将该角色加入现有受限表，仅允许原版系统代理按既有父进程、服务及信任检查启动 /usr/sbin/distnoted，不允许附加组。拒绝不一致的组、路径和用作业标签代替签名标识。

新用例先返回 15，补齐角色后同一 codesign 测试及原版 distnoted 静态验证退出 0，签名特殊槽 7 通过，命中 3854 项缓存中类别 1、标志 0 的记录。原版服务在新宿主上的启动仍待核对。

## 2026-12-21 12:38:30 UTC+08:00 · iOS 5A · 补齐首次启动的空目录

fresh-115625 和 fresh3-123218 上，launchd 创建 /var/run/utmpx 时因父目录缺失收到 ENOENT（后者启动日志第 8441 行），原版 cfprefsd 对 /var/root/Library/Preferences 的直接打开也失败（工作进程 27 第 1914、1943 行）。只扩充 --prepare-user-dirs 的空目录清单，保留 mobile 的 Preferences 和 utmpx 由客体生成，不写用户偏好、引导状态或认证材料。默认启动不创建这些目录。

更新测试说明及预建、默认两种路径的隔离性断言。test_phase5a.py 共 39 项通过。另外，fresh3-123218 已记录原版 followupd 在工作进程 43 第 542 行以 501/501 装入，仍需区分服务装入和向导实际显示。

## 2026-12-21 12:42:08 UTC+08:00 · iOS 5A · 补齐诊断卷的 boot 目录

在 fresh-115625 和 fresh3-123218 两个新卷上，原版 dirs_cleaner 都在 realpath 查找 /var/boot 时两次得到 ENOENT。仅在 --prepare-user-dirs 预建空目录，并在报告列出。保留原版进程对目录属性和清理的处理，不预填启动状态。对其他目录查询 0x40038008 仍可能返回 ENOTSUP，不能仅凭进程退出 0 断言重置成功。更新文档和目录列表断言，test_phase5a.py 39 项通过。

## 2026-12-21 12:51:36 UTC+08:00 · iOS 5A · 分开记录实际入队的触摸样本和通知

fresh3-123218 在第 285 帧受理一次 F8，观察到五组唤醒和读空，之后再次出现原版上滑提示。一次通知可能覆盖多个样本，因此在 IODataQueue 写入成功后限量记录阶段、相邻样本间隔和入队延迟。取消订阅后重置计时。只在已注册的真实 backboardd 窗口连接上收集最多 64 项，不记录位置或触点编号，也不据此判断解锁或应用状态。

x64 trust_ports 回归退出 0，观察到阶段 1、2、3、4 和间隔 0、10、10、0 毫秒。离线 test_phase5a.py 40 项通过，覆盖重复样本、截断、未注册、停机、格式异常及队列通知独立配对。

## 2026-12-21 12:59:18 UTC+08:00 · iOS 5A · 补齐普通只读映射尾页，分开计算媒体预留和实际读入量

fresh3-123218 中 SpringBoard 的普通只读共享映射在非整页 EOF 返回 EINVAL。按请求原长核对边界，完整页仍使用 Windows 共享视图，最后不足 16 KiB 的页保留原视图并在 EOF 后补零。两段保留同一 guest 区域，WSM 文件传输只导出完整前缀。用文件 ID 跟踪同一工作进程的 VFS 写入并刷新存活的尾页。跨进程写入与文件增长尚不能同步至补零尾页。越界和需要补零的可写请求仍拒绝，测试覆盖短文件、非零偏移、前缀释放、尾页更新及宿主文件长度。

Setup 第 18289 行请求映射 AppleSDGothicNeo.ttc 时总计需预留约 282 MiB，已读入量约 5 MiB。仅有 dyld 与缓存的进程把延迟加载的只读媒体预留上限调至 320 MiB，实际读入仍限制为 256 MiB，单次限制不变。原宿主新增测试在第二次映射返回 ENOMEM，重建 x64 宿主和 arm64 测例后 Media、Cache、SystemRoot 共 53 项及 Runtime.test_shared_file_views 通过，含越限拒绝、部分撤销和重新占用、跨进程文件传输。上述修复是否影响原版首屏仍需新卷复测。

## 2026-12-21 14:19:27 UTC+08:00 · iOS 5A · 让 WSM 接受 distnoted 的固定身份

fresh4 中 xpcproxy 为原版 distnoted 调用 setgid(241) 时收到 ENOTSUP，作业以 78 退出。宿主已有路径和签名限制，WSM 的固定服务表仍缺少 _distnote。补入 241 并同步角色文档，沿用降权顺序和审计检查。新增混合身份、普通子任务与租用子任务拒绝测试。

旧桥测试复现 35 通过、1 失败。重建 WSM release 后 36 通过、0 失败、3 筛除。test_phase5a.py 40 项通过。24C69 新卷 fresh5-134617 的 workers/21.stderr.log 第 628、657 行确认原版 /usr/sbin/distnoted 以 uid=gid=241、父进程 1 启动并完成 dyld 登记，尚未验证完整服务功能。窗口出现原版上滑提示，第 910 帧发送一次 F8，backboardd 收到完整的六个触摸阶段，SpringBoard 收到对应通知，仍未观察到语言选择或主屏。

## 2026-12-21 16:17:27 UTC+08:00 · iOS 5A · 调整系统窗口上滑的触点间隔

fresh5 的一次 F8 已抵达 backboardd，SpringBoard 未能逐次处理手势中段。把系统窗口快捷上滑的六个样本改为按实际发送时间间隔至少 240 毫秒客体时间，完整手势至少 1.2 秒。稳定、冷却和中断阈值仍为 350 毫秒，普通指针与 F9 行为不变。

旧实现未通过新增的提前发样检查。Zig 0.14.1 的 pointer、io_digitizer 和 io_digitizer_event 测试通过，覆盖倍率 1、4、12、64，边界、迟到顺延、取消与订阅变化。pointer 仍有四处既有 imeCaret 初始化警告。带临时观测的 24C69 新卷 watch6-150731 第 1796 帧发出一次 F8，SpringBoard 记录四次移动与 dismiss-ended，欢迎层退场，客体显示重启后输入密码。未录入密码。观测代码未纳入提交。该轮退出 125，主屏与设置往返仍未验收。
## 2026-12-21 17:33:02 UTC+08:00 · iOS 5A · 补入原版 configd 并单独记录启动证据

在 24C69 的导出清单和进程证据中补入 /usr/libexec/configd，便于跟踪 Setup 依赖的系统配置服务。保留两项核心启动目标和原始 launchd.plist。诊断卷只有在程序缺失时才停用该作业。

test_phase5a.py 41 项通过，覆盖程序存在与缺失两种情况。本机系统根已核对原版文件的 SHA-256 为 13993D0A15FA76AA03F8F2BB8A141363F73665817B49F16BAE09208EB88DC612，启动和服务可用性待新卷实测。

## 2026-12-22 09:00:25 UTC+08:00 · iOS 5A · 解析原版 data-protection 作业的系统链接

24C69 的 launchd 内嵌作业执行 /usr/libexec/init_data_protection，旧卷记录 ENOENT。核对 APFS 后确认它是指向同目录 seputil 的相对符号链接。提取清单改收原版普通文件，系统卷的 readlink、打开文件和 spawn 共用该条精确路径映射。保留调用方传入的 argv 和可执行路径，不解析宿主链接，也不改变应用包的路径解析。

独立构建的 SystemRoot.test_boot_spawns_system_image_link 通过，覆盖目标缺失、相似路径、规范路径及子进程身份。test_phase5a.py 41 项通过。是否可完成该作业和进入主屏仍需在新数据卷验证。

## 2026-12-22 09:01:34 UTC+08:00 · iOS 5A · 合入首次启动与设置往返诊断

合并 swarm-phase5a-qa-80673cfe 至当前分支。采证脚本按已核验的进程身份分开记录 Setup 预热、后台化、上滑后的重新激活及看门狗，并追踪设置首帧、返回、再次激活与退出原因。保留独立的主屏和触控验收条件。

合并后的 test_phase5a.py 46 项通过。尚未取得新卷的主屏证据。

## 2026-12-22 09:21:00 UTC+08:00 · iOS 5A · 整合启动窗口退出原因与子进程清理

合入 swarm-exit125-cleanup-42e812e6 的关窗、显式预算和无帧退出诊断、交互模式传播及进程回收。保留独立 WSM 会话的作业清理改动。iNT 实际使用单独固定版本的 Phase 3 桥。

重建 iNT 宿主和客体探针后，SystemRoot.test_boot_shutdown_reclaims_children_and_reports_reason、SystemRoot.test_boot_spawns_system_image_link 两项通过。使用既有私有桥的新卷 start7 已确认 launchd 成功创建 init_data_protection 进程，后续退出和 UI 仍待观察。

## 2026-12-22 09:29:15 UTC+08:00 · iOS 5A · 排除设置往返中的失败调度请求

设置返回主屏及再次激活的判定只采用成功的 RunningBoard 调用，并保留原始失败记录和独立的快照证据。为挂起与恢复、进程角色切换两条路径新增 10 个子用例，旧版有 6 例误判，修复后 test_phase5a.py 47 项全部通过。

## 2026-12-22 10:32:04 UTC+08:00 · iOS 5A · 修正 Setup 挂起失败时的后台状态误报

仅有 RunningBoard 挂起记录时，Setup 的后台判定与 suspendSucceeded 共用系统调用成功结果。失败请求仍计入 suspendRequested，已核验的 QuartzCore 0x9d0b 场景脱离及 SplashBoard 快照仍可独立证明后台化。此改动仅影响首次启动诊断中的 backgroundedUnderLock。

新增无场景脱离、无快照时的挂起成功和失败子用例。旧版在 errno 4e 时误报已进入后台，修复后 test_phase5a.py 48 项全部通过。

## 2026-12-23 01:03:34 UTC+08:00 · iOS 5A · 对照客体送帧与窗口绘制

start7、start8 的 backboardd 分别记录 3743、3772 次送帧，swipe-201638 仅 4 次，上滑对应序号 1。运行时长和构建不同，不能据此认定回归。原 system-paint 只记录首次有效绘制，新增 trace 下的 window-scanout，在可见窗口成功绘制不同序号时记录进程身份、令牌、表面、序号和宿主毫秒计数，便于与 system-scanout 及上滑对照。不改变首帧或主屏判定。test_phase5a.py 48 项通过，主屏尚未验证。

## 2026-12-23 01:42:33 UTC+08:00 · iOS 5A · 接入 RunningBoard 生命周期

改动前 paint-2a7d400 窗口绘制到序号 2554，看到 Swipe up to open，未记录成功上滑，预算超时退出 125。Setup 45 的挂起和恢复请求均未成功，进程最终 exit(0)。引入 d6185d5、b9cab56 的同级进程调度、终止及 TaskNameBroker 身份查询与测试。Unicorn 在块回调中记住挂起导致的停止，避免返回调度循环前已恢复时误判执行结束。

宿主及私有桥重建成功，桥接测试 36 项、test_phase5a.py 48 项和 SystemRoot.test_boot_lifecycle_terminate_with_payload 通过。尚未直接覆盖快速恢复竞态，需新卷复测 Setup 和主屏。

## 2026-12-23 02:30:21 UTC+08:00 · iOS 5A · 识别带前台身份的 RunningBoard 记录

采证时核对系统调用的十六进制 PID、内联 foreground-task 的十进制 PID 和目标进程版本。旧解析器漏记成功和失败请求，新用例覆盖两类返回值及身份不匹配，test_phase5a.py 49 项通过。

重放 rbs-3a0e6bc：Setup 45 版本 74 在 RunningBoard 日志第 16937 行恢复、第 25458 行挂起，均成功，此后无恢复。两次 setpriority 角色 1、6 返回 errno 78。窗口序号 2862 上滑后显示重启密码提示，预算超时退出 125，未进入主屏。

## 2026-12-23 02:46:03 UTC+08:00 · iOS 5A · 共享 RunningBoard 应用角色

为受权管理同级进程的 RunningBoard 接入 setpriority 的 Darwin 角色 1、6。共享表将客体 PID 和角色一起原子更新，回收时清空，避免旧请求污染复用槽位。进程自身、管理方和 launchd 可通过 getpriority 读取角色，不改变 Windows 调度优先级。

x64 宿主重建成功。trust_ports.exe 覆盖角色读写、非法值与槽位复用。普通构建后 cache.py 有 15 项失败，按测试构建流程用 tests/ld64.py 重链探针后 64 项全通过。尚未冷启动验证角色变化对 Setup 的影响。

## 2026-12-23 02:59:12 UTC+08:00 · iOS 5A · 补全 Darwin 角色与重置

eff201b 冷启动中 RunningBoard 为 SpringBoard 设置角色 4、为 PID 36 设置角色 3 时收到 EINVAL。按 XNU resource_private.h 的 PRIO_DARWIN_ROLE 定义接受 0 至 7，用 optional 区分查询和写入 0 重置，保留权限及 PID 复用检查。

独立 x64 宿主 iuwp-roles.exe 编译成功；重编并运行 trust_ports.exe 通过，覆盖全部角色、重置以及 8、UINT32_MAX 不改变旧值。正在运行的 eff201b 不含本次修复，尚未验证新宿主的画面。

## 2026-12-23 03:11:28 UTC+08:00 · iOS 5A · 当前任务 mach_vm_copy

eff201b 中 SpringBoard 和 Setup 分别发出 70 和 8 次 MIG 4807。补上当前任务的 56 字节请求解析，校验 NDR 和完整读写范围，以不超过 64 MiB 的快照处理重叠及别名。9b6e358 冷启动已确认角色 4、3 返回成功，该轮不含复制改动。

重编 ARM64 cacheprotect 并用 ld64.py 重链。旧宿主两项保护测试在新增复制检查处失败，独立 x64 宿主 iuwp-copy.exe 的 cache.py 64 项通过，包括重叠、非法地址、坏 NDR、长度上限、零长度及跨只读页不部分写入。尚未证明与主屏转场有关。

## 2026-12-23 03:55:02 UTC+08:00 · iOS 5A · 关联 IPC 等待完成线程

15e291d 冷启动中 SpringBoard 16 次、Setup 8 次 mach_vm_copy 均成功。第 615 帧 F8 和随后直接拖动后仍见欢迎页，Setup 挂起后未再次恢复。phase5a-copy-15e291d 的 workers/45.stderr.log 第 21834 行线程 1 等待 13d03，第 21835 行同端口回复却拼接了线程 34，线程 1 到第 21851 行才运行。严格关联失败，不能据此认定预热失败。

将 Unicorn 的 resumed 日志移至 pollWaits 完成回调，标记等待完成而非实际调度执行，保留就绪队列和寄存器恢复顺序。iuwp-trace.exe 编译成功，test_phase5a.py 49 项通过；尚待新卷复核线程归属及主屏。

## 2026-12-23 04:25:53 UTC+08:00 · iOS 5A · 边缘触控标志

501c989 的六次触控均排空，未见 MIG 3420/3421。对照 tiann/iDroid aa2d258 的 kernel/iokit.cpp touch_from_host，按 460 ppi 和面板尺寸识别起点在 2 mm 边缘内的触点，持续给手指和手集合的子事件掩码加 FromEdgeTip，直到抬起或取消。保持原有采样节奏，成功入队才更新状态。

edge-test.exe 验证边缘移入、中心移出和结束清理通过，x64 iuwp-edge.exe 编译成功。尚未验证实际主屏转场。

## 2026-12-23 04:44:18 UTC+08:00 · iOS 5A · 边缘手势冷启动复核

phase5a-edge-3492ec8 使用 24C69 新卷、390x844@3、时钟除数 8。欢迎页一次 F8 后 backboardd 排空六次采样，窗口显示 Enter Passcode 和重启后要求密码的提示。未输入密码，关闭窗口后宿主退出 0。报告首帧和目标镜像通过，screenState=passcode-gate。Setup 45 预热成功，挂起后未再次恢复。旧构建也曾进入密码页，不能归因于边缘标志或判定主屏通过。

启动日志第 1308 行明确报告找不到 AppleKeyStore，直接启动的 keybagd 退出 71。固件已有 applekeystored 和作业 plist；宿主 mig.hpp 的注册表路径分支没有 AppleKeyStore。报告统计的 79 次未找到按 MIG 2809 请求形状和长度匹配，未逐条确认路径。后续需核实新卷初始化和设备服务，未改认证状态。

## 2026-12-23 05:06:08 UTC+08:00 · iOS 5A · AppleKeyStore 服务发现与调用采证

抓取 tiann/iDroid origin/main aa2d258，对照 kernel/iokit.cpp 和上游测试。接入 AppleKeyStore 精确路径、匹配、类查询和连接。只追踪方法编号和参数尺寸；未实现的方法明确返回 unsupported，不预设数据卷的密码或锁定状态。

iNT/build.ps1 编译通过，test_phase5a.py 49 项通过。build/phase5a-aks-discovery-0503 新卷中 keybagd 7 已打开服务，空参 selector 0 返回 0xe00002c7，进程退出 71。24C69 目标镜像验证通过，120 秒预算退出 125，未验证首帧或主屏。尚不能确认首帧与服务错误有关。

## 2026-12-23 05:10:12 UTC+08:00 · iOS 5A · 接通 AppleKeyStore 初始方法

对照 iDroid origin/main 的 AppleKeyStore user client 语义，恢复 selector 0 的成功空回复，并按现有无密码软件设备实现 selector 7 的开放状态和 selector 17/35 的 sls=3 DER 状态。引用密钥和包裹操作仍返回无 SEP 支持，避免伪造密钥材料。

iNT/build.ps1 成功编译，保留用户其他未提交改动。下一次冷启动将检查 keybagd 是否不再以 71 退出，以及 backboardd 是否产生有效首帧。

## 2026-12-23 05:43:49 UTC+08:00 · Phase 5A · 补全 IOKit 空输出回复

phase5a-long-c496c30-01 的 keybagd 退出 71，但 backboardd 18 的首帧 1170x2532 与窗口绘制匹配。F8 后目视确认重启密码页，未输入密码，正常关窗退出 0。141 次 AKS 调用全是 selector 0。原成功回复只有 36 字节，改用现有 ioScalarOutput 编码零内联长度、零标量个数和零带外长度。仅修正握手传输格式，不改认证或密钥包。

## 2026-12-23 05:51:58 UTC+08:00 · Phase 5A · 补齐壁纸框架资源

按 phase5a-long-c496c30-01 中 SpringBoard 17 查询的 14 个 Poster 和 WallpaperKit 框架补充 phase5a.paths。从同版 24C69 IPSW 提取顶层资源，向 phase5a-setup-24C69 新增 14 个目录，36 个文件逐项 SHA-256 一致。仅补资源，未启动有独立沙盒要求的 PosterBoard.app，也未改变认证或首次设置。资源存在不能证明壁纸已经绘制。

## 2026-12-23 06:10:19 UTC+08:00 · Phase 5A · 接入 mincore(78)

phase5a-poster-c326d64-01 的 SpringBoard 18、46、47 均停在 libsqlite3+0x136eec，18 最后的非对齐 8 字节 mincore 返回 ENOSYS。对照 tiann/iDroid aa2d258 的 kernel/bsd.cpp 和本仓库 54970af，采用前者的空洞 0x80、溢出 EINVAL 和不可写向量 EFAULT。按 16 KiB 客体页表、栈及缓存权限区分驻留和未调入页，分块写回，不读取被查询内容。是否消除崩溃待冷启动核实。

## 2026-12-23 09:57:25 UTC+08:00 · Phase 5A · 检查上游并移植页来源语义

检查 `origin/codex/ios-runtime-infra` 后确认，`06199a9` 是共同祖先 `15e291d` 之后直接补强 Darwin `mincore` 的提交；其后的提交集中在 Phase 5B 记录和回归，没有发现更晚的 SpringBoard 主屏专用修复。将该提交中与本分支 Phase 5A 直接相关的页来源传播移植到 `Process` 和 Mach 共享页：dyld cache、Mach-O 文件映射、`mmap` 和 `mach_vm_remap` 保留 `fileBacked`，`mincore` 区分驻留匿名页、冷文件页、驻留文件页、匿名空洞和 cache 空洞，并用一次映射遍历分块回写结果。

已用 `pwsh -NoProfile -ExecutionPolicy Bypass -File .\iNT\build.ps1` 构建通过；仅有既存的 `Frame::imeCaret` 缺省初始化警告。选择性暂存时保留了未提交的 `fileTail` 工作线（`ports_session.inc`、`vfs/files.hpp`、`bootipc.c` 以及两个重叠头文件中的尾页逻辑），本提交只包含页驻留和文件来源语义。尚未以真实固件冷启动证明主屏图标和 Dock；下一步仍需观察 SpringBoard 是否越过 `libsqlite3`/`mincore` 并取得 `panel.bmp` 的主屏画面证据。

## 2026-12-23 10:41:27 UTC+08:00 · Phase 5A · 接通 shared cache VFS metadata

将 `image.cache` 在 `Process::load()` 中传给 `Files`，让 AppleKeyStore 等只存在于 dyld shared cache 的客体映像可由 `stat64/lstat64/fstatat` 建立只读虚拟文件描述符。虚拟文件使用共享缓存映像地址作为 inode，不伪造宿主文件路径，也不改变普通 `open` 的行为。保留工作树中其他未提交改动，下一步构建并冷启动验证 keybagd 与 SpringBoard 是否越过 AppleKeyStore 查找。

## 2026-12-23 10:56:30 UTC+08:00 · Phase 5A · 上游核对与 shared cache 冷启动

检查 `origin/codex/ios-runtime-infra`：本地分支相对共同祖先落后 56 个提交，上游主要是 Phase 5B、RunningBoard、WSM 和验收记录。上游的 `9c19d7b` 只同步已在本地 `ac57422` 存在的 AppleKeyStore 发现/追踪逻辑，未发现可直接解决当前 SpringBoard 阻塞的专用修复，因此不合并大范围上游改动。

使用本轮构建执行 `phase5a.py` 冷启动。`targetImagesVerified=true`，`stat64 /System/Library/PrivateFrameworks/AppleKeyStore.framework/AppleKeyStore` 已返回 0；SpringBoard 已启动并产生 27 条直接 IPC。最终 `runtimeExitCode=125`（预算超时），`keybagDirectInitExitCode=71`，`appleKeyStoreReady=false`，缺少 `com.apple.applekeystored`，`screenState=no-frame`，`windowPaint.verified=false`。`keybagd` 日志已越过 AppleKeyStore 映像查找，当前阻塞是 `/private/var/keybags/systembag.kb` 不存在/未初始化。

## 2026-12-23 14:11:04 UTC+08:00 · Phase 5A · 修正虚拟 AppleKeyStore 查询的 MIG 接口

phase5a-springboard-verify-20261223-132447 中耗尽 125 亿条指令的是 backboardd 17，SpringBoard 为 18。报告退出 125，首帧通过但没有 F8 记录。keybagd 7 的系统句柄查询返回 unsupported，另外原有状态回复直接把 DER 放在长度位置。参照上游 b835d76，补全 IOService:/IOResources/AppleKeyStore 路径与原路径的映射、虚拟设备的只读系统句柄查询，校验句柄和参数，并为原有的 12 字节内联回复补齐长度、标量数及带外长度。未写入密钥包，未实现密钥操作。

通过实际 Mach 入口验证两种路径、同长度错误路径、标量和内联回复、错误句柄以及短缓冲区。x64 iuwp-io.exe 编译成功，trust_ports-io.exe 返回 0，test_phase5a.py 的 49 项测试通过。真实固件的首次启动、手势及主屏仍待复测。

## 2026-12-23 17:46:46 UTC+08:00 · Phase 5A · 关联 Setup 等待后重试的合成消息

build/phase5a-io-63fdf75-20261223-141743 中第 177 帧上滑，backboardd 17 接收并排空触控，随后实际窗口进入语言选择页。Setup 46 第 20539 行的 92 字节 9c42 在队列满时等待，第 20540 行重试成功。之前只接受 72 字节，导致整段提交失效。按实测区分 72 字节内联和 92 字节单描述符，校验打包长度、端口、线程及重试大小，仅对成功重试计数。未改客体或主屏判定标准。

test_phase5a.py 49 项通过，含跨上下文重试和错配负例。只读回放原日志，配对 65 次初始提交、9 次重激活提交，得到 setup-onboarding，未覆盖原报告。build/phase5a-setup-next-20261223-1451 则未出帧：Setup 发给 profiled 的 532 字节请求已被接收，未见上轮的 96 字节回复，RunningBoard 以 0x8badf00d 终止 Setup，最终预算超时 125。新卷 build/phase5a-setup-clock12-20261223-174403 正在用时钟除数 12 复测，尚无主屏证据。

## 2026-12-23 18:28:06 UTC+08:00 · Phase 5A · 独立验证客体面板和触摸设备

build/phase5a-setup-clock12-20261223-174403 中 Setup 收到 profiled 的 96 字节回复，backboardd 送显到第 5976 帧。宿主窗口最小化，只有第 3 帧 panel.bmp，没有 system-paint 或上滑。为避免内存争用，主动终止这一轮，phase5a.json 记录 4294967295，窗口未验证。比较三轮 SpringBoard 处理 Setup 前期 FrontBoard 请求区间内的首末时钟样本，折算宿主时间约 12.40、83.66、5.20 秒；这不是精确 IPC 时延，不能只归因于 profiled 或时钟除数。

新增显式断网的 --boot-touch-test。仅由原有已校验的 backboardd 注册虚拟触摸屏，按独立目录中的编号请求保存原图、分时投递上滑或点按。按订阅、有效期、帧序号和队列状态核对，点按还检查图像一致。侧键、窗口绘制及窗口验收不变。没有写入认证、激活或 Setup 完成状态。

x64 iuwp-touch.exe 编译通过，codesign-panel-test.exe build/signed-probe、boot_touch_test.exe（除数 1、4、64）及 test_phase5a.py 的 51 项测试通过。build/phase5a-touch-12-20261223-1826 已开始独立冷启动，SpringBoard 18 已加载，backboardd 17 version 32 注册 test-hid。仍待真实画面和触控验证。

## 2026-12-23 18:56:00 UTC+08:00 · Phase 5A · 语言切换与偏好查询跟踪

build/phase5a-touch-12-20261223-1826 实机固件的客体合成帧：第 26 帧欢迎页，上滑后第 85 帧语言列表，选择简体中文后第 120 帧中文地区页，点中国大陆后第 131 帧正在设置语言。RunningBoard 以 0x5bc1ea44 终止旧 SpringBoard 18、Setup 46 和 InputUI 36；SpringBoard 48 重新加载，backboardd 17 保留。第 340 帧仅有黑底和右上角指示，约 8 分钟未再更新。请求 13 正常结束，phase5a.json 退出码 0，不能据此判为主屏成功。

cfprefsd 29 在 Setup 仍运行时多次创建、清理空的 .GlobalPreferences.plist，期间查询 PID 46 的 BSD 信息失败。为分辨写入前的权限检查和其他查询，给系统模式已有 trace 增加 Sandbox 目标 PID、过滤类型和长度受限的操作名，不输出过滤参数，不改变处理结果。x64 iuwp-prefs.exe 编译通过，用独立卷 build/phase5a-prefs-12-20261223-1856 复测。

## 2026-12-23 19:07:41 UTC+08:00 · Phase 5A · 恢复偏好服务对客户端的文件权限查询

build/phase5a-prefs-12-20261223-1856 中，cfprefsd 收到 SpringBoard 的审计身份，但 user-preference-write 未实现后的 file-write-data 查询返回 ESRCH。探测期间只有空文件创建和清理。该轮 SpringBoard 18 等待 0x5b9175 的显示回复，未出帧，test-stop 后报告退出码 0。

仅支持已验证的系统 cfprefsd 为实际收到过消息、仍在线的 mobile 平台进程查询现有偏好文件。校验客户端映像和版本，限制为 mobile 偏好目录的直接子文件，沿用客体文件属主投影、显式属主和模式位，不发放任务权限，不改 unlinkat、认证或设置状态。x64 iuwp-prefcheck.exe 编译成功，codesign-prefcheck.exe build/signed-probe 通过，覆盖错误身份、过期版本、路径越界、只读文件和目录。

新卷 build/phase5a-prefcheck-12-20261223-1904 中，cfprefsd 29 对 SpringBoard 17/version18 的查询返回 denied=0。workers/29.stderr.log 第 2549、2554 行和 2938、2943 行分别记录 42 字节写入并成功 renameat 替换 com.apple.springboard.plist 和 com.apple.UIKit.plist，卷上可见非空文件。偏好落盘已实测，语言切换与主屏仍待验证。

## 2026-12-23 20:49:59 UTC+08:00 · Phase 5A · 继续真实 Setup 触摸路径

复用 build/phase5a-prefcheck-12-20261223-1904 的独立诊断轮，仅通过 boot-touch-test 的真实 HID 路径操作客体。先从欢迎页上滑，选择 English；随后在国家列表中连续上滑，最终按实际帧选择了可见地区，Setup 依次显示 Appearance 页面。快照请求 1、3、4、6、8、10、11、13、14、16、18、20、24、26、28、32、34、36、38、41、43、45、47、49、51 均由 backboardd 生成 1170x2532 原图；上滑和点按请求的 DOWN/UP 由 test-hid 记录。Appearance 页的 Default/Medium 单选项可真实切换，证明 SpringBoard 触摸链仍可达。

之后 SpringBoard worker 17 退出，backboardd 仍保留最后的 Appearance 合成帧（sequence=5456），pointer subscription 变为 generation=0，后续触摸被诊断模式按订阅状态拒绝。请求 53 正常停止宿主。phase5a.json：runtimeExitCode=0、timedOut=false、firstFrame/homeScreen/interaction=unverified、screenState=no-frame；Setup 已 launched 且 suspended/resumed，但 terminatedUnexpectedly=true、postSwipeReactivated=false；applekeystored 仍缺失。该轮确认启动链进入真实 Setup 和 Appearance，不宣称主屏成功。

## 2026-12-23 22:46:54 UTC+08:00 · Phase 5A · 补足外观预览、Dock 与默认壁纸资源

复核 phase5a-prefcheck-12-20261223-1904：backboardd 18 首先耗尽 1000 亿条指令，SpringBoard 17 随后 exit(0)。卷上地区是 en_CK，文字档位为 Medium。改用 6000 亿条指令，在 phase5a-resume-12-20261223-2229 以独立副本、断网、时钟除数 12 复测。Setup 44 仍从欢迎页开始，触摸请求 3 的六次采样、请求 7 的 English 点按后分别在第 588、622 帧看到语言和地区列表。请求 9 正常停止，退出码 0，没有 Setup 看门狗或异常退出；仍未验证主屏或 Settings。

旧轮 Setup 46 在 183538 至 183592 行查询预览 PNG 时返回 ENOENT，lsd 30 在 7388 行打开 AppPlaceholders 也返回 ENOENT。固件提取按目录只取直属文件，因此在 phase5a.paths 显式列出三个浅色 LTR 预览及其 assets、Setup 和 Settings 的框架、MobilePhone 与 17 个固件原位占位包，以及 iPhone14,7 默认集合 62879BFA-F700-4384-83E1-7AD1CC0D0817 下 7565 的 390x844@3 前后景和各自 assets。Safari、信息和音乐是原版占位资源，不是安装或允许启动应用。Siri.app 标识 com.apple.siri 与布局的 com.apple.SiriApp 不匹配，未纳入。

复制 24C69 完整测试根到 build/phase5a-dock-root-24C69-2244，在副本中从本机同版 IPSW 按新增的 40 项提取并核对。解析各 main.caml，解码 src 后逐一检查：Default、Medium、Large 分别 16、10、10 个引用，壁纸 Background、Floating 分别 2、11 个引用，无缺失。test_phase5a.py 52 项通过，git diff --check 通过。预览内置的主屏图片不算实际主屏；不改启动授权、激活或设置状态。

## 2026-12-23 23:38:49 UTC+08:00 · Phase 5A · 快速设置等待 PlugInKit

build/phase5a-dock-12-20261223-2248 中，外观页已加载预览并选中 Medium。请求 29 在第 752 帧点按空白页脚 (585,2322)，第 761 帧显示 Quickly Set Up iPhone，说明实际命中，按钮可见性仍待修复。请求 37 在第 1242、1243 帧完成 Set Up Without Another Device 的按下、抬起；第 1248、1905 帧均显示等待。请求 40 正常退出，phase5a.json 退出码为 0，未验收主屏或 Settings。

workers/46.stderr.log:83837 至 83840 显示 Setup 查询 com.apple.pluginkit.pkd 并绑定连接 25703，83950 至 83951 发送 216 字节后主线程在 1f503 等待，停止前没有恢复。startup.stderr.log:52603 明确记录缺少 /usr/libexec/pkd。将该程序纳入 phase5a.paths，以及 phase5a.py 的支持服务和对应的映像测试；未改变目标进程或验收条件。

从本机 D27AP 24C69 IPSW 提取 71040 字节原版 pkd，复制到独立系统根 build/phase5a-pkd-root-24C69-2334，核对副本和提取件 SHA-256 一致。test_phase5a.py 52 项通过，git diff --check 通过。新数据卷 build/phase5a-pkd-12-20261223-2335 已断网冷启动，是否收到服务回信需按本轮进程、连接和后续画面另验。

## 2026-12-25 21:26:50 UTC+08:00 · Phase 5A · 补齐 PlugInKitDaemon.framework 并通过快速设置

复核 `build/phase5a-pkd-12-20261223-2335`：`workers/{45,46,49..62}.stderr.log` 中 `/usr/libexec/pkd` 连续 16 次因缺少 `/System/Library/PrivateFrameworks/PlugInKitDaemon.framework/PlugInKitDaemon` 中止（OS 卷仅含 `Info.plist`，二进制位于 `Cryptex1,SystemOS` 卷）。从本地 D27AP 24C69 IPSW 提取 `Info.plist`（873 字节，SHA-256 `343AC6BF12D485C1655BF9ECFE37AA65A830FE9B53220050DB04D90B29396977`）及 Cryptex1,SystemOS 的 `PlugInKitDaemon`（306400 字节，SHA-256 `F26934F675A4AB3B77E1EE08A2513BF61074CF9FE943A11329FFD5D838FEB589`），放入独立测试根 `build/phase5a-pkd2-root-24C69-2007`。

更新 `iNT/tools/firmware/phase5a.paths`、`iNT/tests/test_phase5a.py` 与 `iNT/docs/TESTING.md`（注明从 `Cryptex1,SystemOS` 提取该框架二进制）。`test_phase5a.py` 52 项通过，`git diff --check` 无错误。

在独立数据卷 `build/phase5a-pkd2-12-20261225-2008`（断网、时钟除数 12、`--boot-touch-test`）实测：`pkd`（pid 45）正常从 `/System/Cryptexes/OS/System/Library/PrivateFrameworks/PlugInKitDaemon.framework/PlugInKitDaemon` 加载并注册 dyld，零中止、零重启。点按外观页继续区域及 `Quickly Set Up iPhone` 的 `Set Up Without Another Device`（请求 28，585,2340）后，`45.stderr.log`（L2479–2686）收到并处理多条 `audit-pid=46` 请求（日志由 176313 增至 244258 字节），`Setup`（pid 46）继续查询 `hid-services`/`coretelephony`、打开 `Keyboard-en_US.plist` 并提交新的 QuartzCore 图层（L67605–69336）。

## 2026-12-25 21:32:52 UTC+08:00 · Phase 5A · Setup 推进至 Wi-Fi 激活门禁并干净退出

`build/phase5a-pkd2-12-20261225-2008`（系统根 `build/phase5a-pkd2-root-24C69-2007`，断网、时钟除数 12、`--boot-touch-test`）完整向导实测路径：
- 欢迎层 `1.snap`（`seq=5963`）→ 上滑 `2.up.1` → `3.snap`（`seq=5999`，`Swipe up to open`）→ 上滑 `4.up.3` → 过渡帧 `6.snap`（白底 `seq=6049`）/`8.snap`（黑底 `seq=6050`）→ 语言列表 `12.snap`（`seq=6051`）。
- 点按 `English`（`13.tap` 300,780）→ 国家/地区 `16.snap`（`seq=6058`）→ 点按 `Afghanistan`（`17.tap` 300,980）→ 外观页 `23.snap`（`seq=6065`，默认壁纸与图标预览正常渲染）。
- 点按外观页空白继续页脚（`24.tap` 585,2322）→ `Quickly Set Up iPhone` `26.snap`（`seq=6068`）→ 点按 `Set Up Without Another Device`（`28.tap` 585,2340）。`pkd`（pid 45，version 76）正常处理 `audit-pid=46` 请求且零重启。
- 进入 `Written and Spoken Languages` `31.snap`（`seq=6101`，底部主按钮同样空白、`Customize` 可见）→ 点按主继续区域（`32.tap` 585,2170）→ 进入 `Wi-Fi Network` `34.snap`（`seq=6105`，5 秒后 `35.snap` 不变），画面仅显示 `Connect to Mac or PC`，无离线跳过按钮。

根因核验：`Setup`（pid 46，`workers/46.stderr.log:L72223`）查询 `com.apple.mobileactivationd`，`mobileactivationd`（pid 38，`var/mobile/Library/Logs/mobileactivationd/mobileactivationd.log.0`）记录 `Could not find an activation record.` 与 `Activation State: Unactivated`，`data_ark.plist` 记录 `-BrickState: True`。因此原版 iOS 24C69 在未激活状态下不提供离线 `Continue Without Wi-Fi`。按仓库约束（不伪造激活记录或绕过向导状态），主屏、Dock、壁纸与打开 `Settings` 仍未达成且保持 `unverified`。

发送 `36.stop.req` 干净退出：`phase5a.json` 为 `runtimeExitCode=0`、`timedOut=false`、`targetImagesVerified=true`、`exitClassification.category=test-stop`（`clean=true`）、`com.apple.pluginkit.pkd` 的 `imageVerified=true`/`proxyVerified=true`、`com.apple.mobileactivationd` 已核验、`preferencesInFinalIconState.DesiredIconState.plist={"pageIndex0":0,"iconIndex0":17}`，全部 46 个工作进程 `guest abort` / `Library not loaded` 计数为 0。`firstFrame`/`homeScreen`/`interaction`/`phase5A` 保持 `unverified`，`settingsRoundTrip.launched=false`。

## 2026-12-25 21:55:58 UTC+08:00 · Phase 5A · IOKit /chosen 补充降级熔丝状态

对比本地 iDroid `tools/fwprep/registry.go` 与 `mobileactivationd.log.0`（原为 `is_prodfused_demoted: false`、`should_hactivate: false`、`Activation State: Unactivated`），在 `iNT/src/ipc/io_registry.hpp` 新增 `ioChosenProperty()` 并由 `iNT/src/ipc/mig.hpp` 复用，向 D27AP `IODeviceTree:/chosen` 暴露 6 个只读熔丝属性：`certificate-production-status=1`、`certificate-security-mode=1`、`effective-production-status-ap=0`、`effective-production-status-sep=1`、`effective-security-mode-ap=1`、`effective-security-mode-sep=1`，其余行为保持不变。

在 `iNT/tests/trust_ports.cpp` 补充 6 项断言。构建 `iNT/build/trust_ports-home.exe` 并运行通过；构建 `iNT/build/iuwp-home.exe` 成功。

## 2026-12-25 21:56:02 UTC+08:00 · Phase 5A · 新增显式诊断开关 --prepare-home-prefs

参照 iDroid `tools/fwprep/data.go`，在 `iNT/tests/phase5a.py` 增加可选参数 `--prepare-home-prefs`（默认关闭，不影响常规冷启动）。开启时仅在新建数据卷写入三份二进制 plist：`mobile/Library/Preferences/com.apple.purplebuddy.plist`（完成向导标记与 `en-US`/`en_US`）、`Managed Preferences/mobile/com.apple.springboard.plist`（`SBDontLockEver=true`、`SBDisallowGlassTime=true`）、`Managed Preferences/mobile/.GlobalPreferences.plist`（`CAEnableDeepFramebuffer=false`），并在报告中标记 `preparedHomePrefs=true` 与限制说明。

在 `iNT/tests/test_phase5a.py` 新增 `test_prepare_home_prefs_is_opt_in_and_writes_binary_plists`（修正 `plistlib.FMT_BINARY` 需传入 naive UTC `datetime`）。53 项单元测试全部通过。

## 2026-12-25 23:08:23 +08:00 · WSApple iOS system scanout GPU path

在新分支 `perf/wsapple-ios-system-gpu` 中，让 Phase 5A system-mode 窗口默认尝试 D3D11 DirectComposition。启动面板纹理使用 `DXGI_ALPHA_MODE_IGNORE`，保留 iOS framebuffer 的不透明像素语义；设备或合成失败时沿用已有 D2D/GDI 回退。SwapEnd 现在先校验 IOSurface，再在持有 surface 锁期间按源行距直接写进 BootPanel 共享缓冲，省去临时整帧 vector 和一次 12 MB 级复制；stamp 仍在完整写入后发布。更新 `trust_ports` 让同步 sink 检查直写像素。

验证：`trust_ports` 编译并运行通过；Windows x64 宿主 `iuwp-gpu.exe` 编译通过。编译输出包含已有聚合初始化及 Windows 头文件顺序警告。该改动只加速宿主窗口扫描输出并减少一次 CPU 搬运；来宾 `IOAcceleratorES` / Metal 仍未实现，因此不代表 QuartzCore 来宾渲染已 GPU 加速。
## 2026-12-25 23:10:42 UTC+08:00 · Phase 5A · 放行已验证 cfprefsd 对移动偏好文件的读取沙箱查询

`build/phase5a-home-12-20261225-2158`（已通过 `touch_helper.py stop` 干净退出，`runtimeExitCode=0`、`exitClassification.category="test-stop"`、`targetImagesVerified=true`）中，`mobileactivationd`（pid 38）已真实达到 `Activation State: Activated`（`should_hactivate: true`、`is_prodfused_demoted: true`、无 `-BrickState`），但 `Setup.app` 仍启动并停在无 `Connect to Mac or PC`、无列表、点击 `(1050,200)`/`(585,2322)`/`(585,2170)` 均无响应的 `Wi-Fi Network` 界面（同时 `com.apple.purplebuddy.budd` pid 42 在 `CoreUtils+0x11acc4` 触发 `SIGTRAP`）。

排查 `workers/29.stderr.log`（`cfprefsd`）发现其已打开并读取 `com.apple.purplebuddy.plist` 与 `Managed Preferences/mobile/` 下的预置 plist，但 `iNT/src/darwin/process.hpp` 的 `queryPolicy` / `preferenceWrite`（承自 `ab875c7`）仅处理了 `filter=1` + `file-write-data`，导致 `user-preference-read`（20,612 次）、`managed-preference-read`（7,004 次）和 `file-read-data`（4,413 次）全部返回 `ENOSYS`（`errno 4e`），`cfprefsd` 视作拒绝并返回 `proc_info` 拒绝记录，使 `SpringBoard` 未能拿到 `SetupDone`/`ForceNoBuddy`/`SBDontLockEver`/`SBDisallowGlassTime`。

最小修复沿用 `ab875c7` 的校验边界：在 `iNT/src/darwin/system_process.hpp` 的 `PreferenceWrite` 中新增 `managedPlist`、`domainPath`（映射 `Apple Global Domain` / `kCFPreferencesAnyApplication` 到 `.GlobalPreferences` 并拒绝路径穿越）、`readable`，同时在 `plist` 中显式拒绝 `..`；在 `iNT/src/darwin/process.hpp` 中将 `preferenceWrite` 泛化为 `preferenceAccess`，对已验证系统 `cfprefsd` 及在线移动平台客户端放行 `filter=1` 的 `file-read-data` 与 `filter=0x1c` 的 `user-preference-read` / `managed-preference-read`（按文件读权限位判定，不发放任务权限）。`iNT/tests/codesign.cpp` 补充相应单测。`iNT/build/codesign-prefread.exe build/signed-probe` 通过（13 个 SHA-256 槽位及全部断言通过），`iNT/build/iuwp-home2.exe` 编译通过（仅保留既有 4 条 `-Wmissing-field-initializers` 警告）。

## 2026-12-25 23:11:06 UTC+08:00 · Phase 5A · 在 --prepare-home-prefs 中预置 com.apple.migration.plist 并保留 limitation 说明

对照 `.cache/iDroid/tools/fwprep/data.go` 的 `markMigrated()`，在 `iNT/tests/phase5a.py` 的 `--prepare-home-prefs` 中补充读取 `System/Library/CoreServices/SystemVersion.plist` 的 `ProductBuildVersion`，存在非空值时写入 `mobile/Library/Preferences/com.apple.migration.plist`（含 `DMLastMigrationResults`、`DMUserDataDisposition` 与 `LastSystemVersion`），避免首次启动进入迁移/Setup 流程；同时修复 `--disable-missing-jobs` 覆盖已有 `report["limitation"]` 的问题，改为追加说明。更新 `iNT/tests/test_phase5a.py` 中 `test_prepare_home_prefs_is_opt_in_and_writes_binary_plists` 以覆盖 `com.apple.migration.plist` 与双标志 limitation 保留，53/53 单测通过。

## 2026-12-25 23:51:44 UTC+08:00 · Phase 5A · 实现启动会话级 POSIX 命名信号量以消除 purplebuddy.sentinel 误判

在 `build/phase5a-home2-12-20261225-2311`（`runtimeExitCode=125`、`budget-timeout`，`targetImagesVerified=true`）中，已确认 `mobileactivationd`（pid 38）达到 `Activation State: Activated`，`cfprefsd`（pid 29）以 `denied=0` 放行 `SpringBoard`（pid 18）读取 `com.apple.purplebuddy.plist`（0x130 字节）和 `Managed Preferences/mobile/com.apple.springboard.plist`（`SBDontLockEver=True` 生效，未出现 CoverSheet 锁屏页），且 `preferencesInFinalIconState` 已记录 `DesiredIconState.plist`（`pageIndex0=0, iconIndex0=17`）。

反汇编 `24C69` `SetupAssistant.framework` 中的 `_BYSetupAssistantNeedsToRun`（`0x1cd45ac18`）及哨兵函数（`0x1cd45aeb4`），并对照 `workers/18.stderr.log` 的 `18:L25166`/`L25169`，确认 `Setup.app` 仍被拉起的根因是 `iNT` 未实现 `B_sem_open`/`B_sem_close`/`B_sem_unlink`：`sem_open("purplebuddy.sentinel", O_CREAT, 0444, 1)` 返回 `ENOSYS`（`errno 4e`），后续 `sem_open("purplebuddy.sentinel", 0)` 失败后返回 `!0 = YES`。

在 `iNT/src/vfs/boot_memory.hpp` 中新增启动会话私有的 `BootMemory::Semaphore` 表与 `BootSemaphores`（`open`/`unlink`/`tryWait`/`post`，校验名称长度、`O_CREAT`/`O_EXCL`、`SEM_VALUE_MAX`、属主/组/模式读位与 `unlink` 权限，支持槽位复用）；在 `iNT/src/darwin/process.hpp` 中接入 `B_sem_open`、`B_sem_close`、`B_sem_unlink`、`B_sem_trywait`、`B_sem_post` 并维护进程局部非零句柄表 `openSemaphores`；在 `iNT/tests/codesign.cpp` 中新增 `checkBootSemaphores()` 单测。`iNT/build/codesign-sem.exe build/signed-probe` 通过，`iNT/build/iuwp-home3.exe` 编译通过（仅保留既有 4 条 `-Wmissing-field-initializers` 警告）。

## 2026-12-26 00:12:14 UTC+08:00 · Phase 5A · 首次跳过 Setup 直达 iOS 27.3 主屏幕与 Dock，并定位 Settings 崩溃与壁纸缺口

`build/phase5a-home3-12-20261225-2352`（`iuwp-home3.exe`，`runtimeExitCode=0`、`exitClassification.category="test-stop"`、`targetImagesVerified=true`）：
- **跳过 Setup 直达主屏幕**：`SpringBoard`（pid 17）调用 `sem_open("purplebuddy.sentinel", O_CREAT, 0444, 1) -> 1`、`sem_close(1) -> 0`，后续重开 `-> 2/3/4` 均成功；`backboardd`（pid 18）`sem_open("backboardd.firstboot_check", O_CREAT, 0400, 0) -> 1`、`sem_close(1) -> 0`。`Setup.app` 未再启动。
- **主屏幕与 Dock 实拍验证**：`home_first.png`（`sequence=2`）显示 `3:53` 状态栏、电池图标、`Settings` 标签、`Q Search` 与底部 Dock 中的绿色 `Phone` 图标；`DesiredIconState.plist`（2,959B）已生成（当前 sysroot 仅提取了 `Preferences` 与 `MobilePhone`）。
- **Settings 启动与崩溃定位**：点击 `Settings` 位置 `(178, 306)`（`request=4`, `phase=1/3`）后，`Preferences`（pid 47）成功拉起并推进至 `sequence=4/5`，`frame_5.png` 可见主屏幕启动缩放变暗过渡；随后 `Preferences`（pid 47，1.55 MB / 22,055 行）在 `SwiftUICore+0x24e1a4`（`0x1886521a4`, `LR 0x18865211c`, `instruction 0xd4200020`）触发 `SIGTRAP` 退出（`frame_7.png` 退回主屏幕）。崩溃前刚查询 `com.apple.SFSymbolsFramework.plist`，且当前 sysroot 缺失 `System/Library/CoreServices/CoreGlyphs.bundle`。
- **壁纸与 Settings 图标缺口**：主屏幕壁纸为黑色，`startup.stderr.log` 记录 `SpringBoard` 与 `iconservicesagent` 多次 `failed lookup: name = com.apple.posterboardservices.services`，当前 sysroot 缺失 `Applications/PosterBoard.app`、`System/Library/LaunchAngels/com.apple.PosterBoard.plist` 与 `usr/libexec/dasd`；`Settings` 图标位图未绘制（`Assets.car` 与 `Settings60x60@2x.png` 均存在，`MobilePhone` 图标正常绘制）。


## 2026-12-26 02:39:25 UTC+08:00 · Phase 5A · 修复 dasd 崩溃循环、补充 DATA_PROTECT_FLAGS 与 IconServices 配置并实现 --system-env

- **固件提取与清单更新（`iNT/tools/firmware/phase5a.paths`）**：新增 11 条已验证的 `24C69` IPSW 路径并增量提取至 `build/phase5a-home4-root-24C69`（共 132 个独立常规文件，`st_nlink == 1`，无硬链接）：`usr/libexec/freezer_app_ranking_model.mlmodelc`（及其 `analytics`）、`usr/libexec/DuetActivityScheduler.momd`、`System/Library/DuetActivityScheduler/Scheduler/{BackgroundProcessingConfigurations.bundle,DuetActivitySchedulerDaemon.bundle,DuetActivitySchedulerDaemon.bundle/DuetActivityScheduler.momd,Resources}`、3 份 `System/Library/Trial/NamespaceDescriptors/*`（`COREOS_DRM_APRS`、`COREOS_POWER_EXPERIENCE_POWER_TUNING`、`252.dasd`）与 `System/Library/CoreServices/IconsetResources.bundle`。
- **`ATTR_CMN_DATA_PROTECT_FLAGS`（`iNT/src/darwin/process.hpp`）**：在 `pathAttributes`（`getattrlist`/`getattrlistbulk`）补齐 `0x40000000`，在 `fullPath` 之后返回保护类别 `4`（与 `F_GETPROTECTIONCLASS` 一致），解决 `PosterBoard` 校验数据存储保护类别时缺失该字段的问题。保留原有 `capturePages`/`fileTail` 未提交改动。
- **启动级环境变量 `--system-env`（`iNT/src/runtime/mounts.hpp`、`iNT/src/darwin/system_process.hpp`、`iNT/src/main.cpp`、`iNT/src/darwin/process.hpp`）**：新增 `--system-env NAME=VALUE`（仅限 `--boot`，拒绝 `HOME`/`TMPDIR`/`CFFIXED_USER_HOME`/`DYLD_*`/`LD_*`/`__XPC*`/`FEATUREFLAGS_*`/`IUWP_*` 与重复键），通过 `Startup::systemEnvironment` 与 `mergeSystemEnvironment` 传播至 `launchd`、`posix_spawn` 子进程与 `xpcproxy -> exec`/`execve` 替换映像，不修改任何来宾固件或共享缓存。
- **诊断开关与单测（`iNT/tests/phase5a.py`、`iNT/tests/test_phase5a.py`）**：新增 `--system-env` 透传与报告字段 `systemEnv`；在 `--prepare-home-prefs` 下按 VFS 映射写入 `preferences/FeatureFlags/Domain/IconServices.plist`（XML 格式，`EnhancedGlass.Enabled = false`）。
- **构建与验证**：`iNT/build/iuwp-home4.exe` 编译通过（仅既有 4 条 `-Wmissing-field-initializers` 警告）；`iNT/tests/test_phase5a.py` **54/54** 通过；无 `--boot` 执行 `--system-env RB_DISABLE_GPU=1` 返回退出码 `2` 并提示 `--system-env requires --boot`。`iNT/tests/modules.py` 存在既有 `['loader', 'vfs', 'loader']` 循环依赖（未改动）。
- **`build/phase5a-home5-12-20261226-0219` 实测（`--boot-touch-test --boot-clock-divisor 12 --boot-process-limit 64 --prepare-log-dirs --prepare-user-dirs --prepare-home-prefs --disable-missing-jobs --system-env RB_DISABLE_GPU=1`）**：
  - 干净退出：`runtimeExitCode=0`、`exitClassification.category="test-stop"`、`targetImagesVerified=true`、`systemEnv=["RB_DISABLE_GPU=1"]`、`preparedHomePrefs=true`。
  - **`dasd`（pid 21）零崩溃**：54,503 行，`crashes=0`，成功加载 `DuetActivityScheduler-v3.omo` 与 `freezer_app_ranking_model.mlmodelc/{coremldata.bin,analytics/coremldata.bin,_B0000.DAT}`（修复了 `home4` 的 10 次 `SIGTRAP` 崩溃循环）。
  - **`PosterBoard`（pid 37）与壁纸**：11,186 行，`crashes=0`，成功以 `attrs=c0079e0d/0/5/1/0` 访问并创建 `var/mobile/Library/Application Support/PRBPosterExtensionDataStore/59/{Extensions,GalleryCache}`，但两个子目录仍为空、未拉起海报 `.appex`；`chmod` 目录返回 `errno 2d`（`ENOTSUP`），壁纸仍为黑色。
  - **`iconservicesagent`（pid 36）与图标**：28,624 行，`crashes=0`，已成功打开 `IconsetResources.bundle/Assets.car` 与 `/Library/Preferences/FeatureFlags/Domain/IconServices.plist`（fd=3）。`IconsCache` 中 5 个 `.isdata` 全部非零（含 147,504 B 的 `32F6A5C5`，139,361/147,456 非零字节），`SBIconLocal-64x64s3r16p64.ZOtGqR` 前 6 槽位均非零。但 `home5_frame1.png`（`seq=3`，`nonzero=8,443/2,962,440`）仅显示 `6:20`、电池、`Settings` 标签与 `Q Search`，不仅壁纸与 `Settings` 图标缺失，连 Dock `Phone` 图标在 `seq=3` 时也尚未出现。
  - **`Preferences`（pid 49）与黑屏**：点击 `(178, 306)` 成功拉起 `Preferences`（pid 49，45,301 行，`crashes=0`），提交 46 次 `memory-entry`、`id=9c43 size=584`（较 `home4` 的 `376` 更大）及 `9d10`/`9d11`，`backboardd`（pid 17）于 `seq=6` 扫描输出，但 `home5_settings.png` 与 15 秒后的 `home5_settings2.png`（均 `seq=6`）仍为 100% 黑色（`nonzero=0/2,962,440`）。后续需继续排查 `RB_DISABLE_GPU=1` 下 `Preferences` / `backboardd` 合成黑屏原因、`PRBPosterExtensionDataStore` 为空与无 Metal 壁纸渲染链路、以及 `SpringBoard` 图标绘制/显示时机。

## 2026-12-26 02:53:58 UTC+08:00 · Phase 5A · Windows ARM64 原生组件预览包

- 从已提交的 c2e1112 独立构建，避免夹带其他工作树中的 GPU 实验。按无需转译的要求仅发布原生组件测试，不含 Unicorn、x64 程序、Apple 固件或运行数据。原生后端尚不支持 ARM64e/PAC、dyld 与共享缓存启动、工作队列及延迟等待，因此本次不含完整系统启动、主屏或 Settings 真机验收。
- 放开 SessionIpc::bootBridge 的 Windows ARM64 限制；WSM phase3 的 -BootArm64 单独应用共享映射补丁，用 Rust 1.90.0 与静态 CRT 编译进程内桥，不改变 x64 应用会话流程。独立提供带锁定依赖和许可证的桥源码 ZIP，已离线重编通过。
- 新增 iNT/tools/phase5a-arm64 的 Zig 0.14.1 构建、白名单打包与 PowerShell 7 测试脚本。解压后执行 pwsh -NoProfile -File ./test.ps1，检查内存、TLS、场景、触控、IPC 与 8 个 Mach-O；可加 -Sysroot 执行 4 项文件预检。每项限时 60 秒并写入独立 results-*/report.json；触控测试允许正常诊断日志。
- 验证：Phase 5A 单测 54/54，WSM x64 筛选测试 36 项通过。x64 对照运行脚本无固件 16/16、24C69 为 20/20，空目录的 4 项预检如期失败且退出 1；最终 8 个去调试信息的来宾亦通过 x64 对照。ZIP 校验通过，9 个 EXE 与 1 个 DLL 均为 AA64、8 个 Mach-O 均为 ARM64。未在 ARM64 硬件上执行。
- 预发布标签 phase5a-arm64-native-preview.1；主包 WSApple-Phase5A-native-win-arm64-preview.1.zip 的 SHA-256 为 6d12c52cb16d87540452549c453c5e452b70c25df3b67511574ccb5dfdc5d3c3。

## 2026-12-26 03:23:50 UTC+08:00 · Phase 5A · 引入 iOS Phase 5B Metal 桥和独立的系统 GPU 进程

- 更正此前 WSM/macOS 调研：真正的 iOS Phase 5B 在 origin/codex/ios-runtime-infra 的 3d87b36，包含 66f1bb7、fe4b7f5、dc5e2d3。它复用常驻目标及暂存缓冲，但跳过 System Mode，直呈末端仍有 IuwpReadAspect。仅移植客体 Metal 驱动、指令和 reims 翻译，不合并会覆盖 Phase 5A 的整条分支，也不接管系统 CAMetalLayer。
- 在已发布的系统任务中暴露 IOAcceleratorES 和独立 GPU Mach 服务，保持 backboardd 面板权限不变。独立 Worker 持有 Vulkan 和 D3D11 设备；按 Vulkan LUID 选择同一块显卡。任务资源表独立，BGRA8 IOSurface 通过宿主共享头绑定同一 NT 纹理，显式 CPU 访问才同步脏数据。窗口 SwapEnd 使用有界 GPU 快照、fence 和单次票据，DComp 做 GPU 拷贝；截图和触控诊断保留 CPU 路径。不是物理零拷贝，Vulkan 提交仍有同步等待。
- 构建：wsm/scripts/build-vgpu.ps1，iNT/build.ps1 -SystemGpu；将宿主 WSM_REIMS_DLL 设为 wsm/target/wsm-vgpu/release/wsm_reims.dll 的绝对路径，再启动 --boot --window。未配置时默认 CPU。主机与 trust_ports 编译通过，trust_ports 退出 0；system_gpu.cpp 实测独立进程、双客户端交叉读写、错误输入、过期票据与快照像素均通过。RTX 3050 与 Intel 混合显卡上 Vulkan/D3D11 比色通过。
- 24C69 真实窗口试跑 build/phase5a-gpu-a：RTX 3050 Worker 就绪，backboardd 打开插件，尚未证实 dyld 成功加载或系统上屏。后续需验证 arm64e ABI、合成器兼容性和资源生命周期；此提交不是全链路验收。

## 2026-12-26 03:38:38 UTC+08:00 · Phase 5A · IOSurface 到 DirectComposition 集成验证

- 把 system_gpu_panel.cpp 加入 -SystemGpu -Test。用两个独立任务的不同本地 ID 绑定同一 IOSurface，核对初始上传、双向写入、跨任务锁、只读解锁、种子和脏页按需下载；验证后续绘制不影响在途票据，BootPanel 不携带像素。
- 隐藏 HWND 上执行真实 DirectComposition 提交；8×4 的 GPU、CPU、再 GPU 三帧上传量分别为 0、128、0 字节，D3D11 暂存读回核对快照颜色（仅测试使用）。Zig 编译无警告，连续两次运行成功。24C69 第一次整机启动 180 秒超时，尚无系统绘制结果。

## 2026-12-26 03:41:58 UTC+08:00 · Phase 5A · 24C69 arm64e Metal 插件装载

- 真实 backboardd 是 arm64e，普通 arm64 插件在只读检查后即被卸载。arm64e 的传统绑定格式又在 dlopen 报 bad bind opcode。改用带 PAC 的 Clang arm64e 对象，按 arm64e.py 的模式转换 LLD 生成的链式修复，给类、父类、只读元数据和方法列表添加 Darwin ABI 所需的认证重定位，最后生成本插件的 ad-hoc 签名。未关闭宿主验证，也未改动系统固件。
- 新增 tests/gpu/load.c，以 --sysroot 和 --host 运行 tests/gpu_bundle.py 时在临时目录调用固件 dyld 并检查 IUWPGPUDevice 注册，成功后再部署。24C69 实测 arm64e Metal plug-in loaded；codesign.exe 验证 169856 字节共 42 页，拒绝损坏副本。
- build/phase5a-gpu-b 的传统绑定只完成可执行映射，随后被卸载；build/phase5a-gpu-c 中 backboardd 已执行到设备初始化，但查询 org.iuwp.gpu 时在 libxpc 触发 SIGTRAP，后续直接复用 IOAcceleratorES 端口。

## 2026-12-26 11:29:17 UTC+08:00 · Phase 5A · 只读 memory-entry 切片快照与 com.apple.cts.plugin（home6 达成主屏图标与 Settings UI）

- **根因 1 修复（`iNT/src/darwin/process.hpp` `Process::capturePages`）**：对 `permission=0x500001`（`dataShare=true`、`access=1`）的已映射只读页（非零文件偏移切片如 `SBIconLocal` 槽位，或从 `iconservicesagent` 导入的只读 `SectionRelease` 租约），若偏移 0 `fileReader`/`fileTail` 路径未命中且全部源页均为只读且无 `purgeState`，则快照进全新的 `ports.readerMapping`（`promotePages` 跳过已有 `view` 的源页，不覆盖发送方映射；保留偏移 0 `fileReader` 快速路径）。修复了 `SpringBoard(18)` 向 `backboardd(17)` 提交 CoreAnimation 帧时的 `MACH_SEND_INVALID_MEMORY`（`kr=0x1000000c`）。
- **固件清单与提取（`iNT/tools/firmware/phase5a.paths`）**：新增并提取 `System/Library/UserEventPlugins/com.apple.cts.plugin` 与 `_CodeSignature` 至 `build/phase5a-home4-root-24C69`（`Info.plist` 826 B、`com.apple.cts` 137888 B、`CodeResources` 2467 B；均 `st_nlink == 1`）。
- **构建与测试**：`iNT/build/iuwp-home5.exe` x64 编译零警告（`BUILD_EXIT=0`）；`iNT/tests/test_phase5a.py` 通过 54/54；`cache.SystemRoot.test_boot_inherits_bootstrap_file_reader` 针对 `iuwp-home5.exe` 通过（1.546s）。
- **整机启动验证（`build/phase5a-home6-12-20261226-1103`）**：`runtimeExitCode=0`、`exitClassification.category="test-stop"`、`targetImagesVerified=true`、`systemEnv=["RB_DISABLE_GPU=1"]`、`preparedHomePrefs=true`。
  - 全进程 `kr=1000000c` 为 0，`invalid shared`/`failed to import` 为 0，无任何崩溃信号。`backboardd(17)` 成功接收 `SpringBoard(18)` 的两笔 294,912 B（`0x48000`）`SBIconLocal` 与一笔 98,304 B 图标提交。
  - 主屏截图 `home6_seq2.png`（`seq=2`，`nonzero=77,963/2,962,440` = 2.63%，高于 `home5` 的 0.29%）：清晰彩色 iOS 27.3 Settings 齿轮图标（左上）、绿色 Phone Dock 图标、状态栏 `3:04` 与电量、`Q Search`。
  - 触控点击 Settings 图标 `(180, 290)` px（`phase=1`/`phase=3`）拉起 `splashboardd(49)` 与 `Preferences(50)`（45,541 行，46 个 `memory-entry`）。截图 `home6_settings.png`（`seq=8`，`nonzero=2,919,714/2,962,440` = 98.56%）及 15s 后 `home6_settings2.png` 均视觉核验为真实渲染的 iOS 27.3 Settings 界面（`Settings`、`Apple Account`、`Airplane Mode`、`General`..`Wallpaper`）。
  - `UserEventAgent(11)` 成功加载 `com.apple.cts.plugin`（7,164 行，较 `home5` 的 2,012 行）并与 `dasd(21)`（94,404 行）建立 IPC 通信。
- **剩余阻塞定位**：壁纸仍为黑色（`PRBPosterExtensionDataStore/59/{Extensions,GalleryCache}` 为空）。`lsd(31)` 日志显示 5 个 Poster `.appex` 与 6 个系统应用均因缺少 `_CodeSignature/CodeResources`（`iuwp-firmware -paths` 非递归）报 `MIInstallerErrorDomain 13`。

## 2026-12-26 11:36:41 UTC+08:00 · Phase 5A · system mode 复用 IOAcceleratorES 并完善文件共享尾页

- **GPU 端口路径**：移除 system-mode 对 `org.iuwp.gpu` bootstrap 服务的依赖。Metal 插件从 IOKit 枚举得到的 `IOAcceleratorES` send right 由 `iuwp_gpu_connect()` 持有到任务结束，`iuwp_gpu_command`/`iuwp_gpu_clear` 直接复用该端口；宿主仅在 `gpuService` 上接受这两类命令，并保留 GPU worker 的 trace。这样避免 backboardd 在 libxpc bootstrap lookup 阶段触发失败，同时不改变显示服务的 bootstrap 语义。
- **Mach/VFS 共享**：`Process::capturePages` 现在能识别跨页连续文件映射、只读快照和精确的 padded EOF page；`entryFileTail` 在 system session 中作为第二个只读 descriptor 传输，`Files::ReadTail` 缓存独立 transport，避免把文件尾页误当作可写 live alias。`bootipc.c` 新增完整文件与非整页 EOF 的回归覆盖。
- **固件清单**：在 CTS 插件之外补充 InputUI、MobilePhone、PosterBoard、Preferences、Spotlight、SpringBoard 及五个 Poster extension 的 `_CodeSignature` 目录，供后续安装器/PosterBoard 查询 `CodeResources`。
- **验证**：`pwsh -NoProfile -ExecutionPolicy Bypass -File .\iNT\build.ps1 -SystemGpu` 成功；GPU worker/IOSurface/DirectComposition 集成测试成功；`trust_ports-gpu.exe` 成功；`iNT/tests/test_phase5a.py` **54/54** 通过。真实 24C69 system-mode 试跑确认各 system task 获得 `NVIDIA GeForce RTX 3050 Laptop GPU` channel，但在当前 90 秒/100 亿指令预算内仍为 `runtimeExitCode=125`、首帧与主屏 `unverified`，因此未把它宣称为全链路 UI 验收。`-SystemGpu -Test` 的额外失败仍是仓库既有 `tests/modules.py` 模块边界断言（`services` 依赖 `windows`），与本次改动无关。

## 2026-12-26 14:08:52 UTC+08:00 · Phase 5A · 24C69 system Metal 初始化与 QuartzCore 着色器库

- 接续上次未提交的 GPU 工作。给 arm64e 插件的每个 32 字节 CFConstantString 补认证 isa，避免设备名和 IOKit 属性键在 CoreFoundation 读取时崩溃。Mach 测试通过 IOKit 枚举 IOAcceleratorES，覆盖引用寿命、清屏回写、错误端口、命令回复及无效参数。
- 从 backboardd 异常栈定位 QuartzCore 对队列的调用。插件保留提交队列与完成队列，完成回调投递到指定队列。GPU 提交仍同步等待回读，前后台优先级暂仅保存提示值。Apple GPU 二进制归档不适用于 Vulkan，显式返回 NSError。
- 通过文件 URL 加载 metallib。24C69 的 QuartzCore.framework/default.metallib 是 10,333,152 字节的通用容器，直接传给只接收 MTLB 的 worker 会得到 op=1 result=0（build/phase5a-gpu-current-d）。在传输前校验架构表、偏移、长度和魔数，选择 AIR64 切片，同时兼容单一 MTLB。current-e 通过加载，随后定位并补齐 setGPUPriority:。
- 验证通过：固件 dyld 加载探针（设备名、队列、优先级、归档错误和通用库截断测试）、trust_ports-gpu-current.exe、Phase 5A 55/55 和 SystemRoot.test_boot_inherits_bootstrap_file_reader。额外尝试不定义 IUWP_SYSTEM_GPU 的独立语法检查，在 HEAD 与工作区均因两个 iuwp_submit_metal 系列函数未声明而失败。
- 使用已构建的 gpu-verify 宿主与独立插件目录。启动和 VFS 相关六个文件在上次对话开始前已修改，未纳入本次提交。
- current-f 在 QuartzCore 复制纹理后调用 generateMipmapsForTexture:。将降采样作为 blit 操作录制，在提交时按顺序执行并同步纹理，逐层处理数组、立方体、3D 和奇数边长。当前 UNorm 盒式滤波在 guest CPU 上执行。固件探针额外核对 RGBA8、3×1×2 单通道和 16 位舍入结果。
- current-g 越过 mipmap 调用，随后 CoreAnimation 在初始化 HDRProcessor 时中止。根据 ENOENT 从本地 iPhone14,7 24C69 IPSW 取出 HDRProcessing.framework 的 Info.plist（1,010 字节）和 default.metallib（3,182,152 字节），同时更新 phase5a.paths。current-h 的 backboardd 已找到并打开资源，未复现该中止。145 秒启动预算耗尽退出 125，targetImagesVerified=true，尚无 system-paint。

### 2026-12-26 14:33:06 UTC+08:00 · RenderBox 与整机复测

- current-i 开启窗口采集（scanout=0，360 秒），current-j 使用普通窗口（scanout=1，540 秒），均未记录首帧。根据 iconservicesagent 真实调用修正 getGPUPriority/getBackgroundGPUPriority 选择器。current-j 已越过此处，随后因找不到 RenderBox 的 default.metallib 中止。将 RenderBox.framework 加入清单，从同一 IPSW 补齐 Info.plist 和两个 metallib。
- current-k（420 秒，未设置 RB_DISABLE_GPU）中，backboardd 和 iconservicesagent 均在 RTX 3050 通道完成 1×1 清屏。后者打开 RenderBox.framework/default.metallib 并发送 mig=22，随后在 minimumTextureBufferAlignmentForPixelFormat: 处中止。backboardd 未见此前的中止。SpringBoard 创建 SBIconLocal 文件，但没有 system-paint 或可确认的 GPU 绘制。退出 125（budget-timeout），主屏、交互和 CPU 降幅未验证。IOSurface 5、9、20、27 的错误在此前 home6 CPU 模式成功运行中同样存在。
- 最后按当前线性缓冲区 16 字节分配单位补齐两种对齐查询，未支持格式返回 0。最新插件位于 iNT/build/gpu-verified/Runtime，配套宿主复制自 gpu-verify。固件加载探针覆盖两个实际优先级读取接口和对齐查询，最终 55 项 Phase 5A 测试通过。本次最后的对齐改动仅在探针中验证，current-k 为该改动前的整机证据。

### 2026-12-26 15:29:52 UTC+08:00 · Phase 5A 系统 Metal 渲染与共享帧验证

- current-p 实际启动已走到 QuartzCore 的两条固定渲染管线。修正 IOSurface 格式识别，解析 MTLB 中函数各自的具名常量，补齐 arm64e block 生命周期与完成通知、线性缓冲区视图、堆纹理和合成器调用的接口。仅在跟踪时保留重定向的短行 GPU 诊断。
- 主屏需要 256×1 RGBA16Float 查找表。为 R8、R16、RG8、RGBA16Float 按实际字节宽度传到 Vulkan，避免转为 8 位颜色。增加堆分配回收和双层 mip 长度检查。arm64e 固件探针通过；RTX 3050 上新链接的 release/deps/wsm_reims.dll 通过 system_gpu 的七种格式测试。整机进程占用旧 DLL，退出后再完成 Cargo 输出同步。
- 截图模式保留共享纹理直显，按需读取快照以核验画面，打点关联 GPU 票据、帧和窗口提交，鼠标和触控接受共享纹理帧。system_gpu_panel 验证 DComp 上传 0 → CPU 回退 128 → GPU 0 字节，Phase 5A 单元测试 55 项通过。以上不等同主屏验收，current-q 正在跑堆纹理版。

### 2026-12-26 15:35:53 UTC+08:00 · 合成器堆和独立采样器槽位

- current-q 确认 256×1 半浮点表可创建，随后在 slot=3 无同号采样器、usage=65541 和堆 setPurgeableState: 处遇阻。允许该用途位，支持可回收状态切换，保留在用分配。固件探针覆盖状态切换和复用 0x10005 纹理。
- QuartzCore 合并设置接口分别传纹理和采样器编号。句柄记录用原保留字传递独立槽位，0 保持旧协议，17 表示只绑纹理。移除强制同槽和虚构采样器的需要。新版插件探针与 release/deps 下已链接 DLL 的 system_gpu、system_gpu_panel 通过。current-r 使用改动前的同槽默认采样器版本，正式输出待释放占用后同步。

### 2026-12-26 15:41:16 UTC+08:00 · 资源归属与缺失方法诊断

- current-r 已越过 558×224 私有堆纹理创建，随后 Objective-C 转发失败，最后一个 QuartzCore 栈帧属于间接调用。按合成器的资源归属接口给缓冲区、堆和纹理保留 responsibleProcess 元数据，不改变宿主的任务隔离；编码器接收调试分组。
- GPU 跟踪开启时输出缺失方法的类名和选择器，随后继续进入系统异常处理。Cargo 正式 release 输出已同步，arm64e 加载探针通过。current-s 首次同时使用新版独立采样器桥和插件。

### 2026-12-26 15:49:58 UTC+08:00 · 合成器临时纹理复用

- current-s 连续创建 94×48 和 4×40 离屏纹理并完成多条管线编译，具体中断点是 IUWPGPUTexture makeAliasable。
- 缓冲区与纹理允许提前交还堆范围，编码期间仍引用原堆。用范围节点身份和堆锁防止重复归还。arm64e 探针两次请求释放同一范围，复用后再销毁旧对象，验证新分配仍计入 usedSize；测试通过。

### 2026-12-26 16:02:01 UTC+08:00 · 首批 GPU 直显帧与淡入后采集

- current-t 的 backboardd（PID 18）在 RTX 3050 上完成 op=12、批量 18 个 draw、命令缓冲区 status=4。sequence/ticket 1 和 2 均已由窗口获取并通过 DComp 提交（upload=0），1170×2532 截图与首帧经 phase5a.json 核对。画面还在淡入，随后缓冲区 setPurgeableState: 缺失导致合成器异常。首帧 verified 不足以判定主屏可用。
- 为自有缓冲区实现易失状态、清空和暂存失效；借用内存和堆不做单独清空。固件加载探针已验证读回和状态转换。增加可选宿主环境变量 IUWP_GPU_CAPTURE_MIN_RGB，窗口采集可等待任一 RGB 通道达到指定值，不影响默认模式或无截图路径。current-u 采用 192。

### 2026-12-26 16:21:37 UTC+08:00 · Luna 独立验收主屏 GPU 直显通过

- 代码 848a48b，24C69，390×844@3，iNT/build/gpu-u，使用 WSM_REIMS_DLL 指向 wsm/target/wsm-vgpu/release/wsm_reims.dll，宿主 IUWP_GPU_CAPTURE_MIN_RGB=192、客体 IUWP_GPU_TRACE=1。证据 build/phase5a-gpu-current-u/{phase5a.json,panel.bmp,startup.stderr.log,workers/17.stderr.log}。截图 SHA-256 b9904a693c0d8d41320f6bf2957440ac48006545916238cfa6caa5c45666a9f7。
- Luna 核对截图中的状态栏、Settings、Search 和 Dock，以及 backboardd PID 17 的 op=12 成功、批绘制 status=0、commit status=4、sequence=2 ticket=2 surface=3 的 1170×2532 截图与 DComp 窗口提交。RTX 3050，LUID 11753，scanout=1。三帧均为 backend=dcomp upload=0，窗口共享纹理不需 CPU 上传；诊断截图仍需读回。正常关窗退出 0，未见本次合成器崩溃或丢票据。
- 范围仅为主屏硬件绘制及直显。图标仍为占位图。自动报告 windowPaint、panelOutput 通过，homeScreen、interaction、phase5A 仍为 unverified。未测交互、帧率和 CPU 降幅。

## 2026-12-26 16:40:30 UTC+08:00 · Phase 5A · xattr ENOATTR、ATTR_CMN_USERACCESS 与无容器系统应用启动（home9 达成 PosterBoard DataStore 61 与 Settings 恢复）

- **VFS / Darwin 系统调用修复**：
  - `iNT/src/vfs/files.hpp` 新增 `validateExtendedAttributeFile(fd)`，`iNT/src/darwin/process.hpp` 实现 `B_fgetxattr`（`235`）并完善 `B_getxattr`（`234`）：支持 `XATTR_SHOWCOMPRESSION`（`0x20`）、校验路径/文件描述符，非 MobileBackup 缺失属性返回 `ENOATTR`（`93`）而非 `ENOSYS`/`ENOTSUP`（保留 `listxattr`/`setxattr`/`removexattr` 原语义）。消除 `MIInstallerErrorDomain 13: 0x0000c04e` 及 `lsd` 的 12 次 `com.apple.installd.placeholder` 报错，5 个 Poster `.appex` 全部注册进入 `csstore`（`0 -> 7`）并生成 `PluginKitPlugin` 容器。
  - `iNT/src/darwin/process.hpp` `pathAttributes()` 支持 `ATTR_CMN_USERACCESS`（`0x00200000`，掩码更新至 `0xca279e2f`），按 `accessFile()` 语义返回 `R_OK|W_OK|X_OK`，打通 `PosterBoard` 的 `NSURLIsReadableKey` 校验。
  - `iNT/src/darwin/process.hpp`、`iNT/src/darwin/system_process.hpp` 与 `iNT/tests/phase5a.py` 支持真实签名的无容器（`no-container`/`no-sandbox`，`mac.size == 0`）系统应用启动（仍严格限定于 `systemApplications[]` 白名单且校验 `HOME=/var/mobile` 或 `/private/var/mobile`，记录 `app-container=none`），恢复完整签名核验后的 `Preferences.app` 启动。
- **测试与来宾覆盖**：
  - `iNT/tests/guest/boot.c` 更新 `getattrlist` 属性掩码断言（`0xca279e2f`）并补充 `B_fgetxattr`、`B_getxattr` 与 `ATTR_CMN_USERACCESS | ATTR_CMN_DATA_PROTECT_FLAGS` 校验；`iNT/tests/test_phase5a.py` 新增 `test_uikit_no_container_launch_is_tracked`。
  - 验证结果（`iNT/build/iuwp-home7.exe` 与 `iNT/build/boot`）：`test_phase5a.py` 55/55 通过，`cache.SystemRoot.test_boot_system_data` 与 `test_boot_inherits_bootstrap_file_reader` 通过，`iNT/build/filepolicy` 通过（`rc=0`）；本次提交前复跑 `test_phase5a.py` 55/55 通过（247.899s）。
- **24C69 整机启动验证（`build/phase5a-home8-12-20261226-1159`、`build/phase5a-home9-12-20261226-1243`，CPU 路径 `RB_DISABLE_GPU=1`）**：
  - `home9`：`runtimeExitCode=0`、`exitClassification.category="test-stop"`、`targetImagesVerified=true`、0 崩溃、0 `kr=1000000c`。
  - 视觉核验主屏（`home9_home1.png`：状态栏 `4:44`、Settings 齿轮图标、`Q Search`、Dock Phone 图标）及 Settings 界面（`home9_settings.png`：`Preferences(50)` 真实渲染 UI，非黑像素 98.56%）。
  - `PosterBoard(38)` 完成 `PRBPosterExtensionDataStore/59 -> 60 -> 61` 迁移、生成 `PBFPosterExtensionDataStoreSQLiteDatabase.sqlite3`、写入 `DataStoreReadyMarker = 24C69|61`，并连接 `com.apple.lsd.mapdb` 与 `com.apple.lsd.xpc`。
  - 剩余壁纸阻塞已定位（尚未修改）：`lsd` 缺少 `/System/Library/ExtensionKit/ExtensionPointDefinitions.sysexpt` 导致 `csstore` 的 `ExtensionPoint` 表为空，且 `proc_info_extended_id[545]` 返回 `ENOSYS`。
