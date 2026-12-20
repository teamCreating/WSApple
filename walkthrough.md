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

## 2026-12-20 03:06:03 UTC+08:00 · Phase 0 双端执行基线与已知失败

以独立工作树中的 7b3585b 为对照，避免将根 Cargo 工作区、core/ 和配套的未提交实验混入基线。保留 iNT 和 WSM 直启及根启动器，用同一份无固件 ARM64 Mach-O 检查任务端口、写入长度、退出码 37，并核对两种加载器拒绝错误架构的具体原因。增加 -RuntimeRoot 和 Phase0 测试入口，将输入、脚本、宿主指纹、输出和逐项结果写入独立报告。复测说明与实测记录见 [Phase 0](docs/phase0/README.md)。

Windows 10 x64 实测共享路径 8/8、判定逻辑 7/7、三后端示例通过。Rust 执行与 VM 专项 15/16，通过单项复现确认 Dynarmic 在 XPACI 处返回 UndefinedInsn，PC 为 0x100040008。保留原断言，只有此项失败时套件返回 2，其他异常返回 1。空端口与失效端口两组反向验证均在两个宿主返回 99。

iNT 离线构建和回归完成，另建 x64 IPC 桥后选取的 9 项桥接测试全部通过。缓存与启动组从 51 项通过、4 项跳过，变为 54 项通过、1 项失败。4 项跳过均已补验，关键子进程测试出现执行预算超限，按原限制单独复测仍有超时。同一宿主复制到无桥临时目录后独立复测通过，根因待查。缺少固件的 8 项网络测试及窗口站创建失败的剪贴板检查跳过。两种 Windows ARM64 宿主均已交叉链接并核对 PE 机器类型，未做真机执行。

## 2026-12-20 14:32:45 UTC+08:00 · 合入 WSM 697e412，推进 Phase 5A 的 macOS 图形登录

将 [WSM 429c994 至 697e412](https://github.com/teamCreating/wsm/compare/429c994...697e412) 的 27 个文件按 wsm/ 子目录合入，保留上游提交关系及 WSApple 的原生构建适配和测试边界。两个启动程序成套重建，iNT 的独立 IPC 桥与执行器探针继续使用原版本。主工作区的 Cargo 与 core/ 实验不纳入本次提交。

按[架构分工](ARCHITECTURE.md#macos-图形登录与阶段归属)，主目标为 Phase 5A 的锁屏输入、PAM 认证与 Aqua 会话。Phase 2 补充 FP16 SIMD 软件执行，Phase 3 增加端口权提取和接收端属性，Phase 4 补齐进程终止、审计、VFS 配置投影和桌面服务。上游登录后曾出现黑屏，后续修复尚待桌面与注销实测。图形会话存活不能作为 5A 验收依据，独立窗口与同一实例切换仍分别属于 5B 和 6。

Windows 10 x64 在独立工作树中离线构建，通过三后端示例，并用指纹匹配的 Phase 0 iNT 宿主通过 Shared 的 8 项检查。[无固件专项](wsm/README.md#phase-5-系统服务与图形登录开发中) 107 项通过，3 项按原设置跳过，包含本次新增的 18 项且全部通过。根入口 test.ps1 -Suite WSM 共 261 项通过、1 项失败、17 项忽略。唯一失败与 [Phase 0](docs/phase0/README.md) 一致，Dynarmic 在 PC 0x100040008 处执行 XPACI 返回 UndefinedInsn。没有启用真实固件登录、Vulkan 图形或交互式桌面用例。
